// SPDX-License-Identifier: AGPL-3.0-only
// WebAssembly entrypoint mounting IndexedDB storage via skiff.platform.storage.
#include <cstdlib>

import std;
import skiff.platform.storage;

int pchat_main();

int main() {
  if (auto error = skiff::platform::storage::mount("/progressive-chat")) {
    std::println(std::cerr, "Could not mount browser storage: {}", *error);
    return 1;
  }
  ::setenv("XDG_CONFIG_HOME", "/progressive-chat/config", 1);
  ::setenv("XDG_STATE_HOME", "/progressive-chat/state", 1);
  ::setenv("XDG_CACHE_HOME", "/progressive-chat/cache", 1);
  const int rc = pchat_main();
  if (auto error = skiff::platform::storage::flush())
    std::println(std::cerr, "Could not flush browser storage: {}", *error);
  return rc;
}
