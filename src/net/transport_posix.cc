// SPDX-License-Identifier: AGPL-3.0-only
// pchat.net.transport -- POSIX TCP + OpenSSL 3 TLS 1.2/1.3 transport with
// SOCKS5h/Tor and HTTP CONNECT proxy tunneling, persistent stream_socket
// (with STARTTLS upgrade for XMPP and direct TLS for IRCv3), Android CA roots,
// and incremental HTTP/SSE streaming.
module;

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#if defined(PCHAT_HAS_OPENSSL)
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#endif

export module pchat.net.transport;

import std;
import pchat.core.types;
import pchat.net.url;
import pchat.net.proxy;
import pchat.net.http;

namespace {

struct scoped_fd {
  int fd = -1;
  ~scoped_fd() {
    if (fd >= 0)
      ::close(fd);
  }
  scoped_fd() = default;
  explicit scoped_fd(int f) : fd(f) {}
  scoped_fd(const scoped_fd &) = delete;
  scoped_fd &operator=(const scoped_fd &) = delete;
};

int connect_tcp(const std::string &host, std::uint16_t port, std::int32_t timeout_ms,
                std::string &err_out) {
  static const bool kSigpipeIgnored = [] {
    (void)::signal(SIGPIPE, SIG_IGN);
    return true;
  }();
  (void)kSigpipeIgnored;
  addrinfo hints{};
  hints.ai_family = AF_UNSPEC;  // Supports both IPv4 and IPv6 (e.g. progressive.chat / Yggdrasil)
  hints.ai_socktype = SOCK_STREAM;

  const std::string port_str = std::to_string(port);
  addrinfo *res = nullptr;
  const int gai = ::getaddrinfo(host.c_str(), port_str.c_str(), &hints, &res);
  if (gai != 0 || !res) {
    err_out = std::string("DNS resolution failed: ") + ::gai_strerror(gai);
    return -1;
  }

  int connected = -1;
  for (addrinfo *p = res; p != nullptr; p = p->ai_next) {
    int fd = ::socket(p->ai_family, p->ai_socktype, p->ai_protocol);
    if (fd < 0)
      continue;
    timeval tv{};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    (void)::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#if defined(SO_NOSIGPIPE)
    int no_sigpipe = 1;
    (void)::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &no_sigpipe, sizeof(no_sigpipe));
#endif
    if (::connect(fd, p->ai_addr, p->ai_addrlen) == 0) {
      connected = fd;
      break;
    }
    ::close(fd);
  }
  ::freeaddrinfo(res);
  if (connected < 0)
    err_out = "TCP connect failed to " + host + ":" + port_str;
  return connected;
}

bool send_all_raw(int fd, std::span<const std::uint8_t> data) {
  std::size_t off = 0;
#if defined(MSG_NOSIGNAL)
  constexpr int kFlags = MSG_NOSIGNAL;
#else
  constexpr int kFlags = 0;
#endif
  while (off < data.size()) {
    const ssize_t n = ::send(fd, data.data() + off, data.size() - off, kFlags);
    if (n <= 0)
      return false;
    off += static_cast<std::size_t>(n);
  }
  return true;
}

bool recv_exact_raw(int fd, std::span<std::uint8_t> out) {
  std::size_t off = 0;
  while (off < out.size()) {
    const ssize_t n = ::recv(fd, out.data() + off, out.size() - off, 0);
    if (n <= 0)
      return false;
    off += static_cast<std::size_t>(n);
  }
  return true;
}

bool negotiate_proxy(int fd, const pchat::net::resolved_route &route, std::string &err_out) {
  using kind = pchat::core::transport_proxy_kind;
  if (route.effective_kind == kind::direct || route.effective_kind == kind::yggdrasil)
    return true;

  if (route.effective_kind == kind::socks5 || route.effective_kind == kind::tor) {
    const bool has_auth = !route.auth_user.empty();
    const auto greet = pchat::net::build_socks5_greeting(has_auth);
    if (!send_all_raw(fd, greet)) {
      err_out = "SOCKS5 greeting send failed";
      return false;
    }
    std::array<std::uint8_t, 2> reply{};
    if (!recv_exact_raw(fd, reply) || reply[0] != 0x05u) {
      err_out = "invalid SOCKS5 greeting reply";
      return false;
    }
    if (reply[1] == 0x02u) {
      const auto auth = pchat::net::build_socks5_userpass(route.auth_user, route.auth_pass);
      if (!send_all_raw(fd, auth)) {
        err_out = "SOCKS5 auth send failed";
        return false;
      }
      std::array<std::uint8_t, 2> auth_rep{};
      if (!recv_exact_raw(fd, auth_rep) || auth_rep[1] != 0x00u) {
        err_out = "SOCKS5 authentication rejected";
        return false;
      }
    } else if (reply[1] != 0x00u) {
      err_out = "SOCKS5 proxy rejected authentication methods";
      return false;
    }

    const auto req = pchat::net::build_socks5_connect_domain(route.target_host, route.target_port);
    if (!req || !send_all_raw(fd, *req)) {
      err_out = "SOCKS5 CONNECT send failed";
      return false;
    }
    std::array<std::uint8_t, 4> hdr{};
    if (!recv_exact_raw(fd, hdr) || hdr[0] != 0x05u || hdr[1] != 0x00u) {
      err_out = "SOCKS5 CONNECT failed";
      return false;
    }
    std::size_t skip = 2;  // Port
    if (hdr[3] == 0x01u)
      skip += 4;
    else if (hdr[3] == 0x04u)
      skip += 16;
    else if (hdr[3] == 0x03u) {
      std::uint8_t dlen = 0;
      if (!recv_exact_raw(fd, std::span<std::uint8_t>(&dlen, 1))) {
        err_out = "SOCKS5 reply truncated";
        return false;
      }
      skip += dlen;
    }
    std::vector<std::uint8_t> discard(skip);
    if (!recv_exact_raw(fd, discard)) {
      err_out = "SOCKS5 reply address truncated";
      return false;
    }
    return true;
  }

  if (route.effective_kind == kind::http || route.effective_kind == kind::i2p) {
    const std::string req = pchat::net::build_http_connect_request(
        route.target_host, route.target_port, route.auth_user, route.auth_pass);
    const std::span<const std::uint8_t> bytes(
        reinterpret_cast<const std::uint8_t *>(req.data()), req.size());
    if (!send_all_raw(fd, bytes)) {
      err_out = "HTTP CONNECT send failed";
      return false;
    }
    std::string resp_buf;
    char ch = 0;
    while (resp_buf.size() < 8192) {
      if (::recv(fd, &ch, 1, 0) <= 0)
        break;
      resp_buf.push_back(ch);
      if (resp_buf.size() >= 4 &&
          resp_buf.compare(resp_buf.size() - 4, 4, "\r\n\r\n") == 0)
        break;
    }
    if (resp_buf.find(" 200") == std::string::npos) {
      err_out = "HTTP CONNECT proxy refused tunnel";
      return false;
    }
    return true;
  }
  return true;
}

#if defined(PCHAT_HAS_OPENSSL)
void configure_ssl_ctx_ca(SSL_CTX *ctx) {
  ::SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
  ::SSL_CTX_set_default_verify_paths(ctx);
#if defined(__ANDROID__)
  // Android 10-15 system CA roots reside in Conscrypt APEX and /system/etc/security/cacerts.
  (void)::SSL_CTX_load_verify_locations(ctx, nullptr, "/apex/com.android.conscrypt/cacerts");
  (void)::SSL_CTX_load_verify_locations(ctx, nullptr, "/system/etc/security/cacerts");
#endif
  if (const char *ca_env = std::getenv("PCHAT_CA_BUNDLE"); ca_env && *ca_env)
    (void)::SSL_CTX_load_verify_locations(ctx, ca_env, nullptr);
  ::SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, nullptr);
}
#endif

}  // namespace

export namespace pchat::net {

[[nodiscard]] bool tls_supported() noexcept {
#if defined(PCHAT_HAS_OPENSSL)
  return true;
#else
  return false;
#endif
}

// Persistent bidirectional TCP/TLS stream socket supporting proxy tunneling and
// STARTTLS upgrade (used by live IRCv3, XMPP, and Icecast ICY audio sessions).
class stream_socket {
 public:
  stream_socket() = default;
  ~stream_socket() { close(); }

  stream_socket(const stream_socket &) = delete;
  stream_socket &operator=(const stream_socket &) = delete;

  bool connect(std::string_view host, std::uint16_t port, bool direct_tls,
               const proxy_config &proxy = {}, std::int32_t timeout_ms = 10'000,
               std::string_view isolation_tag = {}) {
    close();
    last_error_.clear();
    const resolved_route route = resolve_route(proxy, host, port, isolation_tag);
    std::string err;
    fd_ = connect_tcp(route.connect_host, route.connect_port, timeout_ms, err);
    if (fd_ < 0) {
      last_error_ = std::move(err);
      return false;
    }
    if (!negotiate_proxy(fd_, route, err)) {
      close();
      last_error_ = std::move(err);
      return false;
    }
    if (direct_tls) {
      if (!upgrade_to_tls(host)) {
        close();
        return false;
      }
    }
    return true;
  }

  bool upgrade_to_tls(std::string_view sni_host) {
    if (fd_ < 0) {
      last_error_ = "socket not connected";
      return false;
    }
    if (tls_active_)
      return true;
#if defined(PCHAT_HAS_OPENSSL)
    SSL_CTX *ctx = ::SSL_CTX_new(::TLS_client_method());
    if (!ctx) {
      last_error_ = "SSL_CTX_new failed";
      return false;
    }
    configure_ssl_ctx_ca(ctx);
    SSL *ssl = ::SSL_new(ctx);
    if (!ssl) {
      ::SSL_CTX_free(ctx);
      last_error_ = "SSL_new failed";
      return false;
    }
    const std::string host_str(sni_host);
    (void)::SSL_set_tlsext_host_name(ssl, host_str.c_str());
    (void)::SSL_set1_host(ssl, host_str.c_str());
    ::SSL_set_fd(ssl, fd_);
    if (::SSL_connect(ssl) != 1) {
      ::SSL_free(ssl);
      ::SSL_CTX_free(ctx);
      last_error_ = "TLS handshake failed";
      return false;
    }
    ssl_ctx_ = ctx;
    ssl_ = ssl;
    tls_active_ = true;
    return true;
#else
    (void)sni_host;
    last_error_ = "OpenSSL TLS support is disabled in this build target";
    return false;
#endif
  }

  bool write_all(std::span<const std::uint8_t> data) {
    if (fd_ < 0) {
      last_error_ = "socket closed";
      return false;
    }
    if (!tls_active_) {
      if (!send_all_raw(fd_, data)) {
        last_error_ = "TCP write failed";
        return false;
      }
      return true;
    }
#if defined(PCHAT_HAS_OPENSSL)
    auto *ssl = static_cast<SSL *>(ssl_);
    std::size_t sent = 0;
    while (sent < data.size()) {
      const int n =
          ::SSL_write(ssl, data.data() + sent, static_cast<int>(data.size() - sent));
      if (n <= 0) {
        last_error_ = "TLS write failed";
        return false;
      }
      sent += static_cast<std::size_t>(n);
    }
    return true;
#else
    return false;
#endif
  }

  bool write_text(std::string_view text) {
    return write_all(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t *>(text.data()), text.size()));
  }

  [[nodiscard]] std::ptrdiff_t read_some(std::span<std::uint8_t> buf) {
    if (fd_ < 0 || buf.empty())
      return -1;
    if (!tls_active_) {
      const ssize_t n = ::recv(fd_, buf.data(), buf.size(), 0);
      return static_cast<std::ptrdiff_t>(n);
    }
#if defined(PCHAT_HAS_OPENSSL)
    auto *ssl = static_cast<SSL *>(ssl_);
    const int n = ::SSL_read(ssl, buf.data(), static_cast<int>(buf.size()));
    return static_cast<std::ptrdiff_t>(n);
#else
    return -1;
#endif
  }

  void close() noexcept {
#if defined(PCHAT_HAS_OPENSSL)
    if (ssl_) {
      auto *ssl = static_cast<SSL *>(ssl_);
      ::SSL_shutdown(ssl);
      ::SSL_free(ssl);
      ssl_ = nullptr;
    }
    if (ssl_ctx_) {
      ::SSL_CTX_free(static_cast<SSL_CTX *>(ssl_ctx_));
      ssl_ctx_ = nullptr;
    }
#endif
    tls_active_ = false;
    if (fd_ >= 0) {
      ::close(fd_);
      fd_ = -1;
    }
  }

  [[nodiscard]] bool set_read_timeout(std::int32_t timeout_ms) noexcept {
    if (fd_ < 0)
      return false;
    timeval tv{};
    tv.tv_sec = std::max(timeout_ms, 1) / 1000;
    tv.tv_usec = (std::max(timeout_ms, 1) % 1000) * 1000;
    return ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0;
  }

  // Poll socket for incoming bytes (returns true if readable without blocking).
  [[nodiscard]] bool wait_readable(std::int32_t timeout_ms) noexcept {
    if (fd_ < 0)
      return false;
#if defined(PCHAT_HAS_OPENSSL)
    if (tls_active_ && ssl_ && ::SSL_pending(static_cast<SSL *>(ssl_)) > 0)
      return true;
#endif
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fd_, &rfds);
    timeval tv{};
    tv.tv_sec = std::max(timeout_ms, 0) / 1000;
    tv.tv_usec = (std::max(timeout_ms, 0) % 1000) * 1000;
    return ::select(fd_ + 1, &rfds, nullptr, nullptr, &tv) > 0;
  }

  [[nodiscard]] bool is_open() const noexcept { return fd_ >= 0; }
  [[nodiscard]] bool is_tls() const noexcept { return tls_active_; }
  [[nodiscard]] const std::string &last_error() const noexcept { return last_error_; }

 private:
  int fd_ = -1;
  void *ssl_ctx_ = nullptr;
  void *ssl_ = nullptr;
  bool tls_active_ = false;
  std::string last_error_;
};

[[nodiscard]] http_response perform_http(const http_request &req,
                                         const proxy_config &proxy = {},
                                         std::string_view isolation_tag = {}) {
  http_response out;
  const parsed_url u = parse_url(req.url);
  if (!u.valid || (u.scheme != "http" && u.scheme != "https")) {
    out.error = "invalid HTTP/HTTPS URL";
    return out;
  }
  const bool use_tls = (u.scheme == "https");
#if !defined(PCHAT_HAS_OPENSSL)
  if (use_tls) {
    out.error = "OpenSSL TLS support is disabled in this build target";
    return out;
  }
#endif

  const resolved_route route = resolve_route(proxy, u.host, u.effective_port(), isolation_tag);
  std::string err;
  scoped_fd sock{connect_tcp(route.connect_host, route.connect_port, req.timeout_ms, err)};
  if (sock.fd < 0) {
    out.error = std::move(err);
    return out;
  }
  if (!negotiate_proxy(sock.fd, route, err)) {
    out.error = std::move(err);
    return out;
  }

  const std::string wire = encode_http1_request(req, u);
  std::string raw_response;

  if (!use_tls) {
    if (!send_all_raw(sock.fd,
                      std::span<const std::uint8_t>(
                          reinterpret_cast<const std::uint8_t *>(wire.data()), wire.size()))) {
      out.error = "socket write failed";
      return out;
    }
    char buf[4096];
    for (;;) {
      const ssize_t n = ::recv(sock.fd, buf, sizeof(buf), 0);
      if (n <= 0)
        break;
      raw_response.append(buf, static_cast<std::size_t>(n));
    }
  } else {
#if defined(PCHAT_HAS_OPENSSL)
    SSL_CTX *ctx = ::SSL_CTX_new(::TLS_client_method());
    if (!ctx) {
      out.error = "SSL_CTX_new failed";
      return out;
    }
    configure_ssl_ctx_ca(ctx);
    SSL *ssl = ::SSL_new(ctx);
    if (!ssl) {
      ::SSL_CTX_free(ctx);
      out.error = "SSL_new failed";
      return out;
    }
    (void)::SSL_set_tlsext_host_name(ssl, u.host.c_str());
    (void)::SSL_set1_host(ssl, u.host.c_str());
    ::SSL_set_fd(ssl, sock.fd);
    if (::SSL_connect(ssl) != 1) {
      ::SSL_free(ssl);
      ::SSL_CTX_free(ctx);
      out.error = "TLS handshake failed";
      return out;
    }
    std::size_t sent = 0;
    while (sent < wire.size()) {
      const int n = ::SSL_write(ssl, wire.data() + sent,
                                static_cast<int>(wire.size() - sent));
      if (n <= 0) {
        ::SSL_free(ssl);
        ::SSL_CTX_free(ctx);
        out.error = "TLS write failed";
        return out;
      }
      sent += static_cast<std::size_t>(n);
    }
    char buf[4096];
    for (;;) {
      const int n = ::SSL_read(ssl, buf, sizeof(buf));
      if (n <= 0)
        break;
      raw_response.append(buf, static_cast<std::size_t>(n));
    }
    ::SSL_shutdown(ssl);
    ::SSL_free(ssl);
    ::SSL_CTX_free(ctx);
#endif
  }

  return parse_http1_response(raw_response);
}

[[nodiscard]] http_response perform_http_stream(const http_request &req, http_stream_sink &sink,
                                                const proxy_config &proxy = {},
                                                std::string_view isolation_tag = {}) {
  http_response out;
  const parsed_url u = parse_url(req.url);
  if (!u.valid || (u.scheme != "http" && u.scheme != "https")) {
    out.error = "invalid HTTP/HTTPS URL";
    return out;
  }
  const bool use_tls = (u.scheme == "https");
#if !defined(PCHAT_HAS_OPENSSL)
  if (use_tls) {
    out.error = "OpenSSL TLS support is disabled in this build target";
    return out;
  }
#endif

  const resolved_route route = resolve_route(proxy, u.host, u.effective_port(), isolation_tag);
  std::string err;
  scoped_fd sock{connect_tcp(route.connect_host, route.connect_port, req.timeout_ms, err)};
  if (sock.fd < 0) {
    out.error = std::move(err);
    return out;
  }
  if (!negotiate_proxy(sock.fd, route, err)) {
    out.error = std::move(err);
    return out;
  }

  const std::string wire = encode_http1_request(req, u);
  std::string head_buf;
  bool headers_parsed = false;
  bool is_chunked = false;
  bool aborted = false;
  chunked_stream_decoder chunked;

  auto feed_wire = [&](std::string_view slice) -> bool {
    if (!headers_parsed) {
      head_buf.append(slice);
      const std::size_t sep = head_buf.find("\r\n\r\n");
      if (sep == std::string::npos)
        return head_buf.size() < 65536;
      const http_response parsed =
          parse_http1_response(std::string_view(head_buf).substr(0, sep + 4));
      out.status = parsed.status;
      out.reason = parsed.reason;
      out.headers_lower = parsed.headers_lower;
      out.error = parsed.error;
      if (!out.error.empty())
        return false;
      headers_parsed = true;
      is_chunked =
          ascii_lower(out.header("transfer-encoding")).find("chunked") != std::string::npos;
      if (!sink.on_headers(out.status, out.headers_lower)) {
        aborted = true;
        return false;
      }
      const std::string_view leftover = std::string_view(head_buf).substr(sep + 4);
      if (!leftover.empty()) {
        if (is_chunked) {
          const std::string dec = chunked.feed(leftover);
          if (!dec.empty() && !sink.on_body_chunk(dec)) {
            aborted = true;
            return false;
          }
          if (chunked.done())
            return false;
        } else if (!sink.on_body_chunk(leftover)) {
          aborted = true;
          return false;
        }
      }
      head_buf.clear();
      return true;
    }

    if (is_chunked) {
      const std::string dec = chunked.feed(slice);
      if (!dec.empty() && !sink.on_body_chunk(dec)) {
        aborted = true;
        return false;
      }
      return !chunked.done();
    }
    if (!sink.on_body_chunk(slice)) {
      aborted = true;
      return false;
    }
    return true;
  };

  if (!use_tls) {
    if (!send_all_raw(sock.fd,
                      std::span<const std::uint8_t>(
                          reinterpret_cast<const std::uint8_t *>(wire.data()), wire.size()))) {
      out.error = "socket write failed";
      return out;
    }
    char buf[4096];
    for (;;) {
      const ssize_t n = ::recv(sock.fd, buf, sizeof(buf), 0);
      if (n <= 0)
        break;
      if (!feed_wire(std::string_view(buf, static_cast<std::size_t>(n))))
        break;
    }
  } else {
#if defined(PCHAT_HAS_OPENSSL)
    SSL_CTX *ctx = ::SSL_CTX_new(::TLS_client_method());
    if (!ctx) {
      out.error = "SSL_CTX_new failed";
      return out;
    }
    configure_ssl_ctx_ca(ctx);
    SSL *ssl = ::SSL_new(ctx);
    if (!ssl) {
      ::SSL_CTX_free(ctx);
      out.error = "SSL_new failed";
      return out;
    }
    (void)::SSL_set_tlsext_host_name(ssl, u.host.c_str());
    (void)::SSL_set1_host(ssl, u.host.c_str());
    ::SSL_set_fd(ssl, sock.fd);
    if (::SSL_connect(ssl) != 1) {
      ::SSL_free(ssl);
      ::SSL_CTX_free(ctx);
      out.error = "TLS handshake failed";
      return out;
    }
    std::size_t sent = 0;
    while (sent < wire.size()) {
      const int n = ::SSL_write(ssl, wire.data() + sent, static_cast<int>(wire.size() - sent));
      if (n <= 0) {
        ::SSL_free(ssl);
        ::SSL_CTX_free(ctx);
        out.error = "TLS write failed";
        return out;
      }
      sent += static_cast<std::size_t>(n);
    }
    char buf[4096];
    for (;;) {
      const int n = ::SSL_read(ssl, buf, sizeof(buf));
      if (n <= 0)
        break;
      if (!feed_wire(std::string_view(buf, static_cast<std::size_t>(n))))
        break;
    }
    ::SSL_shutdown(ssl);
    ::SSL_free(ssl);
    ::SSL_CTX_free(ctx);
#endif
  }

  if (!headers_parsed && out.error.empty())
    out.error = aborted ? "stream aborted" : "incomplete HTTP headers";
  return out;
}

}  // namespace pchat::net
