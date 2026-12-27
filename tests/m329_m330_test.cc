// SPDX-License-Identifier: AGPL-3.0-only
// M329-M330 tests: Attachment Preview Strip (per-file remove, EXIF/E2EE badge, base64 image
// thumbnail preview) and raw PCM16 microphone sample WAV encoding -> 24-bar MSC3246 voice note.
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m329_m330;

import std;
import pchat.crypto.primitives;
import pchat.wm.layout;

extern "C++" int main() {
  using namespace pchat;

  // 1. M329: Attachment preview strip with per-file remove & real PNG base64 thumbnail.
  {
    pchat_ios_engine_init();
    pchat_ios_clear_dropped_files();
    (void)pchat_ios_preferences_set("strip_exif", "true");

    static constexpr std::array<std::uint8_t, 69> kSamplePng = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48,
        0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x02, 0x00, 0x00,
        0x00, 0x90, 0x77, 0x53, 0xDE, 0x00, 0x00, 0x00, 0x0C, 0x49, 0x44, 0x41, 0x54, 0x78,
        0x9C, 0x63, 0x60, 0xD8, 0x73, 0x05, 0x00, 0x02, 0x50, 0x01, 0x91, 0xDD, 0x57, 0x0E,
        0x45, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};
    const std::string b64 = crypto::base64_encode(kSamplePng, true);
    PCHAT_EXPECT(pchat_ios_stage_clipboard_png_base64(b64.c_str(), "preview_one.png") == 1);
    PCHAT_EXPECT(pchat_ios_drop_file("notes_two.txt", 2048u) == 1);

    const std::string strip = pchat_ios_attachment_preview_strip_json();
    PCHAT_EXPECT(strip.find("\"count\":2") != std::string::npos);
    PCHAT_EXPECT(strip.find("preview_one.png") != std::string::npos);
    PCHAT_EXPECT(strip.find("EXIF Stripped | E2EE") != std::string::npos);
    PCHAT_EXPECT(strip.find("\"thumb_b64\":\"iVBORw0KGgo") != std::string::npos);

    // Per-file remove removes index 0, leaving notes_two.txt.
    PCHAT_EXPECT(pchat_ios_remove_dropped_file(0u) == 1);
    const std::string after = pchat_ios_attachment_preview_strip_json();
    PCHAT_EXPECT(after.find("\"count\":1") != std::string::npos);
    PCHAT_EXPECT(after.find("notes_two.txt") != std::string::npos);
    PCHAT_EXPECT(pchat_ios_remove_dropped_file(5u) == 0);
    pchat_ios_clear_dropped_files();
  }

  // 2. M330: Raw PCM16 microphone sample buffer -> RIFF/WAVE -> 24-bar MSC3246 E2EE voice note.
  {
    std::vector<std::int16_t> pcm(8000u, 0);
    for (std::size_t i = 0; i < pcm.size(); ++i) {
      const double t = static_cast<double>(i) / 16000.0;
      pcm[i] = static_cast<std::int16_t>(18000.0 * std::sin(6.283185307179586 * 440.0 * t));
    }
    const auto wav = wm::rich_canvas::encode_pcm16_samples_to_wav(pcm, 16000u);
    PCHAT_EXPECT(wav.size() == 44u + pcm.size() * 2u);
    std::uint32_t dur_ms = 0u;
    const auto bars = wm::rich_canvas::extract_pcm16_wav_waveform_24(wav, dur_ms);
    PCHAT_EXPECT(bars.size() == 24u);
    PCHAT_EXPECT(dur_ms == 500u);

    const std::size_t before = pchat_ios_bubble_count();
    PCHAT_EXPECT(pchat_ios_send_recorded_pcm16_samples(pcm.data(), pcm.size(), 16000u) == 1);
    const std::size_t after = pchat_ios_bubble_count();
    PCHAT_EXPECT(after > before);
    const std::string bj = pchat_ios_bubble_json(after - 1u);
    PCHAT_EXPECT(bj.find("\"is_voice_note\":true") != std::string::npos);
    PCHAT_EXPECT(bj.find("\"voice_duration_ms\":500") != std::string::npos);
  }

  return pchat::test::finish("m329_m330");
}
