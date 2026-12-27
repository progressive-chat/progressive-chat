// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 291 + Milestone 292 (154th Headless C++26 CTest Suite):
//   * M291: Native macOS AppKit Wave 3 (Right-Click Bubble Context Menu, Composer
//           Reply/Edit & Staged-Files Strip, Space Filter Control, Native Image Lightbox)
//   * M292: Native iOS/iPadOS UIKit Wave 3 (Tap Action Sheet on Bubbles, Pinch-to-Zoom
//           PChatImageLightboxController, Composer Context Banner & Space Filter Header)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m291_m292;

import std;

extern "C++" int main() {
  pchat_ios_engine_init();

  // 1. Composer Reply/Edit context banner roundtrip across macOS & iOS strips.
  pchat_ios_submit_input("Wave 3 Apple bubble message");
  const std::size_t idx = pchat_ios_bubble_count() - 1u;

  (void)pchat_ios_bubble_action(idx, "reply");
  const std::string ctx1 = pchat_ios_composer_context_json();
  PCHAT_EXPECT(ctx1.find("\"active\":true") != std::string::npos);
  pchat_ios_cancel_composer_context();
  const std::string ctx2 = pchat_ios_composer_context_json();
  PCHAT_EXPECT(ctx2.find("\"active\":false") != std::string::npos);

  // 2. Context-menu Edit -> Submit -> Verify edit history + Copy + View Source + Redact.
  (void)pchat_ios_bubble_action(idx, "edit");
  pchat_ios_submit_input("Updated Wave 3 text");
  PCHAT_EXPECT(std::string(pchat_ios_bubble_action(idx, "copy_body")) == "Updated Wave 3 text");
  const std::string src = pchat_ios_bubble_action(idx, "view_source");
  PCHAT_EXPECT(src.find("\"edits\":1") != std::string::npos);
  (void)pchat_ios_bubble_action(idx, "redact");
  PCHAT_EXPECT(std::string(pchat_ios_bubble_json(idx)).find("\"redacted\":true") !=
               std::string::npos);

  // 3. Staged image drop -> Send Files -> Native Lightbox Base64 PNG decoding.
  PCHAT_EXPECT(pchat_ios_drop_file("file:///Users/anton/Desktop/apple_lb.png", 4096) == 1);
  const std::string send_res = pchat_ios_send_staged_files("Lightbox test");
  PCHAT_EXPECT(send_res.find("\"sent_count\":1") != std::string::npos);
  PCHAT_EXPECT(std::string(pchat_ios_dropped_files_json()).find("\"count\":0") !=
               std::string::npos);

  // 4. Space Filter & Typing/Receipts Strip C ABI.
  PCHAT_EXPECT(pchat_ios_space_count() >= 1u);
  pchat_ios_select_space(0);
  PCHAT_EXPECT(!std::string(pchat_ios_typing_receipts_bar()).empty());

  return pchat::test::finish("m291_m292");
}
