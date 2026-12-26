// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 153 + Milestone 154 (85th Headless C++26 CTest Suite):
//   * M153: Voyage Skia Rich Message Card Layout Model (`rich_message_card_model`: markdown
//           headings, blockquotes, tables, fenced code, MSC2191 LaTeX math, clickable spoilers,
//           reply quote strip, reaction pill hit-testing, MSC3246 waveform scrubber, MSC4289
//           creator crown & MSC3489 live beacon badges)
//   * M154: Interactive E2EE SAS 7-Emoji Verification Overlay (`sas_modal_view_model` +
//           `split_sas_emoji_tokens` + Match/Mismatch/Cancel hit-testing), `pchat.wm` Split-Divider
//           Drag Cursor (`resize-ew` / `resize-ns`) & Live Drop-Zone Highlight (`left`/`right`/
//           `top`/`bottom`/`center`), `/ui-rich`, `/doctor`, and C ABI `pchat_ios_rich_ui_v2_json`
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m153_m154;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // -------------------------------------------------------------------------
  // 1. M153: Voyage Rich Message Card Geometry & Hit-Testing
  // -------------------------------------------------------------------------
  {
    core::timeline_event ev;
    ev.id = core::event_id{"$card1"};
    ev.sender = core::user_id{"@anton:progressive.chat"};
    ev.sender_display_name = "Anton";
    ev.encrypted = true;
    ev.spoiler = true;
    ev.spoiler_reason = "Hidden benchmark";
    ev.spoiler_revealed = true;
    ev.reply_to = core::event_id{"$orig0"};
    ev.edit_history.push_back({core::event_id{"$e0"}, "old", 100});
    ev.body = "# Heading\n> Quote line\n| A | B |\n```cpp\nint x = 1;\n```\n$$\\int_0^1 x dx$$";
    ev.reactions.push_back({"+1", {core::user_id{"@alice:ex"}, core::user_id{"@bob:ex"}}, true});
    ev.reactions.push_back({"fire", {core::user_id{"@bob:ex"}}, false});
    core::media_attachment att;
    att.duration_ms = 3200;
    att.waveform = {100, 350, 820, 640, 220};
    ev.attachment = std::move(att);

    const auto card =
        wm::rich_canvas::build_rich_message_card(ev, 500.0f, 10.0f, true, true, 0xFF00BCD4u);
    PCHAT_EXPECT(card.header_badges.size() == 4u);  // CROWN, BEACON, E2EE, EDITED
    PCHAT_EXPECT(card.has_reply && card.is_spoiler && card.has_waveform);
    PCHAT_EXPECT(card.blocks.size() == 7u);
    PCHAT_EXPECT(card.blocks[0].kind == wm::rich_canvas::rich_block_kind::heading);
    PCHAT_EXPECT(card.blocks[1].kind == wm::rich_canvas::rich_block_kind::blockquote);
    PCHAT_EXPECT(card.blocks[2].kind == wm::rich_canvas::rich_block_kind::table_row);
    PCHAT_EXPECT(card.blocks[3].kind == wm::rich_canvas::rich_block_kind::code_fence);
    PCHAT_EXPECT(card.blocks[6].kind == wm::rich_canvas::rich_block_kind::latex_math);
    PCHAT_EXPECT(card.reactions.size() == 2u);

    // Hit-test reply, spoiler, waveform midpoint (50% scrub), and reaction pill
    const auto h_rep = wm::rich_canvas::hit_test_rich_message_card(
        card, card.reply_rect.x + 5.0f, card.reply_rect.y + 5.0f);
    PCHAT_EXPECT(h_rep.kind == "reply" && h_rep.target_id == "$orig0");

    const auto h_sp = wm::rich_canvas::hit_test_rich_message_card(
        card, card.spoiler_rect.x + 5.0f, card.spoiler_rect.y + 5.0f);
    PCHAT_EXPECT(h_sp.kind == "spoiler");

    const auto h_wf = wm::rich_canvas::hit_test_rich_message_card(
        card, card.waveform_rect.x + card.waveform_rect.w * 0.5f, card.waveform_rect.y + 10.0f);
    PCHAT_EXPECT(h_wf.kind == "waveform" && h_wf.value > 0.45f && h_wf.value < 0.55f);

    const auto h_rx = wm::rich_canvas::hit_test_rich_message_card(
        card, card.reactions[1].bounds.x + 5.0f, card.reactions[1].bounds.y + 5.0f);
    PCHAT_EXPECT(h_rx.kind == "reaction" && h_rx.target_id == "fire");

    // Unrevealed spoiler hides body blocks
    ev.spoiler_revealed = false;
    const auto hidden_card = wm::rich_canvas::build_rich_message_card(ev, 500.0f, 10.0f);
    PCHAT_EXPECT(hidden_card.blocks.empty());
  }

  // -------------------------------------------------------------------------
  // 2. M154: SAS 7-Emoji Verification Modal & Quasi-WM Drag Cursor / Drop Zones
  // -------------------------------------------------------------------------
  {
    const auto toks =
        wm::rich_canvas::split_sas_emoji_tokens("Dog | Cat | Rocket | Lock | Star | Shield | Key");
    PCHAT_EXPECT(toks.size() == 7u && toks[0] == "Dog" && toks[6] == "Key");

    const auto sas = wm::rich_canvas::build_sas_modal_view(
        {0.0f, 0.0f, 1280.0f, 800.0f}, true, "@alice:progressive.chat", "ALICE1", toks,
        "Compare emojis");
    PCHAT_EXPECT(sas.visible && sas.tiles.size() == 7u);
    PCHAT_EXPECT(wm::rich_canvas::hit_test_sas_modal(
                     sas, sas.match_btn.x + 10.0f, sas.match_btn.y + 10.0f) == "match");
    PCHAT_EXPECT(wm::rich_canvas::hit_test_sas_modal(
                     sas, sas.mismatch_btn.x + 10.0f, sas.mismatch_btn.y + 10.0f) == "mismatch");
    PCHAT_EXPECT(wm::rich_canvas::hit_test_sas_modal(
                     sas, sas.cancel_btn.x + 10.0f, sas.cancel_btn.y + 10.0f) == "cancel");
    PCHAT_EXPECT(wm::rich_canvas::hit_test_sas_modal(
                     sas, sas.tiles[3].bounds.x + 5.0f, sas.tiles[3].bounds.y + 5.0f) == "tile");

    // Quasi-WM divider hover cursor + pane drag drop-zone quadrants
    wm::workspace_manager wmm;
    wmm.apply_chat_agent_radio_preset("!hq:progressive.chat");
    const auto layout = wmm.compute({0.0f, 0.0f, 1200.0f, 800.0f});
    PCHAT_EXPECT(!layout.dividers.empty() && !layout.panes.empty());

    const auto &div0 = layout.dividers[0];
    const auto d_hover = wm::rich_canvas::compute_wm_drag_visual(
        layout, div0.bounds.x + div0.bounds.w * 0.5f, div0.bounds.y + div0.bounds.h * 0.5f, false);
    PCHAT_EXPECT(d_hover.hovered_divider_id == div0.split_node_id);
    PCHAT_EXPECT(d_hover.cursor == (div0.axis == wm::split_axis::horizontal
                                        ? wm::rich_canvas::wm_cursor_kind::resize_ew
                                        : wm::rich_canvas::wm_cursor_kind::resize_ns));

    const auto &p0 = layout.panes[0];
    const auto dz_left = wm::rich_canvas::compute_wm_drag_visual(
        layout, p0.bounds.x + p0.bounds.w * 0.10f, p0.bounds.y + p0.bounds.h * 0.5f, true, 0.0f);
    PCHAT_EXPECT(dz_left.drop_zone_active && dz_left.drop_quadrant == "left");
    const auto dz_right = wm::rich_canvas::compute_wm_drag_visual(
        layout, p0.bounds.x + p0.bounds.w * 0.90f, p0.bounds.y + p0.bounds.h * 0.5f, true, 0.0f);
    PCHAT_EXPECT(dz_right.drop_zone_active && dz_right.drop_quadrant == "right");
    const auto dz_center = wm::rich_canvas::compute_wm_drag_visual(
        layout, p0.bounds.x + p0.bounds.w * 0.50f, p0.bounds.y + p0.bounds.h * 0.50f, true, 0.0f);
    PCHAT_EXPECT(dz_center.drop_zone_active && dz_center.drop_quadrant == "center");
  }

  // -------------------------------------------------------------------------
  // 3. Slash Commands, `/doctor`, Autocomplete & C ABI
  // -------------------------------------------------------------------------
  core::chat_store store;
  const core::room_id rid{"!hq:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.protocol = core::protocol_kind::matrix;
    rs.name = "HQ";
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }

  wm::workspace_manager wm_mgr;
  wm_mgr.apply_chat_preset(rid.value);
  runtime::runtime_state rt;
  runtime::live_worker worker;

  const auto r1 = runtime::handle_slash_command("/ui-rich", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(r1.message.find("sas_tiles=7") != std::string::npos &&
               r1.message.find("waveform=YES") != std::string::npos);
  const auto r2 = runtime::handle_slash_command("/ui-rich json", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(r2.message.find("\"voyage_rich_ui_v2\":true") != std::string::npos);

  const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
  PCHAT_EXPECT(doc.find("\"voyage_rich_ui_v2\":true") != std::string::npos);

  const auto ac = core::autocomplete::complete_composer_input("/ui-r", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac.items.empty() && ac.items.front().insert_text == "/ui-rich");

  pchat_ios_engine_init();
  const std::string uj = pchat_ios_rich_ui_v2_json();
  PCHAT_EXPECT(uj.find("\"voyage_rich_ui_v2\":true") != std::string::npos &&
               uj.find("\"sas_emoji_tiles\":7") != std::string::npos);

  worker.stop();
  return pchat::test::finish("m153_m154");
}
