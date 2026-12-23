// SPDX-License-Identifier: AGPL-3.0-only
// pchat.net.transport -- WebAssembly browser transport overlay (Emscripten).
export module pchat.net.transport;

import std;
import pchat.net.url;
import pchat.net.proxy;
import pchat.net.http;

export namespace pchat::net {

[[nodiscard]] bool tls_supported() noexcept { return true; }

[[nodiscard]] http_response perform_http(const http_request &, const proxy_config & = {},
                                         std::string_view = {}) {
  http_response resp;
  resp.error = "async browser fetch dispatch is handled on the browser worker thread";
  return resp;
}

}  // namespace pchat::net
