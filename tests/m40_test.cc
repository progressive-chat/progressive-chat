// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 40 test suite:
//   * Live Matrix HTTP loopback for m.reaction (/react), m.replace (/edit),
//     m.room.redaction (/redact), MSC3381 poll.start (/poll) & poll.response (/vote),
//     and profile/room avatars (/avatar)
//   * Matrix /sync & MSC4186 Sliding Sync ingestion of m.room.avatar, m.replace edits
//     with edit_history, MSC3381 poll.start / poll.response / poll.end tallies
//   * Matrix Spec 11.13 Push Rules & Mention Notification Engine (override DND,
//     @room, MSC3952 intentional mentions, displayname, keywords, per-room mute &
//     mentions-only, muted vs VIP senders, 1:1 DM underride, JSON persistence, /notify)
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
#include "tests.h"

export module pchat.test.m40;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.core.notifications;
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

class mock_matrix_m40_server {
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

  ~mock_matrix_m40_server() { stop(); }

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
              std::string val =
                  hdrs.substr(cl + 15, eol == std::string::npos ? std::string::npos : eol - cl - 15);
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

        const std::string resp_body =
            R"({"event_id":"$srv-ev-)" + std::to_string(i + 1) + R"("})";
        const std::string http_resp =
            "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
            std::to_string(resp_body.size()) + "\r\nConnection: close\r\n\r\n" + resp_body;
        (void)::send(c, http_resp.data(), static_cast<int>(http_resp.size()), 0);
      }
      close_native(c);
    }
  }
};

void test_live_matrix_reactions_edits_redactions_polls_and_avatars() {
  mock_matrix_m40_server srv;
  PCHAT_EXPECT(srv.start(7u));

  core::chat_store store;
  const core::room_id rid{"!hq:progressive.chat"};
  core::room_summary rs;
  rs.id = rid;
  rs.protocol = core::protocol_kind::matrix;
  rs.name = "HQ";
  store.rooms.push_back(rs);

  core::timeline_event orig;
  orig.id = core::event_id{"$orig1"};
  orig.room = rid;
  orig.sender = core::user_id{"@anton:progressive.chat"};
  orig.sender_display_name = "Anton";
  orig.body = "Original draft";
  orig.outgoing = true;
  store.append_event(orig);

  runtime::runtime_state rt;
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};
  rt.matrix.access_token = "syt_m40_tok";
  runtime::live_worker worker;

  PCHAT_EXPECT(runtime::handle_slash_command("/react $orig1 +1", rid, store, rt, worker).handled);
  PCHAT_EXPECT(runtime::handle_slash_command("/edit $orig1 Updated body v2", rid, store, rt, worker).handled);
  PCHAT_EXPECT(runtime::handle_slash_command("/redact $orig1 typo cleanup", rid, store, rt, worker).handled);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/poll Best language? | C++26 | Pure C++26", rid, store, rt, worker)
                   .handled);
  PCHAT_EXPECT(runtime::handle_slash_command("/vote $poll-1 a1", rid, store, rt, worker).handled);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/avatar mxc://progressive.chat/profile40", rid, store, rt, worker)
                   .handled);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/avatar mxc://progressive.chat/room40 room", rid, store, rt, worker)
                   .handled);

  std::vector<runtime::ev_notice> notices;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (notices.size() < 7u && std::chrono::steady_clock::now() < deadline) {
    for (auto &ev : worker.drain_events()) {
      if (const auto *n = std::get_if<runtime::ev_notice>(&ev))
        notices.push_back(*n);
    }
    if (notices.size() < 7u)
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  srv.stop();

  PCHAT_EXPECT(notices.size() == 7u);
  for (const auto &n : notices)
    PCHAT_EXPECT(!n.is_error);

  // Verify local state updated cleanly alongside live HTTP sends.
  const auto *room_after = store.find_room(rid.value);
  PCHAT_EXPECT(room_after != nullptr && room_after->avatar_mxc == "mxc://progressive.chat/room40");
  const auto *tl = store.timeline_of(rid.value);
  PCHAT_EXPECT(tl != nullptr && tl->size() == 2u);
  PCHAT_EXPECT((*tl)[0].kind == core::message_kind::redacted);
  PCHAT_EXPECT((*tl)[0].edit_history.size() == 1u);
  PCHAT_EXPECT((*tl)[0].edit_history[0].body == "Original draft");
  PCHAT_EXPECT((*tl)[1].kind == core::message_kind::poll && (*tl)[1].poll.has_value());
  PCHAT_EXPECT((*tl)[1].poll->tally().at("a1") == 1u);

  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 7u);
  PCHAT_EXPECT(reqs[0].method == "PUT" && reqs[0].path.find("/send/m.reaction/") != std::string::npos);
  PCHAT_EXPECT(reqs[0].body.find("\"rel_type\":\"m.annotation\"") != std::string::npos);
  PCHAT_EXPECT(reqs[1].method == "PUT" && reqs[1].path.find("/send/m.room.message/") != std::string::npos);
  PCHAT_EXPECT(reqs[1].body.find("\"rel_type\":\"m.replace\"") != std::string::npos);
  PCHAT_EXPECT(reqs[1].body.find("Updated body v2") != std::string::npos);
  PCHAT_EXPECT(reqs[2].method == "PUT" && reqs[2].path.find("/redact/") != std::string::npos);
  PCHAT_EXPECT(reqs[2].body.find("typo cleanup") != std::string::npos);
  PCHAT_EXPECT(reqs[3].method == "PUT" &&
               reqs[3].path.find("/send/org.matrix.msc3381.poll.start/") != std::string::npos);
  PCHAT_EXPECT(reqs[3].body.find("Best language?") != std::string::npos);
  PCHAT_EXPECT(reqs[4].method == "PUT" &&
               reqs[4].path.find("/send/org.matrix.msc3381.poll.response/") != std::string::npos);
  PCHAT_EXPECT(reqs[4].body.find("\"rel_type\":\"m.reference\"") != std::string::npos);
  PCHAT_EXPECT(reqs[5].method == "PUT" && reqs[5].path.find("/avatar_url") != std::string::npos);
  PCHAT_EXPECT(reqs[5].body.find("mxc://progressive.chat/profile40") != std::string::npos);
  PCHAT_EXPECT(reqs[6].method == "PUT" &&
               reqs[6].path.find("/state/m.room.avatar") != std::string::npos);
  PCHAT_EXPECT(reqs[6].body.find("mxc://progressive.chat/room40") != std::string::npos);
}

void test_sync_edits_polls_and_room_avatars() {
  core::chat_store store;
  const std::string sync_json = R"({
    "next_batch": "s_m40_1",
    "rooms": {
      "join": {
        "!pollroom:progressive.chat": {
          "state": {
            "events": [
              {"type": "m.room.name", "content": {"name": "Poll Room"}},
              {"type": "m.room.avatar", "content": {"url": "mxc://progressive.chat/av1"}}
            ]
          },
          "timeline": {
            "events": [
              {"type": "m.room.message", "event_id": "$m1", "sender": "@alice:progressive.chat", "origin_server_ts": 1000, "content": {"msgtype": "m.text", "body": "Helo world"}},
              {"type": "m.room.message", "event_id": "$m1_edit", "sender": "@alice:progressive.chat", "origin_server_ts": 1005, "content": {"msgtype": "m.text", "body": "* Hello world!", "m.new_content": {"msgtype": "m.text", "body": "Hello world!"}, "m.relates_to": {"rel_type": "m.replace", "event_id": "$m1"}}},
              {"type": "org.matrix.msc3381.poll.start", "event_id": "$p1", "sender": "@alice:progressive.chat", "origin_server_ts": 1010, "content": {"org.matrix.msc3381.poll.start": {"kind": "org.matrix.msc3381.poll.disclosed", "max_selections": 1, "question": {"org.matrix.msc1767.text": "Deploy tonight?"}, "answers": [{"id": "yes", "org.matrix.msc1767.text": "Yes"}, {"id": "no", "org.matrix.msc1767.text": "No"}]}}},
              {"type": "org.matrix.msc3381.poll.response", "event_id": "$v1", "sender": "@bob:progressive.chat", "origin_server_ts": 1015, "content": {"m.relates_to": {"rel_type": "m.reference", "event_id": "$p1"}, "org.matrix.msc3381.poll.response": {"answers": ["yes"]}}},
              {"type": "org.matrix.msc3381.poll.response", "event_id": "$v2", "sender": "@alice:progressive.chat", "origin_server_ts": 1020, "content": {"m.relates_to": {"rel_type": "m.reference", "event_id": "$p1"}, "org.matrix.msc3381.poll.response": {"answers": ["yes"]}}},
              {"type": "org.matrix.msc3381.poll.end", "event_id": "$pe1", "sender": "@alice:progressive.chat", "origin_server_ts": 1030, "content": {"m.relates_to": {"rel_type": "m.reference", "event_id": "$p1"}}}
            ]
          }
        }
      }
    }
  })";

  const auto out = proto::matrix::ingest_sync_response(
      store, core::account_id{"m40"}, "@anton:progressive.chat", sync_json);
  PCHAT_EXPECT(out.ok);
  const auto *room = store.find_room("!pollroom:progressive.chat");
  PCHAT_EXPECT(room != nullptr);
  PCHAT_EXPECT(room->avatar_mxc == "mxc://progressive.chat/av1");

  const auto *tl = store.timeline_of("!pollroom:progressive.chat");
  PCHAT_EXPECT(tl != nullptr && tl->size() == 2u);
  // First event edited cleanly in-place with edit_history preserved
  PCHAT_EXPECT((*tl)[0].id.value == "$m1");
  PCHAT_EXPECT((*tl)[0].body == "Hello world!");
  PCHAT_EXPECT((*tl)[0].edit_history.size() == 1u);
  PCHAT_EXPECT((*tl)[0].edit_history[0].body == "Helo world");
  // Second event is the MSC3381 poll with 2 votes on "yes" and closed=true
  PCHAT_EXPECT((*tl)[1].kind == core::message_kind::poll && (*tl)[1].poll.has_value());
  PCHAT_EXPECT((*tl)[1].poll->closed);
  PCHAT_EXPECT((*tl)[1].poll->tally().at("yes") == 2u);
  PCHAT_EXPECT((*tl)[1].poll->tally().at("no") == 0u);
  PCHAT_EXPECT((*tl)[1].body.find("[Poll Closed]") != std::string::npos);
}

void test_matrix_spec_push_rules_and_notifications_engine() {
  core::notifications::push_rules_engine eng;
  eng.set_self("@anton:progressive.chat", "Anton");
  eng.add_keyword("release");
  eng.mute_sender("@spammer:evil.org");
  eng.set_vip_sender("@boss:progressive.chat");

  core::room_summary group_room;
  group_room.id = core::room_id{"!group:progressive.chat"};
  group_room.kind = core::room_kind::group;
  group_room.member_count = 10;
  group_room.notifications = core::notification_level::mentions_only;

  core::room_summary dm_room;
  dm_room.id = core::room_id{"!dm:progressive.chat"};
  dm_room.kind = core::room_kind::direct;
  dm_room.member_count = 2;

  core::timeline_event ev;
  ev.id = core::event_id{"$e1"};
  ev.room = group_room.id;
  ev.sender = core::user_id{"@bob:progressive.chat"};
  ev.sender_display_name = "Bob";
  ev.body = "Regular chatter in mentions-only room";

  // 1. Mentions-only room suppresses normal message
  auto d1 = eng.evaluate(group_room, ev);
  PCHAT_EXPECT(!d1.notify && d1.matched_rule == ".m.rule.room.mentions_only");

  // 2. Keyword match triggers content-tier highlight even in mentions-only room
  ev.id = core::event_id{"$e2"};
  ev.body = "The C++26 release is ready!";
  auto d2 = eng.ingest_event(group_room, ev);
  PCHAT_EXPECT(d2.notify && d2.highlight && d2.play_sound);
  PCHAT_EXPECT(d2.matched_rule == ".m.rule.keyword.release");
  PCHAT_EXPECT(eng.unread_alerts() == 1u);

  // 3. MSC3952 intentional user mention
  ev.id = core::event_id{"$e3"};
  ev.body = "Please review PR #42";
  ev.intentional_mentions = {core::user_id{"@anton:progressive.chat"}};
  auto d3 = eng.ingest_event(group_room, ev);
  PCHAT_EXPECT(d3.notify && d3.highlight && d3.matched_rule == ".m.rule.is_user_mention");
  ev.intentional_mentions.clear();

  // 4. Displayname mention (case-insensitive word boundary)
  ev.id = core::event_id{"$e4"};
  ev.body = "Hey anton, check CI!";
  auto d4 = eng.evaluate(group_room, ev);
  PCHAT_EXPECT(d4.notify && d4.highlight && d4.matched_rule == ".m.rule.contains_display_name");

  // 5. @room mention
  ev.id = core::event_id{"$e5"};
  ev.body = "All hands now";
  ev.mentions_room = true;
  auto d5 = eng.evaluate(group_room, ev);
  PCHAT_EXPECT(d5.notify && d5.highlight && d5.matched_rule == ".m.rule.roomnotif");
  ev.mentions_room = false;

  // 6. Muted sender suppressed even on @room / DM
  ev.id = core::event_id{"$e6"};
  ev.sender = core::user_id{"@spammer:evil.org"};
  ev.mentions_room = true;
  auto d6 = eng.evaluate(dm_room, ev);
  PCHAT_EXPECT(!d6.notify && d6.matched_rule == ".m.rule.suppress_sender");
  ev.mentions_room = false;

  // 7. VIP sender highlights in normal room
  ev.id = core::event_id{"$e7"};
  ev.sender = core::user_id{"@boss:progressive.chat"};
  ev.body = "Quick sync?";
  group_room.notifications = core::notification_level::all_messages;
  auto d7 = eng.evaluate(group_room, ev);
  PCHAT_EXPECT(d7.notify && d7.highlight && d7.matched_rule == ".m.rule.sender.vip");

  // 8. 1:1 DM underride plays sound
  ev.id = core::event_id{"$e8"};
  ev.sender = core::user_id{"@bob:progressive.chat"};
  ev.body = "Hey there";
  auto d8 = eng.evaluate(dm_room, ev);
  PCHAT_EXPECT(d8.notify && !d8.highlight && d8.play_sound &&
               d8.matched_rule == ".m.rule.room_one_to_one");

  // 9. Per-room muted suppresses even @room & keywords
  eng.set_room_level(group_room.id.value, core::notification_level::muted);
  ev.mentions_room = true;
  auto d9 = eng.evaluate(group_room, ev);
  PCHAT_EXPECT(!d9.notify && d9.matched_rule == ".m.rule.room.muted");

  // 10. Global DND master override suppresses everything
  eng.set_dnd(true);
  auto d10 = eng.evaluate(dm_room, ev);
  PCHAT_EXPECT(!d10.notify && d10.matched_rule == ".m.rule.master");

  // 11. JSON roundtrip + /notify slash commands
  const std::string saved = eng.serialize_json();
  core::notifications::push_rules_engine restored;
  PCHAT_EXPECT(restored.restore_json(saved));
  PCHAT_EXPECT(restored.dnd());
  PCHAT_EXPECT(restored.keywords().size() == 1u && restored.keywords().front() == "release");

  core::chat_store store;
  store.rooms.push_back(group_room);
  runtime::runtime_state rt;
  runtime::live_worker worker;
  PCHAT_EXPECT(runtime::handle_slash_command("/notify dnd on", group_room.id, store, rt, worker).handled);
  PCHAT_EXPECT(rt.notifications.dnd());
  PCHAT_EXPECT(rt.status_banner.find("DND") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/notify keyword add urgent", group_room.id, store, rt, worker).handled);
  PCHAT_EXPECT(rt.notifications.keywords().size() == 1u);
  PCHAT_EXPECT(runtime::handle_slash_command("/notify room mute", group_room.id, store, rt, worker).handled);
  PCHAT_EXPECT(rt.notifications.room_level(group_room) == core::notification_level::muted);
}

}  // namespace

extern "C++" int main() {
  wsa_guard wsa;
  test_live_matrix_reactions_edits_redactions_polls_and_avatars();
  test_sync_edits_polls_and_room_avatars();
  test_matrix_spec_push_rules_and_notifications_engine();
  return 0;
}
