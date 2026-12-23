// SPDX-License-Identifier: AGPL-3.0-only
// OS-backed CSPRNG implementation unit for pchat.crypto.primitives.
module;

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#elif defined(__APPLE__)
#include <stdlib.h>
#elif defined(__linux__) || defined(__ANDROID__)
#include <sys/random.h>
#endif

module pchat.crypto.primitives;

import std;

namespace pchat::crypto {

void random_bytes(std::span<std::uint8_t> out) {
  if (out.empty())
    return;
#if defined(_WIN32)
  if (::BCryptGenRandom(nullptr, out.data(), static_cast<ULONG>(out.size()),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0) {
    return;
  }
#elif defined(__APPLE__)
  ::arc4random_buf(out.data(), out.size());
  return;
#elif defined(__linux__) || defined(__ANDROID__)
  std::size_t off = 0;
  while (off < out.size()) {
    const ssize_t n = ::getrandom(out.data() + off, out.size() - off, 0);
    if (n > 0) {
      off += static_cast<std::size_t>(n);
    } else {
      break;
    }
  }
  if (off == out.size())
    return;
#endif
  // Portable fallback (e.g., WebAssembly Emscripten std::random_device -> WebCrypto).
  std::random_device rd;
  for (std::size_t i = 0; i < out.size(); ++i)
    out[i] = static_cast<std::uint8_t>(rd() & 0xFFu);
}

}  // namespace pchat::crypto
