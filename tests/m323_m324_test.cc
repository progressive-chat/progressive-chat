// SPDX-License-Identifier: AGPL-3.0-only
// M323-M324 tests: Backend flows for real non-blocking native macOS NSPanels (Command Palette,
// Live Search & Jump, Multi-Protocol Connect Form) & iOS UIKit native sheets (Preferences
// UISwitch/UISegmentedControl & Search UISearchBar/UITableView).
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m323_m324;

import std;

extern "C++" int main() {
  pchat_ios_engine_init();

  // 1. Live Command Palette fuzzy query + jump flow (backing macOS Cmd+K NSPanel & Win32 Ctrl+K).
  {
    const std::string all_qs = pchat_ios_quick_switch_json("");
    PCHAT_EXPECT(all_qs.find("\"hits\":[") != std::string::npos);
    const std::string help_qs = pchat_ios_quick_switch_json("/help");
    PCHAT_EXPECT(help_qs.find("/help") != std::string::npos);
    PCHAT_EXPECT(pchat_ios_quick_switch("Progressive") != nullptr);
  }

  // 2. Live Search-As-You-Type & Bubble Index Jump (backing macOS Cmd+F NSPanel & iOS SearchSheet).
  {
    pchat_ios_submit_input("M323 unique searchable payload alpha-voyage");
    const std::string room_hits = pchat_ios_search_global_json("alpha-voyage", 0);
    PCHAT_EXPECT(room_hits.find("\"hits\":[") != std::string::npos);
    PCHAT_EXPECT(room_hits.find("alpha-voyage") != std::string::npos);
    PCHAT_EXPECT(room_hits.find("\"bubble_index\":") != std::string::npos);

    const std::string all_hits = pchat_ios_search_global_json("alpha-voyage", 1);
    PCHAT_EXPECT(all_hits.find("alpha-voyage") != std::string::npos);
  }

  // 3. Native Preferences UISwitch & UISegmentedControl settings roundtrip (macOS/iOS/Win32).
  {
    (void)pchat_ios_preferences_set("strip_exif", "false");
    (void)pchat_ios_preferences_set("dnd", "true");
    (void)pchat_ios_preferences_set("block_unverified", "true");
    (void)pchat_ios_preferences_set("read_receipt_mode", "off");
    (void)pchat_ios_preferences_set("keymap", "vim");
    const std::string pj = pchat_ios_preferences_json();
    PCHAT_EXPECT(pj.find("\"strip_exif\":false") != std::string::npos);
    PCHAT_EXPECT(pj.find("\"dnd\":true") != std::string::npos);
    PCHAT_EXPECT(pj.find("\"block_unverified\":true") != std::string::npos);
    PCHAT_EXPECT(pj.find("\"read_receipt_mode\":\"off\"") != std::string::npos);
    PCHAT_EXPECT(pj.find("\"keymap\":\"vim\"") != std::string::npos);
    const std::string sum = pchat_ios_human_summary("preferences");
    PCHAT_EXPECT(sum.find("Strip EXIF/GPS=OFF") != std::string::npos);
    PCHAT_EXPECT(sum.find("Do Not Disturb=ON") != std::string::npos);
    (void)pchat_ios_preferences_set("strip_exif", "true");
    (void)pchat_ios_preferences_set("dnd", "false");
    (void)pchat_ios_preferences_set("read_receipt_mode", "private");
  }

  // 4. Multi-Protocol Connect Panel with secret redaction (IRCv3/XMPP/AI/Proxy).
  {
    const std::string irc_j = pchat_ios_multi_connect_apply(
        "irc", "irc.oftc.net", "pchat_dev", "super-secret-sasl", "#cpp26");
    PCHAT_EXPECT(irc_j.find("irc.oftc.net") != std::string::npos);
    PCHAT_EXPECT(irc_j.find("super-secret-sasl") == std::string::npos);
    const std::string sum = pchat_ios_human_summary("connect");
    PCHAT_EXPECT(sum.find("pchat_dev@irc.oftc.net") != std::string::npos);
    PCHAT_EXPECT(sum.find("super-secret-sasl") == std::string::npos);
  }

  return pchat::test::finish("m323_m324");
}
