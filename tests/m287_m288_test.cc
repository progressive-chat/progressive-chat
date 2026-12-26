// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 287 + Milestone 288 (152nd Headless C++26 CTest Suite):
//   * M287: Live Native GUI Wave 2 Full Cross-Platform Parity Audit (macOS AppKit
//           NSTableView Bubbles + DragDrop + Dock Badge, iOS UIKit PChatBubbleCell +
//           Swipe Actions + Files Picker, Win32 Owner-Draw GDI Bubbles + Tray + Login,
//           Voyage SDL3+Skia Login Overlay + MSC1772 Space Hierarchy Drawer)
//   * M288: 88-Pillar Live Native GUI Wave 2 Release Readiness Gate v20
//           (`/release-gate v20 [json]`, `/release-report v20 <path.md>`, `/doctor`, C ABI)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m287_m288;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  core::chat_store chat;
  runtime::runtime_state rt;
  runtime::live_worker worker;
  wm::workspace_manager wmm;
  const core::room_id rid{"!m288:progressive.chat"};

  // 1. M288: 88-Pillar Live Native GUI Wave 2 Release Readiness Gate v20.
  const auto g20 = runtime::handle_slash_command("/release-gate v20", rid, chat, rt, worker, &wmm);
  PCHAT_EXPECT(g20.handled && g20.message.find("88/88 pillars READY") != std::string::npos);
  PCHAT_EXPECT(g20.message.find("Native-Bubble-Cells-MXID-Shields:OK") != std::string::npos);
  PCHAT_EXPECT(g20.message.find("Native-OS-DragDrop-Notif-Badge:OK") != std::string::npos);
  PCHAT_EXPECT(g20.message.find("Apple-Win32-Voyage-Native-Bubbles:OK") != std::string::npos);
  PCHAT_EXPECT(g20.message.find("Live-Native-GUI-Wave2-Gate20:OK") != std::string::npos);

  const auto g20j =
      runtime::handle_slash_command("/release-gate v20 json", rid, chat, rt, worker, &wmm);
  PCHAT_EXPECT(g20j.handled && g20j.message.find("\"milestone\":288") != std::string::npos);
  PCHAT_EXPECT(g20j.message.find("\"gate_version\":20") != std::string::npos);
  PCHAT_EXPECT(g20j.message.find("\"passed\":88") != std::string::npos);
  PCHAT_EXPECT(g20j.message.find("\"total\":88") != std::string::npos);
  PCHAT_EXPECT(g20j.message.find("\"ctest_suites\":152") != std::string::npos);
  PCHAT_EXPECT(g20j.message.find("\"edition\":\"live-native-gui-wave2\"") != std::string::npos);
  PCHAT_EXPECT(g20j.message.find("\"verdict\":\"READY\"") != std::string::npos);

  // 2. `/doctor` diagnostics & Markdown release report v20.
  const std::string doc = rt.run_doctor_diagnostics(chat, &wmm);
  PCHAT_EXPECT(doc.find("\"release_gate_v20_passed\":88") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"release_gate_v20_total\":88") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"release_gate_v20_verdict\":\"READY\"") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"live_native_gui_wave2_complete\":true") != std::string::npos);

  const std::string md = rt.format_release_report_v20_markdown(chat, &wmm);
  PCHAT_EXPECT(
      md.find("Milestone 288 Live Native GUI Wave 2 Release Report (152 CTests, 88-Pillar Gate v20)") !=
      std::string::npos);

  // 3. Shared C ABI (`pchat_ios_release_gate_v20_json`).
  pchat_ios_engine_init();
  const std::string gj = pchat_ios_release_gate_v20_json();
  PCHAT_EXPECT(gj.find("\"gate_version\":20") != std::string::npos);
  PCHAT_EXPECT(gj.find("\"passed\":88") != std::string::npos);
  PCHAT_EXPECT(gj.find("\"ctest_suites\":152") != std::string::npos);
  PCHAT_EXPECT(gj.find("\"verdict\":\"READY\"") != std::string::npos);

  return pchat::test::finish("m287_m288");
}
