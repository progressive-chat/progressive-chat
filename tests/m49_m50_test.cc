// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 49 + Milestone 50 test suite:
//   * M49: Matrix m.presence /sync ingestion, /presence online|unavailable|offline|who,
//          server-side search POST /_matrix/client/v3/search (/search-remote),
//          and room alias directory GET/PUT/DELETE (/alias resolve|add|remove)
//   * M50: Comprehensive pure C++26 subsystem self-diagnostics (/doctor),
//          native C ABI pchat_ios_doctor_json & pchat_ios_presence_summary,
//          and autocomplete coverage for M49/M50 slash commands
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

export module pchat.test.m49_m50;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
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

class mock_m49_http_server {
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

  ~mock_m49_http_server() { stop(); }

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

        std::string resp_body = "{}";
        if (path == "/_matrix/client/v3/search") {
          resp_body = R"({
            "search_categories": {
              "room_events": {
                "count": 2,
                "results": [
                  {"rank": 0.95, "result": {"room_id":"!hq:progressive.chat","event_id":"$s1","sender":"@alice:progressive.chat","content":{"body":"Pure C++26 modules"}}},
                  {"rank": 0.72, "result": {"room_id":"!hq:progressive.chat","event_id":"$s2","sender":"@bob:progressive.chat","content":{"body":"C++26 CI green"}}}
                ]
              }
            }
          })";
        } else if (method == "GET" && path.find("/directory/room/") != std::string::npos) {
          resp_body = R"({"room_id":"!hq:progressive.chat","servers":["progressive.chat"]})";
        }
        const std::string http_resp =
            "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
            std::to_string(resp_body.size()) + "\r\nConnection: close\r\n\r\n" + resp_body;
        (void)::send(c, http_resp.data(), static_cast<int>(http_resp.size()), 0);
      }
      close_native(c);
    }
  }
};

void test_m49_presence_remote_search_and_aliases() {
  core::chat_store store;
  const core::room_id hq{"!hq:progressive.chat"};
  core::room_summary rs;
  rs.id = hq;
  rs.protocol = core::protocol_kind::matrix;
  rs.name = "HQ";
  store.rooms.push_back(rs);

  const std::string sync_json = R"({
    "next_batch": "s_m49_1",
    "presence": {
      "events": [
        {"type":"m.presence","sender":"@alice:progressive.chat","content":{"presence":"online","status_msg":"Building C++26","currently_active":true,"last_active_ago":1200}},
        {"type":"m.presence","sender":"@bob:progressive.chat","content":{"presence":"unavailable","last_active_ago":120000}}
      ]
    },
    "rooms": {"join": {}}
  })";
  const auto out = proto::matrix::ingest_sync_response(
      store, core::account_id{"mx-main"}, "@anton:progressive.chat", sync_json);
  PCHAT_EXPECT(out.ok);
  const auto *pa = store.presence_of("@alice:progressive.chat");
  const auto *pb = store.presence_of("@bob:progressive.chat");
  PCHAT_EXPECT(pa != nullptr && pa->status == core::presence_kind::online &&
               pa->status_msg == "Building C++26" && pa->currently_active);
  PCHAT_EXPECT(pb != nullptr && pb->status == core::presence_kind::away &&
               pb->last_active_ago_ms == 120000);

  runtime::runtime_state rt;
  runtime::live_worker worker;
  wm::workspace_manager wm;
  const auto who_a =
      runtime::handle_slash_command("/presence who @alice:progressive.chat", hq, store, rt, worker);
  PCHAT_EXPECT(who_a.handled && who_a.message.find("online") != std::string::npos &&
               who_a.message.find("Building C++26") != std::string::npos);

  mock_m49_http_server srv;
  PCHAT_EXPECT(srv.start(5u));
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};
  rt.matrix.access_token = "syt_m49_tok";

  PCHAT_EXPECT(
      runtime::handle_slash_command("/search-remote C++26", hq, store, rt, worker, &wm).handled);
  PCHAT_EXPECT(
      runtime::handle_slash_command("/presence online Shipping M50", hq, store, rt, worker, &wm)
          .handled);
  PCHAT_EXPECT(
      runtime::handle_slash_command("/alias add #m50:progressive.chat", hq, store, rt, worker, &wm)
          .handled);
  PCHAT_EXPECT(runtime::handle_slash_command("/alias resolve #m50:progressive.chat", hq, store, rt,
                                             worker, &wm)
                   .handled);
  PCHAT_EXPECT(runtime::handle_slash_command("/alias remove #m50:progressive.chat", hq, store, rt,
                                             worker, &wm)
                   .handled);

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
  PCHAT_EXPECT(notices[0].find("2 hit(s)") != std::string::npos &&
               notices[0].find("Pure C++26 modules") != std::string::npos);
  PCHAT_EXPECT(notices[1].find("online") != std::string::npos &&
               notices[1].find("Shipping M50") != std::string::npos);
  PCHAT_EXPECT(notices[3].find("!hq:progressive.chat") != std::string::npos);

  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 5u);
  PCHAT_EXPECT(reqs[0].method == "POST" && reqs[0].path == "/_matrix/client/v3/search" &&
               reqs[0].body.find("C++26") != std::string::npos);
  PCHAT_EXPECT(reqs[1].method == "PUT" && reqs[1].path.find("/presence/") != std::string::npos &&
               reqs[1].body.find("Shipping M50") != std::string::npos);
  PCHAT_EXPECT(reqs[2].method == "PUT" &&
               reqs[2].path.find("/directory/room/") != std::string::npos &&
               reqs[2].body.find("!hq:progressive.chat") != std::string::npos);
  PCHAT_EXPECT(reqs[3].method == "GET" &&
               reqs[3].path.find("/directory/room/") != std::string::npos);
  PCHAT_EXPECT(reqs[4].method == "DELETE" &&
               reqs[4].path.find("/directory/room/") != std::string::npos);

  // Milestone 50: /doctor comprehensive self-diagnostics JSON.
  const auto doc_rep = runtime::handle_slash_command("/doctor", hq, store, rt, worker, &wm);
  PCHAT_EXPECT(doc_rep.handled && doc_rep.message.starts_with("Doctor OK: "));
  const auto doc = core::json::parse(std::string_view(doc_rep.message).substr(11));
  PCHAT_EXPECT(doc.has_value() && doc->is_object());
  PCHAT_EXPECT(doc->string_at("status", "") == "ok");
  PCHAT_EXPECT(doc->int_at("rust_percent", -1) == 0);
  PCHAT_EXPECT(doc->int_at("harnesses_supported", 0) == 8);
  PCHAT_EXPECT(doc->int_at("ecosystem_abi", 0) == 1);
  PCHAT_EXPECT(doc->bool_at("e2ee_olm_ready", false));
  PCHAT_EXPECT(doc->int_at("presences_tracked", 0) >= 3);
  PCHAT_EXPECT(doc->int_at("wm_panes", 0) >= 1);
}

void test_m50_native_c_abi_doctor_presence_and_autocomplete() {
  pchat_ios_engine_init();
  pchat_ios_submit_input("/presence online Ready for M50");
  PCHAT_EXPECT(std::string_view(pchat_ios_presence_summary()).find("1 online") !=
               std::string_view::npos);

  const std::string doc_raw = pchat_ios_doctor_json();
  const auto doc = core::json::parse(doc_raw);
  PCHAT_EXPECT(doc.has_value() && doc->string_at("status", "") == "ok");
  PCHAT_EXPECT(doc->int_at("rust_percent", -1) == 0);
  PCHAT_EXPECT(doc->int_at("harnesses_supported", 0) == 8);
  PCHAT_EXPECT(doc->bool_at("e2ee_olm_ready", false));

  PCHAT_EXPECT(std::string(pchat_ios_autocomplete_json("/doc")).find("/doctor") !=
               std::string::npos);
  PCHAT_EXPECT(std::string(pchat_ios_autocomplete_json("/pres")).find("/presence") !=
               std::string::npos);
  PCHAT_EXPECT(std::string(pchat_ios_autocomplete_json("/al")).find("/alias") !=
               std::string::npos);
  PCHAT_EXPECT(std::string(pchat_ios_autocomplete_json("/search-r")).find("/search-remote") !=
               std::string::npos);
}

}  // namespace

extern "C++" int main() {
  wsa_guard wsa;
  test_m49_presence_remote_search_and_aliases();
  test_m50_native_c_abi_doctor_presence_and_autocomplete();
  return 0;
}
