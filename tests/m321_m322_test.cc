// SPDX-License-Identifier: AGPL-3.0-only
// M321-M322 tests: Real PCM16 WAV 24-bar MSC3246 RMS waveform extraction, disk WAV voice note
// ingestion (send_recorded_voice_wav_live + pchat_ios_send_recorded_voice_wav), and non-blocking
// async GUI /sync scheduler with exponential backoff & in-flight deduplication.
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m321_m322;

import std;
import pchat.wm.layout;

extern "C++" int main() {
  using namespace pchat;

  // 1. M321: Real RIFF/WAVE PCM16 24-bar RMS waveform extraction (including extra FLLR chunk).
  {
    const auto wav = wm::rich_canvas::synthesize_pcm16_wav_tone(16000u, 800u, 520.0);
    std::uint32_t dur_ms = 0u;
    const auto bars = wm::rich_canvas::extract_pcm16_wav_waveform_24(wav, dur_ms);
    PCHAT_EXPECT(bars.size() == 24u);
    PCHAT_EXPECT(dur_ms >= 750u && dur_ms <= 850u);
    bool has_energy = false;
    for (const auto v : bars) {
      PCHAT_EXPECT(v >= 48u && v <= 1024u);
      if (v > 200u)
        has_energy = true;
    }
    PCHAT_EXPECT(has_energy);

    // Invalid input safely returns empty waveform.
    const std::array<std::uint8_t, 12> junk = {'B', 'A', 'D', '!', 0, 0, 0, 0, 0, 0, 0, 0};
    std::uint32_t bad_dur = 99u;
    PCHAT_EXPECT(wm::rich_canvas::extract_pcm16_wav_waveform_24(junk, bad_dur).empty());
    PCHAT_EXPECT(bad_dur == 0u);
  }

  // 2. M321: Non-blocking async GUI /sync scheduler (in-flight dedup + exponential backoff).
  {
    wm::rich_canvas::async_gui_sync_scheduler sched;
    PCHAT_EXPECT(sched.due_for_tick(1000));
    sched.mark_dispatched(1000);
    PCHAT_EXPECT(sched.in_flight());
    PCHAT_EXPECT(!sched.due_for_tick(99999));

    // Error triggers exponential backoff: 2000ms -> 4000ms -> 8000ms.
    sched.mark_completed(false, 1200);
    PCHAT_EXPECT(!sched.in_flight());
    PCHAT_EXPECT(sched.errors() == 1u);
    PCHAT_EXPECT(sched.backoff_ms() == 2000);
    PCHAT_EXPECT(!sched.due_for_tick(2500));
    PCHAT_EXPECT(sched.due_for_tick(3100));

    sched.mark_dispatched(3100);
    sched.mark_completed(false, 3200);
    PCHAT_EXPECT(sched.backoff_ms() == 4000);

    // Success resets backoff back to 0.
    sched.mark_dispatched(7500);
    sched.mark_completed(true, 7600);
    PCHAT_EXPECT(sched.backoff_ms() == 0);
    PCHAT_EXPECT(sched.completed() == 1u);
    const std::string sj = sched.serialize_json();
    PCHAT_EXPECT(sj.find("\"completed\":1") != std::string::npos);
    PCHAT_EXPECT(sj.find("\"errors\":2") != std::string::npos);
  }

  // 3. M322: C ABI disk WAV ingestion -> encrypted voice bubble + async sync status JSON.
  {
    pchat_ios_engine_init();
    const auto wav = wm::rich_canvas::synthesize_pcm16_wav_tone(16000u, 650u, 440.0);
    std::error_code ec;
    const auto tmp =
        std::filesystem::temp_directory_path(ec) / "pchat_m321_recorded_mic_test.wav";
    {
      std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
      ofs.write(reinterpret_cast<const char *>(wav.data()),
                static_cast<std::streamsize>(wav.size()));
    }
    const std::size_t before = pchat_ios_bubble_count();
    PCHAT_EXPECT(pchat_ios_send_recorded_voice_wav(tmp.string().c_str()) == 1);
    std::filesystem::remove(tmp, ec);

    const std::size_t after = pchat_ios_bubble_count();
    PCHAT_EXPECT(after > before);
    const std::string last_b = pchat_ios_bubble_json(after - 1u);
    PCHAT_EXPECT(last_b.find("\"is_voice_note\":true") != std::string::npos);
    PCHAT_EXPECT(last_b.find("\"voice_duration_ms\":650") != std::string::npos);

    // Offline async sync enqueue safely returns 0 without blocking.
    PCHAT_EXPECT(pchat_ios_enqueue_async_sync() == 0);
    const std::string st = pchat_ios_async_sync_status_json();
    PCHAT_EXPECT(st.find("\"in_flight\":false") != std::string::npos);
  }

  return pchat::test::finish("m321_m322");
}
