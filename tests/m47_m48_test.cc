// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 47 + Milestone 48 test suite:
//   * M47: Matrix account_data /sync ingestion (m.direct, m.ignored_user_list,
//          per-room m.tag for m.favourite / m.lowpriority / u.<folder>),
//          global ignored-user event suppression, Voyage folder filtering,
//          live HTTP loopback for /fav, /lowprio, /folder, /ignore, /unignore,
//          and PCV1 Vault v4 persistence
//   * M47/M48: Native C ABI folder filter (pchat_ios_folders_json,
//              pchat_ios_select_folder) and autocomplete coverage for new commands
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

export module pchat.test.m47_m48;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.store.vault;
import pchat.wm.layout;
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

struct recorded_http_req {
  std::string method;
  std::string path;
  std::string body;
};

class mock_m47_http_server {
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

  ~mock_m47_http_server() { stop(); }

  [[nodiscard]] std::string base_url() const {
    return "http://127.0.0.1:" + std::to_string(port_);
  }

  [[nodiscard]] std::vector<recorded_http_req> requests() const {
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
  std::vector<recorded_http_req> requests_;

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
              auto first = val.find_first_not_of(" \t");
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
        const std::string http_resp =
            "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
            std::to_string(resp_body.size()) + "\r\nConnection: close\r\n\r\n" + resp_body;
        (void)::send(c, http_resp.data(), static_cast<int>(http_resp.size()), 0);
      }
      close_native(c);
    }
  }
};

void test_m47_account_data_tags_ignore_and_vault_v4() {
  const auto tmp_dir =
      std::filesystem::temp_directory_path() /
      ("pchat_m47_test_" +
       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  std::error_code ec;
  std::filesystem::create_directories(tmp_dir, ec);
  const std::string vault_file = (tmp_dir / "m47_session.pcv1").generic_string();

  core::chat_store store;
  const std::string sync_json = R"({
    "next_batch": "s_m47_1",
    "account_data": {
      "events": [
        {"type":"m.ignored_user_list","content":{"ignored_users":{"@spammer:evil.org":{}}}},
        {"type":"m.direct","content":{"@bob:progressive.chat":["!dm1:progressive.chat"]}}
      ]
    },
    "rooms": {
      "join": {
        "!other:progressive.chat": {
          "state": {"events":[{"type":"m.room.name","content":{"name":"Archive"}}]},
          "account_data": {"events":[{"type":"m.tag","content":{"tags":{"m.lowpriority":{"order":0.9}}}}]},
          "timeline": {"events":[]}
        },
        "!dm1:progressive.chat": {
          "state": {"events":[{"type":"m.room.name","content":{"name":"Bob DM"}}]},
          "account_data": {"events":[{"type":"m.tag","content":{"tags":{"m.favourite":{"order":0.1},"u.work":{"order":0.5}}}}]},
          "timeline": {
            "events": [
              {"event_id":"$spam1","type":"m.room.message","sender":"@spammer:evil.org","origin_server_ts":1000,"content":{"msgtype":"m.text","body":"Buy spam!"}},
              {"event_id":"$bob1","type":"m.room.message","sender":"@bob:progressive.chat","origin_server_ts":1100,"content":{"msgtype":"m.text","body":"Hey Anton"}}
            ]
          }
        }
      }
    }
  })";
  const auto out = proto::matrix::ingest_sync_response(
      store, core::account_id{"mx-main"}, "@anton:progressive.chat", sync_json);
  PCHAT_EXPECT(out.ok);
  PCHAT_EXPECT(store.is_ignored("@spammer:evil.org"));

  const auto *dm1 = store.find_room("!dm1:progressive.chat");
  const auto *other = store.find_room("!other:progressive.chat");
  PCHAT_EXPECT(dm1 != nullptr && other != nullptr);
  PCHAT_EXPECT(dm1->kind == core::room_kind::direct);
  PCHAT_EXPECT(dm1->favourite && dm1->has_tag("u.work"));
  PCHAT_EXPECT(other->low_priority);
  PCHAT_EXPECT(store.custom_folders.contains("work"));
  PCHAT_EXPECT(store.rooms.front().id.value == "!dm1:progressive.chat");

  // Spammer message suppressed by m.ignored_user_list; Bob's message kept.
  const auto *tl = store.timeline_of("!dm1:progressive.chat");
  PCHAT_EXPECT(tl != nullptr && tl->size() == 1u && (*tl)[0].body == "Hey Anton");

  // Voyage folder filters.
  store.active_folder = "work";
  PCHAT_EXPECT(store.filtered_rooms().size() == 1u &&
               store.filtered_rooms()[0]->id.value == "!dm1:progressive.chat");
  store.active_folder = "favourite";
  PCHAT_EXPECT(store.filtered_rooms().size() == 1u);
  store.active_folder = "direct";
  PCHAT_EXPECT(store.filtered_rooms().size() == 1u);
  store.active_folder = "lowpriority";
  PCHAT_EXPECT(store.filtered_rooms().size() == 1u &&
               store.filtered_rooms()[0]->id.value == "!other:progressive.chat");
  store.active_folder.reset();
  PCHAT_EXPECT(store.filtered_rooms().size() == 2u);

  // Live HTTP loopback for /fav, /lowprio, /folder add, /ignore, /unignore.
  mock_m47_http_server srv;
  PCHAT_EXPECT(srv.start(5u));
  runtime::runtime_state rt;
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};
  rt.matrix.access_token = "syt_m47_tok";
  runtime::live_worker worker;
  wm::workspace_manager wm;
  const core::room_id dm_rid{"!dm1:progressive.chat"};

  PCHAT_EXPECT(runtime::handle_slash_command("/fav", dm_rid, store, rt, worker, &wm).handled);
  PCHAT_EXPECT(!store.find_room(dm_rid.value)->favourite);
  PCHAT_EXPECT(runtime::handle_slash_command("/lowprio", dm_rid, store, rt, worker, &wm).handled);
  PCHAT_EXPECT(store.find_room(dm_rid.value)->low_priority);
  PCHAT_EXPECT(
      runtime::handle_slash_command("/folder add dev", dm_rid, store, rt, worker, &wm).handled);
  PCHAT_EXPECT(store.custom_folders.contains("dev") &&
               store.find_room(dm_rid.value)->has_tag("u.dev"));
  PCHAT_EXPECT(runtime::handle_slash_command("/ignore @troll:example.org", dm_rid, store, rt,
                                             worker, &wm)
                   .handled);
  PCHAT_EXPECT(runtime::handle_slash_command("/unignore @spammer:evil.org", dm_rid, store, rt,
                                             worker, &wm)
                   .handled);
  PCHAT_EXPECT(store.is_ignored("@troll:example.org") && !store.is_ignored("@spammer:evil.org"));

  std::vector<std::string> notices;
  const auto dl = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (notices.size() < 5u && std::chrono::steady_clock::now() < dl) {
    for (auto &ev : worker.drain_events()) {
      if (auto *n = std::get_if<runtime::ev_notice>(&ev))
        notices.push_back(n->text);
    }
    if (notices.size() < 5u)
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  srv.stop();
  PCHAT_EXPECT(notices.size() == 5u);

  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 5u);
  PCHAT_EXPECT(reqs[0].method == "DELETE" &&
               reqs[0].path.find("/tags/m.favourite") != std::string::npos);
  PCHAT_EXPECT(reqs[1].method == "PUT" &&
               reqs[1].path.find("/tags/m.lowpriority") != std::string::npos);
  PCHAT_EXPECT(reqs[2].method == "PUT" && reqs[2].path.find("/tags/u.dev") != std::string::npos);
  PCHAT_EXPECT(reqs[3].method == "PUT" &&
               reqs[3].path.find("/account_data/m.ignored_user_list") != std::string::npos &&
               reqs[3].body.find("@troll:example.org") != std::string::npos);
  PCHAT_EXPECT(reqs[4].method == "PUT" &&
               reqs[4].path.find("/account_data/m.ignored_user_list") != std::string::npos &&
               reqs[4].body.find("@spammer:evil.org") == std::string::npos &&
               reqs[4].body.find("@troll:example.org") != std::string::npos);

  // Vault v4 cold-restart persistence of ignored_users & custom folders/tags.
  PCHAT_EXPECT(runtime::handle_slash_command("/folder select dev", dm_rid, store, rt, worker, &wm)
                   .handled);
  const auto saved = runtime::handle_slash_command(
      "/session save " + vault_file + " m47-pass", dm_rid, store, rt, worker, &wm);
  PCHAT_EXPECT(saved.handled && saved.message.find("OK") != std::string::npos);

  core::chat_store store2;
  runtime::runtime_state rt2;
  runtime::live_worker worker2;
  wm::workspace_manager wm2;
  const auto restored = runtime::handle_slash_command(
      "/session restore " + vault_file + " m47-pass", dm_rid, store2, rt2, worker2, &wm2);
  PCHAT_EXPECT(restored.handled && restored.message.find("restored") != std::string::npos);
  PCHAT_EXPECT(store2.is_ignored("@troll:example.org") && !store2.is_ignored("@spammer:evil.org"));
  PCHAT_EXPECT(store2.custom_folders.contains("dev"));
  PCHAT_EXPECT(store2.active_folder.has_value() && *store2.active_folder == "dev");
  PCHAT_EXPECT(store2.find_room(dm_rid.value) != nullptr &&
               store2.find_room(dm_rid.value)->has_tag("u.dev"));

  std::filesystem::remove_all(tmp_dir, ec);
}

void test_m47_m48_native_c_abi_folders_and_autocomplete() {
  pchat_ios_engine_init();
  pchat_ios_select_room(0);
  PCHAT_EXPECT(pchat_ios_room_count() == 4u);

  pchat_ios_submit_input("/folder create ops");
  pchat_ios_submit_input("/folder add ops");
  const std::string fj = pchat_ios_folders_json();
  const auto doc = core::json::parse(fj);
  PCHAT_EXPECT(doc.has_value() && fj.find("ops") != std::string::npos);

  PCHAT_EXPECT(pchat_ios_select_folder("ops") == 1);
  PCHAT_EXPECT(pchat_ios_room_count() == 1u);
  PCHAT_EXPECT(pchat_ios_select_folder("all") == 1);
  PCHAT_EXPECT(pchat_ios_room_count() == 4u);

  PCHAT_EXPECT(std::string(pchat_ios_autocomplete_json("/fol")).find("/folder") !=
               std::string::npos);
  PCHAT_EXPECT(std::string(pchat_ios_autocomplete_json("/ig")).find("/ignore") !=
               std::string::npos);
}

}  // namespace

extern "C++" int main() {
  wsa_guard wsa;
  test_m47_account_data_tags_ignore_and_vault_v4();
  test_m47_m48_native_c_abi_folders_and_autocomplete();
  return 0;
}
