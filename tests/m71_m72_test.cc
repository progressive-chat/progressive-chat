// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 71 + Milestone 72 test suite:
//   * M71: MSC3381 /poll-close (org.matrix.msc3381.poll.end + vote locking),
//          Draupnir-style /purge mass redaction, and /media list|prune cache management
//   * M72: Autocomplete (/poll-close, /purge, /media), /doctor media_cache_entries,
//          and Native C ABI pchat_ios_quick_switch() & pchat_ios_media_summary()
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

export module pchat.test.m71_m72;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.proto.matrix.client;
import pchat.proto.matrix.media;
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

class mock_m71_http_server {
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

  ~mock_m71_http_server() { stop(); }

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
        const std::string resp_body = R"({"event_id":"$op71"})";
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

  core::chat_store store;
  const core::room_id mod_room{"!mod71:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = mod_room;
    rs.name = "Moderation HQ";
    rs.protocol = core::protocol_kind::matrix;
    store.rooms.push_back(std::move(rs));
    store.active_room = mod_room;

    // Seed a poll, 3 spammer messages, 1 benign message, and 1 media attachment.
    core::timeline_event pev;
    pev.id = core::event_id{"$poll71"};
    pev.room = mod_room;
    pev.sender = core::user_id{"@anton:progressive.chat"};
    pev.sender_display_name = "Anton";
    pev.kind = core::message_kind::poll;
    core::poll_snapshot ps;
    ps.question = "Ship M72?";
    ps.choices = {{"a1", "Yes"}, {"a2", "Now"}};
    pev.body = ps.format_summary();
    pev.poll = std::move(ps);
    store.append_event(std::move(pev));

    for (int i = 1; i <= 3; ++i) {
      core::timeline_event sp;
      sp.id = core::event_id{"$spam" + std::to_string(i)};
      sp.room = mod_room;
      sp.sender = core::user_id{"@spammer:evil.test"};
      sp.sender_display_name = "Spammer";
      sp.body = "Buy crypto #" + std::to_string(i);
      store.append_event(std::move(sp));
    }

    core::timeline_event ok_ev;
    ok_ev.id = core::event_id{"$good1"};
    ok_ev.room = mod_room;
    ok_ev.sender = core::user_id{"@alice:progressive.chat"};
    ok_ev.sender_display_name = "Alice";
    ok_ev.body = "photo.png";
    ok_ev.kind = core::message_kind::media;
    core::media_attachment att;
    att.mxc_url = "mxc://progressive.chat/img71";
    att.filename = "diagram.png";
    att.mimetype = "image/png";
    att.encrypted = true;
    ok_ev.attachment = std::move(att);
    store.append_event(std::move(ok_ev));
  }

  mock_m71_http_server srv;
  PCHAT_EXPECT(srv.start(3));  // 1: poll.end + 2: two redactions from /purge @spammer:evil.test 2

  runtime::runtime_state rt;
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.access_token = "tok71";
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};

  runtime::live_worker worker;

  // 1. M71: /poll-close closes poll locally, sends m.poll.end, and blocks subsequent /vote
  const auto r_pc = runtime::handle_slash_command(
      "/poll-close $poll71 Consensus reached", mod_room, store, rt, worker);
  PCHAT_EXPECT(r_pc.handled && r_pc.message.find("Closing MSC3381 poll $poll71") != std::string::npos);

  const auto r_late_vote =
      runtime::handle_slash_command("/vote $poll71 a1", mod_room, store, rt, worker);
  PCHAT_EXPECT(r_late_vote.handled &&
               r_late_vote.message.find("already closed") != std::string::npos);

  // 2. M71: /purge @spammer:evil.test 2 redacts newest 2 spam messages & leaves Alice untouched
  const auto r_purge =
      runtime::handle_slash_command("/purge @spammer:evil.test 2", mod_room, store, rt, worker);
  PCHAT_EXPECT(r_purge.handled);
  PCHAT_EXPECT(r_purge.message.find("Purged 2 message(s)") != std::string::npos);
  PCHAT_EXPECT(r_purge.message.find("queued 2 Matrix redaction(s)") != std::string::npos);

  const auto *tl = store.timeline_of(mod_room.value);
  PCHAT_EXPECT(tl != nullptr);
  std::size_t redacted_spam = 0;
  bool alice_intact = false;
  for (const auto &ev : *tl) {
    if (ev.sender.value == "@spammer:evil.test" && ev.kind == core::message_kind::redacted)
      ++redacted_spam;
    if (ev.id.value == "$good1" && ev.kind == core::message_kind::media)
      alice_intact = true;
  }
  PCHAT_EXPECT(redacted_spam == 2u);
  PCHAT_EXPECT(alice_intact);

  std::size_t notices = 0;
  for (int spin = 0; spin < 100 && notices < 3; ++spin) {
    for (const auto &ev : worker.drain_events()) {
      if (std::holds_alternative<runtime::ev_notice>(ev))
        ++notices;
    }
    if (notices < 3)
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  worker.stop();
  srv.stop();

  PCHAT_EXPECT(notices == 3u);
  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 3u);
  PCHAT_EXPECT(reqs[0].method == "PUT");
  PCHAT_EXPECT(reqs[0].path.find("/send/org.matrix.msc3381.poll.end/") != std::string::npos);
  PCHAT_EXPECT(reqs[0].body.find("\"event_id\":\"$poll71\"") != std::string::npos);
  PCHAT_EXPECT(reqs[0].body.find("Consensus reached") != std::string::npos);

  PCHAT_EXPECT(reqs[1].path.find("/redact/%24spam3/") != std::string::npos);
  PCHAT_EXPECT(reqs[2].path.find("/redact/%24spam2/") != std::string::npos);

  // 3. M71: /media list & /media prune
  rt.media_cache.put_ready("mxc://progressive.chat/a", "a.bin", "application/octet-stream",
                           std::vector<std::uint8_t>(2048, 0x41u), true, true);
  rt.media_cache.put_ready("mxc://progressive.chat/b", "b.bin", "application/octet-stream",
                           std::vector<std::uint8_t>(1024, 0x42u), false, true);
  const auto r_mlist = runtime::handle_slash_command("/media list", mod_room, store, rt, worker);
  PCHAT_EXPECT(r_mlist.handled);
  PCHAT_EXPECT(r_mlist.message.find("Room attachments (1)") != std::string::npos);
  PCHAT_EXPECT(r_mlist.message.find("diagram.png") != std::string::npos);
  PCHAT_EXPECT(r_mlist.message.find("2/2 ready") != std::string::npos);

  const std::string doc1 = rt.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc1.find("\"media_cache_entries\":2") != std::string::npos);

  const auto r_mprune1 =
      runtime::handle_slash_command("/media prune 1", mod_room, store, rt, worker);
  PCHAT_EXPECT(r_mprune1.handled && r_mprune1.message.find("Pruned 1") != std::string::npos);
  PCHAT_EXPECT(rt.media_cache.size() == 1u);

  const auto r_mprune0 =
      runtime::handle_slash_command("/media prune", mod_room, store, rt, worker);
  PCHAT_EXPECT(r_mprune0.handled && rt.media_cache.size() == 0u);
  PCHAT_EXPECT(rt.media_cache.total_bytes() == 0u);

  // 4. M72: Autocomplete (/poll-close, /purge, /media) & Native C ABI pchat_ios_quick_switch / media
  const auto ac_pc = core::autocomplete::complete_composer_input("/poll-c", store, &mod_room, {}, 8);
  PCHAT_EXPECT(!ac_pc.items.empty() && ac_pc.items.front().insert_text == "/poll-close");
  const auto ac_pg = core::autocomplete::complete_composer_input("/purg", store, &mod_room, {}, 8);
  PCHAT_EXPECT(!ac_pg.items.empty() && ac_pg.items.front().insert_text == "/purge");
  const auto ac_md = core::autocomplete::complete_composer_input("/medi", store, &mod_room, {}, 8);
  PCHAT_EXPECT(!ac_md.items.empty() && ac_md.items.front().insert_text == "/media");

  pchat_ios_engine_init();
  const std::string qs = pchat_ios_quick_switch("agent");
  PCHAT_EXPECT(qs.find("Agent Workspace") != std::string::npos);
  PCHAT_EXPECT(pchat_ios_active_room_index() == 1u);
  const std::string ms = pchat_ios_media_summary();
  PCHAT_EXPECT(ms.find("Attachments:") != std::string::npos);
  PCHAT_EXPECT(ms.find("Media cache:") != std::string::npos);

  return pchat::test::finish("m71_m72");
}
