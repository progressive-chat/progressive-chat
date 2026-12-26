// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 253 + Milestone 254 (135th Headless C++26 CTest Suite):
//   * M253: Real Loopback TCP RFC 8252 OIDC/MAS PKCE Flow (`oidc_loopback_listener`:
//           CSRF state mismatch rejection, live browser redirect code capture on
//           `127.0.0.1:<ephemeral>/callback`, `exchange_oidc_code_for_session` over
//           real TCP `/oauth2/token` + `/_matrix/client/v3/account/whoami`, and
//           refresh-token rotation!)
//   * M254: Interactive Room Settings & E2EE Shield Drawer (`room_settings_drawer_model`:
//           MSC3414/MSC4362 encrypted state toggle, join rules, history visibility,
//           retention days, device trust shields) + Shared C ABI
module;
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m253_m254;

import std;
import pchat.core.types;
import pchat.net.http;
import pchat.net.transport;
import pchat.proto.matrix.client;
import pchat.proto.matrix.oidc;
import pchat.wm.layout;

using namespace pchat;

namespace {

#if defined(_WIN32)
using sock_t = SOCKET;
constexpr sock_t kBadSock = INVALID_SOCKET;
inline void close_sock(sock_t s) { ::closesocket(s); }
#else
using sock_t = int;
constexpr sock_t kBadSock = -1;
inline void close_sock(sock_t s) { ::close(s); }
#endif

sock_t bind_loopback(std::uint16_t &port) {
#if defined(_WIN32)
  WSADATA wd{};
  (void)::WSAStartup(MAKEWORD(2, 2), &wd);
#endif
  sock_t ls = ::socket(AF_INET, SOCK_STREAM, 0);
  if (ls == kBadSock) return kBadSock;
  int one = 1;
  (void)::setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&one), sizeof(one));
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  a.sin_port = 0;
  if (::bind(ls, reinterpret_cast<sockaddr *>(&a), sizeof(a)) != 0 || ::listen(ls, 8) != 0) {
    close_sock(ls);
    return kBadSock;
  }
  socklen_t len = sizeof(a);
  if (::getsockname(ls, reinterpret_cast<sockaddr *>(&a), &len) != 0) {
    close_sock(ls);
    return kBadSock;
  }
  port = ntohs(a.sin_port);
  return ls;
}

std::string read_req(sock_t c) {
  std::string raw;
  char buf[4096];
  std::size_t hdr_end = std::string::npos;
  std::size_t clen = 0;
  for (int i = 0; i < 64; ++i) {
    const auto n = ::recv(c, buf, sizeof(buf), 0);
    if (n <= 0) break;
    raw.append(buf, static_cast<std::size_t>(n));
    if (hdr_end == std::string::npos) {
      hdr_end = raw.find("\r\n\r\n");
      if (hdr_end != std::string::npos) {
        const std::string low = net::ascii_lower(std::string_view(raw).substr(0, hdr_end));
        if (const auto p = low.find("content-length:"); p != std::string::npos) {
          std::size_t q = p + 15u;
          while (q < low.size() && (low[q] == ' ' || low[q] == '\t')) ++q;
          (void)std::from_chars(low.data() + q, low.data() + low.size(), clen);
        }
      }
    }
    if (hdr_end != std::string::npos && raw.size() >= hdr_end + 4u + clen) break;
  }
  return raw;
}

void write_json(sock_t c, std::string_view body) {
  const std::string resp =
      "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
      std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + std::string(body);
  std::size_t off = 0;
  while (off < resp.size()) {
    const auto n = ::send(c, resp.data() + off, static_cast<int>(resp.size() - off), 0);
    if (n <= 0) break;
    off += static_cast<std::size_t>(n);
  }
}

}  // namespace

extern "C++" int main() {
  // 1. M253: Real RFC 8252 OIDC Loopback Listener (CSRF rejection + valid auth code capture).
  {
    proto::matrix::oidc::oidc_loopback_listener listener;
    PCHAT_EXPECT(listener.bind_loopback(0));
    const std::string redir = listener.redirect_uri();
    PCHAT_EXPECT(redir.starts_with("http://127.0.0.1:") && redir.ends_with("/callback"));

    // 1A: Mismatched CSRF state MUST be rejected!
    std::thread bad_browser([&]() {
      net::http_request r;
      r.method = "GET";
      r.url = redir + "?code=evil_code&state=WRONG_STATE";
      (void)net::perform_http(r);
    });
    const auto bad_cb = listener.wait_for_callback("expected_csrf_253", 5000);
    bad_browser.join();
    PCHAT_EXPECT(!bad_cb.ok);

    // 1B: Matching CSRF state succeeds and yields exact authorization code!
    std::thread good_browser([&]() {
      net::http_request r;
      r.method = "GET";
      r.url = redir + "?code=mas_auth_code_253&state=expected_csrf_253";
      const auto resp = net::perform_http(r);
      PCHAT_EXPECT(resp.ok());
    });
    const auto good_cb = listener.wait_for_callback("expected_csrf_253", 5000);
    good_browser.join();
    PCHAT_EXPECT(good_cb.ok && good_cb.code == "mas_auth_code_253");

    // 1C: Real TCP OIDC token exchange + `/account/whoami` + refresh-token rotation!
    std::uint16_t idp_port = 0;
    sock_t ls = bind_loopback(idp_port);
    PCHAT_EXPECT(ls != kBadSock && idp_port > 0u);

    std::thread idp([&]() {
      for (int i = 0; i < 3; ++i) {
        sock_t c = ::accept(ls, nullptr, nullptr);
        if (c == kBadSock) break;
        const std::string req = read_req(c);
        if (req.starts_with("POST /oauth2/token") && req.find("grant_type=authorization_code") != std::string::npos) {
          write_json(
              c,
              R"({"access_token":"mas_at_1","refresh_token":"mas_rt_1","token_type":"Bearer","expires_in":3600})");
        } else if (req.starts_with("GET /_matrix/client/v3/account/whoami")) {
          write_json(c, R"({"user_id":"@anton:mas.local","device_id":"MAS_DEV_253"})");
        } else if (req.starts_with("POST /oauth2/token") && req.find("grant_type=refresh_token") != std::string::npos) {
          write_json(
              c,
              R"({"access_token":"mas_at_2","refresh_token":"mas_rt_2","token_type":"Bearer","expires_in":3600})");
        } else {
          write_json(c, "{}");
        }
        close_sock(c);
      }
      close_sock(ls);
    });

    const std::string base = "http://127.0.0.1:" + std::to_string(idp_port);
    proto::matrix::oidc_metadata meta;
    meta.issuer = base;
    meta.token_endpoint = base + "/oauth2/token";
    meta.authorization_endpoint = base + "/oauth2/authorize";

    const auto ex = proto::matrix::oidc::exchange_oidc_code_for_session(
        base, meta, "pchat_native_client", redir, good_cb.code, "pkce_verifier_253");
    PCHAT_EXPECT(ex.ok && ex.access_token == "mas_at_1" && ex.refresh_token == "mas_rt_1");
    PCHAT_EXPECT(ex.user.value == "@anton:mas.local" && ex.device_id == "MAS_DEV_253");

    const auto ref_req =
        proto::matrix::build_oidc_refresh_request(meta.token_endpoint, "pchat_native_client", ex.refresh_token);
    const auto ref_tok = proto::matrix::parse_oidc_token_response(net::perform_http(ref_req));
    PCHAT_EXPECT(ref_tok.ok && ref_tok.access_token == "mas_at_2" &&
                 ref_tok.refresh_token == "mas_rt_2");
    idp.join();
  }

  // 2. M254: Interactive Room Settings & E2EE Shield Drawer + Shared C ABI.
  {
    wm::rich_canvas::room_settings_drawer_model rs;
    rs.open_for_room("!sota:matrix.org", "Core Dev", "<b>C++26</b> Matrix", true, false);
    rs.add_device({"@bob:matrix.org", "BDEV", "unverified"});
    rs.add_device({"@eve:matrix.org", "EDEV", "unverified"});
    PCHAT_EXPECT(rs.apply_action("toggle_enc_state") && rs.encrypted_state());
    PCHAT_EXPECT(rs.apply_action("cycle_join_rule") && rs.join_rule() == "knock");
    PCHAT_EXPECT(rs.apply_action("cycle_history_vis") && rs.history_vis() == "invited");
    PCHAT_EXPECT(rs.apply_action("set_retention_days", "90") && rs.retention_days() == 90u);
    PCHAT_EXPECT(rs.apply_action("verify_device", "BDEV"));
    PCHAT_EXPECT(rs.apply_action("blacklist_device", "EDEV"));
    const std::string j = rs.serialize_json();
    PCHAT_EXPECT(j.find("\"msc3414_encrypted_state\":true") != std::string::npos);
    PCHAT_EXPECT(j.find("\"verified_devices\":1") != std::string::npos);
    PCHAT_EXPECT(j.find("\"blacklisted_devices\":1") != std::string::npos);

    pchat_ios_engine_init();
    const std::string cj1 = pchat_ios_room_settings_json("!prog:matrix");
    PCHAT_EXPECT(cj1.find("\"open\":true") != std::string::npos);
    const std::string cj2 = pchat_ios_room_settings_action("toggle_enc_state", "");
    PCHAT_EXPECT(cj2.find("\"msc3414_encrypted_state\":true") != std::string::npos);
  }

  return pchat::test::finish("m253_m254");
}
