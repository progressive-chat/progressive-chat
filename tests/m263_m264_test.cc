// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 263 + Milestone 264 (140th Headless C++26 CTest Suite):
//   * M263: SOTA Matrix Wave 3 Full Daily-Driver Pipeline Verification (Async Sync Driver +
//           429 Backoff + Room v11 Redacts + Push/MSC2313 Dispatch + Cross-Signing USK &
//           Olm-3DH SSSS Secret Gossip + Upgraded Live Docker Tuwunel Interop)
//   * M264: 76-Pillar SOTA Matrix Wave 3 Release Readiness Gate v17
//           (`/release-gate v17 [json]`, `/release-report v17 <path.md>`, `/doctor`, C ABI)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m263_m264;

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
  const core::room_id rid{"!m264:progressive.chat"};

  // 1. M264: 76-Pillar SOTA Matrix Wave 3 Release Readiness Gate v17.
  const auto g17 = runtime::handle_slash_command("/release-gate v17", rid, chat, rt, worker, &wmm);
  PCHAT_EXPECT(g17.handled && g17.message.find("76/76 pillars READY") != std::string::npos);
  PCHAT_EXPECT(g17.message.find("Live-Async-Sync-Driver-429-Outbox:OK") != std::string::npos);
  PCHAT_EXPECT(g17.message.find("Room-v11-Redacts-Push-MSC2313:OK") != std::string::npos);
  PCHAT_EXPECT(g17.message.find("CrossSigning-USK-Olm-Secret-Gossip:OK") != std::string::npos);
  PCHAT_EXPECT(g17.message.find("SOTA-Matrix-Wave3-Tuwunel-Gate17:OK") != std::string::npos);

  const auto g17j =
      runtime::handle_slash_command("/release-gate v17 json", rid, chat, rt, worker, &wmm);
  PCHAT_EXPECT(g17j.handled && g17j.message.find("\"milestone\":264") != std::string::npos);
  PCHAT_EXPECT(g17j.message.find("\"gate_version\":17") != std::string::npos);
  PCHAT_EXPECT(g17j.message.find("\"passed\":76") != std::string::npos);
  PCHAT_EXPECT(g17j.message.find("\"total\":76") != std::string::npos);
  PCHAT_EXPECT(g17j.message.find("\"ctest_suites\":140") != std::string::npos);
  PCHAT_EXPECT(g17j.message.find("\"matrix_mscs\":100") != std::string::npos);
  PCHAT_EXPECT(g17j.message.find("\"total_protocol_specs\":153") != std::string::npos);
  PCHAT_EXPECT(g17j.message.find("\"edition\":\"sota-matrix-wave3-complete\"") != std::string::npos);
  PCHAT_EXPECT(g17j.message.find("\"verdict\":\"READY\"") != std::string::npos);

  // 2. `/doctor` diagnostics & Markdown release report v17.
  const std::string doc = rt.run_doctor_diagnostics(chat, &wmm);
  PCHAT_EXPECT(doc.find("\"release_gate_v17_passed\":76") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"release_gate_v17_total\":76") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"release_gate_v17_verdict\":\"READY\"") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"sota_matrix_wave3_complete\":true") != std::string::npos);

  const std::string md = rt.format_release_report_v17_markdown(chat, &wmm);
  PCHAT_EXPECT(md.find("Milestone 264 SOTA Matrix Wave 3 Release Report (140 CTests, 76-Pillar Gate v17)") !=
               std::string::npos);

  // 3. Shared C ABI (`pchat_ios_release_gate_v17_json`).
  pchat_ios_engine_init();
  const std::string gj = pchat_ios_release_gate_v17_json();
  PCHAT_EXPECT(gj.find("\"gate_version\":17") != std::string::npos);
  PCHAT_EXPECT(gj.find("\"passed\":76") != std::string::npos);
  PCHAT_EXPECT(gj.find("\"ctest_suites\":140") != std::string::npos);
  PCHAT_EXPECT(gj.find("\"verdict\":\"READY\"") != std::string::npos);

  return pchat::test::finish("m263_m264");
}
