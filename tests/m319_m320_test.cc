// SPDX-License-Identifier: AGPL-3.0-only
// M319-M320 tests: Daily-Driver UI Polish Wave 6 104-Pillar Gate v24 (168 CTests),
// /release-gate v24 [json], /release-report v24, /doctor v24 fields, and native bridge v24 JSON.
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m319_m320;

import std;

extern "C++" int main() {
  pchat_ios_engine_init();

  // 1. Direct C ABI 104-Pillar Daily-Driver UX Gate v24 verification.
  {
    const char *raw = pchat_ios_release_gate_v24_json();
    PCHAT_EXPECT(raw != nullptr);
    const std::string j(raw ? raw : "");
    PCHAT_EXPECT(j.find("\"milestone\":320") != std::string::npos);
    PCHAT_EXPECT(j.find("\"gate_version\":24") != std::string::npos);
    PCHAT_EXPECT(j.find("\"passed\":104") != std::string::npos);
    PCHAT_EXPECT(j.find("\"total\":104") != std::string::npos);
    PCHAT_EXPECT(j.find("\"ctest_suites\":168") != std::string::npos);
    PCHAT_EXPECT(j.find("\"matrix_mscs\":100") != std::string::npos);
    PCHAT_EXPECT(j.find("\"total_protocol_specs\":153") != std::string::npos);
    PCHAT_EXPECT(j.find("\"edition\":\"daily-driver-ui-polish-wave6\"") != std::string::npos);
    PCHAT_EXPECT(j.find("\"verdict\":\"READY\"") != std::string::npos);
    PCHAT_EXPECT(j.find("Live-Matrix-Wire-AutoMedia-Pagination") != std::string::npos);
    PCHAT_EXPECT(j.find("Rich-Markdown-Dividers-2Line-Rooms") != std::string::npos);
    PCHAT_EXPECT(j.find("Skia-TopBar-Diet-ZeroJSON-Clipboard") != std::string::npos);
    PCHAT_EXPECT(j.find("Daily-Driver-UI-Polish-Wave6-Gate24") != std::string::npos);
  }

  // 2. Slash command /release-gate v24 + Inspector Tab 3 + /doctor telemetry.
  {
    pchat_ios_submit_input("/release-gate v24");
    const char *tab3 = pchat_ios_inspector_tab_text(3);
    PCHAT_EXPECT(tab3 != nullptr);
    const std::string t3(tab3 ? tab3 : "");
    PCHAT_EXPECT(t3.find("Release Gate v24") != std::string::npos);
    PCHAT_EXPECT(t3.find("\"passed\":104") != std::string::npos);

    const char *doc = pchat_ios_doctor_json();
    PCHAT_EXPECT(doc != nullptr);
    const std::string dj(doc ? doc : "");
    PCHAT_EXPECT(dj.find("\"release_gate_v24_total\":104") != std::string::npos);
    PCHAT_EXPECT(dj.find("\"daily_driver_ui_polish_wave6_complete\":true") != std::string::npos);
  }

  return pchat::test::finish("m319_m320");
}
