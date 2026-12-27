// SPDX-License-Identifier: AGPL-3.0-only
// M357-M358 tests: 10/10 UX Polish Wave 11 Gate v29 (124 pillars, 187 CTests),
// /release-gate v29, /release-report v29, /doctor v29 telemetry, Coding Agent quick
// prompts ABI and workspace @file chips.
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m357_m358;

import std;

extern "C++" int main() {
  pchat_ios_engine_init();

  // 1. Direct C ABI 124-Pillar Wave 11 Gate v29 verification.
  {
    const char *raw = pchat_ios_release_gate_v29_json();
    PCHAT_EXPECT(raw != nullptr);
    const std::string j(raw ? raw : "");
    PCHAT_EXPECT(j.find("\"milestone\":358") != std::string::npos);
    PCHAT_EXPECT(j.find("\"gate_version\":29") != std::string::npos);
    PCHAT_EXPECT(j.find("\"passed\":124") != std::string::npos);
    PCHAT_EXPECT(j.find("\"total\":124") != std::string::npos);
    PCHAT_EXPECT(j.find("\"ctest_suites\":187") != std::string::npos);
    PCHAT_EXPECT(j.find("\"matrix_mscs\":100") != std::string::npos);
    PCHAT_EXPECT(j.find("\"total_protocol_specs\":153") != std::string::npos);
    PCHAT_EXPECT(j.find("\"edition\":\"ten-out-of-ten-ux-wave11\"") != std::string::npos);
    PCHAT_EXPECT(j.find("\"verdict\":\"READY\"") != std::string::npos);
    PCHAT_EXPECT(j.find("Zero-RAW-JSON-Human-Panels") != std::string::npos);
    PCHAT_EXPECT(j.find("Sidebar-Quick-Filters-Clean-Chrome") != std::string::npos);
    PCHAT_EXPECT(j.find("Hover-Pills-Win32-Autocomplete-iOS-Inline-Actions") != std::string::npos);
    PCHAT_EXPECT(j.find("Ten-Out-Of-Ten-UX-Wave11-Gate29") != std::string::npos);
  }

  // 2. Slash command /release-gate v29 via the single-pass inspector tab + /doctor telemetry.
  {
    pchat_ios_submit_input("/release-gate v29");
    const char *tab3 = pchat_ios_inspector_tab_text(3);
    PCHAT_EXPECT(tab3 != nullptr);
    const std::string t3(tab3 ? tab3 : "");
    PCHAT_EXPECT(t3.find("Release Gate v29") != std::string::npos);
    PCHAT_EXPECT(t3.find("\"passed\":124") != std::string::npos);

    const char *doc = pchat_ios_doctor_json();
    PCHAT_EXPECT(doc != nullptr);
    const std::string dj(doc ? doc : "");
    PCHAT_EXPECT(dj.find("\"release_gate_v29_total\":124") != std::string::npos);
    PCHAT_EXPECT(dj.find("\"ten_out_of_ten_ux_wave11_complete\":true") != std::string::npos);
  }

  // 3. M358: coding agent quick prompts and workspace @file chips.
  {
    const char *prompts = pchat_ios_quick_prompts_json();
    PCHAT_EXPECT(prompts != nullptr);
    const std::string pj(prompts ? prompts : "");
    for (const char *label : {"Fix Bug", "Write Tests", "Explain Diff", "Review PR", "Refactor"})
      PCHAT_EXPECT(pj.find(label) != std::string::npos);

    std::error_code ec;
    const auto tag = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto ws = std::filesystem::temp_directory_path(ec) / ("pchat_w11_" + tag);
    std::filesystem::create_directories(ws / "src", ec);
    {
      std::ofstream ofs(ws / "src" / "wave11.cc", std::ios::binary | std::ios::trunc);
      ofs << "int main() { return 11; }\n";
    }
    PCHAT_EXPECT(pchat_ios_set_workspace_root(ws.string().c_str()) == 1);
    const char *files = pchat_ios_workspace_quick_files_json();
    PCHAT_EXPECT(files != nullptr);
    const std::string fj(files ? files : "");
    PCHAT_EXPECT(fj.find("wave11.cc") != std::string::npos);
    std::filesystem::remove_all(ws, ec);
  }

  return pchat::test::finish("m357_m358");
}
