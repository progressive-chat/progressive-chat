// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 221 + Milestone 222 (119th Headless C++26 CTest Suite):
//   * M221: Interactive Skia Call Video-Grid Overlay (VAD Active-Speaker Ring + Q/H/F Simulcast)
//           & Cascading Nested Spaces Unread/Highlight Rail Badges
//   * M222: Live Timeline Search Jump (`compute_event_scroll_offset` clamped jump-to-event)
module;
#include "tests.h"

export module pchat.test.m221_m222;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.wm.layout;

using namespace pchat;

extern "C++" int main() {
  // 1. M221: Cascading Space Rail badges & Call Grid overlay tile geometry.
  {
    core::chat_store st;
    core::space_node root_sp;
    root_sp.id = core::space_id{"!sp-all:ex"};
    root_sp.name = "All";
    root_sp.icon_label = "ALL";
    core::space_node nested_sp;
    nested_sp.id = core::space_id{"!sp-sub:ex"};
    nested_sp.name = "Sub";
    nested_sp.icon_label = "SUB";
    nested_sp.parent = root_sp.id;
    st.spaces = {root_sp, nested_sp};

    core::room_summary rm;
    rm.id = core::room_id{"!rm:ex"};
    rm.parent_spaces = {nested_sp.id};
    rm.unread_count = 6u;
    rm.highlight_count = 2u;
    st.rooms = {rm};

    wm::rich_canvas::space_tree_model tree;
    tree.rebuild(st);
    PCHAT_EXPECT(tree.visible_items().size() == 2u);
    PCHAT_EXPECT(tree.visible_items()[0].depth == 0u && tree.visible_items()[0].total_unread == 6u &&
                 tree.visible_items()[0].total_highlights == 2u);
    PCHAT_EXPECT(tree.visible_items()[1].depth == 1u && tree.visible_items()[1].total_unread == 6u);

    wm::rich_canvas::call_grid_model grid;
    const auto tiles = grid.compute_layout(
        {{"@u1:ex", "U1", false, true, false, -19.0f},
         {"@u2:ex", "U2", false, false, true, -48.0f}},
        {16.0f, 44.0f, 560.0f, 280.0f});
    PCHAT_EXPECT(tiles.size() == 2u);
    PCHAT_EXPECT(tiles[0].active_speaker && !tiles[1].active_speaker);
    PCHAT_EXPECT(tiles[1].screen_sharing);
  }

  // 2. M222: Exact clamped scroll jump to searched timeline event (`compute_event_scroll_offset`).
  {
    std::vector<core::timeline_event> tl;
    for (int i = 0; i < 20; ++i) {
      core::timeline_event ev;
      ev.id = core::event_id{"$ev-" + std::to_string(i)};
      ev.body = "Message #" + std::to_string(i);
      tl.push_back(std::move(ev));
    }
    const auto latest_off = wm::rich_canvas::compute_event_scroll_offset(tl, "$ev-19", 8u);
    PCHAT_EXPECT(latest_off.has_value() && *latest_off == 0u);
    const auto mid_off = wm::rich_canvas::compute_event_scroll_offset(tl, "$ev-14", 8u);
    PCHAT_EXPECT(mid_off.has_value() && *mid_off == 5u);
    const auto oldest_off = wm::rich_canvas::compute_event_scroll_offset(tl, "$ev-0", 8u);
    PCHAT_EXPECT(oldest_off.has_value() && *oldest_off == 12u);  // clamped at 20 - 8
    PCHAT_EXPECT(!wm::rich_canvas::compute_event_scroll_offset(tl, "$missing", 8u).has_value());
  }

  return pchat::test::finish("m221_m222");
}
