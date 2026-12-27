// SPDX-License-Identifier: AGPL-3.0-only
// M345-M346 tests: 10/10 Universal UX Engine -- Clean/Pro/Agent experience modes,
// active room header view, live sidebar room filter, structured reply quotes,
// color-coded diff_lines inside bubbles, smart scroll non-jumping state,
// and zero-raw-JSON human summaries + Agent Workbench text across all tabs.
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m345_m346;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.wm.layout;

extern "C++" int main() {
  using namespace pchat;

  // 1. M345: Experience modes (Clean / Pro / Agent) & chrome density policy.
  {
    using mode_t = wm::rich_canvas::ui_experience_mode;
    const auto p_clean = wm::rich_canvas::chrome_policy_for(mode_t::clean);
    const auto p_pro = wm::rich_canvas::chrome_policy_for(mode_t::pro);
    const auto p_agent = wm::rich_canvas::chrome_policy_for(mode_t::agent);
    PCHAT_EXPECT(!p_clean.show_advanced_chrome && !p_clean.show_bubble_hover_bar &&
                 !p_clean.show_radio_by_default && p_clean.max_top_bar_buttons <= 4u);
    PCHAT_EXPECT(p_pro.show_spaces_rail && p_pro.show_advanced_chrome &&
                 !p_pro.show_workbench_drawer && !p_pro.show_radio_by_default);
    PCHAT_EXPECT(p_agent.show_workbench_drawer && p_agent.show_agent_context_strip &&
                 !p_agent.show_radio_by_default);

    const auto d_clean = wm::rich_canvas::compute_top_bar_diet_for_mode(1280.0f, false, mode_t::clean);
    const auto d_pro = wm::rich_canvas::compute_top_bar_diet_for_mode(1280.0f, false, mode_t::pro);
    PCHAT_EXPECT(d_clean.primary_visible_count <= 4u);
    PCHAT_EXPECT(d_pro.primary_visible_count == 6u);
  }

  // 2. M345: Smart scroll state prevents yanking users reading older history.
  {
    wm::rich_canvas::smart_scroll_state sc;
    sc.on_room_changed(10u);
    const auto d1 = sc.on_timeline_updated(11u, false);
    PCHAT_EXPECT(d1.should_scroll_to_bottom && !d1.show_jump_pill && d1.unread_below == 0u);

    sc.on_viewport_scrolled(false);  // User scrolled up to read history.
    const auto d2 = sc.on_timeline_updated(14u, false);
    PCHAT_EXPECT(!d2.should_scroll_to_bottom && d2.show_jump_pill && d2.unread_below == 3u);

    // Sending a message always snaps cleanly back to bottom.
    const auto d3 = sc.on_timeline_updated(15u, true);
    PCHAT_EXPECT(d3.should_scroll_to_bottom && !d3.show_jump_pill && d3.unread_below == 0u);
  }

  // 3. M345: Structured reply quotes & diff_lines inside native_bubble_cell.
  {
    std::vector<core::timeline_event> evs;
    core::timeline_event e1;
    e1.id = core::event_id{"$orig1"};
    e1.sender = core::user_id{"@alice:matrix.org"};
    e1.sender_display_name = "Alice";
    e1.body = "Can you patch the renderer?";
    evs.push_back(e1);

    core::timeline_event e2;
    e2.id = core::event_id{"$rep2"};
    e2.sender = core::user_id{"@agent:local"};
    e2.sender_display_name = "Codex Agent";
    e2.reply_to = core::event_id{"$orig1"};
    e2.body = "--- a/src/ui/window.cc\n+++ b/src/ui/window.cc\n@@ -1,2 +1,2 @@\n keep\n-old\n+new\n";
    evs.push_back(e2);

    const auto cells = wm::rich_canvas::build_native_bubble_cells(evs);
    PCHAT_EXPECT(cells.size() == 2u);
    PCHAT_EXPECT(cells[1].reply_preview_sender == "Alice");
    PCHAT_EXPECT(cells[1].reply_preview_snippet == "Can you patch the renderer?");
    PCHAT_EXPECT(cells[1].has_diff_card && cells[1].diff_lines.size() == 3u);
    PCHAT_EXPECT(cells[1].diff_lines[1] == "-old" && cells[1].diff_lines[2] == "+new");
    const std::string j = wm::rich_canvas::serialize_native_bubble_cell_json(cells[1]);
    PCHAT_EXPECT(j.find("\"reply_preview_sender\":\"Alice\"") != std::string::npos);
    PCHAT_EXPECT(j.find("\"diff_lines\":[") != std::string::npos);
  }

  // 4. M346: C ABI ui_mode, live room filter, active room header & zero-JSON workbench/summaries.
  {
    pchat_ios_engine_init();
    PCHAT_EXPECT(std::string(pchat_ios_ui_mode()) == "clean");
    PCHAT_EXPECT(std::string(pchat_ios_cycle_ui_mode()) == "pro");
    PCHAT_EXPECT(std::string(pchat_ios_cycle_ui_mode()) == "agent");
    PCHAT_EXPECT(std::string(pchat_ios_cycle_ui_mode()) == "clean");
    PCHAT_EXPECT(pchat_ios_set_ui_mode("agent") == 1);
    PCHAT_EXPECT(std::string(pchat_ios_ui_mode()) == "agent");

    const std::string hdr = pchat_ios_active_room_header_json();
    PCHAT_EXPECT(hdr.find("\"title\":") != std::string::npos);
    PCHAT_EXPECT(hdr.find("\"ui_mode\":\"agent\"") != std::string::npos);
    PCHAT_EXPECT(hdr.find("\"e2ee_label\":") != std::string::npos);

    const std::size_t total_rooms = pchat_ios_room_count();
    PCHAT_EXPECT(total_rooms > 0u);
    pchat_ios_set_sidebar_filter("zzz_nonexistent_room_999");
    PCHAT_EXPECT(pchat_ios_room_count() == 0u);
    PCHAT_EXPECT(std::string(pchat_ios_sidebar_filter()) == "zzz_nonexistent_room_999");
    pchat_ios_set_sidebar_filter("");
    PCHAT_EXPECT(pchat_ios_room_count() == total_rooms);

    for (const char *k :
         {"hitl", "sync", "e2ee", "doctor", "files", "space_tree", "quick_switch", "preferences"}) {
      const std::string s = pchat_ios_human_summary(k);
      PCHAT_EXPECT(!s.empty());
      PCHAT_EXPECT(s.find('{') == std::string::npos);
    }
    for (const char *tab : {"files", "diff", "agent", "room", "browser"}) {
      const std::string wt = pchat_ios_agent_workbench_text(tab);
      PCHAT_EXPECT(!wt.empty());
      PCHAT_EXPECT(wt.find('{') == std::string::npos);
    }
    (void)pchat_ios_set_ui_mode("clean");
  }

  return pchat::test::finish("m345_m346");
}
