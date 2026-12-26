// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 229 + Milestone 230 (123rd Headless C++26 CTest Suite):
//   * M229: Visual Side-by-Side Diff Toggle & Dual-Column Alignment inside `code_diff` Pane
//   * M230: Clickable MSC4095 Encrypted OpenGraph Link Preview Cards inside `message_row_node`
//           launching directly into compiled-in Progressive Browser
module;
#include "tests.h"

export module pchat.test.m229_m230;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.wm.layout;

using namespace pchat;

extern "C++" int main() {
  // 1. M229: Side-by-Side Diff dual-column alignment across multiple hunks.
  {
    const std::string multi =
        "@@ -1,3 +1,3 @@\n"
        " // header\n"
        "-int x = 1;\n"
        "+int x = 2;\n"
        "@@ -20,2 +20,3 @@\n"
        " return x;\n"
        "+// done\n";
    const auto sbs = wm::rich_canvas::build_side_by_side_diff(multi);
    PCHAT_EXPECT(sbs.hunk_count == 2u);
    PCHAT_EXPECT(sbs.removed_count == 1u && sbs.added_count == 2u);
    PCHAT_EXPECT(sbs.rows.size() == 6u);
    PCHAT_EXPECT(sbs.rows[2].kind == wm::rich_canvas::diff_row_kind::modified);
    PCHAT_EXPECT(sbs.rows[5].kind == wm::rich_canvas::diff_row_kind::added &&
                 sbs.rows[5].right_line == 21u);
  }

  // 2. M230: Clickable MSC4095 Link Preview Card (explicit preview vs inline URL fallback).
  {
    core::timeline_event e1;
    e1.id = core::event_id{"$m230-1"};
    e1.encrypted = true;
    e1.body = "Read https://spec.matrix.org/v1.16/client-server-api/ for Room v12 details.";
    const auto c1 = wm::rich_canvas::build_link_preview_card(e1);
    PCHAT_EXPECT(c1.valid && c1.embedded_encrypted);
    PCHAT_EXPECT(c1.host == "spec.matrix.org");
    PCHAT_EXPECT(c1.url == "https://spec.matrix.org/v1.16/client-server-api/");
    PCHAT_EXPECT(c1.badge == "[E2EE Preview]");

    core::timeline_event e2;
    e2.id = core::event_id{"$m230-2"};
    e2.body = "Plain message without URLs";
    PCHAT_EXPECT(!wm::rich_canvas::build_link_preview_card(e2).valid);
  }

  return pchat::test::finish("m229_m230");
}
