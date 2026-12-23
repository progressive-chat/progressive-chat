// SPDX-License-Identifier: AGPL-3.0-only
// pchat.platform.drawn -- Probe whether hardware GPU drawing is available.
module;
#include <SDL3/SDL.h>

export module pchat.platform.drawn;

import std;

export namespace pchat::platform {

[[nodiscard]] bool gpu_available() {
#if defined(__ANDROID__) || defined(__EMSCRIPTEN__) || defined(__APPLE__)
  return true;
#else
  if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
    return false;
  SDL_Window *probe =
      SDL_CreateWindow("", 1, 1, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
  if (!probe)
    return false;
  const bool has_gl = (SDL_GetWindowFlags(probe) & SDL_WINDOW_OPENGL) != 0u;
  SDL_GLContext ctx = has_gl ? SDL_GL_CreateContext(probe) : nullptr;
  if (ctx)
    SDL_GL_DestroyContext(ctx);
  SDL_DestroyWindow(probe);
  return ctx != nullptr;
#endif
}

}  // namespace pchat::platform
