// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 213 + Milestone 214 (115th Headless C++26 CTest Suite):
//   * M213: Hierarchical MSC1772 Nested Space Tree with Cascading Unread/Highlight
//           Aggregation, Collapse/Expand & Drag-Reorder (`space_tree_model`)
//   * M214: Interactive MatrixRTC/WebRTC Live Call Grid (Responsive 1x1/2x1/2x2/3x2
//           Layout, VAD Active-Speaker Detection, Simulcast Q/H/F Selector) + C ABI
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m213_m214;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.wm.layout;

using namespace pchat;

extern "C++" int main() {
  // 1. M213: Nested MSC1772 Space Tree + cascading unread/highlight aggregation + reorder.
  {
    core::chat_store st;
    core::space_node root_sp;
    root_sp.id = core::space_id{"!sp-root:matrix"};
    root_sp.name = "Engineering";
    root_sp.icon_label = "ENG";

    core::space_node child_sp;
    child_sp.id = core::space_id{"!sp-cpp:matrix"};
    child_sp.name = "C++26 Core";
    child_sp.icon_label = "C26";
    child_sp.parent = root_sp.id;

    core::space_node other_sp;
    other_sp.id = core::space_id{"!sp-radio:matrix"};
    other_sp.name = "Media";
    other_sp.icon_label = "RAD";

    st.spaces = {root_sp, child_sp, other_sp};

    core::room_summary r1;
    r1.id = core::room_id{"!r-root:matrix"};
    r1.name = "Announcements";
    r1.parent_spaces = {root_sp.id};
    r1.unread_count = 3u;
    r1.highlight_count = 1u;

    core::room_summary r2;
    r2.id = core::room_id{"!r-child:matrix"};
    r2.name = "Modules";
    r2.parent_spaces = {child_sp.id};
    r2.unread_count = 5u;
    r2.highlight_count = 2u;

    st.rooms = {r1, r2};

    wm::rich_canvas::space_tree_model tree;
    tree.rebuild(st);
    const auto &vis1 = tree.visible_items();
    PCHAT_EXPECT(vis1.size() == 3u);
    PCHAT_EXPECT(vis1[0].id == "!sp-root:matrix");
    PCHAT_EXPECT(vis1[0].depth == 0u);
    PCHAT_EXPECT(vis1[0].has_children);
    PCHAT_EXPECT(vis1[0].total_unread == 8u);
    PCHAT_EXPECT(vis1[0].total_highlights == 3u);
    PCHAT_EXPECT(vis1[1].id == "!sp-cpp:matrix");
    PCHAT_EXPECT(vis1[1].depth == 1u);
    PCHAT_EXPECT(vis1[1].total_unread == 5u);

    // Collapsing root hides child space while preserving cascaded badge totals.
    PCHAT_EXPECT(!tree.toggle_expand("!sp-root:matrix"));
    tree.rebuild(st);
    PCHAT_EXPECT(tree.visible_items().size() == 2u);
    PCHAT_EXPECT(tree.visible_items()[0].total_unread == 8u);
    PCHAT_EXPECT(!tree.visible_items()[0].expanded);

    // Drag-reorder moves Media ahead of Engineering.
    PCHAT_EXPECT(tree.move_space(2u, 0u));
    tree.rebuild(st);
    PCHAT_EXPECT(tree.visible_items()[0].id == "!sp-radio:matrix");
    const std::string tj = tree.serialize_json();
    PCHAT_EXPECT(tj.find("\"total_unread\":8") != std::string::npos);
  }

  // 2. M214: MatrixRTC/WebRTC Live Call Grid (1x1, 2x2, VAD active speaker, Simulcast Q/H/F).
  {
    wm::rich_canvas::call_grid_model grid;
    PCHAT_EXPECT(grid.simulcast_layer() == "h");
    PCHAT_EXPECT(grid.set_simulcast_layer("F"));
    PCHAT_EXPECT(grid.simulcast_layer() == "f");
    PCHAT_EXPECT(grid.simulcast_label() == "F 720p");
    PCHAT_EXPECT(!grid.set_simulcast_layer("invalid"));

    // 1x1 full-area tile check.
    const auto single = grid.compute_layout(
        {{"@anton:pchat", "Anton", false, true, false, -18.0f}}, {0.0f, 0.0f, 800.0f, 480.0f});
    PCHAT_EXPECT(single.size() == 1u);
    PCHAT_EXPECT(single[0].bounds.w > 700.0f);
    PCHAT_EXPECT(single[0].active_speaker);

    // 2x2 grid with muted loud peer ignored by VAD active-speaker detector.
    const std::vector<wm::rich_canvas::call_grid_participant> peers = {
        {"@muted:pchat", "MutedLoud", true, true, false, -5.0f},
        {"@alice:pchat", "Alice", false, true, false, -14.0f},
        {"@bob:pchat", "Bob", false, false, false, -26.0f},
        {"@carol:pchat", "Carol", false, true, true, -50.0f},
    };
    const auto tiles = grid.compute_layout(peers, {0.0f, 0.0f, 960.0f, 540.0f});
    PCHAT_EXPECT(tiles.size() == 4u);
    PCHAT_EXPECT(!tiles[0].active_speaker);
    PCHAT_EXPECT(tiles[1].active_speaker);
    PCHAT_EXPECT(!tiles[2].active_speaker);
    PCHAT_EXPECT(tiles[3].screen_sharing);
    // Top-left vs bottom-right non-overlapping geometry check.
    PCHAT_EXPECT(tiles[0].bounds.x + tiles[0].bounds.w < tiles[1].bounds.x);
    PCHAT_EXPECT(tiles[0].bounds.y + tiles[0].bounds.h < tiles[2].bounds.y);

    const std::string gj = grid.serialize_json(peers);
    PCHAT_EXPECT(gj.find("\"simulcast_layer\":\"f\"") != std::string::npos);
    PCHAT_EXPECT(gj.find("\"active_speaker\":\"@alice:pchat\"") != std::string::npos);
  }

  // 3. Shared C ABI bridge verification (`pchat_ios_space_tree_json` & call grid Simulcast).
  {
    pchat_ios_engine_init();
    const std::string stj = pchat_ios_space_tree_json();
    PCHAT_EXPECT(stj.find("\"total_spaces\":") != std::string::npos);
    PCHAT_EXPECT(pchat_ios_call_set_simulcast("q") == 1);
    PCHAT_EXPECT(pchat_ios_call_set_simulcast("zzz") == 0);
    const std::string cgj = pchat_ios_call_grid_json();
    PCHAT_EXPECT(cgj.find("\"simulcast_layer\":\"q\"") != std::string::npos);
    PCHAT_EXPECT(cgj.find("\"tile_count\":1") != std::string::npos);
  }

  return pchat::test::finish("m213_m214");
}
