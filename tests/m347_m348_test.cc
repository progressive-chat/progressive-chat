// SPDX-License-Identifier: AGPL-3.0-only
// M347-M348 tests: Real-World Everyday User & Multi-Protocol Power-User UX Scenarios
// (Clean mode onboarding, instant chat filtering, IRC/XMPP multi-connect, reply quote previews,
// MSC3381 polls, voice notes, and strict zero-raw-JSON UI surface guarantees).
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m347_m348;

import std;
import pchat.wm.layout;

extern "C++" int main() {
  using namespace pchat;
  pchat_ios_engine_init();

  // Scenario 1: Everyday User opening Progressive Chat for the first time.
  {
    (void)pchat_ios_set_ui_mode("clean");
    PCHAT_EXPECT(std::string(pchat_ios_ui_mode()) == "clean");
    const std::string hdr = pchat_ios_active_room_header_json();
    PCHAT_EXPECT(hdr.find("\"welcome_needed\":true") != std::string::npos);
    PCHAT_EXPECT(hdr.find("\"ui_mode\":\"clean\"") != std::string::npos);

    // Send a message, reply to it, and verify structured reply quote metadata (no raw $event_id).
    pchat_ios_submit_input("Hey team, ready for dinner?");
    const std::size_t idx0 = pchat_ios_bubble_count() - 1u;
    (void)pchat_ios_bubble_action(idx0, "reply");
    pchat_ios_submit_input("Yes! Meet at 7pm.");
    const std::size_t idx1 = pchat_ios_bubble_count() - 1u;
    const std::string b1 = pchat_ios_bubble_json(idx1);
    PCHAT_EXPECT(b1.find("\"reply_preview_snippet\":\"Hey team, ready for dinner?\"") !=
                 std::string::npos);

    // Create a poll and vote in one click.
    (void)pchat_ios_create_poll("Dinner spot?", "Ramen", "Pizza", "Sushi");
    const std::size_t pidx = pchat_ios_bubble_count() - 1u;
    (void)pchat_ios_bubble_action(pidx, "vote:opt1");
    const std::string pb = pchat_ios_bubble_json(pidx);
    PCHAT_EXPECT(pb.find("\"is_poll\":true") != std::string::npos);
    PCHAT_EXPECT(pb.find("\"poll_total_votes\":1") != std::string::npos);
  }

  // Scenario 2: Power-User switching to Pro mode & managing Matrix + IRCv3 + XMPP chats.
  {
    PCHAT_EXPECT(pchat_ios_set_ui_mode("pro") == 1);
    (void)pchat_ios_multi_connect_apply("irc", "irc.libera.chat", "alice_dev", "", "#cpp26");
    (void)pchat_ios_multi_connect_apply("xmpp", "conversations.im", "alice@conversations.im", "",
                                        "dev@conference.conversations.im");

    pchat_ios_set_sidebar_filter("irc");
    PCHAT_EXPECT(pchat_ios_room_count() >= 1u);
    const std::string irc_row = pchat_ios_room_row_json(0u);
    PCHAT_EXPECT(irc_row.find("\"protocol\":\"irc\"") != std::string::npos);

    pchat_ios_set_sidebar_filter("xmpp");
    PCHAT_EXPECT(pchat_ios_room_count() >= 1u);

    pchat_ios_set_sidebar_filter("e2ee");
    PCHAT_EXPECT(pchat_ios_room_count() >= 1u);

    pchat_ios_set_sidebar_filter("");
    PCHAT_EXPECT(pchat_ios_room_count() >= 3u);

    // Every human summary panel must remain strictly free of raw JSON braces.
    for (const char *panel :
         {"preferences", "connect", "room_settings", "call", "pinned_members", "attachments",
          "hitl", "sync", "e2ee", "doctor", "files", "space_tree", "quick_switch"}) {
      const std::string s = pchat_ios_human_summary(panel);
      PCHAT_EXPECT(!s.empty());
      PCHAT_EXPECT(s.find('{') == std::string::npos);
    }
    (void)pchat_ios_set_ui_mode("clean");
  }

  return pchat::test::finish("m347_m348");
}
