// SPDX-License-Identifier: AGPL-3.0-only
// Shared application entrypoint invoked by Desktop, Android, iOS, and Web hosts.
import std;
import skiff.platform.window;
import skiff.platform.events;
import pchat.platform.kept;
import pchat.platform.drawn;
import pchat.app.program;

int pchat_run(pchat::app::program &one, const skiff::platform::window::options &opts,
              const skiff::platform::events::kinds &kinds);

int pchat_main() {
  const skiff::platform::events::kinds kinds;
  // Static storage avoids exceeding Android NativeActivity's compact thread stack.
  static std::optional<pchat::app::program> held;
  pchat::app::program &app = held.emplace();
  const skiff::platform::window::options opts{
      .title = "Progressive Chat",
      .width = 1200,
      .height = 760,
      .software = !pchat::platform::gpu_available(),
      .programs = pchat::platform::gpu_program_cache_dir(),
  };
  return pchat_run(app, opts, kinds);
}
