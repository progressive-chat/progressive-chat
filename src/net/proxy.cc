// SPDX-License-Identifier: AGPL-3.0-only
// pchat.net.proxy -- Per-account proxy and overlay network router:
// Direct, HTTP CONNECT, SOCKS5h (RFC 1928/1929, zero DNS leak), Tor (.onion
// stream isolation), I2P (.i2p), and Yggdrasil (.ygg / 0200::/7 IPv6).
export module pchat.net.proxy;

import std;
import pchat.core.types;
import pchat.crypto.primitives;

export namespace pchat::net {

struct proxy_config {
  core::transport_proxy_kind kind = core::transport_proxy_kind::direct;
  std::string proxy_host = "127.0.0.1";
  std::uint16_t proxy_port = 0;
  std::string username;
  std::string password;
  bool auto_route_onion = true;
  bool auto_route_i2p = true;
  std::uint16_t tor_socks_port = 9050;
  std::uint16_t i2p_http_port = 4444;
};

struct resolved_route {
  core::transport_proxy_kind effective_kind = core::transport_proxy_kind::direct;
  std::string connect_host;
  std::uint16_t connect_port = 0;
  std::string target_host;
  std::uint16_t target_port = 0;
  std::string auth_user;
  std::string auth_pass;
};

[[nodiscard]] inline bool is_yggdrasil_ipv6(std::string_view host) noexcept {
  // Yggdrasil overlay network occupies 0200::/7 (prefixes 02xx..03xx).
  if (host.size() < 4 || host.find(':') == std::string_view::npos)
    return false;
  auto lower = [](char c) -> char {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
  };
  const char c0 = lower(host[0]);
  const char c1 = lower(host[1]);
  const char c2 = lower(host[2]);
  if (c0 == '0' && (c1 == '2' || c1 == '3'))
    return true;
  if ((c0 == '2' || c0 == '3') && ((c1 >= '0' && c1 <= '9') || (c1 >= 'a' && c1 <= 'f')) &&
      ((c2 >= '0' && c2 <= '9') || (c2 >= 'a' && c2 <= 'f')))
    return true;
  return false;
}

// Resolve effective connection hop for a destination host/port + account proxy config.
[[nodiscard]] inline resolved_route resolve_route(const proxy_config &cfg,
                                                  std::string_view target_host,
                                                  std::uint16_t target_port,
                                                  std::string_view isolation_tag = {}) {
  resolved_route r;
  r.target_host = std::string(target_host);
  r.target_port = target_port;

  if (cfg.auto_route_onion && target_host.ends_with(".onion")) {
    r.effective_kind = core::transport_proxy_kind::tor;
    r.connect_host = "127.0.0.1";
    r.connect_port = cfg.tor_socks_port;
    if (!isolation_tag.empty()) {
      r.auth_user = std::string(isolation_tag);
      r.auth_pass = "isolate";
    }
    return r;
  }

  if (cfg.auto_route_i2p && target_host.ends_with(".i2p")) {
    r.effective_kind = core::transport_proxy_kind::i2p;
    r.connect_host = "127.0.0.1";
    r.connect_port = cfg.i2p_http_port;
    return r;
  }

  if (target_host.ends_with(".ygg") || is_yggdrasil_ipv6(target_host)) {
    r.effective_kind = core::transport_proxy_kind::yggdrasil;
    r.connect_host = std::string(target_host);
    r.connect_port = target_port;
    return r;
  }

  r.effective_kind = cfg.kind;
  if (cfg.kind == core::transport_proxy_kind::direct || cfg.proxy_host.empty() ||
      cfg.proxy_port == 0) {
    r.effective_kind = core::transport_proxy_kind::direct;
    r.connect_host = std::string(target_host);
    r.connect_port = target_port;
    return r;
  }

  r.connect_host = cfg.proxy_host;
  r.connect_port = cfg.proxy_port;
  r.auth_user = cfg.username;
  r.auth_pass = cfg.password;
  if (cfg.kind == core::transport_proxy_kind::tor && r.auth_user.empty() &&
      !isolation_tag.empty()) {
    r.auth_user = std::string(isolation_tag);
    r.auth_pass = "isolate";
  }
  return r;
}

// Build RFC 1928 SOCKS5 greeting packet.
[[nodiscard]] inline std::vector<std::uint8_t> build_socks5_greeting(bool with_userpass) {
  if (with_userpass)
    return {0x05u, 0x02u, 0x00u, 0x02u};  // No-auth + RFC 1929 Username/Password
  return {0x05u, 0x01u, 0x00u};
}

// Build RFC 1929 SOCKS5 username/password auth packet (also used for Tor stream isolation).
[[nodiscard]] inline std::vector<std::uint8_t> build_socks5_userpass(std::string_view user,
                                                                     std::string_view pass) {
  const std::size_t ulen = std::min<std::size_t>(user.size(), 255);
  const std::size_t plen = std::min<std::size_t>(pass.size(), 255);
  std::vector<std::uint8_t> out;
  out.reserve(3 + ulen + plen);
  out.push_back(0x01u);
  out.push_back(static_cast<std::uint8_t>(ulen));
  for (std::size_t i = 0; i < ulen; ++i)
    out.push_back(static_cast<std::uint8_t>(user[i]));
  out.push_back(static_cast<std::uint8_t>(plen));
  for (std::size_t i = 0; i < plen; ++i)
    out.push_back(static_cast<std::uint8_t>(pass[i]));
  return out;
}

// Build RFC 1928 SOCKS5h CONNECT request with domain name ATYP=0x03 (remote DNS resolution).
[[nodiscard]] inline std::optional<std::vector<std::uint8_t>> build_socks5_connect_domain(
    std::string_view host, std::uint16_t port) {
  if (host.empty() || host.size() > 255)
    return std::nullopt;
  std::vector<std::uint8_t> out;
  out.reserve(7 + host.size());
  out.push_back(0x05u);  // VER
  out.push_back(0x01u);  // CMD = CONNECT
  out.push_back(0x00u);  // RSV
  out.push_back(0x03u);  // ATYP = DOMAINNAME
  out.push_back(static_cast<std::uint8_t>(host.size()));
  for (char c : host)
    out.push_back(static_cast<std::uint8_t>(c));
  out.push_back(static_cast<std::uint8_t>((port >> 8) & 0xFFu));
  out.push_back(static_cast<std::uint8_t>(port & 0xFFu));
  return out;
}

// Build RFC 9110 HTTP CONNECT tunnel request.
[[nodiscard]] inline std::string build_http_connect_request(std::string_view target_host,
                                                            std::uint16_t target_port,
                                                            std::string_view user = {},
                                                            std::string_view pass = {}) {
  const std::string authority =
      (target_host.find(':') != std::string_view::npos ? ("[" + std::string(target_host) + "]")
                                                       : std::string(target_host)) +
      ":" + std::to_string(target_port);
  std::string req = "CONNECT " + authority + " HTTP/1.1\r\nHost: " + authority + "\r\n";
  if (!user.empty()) {
    const std::string creds = std::string(user) + ":" + std::string(pass);
    const std::string b64 = crypto::base64_encode(
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(creds.data()),
                                      creds.size()),
        true);
    req += "Proxy-Authorization: Basic " + b64 + "\r\n";
  }
  req += "\r\n";
  return req;
}

}  // namespace pchat::net
