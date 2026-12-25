// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 65 + Milestone 66 test suite:
//   * M65: Matrix read markers (m.fully_read + /mark-read + /sync ingestion + unread_count_after_read_marker),
//          m.direct DM map ingestion & management (/dms list|tag|sync),
//          and per-room Matrix push rule server sync (/notify room mute|mentions|all)
//   * M66: Voyage unread marker tracking, /doctor direct_chat_peers, autocomplete (/dms, /mark-read),
//          and Native C ABI pchat_ios_dms_json()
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

export module pchat.test.m65_m66;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.net.proxy;
import pchat.net.http;
import pchat.proto.matrix;
import pchat.proto.matrix.client;
import pchat.runtime.worker;

using namespace pchat;

namespace {

#if defined(_WIN32)
using native_sock = SOCKET;
inline constexpr native_sock kInvalidSock = INVALID_SOCKET;
void close_native(native_sock s) { ::closesocket(s); }
struct wsa_guard {
  wsa_guard() {
    WSADATA d{};
    ::WSAStartup(MAKEWORD(2, 2), &d);
  }
  ~wsa_guard() { ::WSACleanup(); }
};
#else
using native_sock = int;
inline constexpr native_sock kInvalidSock = -1;
void close_native(native_sock s) { ::close(s); }
struct wsa_guard {};
#endif

struct recorded_req {
  std::string method;
  std::string path;
  std::string body;
};

class mock_m65_http_server {
 public:
  bool start(std::size_t expected_requests) {
    expected_requests_ = expected_requests;
    listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd_ == kInvalidSock)
      return false;
    int yes = 1;
    ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&yes),
                 sizeof(yes));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(listen_fd_, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0)
      return false;
    socklen_t len = sizeof(addr);
    if (::getsockname(listen_fd_, reinterpret_cast<sockaddr *>(&addr), &len) != 0)
      return false;
    port_ = ntohs(addr.sin_port);
    if (::listen(listen_fd_, 16) != 0)
      return false;
    thread_ = std::thread([this] { serve(); });
    return true;
  }

  void stop() {
    stop_.store(true, std::memory_order_relaxed);
    if (listen_fd_ != kInvalidSock) {
#if defined(_WIN32)
      ::shutdown(listen_fd_, SD_BOTH);
#else
      ::shutdown(listen_fd_, SHUT_RDWR);
#endif
      if (port_ != 0) {
        native_sock wake = ::socket(AF_INET, SOCK_STREAM, 0);
        if (wake != kInvalidSock) {
          sockaddr_in dst{};
          dst.sin_family = AF_INET;
          dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
          dst.sin_port = htons(port_);
          (void)::connect(wake, reinterpret_cast<sockaddr *>(&dst), sizeof(dst));
          close_native(wake);
        }
      }
      close_native(listen_fd_);
      listen_fd_ = kInvalidSock;
    }
    if (thread_.joinable())
      thread_.join();
  }

  ~mock_m65_http_server() { stop(); }

  [[nodiscard]] std::string base_url() const {
    return "http://127.0.0.1:" + std::to_string(port_);
  }

  [[nodiscard]] std::vector<recorded_req> requests() const {
    std::lock_guard<std::mutex> lk(mu_);
    return requests_;
  }

 private:
  native_sock listen_fd_ = kInvalidSock;
  std::uint16_t port_ = 0;
  std::size_t expected_requests_ = 0;
  std::atomic<bool> stop_{false};
  std::thread thread_;
  mutable std::mutex mu_;
  std::vector<recorded_req> requests_;

  void serve() {
    for (std::size_t i = 0; i < expected_requests_ && !stop_.load(std::memory_order_relaxed); ++i) {
      native_sock c = ::accept(listen_fd_, nullptr, nullptr);
      if (c == kInvalidSock || stop_.load(std::memory_order_relaxed)) {
        if (c != kInvalidSock)
          close_native(c);
        break;
      }
      std::string raw;
      char buf[4096];
      std::size_t header_end = std::string::npos;
      std::size_t content_len = 0;
      for (;;) {
        const auto n = ::recv(c, buf, sizeof(buf), 0);
        if (n <= 0)
          break;
        raw.append(buf, static_cast<std::size_t>(n));
        if (header_end == std::string::npos) {
          header_end = raw.find("\r\n\r\n");
          if (header_end != std::string::npos) {
            std::string hdrs = raw.substr(0, header_end);
            for (char &ch : hdrs)
              ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (const auto cl = hdrs.find("content-length:"); cl != std::string::npos) {
              const auto eol = hdrs.find("\r\n", cl);
              std::string val = hdrs.substr(
                  cl + 15, eol == std::string::npos ? std::string::npos : eol - cl - 15);
              const auto first = val.find_first_not_of(" \t");
              if (first != std::string::npos) {
                val = val.substr(first);
                (void)std::from_chars(val.data(), val.data() + val.size(), content_len);
              }
            }
          }
        }
        if (header_end != std::string::npos && raw.size() >= header_end + 4 + content_len)
          break;
      }

      if (header_end != std::string::npos) {
        const auto first_eol = raw.find("\r\n");
        const std::string req_line = raw.substr(0, first_eol);
        const auto sp1 = req_line.find(' ');
        const auto sp2 = sp1 == std::string::npos ? std::string::npos : req_line.find(' ', sp1 + 1);
        const std::string method = sp1 == std::string::npos ? "" : req_line.substr(0, sp1);
        const std::string path = (sp1 != std::string::npos && sp2 != std::string::npos)
                                     ? req_line.substr(sp1 + 1, sp2 - sp1 - 1)
                                     : "";
        const std::string body = raw.substr(header_end + 4, content_len);
        {
          std::lock_guard<std::mutex> lk(mu_);
          requests_.push_back({method, path, body});
        }
        const std::string resp_body = "{}";
        const std::string wire =
            "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
            std::to_string(resp_body.size()) + "\r\nConnection: close\r\n\r\n" + resp_body;
        (void)::send(c, wire.data(), static_cast<int>(wire.size()), 0);
      }
      close_native(c);
    }
  }
};

}  // namespace

extern "C++" int main() {
  wsa_guard wsa;

  // 1. /sync ingestion of m.direct + per-room m.fully_read + unread_count_after_read_marker
  core::chat_store store;
  const std::string sync_json = R"({
    "next_batch": "s65_1",
    "account_data": {
      "events": [
        {
          "type": "m.direct",
          "content": {
            "@alice:progressive.chat": ["!dm1:progressive.chat"]
          }
        }
      ]
    },
    "rooms": {
      "join": {
        "!dm1:progressive.chat": {
          "account_data": {
            "events": [
              {"type": "m.fully_read", "content": {"event_id": "$m1"}}
            ]
          },
          "timeline": {
            "events": [
              {"event_id": "$m1", "sender": "@alice:progressive.chat", "type": "m.room.message", "origin_server_ts": 1000, "content": {"msgtype": "m.text", "body": "Read message"}},
              {"event_id": "$m2", "sender": "@alice:progressive.chat", "type": "m.room.message", "origin_server_ts": 2000, "content": {"msgtype": "m.text", "body": "Unread one"}},
              {"event_id": "$m3", "sender": "@alice:progressive.chat", "type": "m.room.message", "origin_server_ts": 3000, "content": {"msgtype": "m.text", "body": "Unread two"}}
            ]
          }
        }
      }
    }
  })";

  const auto syn = proto::matrix::ingest_sync_response(
      store, core::account_id{"matrix-main"}, "@anton:progressive.chat", sync_json);
  PCHAT_EXPECT(syn.ok);
  PCHAT_EXPECT(store.direct_chats.size() == 1u);
  PCHAT_EXPECT(store.direct_chats.contains("@alice:progressive.chat"));
  const auto *dm_room = store.find_room("!dm1:progressive.chat");
  PCHAT_EXPECT(dm_room != nullptr);
  PCHAT_EXPECT(dm_room->kind == core::room_kind::direct);
  PCHAT_EXPECT(dm_room->fully_read_event_id.has_value());
  PCHAT_EXPECT(dm_room->fully_read_event_id->value == "$m1");
  PCHAT_EXPECT(store.unread_count_after_read_marker("!dm1:progressive.chat") == 2u);

  // 2. Live HTTP loopback verification for /mark-read, /dms tag, and /notify room mute|all
  mock_m65_http_server srv;
  PCHAT_EXPECT(srv.start(4));

  runtime::runtime_state rt;
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.access_token = "tok65";
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};
  rt.matrix.account = core::account_id{"matrix-main"};

  runtime::live_worker worker;
  const core::room_id dm_id{"!dm1:progressive.chat"};
  store.active_room = dm_id;

  // 2a. /mark-read -> POST /read_markers with m.fully_read + m.read.private
  const auto r_mark = runtime::handle_slash_command("/mark-read", dm_id, store, rt, worker);
  PCHAT_EXPECT(r_mark.handled);
  PCHAT_EXPECT(r_mark.message.find("m.fully_read") != std::string::npos);
  PCHAT_EXPECT(dm_room->fully_read_event_id->value == "$m3");
  PCHAT_EXPECT(store.unread_count_after_read_marker("!dm1:progressive.chat") == 0u);

  // 2b. /dms tag @bob:progressive.chat -> PUT /account_data/m.direct
  const auto r_tag = runtime::handle_slash_command(
      "/dms tag @bob:progressive.chat !dm1:progressive.chat", dm_id, store, rt, worker);
  PCHAT_EXPECT(r_tag.handled);
  PCHAT_EXPECT(store.direct_chats.size() == 2u);
  const auto r_list = runtime::handle_slash_command("/dms list", dm_id, store, rt, worker);
  PCHAT_EXPECT(r_list.handled);
  PCHAT_EXPECT(r_list.message.find("@alice:progressive.chat") != std::string::npos);
  PCHAT_EXPECT(r_list.message.find("@bob:progressive.chat") != std::string::npos);

  // 2c. /notify room mute -> PUT /pushrules/global/override/...
  const auto r_mute = runtime::handle_slash_command("/notify room mute", dm_id, store, rt, worker);
  PCHAT_EXPECT(r_mute.handled);
  PCHAT_EXPECT(dm_room->notifications == core::notification_level::muted);

  // 2d. /notify room all -> DELETE /pushrules/global/room/...
  const auto r_all = runtime::handle_slash_command("/notify room all", dm_id, store, rt, worker);
  PCHAT_EXPECT(r_all.handled);
  PCHAT_EXPECT(dm_room->notifications == core::notification_level::all_messages);

  std::size_t notices = 0;
  for (int spin = 0; spin < 100 && notices < 4; ++spin) {
    for (const auto &ev : worker.drain_events()) {
      if (std::holds_alternative<runtime::ev_notice>(ev))
        ++notices;
    }
    if (notices < 4)
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  worker.stop();
  srv.stop();

  PCHAT_EXPECT(notices == 4u);
  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 4u);
  PCHAT_EXPECT(reqs[0].method == "POST");
  PCHAT_EXPECT(reqs[0].path.find("/_matrix/client/v3/rooms/%21dm1%3Aprogressive.chat/read_markers") !=
               std::string::npos);
  PCHAT_EXPECT(reqs[0].body.find("\"m.fully_read\":\"$m3\"") != std::string::npos);
  PCHAT_EXPECT(reqs[0].body.find("\"m.read.private\":\"$m3\"") != std::string::npos);

  PCHAT_EXPECT(reqs[1].method == "PUT");
  PCHAT_EXPECT(
      reqs[1].path.find("/_matrix/client/v3/user/%40anton%3Aprogressive.chat/account_data/m.direct") !=
      std::string::npos);
  PCHAT_EXPECT(reqs[1].body.find("@alice:progressive.chat") != std::string::npos);
  PCHAT_EXPECT(reqs[1].body.find("@bob:progressive.chat") != std::string::npos);

  PCHAT_EXPECT(reqs[2].method == "PUT");
  PCHAT_EXPECT(
      reqs[2].path.find("/_matrix/client/v3/pushrules/global/override/%21dm1%3Aprogressive.chat") !=
      std::string::npos);
  PCHAT_EXPECT(reqs[2].body.find("\"actions\":[]") != std::string::npos);

  PCHAT_EXPECT(reqs[3].method == "DELETE");
  PCHAT_EXPECT(
      reqs[3].path.find("/_matrix/client/v3/pushrules/global/room/%21dm1%3Aprogressive.chat") !=
      std::string::npos);

  // 3. /doctor direct_chat_peers & autocomplete (/mark-r, /dms)
  const std::string doc = rt.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc.find("\"direct_chat_peers\":2") != std::string::npos);

  const auto ac_mark = core::autocomplete::complete_composer_input("/mark-r", store, &dm_id, {}, 8);
  PCHAT_EXPECT(!ac_mark.items.empty());
  PCHAT_EXPECT(ac_mark.items.front().insert_text == "/mark-read");

  const auto ac_dms = core::autocomplete::complete_composer_input("/dms", store, &dm_id, {}, 8);
  PCHAT_EXPECT(!ac_dms.items.empty());
  PCHAT_EXPECT(ac_dms.items.front().insert_text == "/dms");

  // 4. Native C ABI pchat_ios_dms_json()
  pchat_ios_engine_init();
  pchat_ios_submit_input("/dms tag @peer:progressive.chat");
  pchat_ios_submit_input("/mark-read $init-1");
  const std::string dms_c = pchat_ios_dms_json();
  PCHAT_EXPECT(dms_c.find("@peer:progressive.chat") != std::string::npos);
  PCHAT_EXPECT(dms_c.find("\"active_fully_read\":\"$init-1\"") != std::string::npos);
  PCHAT_EXPECT(dms_c.find("\"peer_count\":1") != std::string::npos);

  return pchat::test::finish("m65_m66");
}
