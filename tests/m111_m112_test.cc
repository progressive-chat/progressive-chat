// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 111 + Milestone 112 (64th Headless C++26 CTest Suite):
//   * M111: Voyage UI Rich Canvas headless models (`pchat::wm::rich_canvas`: collapsible Agent
//           Thinking & Tool-Call Trace Cards with clickable Approve/Always/Deny HITL hit-boxes,
//           18-palette line-numbered Voyage Code Block layout, Context Window Ring Meter &
//           harness/cost strip, `rich_canvas_state`, and `/canvas` slash commands)
//   * M112: Interactive Quasi-WM Drag-Resize Dividers, Pane/Tab Hit-Testing, Tab Closing,
//           Double-Click Focus/Zoom, Drop-Zone Drag-to-Split (`left|right|top|bottom|center_tab`),
//           Unified 4-Index Quick-Switcher (`Cmd/Ctrl+K` across rooms, commands, code symbols,
//           browser tabs via `/quick-switch`), `/doctor` telemetry, `/` autocomplete, and C ABI
//           (`pchat_ios_quick_switch_json`, `pchat_ios_canvas_status_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m111_m112;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.rich_text;
import pchat.core.autocomplete;
import pchat.wm.layout;
import pchat.agent.workspace;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // 1. M111: Collapsible Agent Thinking & Tool-Call Trace Card + Inline HITL Hit-Testing
  {
    core::timeline_event ev;
    ev.id = core::event_id{"$agent-111"};
    ev.room = core::room_id{"agent:pchat-core"};
    ev.kind = core::message_kind::agent_response;
    ev.body = "Inspecting workspace:\n```cpp\nexport module demo;\nint main() { return 0; }\n```";
    core::agent_turn_meta meta;
    meta.model_id = "claude-sonnet-4";
    meta.harness_profile = "Progressive-Ultra";
    meta.thinking_text = "Checking Cordis boundary and C++26 module exports before editing.";
    meta.thinking_ms = 2400;
    meta.tool_calls.push_back({"c1", "read_file", "src/wm/layout.cc", "690 lines", 12, true});
    meta.tool_calls.push_back({"c2", "apply_patch", "src/wm/layout.cc", "awaiting HITL", 0, true});
    ev.agent_meta = meta;

    const wm::rect area{10.0f, 20.0f, 500.0f, 120.0f};
    const auto card = wm::rich_canvas::build_thinking_card(
        ev, true, true, "apply_patch", "WORKSPACE WRITE", area);
    PCHAT_EXPECT(card.header_summary.find("Thought 2.4s") != std::string::npos);
    PCHAT_EXPECT(card.header_summary.find("2 tool(s)") != std::string::npos);
    PCHAT_EXPECT(card.tool_lines.size() == 2u);
    PCHAT_EXPECT(card.hit_test(card.toggle_hit.x + 5.0f, card.toggle_hit.y + 5.0f) ==
                 wm::rich_canvas::trace_card_action::toggle_collapse);
    PCHAT_EXPECT(card.hit_test(card.approve_hit.x + 5.0f, card.approve_hit.y + 5.0f) ==
                 wm::rich_canvas::trace_card_action::approve);
    PCHAT_EXPECT(card.hit_test(card.always_hit.x + 5.0f, card.always_hit.y + 5.0f) ==
                 wm::rich_canvas::trace_card_action::always_allow);
    PCHAT_EXPECT(card.hit_test(card.deny_hit.x + 5.0f, card.deny_hit.y + 5.0f) ==
                 wm::rich_canvas::trace_card_action::deny);
    PCHAT_EXPECT(card.hit_test(0.0f, 0.0f) == wm::rich_canvas::trace_card_action::none);

    // 18-palette line-numbered Voyage Code Block
    const auto code = wm::rich_canvas::build_code_block_card(
        ev.body, core::rich_text::syntax_palette_id::gruvbox, 480.0f);
    PCHAT_EXPECT(code.has_value());
    if (code) {
      PCHAT_EXPECT(code->language == "cpp");
      PCHAT_EXPECT(code->palette_name == "Gruvbox");
      PCHAT_EXPECT(code->lines.size() == 2u);
      PCHAT_EXPECT(code->lines[0].line_number == 1u && code->lines[1].line_number == 2u);
      PCHAT_EXPECT(!code->lines[0].spans.empty());
      PCHAT_EXPECT(code->format_numbered_preview().find("1: export module demo;") !=
                   std::string::npos);
    }

    // Context Window Ring Meter severity thresholds & compaction hint
    const auto m_ok = wm::rich_canvas::compute_context_meter(
        32000, 128000, "Antigravity", "claude-sonnet-4", 0.12);
    PCHAT_EXPECT(m_ok.percent == 25 && m_ok.severity == wm::rich_canvas::context_severity::ok &&
                 !m_ok.compaction_recommended);
    PCHAT_EXPECT(m_ok.compact_label.find("25%") != std::string::npos &&
                 m_ok.compact_label.find("$0.12") != std::string::npos);

    const auto m_warn = wm::rich_canvas::compute_context_meter(
        102400, 128000, "Claude-Style", "claude-sonnet-4", 1.05);
    PCHAT_EXPECT(m_warn.percent == 80 && m_warn.severity == wm::rich_canvas::context_severity::warn &&
                 m_warn.compaction_recommended);
    PCHAT_EXPECT(m_warn.compact_label.find("[Compact!]") != std::string::npos);

    const auto m_crit = wm::rich_canvas::compute_context_meter(
        120000, 128000, "Progressive-Ultra", "gpt-5", 2.50);
    PCHAT_EXPECT(m_crit.severity == wm::rich_canvas::context_severity::critical);

    // State toggle & 18-palette cycling
    wm::rich_canvas::rich_canvas_state st;
    PCHAT_EXPECT(st.toggle_card("$agent-111") == true);
    PCHAT_EXPECT(st.is_expanded("$agent-111") == true);
    PCHAT_EXPECT(st.toggle_card("$agent-111") == false);
    PCHAT_EXPECT(st.set_palette_by_name("catppuccin"));
    PCHAT_EXPECT(st.palette_name() == "Catppuccin");
    (void)st.cycle_palette();
    PCHAT_EXPECT(st.palette_name() == "Dracula");
  }

  // 2. M112: Interactive Quasi-WM Divider Drag, Tab Hit-Testing, Zoom & Drag-to-Split Drop Zones
  {
    wm::workspace_manager wm_mgr;
    const wm::rect vp{0.0f, 0.0f, 1000.0f, 600.0f};
    wm_mgr.apply_chat_preset("!room:ex");
    const auto lay0 = wm_mgr.compute(vp, 4.0f, 0.0f);
    PCHAT_EXPECT(lay0.panes.size() == 2u && lay0.dividers.size() == 1u);

    // Begin dragging the horizontal divider from ~280px to 600px
    const float div_x = lay0.dividers[0].bounds.x + 1.0f;
    PCHAT_EXPECT(wm_mgr.begin_divider_drag(vp, div_x, 300.0f, 10.0f));
    PCHAT_EXPECT(wm_mgr.active_drag().active);
    PCHAT_EXPECT(wm_mgr.update_divider_drag(vp, 600.0f, 300.0f));
    wm_mgr.end_divider_drag();
    PCHAT_EXPECT(!wm_mgr.active_drag().active);
    const auto lay1 = wm_mgr.compute(vp, 4.0f, 0.0f);
    PCHAT_EXPECT(lay1.panes[0].bounds.w > 550.0f && lay1.panes[0].bounds.w < 640.0f);

    // Pane hit-test & double-click focus/zoom
    const auto hit_p = wm::workspace_manager::hit_test_pane(lay1, 800.0f, 300.0f);
    PCHAT_EXPECT(hit_p.has_value() && *hit_p == lay1.panes[1].pane_id);
    wm_mgr.double_click_zoom(*hit_p);
    PCHAT_EXPECT(wm_mgr.maximized_pane().has_value() && *wm_mgr.maximized_pane() == *hit_p);
    wm_mgr.double_click_zoom(*hit_p);
    PCHAT_EXPECT(!wm_mgr.maximized_pane().has_value());

    // Tab add, header tab hit-test & tab close
    PCHAT_EXPECT(wm_mgr.add_tab(*hit_p, wm::applet_kind::progressive_browser, "Browser",
                                "https://progressive.chat"));
    const auto lay2 = wm_mgr.compute(vp, 4.0f, 0.0f);
    const auto &p2 = lay2.panes[1];
    PCHAT_EXPECT(p2.leaf && p2.leaf->tabs.size() == 2u);
    const auto tab_hit =
        wm::workspace_manager::hit_test_pane_tab(p2, p2.bounds.x + 16.0f, p2.bounds.y + 12.0f);
    PCHAT_EXPECT(tab_hit.has_value() && *tab_hit == 0u);
    PCHAT_EXPECT(wm_mgr.close_tab(*hit_p, 1u));
    PCHAT_EXPECT(wm_mgr.compute(vp, 4.0f, 0.0f).panes[1].leaf->tabs.size() == 1u);

    // Drag-to-split drop zones (left, right, top, bottom, center_tab)
    const wm::rect box{100.0f, 100.0f, 400.0f, 400.0f};
    PCHAT_EXPECT(wm::workspace_manager::compute_drop_zone(box, 120.0f, 300.0f) ==
                 wm::workspace_manager::drop_zone::left);
    PCHAT_EXPECT(wm::workspace_manager::compute_drop_zone(box, 480.0f, 300.0f) ==
                 wm::workspace_manager::drop_zone::right);
    PCHAT_EXPECT(wm::workspace_manager::compute_drop_zone(box, 300.0f, 120.0f) ==
                 wm::workspace_manager::drop_zone::top);
    PCHAT_EXPECT(wm::workspace_manager::compute_drop_zone(box, 300.0f, 480.0f) ==
                 wm::workspace_manager::drop_zone::bottom);
    PCHAT_EXPECT(wm::workspace_manager::compute_drop_zone(box, 300.0f, 300.0f) ==
                 wm::workspace_manager::drop_zone::center_tab);
    const auto split_id = wm_mgr.drop_applet_into_pane(
        *hit_p, wm::workspace_manager::drop_zone::left, wm::applet_kind::terminal_pty, "Term");
    PCHAT_EXPECT(split_id.has_value() && wm_mgr.leaf_count() == 3u);
  }

  // 3. M111 + M112: Slash commands (/canvas, /quick-switch across all 4 indexes), /doctor & C ABI
  core::chat_store store;
  const core::room_id rid{"!vault-ops:ex"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.protocol = core::protocol_kind::agent;
    rs.name = "Vault Ops Agent";
    rs.context_used_tokens = 96000;
    rs.context_limit_tokens = 128000;
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;

    core::timeline_event ev;
    ev.id = core::event_id{"$ev-trace-1"};
    ev.room = rid;
    ev.kind = core::message_kind::agent_response;
    ev.body = "Done.";
    core::agent_turn_meta m;
    m.model_id = "claude-sonnet-4";
    m.harness_profile = "Antigravity";
    m.thinking_text = "Verified vault snapshot.";
    m.thinking_ms = 800;
    ev.agent_meta = m;
    store.append_event(std::move(ev));
  }

  runtime::runtime_state rt;
  runtime::live_worker worker;
  // Populate all 4 indexes with a shared term "vault":
  // (1) room "Vault Ops Agent", (2) slash command "/vault",
  // (3) workspace code symbol "seal_vault", (4) Progressive Browser tab with "vault".
  rt.code_index.symbols.push_back({"func", "seal_vault", "src/store/vault.cc", 42});
  rt.code_index.files_scanned = 1;
  (void)rt.browser.begin_navigate("https://docs.progressive.chat/vault");
  rt.browser.add_bookmark("https://docs.progressive.chat/vault");

  const auto qs = runtime::handle_slash_command("/quick-switch vault", rid, store, rt, worker);
  PCHAT_EXPECT(qs.handled &&
               qs.message.find("Quick-Switcher (M112, 4 indexes)") != std::string::npos);
  const auto qrep = rt.quick_switch_search(store, "vault", 16);
  PCHAT_EXPECT(qrep.rooms_hits >= 1u);
  PCHAT_EXPECT(qrep.commands_hits >= 1u);
  PCHAT_EXPECT(qrep.symbols_hits >= 1u);
  PCHAT_EXPECT(qrep.browser_hits >= 1u);

  const auto c_pal =
      runtime::handle_slash_command("/canvas palette dracula", rid, store, rt, worker);
  PCHAT_EXPECT(c_pal.handled && c_pal.message.find("Dracula") != std::string::npos);
  const auto c_tog =
      runtime::handle_slash_command("/canvas toggle $ev-trace-1", rid, store, rt, worker);
  PCHAT_EXPECT(c_tog.handled && c_tog.message.find("EXPANDED") != std::string::npos);
  const auto c_st = runtime::handle_slash_command("/canvas status", rid, store, rt, worker);
  PCHAT_EXPECT(c_st.handled && c_st.message.find("Dracula") != std::string::npos &&
               c_st.message.find("75%") != std::string::npos);

  const std::string doc = rt.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc.find("\"rich_canvas_palette\":\"Dracula\"") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"rich_canvas_palettes_total\":18") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"quick_switch_indexes\":4") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"wm_interactive_drag\":true") != std::string::npos);

  const auto ac_qs = core::autocomplete::complete_composer_input("/quick-s", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_qs.items.empty() && ac_qs.items.front().insert_text == "/quick-switch");
  const auto ac_cv = core::autocomplete::complete_composer_input("/canv", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_cv.items.empty() && ac_cv.items.front().insert_text == "/canvas");

  pchat_ios_engine_init();
  const std::string qs_json = pchat_ios_quick_switch_json("prog");
  PCHAT_EXPECT(qs_json.find("\"indexes\":4") != std::string::npos &&
               qs_json.find("\"rooms_hits\":") != std::string::npos);
  const std::string cv_json = pchat_ios_canvas_status_json();
  PCHAT_EXPECT(cv_json.find("\"palettes_total\":18") != std::string::npos &&
               cv_json.find("\"palette\":") != std::string::npos);

  worker.stop();
  return pchat::test::finish("m111_m112");
}
