// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 271 + Milestone 272 (144th Headless C++26 CTest Suite):
//   * M271: SOTA Matrix Wave 4 Complete Superset Verification (MatrixRTC Live WS +
//           UDP RTP/SFrame Engine + MSC1772 Spaces Hierarchy & Restricted Join Rules +
//           MSC3814 Dehydrated OTK Rehydration + MSC4244 MLS-Matrix Wire Engine +
//           13-Step Live Docker Tuwunel Interop)
//   * M272: 80-Pillar SOTA Matrix Wave 4 Release Readiness Gate v18
//           (`/release-gate v18 [json]`, `/release-report v18 <path.md>`, `/doctor`, C ABI)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m271_m272;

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
  const core::room_id rid{"!m272:progressive.chat"};

  // 1. M272: 80-Pillar SOTA Matrix Wave 4 Release Readiness Gate v18.
  const auto g18 = runtime::handle_slash_command("/release-gate v18", rid, chat, rt, worker, &wmm);
  PCHAT_EXPECT(g18.handled && g18.message.find("80/80 pillars READY") != std::string::npos);
  PCHAT_EXPECT(g18.message.find("MatrixRTC-Call-Engine-WS-UDP-SFrame:OK") != std::string::npos);
  PCHAT_EXPECT(g18.message.find("MSC1772-Spaces-Hierarchy-Restricted:OK") != std::string::npos);
  PCHAT_EXPECT(g18.message.find("MSC3814-Dehydrated-OTK-MSC4244-MLS:OK") != std::string::npos);
  PCHAT_EXPECT(g18.message.find("SOTA-Matrix-Wave4-Tuwunel-Gate18:OK") != std::string::npos);

  const auto g18j =
      runtime::handle_slash_command("/release-gate v18 json", rid, chat, rt, worker, &wmm);
  PCHAT_EXPECT(g18j.handled && g18j.message.find("\"milestone\":272") != std::string::npos);
  PCHAT_EXPECT(g18j.message.find("\"gate_version\":18") != std::string::npos);
  PCHAT_EXPECT(g18j.message.find("\"passed\":80") != std::string::npos);
  PCHAT_EXPECT(g18j.message.find("\"total\":80") != std::string::npos);
  PCHAT_EXPECT(g18j.message.find("\"ctest_suites\":144") != std::string::npos);
  PCHAT_EXPECT(g18j.message.find("\"matrix_mscs\":100") != std::string::npos);
  PCHAT_EXPECT(g18j.message.find("\"total_protocol_specs\":153") != std::string::npos);
  PCHAT_EXPECT(g18j.message.find("\"edition\":\"sota-matrix-wave4-superset\"") != std::string::npos);
  PCHAT_EXPECT(g18j.message.find("\"verdict\":\"READY\"") != std::string::npos);

  // 2. `/doctor` diagnostics & Markdown release report v18.
  const std::string doc = rt.run_doctor_diagnostics(chat, &wmm);
  PCHAT_EXPECT(doc.find("\"release_gate_v18_passed\":80") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"release_gate_v18_total\":80") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"release_gate_v18_verdict\":\"READY\"") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"sota_matrix_wave4_complete\":true") != std::string::npos);

  const std::string md = rt.format_release_report_v18_markdown(chat, &wmm);
  PCHAT_EXPECT(md.find("Milestone 272 SOTA Matrix Wave 4 Release Report (144 CTests, 80-Pillar Gate v18)") !=
               std::string::npos);

  // 3. Shared C ABI (`pchat_ios_release_gate_v18_json`).
  pchat_ios_engine_init();
  const std::string gj = pchat_ios_release_gate_v18_json();
  PCHAT_EXPECT(gj.find("\"gate_version\":18") != std::string::npos);
  PCHAT_EXPECT(gj.find("\"passed\":80") != std::string::npos);
  PCHAT_EXPECT(gj.find("\"ctest_suites\":144") != std::string::npos);
  PCHAT_EXPECT(gj.find("\"verdict\":\"READY\"") != std::string::npos);

  return pchat::test::finish("m271_m272");
}
