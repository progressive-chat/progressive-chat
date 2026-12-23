// SPDX-License-Identifier: AGPL-3.0-only
// Isolated translation unit for build version so commit-hash changes do not
// trigger global C++26 BMI recompilation.
module pchat.version;

import std;

#ifndef PCHAT_VERSION_STRING
#define PCHAT_VERSION_STRING "0.1.0-dev"
#endif

namespace pchat {

std::string_view version_string() noexcept {
  return PCHAT_VERSION_STRING;
}

std::string_view license_id() noexcept {
  return "AGPL-3.0-only";
}

}  // namespace pchat
