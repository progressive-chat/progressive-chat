// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 231 + Milestone 232 (124th Headless C++26 CTest Suite):
//   * M231: Live UI v8 Multi-Shell Parity across iOS/iPadOS 15+ (`ios/ios_app.m`),
//           macOS 14+ (`macos/macos_app.m`), and Win32 (`win32/win32_app.cc`) —
//           Connect Wizard (Cmd/Ctrl+N), Media Lightbox & Side-by-Side Diff (Cmd/Ctrl+L),
//           Live Agentic Run Stepper HUD
//   * M232: 60-Pillar Live UI v8 Release Readiness Gate v13 (`/release-gate v13 [json]`,
//           `/release-report v13`, `/doctor`, Shared C ABI `pchat_ios_release_gate_v13_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m231_m232;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.runtime.worker;
import pchat.wm.layout;

using namespace pchat;

extern "C++" int main() {
  // 1. M231: Multi-Shell Parity v7 C ABI round-trip (Connect Wizard + Lightbox + Split Diff + Stepper).
  {
    pchat_ios_engine_init();
    const std::string wiz = pchat_ios_connect_wizard_json("matrix");
    PCHAT_EXPECT(wiz.find("\"matrix_oidc\"") != std::string::npos);
    const std::string applied = pchat_ios_connect_wizard_apply("ai_deepseek");
    PCHAT_EXPECT(applied.find("\"last_preset\":\"ai_deepseek\"") != std::string::npos);

    PCHAT_EXPECT(pchat_ios_open_media_lightbox("") == 1);
    PCHAT_EXPECT(std::string(pchat_ios_lightbox_action("zoom_in")).find("\"zoom_pct\":125") !=
                 std::string::npos);
    PCHAT_EXPECT(std::string(pchat_ios_lightbox_action("close")).find("\"open\":false") !=
                 std::string::npos);

    const std::string sbs = pchat_ios_side_by_side_diff_json();
    PCHAT_EXPECT(sbs.find("\"hunks\":1") != std::string::npos);

    const std::string st = pchat_ios_agent_stepper_step("thinking", "Live UI v8 parity");
    PCHAT_EXPECT(st.find("\"active\":true") != std::string::npos);
    (void)pchat_ios_agent_stepper_step("done", "Complete");
  }

  // 2. M232: 60-Pillar Live UI v8 Release Readiness Gate v13 (124 CTest Suites).
  {
    core::chat_store store;
    core::room_summary rm;
    rm.id = core::room_id{"!v8:progressive.chat"};
    rm.name = "Live UI v8";
    store.rooms.push_back(rm);
    store.active_room = rm.id;

    runtime::runtime_state rt;
    runtime::live_worker worker;
    wm::workspace_manager wmm;

    const auto g13 =
        runtime::handle_slash_command("/release-gate v13", rm.id, store, rt, worker, &wmm);
    PCHAT_EXPECT(g13.handled);
    PCHAT_EXPECT(g13.message.find("60/60 pillars READY") != std::string::npos);
    PCHAT_EXPECT(g13.message.find("ctests=124") != std::string::npos);

    const auto g13j =
        runtime::handle_slash_command("/release-gate v13 json", rm.id, store, rt, worker, &wmm);
    PCHAT_EXPECT(g13j.handled);
    PCHAT_EXPECT(g13j.message.find("\"gate_version\":13") != std::string::npos);
    PCHAT_EXPECT(g13j.message.find("\"milestone\":232") != std::string::npos);
    PCHAT_EXPECT(g13j.message.find("\"passed\":60") != std::string::npos);
    PCHAT_EXPECT(g13j.message.find("\"total\":60") != std::string::npos);
    PCHAT_EXPECT(g13j.message.find("\"ctest_suites\":124") != std::string::npos);
    PCHAT_EXPECT(g13j.message.find("\"verdict\":\"READY\"") != std::string::npos);

    const std::string doc = rt.run_doctor_diagnostics(store, &wmm);
    PCHAT_EXPECT(doc.find("\"release_gate_v13_passed\":60") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"release_gate_v13_total\":60") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"release_gate_v13_verdict\":\"READY\"") != std::string::npos);

    const std::string md = rt.format_release_report_v13_markdown(store, &wmm);
    PCHAT_EXPECT(md.find("Milestone 232") != std::string::npos);
    PCHAT_EXPECT(md.find("60-Pillar Release Gate v13") != std::string::npos);
    PCHAT_EXPECT(md.find("Multi-Protocol-AI-Connect-Wizard") != std::string::npos);

    worker.stop();
  }

  // 3. Shared C ABI `pchat_ios_release_gate_v13_json`.
  {
    const std::string v13 = pchat_ios_release_gate_v13_json();
    PCHAT_EXPECT(v13.find("\"gate_version\":13") != std::string::npos);
    PCHAT_EXPECT(v13.find("\"passed\":60") != std::string::npos);
    PCHAT_EXPECT(v13.find("\"verdict\":\"READY\"") != std::string::npos);
  }

  return pchat::test::finish("m231_m232");
}
