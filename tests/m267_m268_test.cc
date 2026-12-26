// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 267 + Milestone 268 (142nd Headless C++26 CTest Suite):
//   * M267: Live MSC1772 Spaces Full Tree & Wire Lifecycle over REAL Loopback TCP
//           (create Space -> `m.space.child` -> `m.space.parent` -> Matrix 1.2+
//            `restricted` `allow` join rule -> `GET /v1/rooms/.../hierarchy` ->
//            `POST /knock` -> remove child)
//   * M268: `space_hierarchy_manager` MSC1772 Lexicographic `order` Sorting,
//           Recursive Unread & Highlight Rollup from `chat_store`, Restricted
//           Join-Rule Eligibility Check, `/space-hierarchy` & Shared C ABI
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
#include <sys/time.h>
#include <unistd.h>
#endif
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m267_m268;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.net.http;
import pchat.net.transport;
import pchat.proto.matrix.client;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

namespace {

#if defined(_WIN32)
using sock_t = SOCKET;
constexpr sock_t kBadSock = INVALID_SOCKET;
inline void close_sock(sock_t s) { ::closesocket(s); }
inline void set_sock_timeout(sock_t s, int ms) {
  const DWORD tv = static_cast<DWORD>(ms);
  (void)::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&tv), sizeof(tv));
}
#else
using sock_t = int;
constexpr sock_t kBadSock = -1;
inline void close_sock(sock_t s) { ::close(s); }
inline void set_sock_timeout(sock_t s, int ms) {
  timeval tv{};
  tv.tv_sec = ms / 1000;
  tv.tv_usec = (ms % 1000) * 1000;
  (void)::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
}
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
  set_sock_timeout(ls, 5000);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  a.sin_port = 0;
  if (::bind(ls, reinterpret_cast<sockaddr *>(&a), sizeof(a)) != 0 || ::listen(ls, 16) != 0) {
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

std::string read_http_req(sock_t c) {
  set_sock_timeout(c, 5000);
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
  std::uint16_t port = 0;
  sock_t ls = bind_loopback(port);
  PCHAT_EXPECT(ls != kBadSock && port > 0u);

  bool saw_space_create = false;
  int child_adds = 0;
  bool saw_parent_link = false;
  bool saw_restricted_jr = false;
  bool saw_knock = false;
  bool saw_child_remove = false;

  std::thread srv([&]() {
    for (int i = 0; i < 8; ++i) {
      sock_t c = ::accept(ls, nullptr, nullptr);
      if (c == kBadSock) break;
      const std::string req = read_http_req(c);
      if (req.starts_with("POST /_matrix/client/v3/createRoom")) {
        saw_space_create = (req.find("\"type\":\"m.space\"") != std::string::npos);
        write_json(c, R"({"room_id":"!sp_root:loop"})");
      } else if (req.find("/state/m.space.child/") != std::string::npos) {
        if (req.find("\r\n\r\n{}") != std::string::npos)
          saw_child_remove = true;
        else
          ++child_adds;
        write_json(c, R"({"event_id":"$sc"})");
      } else if (req.find("/state/m.space.parent/") != std::string::npos) {
        saw_parent_link = (req.find("\"canonical\":true") != std::string::npos);
        write_json(c, R"({"event_id":"$sp"})");
      } else if (req.find("/state/m.room.join_rules/") != std::string::npos) {
        saw_restricted_jr = (req.find("\"join_rule\":\"restricted\"") != std::string::npos &&
                             req.find("\"room_id\":\"!sp_root:loop\"") != std::string::npos);
        write_json(c, R"({"event_id":"$jr"})");
      } else if (req.find("/hierarchy?") != std::string::npos) {
        const std::string hj =
            R"({"next_batch":"h_tok_2","rooms":[{"room_id":"!sp_root:loop","name":"Engineering Space","room_type":"m.space","join_rule":"invite","num_joined_members":12,"children_state":[{"type":"m.space.child","state_key":"!ch_a:loop","content":{"order":"02","suggested":false,"via":["loop"]}},{"type":"m.space.child","state_key":"!ch_b:loop","content":{"order":"01","suggested":true,"via":["loop"]}}]},{"room_id":"!ch_a:loop","name":"General","join_rule":"public","num_joined_members":10,"children_state":[]},{"room_id":"!ch_b:loop","name":"Core E2EE","join_rule":"restricted","num_joined_members":6,"children_state":[]}]})";
        write_json(c, hj);
      } else if (req.find("/knock/") != std::string::npos) {
        saw_knock = (req.find("Please let me in") != std::string::npos);
        write_json(c, R"({"room_id":"!ch_b:loop"})");
      } else {
        write_json(c, "{}");
      }
      close_sock(c);
    }
    close_sock(ls);
  });

  const std::string hs = "http://127.0.0.1:" + std::to_string(port);

  // 1. Live Space Creation -> Child Links -> Canonical Parent -> Restricted Join Rule -> Hierarchy -> Knock -> Remove!
  const auto sp_http = net::perform_http(proto::matrix::build_create_space_request(
      hs, "tok", "Engineering Space", "Pure C++26 Space", false));
  PCHAT_EXPECT(sp_http.ok() && sp_http.body.find("!sp_root:loop") != std::string::npos);

  PCHAT_EXPECT(net::perform_http(proto::matrix::build_add_space_child_request(
                                     hs, "tok", "!sp_root:loop", "!ch_a:loop", "loop", false))
                   .ok());
  PCHAT_EXPECT(net::perform_http(proto::matrix::build_add_space_child_request(
                                     hs, "tok", "!sp_root:loop", "!ch_b:loop", "loop", true))
                   .ok());
  PCHAT_EXPECT(net::perform_http(proto::matrix::build_set_space_parent_request(
                                     hs, "tok", "!ch_b:loop", "!sp_root:loop", "loop", true))
                   .ok());
  PCHAT_EXPECT(net::perform_http(proto::matrix::build_set_join_rule_request(
                                     hs, "tok", "!ch_b:loop", "restricted", {"!sp_root:loop"}))
                   .ok());

  const auto hier_http = net::perform_http(
      proto::matrix::build_space_hierarchy_request(hs, "tok", "!sp_root:loop", 20, 2));
  PCHAT_EXPECT(hier_http.ok());

  PCHAT_EXPECT(net::perform_http(proto::matrix::build_knock_room_request(
                                     hs, "tok", "!ch_b:loop", "Please let me in"))
                   .ok());
  PCHAT_EXPECT(net::perform_http(proto::matrix::build_remove_space_child_request(
                                     hs, "tok", "!sp_root:loop", "!ch_a:loop"))
                   .ok());
  srv.join();

  PCHAT_EXPECT(saw_space_create && child_adds == 2 && saw_parent_link && saw_restricted_jr &&
               saw_knock && saw_child_remove);

  // 2. M268: `space_hierarchy_manager` MSC1772 ordering, recursive unread rollup & restricted eligibility!
  core::chat_store chat;
  {
    core::room_summary ra;
    ra.id = core::room_id{"!ch_a:loop"};
    ra.unread_count = 3;
    ra.highlight_count = 1;
    chat.rooms.push_back(ra);
    core::room_summary rb;
    rb.id = core::room_id{"!ch_b:loop"};
    rb.unread_count = 5;
    rb.highlight_count = 2;
    chat.rooms.push_back(rb);
  }

  // Not yet a member of `!sp_root:loop` -> restricted join MUST be false!
  PCHAT_EXPECT(!proto::matrix::space_hierarchy_manager::can_join_restricted_room(
      {"!sp_root:loop"}, chat));
  {
    core::room_summary sp;
    sp.id = core::room_id{"!sp_root:loop"};
    sp.kind = core::room_kind::space;
    chat.rooms.push_back(sp);
  }
  PCHAT_EXPECT(proto::matrix::space_hierarchy_manager::can_join_restricted_room(
      {"!sp_root:loop"}, chat));

  runtime::runtime_state rt;
  PCHAT_EXPECT(rt.space_hierarchy.ingest_hierarchy_json("!sp_root:loop", hier_http.body, &chat) ==
               3u);
  PCHAT_EXPECT(rt.space_hierarchy.space_count() == 1u &&
               rt.space_hierarchy.total_node_count() == 3u &&
               rt.space_hierarchy.next_batch() == "h_tok_2");

  const auto *root_n = rt.space_hierarchy.find_node("!sp_root:loop");
  PCHAT_EXPECT(root_n != nullptr && root_n->child_room_ids.size() == 2u);
  // MSC1772 lexicographic order: "01" (!ch_b:loop) MUST precede "02" (!ch_a:loop)!
  PCHAT_EXPECT(root_n->child_room_ids[0] == "!ch_b:loop" &&
               root_n->child_room_ids[1] == "!ch_a:loop");
  // Recursive unread/highlight rollup: 3 + 5 = 8 unreads, 1 + 2 = 3 highlights!
  PCHAT_EXPECT(root_n->unread_count == 8u && root_n->highlight_count == 3u);

  const auto *ch_b = rt.space_hierarchy.find_node("!ch_b:loop");
  PCHAT_EXPECT(ch_b != nullptr && ch_b->restricted && ch_b->suggested);

  // 3. `/space-hierarchy`, `/doctor`, and Shared C ABI `pchat_ios_space_hierarchy_json`.
  runtime::live_worker worker;
  wm::workspace_manager wmm;
  const auto cmd = runtime::handle_slash_command(
      "/space-hierarchy", core::room_id{"!sp_root:loop"}, chat, rt, worker, &wmm);
  PCHAT_EXPECT(cmd.handled && cmd.message.find("\"spaces\":1") != std::string::npos);
  const std::string doc = rt.run_doctor_diagnostics(chat, &wmm);
  PCHAT_EXPECT(doc.find("\"spaces_indexed\":1") != std::string::npos &&
               doc.find("\"space_nodes_total\":3") != std::string::npos);

  pchat_ios_engine_init();
  const std::string sj = pchat_ios_space_hierarchy_json();
  PCHAT_EXPECT(sj.find("\"total_nodes\":") != std::string::npos);

  return pchat::test::finish("m267_m268");
}
