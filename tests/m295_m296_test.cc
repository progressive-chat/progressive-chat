// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 295 + Milestone 296 (156th Headless C++26 CTest Suite):
//   * M295: Live Native GUI Wave 3 Full Cross-Platform Parity Audit (AES-256-CTR Media
//           Upload Pipeline, Native Right-Click/Action-Sheet Context Menus, In-Place Edit,
//           Redact, Event Source JSON, macOS/iOS Media Lightbox, Win32 Clipboard & Space
//           Filter + Typing/Receipts Strip across macOS, iOS, Win32 & Voyage SDL3+Skia)
//   * M296: 92-Pillar Live Native GUI Wave 3 Release Readiness Gate v21
//           (`/release-gate v21 [json]`, `/release-report v21 <path.md>`, `/doctor`, C ABI)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m295_m296;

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
  const core::room_id rid{"!m296:progressive.chat"};

  // 1. M296: 92-Pillar Live Native GUI Wave 3 Release Readiness Gate v21.
  const auto g21 = runtime::handle_slash_command("/release-gate v21", rid, chat, rt, worker, &wmm);
  PCHAT_EXPECT(g21.handled && g21.message.find("92/92 pillars READY") != std::string::npos);
  PCHAT_EXPECT(g21.message.find("Encrypted-Media-Upload-Pipeline:OK") != std::string::npos);
  PCHAT_EXPECT(g21.message.find("Bubble-ContextMenu-Edit-Redact-Source:OK") != std::string::npos);
  PCHAT_EXPECT(g21.message.find("Cross-Platform-Lightbox-Space-Typing:OK") != std::string::npos);
  PCHAT_EXPECT(g21.message.find("Live-Native-GUI-Wave3-Gate21:OK") != std::string::npos);

  const auto g21j =
      runtime::handle_slash_command("/release-gate v21 json", rid, chat, rt, worker, &wmm);
  PCHAT_EXPECT(g21j.handled && g21j.message.find("\"milestone\":296") != std::string::npos);
  PCHAT_EXPECT(g21j.message.find("\"gate_version\":21") != std::string::npos);
  PCHAT_EXPECT(g21j.message.find("\"passed\":92") != std::string::npos);
  PCHAT_EXPECT(g21j.message.find("\"total\":92") != std::string::npos);
  PCHAT_EXPECT(g21j.message.find("\"ctest_suites\":156") != std::string::npos);
  PCHAT_EXPECT(g21j.message.find("\"edition\":\"live-native-gui-wave3\"") != std::string::npos);
  PCHAT_EXPECT(g21j.message.find("\"verdict\":\"READY\"") != std::string::npos);

  // 2. `/doctor` diagnostics & Markdown release report v21.
  const std::string doc = rt.run_doctor_diagnostics(chat, &wmm);
  PCHAT_EXPECT(doc.find("\"release_gate_v21_passed\":92") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"release_gate_v21_total\":92") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"release_gate_v21_verdict\":\"READY\"") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"live_native_gui_wave3_complete\":true") != std::string::npos);

  const std::string md = rt.format_release_report_v21_markdown(chat, &wmm);
  PCHAT_EXPECT(
      md.find("Milestone 296 Live Native GUI Wave 3 Release Report (156 CTests, 92-Pillar Gate v21)") !=
      std::string::npos);

  // 3. Shared C ABI (`pchat_ios_release_gate_v21_json`).
  pchat_ios_engine_init();
  const std::string gj = pchat_ios_release_gate_v21_json();
  PCHAT_EXPECT(gj.find("\"gate_version\":21") != std::string::npos);
  PCHAT_EXPECT(gj.find("\"passed\":92") != std::string::npos);
  PCHAT_EXPECT(gj.find("\"ctest_suites\":156") != std::string::npos);
  PCHAT_EXPECT(gj.find("\"verdict\":\"READY\"") != std::string::npos);

  return pchat::test::finish("m295_m296");
}
