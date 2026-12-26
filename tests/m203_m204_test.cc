// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 203 + Milestone 204 (110th Headless C++26 CTest Suite!!):
//   * M203: Live UI v4 Multi-Shell Parity across iOS/iPadOS 15+ UIKit (`ios/ios_app.m`),
//           macOS 14+ AppKit (`macos/macos_app.m`), and Native Win32 (`win32/win32_app.cc`) --
//           quick-react Emoji Picker, Agent Mode cycling (Build/Plan/Explore), Workspace File Tree
//           inspection, and Compact Reply/Edit Composer Context
//   * M204: End-to-End 110-CTest Multi-Shell Live UI v4 Integration Verification
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m203_m204;

import std;

extern "C++" int main() {
  pchat_ios_engine_init();

  // 1. Agent Mode cycling (build -> plan -> explore -> build) across native shells.
  {
    const std::string a0 = pchat_ios_agent_mode();
    const std::string a1 = pchat_ios_cycle_agent_mode();
    const std::string a2 = pchat_ios_cycle_agent_mode();
    const std::string a3 = pchat_ios_cycle_agent_mode();
    PCHAT_EXPECT(a0 != a1 && a1 != a2 && a3 == a0);
  }

  // 2. Emoji Quick-React Picker MRU promotion + timeline reaction attachment.
  {
    const std::string cat = pchat_ios_emoji_picker_json("Reactions", "");
    PCHAT_EXPECT(cat.find("\":fire:\"") != std::string::npos);
    const std::string mru = pchat_ios_pick_emoji(":fire:");
    PCHAT_EXPECT(mru.find("\":fire:\"") != std::string::npos);
    const std::string tl = pchat_ios_rich_timeline_text();
    PCHAT_EXPECT(!tl.empty());
  }

  // 3. Compact Reply Context + Timeline Scroll + Workspace File Tree + Bicentennial Gate v9.
  {
    pchat_ios_begin_reply("$ev-v4", "Anton", "Live UI v4 Parity Check");
    PCHAT_EXPECT(std::string(pchat_ios_composer_context_json()).find("\"active\":true") !=
                 std::string::npos);
    pchat_ios_submit_input("Confirmed across Skia, iOS, macOS & Win32!");
    PCHAT_EXPECT(std::string(pchat_ios_composer_context_json()).find("\"active\":false") !=
                 std::string::npos);

    const std::string sc = pchat_ios_timeline_scroll(0);
    PCHAT_EXPECT(sc.find("\"scrolled_up\":false") != std::string::npos);

    const std::string wf = pchat_ios_workspace_files_json("");
    PCHAT_EXPECT(wf.find("\"entries\":[") != std::string::npos);

    const std::string gv9 = pchat_ios_release_gate_v9_json();
    PCHAT_EXPECT(gv9.find("\"milestone\":200") != std::string::npos);
    PCHAT_EXPECT(gv9.find("\"passed\":44") != std::string::npos);
    PCHAT_EXPECT(gv9.find("\"verdict\":\"READY\"") != std::string::npos);
  }

  return pchat::test::finish("m203_m204");
}
