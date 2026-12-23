// SPDX-License-Identifier: AGPL-3.0-only
// Zero-dependency lightweight test harness header for C++26 module test binaries.
#pragma once

#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace pchat::test {

inline int g_checks = 0;
inline int g_failures = 0;

inline void expect(bool cond, std::string_view expr, const char *file, int line) {
  ++g_checks;
  if (!cond) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s:%d: %.*s\n", file, line, static_cast<int>(expr.size()),
                 expr.data());
  }
}

inline int finish(const char *suite) {
  if (g_failures > 0) {
    std::fprintf(stderr, "[%s] %d/%d checks FAILED\n", suite, g_failures, g_checks);
    return 1;
  }
  std::printf("[%s] all %d checks passed\n", suite, g_checks);
  return 0;
}

}  // namespace pchat::test

#define PCHAT_EXPECT(expr) ::pchat::test::expect(static_cast<bool>(expr), #expr, __FILE__, __LINE__)
