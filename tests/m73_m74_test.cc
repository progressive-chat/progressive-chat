// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 73 + Milestone 74 test suite:
//   * M73: Matrix /follow-upgrade (m.room.tombstone auto-join & local room jump),
//          IRCv3 /irc topic|whois|part builders & state, and XMPP XEP-0045 MUC
//          /xmpp join|leave|nick|subject builders & room registration
//   * M74: Autocomplete (/follow-upgrade), Native C ABI pchat_ios_edit_history_json(),
//          pchat_ios_export_megolm_keys(), and pchat_ios_shortcuts_summary()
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

export module pchat.test.m73_m74;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.proto.irc.client;
import pchat.proto.xmpp.client;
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
};

class mock_m73_http_server {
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
    if (::listen(listen_fd_, 8) != 0)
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

  ~mock_m73_http_server() { stop(); }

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
      for (;;) {
        const auto n = ::recv(c, buf, sizeof(buf), 0);
        if (n <= 0)
          break;
        raw.append(buf, static_cast<std::size_t>(n));
        if ((header_end = raw.find("\r\n\r\n")) != std::string::npos)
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
        {
          std::lock_guard<std::mutex> lk(mu_);
          requests_.push_back({method, path});
        }
        const std::string resp_body = R"({"room_id":"!new73:progressive.chat"})";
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

  // 1. M73: Matrix /follow-upgrade live Matrix join + local jump when already joined
  core::chat_store store;
  const core::room_id old_room{"!old73:progressive.chat"};
  const core::room_id new_room{"!new73:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = old_room;
    rs.name = "Legacy Room";
    rs.protocol = core::protocol_kind::matrix;
    rs.historical = true;
    rs.tombstone_reason = "Upgraded to v11";
    rs.replacement_room = new_room;
    store.rooms.push_back(std::move(rs));
    store.active_room = old_room;

    core::room_summary irc_r;
    irc_r.id = core::room_id{"irc:irc.libera.chat/#pchat"};
    irc_r.name = "#pchat";
    irc_r.protocol = core::protocol_kind::irc;
    irc_r.kind = core::room_kind::irc_channel;
    store.rooms.push_back(std::move(irc_r));
  }

  mock_m73_http_server srv;
  PCHAT_EXPECT(srv.start(1));

  runtime::runtime_state rt;
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.access_token = "tok73";
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};

  runtime::live_worker worker;
  const auto r_fup = runtime::handle_slash_command("/follow-upgrade", old_room, store, rt, worker);
  PCHAT_EXPECT(r_fup.handled);
  PCHAT_EXPECT(r_fup.message.find("!new73:progressive.chat") != std::string::npos);

  bool saw_join = false;
  for (int spin = 0; spin < 100 && !saw_join; ++spin) {
    for (const auto &ev : worker.drain_events()) {
      if (const auto *n = std::get_if<runtime::ev_notice>(&ev))
        if (n->text.find("!new73:progressive.chat") != std::string::npos)
          saw_join = true;
    }
    if (!saw_join)
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  worker.stop();
  srv.stop();

  PCHAT_EXPECT(saw_join);
  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 1u);
  PCHAT_EXPECT(reqs[0].method == "POST");
  PCHAT_EXPECT(reqs[0].path.find("/_matrix/client/v3/join/%21new73%3Aprogressive.chat") !=
               std::string::npos);

  // If replacement room already exists in chat_store, /follow-upgrade switches directly.
  {
    core::room_summary nr;
    nr.id = new_room;
    nr.name = "Modern Room v11";
    nr.protocol = core::protocol_kind::matrix;
    nr.unread_count = 4;
    store.rooms.push_back(std::move(nr));
  }
  const auto r_fup2 = runtime::handle_slash_command("/follow-upgrade", old_room, store, rt, worker);
  PCHAT_EXPECT(r_fup2.handled && store.active_room == new_room);
  PCHAT_EXPECT(store.find_room(new_room.value)->unread_count == 0u);

  // 2. M73: IRCv3 /irc topic, whois, part
  PCHAT_EXPECT(proto::irc::ircv3_session::build_topic("#pchat", "C++26 rocks") ==
               "TOPIC #pchat :C++26 rocks\r\n");
  PCHAT_EXPECT(proto::irc::ircv3_session::build_whois("alice") == "WHOIS alice\r\n");
  PCHAT_EXPECT(proto::irc::ircv3_session::build_part("#pchat", "bye") == "PART #pchat :bye\r\n");

  const auto irc_t =
      runtime::handle_slash_command("/irc topic #pchat Pure C++26", old_room, store, rt, worker);
  PCHAT_EXPECT(irc_t.handled && irc_t.message.find("TOPIC #pchat :Pure C++26") != std::string::npos);
  PCHAT_EXPECT(store.find_room("irc:irc.libera.chat/#pchat")->topic_plain == "Pure C++26");

  const auto irc_w = runtime::handle_slash_command("/irc whois bob", old_room, store, rt, worker);
  PCHAT_EXPECT(irc_w.handled && irc_w.message.find("WHOIS bob") != std::string::npos);

  const auto irc_p =
      runtime::handle_slash_command("/irc part #pchat Later", old_room, store, rt, worker);
  PCHAT_EXPECT(irc_p.handled && irc_p.message.find("PART #pchat :Later") != std::string::npos);
  PCHAT_EXPECT(store.find_room("irc:irc.libera.chat/#pchat")->historical);

  // 3. M73: XMPP XEP-0045 MUC /xmpp join, nick, subject, leave
  const auto x_join = runtime::handle_slash_command(
      "/xmpp join dev@conference.progressive.chat anton", old_room, store, rt, worker);
  PCHAT_EXPECT(x_join.handled && x_join.message.find("jabber.org/protocol/muc") != std::string::npos);
  PCHAT_EXPECT(store.find_room("xmpp:dev@conference.progressive.chat") != nullptr);

  const auto x_nick = runtime::handle_slash_command(
      "/xmpp nick dev@conference.progressive.chat anton26", old_room, store, rt, worker);
  PCHAT_EXPECT(x_nick.handled &&
               x_nick.message.find("dev@conference.progressive.chat/anton26") != std::string::npos);

  const auto x_subj = runtime::handle_slash_command(
      "/xmpp subject dev@conference.progressive.chat OMEMO 2 Ready", old_room, store, rt, worker);
  PCHAT_EXPECT(x_subj.handled && x_subj.message.find("<subject>OMEMO 2 Ready</subject>") !=
                                     std::string::npos);
  PCHAT_EXPECT(store.find_room("xmpp:dev@conference.progressive.chat")->topic_plain ==
               "OMEMO 2 Ready");

  const auto x_leave = runtime::handle_slash_command(
      "/xmpp leave dev@conference.progressive.chat anton26", old_room, store, rt, worker);
  PCHAT_EXPECT(x_leave.handled && x_leave.message.find("type='unavailable'") != std::string::npos);
  PCHAT_EXPECT(store.find_room("xmpp:dev@conference.progressive.chat")->historical);

  // 4. M74: Autocomplete (/follow-upgrade) & Native C ABI edit history / key export / shortcuts
  const auto ac_fu =
      core::autocomplete::complete_composer_input("/follow-u", store, &old_room, {}, 8);
  PCHAT_EXPECT(!ac_fu.items.empty() && ac_fu.items.front().insert_text == "/follow-upgrade");

  pchat_ios_engine_init();
  pchat_ios_submit_input("Hello M74 draft");
  pchat_ios_submit_input("s/draft/final/");
  const std::string eh_json = pchat_ios_edit_history_json();
  PCHAT_EXPECT(eh_json.find("\"count\":1") != std::string::npos);
  PCHAT_EXPECT(eh_json.find("Hello M74 draft") != std::string::npos);
  PCHAT_EXPECT(eh_json.find("Hello M74 final") != std::string::npos);

  // Sandbox escape rejected by C ABI key export
  PCHAT_EXPECT(pchat_ios_export_megolm_keys("../../escape.txt", "Pass74!") == 0);

  const std::string sc = pchat_ios_shortcuts_summary();
  PCHAT_EXPECT(sc.find("Cmd/Ctrl+K") != std::string::npos);
  PCHAT_EXPECT(sc.find("Workspace Hub") != std::string::npos);

  return pchat::test::finish("m73_m74");
}
