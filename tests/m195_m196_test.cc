// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 195 + Milestone 196 (106th Headless C++26 CTest Suite):
//   * M195: Voyage Skia Interactive Theme Studio Overlay (`theme_studio_overlay`: 3 surfaces
//           Dark/OLED/Light, 10 direct Voyage accent swatches + 30-accent cycler, 18 syntax
//           palettes, Modal Keymap cycler) verified across the full 3x30 Voyage theme matrix
//   * M196: 40-Pillar Live UI v3 Release Readiness Gate v8 (`/release-gate v8 [json]`, sandboxed
//           `/release-report v8 <path.md>`, preserving v1..v7 gates 100% intact, `/doctor`,
//           Native 6-Tab Inspector & C ABI `pchat_ios_release_gate_v8_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m195_m196;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.theme.palette;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // 1. M195: Full 3-Surface x 30-Accent Voyage Theme Studio matrix contrast & distinctness.
  {
    PCHAT_EXPECT(theme::voyage_accents.size() == 30u);
    const auto p_dark = theme::build_palette(theme::surface_mode::dark, theme::accent_preset::cyan);
    const auto p_oled =
        theme::build_palette(theme::surface_mode::pure_black, theme::accent_preset::cyan);
    const auto p_light =
        theme::build_palette(theme::surface_mode::light, theme::accent_preset::cyan);
    PCHAT_EXPECT(p_oled.canvas == 0xFF000000u);
    PCHAT_EXPECT(p_dark.canvas != p_light.canvas && p_dark.canvas != p_oled.canvas);
    PCHAT_EXPECT(p_light.text_primary != p_dark.text_primary);
    for (std::uint8_t s = 0; s < 3u; ++s) {
      for (const auto &entry : theme::voyage_accents) {
        const auto pal =
            theme::build_palette(static_cast<theme::surface_mode>(s), entry.preset);
        PCHAT_EXPECT(pal.accent_fill != 0u && pal.text_primary != pal.canvas);
      }
    }
  }

  // 2. M196: 40-Pillar Live UI v3 Release Readiness Gate v8 (v1..v7 intact) + Report Export.
  {
    core::chat_store chat;
    wm::workspace_manager wmgr;
    runtime::runtime_state rt;
    runtime::live_worker worker;
    const core::room_id rid{"!liveui3:progressive.chat"};

    const auto g8 = runtime::handle_slash_command("/release-gate v8", rid, chat, rt, worker, &wmgr);
    PCHAT_EXPECT(g8.handled);
    PCHAT_EXPECT(g8.message.find("40/40 pillars READY") != std::string::npos);
    PCHAT_EXPECT(g8.message.find("ctests=106") != std::string::npos);
    PCHAT_EXPECT(g8.message.find("Chunked-Media-SHA256-Dedup:OK") != std::string::npos);
    PCHAT_EXPECT(g8.message.find("Wire-Format-6Proto-Dissector:OK") != std::string::npos);
    PCHAT_EXPECT(g8.message.find("Radio-Playlists-Chat-Importer:OK") != std::string::npos);
    PCHAT_EXPECT(g8.message.find("Live-UI-v3-FFT64-MultiShell:OK") != std::string::npos);

    const auto g8_json =
        runtime::handle_slash_command("/release-gate v8 json", rid, chat, rt, worker, &wmgr);
    PCHAT_EXPECT(g8_json.handled);
    PCHAT_EXPECT(g8_json.message.find("\"gate_version\":8") != std::string::npos);
    PCHAT_EXPECT(g8_json.message.find("\"passed\":40") != std::string::npos);
    PCHAT_EXPECT(g8_json.message.find("\"total\":40") != std::string::npos);
    PCHAT_EXPECT(g8_json.message.find("\"ctest_suites\":106") != std::string::npos);
    PCHAT_EXPECT(g8_json.message.find("\"live_ui_version\":\"v3-multi-shell\"") != std::string::npos);

    // Ensure v7 (36 pillars) remains 100% intact.
    const auto g7 = runtime::handle_slash_command("/release-gate v7", rid, chat, rt, worker, &wmgr);
    PCHAT_EXPECT(g7.handled && g7.message.find("36/36 pillars READY") != std::string::npos);

    // Sandboxed `/release-report v8` export & path traversal guard.
    const auto tmp = std::filesystem::temp_directory_path() / "pchat_m196_gate8_ws";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp, ec);
    rt.executor.set_workspace(tmp);

    const auto esc = runtime::handle_slash_command("/release-report v8 ../escape.md", rid, chat, rt,
                                                   worker, &wmgr);
    PCHAT_EXPECT(esc.handled && esc.message.find("escapes workspace sandbox") != std::string::npos);

    const auto exp = runtime::handle_slash_command("/release-report v8 reports/live_ui_v3_v8.md",
                                                   rid, chat, rt, worker, &wmgr);
    PCHAT_EXPECT(exp.handled);
    PCHAT_EXPECT(exp.message.find("M196 Live UI v3 Release Report v8") != std::string::npos);
    PCHAT_EXPECT(exp.message.find("40/40 READY") != std::string::npos);
    PCHAT_EXPECT(std::filesystem::exists(tmp / "reports/live_ui_v3_v8.md"));
    std::filesystem::remove_all(tmp, ec);

    const std::string doc = rt.run_doctor_diagnostics(chat, &wmgr);
    PCHAT_EXPECT(doc.find("\"release_gate_v8_passed\":40") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"release_gate_v8_total\":40") != std::string::npos);
  }

  // 3. Native C ABI `pchat_ios_release_gate_v8_json` & Inspector Tab 3 wiring.
  {
    pchat_ios_engine_init();
    const std::string abi = pchat_ios_release_gate_v8_json();
    PCHAT_EXPECT(abi.find("\"gate_version\":8") != std::string::npos);
    PCHAT_EXPECT(abi.find("\"passed\":40") != std::string::npos);
    PCHAT_EXPECT(abi.find("\"ctest_suites\":106") != std::string::npos);
    PCHAT_EXPECT(abi.find("\"verdict\":\"READY\"") != std::string::npos);
    const std::string tab3 = pchat_ios_inspector_tab_text(3);
    PCHAT_EXPECT(tab3.find("Release Gate v8 (M196 Live UI v3, 106 CTests, 40-Pillar)") !=
                 std::string::npos);
  }

  return pchat::test::finish("m195_m196");
}
