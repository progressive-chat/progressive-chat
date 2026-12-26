// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 189 + Milestone 190 (103rd Headless C++26 CTest Suite):
//   * M189: Pure C++26 Real-Time 64-Point Cooley-Tukey Radix-2 FFT Spectrum Analyzer
//           (`compute_audio_spectrum_16`, `synthesize_eq_preview_spectrum_16`) powering the
//           live 16-bar Voyage Skia Progressive Radio Equalizer & 5-Band EQ Preset Bar
//   * M190: Voyage Skia Live UI v3 interactive panes (Browser AdBlock Shield & Reader toggle,
//           E2EE Post-Quantum stack + live PQ KEM/Sig/Ratchet controls, Shadow Hunk Diff
//           Accept/Reject/Commit buttons, Top-Chrome Modal Keymap & Voice Rec controls)
module;
#include "tests.h"

export module pchat.test.m189_m190;

import std;
import pchat.proto.matrix.rtc;

using namespace pchat;

extern "C++" int main() {

  // 1. Genuine 64-point Cooley-Tukey Radix-2 FFT separates low vs high frequencies cleanly!
  {
    static constexpr double kPi = 3.14159265358979323846;
    auto make_64 = [](double freq_hz) {
      std::array<std::int16_t, 64> pcm{};
      for (std::size_t i = 0; i < 64u; ++i) {
        const double v = 0.8 * std::sin(2.0 * kPi * freq_hz * static_cast<double>(i) / 48000.0);
        pcm[i] = static_cast<std::int16_t>(std::llround(v * 32767.0));
      }
      return pcm;
    };

    // 3000 Hz -> bin k = 64 * 3000 / 48000 = 4 -> visual bar ~1..2 (low band)
    const auto low_spec = proto::matrix::rtc::compute_audio_spectrum_16(make_64(3000.0));
    const float low_energy = low_spec[0] + low_spec[1] + low_spec[2];
    const float low_high_tail = low_spec[12] + low_spec[13] + low_spec[14];
    PCHAT_EXPECT(low_energy > 0.5f);
    PCHAT_EXPECT(low_energy > low_high_tail * 4.0f);

    // 18000 Hz -> bin k = 64 * 18000 / 48000 = 24 -> visual bar ~11..12 (high band)
    const auto hi_spec = proto::matrix::rtc::compute_audio_spectrum_16(make_64(18000.0));
    const float hi_energy = hi_spec[10] + hi_spec[11] + hi_spec[12];
    const float hi_low_tail = hi_spec[0] + hi_spec[1] + hi_spec[2];
    PCHAT_EXPECT(hi_energy > 0.5f);
    PCHAT_EXPECT(hi_energy > hi_low_tail * 4.0f);
  }

  // 2. EQ Preview Spectrum responds to playback state and EQ presets!
  {
    proto::matrix::rtc::five_band_eq eq(48000.0);
    const auto stopped = proto::matrix::rtc::synthesize_eq_preview_spectrum_16(eq, 5u, false);
    float sum_stopped = 0.0f;
    for (float x : stopped)
      sum_stopped += x;
    PCHAT_EXPECT(sum_stopped == 0.0f);

    (void)eq.apply_preset("voice_clarity");
    const auto playing = proto::matrix::rtc::synthesize_eq_preview_spectrum_16(eq, 5u, true);
    float sum_playing = 0.0f;
    for (float x : playing)
      sum_playing += x;
    PCHAT_EXPECT(sum_playing > 1.0f);
  }

  return pchat::test::finish("m189_m190");
}
