// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 313 + Milestone 314 (165th Headless C++26 CTest Suite):
//   * M313: Live Matrix Client-Server Wire Dispatch for GUI Actions (React +1,
//           Edit m.replace, Redact, Typing & MSC2285 Private Read Receipts)
//   * M314: Automatic MSC3916 Authenticated Media Fetch + AES-256-CTR Decryption
//           on Cache Miss (`fetch_and_cache_mxc_live`) & `/messages` Back-Pagination
//           (`paginate_room_history_live`) over REAL Loopback TCP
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

export module pchat.test.m313_m314;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.proto.matrix.media;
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
  if (ls == kBadSock)
    return kBadSock;
  int yes = 1;
  (void)::setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&yes),
                     sizeof(yes));
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = 0;
  if (::bind(ls, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 || ::listen(ls, 16) != 0) {
    close_sock(ls);
    return kBadSock;
  }
  socklen_t alen = sizeof(addr);
  if (::getsockname(ls, reinterpret_cast<sockaddr *>(&addr), &alen) != 0) {
    close_sock(ls);
    return kBadSock;
  }
  port = ntohs(addr.sin_port);
  set_sock_timeout(ls, 5000);
  return ls;
}

}  // namespace

extern "C++" int main() {
  static constexpr std::array<std::uint8_t, 69> kPng = {
      0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48,
      0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x02, 0x00, 0x00,
      0x00, 0x90, 0x77, 0x53, 0xDE, 0x00, 0x00, 0x00, 0x0C, 0x49, 0x44, 0x41, 0x54, 0x78,
      0x9C, 0x63, 0x60, 0xD8, 0x73, 0x05, 0x00, 0x02, 0x50, 0x01, 0x91, 0xDD, 0x57, 0x0E,
      0x45, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};
  auto enc = proto::matrix::media::encrypt_matrix_attachment(kPng, "image/png");
  enc.info.url = "mxc://loop/img314";
  const std::string enc_json =
      core::json::dump_canonical(proto::matrix::media::serialize_encrypted_file_json(enc.info));

  std::uint16_t port = 0;
  sock_t ls = bind_loopback(port);
  PCHAT_EXPECT(ls != kBadSock && port != 0);

  std::atomic<int> got_react{0};
  std::atomic<int> got_edit{0};
  std::atomic<int> got_redact{0};
  std::atomic<int> got_typing{0};
  std::atomic<int> got_receipt{0};
  std::atomic<int> got_media{0};
  std::atomic<int> got_messages{0};

  std::thread srv([&]() {
    for (int i = 0; i < 7; ++i) {
      sock_t c = ::accept(ls, nullptr, nullptr);
      if (c == kBadSock)
        break;
      set_sock_timeout(c, 5000);
      char buf[4096]{};
      const int n = ::recv(c, buf, sizeof(buf) - 1, 0);
      const std::string req(buf, n > 0 ? static_cast<std::size_t>(n) : 0u);
      std::string ctype = "application/json";
      std::string body = R"json({"event_id":"$srv314"})json";
      if (req.find("/send/m.reaction/") != std::string::npos) {
        got_react.fetch_add(1);
      } else if (req.find("/send/m.room.message/") != std::string::npos) {
        got_edit.fetch_add(1);
      } else if (req.find("/redact/") != std::string::npos) {
        got_redact.fetch_add(1);
      } else if (req.find("/typing/") != std::string::npos) {
        got_typing.fetch_add(1);
        body = "{}";
      } else if (req.find("/receipt/m.read.private/") != std::string::npos) {
        got_receipt.fetch_add(1);
        body = "{}";
      } else if (req.find("/_matrix/client/v1/media/download/loop/img314") != std::string::npos) {
        got_media.fetch_add(1);
        ctype = "application/octet-stream";
        body.assign(reinterpret_cast<const char *>(enc.ciphertext.data()), enc.ciphertext.size());
      } else if (req.find("/messages?dir=b") != std::string::npos) {
        got_messages.fetch_add(1);
        body =
            R"json({"start":"t_start","end":"t_older_1","chunk":[{"type":"m.room.message","event_id":"$old314","sender":"@bob:loop","origin_server_ts":1700000000000,"content":{"msgtype":"m.text","body":"Back-paginated history message"}}]})json";
      }
      const std::string resp = "HTTP/1.1 200 OK\r\nContent-Type: " + ctype +
                               "\r\nContent-Length: " + std::to_string(body.size()) +
                               "\r\nConnection: close\r\n\r\n" + body;
      (void)::send(c, resp.data(), static_cast<int>(resp.size()), 0);
      close_sock(c);
    }
    close_sock(ls);
  });

  core::chat_store chat;
  runtime::runtime_state rt;
  rt.matrix.homeserver = "http://127.0.0.1:" + std::to_string(port);
  rt.matrix.access_token = "tok_313";
  rt.matrix.user = core::user_id{"@alice:loop"};
  rt.matrix.connected = true;
  rt.read_receipt_mode = "private";

  const core::room_id rid{"!r313:loop"};
  PCHAT_EXPECT(rt.dispatch_gui_bubble_wire_op(rid.value, "$e1", "react", "+1").ok);
  PCHAT_EXPECT(rt.dispatch_gui_bubble_wire_op(rid.value, "$e1", "edit", "Edited text").ok);
  PCHAT_EXPECT(rt.dispatch_gui_bubble_wire_op(rid.value, "$e1", "redact", "Oops").ok);
  PCHAT_EXPECT(rt.dispatch_gui_bubble_wire_op(rid.value, "", "typing", "1").ok);
  PCHAT_EXPECT(rt.dispatch_gui_bubble_wire_op(rid.value, "$e1", "receipt").ok);

  const auto mf = rt.fetch_and_cache_mxc_live("mxc://loop/img314", "img.png", "image/png", enc_json);
  PCHAT_EXPECT(mf.ok && mf.decrypted && !mf.from_cache && mf.bytes.size() == 69u);
  const auto mf_hit = rt.fetch_and_cache_mxc_live("mxc://loop/img314", "img.png", "image/png");
  PCHAT_EXPECT(mf_hit.ok && mf_hit.from_cache && mf_hit.bytes.size() == 69u);

  const auto pg = rt.paginate_room_history_live(chat, rid, 25);
  srv.join();

  PCHAT_EXPECT(got_react.load() == 1);
  PCHAT_EXPECT(got_edit.load() == 1);
  PCHAT_EXPECT(got_redact.load() == 1);
  PCHAT_EXPECT(got_typing.load() == 1);
  PCHAT_EXPECT(got_receipt.load() == 1);
  PCHAT_EXPECT(got_media.load() == 1);
  PCHAT_EXPECT(got_messages.load() == 1);
  PCHAT_EXPECT(pg.ok && pg.events_added == 1u && rt.room_prev_batches[rid.value] == "t_older_1");
  const auto *tl = chat.timeline_of(rid.value);
  PCHAT_EXPECT(tl != nullptr && !tl->empty() && tl->front().body == "Back-paginated history message");

  return pchat::test::finish("m313_m314");
}
