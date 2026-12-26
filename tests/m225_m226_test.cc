// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 225 + Milestone 226 (121st Headless C++26 CTest Suite):
//   * M225: Interactive Multi-Protocol & AI Connect Wizard Model (`connect_wizard_model`:
//           5 protocol tabs Matrix/IRCv3/XMPP/AI/Proxy, 15 curated presets, injection-safe
//           custom command builder & canonical JSON)
//   * M226: Voyage Skia Connect Wizard Overlay (`connect_wizard_overlay`) & Shared Native C ABI
//           (`pchat_ios_connect_wizard_json`, `pchat_ios_connect_wizard_apply`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m225_m226;

import std;
import pchat.wm.layout;

using namespace pchat;

extern "C++" int main() {
  // 1. M225: Multi-Protocol & AI Connect Wizard 5 tabs + 15 presets + injection guard.
  {
    wm::rich_canvas::connect_wizard_model wiz;
    PCHAT_EXPECT(wiz.active_tab() == wm::rich_canvas::connect_wizard_tab::matrix);
    PCHAT_EXPECT(wiz.presets_for_active_tab().size() == 3u);
    PCHAT_EXPECT(wiz.set_tab_by_name("irc"));
    PCHAT_EXPECT(wiz.presets_for_active_tab().size() == 3u);
    PCHAT_EXPECT(wiz.set_tab_by_name("xmpp"));
    PCHAT_EXPECT(wiz.presets_for_active_tab().size() == 3u);
    PCHAT_EXPECT(wiz.set_tab_by_name("ai"));
    PCHAT_EXPECT(wiz.presets_for_active_tab().size() == 3u);
    PCHAT_EXPECT(wiz.set_tab_by_name("proxy"));
    PCHAT_EXPECT(wiz.presets_for_active_tab().size() == 3u);
    PCHAT_EXPECT(!wiz.set_tab_by_name("unknown"));

    const auto c1 = wm::rich_canvas::connect_wizard_model::build_custom_command(
        wm::rich_canvas::connect_wizard_tab::matrix, "https://matrix.org", "", "oidc");
    PCHAT_EXPECT(c1.has_value() && *c1 == "/oidc https://matrix.org");

    const auto c2 = wm::rich_canvas::connect_wizard_model::build_custom_command(
        wm::rich_canvas::connect_wizard_tab::ai, "deepseek", "deepseek-reasoner");
    PCHAT_EXPECT(c2.has_value() && *c2 == "/provider set deepseek deepseek-reasoner");

    // Control-char / whitespace command injection must be rejected.
    const auto bad = wm::rich_canvas::connect_wizard_model::build_custom_command(
        wm::rich_canvas::connect_wizard_tab::irc, "irc.libera.chat\n/shell rm", "nick");
    PCHAT_EXPECT(!bad.has_value());

    const std::string j = wiz.serialize_json();
    PCHAT_EXPECT(j.find("\"tab_name\":\"Proxy\"") != std::string::npos);
    PCHAT_EXPECT(j.find("\"total_presets\":15") != std::string::npos);
    PCHAT_EXPECT(j.find("\"proxy_tor\"") != std::string::npos);
  }

  // 2. M226: Shared Native C ABI Connect Wizard live apply (`proxy_tor` + `ai_deepseek`).
  {
    pchat_ios_engine_init();
    const std::string j_ai = pchat_ios_connect_wizard_json("ai");
    PCHAT_EXPECT(j_ai.find("\"tab_name\":\"AI\"") != std::string::npos);
    PCHAT_EXPECT(j_ai.find("\"ai_deepseek\"") != std::string::npos);

    const std::string res_tor = pchat_ios_connect_wizard_apply("proxy_tor");
    PCHAT_EXPECT(res_tor.find("\"last_preset\":\"proxy_tor\"") != std::string::npos);

    const std::string res_ds = pchat_ios_connect_wizard_apply("ai_deepseek");
    PCHAT_EXPECT(res_ds.find("\"last_preset\":\"ai_deepseek\"") != std::string::npos);
  }

  return pchat::test::finish("m225_m226");
}
