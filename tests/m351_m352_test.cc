// SPDX-License-Identifier: AGPL-3.0-only
// M351-M352 tests: 10/10 Universal UX Wave 10 120-Pillar Gate v28 (184 CTests),
// /release-gate v28 [json], /release-report v28, /doctor v28 fields & native bridge v28 JSON.
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m351_m352;

import std;

extern "C++" int main() {
  pchat_ios_engine_init();

  // 1. Direct C ABI 120-Pillar 10/10 Universal UX Wave 10 Gate v28 verification.
  {
    const char *raw = pchat_ios_release_gate_v28_json();
    PCHAT_EXPECT(raw != nullptr);
    const std::string j(raw ? raw : "");
    PCHAT_EXPECT(j.find("\"milestone\":352") != std::string::npos);
    PCHAT_EXPECT(j.find("\"gate_version\":28") != std::string::npos);
    PCHAT_EXPECT(j.find("\"passed\":120") != std::string::npos);
    PCHAT_EXPECT(j.find("\"total\":120") != std::string::npos);
    PCHAT_EXPECT(j.find("\"ctest_suites\":184") != std::string::npos);
    PCHAT_EXPECT(j.find("\"matrix_mscs\":100") != std::string::npos);
    PCHAT_EXPECT(j.find("\"total_protocol_specs\":153") != std::string::npos);
    PCHAT_EXPECT(j.find("\"edition\":\"ten-out-of-ten-ux-wave10\"") != std::string::npos);
    PCHAT_EXPECT(j.find("\"verdict\":\"READY\"") != std::string::npos);
    PCHAT_EXPECT(j.find("Clean-Pro-Agent-UX-Density-Modes") != std::string::npos);
    PCHAT_EXPECT(j.find("Native-Desktop-10of10-MacOS-Win32-UX") != std::string::npos);
    PCHAT_EXPECT(j.find("Mobile-iOS-Voyage-Skia-10of10-UX") != std::string::npos);
    PCHAT_EXPECT(j.find("Ten-Out-Of-Ten-UX-Wave10-Gate28") != std::string::npos);
  }

  // 2. Slash command /release-gate v28 + Single-Pass Inspector Tab 3 + /doctor telemetry.
  {
    pchat_ios_submit_input("/release-gate v28");
    const char *tab3 = pchat_ios_inspector_tab_text(3);
    PCHAT_EXPECT(tab3 != nullptr);
    const std::string t3(tab3 ? tab3 : "");
    PCHAT_EXPECT(t3.find("Release Gate v28") != std::string::npos);
    PCHAT_EXPECT(t3.find("\"passed\":120") != std::string::npos);

    const char *doc = pchat_ios_doctor_json();
    PCHAT_EXPECT(doc != nullptr);
    const std::string dj(doc ? doc : "");
    PCHAT_EXPECT(dj.find("\"release_gate_v28_total\":120") != std::string::npos);
    PCHAT_EXPECT(dj.find("\"ten_out_of_ten_ux_wave10_complete\":true") != std::string::npos);
  }

  return pchat::test::finish("m351_m352");
}
