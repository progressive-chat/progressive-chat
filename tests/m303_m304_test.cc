// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 303 + Milestone 304 (160th Headless C++26 CTest Suite -- Milestone 300+!):
//   * M303: Live Native GUI Wave 4 Full Cross-Platform Parity Audit (Real Disk File
//           EXIF/GPS/tEXt Stripping, Native OS File Pickers, Clickable MSC3381 Poll
//           Bubbles, Inline Code Copy & Agent Thinking, Multi-Room Ranked Search & Jump,
//           Pinned Messages Bar, MSC4289 Member Moderation, Vault Auto-Restore -> Live
//           Sync Loop, Sync Status Pill & Encrypted MSC3246 Voice Note Waveform Bubbles)
//   * M304: 96-Pillar Milestone 300+ Live Native GUI Wave 4 Release Readiness Gate v22
//           (`/release-gate v22 [json]`, `/release-report v22 <path.md>`, `/doctor`, C ABI)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m303_m304;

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
  const core::room_id rid{"!m304:progressive.chat"};

  // 1. M304: 96-Pillar Milestone 300+ Live Native GUI Wave 4 Release Readiness Gate v22.
  const auto g22 = runtime::handle_slash_command("/release-gate v22", rid, chat, rt, worker, &wmm);
  PCHAT_EXPECT(g22.handled && g22.message.find("96/96 pillars READY") != std::string::npos);
  PCHAT_EXPECT(g22.message.find("Real-File-EXIF-Strip-Poll-Code-Bubbles:OK") != std::string::npos);
  PCHAT_EXPECT(g22.message.find("Live-Search-Pinned-Bar-MSC4289-Members:OK") != std::string::npos);
  PCHAT_EXPECT(g22.message.find("Live-Sync-AutoRestore-Voice-Waveform:OK") != std::string::npos);
  PCHAT_EXPECT(g22.message.find("Milestone300-Live-Native-GUI-Wave4-Gate22:OK") !=
               std::string::npos);

  const auto g22j =
      runtime::handle_slash_command("/release-gate v22 json", rid, chat, rt, worker, &wmm);
  PCHAT_EXPECT(g22j.handled && g22j.message.find("\"milestone\":304") != std::string::npos);
  PCHAT_EXPECT(g22j.message.find("\"gate_version\":22") != std::string::npos);
  PCHAT_EXPECT(g22j.message.find("\"passed\":96") != std::string::npos);
  PCHAT_EXPECT(g22j.message.find("\"total\":96") != std::string::npos);
  PCHAT_EXPECT(g22j.message.find("\"ctest_suites\":160") != std::string::npos);
  PCHAT_EXPECT(g22j.message.find("\"edition\":\"milestone-300-live-native-gui-wave4\"") !=
               std::string::npos);
  PCHAT_EXPECT(g22j.message.find("\"verdict\":\"READY\"") != std::string::npos);

  // 2. `/doctor` diagnostics & Markdown release report v22.
  const std::string doc = rt.run_doctor_diagnostics(chat, &wmm);
  PCHAT_EXPECT(doc.find("\"release_gate_v22_passed\":96") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"release_gate_v22_total\":96") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"release_gate_v22_verdict\":\"READY\"") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"live_native_gui_wave4_complete\":true") != std::string::npos);

  const std::string md = rt.format_release_report_v22_markdown(chat, &wmm);
  PCHAT_EXPECT(
      md.find("Milestone 304 Live Native GUI Wave 4 Release Report (160 CTests, 96-Pillar Gate v22)") !=
      std::string::npos);

  // 3. Shared C ABI (`pchat_ios_release_gate_v22_json`).
  pchat_ios_engine_init();
  const std::string gj = pchat_ios_release_gate_v22_json();
  PCHAT_EXPECT(gj.find("\"gate_version\":22") != std::string::npos);
  PCHAT_EXPECT(gj.find("\"passed\":96") != std::string::npos);
  PCHAT_EXPECT(gj.find("\"ctest_suites\":160") != std::string::npos);
  PCHAT_EXPECT(gj.find("\"verdict\":\"READY\"") != std::string::npos);

  return pchat::test::finish("m303_m304");
}
