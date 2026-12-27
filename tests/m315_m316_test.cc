// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 315 + Milestone 316 (166th Headless C++26 CTest Suite):
//   * M315: Pure C++26 Rich Markdown Span Parser (`parse_bubble_rich_spans`: bold,
//           italic, inline code, @mentions, https:// links, > quotes), Calendar Date
//           Dividers (`Today`/`Yesterday`/`YYYY-MM-DD`), Unread Line (`unread_divider_before`),
//           and Rich 2-Line Room List Cell Model (`build_native_room_row_cells`)
//   * M316: Native Selectable `NSAttributedString` Markdown Bubbles & 2-Line Voyage Room
//           Cells across macOS AppKit, iOS UIKit & Windows Win32 (`pchat_ios_room_row_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m315_m316;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.wm.layout;

using namespace pchat;

extern "C++" int main() {
  // 1. M315: Rich Markdown / @mention / URL / Quote span tokenizer.
  {
    const auto spans = wm::rich_canvas::parse_bubble_rich_spans(
        "> Quoted line\nHello **bold** *italic* `code()` @alice:matrix.org https://progressive.chat");
    bool has_quote = false, has_bold = false, has_italic = false, has_code = false,
         has_mention = false, has_link = false;
    for (const auto &s : spans) {
      if (s.kind == "quote" && s.text == "Quoted line") has_quote = true;
      if (s.kind == "bold" && s.text == "bold") has_bold = true;
      if (s.kind == "italic" && s.text == "italic") has_italic = true;
      if (s.kind == "code" && s.text == "code()") has_code = true;
      if (s.kind == "mention" && s.text == "@alice:matrix.org") has_mention = true;
      if (s.kind == "link" && s.text == "https://progressive.chat") has_link = true;
    }
    PCHAT_EXPECT(has_quote && has_bold && has_italic && has_code && has_mention && has_link);
  }

  // 2. M315: Calendar Date Dividers (`Yesterday` / `Today`) + Unread Divider after `fully_read`.
  {
    const core::moment day_ms = 86'400'000LL;
    const core::moment today_noon = 20'400LL * day_ms + 12LL * 3'600'000LL;
    core::timeline_event e1;
    e1.id = core::event_id{"$d1"};
    e1.sender = core::user_id{"@alice:local"};
    e1.body = "Yesterday message";
    e1.origin_server_ts = today_noon - day_ms;

    core::timeline_event e2;
    e2.id = core::event_id{"$d2"};
    e2.sender = core::user_id{"@bob:local"};
    e2.body = "Today unread message";
    e2.origin_server_ts = today_noon;

    const auto cells =
        wm::rich_canvas::build_native_bubble_cells({e1, e2}, {}, {}, 300'000, "$d1", today_noon);
    PCHAT_EXPECT(cells.size() == 2u);
    PCHAT_EXPECT(cells[0].date_divider == "Yesterday");
    PCHAT_EXPECT(!cells[0].unread_divider_before);
    PCHAT_EXPECT(cells[1].date_divider == "Today");
    PCHAT_EXPECT(cells[1].unread_divider_before);
    PCHAT_EXPECT(cells[1].time_hhmm ==
                 wm::rich_canvas::format_hhmm_local(today_noon));
    PCHAT_EXPECT(cells[1].time_hhmm.size() == 5u && cells[1].time_hhmm[2] == ':');
  }

  // 3. M316: Rich 2-Line Room List C ABI (`pchat_ios_room_row_json`) & Bubble Rich Spans JSON.
  {
    pchat_ios_engine_init();
    const std::string rj = pchat_ios_room_row_json(0);
    PCHAT_EXPECT(rj.find("\"avatar_initials\"") != std::string::npos);
    PCHAT_EXPECT(rj.find("\"last_preview\"") != std::string::npos);
    PCHAT_EXPECT(rj.find("\"unread_count\"") != std::string::npos);

    pchat_ios_submit_input("Check **Markdown** `c++26` https://progressive.chat");
    const std::string bj = pchat_ios_bubble_json(pchat_ios_bubble_count() - 1u);
    PCHAT_EXPECT(bj.find("\"rich_spans\":[") != std::string::npos);
    PCHAT_EXPECT(bj.find("\"date_divider\":\"Today\"") != std::string::npos);
    PCHAT_EXPECT(bj.find("\"time_hhmm\":\"") != std::string::npos);
  }

  return pchat::test::finish("m315_m316");
}
