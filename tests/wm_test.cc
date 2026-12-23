// SPDX-License-Identifier: AGPL-3.0-only
// Unit tests for Layer 4 in-app Quasi-Multi-Window Tiling Manager & Applet Registry.
module;
#include "tests.h"

export module pchat.test.wm;

import std;
import pchat.wm.layout;
import pchat.wm.applet;

int main() {
  using namespace pchat::wm;

  workspace_manager mgr;
  mgr.apply_chat_agent_radio_preset("!prog:matrix", "agent:pchat-core");
  PCHAT_EXPECT(mgr.leaf_count() == 3);

  const computed_layout layout = mgr.compute({0.0f, 0.0f, 1000.0f, 600.0f}, 4.0f);
  PCHAT_EXPECT(layout.panes.size() == 3);
  PCHAT_EXPECT(layout.dividers.size() == 2);

  // Maximize focused pane collapses visible layout to 1 full-viewport pane
  const std::uint32_t focused = mgr.focused_pane();
  mgr.toggle_maximize(focused);
  const computed_layout max_layout = mgr.compute({0.0f, 0.0f, 1000.0f, 600.0f}, 4.0f);
  PCHAT_EXPECT(max_layout.panes.size() == 1);
  PCHAT_EXPECT(max_layout.panes[0].bounds.w == 1000.0f && max_layout.panes[0].bounds.h == 600.0f);

  // Restore & close one pane
  mgr.toggle_maximize(focused);
  PCHAT_EXPECT(mgr.close_pane(focused));
  PCHAT_EXPECT(mgr.leaf_count() == 2);

  // Floating PiP applet
  const std::uint32_t pip_id = mgr.open_floating(applet_kind::progressive_radio, "Radio PiP",
                                                 "radio://stream", {700.0f, 450.0f, 280.0f, 120.0f});
  PCHAT_EXPECT(pip_id > 0 && mgr.floating_panes().size() == 1);

  // Applet registry contains Progressive Radio & future Progressive Browser
  applet_registry reg;
  reg.register_defaults();
  const auto *radio = reg.find("progressive.radio");
  const auto *browser = reg.find("progressive.browser");
  PCHAT_EXPECT(radio != nullptr && radio->mode == mount_mode::compiled_module_skiff);
  PCHAT_EXPECT(browser != nullptr && browser->kind == applet_kind::progressive_browser);

  return pchat::test::finish("pchat-wm-test");
}
