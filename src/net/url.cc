// SPDX-License-Identifier: AGPL-3.0-only
// pchat.net.url -- RFC 3986 URL parser (with IPv6/Yggdrasil bracketed hosts),
// percent encoding/decoding, Matrix mxc:// resolver, and .well-known builder.
export module pchat.net.url;

import std;

export namespace pchat::net {

struct parsed_url {
  std::string scheme;
  std::string userinfo;
  std::string host;  // Without surrounding [ ] for IPv6 literals
  bool is_ipv6 = false;
  std::uint16_t port = 0;
  std::string path = "/";
  std::string query;
  bool valid = false;

  [[nodiscard]] std::uint16_t effective_port() const noexcept {
    if (port != 0)
      return port;
    if (scheme == "https" || scheme == "wss")
      return 443;
    if (scheme == "http" || scheme == "ws")
      return 80;
    if (scheme == "ircs")
      return 6697;
    if (scheme == "irc")
      return 6667;
    if (scheme == "xmpp")
      return 5222;
    return 0;
  }

  [[nodiscard]] std::string host_header() const {
    const std::string h = is_ipv6 ? ("[" + host + "]") : host;
    const bool is_default =
        (port == 0) || ((scheme == "https" || scheme == "wss") && port == 443) ||
        ((scheme == "http" || scheme == "ws") && port == 80);
    return is_default ? h : (h + ":" + std::to_string(port));
  }

  [[nodiscard]] std::string request_target() const {
    const std::string p = path.empty() ? "/" : path;
    return query.empty() ? p : (p + "?" + query);
  }
};

[[nodiscard]] inline std::string url_encode(std::string_view input) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(input.size());
  for (unsigned char c : input) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ||
        c == '_' || c == '.' || c == '~') {
      out.push_back(static_cast<char>(c));
    } else {
      out.push_back('%');
      out.push_back(kHex[(c >> 4) & 0xFu]);
      out.push_back(kHex[c & 0xFu]);
    }
  }
  return out;
}

[[nodiscard]] inline std::string url_decode(std::string_view input, bool plus_as_space = false) {
  auto hex_val = [](char c) noexcept -> int {
    if (c >= '0' && c <= '9')
      return c - '0';
    if (c >= 'a' && c <= 'f')
      return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F')
      return 10 + (c - 'A');
    return -1;
  };
  std::string out;
  out.reserve(input.size());
  for (std::size_t i = 0; i < input.size(); ++i) {
    if (input[i] == '%' && i + 2 < input.size()) {
      const int hi = hex_val(input[i + 1]);
      const int lo = hex_val(input[i + 2]);
      if (hi >= 0 && lo >= 0) {
        out.push_back(static_cast<char>((hi << 4) | lo));
        i += 2;
        continue;
      }
    } else if (plus_as_space && input[i] == '+') {
      out.push_back(' ');
      continue;
    }
    out.push_back(input[i]);
  }
  return out;
}

[[nodiscard]] inline parsed_url parse_url(std::string_view raw) {
  parsed_url out;
  const std::size_t scheme_end = raw.find("://");
  if (scheme_end == std::string_view::npos || scheme_end == 0)
    return out;
  out.scheme.reserve(scheme_end);
  for (char c : raw.substr(0, scheme_end)) {
    const unsigned char u = static_cast<unsigned char>(c);
    out.scheme.push_back((u >= 'A' && u <= 'Z') ? static_cast<char>(u - 'A' + 'a') : c);
  }
  std::string_view rest = raw.substr(scheme_end + 3);
  const std::size_t slash = rest.find_first_of("/?#");
  std::string_view authority = slash == std::string_view::npos ? rest : rest.substr(0, slash);
  std::string_view tail = slash == std::string_view::npos ? std::string_view{} : rest.substr(slash);

  // Strip fragment
  if (const std::size_t hash = tail.find('#'); hash != std::string_view::npos)
    tail = tail.substr(0, hash);
  if (const std::size_t q = tail.find('?'); q != std::string_view::npos) {
    out.path = q == 0 ? "/" : std::string(tail.substr(0, q));
    out.query = std::string(tail.substr(q + 1));
  } else {
    out.path = tail.empty() ? "/" : std::string(tail);
  }

  // Optional userinfo@
  if (const std::size_t at = authority.rfind('@'); at != std::string_view::npos) {
    out.userinfo = std::string(authority.substr(0, at));
    authority = authority.substr(at + 1);
  }
  if (authority.empty())
    return out;

  if (authority.front() == '[') {
    const std::size_t close = authority.find(']');
    if (close == std::string_view::npos || close == 1)
      return out;
    out.is_ipv6 = true;
    out.host = std::string(authority.substr(1, close - 1));
    std::string_view after = authority.substr(close + 1);
    if (!after.empty()) {
      if (after.front() != ':')
        return out;
      after.remove_prefix(1);
      std::uint32_t port_num = 0;
      auto [ptr, ec] = std::from_chars(after.data(), after.data() + after.size(), port_num);
      if (ec != std::errc{} || ptr != after.data() + after.size() || port_num == 0 ||
          port_num > 65535)
        return out;
      out.port = static_cast<std::uint16_t>(port_num);
    }
  } else {
    const std::size_t colon = authority.rfind(':');
    if (colon != std::string_view::npos) {
      out.host = std::string(authority.substr(0, colon));
      const std::string_view port_str = authority.substr(colon + 1);
      std::uint32_t port_num = 0;
      auto [ptr, ec] =
          std::from_chars(port_str.data(), port_str.data() + port_str.size(), port_num);
      if (ec != std::errc{} || ptr != port_str.data() + port_str.size() || port_num == 0 ||
          port_num > 65535)
        return out;
      out.port = static_cast<std::uint16_t>(port_num);
    } else {
      out.host = std::string(authority);
    }
  }
  out.valid = !out.host.empty();
  return out;
}

// Resolve mxc://<server>/<media_id> to MSC3916 authenticated media download URL.
[[nodiscard]] inline std::optional<std::string> resolve_mxc_authenticated(
    std::string_view homeserver_base, std::string_view mxc_uri) {
  if (!mxc_uri.starts_with("mxc://"))
    return std::nullopt;
  const std::string_view rest = mxc_uri.substr(6);
  const std::size_t slash = rest.find('/');
  if (slash == std::string_view::npos || slash == 0 || slash + 1 >= rest.size())
    return std::nullopt;
  const std::string_view server = rest.substr(0, slash);
  const std::string_view media_id = rest.substr(slash + 1);
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  return base + "/_matrix/client/v1/media/download/" + url_encode(server) + "/" +
         url_encode(media_id);
}

}  // namespace pchat::net
