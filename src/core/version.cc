// SPDX-License-Identifier: AGPL-3.0-only
// pchat.version -- Isolated build version and git revision string.
export module pchat.version;

import std;

export namespace pchat {

[[nodiscard]] std::string_view version_string() noexcept;
[[nodiscard]] std::string_view license_id() noexcept;

}  // namespace pchat
