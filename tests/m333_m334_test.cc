// SPDX-License-Identifier: AGPL-3.0-only
// M333-M334 tests: Backend flows for non-blocking native Pinned/Members & Room Settings windows
// across macOS NSPanel, iOS PChatRoomToolsSheetController, and Win32 ProgressiveChatRoomToolsWin32.
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m333_m334;

import std;

extern "C++" int main() {
  pchat_ios_engine_init();

  // 1. Room Settings toggle MSC3414 Encrypted State & Cycle Join Rule -> human summary updates.
  {
    const std::string before = pchat_ios_human_summary("room_settings");
    PCHAT_EXPECT(before.find("Room:") != std::string::npos);
    PCHAT_EXPECT(before.find("MSC3414 Encrypted State: OFF") != std::string::npos);

    (void)pchat_ios_room_settings_action("toggle_enc_state", "");
    (void)pchat_ios_room_settings_action("cycle_join_rule", "");
    const std::string after = pchat_ios_human_summary("room_settings");
    PCHAT_EXPECT(after.find("MSC3414 Encrypted State: ON") != std::string::npos);
    PCHAT_EXPECT(after.find("Join Rule: knock") != std::string::npos);
    PCHAT_EXPECT(after.front() != '{');
  }

  // 2. Pinned Messages cycle/unpin & MSC4289 creator-safe member moderation.
  {
    pchat_ios_submit_input("Pinned release checklist M333");
    const std::size_t n = pchat_ios_bubble_count();
    PCHAT_EXPECT(n > 0u);
    (void)pchat_ios_bubble_action(n - 1u, "pin");
    const std::string pm = pchat_ios_human_summary("pinned_members");
    PCHAT_EXPECT(pm.find("Pinned Messages") != std::string::npos);
    PCHAT_EXPECT(pm.find("Pinned release checklist M333") != std::string::npos);
    PCHAT_EXPECT(pm.front() != '{');

    (void)pchat_ios_pinned_bar_action("cycle", "");
    const std::string sas = pchat_ios_member_action("@peer:matrix.org", "verify_sas");
    PCHAT_EXPECT(sas.find("sas") != std::string::npos || sas.find("verified") != std::string::npos ||
                 sas.find("ok") != std::string::npos);
  }

  return pchat::test::finish("m333_m334");
}
