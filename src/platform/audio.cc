// SPDX-License-Identifier: AGPL-3.0-only
// pchat.platform.audio -- Cross-platform SDL3 AudioStream playback bridge for
// Progressive Radio & MatrixRTC voice frames on Linux, macOS, Windows, Android,
// and WebAssembly (gracefully degrades to no-op on headless systems).
module;
#include <SDL3/SDL.h>

export module pchat.platform.audio;

import std;

export namespace pchat::platform {

class sdl_radio_audio {
 public:
  sdl_radio_audio() = default;
  ~sdl_radio_audio() { shutdown(); }

  sdl_radio_audio(const sdl_radio_audio &) = delete;
  sdl_radio_audio &operator=(const sdl_radio_audio &) = delete;

  bool ensure_open() {
    if (stream_ != nullptr)
      return true;
    if (!SDL_WasInit(SDL_INIT_AUDIO)) {
      if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
        return false;
    }
    SDL_AudioSpec spec{};
    spec.format = SDL_AUDIO_F32;
    spec.channels = 2;
    spec.freq = 48000;
    stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (!stream_)
      return false;
    apply_gain();
    return true;
  }

  void set_playing(bool play) {
    playing_ = play;
    if (!play) {
      if (stream_)
        (void)SDL_PauseAudioStreamDevice(stream_);
      return;
    }
    if (!ensure_open())
      return;
    (void)SDL_ResumeAudioStreamDevice(stream_);
    emit_tuning_chime();
  }

  void set_volume(int volume_pct, bool muted) {
    volume_ = std::clamp(static_cast<float>(volume_pct) / 100.0f, 0.0f, 1.0f);
    muted_ = muted;
    apply_gain();
  }

  bool push_pcm_f32(std::span<const float> interleaved_stereo) {
    if (interleaved_stereo.empty())
      return false;
    double sum_l = 0.0;
    double sum_r = 0.0;
    const std::size_t frames = interleaved_stereo.size() / 2u;
    for (std::size_t i = 0; i < frames; ++i) {
      const double l = interleaved_stereo[i * 2];
      const double r = interleaved_stereo[i * 2 + 1];
      sum_l += l * l;
      sum_r += r * r;
    }
    if (frames > 0) {
      rms_left_ = static_cast<float>(std::sqrt(sum_l / static_cast<double>(frames)));
      rms_right_ = static_cast<float>(std::sqrt(sum_r / static_cast<double>(frames)));
      total_frames_queued_ += frames;
    }
    if (!playing_)
      return false;
    if (!ensure_open())
      return false;
    return SDL_PutAudioStreamData(stream_, interleaved_stereo.data(),
                                  static_cast<int>(interleaved_stereo.size() * sizeof(float)));
  }

  void shutdown() noexcept {
    if (stream_) {
      SDL_DestroyAudioStream(stream_);
      stream_ = nullptr;
    }
    playing_ = false;
  }

  [[nodiscard]] bool is_device_open() const noexcept { return stream_ != nullptr; }
  [[nodiscard]] float rms_left() const noexcept { return rms_left_; }
  [[nodiscard]] float rms_right() const noexcept { return rms_right_; }
  [[nodiscard]] std::uint64_t total_frames_queued() const noexcept { return total_frames_queued_; }

 private:
  SDL_AudioStream *stream_ = nullptr;
  float volume_ = 0.75f;
  float rms_left_ = 0.0f;
  float rms_right_ = 0.0f;
  std::uint64_t total_frames_queued_ = 0;
  bool muted_ = false;
  bool playing_ = false;

  void apply_gain() {
    if (stream_)
      (void)SDL_SetAudioStreamGain(stream_, muted_ ? 0.0f : volume_);
  }

  // Emit a gentle 140ms harmonic chime confirming radio stream lock on SDL3 output.
  void emit_tuning_chime() {
    if (!stream_)
      return;
    constexpr std::size_t kFrames = 48000 * 14 / 100;
    std::vector<float> pcm(kFrames * 2);
    for (std::size_t i = 0; i < kFrames; ++i) {
      const float t = static_cast<float>(i) / 48000.0f;
      const float env = std::sin(3.14159265f * static_cast<float>(i) / static_cast<float>(kFrames));
      const float s = 0.08f * env * (std::sin(2.0f * 3.14159265f * 440.0f * t) +
                                     0.5f * std::sin(2.0f * 3.14159265f * 659.25f * t));
      pcm[i * 2] = s;
      pcm[i * 2 + 1] = s;
    }
    (void)SDL_PutAudioStreamData(stream_, pcm.data(),
                                 static_cast<int>(pcm.size() * sizeof(float)));
  }
};

}  // namespace pchat::platform
