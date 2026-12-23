// SPDX-License-Identifier: AGPL-3.0-only
// Unit tests for Milestone 2 networking: URL/IPv6/Yggdrasil/mxc, SOCKS5h/Tor/
// I2P/HTTP CONNECT proxy routing, HTTP/1.1 + chunked + SSE, and RFC 6455 WebSocket.
module;
#include "tests.h"

export module pchat.test.net;

import std;
import pchat.core.types;
import pchat.net.url;
import pchat.net.proxy;
import pchat.net.http;
import pchat.net.ws;

int main() {
  using namespace pchat::net;

  // URL parsing (IPv4, IPv6 Yggdrasil, ports, query, MSC3916 mxc)
  const auto u1 = parse_url("https://[200:1234:abcd::1]:8448/_matrix/client/v3/sync?timeout=30000");
  PCHAT_EXPECT(u1.valid && u1.is_ipv6 && u1.host == "200:1234:abcd::1" && u1.effective_port() == 8448);
  PCHAT_EXPECT(u1.host_header() == "[200:1234:abcd::1]:8448");
  PCHAT_EXPECT(u1.request_target() == "/_matrix/client/v3/sync?timeout=30000");

  const auto mxc = resolve_mxc_authenticated("https://progressive.chat/", "mxc://matrix.org/abc123");
  PCHAT_EXPECT(mxc.has_value() &&
               *mxc == "https://progressive.chat/_matrix/client/v1/media/download/matrix.org/abc123");

  // Proxy routing: Tor .onion auto-isolation, I2P .i2p, Yggdrasil .ygg & 0200::/7
  proxy_config cfg;
  const auto tor_route = resolve_route(cfg, "example123456.onion", 443, "acc-matrix");
  PCHAT_EXPECT(tor_route.effective_kind == pchat::core::transport_proxy_kind::tor);
  PCHAT_EXPECT(tor_route.connect_port == 9050 && tor_route.auth_user == "acc-matrix");

  const auto i2p_route = resolve_route(cfg, "chat.i2p", 80);
  PCHAT_EXPECT(i2p_route.effective_kind == pchat::core::transport_proxy_kind::i2p &&
               i2p_route.connect_port == 4444);

  const auto ygg_route = resolve_route(cfg, "201:dead:beef::1", 8448);
  PCHAT_EXPECT(ygg_route.effective_kind == pchat::core::transport_proxy_kind::yggdrasil);

  const auto s5 = build_socks5_connect_domain("matrix.org", 443);
  PCHAT_EXPECT(s5.has_value() && (*s5)[0] == 0x05u && (*s5)[3] == 0x03u && (*s5)[4] == 10u);

  const std::string hconn = build_http_connect_request("matrix.org", 443, "alice", "secret");
  PCHAT_EXPECT(hconn.find("CONNECT matrix.org:443 HTTP/1.1") != std::string::npos);
  PCHAT_EXPECT(hconn.find("Proxy-Authorization: Basic ") != std::string::npos);

  // HTTP/1.1 response & chunked body decoding
  const std::string raw_chunked =
      "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Type: application/json\r\n\r\n"
      "5\r\nHello\r\n7\r\n World!\r\n0\r\n\r\n";
  const auto resp = parse_http1_response(raw_chunked);
  PCHAT_EXPECT(resp.ok() && resp.status == 200 && resp.body == "Hello World!");

  // Incremental SSE parser across split packet boundaries
  sse_parser sse;
  const auto batch1 = sse.feed("event: delta\ndata: {\"x\":1}\n\ndata: par");
  PCHAT_EXPECT(batch1.size() == 1 && batch1[0].event_type == "delta" &&
               batch1[0].data == "{\"x\":1}");
  const auto batch2 = sse.feed("t2\n\n");
  PCHAT_EXPECT(batch2.size() == 1 && batch2[0].data == "part2");

  // Exponential backoff with server hint
  PCHAT_EXPECT(retry_backoff_ms(0, 2500) == 2500);
  PCHAT_EXPECT(retry_backoff_ms(3, 0, 500, 60'000) == 4000);

  // RFC 6455 §1.3 official Sec-WebSocket-Accept test vector + masked frame roundtrip
  PCHAT_EXPECT(ws::compute_accept_key("dGhlIHNhbXBsZSBub25jZQ==") ==
               "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
  ws::frame out_f{.fin = true, .op = ws::opcode::text, .payload = {'a', 'g', 'y', '!'}};
  const auto encoded = ws::encode_frame(out_f, true);
  const auto decoded = ws::decode_frame(encoded);
  PCHAT_EXPECT(decoded.has_value() && decoded->second == encoded.size());
  PCHAT_EXPECT(decoded->first.op == ws::opcode::text && decoded->first.payload == out_f.payload);

  return pchat::test::finish("pchat-net-test");
}
