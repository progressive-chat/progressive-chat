// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 285 + Milestone 286 (151st Headless C++26 CTest Suite):
//   * M285: Native Windows Win32 Owner-Draw GDI Message Bubbles, Dynamic shell32.dll
//           WM_DROPFILES + System Tray Balloon Notifications & Native Login Dialog
//   * M286: Voyage SDL3+Skia Interactive Matrix Login Overlay, MSC1772 Space Hierarchy
//           Drawer (`space_hierarchy_manager::nodes()`) & Disk Media LRU Base64 Bridge
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m285_m286;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.proto.matrix.client;
import pchat.proto.matrix.media;
import pchat.wm.layout;

using namespace pchat;

extern "C++" int main() {
  // 1. M285: Win32 backslash path drop sanitization & Owner-Draw Bubble JSON fields.
  {
    pchat_ios_engine_init();
    PCHAT_EXPECT(pchat_ios_drop_file("C:\\Users\\anton\\Pictures\\voyage_ui.png", 128000) == 1);
    const std::string dd = pchat_ios_dropped_files_json();
    PCHAT_EXPECT(dd.find("\"filename\":\"voyage_ui.png\"") != std::string::npos);
    PCHAT_EXPECT(dd.find("\"mimetype\":\"image/png\"") != std::string::npos);
    pchat_ios_clear_dropped_files();

    PCHAT_EXPECT(pchat_ios_bubble_count() > 0u);
    const std::string b0 = pchat_ios_bubble_json(0);
    PCHAT_EXPECT(b0.find("\"avatar_argb\":") != std::string::npos);
    PCHAT_EXPECT(b0.find("\"shield_level\":") != std::string::npos);
    PCHAT_EXPECT(b0.find("\"body\":") != std::string::npos);
  }

  // 2. M286: MSC1772 Space Hierarchy Manager `nodes()` getter driving Voyage Space Drawer.
  {
    core::chat_store cs;
    core::room_summary sp;
    sp.id = core::room_id{"!sp286:matrix.org"};
    sp.kind = core::room_kind::space;
    cs.rooms.push_back(sp);
    core::room_summary ch;
    ch.id = core::room_id{"!ch286:matrix.org"};
    ch.unread_count = 7u;
    cs.rooms.push_back(ch);

    proto::matrix::space_hierarchy_manager mgr;
    const std::size_t n = mgr.ingest_hierarchy_json(
        "!sp286:matrix.org",
        R"json({"rooms":[{"room_id":"!sp286:matrix.org","name":"Eng Space","room_type":"m.space","children_state":[{"type":"m.space.child","state_key":"!ch286:matrix.org","content":{"order":"01","via":["matrix.org"]}}]},{"room_id":"!ch286:matrix.org","name":"Core C++26","join_rule":"restricted","children_state":[]}]})json",
        &cs);
    PCHAT_EXPECT(n == 2u);
    PCHAT_EXPECT(mgr.nodes().size() == 2u);
    PCHAT_EXPECT(mgr.nodes().at("!sp286:matrix.org").is_space);
    PCHAT_EXPECT(mgr.nodes().at("!sp286:matrix.org").unread_count == 7u);
    PCHAT_EXPECT(mgr.nodes().at("!ch286:matrix.org").restricted);
  }

  // 3. M286: Disk Authenticated Media LRU Cache roundtrip (feeds Voyage & native image views).
  {
    const auto tmp = std::filesystem::temp_directory_path() / "pchat_m286_media_lru";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    proto::matrix::media::disk_authenticated_media_cache cache;
    PCHAT_EXPECT(cache.open(tmp, 1024u * 1024u));
    const std::array<std::uint8_t, 8> png_sig{0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    PCHAT_EXPECT(cache.put_verified_blob("mxc://matrix.org/demo286", png_sig, "image/png", true, true));
    const auto loaded = cache.get_cached_blob("mxc://matrix.org/demo286");
    PCHAT_EXPECT(loaded.has_value() && loaded->size() == 8u && (*loaded)[0] == 0x89u);
    std::filesystem::remove_all(tmp, ec);
  }

  return pchat::test::finish("m285_m286");
}
