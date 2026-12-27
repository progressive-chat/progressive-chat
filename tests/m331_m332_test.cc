// SPDX-License-Identifier: AGPL-3.0-only
// M331-M332 tests: Interactive Agent Diff Cards directly inside native message bubbles
// (automatic unified diff parsing, file path, +/- line counts, and Apply/Discard actions).
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m331_m332;

import std;
import pchat.wm.layout;

extern "C++" int main() {
  using namespace pchat;

  // 1. M331: Pure C++26 unified diff parser on native_bubble_cell.
  {
    wm::rich_canvas::native_bubble_cell cell;
    const std::string diff =
        "Proposed patch:\n"
        "--- a/src/ui/window.cc\n"
        "+++ b/src/ui/window.cc\n"
        "@@ -10,3 +10,4 @@\n"
        "-old_line();\n"
        "+new_line_1();\n"
        "+new_line_2();\n";
    wm::rich_canvas::extract_agent_diff_summary(diff, cell);
    PCHAT_EXPECT(cell.has_diff_card);
    PCHAT_EXPECT(cell.diff_file_path == "src/ui/window.cc");
    PCHAT_EXPECT(cell.diff_added_lines == 2u);
    PCHAT_EXPECT(cell.diff_removed_lines == 1u);
    PCHAT_EXPECT(cell.diff_status == "pending");
  }

  // 2. M332: End-to-end C ABI bubble JSON + diff_apply & diff_discard status transitions.
  {
    pchat_ios_engine_init();
    const char *patch_msg =
        "--- a/src/app/program.cc\n"
        "+++ b/src/app/program.cc\n"
        "@@ -1,2 +1,3 @@\n"
        "-old();\n"
        "+better();\n"
        "+polished();\n";
    pchat_ios_submit_input(patch_msg);
    const std::size_t cnt = pchat_ios_bubble_count();
    PCHAT_EXPECT(cnt > 0u);
    const std::size_t idx = cnt - 1u;
    const std::string j0 = pchat_ios_bubble_json(idx);
    PCHAT_EXPECT(j0.find("\"has_diff_card\":true") != std::string::npos);
    PCHAT_EXPECT(j0.find("\"diff_file_path\":\"src/app/program.cc\"") != std::string::npos);
    PCHAT_EXPECT(j0.find("\"diff_added_lines\":2") != std::string::npos);
    PCHAT_EXPECT(j0.find("\"diff_removed_lines\":1") != std::string::npos);
    PCHAT_EXPECT(j0.find("\"diff_status\":\"pending\"") != std::string::npos);

    const std::string res_ap = pchat_ios_bubble_action(idx, "diff_apply");
    PCHAT_EXPECT(res_ap == "diff:applied");
    const std::string j1 = pchat_ios_bubble_json(idx);
    PCHAT_EXPECT(j1.find("\"diff_status\":\"applied\"") != std::string::npos);

    const std::string res_ds = pchat_ios_bubble_action(idx, "diff_discard");
    PCHAT_EXPECT(res_ds == "diff:discarded");
    const std::string j2 = pchat_ios_bubble_json(idx);
    PCHAT_EXPECT(j2.find("\"diff_status\":\"discarded\"") != std::string::npos);
  }

  return pchat::test::finish("m331_m332");
}
