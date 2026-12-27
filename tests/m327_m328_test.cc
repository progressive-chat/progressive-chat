// SPDX-License-Identifier: AGPL-3.0-only
// M327-M328 tests: Native UX Overhaul Wave 7 108-Pillar Gate v25 (172 CTests),
// /release-gate v25 [json], /release-report v25, /doctor v25 fields & native bridge v25 JSON.
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m327_m328;

import std;

extern "C++" int main() {
  pchat_ios_engine_init();

  // 1. Direct C ABI 108-Pillar Native UX Overhaul Gate v25 verification.
  {
    const char *raw = pchat_ios_release_gate_v25_json();
    PCHAT_EXPECT(raw != nullptr);
    const std::string j(raw ? raw : "");
    PCHAT_EXPECT(j.find("\"milestone\":328") != std::string::npos);
    PCHAT_EXPECT(j.find("\"gate_version\":25") != std::string::npos);
    PCHAT_EXPECT(j.find("\"passed\":108") != std::string::npos);
    PCHAT_EXPECT(j.find("\"total\":108") != std::string::npos);
    PCHAT_EXPECT(j.find("\"ctest_suites\":172") != std::string::npos);
    PCHAT_EXPECT(j.find("\"matrix_mscs\":100") != std::string::npos);
    PCHAT_EXPECT(j.find("\"total_protocol_specs\":153") != std::string::npos);
    PCHAT_EXPECT(j.find("\"edition\":\"native-ux-overhaul-wave7\"") != std::string::npos);
    PCHAT_EXPECT(j.find("\"verdict\":\"READY\"") != std::string::npos);
    PCHAT_EXPECT(j.find("Async-Sync-Scheduler-Real-PCM16-Mic") != std::string::npos);
    PCHAT_EXPECT(j.find("NonBlocking-macOS-NSPanels-iOS-Sheets") != std::string::npos);
    PCHAT_EXPECT(j.find("Win32-2Line-Rooms-Dialogs-Skia-Parity") != std::string::npos);
    PCHAT_EXPECT(j.find("Native-UX-Overhaul-Wave7-Gate25") != std::string::npos);
  }

  // 2. Slash command /release-gate v25 + Inspector Tab 3 + /doctor telemetry.
  {
    pchat_ios_submit_input("/release-gate v25");
    const char *tab3 = pchat_ios_inspector_tab_text(3);
    PCHAT_EXPECT(tab3 != nullptr);
    const std::string t3(tab3 ? tab3 : "");
    PCHAT_EXPECT(t3.find("Release Gate v25") != std::string::npos);
    PCHAT_EXPECT(t3.find("\"passed\":108") != std::string::npos);

    const char *doc = pchat_ios_doctor_json();
    PCHAT_EXPECT(doc != nullptr);
    const std::string dj(doc ? doc : "");
    PCHAT_EXPECT(dj.find("\"release_gate_v25_total\":108") != std::string::npos);
    PCHAT_EXPECT(dj.find("\"native_ux_overhaul_wave7_complete\":true") != std::string::npos);
  }

  return pchat::test::finish("m327_m328");
}
