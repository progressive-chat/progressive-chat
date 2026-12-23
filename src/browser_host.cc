// SPDX-License-Identifier: AGPL-3.0-only
// WebAssembly DOM mirror host via skiff.platform.browser.
import std;
import skiff.platform.window;
import skiff.platform.events;
import skiff.platform.browser;
import pchat.app.program;

extern "C" __attribute__((used)) void skiff_web_event(unsigned, const char *, const char *) {}

int pchat_run(pchat::app::program &one, const skiff::platform::window::options &opts,
              const skiff::platform::events::kinds &kinds) {
  return skiff::platform::browser::run(one, opts, kinds);
}
