// SPDX-License-Identifier: AGPL-3.0-only
// M317-M318 tests: Voyage Skia Top-Bar Diet (max 6 primary buttons + expandable Tools Tray),
// Zero-JSON human-readable native panel summaries (Preferences, Connect, Room Settings, Call,
// Pinned/Members, Attachments), and Clipboard PNG image staging -> E2EE upload.
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m317_m318;

import std;
import pchat.crypto.primitives;
import pchat.wm.layout;

extern "C++" int main() {
  using namespace pchat;

  // 1. M317: Voyage Skia Top-Bar Diet (never > 6 primary buttons; clean mobile fallback).
  {
    const auto wide_closed = wm::rich_canvas::compute_top_bar_diet(1440.0f, false);
    PCHAT_EXPECT(wide_closed.primary_visible_count == 6u);
    PCHAT_EXPECT(wide_closed.show_cmd_k && wide_closed.show_find && wide_closed.show_call &&
                 wide_closed.show_e2ee && wide_closed.show_more && wide_closed.show_theme);
    PCHAT_EXPECT(!wide_closed.tray_visible);

    const auto wide_open = wm::rich_canvas::compute_top_bar_diet(1440.0f, true);
    PCHAT_EXPECT(wide_open.primary_visible_count == 6u);
    PCHAT_EXPECT(wide_open.tray_visible);
    PCHAT_EXPECT(wide_open.tray_w >= 300.0f && wide_open.tray_y == 46.0f);

    const auto narrow = wm::rich_canvas::compute_top_bar_diet(360.0f, false);
    PCHAT_EXPECT(narrow.primary_visible_count == 2u);
    PCHAT_EXPECT(narrow.show_more && narrow.show_theme);
    PCHAT_EXPECT(!narrow.show_cmd_k && !narrow.show_find);
  }

  // 2. M317-M318: Zero Raw JSON in human-readable native panel summaries.
  {
    pchat_ios_engine_init();
    (void)pchat_ios_multi_connect_apply("irc", "irc.libera.chat", "voyager", "s3cr3t",
                                        "#progressive");
    (void)pchat_ios_preferences_set("strip_exif", "true");
    (void)pchat_ios_preferences_set("read_receipt_mode", "private");

    static constexpr const char *kPanels[] = {
        "preferences", "connect", "room_settings", "call", "pinned_members", "attachments"};
    for (const char *kind : kPanels) {
      const char *raw = pchat_ios_human_summary(kind);
      PCHAT_EXPECT(raw != nullptr);
      const std::string s(raw ? raw : "");
      PCHAT_EXPECT(!s.empty());
      PCHAT_EXPECT(s.front() != '{');
      PCHAT_EXPECT(s.find("{\"") == std::string::npos);
    }

    const std::string pref_s = pchat_ios_human_summary("preferences");
    PCHAT_EXPECT(pref_s.find("Appearance:") != std::string::npos);
    PCHAT_EXPECT(pref_s.find("Privacy & Media:") != std::string::npos);
    PCHAT_EXPECT(pref_s.find("Strip EXIF/GPS=ON") != std::string::npos);

    const std::string conn_s = pchat_ios_human_summary("connect");
    PCHAT_EXPECT(conn_s.find("IRCv3: voyager@irc.libera.chat") != std::string::npos);
    PCHAT_EXPECT(conn_s.find("s3cr3t") == std::string::npos);

    const std::string rs_s = pchat_ios_human_summary("room_settings");
    PCHAT_EXPECT(rs_s.find("Room:") != std::string::npos);
    PCHAT_EXPECT(rs_s.find("Device Shield:") != std::string::npos);

    const std::string pm_s = pchat_ios_human_summary("pinned_members");
    PCHAT_EXPECT(pm_s.find("Pinned Messages") != std::string::npos);
    PCHAT_EXPECT(pm_s.find("Room Members") != std::string::npos);
  }

  // 3. M318: Clipboard PNG image validation, temp-file staging, and live E2EE send.
  {
    pchat_ios_clear_dropped_files();
    PCHAT_EXPECT(pchat_ios_stage_clipboard_png_base64("bm90LWEtcG5n", "bad.png") == 0);

    static constexpr std::array<std::uint8_t, 69> kSamplePng = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48,
        0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x02, 0x00, 0x00,
        0x00, 0x90, 0x77, 0x53, 0xDE, 0x00, 0x00, 0x00, 0x0C, 0x49, 0x44, 0x41, 0x54, 0x78,
        0x9C, 0x63, 0x60, 0xD8, 0x73, 0x05, 0x00, 0x02, 0x50, 0x01, 0x91, 0xDD, 0x57, 0x0E,
        0x45, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};
    const std::string png_b64 = crypto::base64_encode(kSamplePng, true);
    PCHAT_EXPECT(pchat_ios_stage_clipboard_png_base64(png_b64.c_str(), "clipboard_test.png") == 1);

    const std::string dropped = pchat_ios_dropped_files_json();
    PCHAT_EXPECT(dropped.find("clipboard_test.png") != std::string::npos);
    PCHAT_EXPECT(dropped.find("image/png") != std::string::npos);

    const std::string att_sum = pchat_ios_human_summary("attachments");
    PCHAT_EXPECT(att_sum.find("clipboard_test.png") != std::string::npos);
    PCHAT_EXPECT(att_sum.find("AES-256-CTR E2EE") != std::string::npos);

    const std::string sent = pchat_ios_send_staged_files("pasted screenshot");
    PCHAT_EXPECT(sent.find("\"sent_count\":1") != std::string::npos);
    PCHAT_EXPECT(sent.find("mxc://") != std::string::npos);
  }

  return pchat::test::finish("m317_m318");
}
