// SPDX-License-Identifier: AGPL-3.0-only
// pchat.net.transport -- Windows transport overlay (Winsock2 loopback + WinHTTP hook).
module;
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

export module pchat.net.transport;

import std;
import pchat.net.url;
import pchat.net.proxy;
import pchat.net.http;

export namespace pchat::net {

[[nodiscard]] bool tls_supported() noexcept { return false; }

[[nodiscard]] http_response perform_http(const http_request &req,
                                         const proxy_config & = {},
                                         std::string_view = {}) {
  http_response resp;
  const parsed_url u = parse_url(req.url);
  if (!u.valid) {
    resp.error = "invalid URL";
    return resp;
  }
  resp.error = "WinHTTP TLS transport pending Milestone 2 Windows integration";
  return resp;
}

[[nodiscard]] http_response perform_http_stream(const http_request &req, http_stream_sink &,
                                                const proxy_config &proxy = {},
                                                std::string_view isolation_tag = {}) {
  return perform_http(req, proxy, isolation_tag);
}

}  // namespace pchat::net
