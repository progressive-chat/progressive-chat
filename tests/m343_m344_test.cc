// SPDX-License-Identifier: AGPL-3.0-only
// M343-M344 tests: Battle-Tested Interop Wave 9 116-Pillar Gate v27 (180 CTests),
// /release-gate v27 [json], /release-report v27, /doctor v27 fields & native bridge v27 JSON.
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m343_m344;

import std;

extern "C++" int main() {
  pchat_ios_engine_init();

  // 1. Direct C ABI 116-Pillar Battle-Tested Interop Wave 9 Gate v27 verification.
  {
    const char *raw = pchat_ios_release_gate_v27_json();
    PCHAT_EXPECT(raw != nullptr);
    const std::string j(raw ? raw : "");
    PCHAT_EXPECT(j.find("\"milestone\":344") != std::string::npos);
    PCHAT_EXPECT(j.find("\"gate_version\":27") != std::string::npos);
    PCHAT_EXPECT(j.find("\"passed\":116") != std::string::npos);
    PCHAT_EXPECT(j.find("\"total\":116") != std::string::npos);
    PCHAT_EXPECT(j.find("\"ctest_suites\":180") != std::string::npos);
    PCHAT_EXPECT(j.find("\"matrix_mscs\":100") != std::string::npos);
    PCHAT_EXPECT(j.find("\"total_protocol_specs\":153") != std::string::npos);
    PCHAT_EXPECT(j.find("\"edition\":\"battle-tested-interop-wave9\"") != std::string::npos);
    PCHAT_EXPECT(j.find("\"verdict\":\"READY\"") != std::string::npos);
    PCHAT_EXPECT(j.find("TwoUser-AliceBob-E2EE-Media-Pagination") != std::string::npos);
    PCHAT_EXPECT(j.find("Live-Sandboxed-Worktree-Diff-Rollback") != std::string::npos);
    PCHAT_EXPECT(j.find("Fast-SinglePass-Gate-CI-Concurrency") != std::string::npos);
    PCHAT_EXPECT(j.find("Battle-Tested-Interop-Wave9-Gate27") != std::string::npos);
  }

  // 2. Slash command /release-gate v27 + Single-Pass Inspector Tab 3 + /doctor telemetry.
  {
    pchat_ios_submit_input("/release-gate v27");
    const char *tab3 = pchat_ios_inspector_tab_text(3);
    PCHAT_EXPECT(tab3 != nullptr);
    const std::string t3(tab3 ? tab3 : "");
    PCHAT_EXPECT(t3.find("Release Gate v27") != std::string::npos);
    PCHAT_EXPECT(t3.find("\"passed\":116") != std::string::npos);

    const char *doc = pchat_ios_doctor_json();
    PCHAT_EXPECT(doc != nullptr);
    const std::string dj(doc ? doc : "");
    PCHAT_EXPECT(dj.find("\"release_gate_v27_total\":116") != std::string::npos);
    PCHAT_EXPECT(dj.find("\"battle_tested_interop_wave9_complete\":true") != std::string::npos);
  }

  return pchat::test::finish("m343_m344");
}
