// SPDX-License-Identifier: AGPL-3.0-only
// Native SDL3 + Skia window host (Linux, macOS, Windows, Android, iOS).
import std;
import skiff.platform.window;
import skiff.platform.events;
import pchat.app.program;

int pchat_run(pchat::app::program &one, const skiff::platform::window::options &opts,
              const skiff::platform::events::kinds &kinds) {
  return skiff::platform::window::run(one, opts, kinds);
}
