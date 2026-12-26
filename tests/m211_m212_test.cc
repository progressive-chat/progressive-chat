// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 211 + Milestone 212 (114th Headless C++26 CTest Suite):
//   * M211: Live Split-IDE Quasi-WM Workspace Preset (`apply_ide_workspace_preset`: Chat |
//           Code/File Viewer with Explorer Tab + VT100 Terminal)
//   * M212: Interactive File-Explorer-to-Code-Viewer Binding in Voyage Skia + Shared C ABI
//           (`pchat_ios_preview_workspace_file` traversal-guarded reader)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m211_m212;

import std;
import pchat.wm.layout;

using namespace pchat;

extern "C++" int main() {
  // 1. M211: Live Split-IDE Quasi-WM Preset geometry & tab verification.
  {
    wm::workspace_manager wmm;
    wmm.apply_ide_workspace_preset("!dev:progressive.chat");
    const auto lay = wmm.compute({0.0f, 0.0f, 1280.0f, 800.0f});
    PCHAT_EXPECT(lay.panes.size() == 3u);
    PCHAT_EXPECT(lay.dividers.size() == 2u);

    bool has_chat = false;
    bool has_code_with_explorer_tab = false;
    bool has_vt100 = false;
    for (const auto &p : lay.panes) {
      if (!p.leaf || !p.leaf->current_tab())
        continue;
      const auto k = p.leaf->current_tab()->kind;
      if (k == wm::applet_kind::chat_timeline)
        has_chat = true;
      if (k == wm::applet_kind::code_diff && p.leaf->tabs.size() == 2u &&
          p.leaf->tabs[1].kind == wm::applet_kind::file_tree) {
        has_code_with_explorer_tab = true;
      }
      if (k == wm::applet_kind::terminal_pty)
        has_vt100 = true;
    }
    PCHAT_EXPECT(has_chat && has_code_with_explorer_tab && has_vt100);
  }

  // 2. M212: Shared C ABI `pchat_ios_preview_workspace_file` traversal defense.
  {
    pchat_ios_engine_init();
    const std::string esc = pchat_ios_preview_workspace_file("../../etc/passwd");
    PCHAT_EXPECT(esc.empty());
  }

  return pchat::test::finish("m211_m212");
}
