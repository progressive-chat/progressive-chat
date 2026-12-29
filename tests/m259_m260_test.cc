// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 259 + Milestone 260 (138th Headless C++26 CTest Suite):
//   * M259: Live Interactive Matrix Timeline Wire Operations over REAL Loopback TCP
//           (send -> `m.replace` edit -> `m.annotation` reaction -> `m.in_reply_to` reply ->
//            `PUT /typing` -> `POST /read_markers` -> Room v10 & Room v11 `content.redacts`
//            redactions -> `/sync` ingestion + ephemeral typing/receipt state)
//   * M260: Live UnifiedPush/Sygnal `POST /pushers/set`, Matrix Spec 11.13 Push Rules +
//           `m.ignored_user_list` + MSC2313 Moderation Policy Enforcement & Native
//           UnifiedPush/APNs/WNS/D-Bus Notification Payload Dispatcher + Shared C ABI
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

export module pchat.test.m259_m260;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.core.notifications;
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
  // 1. M259: Real Loopback TCP Interactive Timeline Operations (Edit, React, Reply, Typing, Read Markers, Redact, Pushers).
  std::uint16_t port = 0;
  sock_t ls = bind_loopback(port);
  PCHAT_EXPECT(ls != kBadSock && port > 0u);

  bool saw_edit = false;
  bool saw_react = false;
  bool saw_reply = false;
  bool saw_typing = false;
  bool saw_markers = false;
  bool saw_redact = false;
  bool saw_pusher = false;

  std::thread srv([&]() {
    for (int i = 0; i < 9; ++i) {
      sock_t c = ::accept(ls, nullptr, nullptr);
      if (c == kBadSock) break;
      const std::string req = read_http_req(c);
      if (req.find("/send/m.room.message/t_orig") != std::string::npos) {
        write_json(c, R"({"event_id":"$ev_orig"})");
      } else if (req.find("/send/m.room.message/t_edit") != std::string::npos) {
        saw_edit = (req.find("\"rel_type\":\"m.replace\"") != std::string::npos &&
                    req.find("Updated SOTA text") != std::string::npos);
        write_json(c, R"({"event_id":"$ev_edit"})");
      } else if (req.find("/send/m.reaction/t_rx") != std::string::npos) {
        saw_react = (req.find("\"rel_type\":\"m.annotation\"") != std::string::npos);
        write_json(c, R"({"event_id":"$ev_rx"})");
      } else if (req.find("/send/m.room.message/t_rep") != std::string::npos) {
        saw_reply = (req.find("\"m.in_reply_to\"") != std::string::npos);
        write_json(c, R"({"event_id":"$ev_rep"})");
      } else if (req.find("/typing/") != std::string::npos) {
        saw_typing = (req.find("\"typing\":true") != std::string::npos);
        write_json(c, "{}");
      } else if (req.find("/read_markers") != std::string::npos) {
        saw_markers = (req.find("\"m.fully_read\":\"$ev_rep\"") != std::string::npos);
        write_json(c, "{}");
      } else if (req.find("/redact/") != std::string::npos) {
        saw_redact = (req.find("cleanup") != std::string::npos);
        write_json(c, R"({"event_id":"$ev_red"})");
      } else if (req.starts_with("POST /_matrix/client/v3/pushers/set")) {
        saw_pusher = (req.find("https://up.progressive.chat/_matrix/push/v1/notify") != std::string::npos);
        write_json(c, "{}");
      } else if (req.starts_with("GET /_matrix/client/v3/sync")) {
        const std::string sj =
            R"({"next_batch":"s_259","account_data":{"events":[{"type":"m.ignored_user_list","content":{"ignored_users":{"@troll:bad.example":{}}}},{"type":"m.direct","content":{"@bob:loop":["!int:loop"]}}]},"rooms":{"join":{"!int:loop":{"unread_notifications":{"notification_count":4,"highlight_count":1},"state":{"events":[{"type":"m.room.name","state_key":"","content":{"name":"Interactive Matrix Room"}},{"type":"m.policy.rule.user","state_key":"rule_spam","content":{"entity":"@spammer*:evil.org","recommendation":"m.ban","reason":"Spam bot"}}]},"timeline":{"events":[{"event_id":"$ev_orig","type":"m.room.message","sender":"@alice:loop","origin_server_ts":1000,"content":{"msgtype":"m.text","body":"Initial draft"}},{"event_id":"$ev_v10","type":"m.room.message","sender":"@alice:loop","origin_server_ts":1100,"content":{"msgtype":"m.text","body":"Remove v10"}},{"event_id":"$ev_v11","type":"m.room.message","sender":"@alice:loop","origin_server_ts":1200,"content":{"msgtype":"m.text","body":"Remove v11"}},{"event_id":"$ev_edit","type":"m.room.message","sender":"@alice:loop","origin_server_ts":1300,"content":{"msgtype":"m.text","body":"* Updated SOTA text","m.new_content":{"msgtype":"m.text","body":"Updated SOTA text"},"m.relates_to":{"rel_type":"m.replace","event_id":"$ev_orig"}}},{"event_id":"$ev_rx","type":"m.reaction","sender":"@bob:loop","origin_server_ts":1400,"content":{"m.relates_to":{"rel_type":"m.annotation","event_id":"$ev_orig","key":"+1"}}},{"event_id":"$ev_red_v10","type":"m.room.redaction","sender":"@alice:loop","redacts":"$ev_v10","origin_server_ts":1500,"content":{"reason":"v10"}},{"event_id":"$ev_red_v11","type":"m.room.redaction","sender":"@alice:loop","origin_server_ts":1600,"content":{"redacts":"$ev_v11","reason":"v11"}}]},"ephemeral":{"events":[{"type":"m.typing","content":{"user_ids":["@bob:loop","@alice:loop"]}},{"type":"m.receipt","content":{"$ev_orig":{"m.read":{"@alice:loop":{"ts":1700}}}}}]}}}}})";
        write_json(c, sj);
      } else {
        write_json(c, "{}");
      }
      close_sock(c);
    }
    close_sock(ls);
  });

  const std::string hs = "http://127.0.0.1:" + std::to_string(port);
  PCHAT_EXPECT(net::perform_http(proto::matrix::build_send_message_request(
                                     hs, "tok", "!int:loop", "t_orig", "Initial draft"))
                   .ok());
  PCHAT_EXPECT(net::perform_http(proto::matrix::build_edit_message_request(
                                     hs, "tok", "!int:loop", "t_edit", "$ev_orig", "Updated SOTA text"))
                   .ok());
  PCHAT_EXPECT(net::perform_http(proto::matrix::build_reaction_request(
                                     hs, "tok", "!int:loop", "t_rx", "$ev_orig", "+1"))
                   .ok());
  PCHAT_EXPECT(net::perform_http(proto::matrix::build_reply_message_request(
                                     hs, "tok", "!int:loop", "t_rep", "$ev_orig", "Replying!", "@alice:loop",
                                     "Updated SOTA text"))
                   .ok());
  PCHAT_EXPECT(net::perform_http(proto::matrix::build_typing_request(
                                     hs, "tok", "!int:loop", "@alice:loop", true, 15000))
                   .ok());
  PCHAT_EXPECT(net::perform_http(proto::matrix::build_read_markers_request(
                                     hs, "tok", "!int:loop", "$ev_rep", "$ev_rep"))
                   .ok());
  PCHAT_EXPECT(net::perform_http(proto::matrix::build_redact_request(
                                     hs, "tok", "!int:loop", "$ev_v11", "t_red", "cleanup"))
                   .ok());

  proto::matrix::matrix_pusher_info up_pusher;
  up_pusher.app_id = "chat.progressive.unifiedpush";
  up_pusher.pushkey = "https://up.progressive.chat/endpoint/xyz";
  up_pusher.kind = "http";
  up_pusher.url = "https://up.progressive.chat/_matrix/push/v1/notify";
  PCHAT_EXPECT(net::perform_http(proto::matrix::build_toggle_pusher_request(hs, "tok", up_pusher, true))
                   .ok());

  core::chat_store chat;
  const auto sync_http =
      net::perform_http(proto::matrix::build_sync_request(hs, "tok", "", 3000));
  PCHAT_EXPECT(sync_http.ok());
  const auto sout = proto::matrix::ingest_sync_response(
      chat, core::account_id{"matrix"}, "@alice:loop", sync_http.body);
  srv.join();

  PCHAT_EXPECT(saw_edit && saw_react && saw_reply && saw_typing && saw_markers && saw_redact &&
               saw_pusher);
  PCHAT_EXPECT(sout.ok && sout.next_batch == "s_259");

  // Verify live mutated timeline: edit history, +1 reaction, Room v10 & v11 redactions, ephemeral typing & receipt!
  const auto *rm = chat.find_room("!int:loop");
  PCHAT_EXPECT(rm != nullptr && rm->name == "Interactive Matrix Room");
  PCHAT_EXPECT(rm->typing_users.size() == 1u && rm->typing_users[0] == "@bob:loop");
  PCHAT_EXPECT(rm->unread_count == 0u && rm->highlight_count == 0u);  // Cleared by self m.read receipt!
  PCHAT_EXPECT(chat.is_ignored("@troll:bad.example"));
  PCHAT_EXPECT(proto::matrix::match_policy_rule(chat, "user", "@spammer99:evil.org") != nullptr);

  const auto *tl = chat.timeline_of("!int:loop");
  PCHAT_EXPECT(tl != nullptr && tl->size() == 3u);
  PCHAT_EXPECT((*tl)[0].id.value == "$ev_orig" && (*tl)[0].body == "Updated SOTA text" &&
               (*tl)[0].edit_history.size() == 1u && (*tl)[0].reactions.size() == 1u &&
               (*tl)[0].reactions[0].key == "+1");
  PCHAT_EXPECT((*tl)[1].id.value == "$ev_v10" && (*tl)[1].kind == core::message_kind::redacted);
  PCHAT_EXPECT((*tl)[2].id.value == "$ev_v11" && (*tl)[2].kind == core::message_kind::redacted);

  // 2. M260: Push Rules + Ignored User + MSC2313 Policy Notification Dispatcher (UnifiedPush, APNs, WNS, D-Bus).
  {
    runtime::runtime_state rt;
    rt.notifications.set_self("@alice:loop", "Alice");
    rt.notifications.add_keyword("urgent");

    // Ignored user MUST be suppressed!
    core::timeline_event ev_ign;
    ev_ign.id = core::event_id{"$ign1"};
    ev_ign.room = rm->id;
    ev_ign.sender = core::user_id{"@troll:bad.example"};
    ev_ign.body = "Hey Alice urgent!";
    const auto d_ign = rt.push_dispatcher.evaluate_and_format(chat, rt.notifications, *rm, ev_ign);
    PCHAT_EXPECT(!d_ign.dispatched && d_ign.suppressed_reason == "ignored_user");

    // MSC2313 moderation policy matched spammer MUST be suppressed!
    core::timeline_event ev_pol;
    ev_pol.id = core::event_id{"$pol1"};
    ev_pol.room = rm->id;
    ev_pol.sender = core::user_id{"@spammer42:evil.org"};
    ev_pol.body = "Free coins Alice!";
    const auto d_pol = rt.push_dispatcher.evaluate_and_format(chat, rt.notifications, *rm, ev_pol);
    PCHAT_EXPECT(!d_pol.dispatched && d_pol.suppressed_reason.starts_with("msc2313_policy_user:"));

    // Legitimate encrypted mention -> FOSS-first default dispatches UnifiedPush & D-Bus only;
    // proprietary APNs/WNS/FCM remain disabled until explicitly opted in.
    PCHAT_EXPECT(!rt.push_dispatcher.allow_nonfree_push());
    PCHAT_EXPECT(rt.push_dispatcher.primary_transport() == "unifiedpush");
    core::timeline_event ev_ok;
    ev_ok.id = core::event_id{"$ok1"};
    ev_ok.room = rm->id;
    ev_ok.sender = core::user_id{"@bob:loop"};
    ev_ok.sender_display_name = "Bob";
    ev_ok.body = "Hey Alice <urgent> deploy ready & tested!";
    ev_ok.encrypted = true;
    const auto d_ok = rt.push_dispatcher.evaluate_and_format(chat, rt.notifications, *rm, ev_ok);
    PCHAT_EXPECT(d_ok.dispatched && d_ok.highlight && !d_ok.nonfree_enabled);
    PCHAT_EXPECT(d_ok.unifiedpush_json.find("\"prio\":\"high\"") != std::string::npos);
    PCHAT_EXPECT(d_ok.unifiedpush_json.find("\"transport\":\"unifiedpush\"") != std::string::npos);
    PCHAT_EXPECT(d_ok.apns_json.empty() && d_ok.wns_toast_xml.empty() && d_ok.fcm_json.empty());
    PCHAT_EXPECT(d_ok.dbus_summary.starts_with("[CRITICAL] "));

    // Opt-in non-free mode produces privacy-preserving APNs, WNS XML, and optional FCM data-only payloads.
    rt.push_dispatcher.set_allow_nonfree_push(true);
    const auto d_opt = rt.push_dispatcher.evaluate_and_format(chat, rt.notifications, *rm, ev_ok);
    PCHAT_EXPECT(d_opt.dispatched && d_opt.nonfree_enabled);
    PCHAT_EXPECT(d_opt.apns_json.find("\"mutable-content\":1") != std::string::npos);
    PCHAT_EXPECT(d_opt.apns_json.find("Encrypted message") != std::string::npos);
    PCHAT_EXPECT(d_opt.wns_toast_xml.find("&lt;urgent&gt;") != std::string::npos &&
                 d_opt.wns_toast_xml.find("&amp;") != std::string::npos);
    PCHAT_EXPECT(d_opt.fcm_json.find("\"event_id\":\"$ok1\"") != std::string::npos);
    rt.push_dispatcher.set_allow_nonfree_push(false);

    runtime::live_worker worker;
    wm::workspace_manager wmm;
    const auto cmd = runtime::handle_slash_command("/push-dispatch", rm->id, chat, rt, worker, &wmm);
    PCHAT_EXPECT(cmd.handled && cmd.message.find("\"dispatched_total\":2") != std::string::npos);
    PCHAT_EXPECT(cmd.message.find("\"foss_first\":true") != std::string::npos);
    PCHAT_EXPECT(cmd.message.find("\"primary_transport\":\"unifiedpush\"") != std::string::npos);
    PCHAT_EXPECT(cmd.message.find("\"allow_nonfree_push\":false") != std::string::npos);
    PCHAT_EXPECT(cmd.message.find("\"suppressed_ignored\":1") != std::string::npos);
    PCHAT_EXPECT(cmd.message.find("\"suppressed_policy\":1") != std::string::npos);

    // /pushers FOSS policy: non-free FCM blocked by default, UnifiedPush registration first-class.
    const auto blk_fcm =
        runtime::handle_slash_command("/pushers provider fcm", rm->id, chat, rt, worker, &wmm);
    PCHAT_EXPECT(blk_fcm.handled && rt.push_engine.push_provider() == "unifiedpush");
    const auto up_reg = runtime::handle_slash_command(
        "/pushers unifiedpush https://ntfy.example/up pk_foss ntfy", rm->id, chat, rt, worker, &wmm);
    PCHAT_EXPECT(up_reg.handled && rt.push_engine.unifiedpush_registered() &&
                 rt.push_engine.unifiedpush_endpoint() == "https://ntfy.example/up");
    const auto up_req = proto::matrix::build_unifiedpush_set_pusher_request(
        hs, "tok", "https://ntfy.example/up", "pk_foss", "de");
    PCHAT_EXPECT(up_req.body.find("\"app_id\":\"chat.progressive.unifiedpush\"") != std::string::npos &&
                 up_req.body.find("\"format\":\"event_id_only\"") != std::string::npos &&
                 up_req.body.find("\"lang\":\"de\"") != std::string::npos);
    const auto en_nf =
        runtime::handle_slash_command("/pushers nonfree on", rm->id, chat, rt, worker, &wmm);
    PCHAT_EXPECT(en_nf.handled && rt.push_engine.allow_nonfree_push());
    const auto ok_fcm =
        runtime::handle_slash_command("/pushers provider fcm", rm->id, chat, rt, worker, &wmm);
    PCHAT_EXPECT(ok_fcm.handled && rt.push_engine.push_provider() == "fcm");
    const auto dis_nf =
        runtime::handle_slash_command("/pushers nonfree off", rm->id, chat, rt, worker, &wmm);
    PCHAT_EXPECT(dis_nf.handled && !rt.push_engine.allow_nonfree_push() &&
                 rt.push_engine.push_provider() == "unifiedpush");

    pchat_ios_engine_init();
    const std::string pj = pchat_ios_push_rules_json();
    PCHAT_EXPECT(pj.find("\"evaluated_total\":") != std::string::npos);
    PCHAT_EXPECT(pj.find("\"foss_first\":true") != std::string::npos);
  }

  return pchat::test::finish("m259_m260");
}
