// SPDX-License-Identifier: AGPL-3.0-only
// pchat.core.types -- Strong domain identifiers, protocol kinds, and time units.
export module pchat.core.types;

import std;

export namespace pchat::core {

// Milliseconds since Unix epoch (UTC).
using moment = std::int64_t;

template <typename Tag>
struct strong_id {
  std::string value;

  [[nodiscard]] bool empty() const noexcept { return value.empty(); }
  [[nodiscard]] std::string_view view() const noexcept { return value; }
  friend bool operator==(const strong_id &, const strong_id &) = default;
  friend auto operator<=>(const strong_id &, const strong_id &) = default;
};

struct account_tag {};
struct room_tag {};
struct event_tag {};
struct user_tag {};
struct thread_tag {};
struct space_tag {};
struct folder_tag {};
struct session_tag {};
struct pane_tag {};
struct applet_tag {};

using account_id = strong_id<account_tag>;
using room_id = strong_id<room_tag>;
using event_id = strong_id<event_tag>;
using user_id = strong_id<user_tag>;
using thread_id = strong_id<thread_tag>;
using space_id = strong_id<space_tag>;
using folder_id = strong_id<folder_tag>;
using session_id = strong_id<session_tag>;
using pane_id = strong_id<pane_tag>;
using applet_id = strong_id<applet_tag>;

enum class protocol_kind : std::uint8_t {
  matrix = 0,
  irc = 1,
  xmpp = 2,
  agent = 3,
};

[[nodiscard]] constexpr std::string_view protocol_name(protocol_kind kind) noexcept {
  switch (kind) {
    case protocol_kind::matrix:
      return "matrix";
    case protocol_kind::irc:
      return "irc";
    case protocol_kind::xmpp:
      return "xmpp";
    case protocol_kind::agent:
      return "agent";
  }
  return "unknown";
}

[[nodiscard]] constexpr std::string_view protocol_badge(protocol_kind kind) noexcept {
  switch (kind) {
    case protocol_kind::matrix:
      return "MTX";
    case protocol_kind::irc:
      return "IRC";
    case protocol_kind::xmpp:
      return "XMPP";
    case protocol_kind::agent:
      return "AI";
  }
  return "?";
}

enum class room_kind : std::uint8_t {
  direct = 0,
  group = 1,
  space = 2,
  irc_channel = 3,
  xmpp_muc = 4,
  xmpp_mix = 5,
  agent_session = 6,
};

enum class encryption_state : std::uint8_t {
  none = 0,
  unverified = 1,
  verified = 2,
  warning = 3,
};

enum class delivery_state : std::uint8_t {
  synced = 0,
  local_echo = 1,
  offline_queued = 2,
  retrying = 3,
  failed = 4,
};

enum class notification_level : std::uint8_t {
  all_messages = 0,
  mentions_only = 1,
  muted = 2,
};

enum class presence_kind : std::uint8_t {
  offline = 0,
  online = 1,
  away = 2,
  busy = 3,
  invisible = 4,
};

enum class transport_proxy_kind : std::uint8_t {
  direct = 0,
  http = 1,
  socks5 = 2,
  tor = 3,
  i2p = 4,
  yggdrasil = 5,
};

}  // namespace pchat::core
