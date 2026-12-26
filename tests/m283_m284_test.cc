// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 283 + Milestone 284 (150th Headless C++26 CTest Suite):
//   * M283: Native macOS AppKit Bubble Cells (`NSTableView` + `PChatDropRootView` Finder Drop +
//           Inline `+1`/`Reply`/`Thr` Bubble Buttons + Dock Unread Badge)
//   * M284: Native iOS/iPadOS UIKit `PChatBubbleCell` (`UITableView` + Leading/Trailing Swipe
//           Actions + `UIDocumentPickerViewController` Files App Staging + Base64 Media Decoding)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m283_m284;

import std;

extern "C++" int main() {
  pchat_ios_engine_init();

  // 1. Native Bubble Cells lifecycle used directly by macOS NSTableView & iOS UITableView.
  const std::size_t n = pchat_ios_bubble_count();
  PCHAT_EXPECT(n > 0u);
  for (std::size_t i = 0; i < n; ++i) {
    const std::string bj = pchat_ios_bubble_json(i);
    PCHAT_EXPECT(bj.find("\"event_id\"") != std::string::npos);
    PCHAT_EXPECT(bj.find("\"avatar_initials\"") != std::string::npos);
    PCHAT_EXPECT(bj.find("\"avatar_argb\"") != std::string::npos);
    PCHAT_EXPECT(bj.find("\"shield_badge\"") != std::string::npos);
  }

  // 2. Inline bubble action buttons (macOS) & swipe actions (iOS).
  PCHAT_EXPECT(std::string(pchat_ios_bubble_action(0, "react_plus1")) == "reacted:+1");
  PCHAT_EXPECT(std::string(pchat_ios_bubble_action(0, "reply")).starts_with("reply:"));
  PCHAT_EXPECT(std::string(pchat_ios_bubble_action(0, "open_thread")).starts_with("thread:"));
  PCHAT_EXPECT(std::string(pchat_ios_bubble_action(0, "pin")).starts_with("pinned:"));
  const std::string td = pchat_ios_thread_drawer_json();
  PCHAT_EXPECT(td.find("\"open\":true") != std::string::npos);

  // 3. Finder Drag&Drop (macOS) & Files App Picker (iOS) staging.
  PCHAT_EXPECT(pchat_ios_drop_file("file:///Users/anton/Downloads/diagram.png", 96000) == 1);
  PCHAT_EXPECT(pchat_ios_drop_file("file:///Users/anton/Downloads/notes.pdf", 18000) == 1);
  const std::string dropped = pchat_ios_dropped_files_json();
  PCHAT_EXPECT(dropped.find("\"count\":2") != std::string::npos);
  PCHAT_EXPECT(dropped.find("\"image/png\"") != std::string::npos);
  PCHAT_EXPECT(dropped.find("\"application/pdf\"") != std::string::npos);
  pchat_ios_clear_dropped_files();
  PCHAT_EXPECT(std::string(pchat_ios_dropped_files_json()).find("\"count\":0") !=
               std::string::npos);

  // 4. Dock / OS Notification queue & acknowledge flow.
  const std::string notifs = pchat_ios_pending_notifications_json();
  PCHAT_EXPECT(notifs.find("\"pending\":[") != std::string::npos);
  PCHAT_EXPECT(pchat_ios_ack_notification("nonexistent-id") == 0);

  return pchat::test::finish("m283_m284");
}
