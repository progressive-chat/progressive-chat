// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 197 + Milestone 198 (107th Headless C++26 CTest Suite):
//   * M197: Live Timeline Scroll Viewport Engine (`timeline_viewport_state`: clamped scroll-up/down,
//           reading-position lock with unread_below counter when new events arrive, jump_to_latest,
//           visible slice windowing) + Floating Skia Scroll/Latest Controls
//   * M198: Voyage Compact Reply/Edit/Thread Composer Context (`composer_context_state`), Message
//           Bubble Live Action Bar (`Reply`, `Edit`, `Thr`, `Pin`, `+1`), & Shared Native C ABI
//           (`pchat_ios_begin_reply`, `pchat_ios_cancel_composer_context`,
//            `pchat_ios_composer_context_json`, `pchat_ios_timeline_scroll`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m197_m198;

import std;
import pchat.wm.layout;

using namespace pchat;

extern "C++" int main() {
  // 1. M197: Timeline Scroll Viewport Engine (scroll, unread lock, clamp, jump_to_latest).
  {
    wm::rich_canvas::timeline_viewport_state vp;
    vp.page_size = 10u;
    const auto [s0, e0] = vp.visible_range(30u, 10u);
    PCHAT_EXPECT(s0 == 20u && e0 == 30u && !vp.is_scrolled_up());

    vp.scroll_by(8, 30u);
    PCHAT_EXPECT(vp.is_scrolled_up() && vp.scroll_offset_from_bottom == 8u);
    const auto [s1, e1] = vp.visible_range(30u, 10u);
    PCHAT_EXPECT(s1 == 12u && e1 == 22u);

    // Arriving messages while scrolled up MUST lock reading position & count unread_below!
    vp.on_new_events(3u);
    PCHAT_EXPECT(vp.scroll_offset_from_bottom == 11u && vp.unread_below == 3u);
    const auto [s2, e2] = vp.visible_range(33u, 10u);
    PCHAT_EXPECT(s2 == 12u && e2 == 22u);

    // Clamp at top of timeline (cannot scroll past max_offset).
    vp.scroll_by(500, 33u);
    PCHAT_EXPECT(vp.scroll_offset_from_bottom == 23u);
    const auto [s3, e3] = vp.visible_range(33u, 10u);
    PCHAT_EXPECT(s3 == 0u && e3 == 10u);

    // Jump to latest resets offset & unread_below cleanly.
    vp.jump_to_latest();
    PCHAT_EXPECT(!vp.is_scrolled_up() && vp.unread_below == 0u);
    PCHAT_EXPECT(vp.serialize_json(33u).find("\"scrolled_up\":false") != std::string::npos);
  }

  // 2. M198: Voyage Compact Reply / Edit / Thread Context State Machine.
  {
    wm::rich_canvas::composer_context_state ctx;
    PCHAT_EXPECT(!ctx.active() && ctx.summary_banner().empty());

    ctx.begin_reply("!hq:ex", "$ev42", "Alice", "Line one\nLine two", false);
    PCHAT_EXPECT(ctx.active());
    PCHAT_EXPECT(ctx.summary_banner() == "Replying to Alice: Line one Line two");
    PCHAT_EXPECT(ctx.serialize_json().find("\"mode\":\"reply\"") != std::string::npos);

    ctx.begin_edit("!hq:ex", "$ev99", "Typo here");
    PCHAT_EXPECT(ctx.summary_banner().find("Editing $ev99: Typo here") != std::string::npos);
    PCHAT_EXPECT(ctx.serialize_json().find("\"mode\":\"edit\"") != std::string::npos);

    ctx.begin_reply("!hq:ex", "$root1", "Bob", "Thread starter", true);
    PCHAT_EXPECT(ctx.summary_banner().find("Thread reply to Bob") != std::string::npos);

    ctx.clear();
    PCHAT_EXPECT(!ctx.active());
  }

  // 3. Shared Native C ABI Reply Context & Timeline Scroll round-trip.
  {
    pchat_ios_engine_init();
    pchat_ios_begin_reply("$ev-live-1", "Elena", "Can we ship Live UI v4?");
    const std::string c1 = pchat_ios_composer_context_json();
    PCHAT_EXPECT(c1.find("\"active\":true") != std::string::npos);
    PCHAT_EXPECT(c1.find("Replying to Elena") != std::string::npos);

    // Submitting a message while reply context is active attaches reply_to & clears context!
    pchat_ios_submit_input("Already shipping it!");
    const std::string c2 = pchat_ios_composer_context_json();
    PCHAT_EXPECT(c2.find("\"active\":false") != std::string::npos);

    pchat_ios_begin_reply("$ev-cancel", "Peer", "Cancel test");
    pchat_ios_cancel_composer_context();
    PCHAT_EXPECT(std::string(pchat_ios_composer_context_json()).find("\"active\":false") !=
                 std::string::npos);

    const std::string sc0 = pchat_ios_timeline_scroll(0);
    PCHAT_EXPECT(sc0.find("\"scrolled_up\":false") != std::string::npos);
  }

  return pchat::test::finish("m197_m198");
}
