// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 309 + Milestone 310 (163rd Headless C++26 CTest Suite):
//   * M309: Cross-Platform Native Preferences / Settings Model (`native_preferences_model`:
//           Appearance, E2EE & Devices, Privacy & Media EXIF/Read-Receipts, Notifications DND)
//           + Shared C ABI (`pchat_ios_preferences_json`, `pchat_ios_preferences_set`)
//   * M310: Native macOS `Cmd+,` `NSPanel` Preferences, iOS Preferences Sheet, Win32 `Ctrl+,`
//           Preferences Dialog & Voyage SDL3+Skia Live Sync Pill + Pinned Bar Parity
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m309_m310;

import std;
import pchat.wm.layout;

using namespace pchat;

extern "C++" int main() {
  // 1. M309: Direct `native_preferences_model` validation & serialization.
  {
    wm::rich_canvas::native_preferences_model pm;
    PCHAT_EXPECT(pm.strip_exif() && !pm.dnd() && pm.auto_encrypt_dms());
    PCHAT_EXPECT(pm.language() == "en" && pm.push_provider() == "unifiedpush" &&
                 !pm.allow_nonfree_push());
    PCHAT_EXPECT(!pm.apply_setting("surface_mode", "neon_invalid"));
    PCHAT_EXPECT(!pm.apply_setting("language", "zz"));
    PCHAT_EXPECT(!pm.apply_setting("push_provider", "fcm"));  // non-free blocked by default
    PCHAT_EXPECT(pm.apply_setting("allow_nonfree_push", "true"));
    PCHAT_EXPECT(pm.apply_setting("push_provider", "fcm") && pm.push_provider() == "fcm");
    PCHAT_EXPECT(pm.apply_setting("allow_nonfree_push", "false"));
    PCHAT_EXPECT(pm.push_provider() == "unifiedpush");  // reverts to FOSS default
    PCHAT_EXPECT(pm.apply_setting("language", "de") && pm.language() == "de");
    PCHAT_EXPECT(pm.apply_setting("language", "cycle") && pm.language() == "ru");
    PCHAT_EXPECT(pm.apply_setting("surface_mode", "oled"));
    PCHAT_EXPECT(pm.apply_setting("keymap", "vim"));
    PCHAT_EXPECT(pm.apply_setting("read_receipt_mode", "off"));
    PCHAT_EXPECT(pm.apply_setting("strip_exif", "toggle"));
    PCHAT_EXPECT(pm.apply_setting("block_unverified", "true"));
    PCHAT_EXPECT(!pm.strip_exif() && pm.block_unverified());
    const std::string j = pm.serialize_json();
    PCHAT_EXPECT(j.find("\"surface_mode\":\"oled\"") != std::string::npos);
    PCHAT_EXPECT(j.find("\"keymap\":\"vim\"") != std::string::npos);
    PCHAT_EXPECT(j.find("\"language\":\"ru\"") != std::string::npos);
    PCHAT_EXPECT(j.find("\"push_provider\":\"unifiedpush\"") != std::string::npos);
    PCHAT_EXPECT(j.find("\"allow_nonfree_push\":false") != std::string::npos);
    PCHAT_EXPECT(j.find("\"read_receipt_mode\":\"off\"") != std::string::npos);
    PCHAT_EXPECT(j.find("\"block_unverified\":true") != std::string::npos);
  }

  // 2. M309-M310: Shared C ABI live propagation to runtime EXIF strip, MSC2285 RR, Keymap, Push & 5 Locales!
  {
    pchat_ios_engine_init();
    const std::string p0 = pchat_ios_preferences_json();
    PCHAT_EXPECT(p0.find("\"strip_exif\":true") != std::string::npos);
    PCHAT_EXPECT(p0.find("\"push_provider\":\"unifiedpush\"") != std::string::npos);
    PCHAT_EXPECT(p0.find("\"allow_nonfree_push\":false") != std::string::npos);

    const std::string p1 = pchat_ios_preferences_set("dnd", "true");
    PCHAT_EXPECT(p1.find("\"dnd\":true") != std::string::npos);
    PCHAT_EXPECT(std::string(pchat_ios_pending_notifications_json()).find("\"dnd\":true") !=
                 std::string::npos);

    const std::string p2 = pchat_ios_preferences_set("keymap", "vim");
    PCHAT_EXPECT(p2.find("\"keymap\":\"vim\"") != std::string::npos);
    PCHAT_EXPECT(std::string(pchat_ios_keymap_label()) == "VIM");

    const std::string p3 = pchat_ios_preferences_set("read_receipt_mode", "off");
    PCHAT_EXPECT(p3.find("\"read_receipt_mode\":\"off\"") != std::string::npos);

    const std::string p4 = pchat_ios_preferences_set("strip_exif", "toggle");
    PCHAT_EXPECT(p4.find("\"strip_exif\":false") != std::string::npos);

    // 5-locale C ABI cycling: en -> de -> ru -> es -> fr -> en
    (void)pchat_ios_preferences_set("language", "en");
    PCHAT_EXPECT(std::string(pchat_ios_current_language()) == "en");
    for (const char *expected : {"de", "ru", "es", "fr", "en"}) {
      PCHAT_EXPECT(std::string(pchat_ios_cycle_language()) == expected);
      PCHAT_EXPECT(std::string(pchat_ios_current_language()) == expected);
    }

    // FOSS UnifiedPush default + optional non-free opt-in via C ABI
    const std::string p5 = pchat_ios_preferences_set("push_provider", "fcm");
    PCHAT_EXPECT(p5.find("\"push_provider\":\"unifiedpush\"") != std::string::npos);
    const std::string p6 = pchat_ios_preferences_set("allow_nonfree_push", "true");
    PCHAT_EXPECT(p6.find("\"allow_nonfree_push\":true") != std::string::npos);
    const std::string p7 = pchat_ios_preferences_set("push_provider", "fcm");
    PCHAT_EXPECT(p7.find("\"push_provider\":\"fcm\"") != std::string::npos);
    const std::string p8 = pchat_ios_preferences_set("allow_nonfree_push", "false");
    PCHAT_EXPECT(p8.find("\"allow_nonfree_push\":false") != std::string::npos);
    PCHAT_EXPECT(p8.find("\"push_provider\":\"unifiedpush\"") != std::string::npos);

    (void)pchat_ios_preferences_set("dnd", "false");
    (void)pchat_ios_preferences_set("strip_exif", "true");
  }

  return pchat::test::finish("m309_m310");
}
