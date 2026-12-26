// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 199 + Milestone 200 (BICENTENNIAL -- 108th Headless C++26 CTest Suite!!):
//   * M199: Categorized Voyage Emoji & MSC2545 Emote Picker Model with MRU Promotion
//           (`emoji_picker_model` + Skia `emoji_picker_overlay`) + Interactive MSC3381 Poll
//           Option Vote Bars inside `message_row_node`
//   * M200: Bicentennial 44-Pillar Release Readiness Gate v9 (`/release-gate v9 [json]`,
//           sandboxed `/release-report v9 <path.md>`, preserving v1..v8 gates 100% intact,
//           `/doctor`, Native 6-Tab Inspector & C ABI `pchat_ios_release_gate_v9_json`,
//           `pchat_ios_emoji_picker_json`, `pchat_ios_pick_emoji`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m199_m200;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // 1. M199: Categorized Voyage Emoji Picker + Custom MSC2545 Emote + MRU Promotion.
  {
    wm::rich_canvas::emoji_picker_model ep;
    const auto devs = ep.query("Dev/AI", "", 10u);
    PCHAT_EXPECT(devs.size() >= 5u);
    const auto hits = ep.query("", "rock", 5u);
    PCHAT_EXPECT(hits.size() == 1u && hits[0].shortcode == ":rocket:");

    ep.add_custom_emote(":pchat:", "PChat");
    PCHAT_EXPECT(ep.query("Matrix", "pchat", 5u).size() == 1u);

    ep.record_use(":fire:");
    ep.record_use(":rocket:");
    ep.record_use(":fire:");  // promotes :fire: back to index 0
    const auto rec = ep.query("Recent", "", 4u);
    PCHAT_EXPECT(rec.size() == 2u && rec[0].shortcode == ":fire:" && rec[1].shortcode == ":rocket:");
  }

  // 2. M200: Bicentennial 44-Pillar Release Readiness Gate v9 + Sandboxed Report Export.
  {
    core::chat_store chat;
    wm::workspace_manager wmgr;
    runtime::runtime_state rt;
    runtime::live_worker worker;
    const core::room_id rid{"!m200:progressive.chat"};

    const auto g9 = runtime::handle_slash_command("/release-gate v9", rid, chat, rt, worker, &wmgr);
    PCHAT_EXPECT(g9.handled);
    PCHAT_EXPECT(g9.message.find("44/44 pillars READY") != std::string::npos);
    PCHAT_EXPECT(g9.message.find("milestone=200") != std::string::npos);
    PCHAT_EXPECT(g9.message.find("Timeline-Scroll-Viewport-Engine:OK") != std::string::npos);
    PCHAT_EXPECT(g9.message.find("Compact-Reply-Edit-Thread-Context:OK") != std::string::npos);
    PCHAT_EXPECT(g9.message.find("Emoji-Picker-MRU-And-Poll-Tally:OK") != std::string::npos);
    PCHAT_EXPECT(g9.message.find("Bicentennial-M200-LiveUI-v4:OK") != std::string::npos);

    const auto g9_j =
        runtime::handle_slash_command("/release-gate v9 json", rid, chat, rt, worker, &wmgr);
    PCHAT_EXPECT(g9_j.handled);
    PCHAT_EXPECT(g9_j.message.find("\"milestone\":200") != std::string::npos);
    PCHAT_EXPECT(g9_j.message.find("\"gate_version\":9") != std::string::npos);
    PCHAT_EXPECT(g9_j.message.find("\"passed\":44") != std::string::npos);
    PCHAT_EXPECT(g9_j.message.find("\"live_ui_version\":\"v4-bicentennial\"") != std::string::npos);

    // Ensure v8 (40 pillars) stays 100% intact.
    const auto g8 = runtime::handle_slash_command("/release-gate v8", rid, chat, rt, worker, &wmgr);
    PCHAT_EXPECT(g8.handled && g8.message.find("40/40 pillars READY") != std::string::npos);

    const auto tmp = std::filesystem::temp_directory_path() / "pchat_m200_bicentennial_ws";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp, ec);
    rt.executor.set_workspace(tmp);

    const auto exp = runtime::handle_slash_command("/release-report v9 reports/m200_v9.md", rid,
                                                   chat, rt, worker, &wmgr);
    PCHAT_EXPECT(exp.handled);
    PCHAT_EXPECT(exp.message.find("M200 Bicentennial Live UI v4 Report v9") != std::string::npos);
    PCHAT_EXPECT(exp.message.find("44/44 READY") != std::string::npos);
    PCHAT_EXPECT(std::filesystem::exists(tmp / "reports/m200_v9.md"));
    std::filesystem::remove_all(tmp, ec);

    const std::string doc = rt.run_doctor_diagnostics(chat, &wmgr);
    PCHAT_EXPECT(doc.find("\"release_gate_v9_passed\":44") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"release_gate_v9_total\":44") != std::string::npos);
  }

  // 3. Shared Native C ABI Emoji Picker + Bicentennial Gate v9 JSON & Inspector Tab 3.
  {
    pchat_ios_engine_init();
    const std::string ep_dev = pchat_ios_emoji_picker_json("Dev/AI", "");
    PCHAT_EXPECT(ep_dev.find("\":rocket:\"") != std::string::npos);

    const std::string picked = pchat_ios_pick_emoji(":rocket:");
    PCHAT_EXPECT(picked.find("\"recent_count\":1") != std::string::npos);
    PCHAT_EXPECT(picked.find("\":rocket:\"") != std::string::npos);

    const std::string gv9 = pchat_ios_release_gate_v9_json();
    PCHAT_EXPECT(gv9.find("\"milestone\":200") != std::string::npos);
    PCHAT_EXPECT(gv9.find("\"passed\":44") != std::string::npos);
    PCHAT_EXPECT(gv9.find("\"verdict\":\"READY\"") != std::string::npos);
    const std::string tab3 = pchat_ios_inspector_tab_text(3);
    PCHAT_EXPECT(tab3.find("Release Gate v9 (M200 Bicentennial Live UI v4, 44-Pillar)") !=
                 std::string::npos);
  }

  return pchat::test::finish("m199_m200");
}
