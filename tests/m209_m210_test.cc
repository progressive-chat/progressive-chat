// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 209 + Milestone 210 (113th Headless C++26 CTest Suite):
//   * M209: Live Composer Attachment Staging Tray (`composer_attachment_tray`: MIME inference,
//           BlurHash DC preview swatch, E2EE toggle, 4-file cap, canonical JSON & Skia `+` tray)
//   * M210: Real-Time Markdown / LaTeX / Table / Secret-Leak Composer Draft Analyzer
//           (`analyze_markdown_draft`) & Shared Native C ABI (`pchat_ios_stage_attachment`,
//            `pchat_ios_clear_attachments`, `pchat_ios_attachment_tray_json`,
//            `pchat_ios_markdown_preview_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m209_m210;

import std;
import pchat.wm.layout;

using namespace pchat;

extern "C++" int main() {
  // 1. M209: Attachment Staging Tray (MIME inference, 4-item cap, E2EE toggle, remove/clear).
  {
    wm::rich_canvas::composer_attachment_tray tray;
    PCHAT_EXPECT(tray.empty() && tray.default_e2ee());
    PCHAT_EXPECT(tray.stage("screenshot.png", 92'000u, true));
    PCHAT_EXPECT(tray.stage("voice_memo.ogg", 14'500u, true));
    PCHAT_EXPECT(tray.stage("report.pdf", 210'000u, true));
    PCHAT_EXPECT(tray.stage("notes.md", 1'200u, true));
    PCHAT_EXPECT(!tray.stage("overflow.txt", 10u, true));  // capped at 4!
    PCHAT_EXPECT(tray.items()[0].mimetype == "image/png");
    PCHAT_EXPECT(tray.items()[1].mimetype == "audio/ogg");
    PCHAT_EXPECT(tray.items()[2].mimetype == "application/pdf");
    PCHAT_EXPECT(tray.compact_summary().find("Staged (4 E2EE):") != std::string::npos);

    tray.toggle_all_e2ee();
    PCHAT_EXPECT(!tray.default_e2ee() && !tray.items()[0].encrypt_e2ee);
    PCHAT_EXPECT(tray.remove(tray.items()[0].id) && tray.items().size() == 3u);
    tray.clear();
    PCHAT_EXPECT(tray.empty());
  }

  // 2. M210: Live Markdown & Secret-Leak Composer Draft Preview.
  {
    const auto p1 = wm::rich_canvas::analyze_markdown_draft(
        "> Check `code` and $$x^2 + y^2$$ with @alice");
    PCHAT_EXPECT(p1.has_quote && p1.has_code && p1.has_math && p1.has_mention);
    PCHAT_EXPECT(!p1.has_secret_warning);
    PCHAT_EXPECT(p1.badge_strip.find("[CODE]") != std::string::npos &&
                 p1.badge_strip.find("[MATH]") != std::string::npos);

    const auto p2 = wm::rich_canvas::analyze_markdown_draft("token = sk-live-secret12345");
    PCHAT_EXPECT(p2.has_secret_warning);
    PCHAT_EXPECT(p2.badge_strip.find("[!SECRET]") != std::string::npos);
  }

  // 3. Shared Native C ABI round-trip.
  {
    pchat_ios_engine_init();
    pchat_ios_clear_attachments();
    PCHAT_EXPECT(pchat_ios_stage_attachment("diagram.webp", 33'000u, 1) == 1);
    const std::string tj = pchat_ios_attachment_tray_json();
    PCHAT_EXPECT(tj.find("\"mimetype\":\"image/webp\"") != std::string::npos);
    pchat_ios_clear_attachments();
    PCHAT_EXPECT(std::string(pchat_ios_attachment_tray_json()).find("\"count\":0") !=
                 std::string::npos);

    const std::string pj = pchat_ios_markdown_preview_json("| A | B |\n| --- | --- |\n| 1 | 2 |");
    PCHAT_EXPECT(pj.find("\"has_table\":true") != std::string::npos);
  }

  return pchat::test::finish("m209_m210");
}
