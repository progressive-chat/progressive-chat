// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 45 + Milestone 46 test suite:
//   * M46: Matrix m.room.tombstone & m.room.pinned_events ingestion in classic /sync
//          and MSC4186 Sliding Sync, plus live HTTP loopback for /pin, /unpin, /upgrade
//   * M46: Pure C++26 composer autocomplete engine for @mentions (+ @room), #rooms,
//          /slash commands, and :emoji: / MSC2545 custom shortcodes
//   * M45: Native C ABI exports for iOS/macOS/Win32 shells (invites, spaces, pinned
//          events, accept/reject invite, and live composer autocomplete JSON)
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

export module pchat.test.m45_m46;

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

struct recorded_http_req {
  std::string method;
  std::string path;
  std::string body;
};

class mock_m46_http_server {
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

  ~mock_m46_http_server() { stop(); }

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

        std::string resp_body = R"({"event_id":"$m46-st-)" + std::to_string(i + 1) + R"("})";
        if (path.find("/upgrade") != std::string::npos)
          resp_body = R"({"replacement_room":"!v11-hq:progressive.chat"})";
        const std::string http_resp =
            "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
            std::to_string(resp_body.size()) + "\r\nConnection: close\r\n\r\n" + resp_body;
        (void)::send(c, http_resp.data(), static_cast<int>(http_resp.size()), 0);
      }
      close_native(c);
    }
  }
};

void test_m46_tombstone_and_pinning_sync_and_live_http() {
  core::chat_store store;
  const core::room_id legacy_rid{"!old-hq:progressive.chat"};
  const core::room_id live_rid{"!active-hq:progressive.chat"};

  const std::string sync_json = R"({
    "next_batch": "s_m46_1",
    "rooms": {
      "join": {
        "!old-hq:progressive.chat": {
          "state": {
            "events": [
              {"type":"m.room.name","content":{"name":"Old HQ"}},
              {"type":"m.room.pinned_events","content":{"pinned":["$ev1","$ev2"]}},
              {"type":"m.room.tombstone","content":{"body":"Upgraded to v11","replacement_room":"!new-hq:progressive.chat"}}
            ]
          },
          "timeline": {
            "events": [
              {"event_id":"$ev1","type":"m.room.message","sender":"@anton:progressive.chat","origin_server_ts":1000,"content":{"msgtype":"m.text","body":"Pinned welcome rules"}}
            ]
          }
        }
      }
    }
  })";
  const auto out = proto::matrix::ingest_sync_response(
      store, core::account_id{"mx-main"}, "@anton:progressive.chat", sync_json);
  PCHAT_EXPECT(out.ok);
  const auto *old_r = store.find_room(legacy_rid.value);
  PCHAT_EXPECT(old_r != nullptr);
  PCHAT_EXPECT(old_r->historical);
  PCHAT_EXPECT(old_r->tombstone_reason == "Upgraded to v11");
  PCHAT_EXPECT(old_r->replacement_room.has_value() &&
               old_r->replacement_room->value == "!new-hq:progressive.chat");
  PCHAT_EXPECT(old_r->pinned_events.size() == 2u);

  // Also verify MSC4186 Sliding Sync live timeline ingestion of pinned_events & tombstone.
  proto::matrix::sliding_sync_session ss;
  const std::string ss_json = R"({
    "pos": "p2",
    "rooms": {
      "!ss-room:progressive.chat": {
        "name": "Sliding Room",
        "timeline": [
          {"type":"m.room.pinned_events","content":{"pinned":["$ss-pin-1"]}},
          {"type":"m.room.tombstone","content":{"body":"Migrated","replacement_room":"!ss-v11:progressive.chat"}}
        ]
      }
    }
  })";
  const auto ss_out =
      ss.ingest(store, core::account_id{"mx-main"}, "@anton:progressive.chat", ss_json);
  PCHAT_EXPECT(ss_out.ok);
  const auto *ssr = store.find_room("!ss-room:progressive.chat");
  PCHAT_EXPECT(ssr != nullptr && ssr->historical && ssr->pinned_events.size() == 1u &&
               ssr->replacement_room.has_value() &&
               ssr->replacement_room->value == "!ss-v11:progressive.chat");

  // Slash commands: /pins & /upgrade on tombstoned room, then live HTTP /pin, /unpin, /upgrade.
  runtime::runtime_state rt;
  runtime::live_worker worker;
  const auto pins_cmd = runtime::handle_slash_command("/pins", legacy_rid, store, rt, worker);
  PCHAT_EXPECT(pins_cmd.handled &&
               pins_cmd.message.find("Pinned welcome rules") != std::string::npos);
  const auto up_tomb = runtime::handle_slash_command("/upgrade", legacy_rid, store, rt, worker);
  PCHAT_EXPECT(up_tomb.handled &&
               up_tomb.message.find("!new-hq:progressive.chat") != std::string::npos);

  core::room_summary live_r;
  live_r.id = live_rid;
  live_r.protocol = core::protocol_kind::matrix;
  live_r.name = "Active HQ";
  store.rooms.push_back(live_r);

  mock_m46_http_server srv;
  PCHAT_EXPECT(srv.start(3u));
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};
  rt.matrix.access_token = "syt_m46_tok";

  PCHAT_EXPECT(runtime::handle_slash_command("/pin $ev9", live_rid, store, rt, worker).handled);
  PCHAT_EXPECT(store.find_room(live_rid.value)->pinned_events.size() == 1u);
  PCHAT_EXPECT(runtime::handle_slash_command("/unpin $ev9", live_rid, store, rt, worker).handled);
  PCHAT_EXPECT(store.find_room(live_rid.value)->pinned_events.empty());
  PCHAT_EXPECT(runtime::handle_slash_command("/upgrade 11", live_rid, store, rt, worker).handled);

  std::vector<std::string> notices;
  const auto dl = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (notices.size() < 3u && std::chrono::steady_clock::now() < dl) {
    for (auto &ev : worker.drain_events()) {
      if (auto *n = std::get_if<runtime::ev_notice>(&ev))
        notices.push_back(n->text);
    }
    if (notices.size() < 3u)
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  srv.stop();
  PCHAT_EXPECT(notices.size() == 3u);
  PCHAT_EXPECT(notices[2].find("!v11-hq:progressive.chat") != std::string::npos);

  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 3u);
  PCHAT_EXPECT(reqs[0].method == "PUT" &&
               reqs[0].path.find("/state/m.room.pinned_events") != std::string::npos &&
               reqs[0].body.find("$ev9") != std::string::npos);
  PCHAT_EXPECT(reqs[1].method == "PUT" &&
               reqs[1].path.find("/state/m.room.pinned_events") != std::string::npos &&
               reqs[1].body.find("[]") != std::string::npos);
  PCHAT_EXPECT(reqs[2].method == "POST" && reqs[2].path.find("/upgrade") != std::string::npos &&
               reqs[2].body.find("\"11\"") != std::string::npos);
}

void test_m46_composer_autocomplete_engine() {
  core::chat_store store;
  const core::room_id rid{"!eng:progressive.chat"};
  core::room_summary rs;
  rs.id = rid;
  rs.name = "Engineering";
  rs.canonical_alias = "#engineering:progressive.chat";
  rs.members.insert_or_assign("@alice:progressive.chat", "Alice Dev");
  rs.members.insert_or_assign("@bob:progressive.chat", "Bob Ops");
  store.rooms.push_back(rs);

  std::map<std::string, std::string, std::less<>> custom_emoji;
  custom_emoji.insert_or_assign("party", "mxc://progressive.chat/party");

  // 1. Slash command autocomplete at column 0 (and suppressed mid-line).
  const auto c_slash =
      core::autocomplete::complete_composer_input("/thr", store, &rid, custom_emoji);
  PCHAT_EXPECT(c_slash.trigger == '/' && c_slash.items.size() == 2u);
  PCHAT_EXPECT(core::autocomplete::apply_completion("/thr", c_slash, 0) == "/threads ");
  const auto c_mid_slash =
      core::autocomplete::complete_composer_input("hello /thr", store, &rid, custom_emoji);
  PCHAT_EXPECT(c_mid_slash.items.empty());

  // 2. @mention autocomplete (room members + @room).
  const auto c_user =
      core::autocomplete::complete_composer_input("ping @al", store, &rid, custom_emoji);
  PCHAT_EXPECT(c_user.trigger == '@' && !c_user.items.empty());
  PCHAT_EXPECT(c_user.items[0].insert_text == "@alice:progressive.chat");
  PCHAT_EXPECT(core::autocomplete::apply_completion("ping @al", c_user, 0) ==
               "ping @alice:progressive.chat ");
  const auto c_room_ping =
      core::autocomplete::complete_composer_input("@ro", store, &rid, custom_emoji);
  PCHAT_EXPECT(!c_room_ping.items.empty() && c_room_ping.items[0].insert_text == "@room");

  // 3. #room alias autocomplete.
  const auto c_alias =
      core::autocomplete::complete_composer_input("see #eng", store, &rid, custom_emoji);
  PCHAT_EXPECT(c_alias.trigger == '#' && !c_alias.items.empty());
  PCHAT_EXPECT(c_alias.items[0].insert_text == "#engineering:progressive.chat");

  // 4. :emoji: built-in + MSC2545 custom shortcodes.
  const auto c_custom =
      core::autocomplete::complete_composer_input("ship :par", store, &rid, custom_emoji);
  PCHAT_EXPECT(c_custom.trigger == ':' && !c_custom.items.empty());
  PCHAT_EXPECT(c_custom.items[0].insert_text == ":party:");
  const auto c_builtin =
      core::autocomplete::complete_composer_input("go :rock", store, &rid, custom_emoji);
  PCHAT_EXPECT(!c_builtin.items.empty() && c_builtin.items[0].insert_text == ":rocket:");

  // JSON serialization & /emoji + /complete slash commands.
  const auto jdoc = core::json::parse(core::autocomplete::serialize_completion_json(c_user));
  PCHAT_EXPECT(jdoc.has_value() && jdoc->int_at("count", 0) >= 1 &&
               jdoc->string_at("trigger", "") == "@");

  runtime::runtime_state rt;
  runtime::live_worker worker;
  PCHAT_EXPECT(
      runtime::handle_slash_command("/emoji add meow mxc://progressive.chat/meow", rid, store, rt,
                                    worker)
          .handled);
  const auto comp = runtime::handle_slash_command("/complete :meo", rid, store, rt, worker);
  PCHAT_EXPECT(comp.handled && comp.message.find(":meow:") != std::string::npos);
}

void test_m45_native_c_abi_invites_spaces_pins_and_autocomplete() {
  pchat_ios_engine_init();
  pchat_ios_select_room(0);

  pchat_ios_submit_input("/pin $init-1");
  const std::string pins_raw = pchat_ios_pinned_events_json();
  const auto pdoc = core::json::parse(pins_raw);
  PCHAT_EXPECT(pdoc.has_value() && pdoc->int_at("count", 0) >= 1);
  PCHAT_EXPECT(pins_raw.find("$init-1") != std::string::npos);

  pchat_ios_submit_input("/space create NativeSpace");
  const std::string sp_raw = pchat_ios_spaces_json();
  const auto sdoc = core::json::parse(sp_raw);
  PCHAT_EXPECT(sdoc.has_value() && sdoc->int_at("count", 0) >= 1);
  PCHAT_EXPECT(sp_raw.find("NativeSpace") != std::string::npos);

  const std::string inv_raw = pchat_ios_invites_json();
  const auto idoc = core::json::parse(inv_raw);
  PCHAT_EXPECT(idoc.has_value() && idoc->find("invites") != nullptr);
  PCHAT_EXPECT(pchat_ios_accept_invite("!inv-abi:local") == 1);
  PCHAT_EXPECT(pchat_ios_reject_invite("!inv-abi2:local") == 1);

  const std::string ac_cmd = pchat_ios_autocomplete_json("/pin");
  const auto ac1 = core::json::parse(ac_cmd);
  PCHAT_EXPECT(ac1.has_value() && ac1->int_at("count", 0) >= 1);
  PCHAT_EXPECT(ac_cmd.find("/pins") != std::string::npos);

  const std::string ac_em = pchat_ios_autocomplete_json("nice :roc");
  PCHAT_EXPECT(ac_em.find(":rocket:") != std::string::npos);

  pchat_ios_submit_input("/unpin $init-1");
}

}  // namespace

extern "C++" int main() {
  wsa_guard wsa;
  test_m46_tombstone_and_pinning_sync_and_live_http();
  test_m46_composer_autocomplete_engine();
  test_m45_native_c_abi_invites_spaces_pins_and_autocomplete();
  return 0;
}
