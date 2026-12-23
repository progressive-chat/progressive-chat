// SPDX-License-Identifier: AGPL-3.0-only
// pchat.platform.kept -- Persistent directory for compiled Skia GPU shaders.
module;
#include <SDL3/SDL.h>

export module pchat.platform.kept;

import std;

export namespace pchat::platform {

[[nodiscard]] std::string gpu_program_cache_dir() {
#if defined(__EMSCRIPTEN__)
  return {};
#else
  char *dir = SDL_GetPrefPath("progressive-chat", "gpu-programs");
  if (!dir)
    return {};
  std::string out{dir};
  SDL_free(dir);
  return out;
#endif
}

}  // namespace pchat::platform
