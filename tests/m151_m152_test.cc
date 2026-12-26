// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 151 + Milestone 152 (84th Headless C++26 CTest Suite):
//   * M151: Pure C++26 Real-Time Audio DSP -- PCM16 Ring Buffer (overflow/underflow tracking),
//           48kHz <-> 16kHz Linear Sample-Rate Converter, Energy + Zero-Crossing-Rate Voice
//           Activity Detector (VAD) with adaptive noise floor & hangover, Soft-Knee Noise Gate +
//           Limiter, MSC3246 Normalized Waveform [0..1024] Extractor & RIFF/WAVE PCM16 Encoder
//   * M152: Cross-Platform Audio I/O Device Engine (`audio_io_engine`), Live Voice Note Recorder
//           compatible with `core::media::analyze_wav_voice_message`, Direct SRTP AEAD Audio
//           Media Plane Bridge, `/voice record|stop|send|vad|devices|loopback|status`, `/doctor`,
//           and Native C ABI `pchat_ios_audio_io_json`
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m151_m152;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.media;
import pchat.proto.matrix.rtc;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // -------------------------------------------------------------------------
  // 1. M151: PCM16 Ring Buffer, Resampler, Energy+ZCR VAD, Noise Gate, WAV/Waveform
  // -------------------------------------------------------------------------
  {
    proto::matrix::rtc::pcm_ring_buffer ring(8);
    const std::array<std::int16_t, 6> a = {1, 2, 3, 4, 5, 6};
    PCHAT_EXPECT(ring.write(a) == 6u && ring.available() == 6u && ring.free_space() == 2u);
    const std::array<std::int16_t, 4> b = {7, 8, 9, 10};
    PCHAT_EXPECT(ring.write(b) == 2u && ring.overflow_count() == 2u);
    std::array<std::int16_t, 5> out{};
    PCHAT_EXPECT(ring.read(out) == 5u && out[0] == 1 && out[4] == 5 && ring.available() == 3u);
    std::array<std::int16_t, 5> out2{};
    PCHAT_EXPECT(ring.read(out2) == 3u && ring.underflow_count() == 2u);

    // 48kHz -> 16kHz downsampling & 16kHz -> 48kHz upsampling
    const auto tone48 = proto::matrix::rtc::synthesize_test_voice_pcm16(48000, 100, 440.0f, 0.5f);
    PCHAT_EXPECT(tone48.size() == 4800u);
    const auto down16 = proto::matrix::rtc::resample_pcm16(tone48, 48000, 16000);
    PCHAT_EXPECT(down16.size() == 1600u);
    const auto up48 = proto::matrix::rtc::resample_pcm16(down16, 16000, 48000);
    PCHAT_EXPECT(up48.size() == 4800u);

    // Energy + ZCR VAD distinguishes speech tone from silence
    proto::matrix::rtc::voice_activity_detector vad;
    const std::vector<std::int16_t> silence(320, 0);
    const auto r_sil = vad.process_frame(silence);
    PCHAT_EXPECT(!r_sil.speech && r_sil.rms_dbfs <= -90.0f);
    const auto voice_frame = proto::matrix::rtc::synthesize_test_voice_pcm16(16000, 20, 440.0f, 0.5f);
    const auto r_vox = vad.process_frame(voice_frame);
    PCHAT_EXPECT(r_vox.speech && r_vox.rms_dbfs > -20.0f && r_vox.peak_norm_1024 > 300u);

    // Soft-knee noise gate attenuates very quiet floor noise
    std::vector<std::int16_t> quiet(320, 20);
    proto::matrix::rtc::apply_noise_gate_and_limiter(quiet, -30.0f, 1.0f);
    PCHAT_EXPECT(std::abs(quiet[0]) < 20);

    // MSC3246 waveform & RIFF WAV PCM16 interoperability with core::media
    const auto wf = proto::matrix::rtc::extract_msc3246_waveform(tone48, 32);
    PCHAT_EXPECT(wf.size() == 32u && wf[0] > 200u && wf[0] <= 1024u);
    const auto wav = proto::matrix::rtc::encode_wav_pcm16(tone48, 48000, 1);
    PCHAT_EXPECT(wav.size() == 44u + tone48.size() * 2u);
    const auto parsed_wav = core::media::analyze_wav_voice_message(wav, 32);
    PCHAT_EXPECT(parsed_wav.valid && parsed_wav.duration_ms >= 95u &&
                 parsed_wav.duration_ms <= 105u && parsed_wav.samples.size() == 32u);
  }

  // -------------------------------------------------------------------------
  // 2. M152: Audio I/O Device Engine, Live Recorder & SRTP Audio Media Bridge
  // -------------------------------------------------------------------------
  {
    proto::matrix::rtc::audio_io_engine eng;
    PCHAT_EXPECT(eng.devices().size() >= 4u);
    PCHAT_EXPECT(eng.start_recording(48000));
    const auto burst = proto::matrix::rtc::synthesize_test_voice_pcm16(48000, 250, 350.0f, 0.5f);
    const auto vr = eng.push_capture_pcm(burst);
    PCHAT_EXPECT(vr.speech);
    const auto note = eng.stop_recording();
    PCHAT_EXPECT(note.valid && note.duration_ms == 250u && note.waveform.size() == 48u &&
                 note.speech_ratio > 0.5f);

    const auto key = proto::matrix::rtc::generate_media_key(0, 1000);
    const auto pcm16k = proto::matrix::rtc::synthesize_test_voice_pcm16(16000, 200, 440.0f, 0.45f);
    const auto rep = eng.pump_audio_over_srtp_loopback(key, pcm16k, 16000);
    PCHAT_EXPECT(rep.ok && rep.frames_captured == 10u && rep.speech_frames == 10u &&
                 rep.srtp_packets_sent == 10u && rep.srtp_packets_decrypted == 10u &&
                 rep.playback_samples_queued == pcm16k.size());
    PCHAT_EXPECT(eng.playback_ring().available() == pcm16k.size());
  }

  // -------------------------------------------------------------------------
  // 3. Slash Commands, `/doctor` & C ABI
  // -------------------------------------------------------------------------
  core::chat_store store;
  const core::room_id rid{"!hq:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.protocol = core::protocol_kind::matrix;
    rs.name = "HQ";
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }

  wm::workspace_manager wm_mgr;
  wm_mgr.apply_chat_preset(rid.value);
  runtime::runtime_state rt;
  runtime::live_worker worker;

  PCHAT_EXPECT(runtime::handle_slash_command("/voice devices", rid, store, rt, worker, &wm_mgr)
                   .message.find("mic-default") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/voice vad -40", rid, store, rt, worker, &wm_mgr)
                   .message.find("ACTIVE") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/voice record", rid, store, rt, worker, &wm_mgr)
                   .message.find("started") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/voice stop", rid, store, rt, worker, &wm_mgr)
                   .message.find("300ms") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/voice send", rid, store, rt, worker, &wm_mgr)
                   .message.find("MSC3245/MSC3246") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/voice loopback", rid, store, rt, worker, &wm_mgr)
                   .message.find("VERIFIED") != std::string::npos);

  const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
  PCHAT_EXPECT(doc.find("\"audio_devices\":4") != std::string::npos &&
               doc.find("\"audio_srtp_packets\":10") != std::string::npos);

  pchat_ios_engine_init();
  const std::string aj = pchat_ios_audio_io_json();
  PCHAT_EXPECT(aj.find("\"devices_count\":4") != std::string::npos &&
               aj.find("\"sample_rate_hz\":48000") != std::string::npos);

  worker.stop();
  return pchat::test::finish("m151_m152");
}
