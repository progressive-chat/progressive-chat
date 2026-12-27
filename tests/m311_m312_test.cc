// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 311 + Milestone 312 (164th Headless C++26 CTest Suite -- 100-Pillar Gate!):
//   * M311: Centennial 100-Pillar Live Native GUI Wave 5 Full Cross-Platform Parity Audit
//           (MatrixRTC Live Call Window, Pure C++26 PCM16 WAV Synthesizer & Native OS Audio
//           Playback, Secret-Redacted Multi-Protocol Connect Forms for IRCv3/XMPP/AI/Proxy,
//           Inline Bubble HITL Approval Buttons, Native 4-Category Preferences Window &
//           Voyage SDL3+Skia Live Sync/Pinned Bar Parity)
//   * M312: Centennial 100-Pillar Release Readiness Gate v23
//           (`/release-gate v23 [json]`, `/release-report v23 <path.md>`, `/doctor`, C ABI)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m311_m312;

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
  const core::room_id rid{"!m312:progressive.chat"};

  // 1. M312: Centennial 100-Pillar Live Native GUI Wave 5 Release Readiness Gate v23.
  const auto g23 = runtime::handle_slash_command("/release-gate v23", rid, chat, rt, worker, &wmm);
  PCHAT_EXPECT(g23.handled && g23.message.find("100/100 pillars READY") != std::string::npos);
  PCHAT_EXPECT(g23.message.find("MatrixRTC-Call-Window-PCM16-OS-Audio:OK") != std::string::npos);
  PCHAT_EXPECT(g23.message.find("Multi-Protocol-Connect-Inline-HITL:OK") != std::string::npos);
  PCHAT_EXPECT(g23.message.find("Native-Preferences-4Cat-Skia-Parity:OK") != std::string::npos);
  PCHAT_EXPECT(g23.message.find("Centennial-100-Pillar-Wave5-Gate23:OK") != std::string::npos);

  const auto g23j =
      runtime::handle_slash_command("/release-gate v23 json", rid, chat, rt, worker, &wmm);
  PCHAT_EXPECT(g23j.handled && g23j.message.find("\"milestone\":312") != std::string::npos);
  PCHAT_EXPECT(g23j.message.find("\"gate_version\":23") != std::string::npos);
  PCHAT_EXPECT(g23j.message.find("\"passed\":100") != std::string::npos);
  PCHAT_EXPECT(g23j.message.find("\"total\":100") != std::string::npos);
  PCHAT_EXPECT(g23j.message.find("\"ctest_suites\":164") != std::string::npos);
  PCHAT_EXPECT(g23j.message.find("\"edition\":\"centennial-100-pillar-wave5\"") !=
               std::string::npos);
  PCHAT_EXPECT(g23j.message.find("\"verdict\":\"READY\"") != std::string::npos);

  // 2. `/doctor` diagnostics & Markdown release report v23.
  const std::string doc = rt.run_doctor_diagnostics(chat, &wmm);
  PCHAT_EXPECT(doc.find("\"release_gate_v23_passed\":100") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"release_gate_v23_total\":100") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"release_gate_v23_verdict\":\"READY\"") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"centennial_100_pillar_wave5_complete\":true") != std::string::npos);

  const std::string md = rt.format_release_report_v23_markdown(chat, &wmm);
  PCHAT_EXPECT(
      md.find("Milestone 312 Centennial 100-Pillar Wave 5 Release Report (164 CTests, 100-Pillar Gate v23)") !=
      std::string::npos);

  // 3. Shared C ABI (`pchat_ios_release_gate_v23_json`).
  pchat_ios_engine_init();
  const std::string gj = pchat_ios_release_gate_v23_json();
  PCHAT_EXPECT(gj.find("\"gate_version\":23") != std::string::npos);
  PCHAT_EXPECT(gj.find("\"passed\":100") != std::string::npos);
  PCHAT_EXPECT(gj.find("\"total\":100") != std::string::npos);
  PCHAT_EXPECT(gj.find("\"ctest_suites\":164") != std::string::npos);
  PCHAT_EXPECT(gj.find("\"verdict\":\"READY\"") != std::string::npos);

  return pchat::test::finish("m311_m312");
}
