// SPDX-License-Identifier: AGPL-3.0-only
// pchat.proto.irc -- Pure C++26 sans-I/O RFC 1459 / RFC 2812 / IRCv3 parser
// and serializer (message-tags, server-time, batch, chathistory, CAP 302,
// SASL, draft/reply, draft/react, draft/typing, draft/read-marker).
export module pchat.proto.irc;

import std;

export namespace pchat::proto::irc {

struct prefix {
  std::string nick_or_server;
  std::string user;
  std::string host;

  [[nodiscard]] bool empty() const noexcept { return nick_or_server.empty(); }
  friend bool operator==(const prefix &, const prefix &) = default;
};

struct message {
  std::map<std::string, std::string, std::less<>> tags;
  prefix source;
  std::string command;
  std::vector<std::string> params;

  [[nodiscard]] std::string_view tag(std::string_view key,
                                     std::string_view fallback = {}) const noexcept {
    auto it = tags.find(key);
    return it == tags.end() ? fallback : std::string_view(it->second);
  }

  [[nodiscard]] std::string_view param(std::size_t idx,
                                       std::string_view fallback = {}) const noexcept {
    return idx < params.size() ? std::string_view(params[idx]) : fallback;
  }

  friend bool operator==(const message &, const message &) = default;
};

// IRCv3 tag value unescaping (\: -> ;, \s -> space, \\ -> \, \r -> CR, \n -> LF).
[[nodiscard]] inline std::string unescape_tag_value(std::string_view raw) {
  std::string out;
  out.reserve(raw.size());
  for (std::size_t i = 0; i < raw.size(); ++i) {
    if (raw[i] == '\\' && i + 1 < raw.size()) {
      const char next = raw[++i];
      switch (next) {
        case ':':
          out.push_back(';');
          break;
        case 's':
          out.push_back(' ');
          break;
        case '\\':
          out.push_back('\\');
          break;
        case 'r':
          out.push_back('\r');
          break;
        case 'n':
          out.push_back('\n');
          break;
        default:
          out.push_back(next);
          break;
      }
    } else if (raw[i] != '\\') {
      out.push_back(raw[i]);
    }
  }
  return out;
}

[[nodiscard]] inline std::string escape_tag_value(std::string_view val) {
  std::string out;
  out.reserve(val.size());
  for (char c : val) {
    switch (c) {
      case ';':
        out += "\\:";
        break;
      case ' ':
        out += "\\s";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\n':
        out += "\\n";
        break;
      default:
        out.push_back(c);
        break;
    }
  }
  return out;
}

[[nodiscard]] inline std::optional<message> parse_line(std::string_view raw) {
  while (!raw.empty() && (raw.back() == '\r' || raw.back() == '\n'))
    raw.remove_suffix(1);
  if (raw.empty())
    return std::nullopt;

  message msg;
  std::size_t pos = 0;
  auto skip_spaces = [&] {
    while (pos < raw.size() && raw[pos] == ' ')
      ++pos;
  };

  // Optional IRCv3 tags: @k1=v1;k2=v2
  if (raw[pos] == '@') {
    ++pos;
    const std::size_t end = raw.find(' ', pos);
    if (end == std::string_view::npos)
      return std::nullopt;
    std::string_view tag_block = raw.substr(pos, end - pos);
    pos = end;
    skip_spaces();
    while (!tag_block.empty()) {
      const std::size_t semi = tag_block.find(';');
      const std::string_view item =
          semi == std::string_view::npos ? tag_block : tag_block.substr(0, semi);
      tag_block = semi == std::string_view::npos ? std::string_view{} : tag_block.substr(semi + 1);
      if (item.empty())
        continue;
      const std::size_t eq = item.find('=');
      if (eq == std::string_view::npos) {
        msg.tags.insert_or_assign(std::string(item), std::string{});
      } else {
        msg.tags.insert_or_assign(std::string(item.substr(0, eq)),
                                  unescape_tag_value(item.substr(eq + 1)));
      }
    }
  }

  // Optional prefix: :nick!user@host
  if (pos < raw.size() && raw[pos] == ':') {
    ++pos;
    const std::size_t end = raw.find(' ', pos);
    if (end == std::string_view::npos)
      return std::nullopt;
    const std::string_view pfx = raw.substr(pos, end - pos);
    pos = end;
    skip_spaces();
    const std::size_t bang = pfx.find('!');
    const std::size_t at = pfx.find('@');
    if (bang != std::string_view::npos && at != std::string_view::npos && bang < at) {
      msg.source.nick_or_server = std::string(pfx.substr(0, bang));
      msg.source.user = std::string(pfx.substr(bang + 1, at - bang - 1));
      msg.source.host = std::string(pfx.substr(at + 1));
    } else if (at != std::string_view::npos) {
      msg.source.nick_or_server = std::string(pfx.substr(0, at));
      msg.source.host = std::string(pfx.substr(at + 1));
    } else {
      msg.source.nick_or_server = std::string(pfx);
    }
  }

  // Command
  if (pos >= raw.size())
    return std::nullopt;
  const std::size_t cmd_end = raw.find(' ', pos);
  if (cmd_end == std::string_view::npos) {
    msg.command = std::string(raw.substr(pos));
    return msg;
  }
  msg.command = std::string(raw.substr(pos, cmd_end - pos));
  pos = cmd_end;
  skip_spaces();

  // Parameters
  while (pos < raw.size()) {
    if (raw[pos] == ':') {
      msg.params.emplace_back(raw.substr(pos + 1));
      break;
    }
    const std::size_t next = raw.find(' ', pos);
    if (next == std::string_view::npos) {
      msg.params.emplace_back(raw.substr(pos));
      break;
    }
    msg.params.emplace_back(raw.substr(pos, next - pos));
    pos = next;
    skip_spaces();
  }
  return msg;
}

[[nodiscard]] inline std::string serialize_line(const message &msg) {
  std::string out;
  if (!msg.tags.empty()) {
    out.push_back('@');
    bool first = true;
    for (const auto &[k, v] : msg.tags) {
      if (!first)
        out.push_back(';');
      first = false;
      out += k;
      if (!v.empty()) {
        out.push_back('=');
        out += escape_tag_value(v);
      }
    }
    out.push_back(' ');
  }
  if (!msg.source.empty()) {
    out.push_back(':');
    out += msg.source.nick_or_server;
    if (!msg.source.user.empty()) {
      out.push_back('!');
      out += msg.source.user;
    }
    if (!msg.source.host.empty()) {
      out.push_back('@');
      out += msg.source.host;
    }
    out.push_back(' ');
  }
  out += msg.command;
  for (std::size_t i = 0; i < msg.params.size(); ++i) {
    out.push_back(' ');
    const bool is_last = (i + 1 == msg.params.size());
    const bool needs_colon =
        is_last && (msg.params[i].empty() || msg.params[i].front() == ':' ||
                    msg.params[i].find(' ') != std::string::npos);
    if (needs_colon)
      out.push_back(':');
    out += msg.params[i];
  }
  out += "\r\n";
  return out;
}

// Recommended modern IRCv3 capabilities requested during CAP LS 302.
[[nodiscard]] inline std::vector<std::string_view> desired_ircv3_caps() {
  return {
      "cap-notify",
      "sasl",
      "message-tags",
      "server-time",
      "batch",
      "echo-message",
      "labeled-response",
      "account-tag",
      "account-notify",
      "extended-join",
      "multi-prefix",
      "away-notify",
      "setname",
      "chghost",
      "invite-notify",
      "standard-replies",
      "chathistory",
      "draft/chathistory",
      "draft/read-marker",
      "draft/multiline",
      "draft/message-redaction",
      "draft/message-edit",
      "draft/reply",
      "draft/react",
      "draft/typing",
      "soju.im/bouncer-networks",
      "soju.im/bouncer-networks-notify",
  };
}

}  // namespace pchat::proto::irc
