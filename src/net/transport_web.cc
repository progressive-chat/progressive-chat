// SPDX-License-Identifier: AGPL-3.0-only
// pchat.net.transport -- WebAssembly browser transport overlay (Emscripten).
export module pchat.net.transport;

import std;
import pchat.net.url;
import pchat.net.proxy;
import pchat.net.http;

export namespace pchat::net {

[[nodiscard]] bool tls_supported() noexcept { return true; }

class stream_socket {
 public:
  bool connect(std::string_view, std::uint16_t, bool, const proxy_config & = {},
               std::int32_t = 10'000, std::string_view = {}) {
    last_error_ = "raw TCP sockets require WebSocket/WebTransport bridge in browser builds";
    return false;
  }
  bool upgrade_to_tls(std::string_view) {
    last_error_ = "TLS upgrade is managed by the browser sandbox";
    return false;
  }
  bool write_all(std::span<const std::uint8_t>) { return false; }
  bool write_text(std::string_view) { return false; }
  [[nodiscard]] std::ptrdiff_t read_some(std::span<std::uint8_t>) { return -1; }
  [[nodiscard]] bool set_read_timeout(std::int32_t) noexcept { return false; }
  [[nodiscard]] bool wait_readable(std::int32_t) noexcept { return false; }
  void close() noexcept {}
  [[nodiscard]] bool is_open() const noexcept { return false; }
  [[nodiscard]] bool is_tls() const noexcept { return false; }
  [[nodiscard]] const std::string &last_error() const noexcept { return last_error_; }

 private:
  std::string last_error_;
};

[[nodiscard]] http_response perform_http(const http_request &, const proxy_config & = {},
                                         std::string_view = {}) {
  http_response resp;
  resp.error = "async browser fetch dispatch is handled on the browser worker thread";
  return resp;
}

[[nodiscard]] http_response perform_http_stream(const http_request &req, http_stream_sink &,
                                                const proxy_config &proxy = {},
                                                std::string_view isolation_tag = {}) {
  return perform_http(req, proxy, isolation_tag);
}

}  // namespace pchat::net
