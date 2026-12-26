// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 205 + Milestone 206 (111th Headless C++26 CTest Suite):
//   * M205: Pure C++26 Inline Rich Card Extractor (`build_inline_rich_card`) for MSC2191 LaTeX
//           Display/Inline Math Cards, Markdown Pipe Table Cards & MSC3246 12-Bar Voice Note
//           Waveform Downsampler (`downsample_msc3246_waveform_12`)
//   * M206: Live Skia `message_row_node` Interactive Math, Table & Voice Waveform Scrubber Cards
module;
#include "tests.h"

export module pchat.test.m205_m206;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.wm.layout;

using namespace pchat;

extern "C++" int main() {
  // 1. MSC2191 LaTeX Display & Inline Math Cards.
  {
    core::timeline_event ev;
    ev.id = core::event_id{"$math1"};
    ev.body = "Euler identity: $$e^{i\\pi} + 1 = 0$$";
    const auto c = wm::rich_canvas::build_inline_rich_card(ev);
    PCHAT_EXPECT(c.kind == wm::rich_canvas::rich_inline_card_kind::latex_math);
    PCHAT_EXPECT(c.lines.size() == 1u && c.lines[0].find("e^{i\\pi}") != std::string::npos);

    core::timeline_event ev2;
    ev2.id = core::event_id{"$math2"};
    ev2.body = "Complexity is $O(N \\log N)$ per frame.";
    const auto c2 = wm::rich_canvas::build_inline_rich_card(ev2);
    PCHAT_EXPECT(c2.kind == wm::rich_canvas::rich_inline_card_kind::latex_math);
    PCHAT_EXPECT(c2.lines[0] == "O(N \\log N)");

    // Plain currency text with $ must NOT false-trigger LaTeX!
    core::timeline_event plain;
    plain.id = core::event_id{"$plain"};
    plain.body = "Price is $10 to $20 today.";
    PCHAT_EXPECT(wm::rich_canvas::build_inline_rich_card(plain).kind ==
                 wm::rich_canvas::rich_inline_card_kind::none);
  }

  // 2. Markdown Pipe Table Card extraction.
  {
    core::timeline_event ev;
    ev.id = core::event_id{"$tbl1"};
    ev.body = "| Proto | Specs |\n| --- | --- |\n| Matrix | 90 MSCs |\n| XMPP | 28 XEPs |";
    const auto c = wm::rich_canvas::build_inline_rich_card(ev);
    PCHAT_EXPECT(c.kind == wm::rich_canvas::rich_inline_card_kind::markdown_table);
    PCHAT_EXPECT(c.header.find("2 row(s)") != std::string::npos);
    PCHAT_EXPECT(c.lines.size() == 2u && c.lines[0].find("Proto") != std::string::npos);
  }

  // 3. MSC3246 Voice Note 12-Bar Waveform Scrubber & Active Playhead.
  {
    core::timeline_event ev;
    ev.id = core::event_id{"$voice1"};
    core::media_attachment att;
    att.mimetype = "audio/ogg";
    att.duration_ms = 65'000u;
    att.waveform = {100, 250, 500, 900, 1024, 800, 600, 400, 300, 700, 950, 200};
    ev.attachment = att;

    const auto stopped = wm::rich_canvas::build_inline_rich_card(ev, "", 0.0f);
    PCHAT_EXPECT(stopped.kind == wm::rich_canvas::rich_inline_card_kind::voice_waveform);
    PCHAT_EXPECT(stopped.header == "MSC3246 Voice Note (1:05)");
    PCHAT_EXPECT(!stopped.playing);
    PCHAT_EXPECT(stopped.waveform_12[4] >= 0.95f && stopped.waveform_12[0] <= 0.2f);

    const auto playing = wm::rich_canvas::build_inline_rich_card(ev, "$voice1", 0.5f);
    PCHAT_EXPECT(playing.playing && playing.playhead > 0.49f && playing.playhead < 0.51f);
  }

  return pchat::test::finish("m205_m206");
}
