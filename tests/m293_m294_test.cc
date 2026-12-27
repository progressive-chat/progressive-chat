// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 293 + Milestone 294 (155th Headless C++26 CTest Suite):
//   * M293: Native Windows Win32 Wave 3 (Right-Click Bubble Context Menu + Clipboard
//           Copy + Composer Reply/Edit & Send-Files Strip + Space Filter Button)
//   * M294: Voyage SDL3+Skia Wave 3 (Inline Redact `Del` Button, `Send Files` Composer
//           Action, Top-Chrome `Spaces` Button & Multi-File Encrypted Upload Pipeline)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m293_m294;

import std;

extern "C++" int main() {
  pchat_ios_engine_init();

  // 1. Multi-file staged drop (Windows backslash paths) -> Batch Encrypted Send.
  PCHAT_EXPECT(pchat_ios_drop_file("C:\\Users\\anton\\Desktop\\win_shot.png", 64000) == 1);
  PCHAT_EXPECT(pchat_ios_drop_file("C:\\Users\\anton\\Documents\\spec.pdf", 22000) == 1);
  PCHAT_EXPECT(std::string(pchat_ios_dropped_files_json()).find("\"count\":2") !=
               std::string::npos);
  const std::string sent = pchat_ios_send_staged_files("Win32 batch upload");
  PCHAT_EXPECT(sent.find("\"sent_count\":2") != std::string::npos);
  PCHAT_EXPECT(std::string(pchat_ios_dropped_files_json()).find("\"count\":0") !=
               std::string::npos);

  // 2. Win32 right-click bubble context menu full action matrix.
  const std::size_t last = pchat_ios_bubble_count() - 1u;
  PCHAT_EXPECT(std::string(pchat_ios_bubble_action(last, "react_plus1")) == "reacted:+1");
  PCHAT_EXPECT(std::string(pchat_ios_bubble_action(last, "pin")).starts_with("pinned:"));
  const std::string src = pchat_ios_bubble_action(last, "view_source");
  PCHAT_EXPECT(src.find("\"mxc_url\"") != std::string::npos);
  PCHAT_EXPECT(src.find("\"mimetype\":\"application/pdf\"") != std::string::npos);

  // 3. Space cycling button + live typing/receipts strip.
  const std::size_t spn = pchat_ios_space_count();
  PCHAT_EXPECT(spn >= 1u);
  for (std::size_t i = 0; i < spn; ++i) {
    pchat_ios_select_space(i);
    PCHAT_EXPECT(pchat_ios_space_label(i) != nullptr);
  }
  pchat_ios_select_space(0);
  const std::string bar = pchat_ios_typing_receipts_bar();
  PCHAT_EXPECT(bar.find("Pins:") != std::string::npos);

  return pchat::test::finish("m293_m294");
}
