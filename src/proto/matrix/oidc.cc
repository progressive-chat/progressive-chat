// SPDX-License-Identifier: AGPL-3.0-only
// pchat.proto.matrix.oidc -- Pure C++26 RFC 8252 Loopback OIDC Authorization
// Code + PKCE (S256) callback listener & full Matrix MSC3861/MSC2966 token
// exchange + /account/whoami resolution (0% Rust, cross-platform POSIX/Win32).
module;
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#elif !defined(__EMSCRIPTEN__)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

export module pchat.proto.matrix.oidc;

import std;
import pchat.core.types;
import pchat.crypto.primitives;
import pchat.net.proxy;
import pchat.net.http;
import pchat.net.transport;
import pchat.proto.matrix.client;

export namespace pchat::proto::matrix::oidc {

struct oidc_session_exchange {
  std::string homeserver;
  std::string client_id;
  std::string token_endpoint;
  core::user_id user;
  std::string device_id;
  std::string access_token;
  std::string refresh_token;
  std::int64_t expires_in_sec = 0;
  bool ok = false;
  std::string error;
};

// RFC 8252 Native App Loopback OIDC Redirect Listener (`http://127.0.0.1:<port>/callback`).
class oidc_loopback_listener {
 public:
  oidc_loopback_listener() = default;
  ~oidc_loopback_listener() { close(); }

  oidc_loopback_listener(const oidc_loopback_listener &) = delete;
  oidc_loopback_listener &operator=(const oidc_loopback_listener &) = delete;

  bool bind_loopback(std::uint16_t preferred_port = 0) {
    close();
#if defined(__EMSCRIPTEN__)
    last_error_ = "OIDC loopback listener is disabled in WebAssembly builds";
    return false;
#else
#if defined(_WIN32)
    WSADATA wsa{};
    if (::WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
      last_error_ = "WSAStartup failed";
      return false;
    }
    wsa_init_ = true;
    const SOCKET s = ::socket(AF_INET, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) {
      last_error_ = "socket() failed";
      return false;
    }
#else
    const int s = ::socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) {
      last_error_ = "socket() failed";
      return false;
    }
#endif
    int yes = 1;
    ::setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&yes), sizeof(yes));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(preferred_port);
    if (::bind(s, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 ||
        ::listen(s, 4) != 0) {
#if defined(_WIN32)
      ::closesocket(s);
#else
      ::close(s);
#endif
      last_error_ = "failed to bind/listen on 127.0.0.1";
      return false;
    }

    sockaddr_in bound{};
    socklen_t blen = sizeof(bound);
    if (::getsockname(s, reinterpret_cast<sockaddr *>(&bound), &blen) != 0) {
#if defined(_WIN32)
      ::closesocket(s);
#else
      ::close(s);
#endif
      last_error_ = "getsockname() failed";
      return false;
    }
    sock_ = s;
    port_ = ntohs(bound.sin_port);
    return true;
#endif
  }

  void close() noexcept {
#if !defined(__EMSCRIPTEN__)
#if defined(_WIN32)
    if (sock_ != INVALID_SOCKET) {
      ::closesocket(sock_);
      sock_ = INVALID_SOCKET;
    }
    if (wsa_init_) {
      ::WSACleanup();
      wsa_init_ = false;
    }
#else
    if (sock_ >= 0) {
      ::close(sock_);
      sock_ = -1;
    }
#endif
#endif
    port_ = 0;
  }

  [[nodiscard]] std::uint16_t port() const noexcept { return port_; }
  [[nodiscard]] std::string redirect_uri() const {
    return port_ == 0 ? std::string{} : ("http://127.0.0.1:" + std::to_string(port_) + "/callback");
  }
  [[nodiscard]] const std::string &last_error() const noexcept { return last_error_; }

  // Wait for one browser OIDC redirect on 127.0.0.1, validate CSRF state in constant time,
  // send a friendly HTML response, and return the parsed authorization code.
  [[nodiscard]] oidc_callback_params wait_for_callback(std::string_view expected_state,
                                                       std::int32_t timeout_ms = 60'000) {
    oidc_callback_params out;
#if defined(__EMSCRIPTEN__)
    (void)expected_state;
    (void)timeout_ms;
    out.error = "OIDC loopback listener is disabled in WebAssembly builds";
    return out;
#else
    if (port_ == 0) {
      out.error = "OIDC loopback listener is not bound";
      return out;
    }
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(sock_, &rfds);
    timeval tv{};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
#if defined(_WIN32)
    const int ready = ::select(0, &rfds, nullptr, nullptr, &tv);
#else
    const int ready = ::select(sock_ + 1, &rfds, nullptr, nullptr, &tv);
#endif
    if (ready <= 0) {
      out.error = ready == 0 ? "OIDC loopback callback timed out" : "select() failed";
      return out;
    }

    const auto client = ::accept(sock_, nullptr, nullptr);
#if defined(_WIN32)
    if (client == INVALID_SOCKET) {
#else
    if (client < 0) {
#endif
      out.error = "accept() failed";
      return out;
    }

    std::string req;
    char buf[2048];
    for (int i = 0; i < 8; ++i) {
      const int n = static_cast<int>(::recv(client, buf, sizeof(buf), 0));
      if (n <= 0)
        break;
      req.append(buf, static_cast<std::size_t>(n));
      if (req.find("\r\n\r\n") != std::string::npos || req.size() >= 8192u)
        break;
    }

    auto send_html = [&](std::string_view status_line, std::string_view html) {
      const std::string resp =
          "HTTP/1.1 " + std::string(status_line) +
          "\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: " +
          std::to_string(html.size()) + "\r\nConnection: close\r\n\r\n" + std::string(html);
      std::size_t off = 0;
#if defined(MSG_NOSIGNAL)
      constexpr int kSendFlags = MSG_NOSIGNAL;
#else
      constexpr int kSendFlags = 0;
#endif
      while (off < resp.size()) {
        const int n = static_cast<int>(
            ::send(client, resp.data() + off, static_cast<int>(resp.size() - off), kSendFlags));
        if (n <= 0)
          break;
        off += static_cast<std::size_t>(n);
      }
    };

    const std::size_t line_end = req.find("\r\n");
    const std::string_view req_line =
        line_end == std::string::npos ? std::string_view(req) : std::string_view(req).substr(0, line_end);
    const std::size_t sp1 = req_line.find(' ');
    const std::size_t sp2 = sp1 == std::string_view::npos ? std::string_view::npos
                                                          : req_line.find(' ', sp1 + 1);
    if (sp1 == std::string_view::npos || sp2 == std::string_view::npos) {
      send_html("400 Bad Request", "<html><body>Malformed OIDC callback request.</body></html>");
#if defined(_WIN32)
      ::closesocket(client);
#else
      ::close(client);
#endif
      out.error = "malformed HTTP request on OIDC callback";
      return out;
    }

    const std::string_view target = req_line.substr(sp1 + 1, sp2 - sp1 - 1);
    out = parse_oidc_callback_target(target);
    if (!expected_state.empty()) {
      const std::span<const std::uint8_t> exp_b(
          reinterpret_cast<const std::uint8_t *>(expected_state.data()), expected_state.size());
      const std::span<const std::uint8_t> got_b(
          reinterpret_cast<const std::uint8_t *>(out.state.data()), out.state.size());
      if (!crypto::constant_time_equal(exp_b, got_b)) {
        send_html("400 Bad Request",
                  "<html><body>Progressive Chat rejected OIDC state mismatch (CSRF guard).</body></html>");
#if defined(_WIN32)
        ::closesocket(client);
#else
        ::close(client);
#endif
        out.ok = false;
        out.code.clear();
        out.error = "OIDC state mismatch (possible CSRF)";
        return out;
      }
    }

    if (out.ok) {
      send_html("200 OK",
                "<html><body><h2>Progressive Chat signed in</h2>"
                "<p>Authentication complete. You may close this tab.</p></body></html>");
    } else {
      send_html("400 Bad Request",
                "<html><body><h2>Progressive Chat OIDC Error</h2><p>" + out.error +
                    "</p></body></html>");
    }

#if defined(_WIN32)
    ::closesocket(client);
#else
    ::close(client);
#endif
    return out;
#endif
  }

 private:
#if defined(_WIN32)
  SOCKET sock_ = INVALID_SOCKET;
  bool wsa_init_ = false;
#elif !defined(__EMSCRIPTEN__)
  int sock_ = -1;
#endif
  std::uint16_t port_ = 0;
  std::string last_error_;
};

// Complete OIDC code exchange against `token_endpoint` and resolve Matrix `user_id` & `device_id`
// via `GET /_matrix/client/v3/account/whoami`.
[[nodiscard]] inline oidc_session_exchange exchange_oidc_code_for_session(
    std::string_view homeserver_base, const oidc_metadata &meta, std::string_view client_id,
    std::string_view redirect_uri, std::string_view code, std::string_view code_verifier,
    const net::proxy_config &proxy = {}) {
  oidc_session_exchange out;
  out.homeserver = std::string(homeserver_base);
  out.client_id = std::string(client_id);
  out.token_endpoint = meta.token_endpoint;

  const net::http_request tok_req =
      build_oidc_token_request(meta, client_id, redirect_uri, code, code_verifier);
  const net::http_response tok_resp = net::perform_http(tok_req, proxy, "oidc-token");
  const oidc_token_result tok = parse_oidc_token_response(tok_resp);
  if (!tok.ok) {
    out.error = "OIDC token exchange failed: " + tok.error;
    return out;
  }

  out.access_token = tok.access_token;
  out.refresh_token = tok.refresh_token;
  out.expires_in_sec = tok.expires_in_sec;

  const net::http_request who_req = build_whoami_request(homeserver_base, tok.access_token);
  const net::http_response who_resp = net::perform_http(who_req, proxy, "oidc-whoami");
  const whoami_result who = parse_whoami_response(who_resp);
  if (!who.ok) {
    out.error = "Matrix /account/whoami failed: " + who.error;
    return out;
  }

  out.user = who.user;
  out.device_id = who.device_id.empty() ? std::string("PCHAT_OIDC") : who.device_id;
  out.ok = true;
  return out;
}

}  // namespace pchat::proto::matrix::oidc
