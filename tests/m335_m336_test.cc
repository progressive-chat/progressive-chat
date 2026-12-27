// SPDX-License-Identifier: AGPL-3.0-only
// M335-M336 tests: Daily-Driver Final Wave 8 112-Pillar Gate v26 (176 CTests),
// /release-gate v26 [json], /release-report v26, /doctor v26 fields & native bridge v26 JSON.
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m335_m336;

import std;

extern "C++" int main() {
  pchat_ios_engine_init();

  // 1. Direct C ABI 112-Pillar Daily-Driver Final Wave 8 Gate v26 verification.
  {
    const char *raw = pchat_ios_release_gate_v26_json();
    PCHAT_EXPECT(raw != nullptr);
    const std::string j(raw ? raw : "");
    PCHAT_EXPECT(j.find("\"milestone\":336") != std::string::npos);
    PCHAT_EXPECT(j.find("\"gate_version\":26") != std::string::npos);
    PCHAT_EXPECT(j.find("\"passed\":112") != std::string::npos);
    PCHAT_EXPECT(j.find("\"total\":112") != std::string::npos);
    PCHAT_EXPECT(j.find("\"ctest_suites\":176") != std::string::npos);
    PCHAT_EXPECT(j.find("\"matrix_mscs\":100") != std::string::npos);
    PCHAT_EXPECT(j.find("\"total_protocol_specs\":153") != std::string::npos);
    PCHAT_EXPECT(j.find("\"edition\":\"daily-driver-final-wave8\"") != std::string::npos);
    PCHAT_EXPECT(j.find("\"verdict\":\"READY\"") != std::string::npos);
    PCHAT_EXPECT(j.find("Attachment-Preview-Strip-Win32-WaveIn-Mic") != std::string::npos);
    PCHAT_EXPECT(j.find("Interactive-Agent-Diff-Cards-In-Bubbles") != std::string::npos);
    PCHAT_EXPECT(j.find("NonBlocking-RoomTools-Pinned-Members-UI") != std::string::npos);
    PCHAT_EXPECT(j.find("Daily-Driver-Final-Wave8-Gate26") != std::string::npos);
  }

  // 2. Slash command /release-gate v26 + Inspector Tab 3 + /doctor telemetry.
  {
    pchat_ios_submit_input("/release-gate v26");
    const char *tab3 = pchat_ios_inspector_tab_text(3);
    PCHAT_EXPECT(tab3 != nullptr);
    const std::string t3(tab3 ? tab3 : "");
    PCHAT_EXPECT(t3.find("Release Gate v26") != std::string::npos);
    PCHAT_EXPECT(t3.find("\"passed\":112") != std::string::npos);

    const char *doc = pchat_ios_doctor_json();
    PCHAT_EXPECT(doc != nullptr);
    const std::string dj(doc ? doc : "");
    PCHAT_EXPECT(dj.find("\"release_gate_v26_total\":112") != std::string::npos);
    PCHAT_EXPECT(dj.find("\"daily_driver_final_wave8_complete\":true") != std::string::npos);
  }

  return pchat::test::finish("m335_m336");
}
