// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 10 + Milestone 11 test suite:
//   * Persistent net::stream_socket live loopback TCP roundtrip + live IRCv3
//     wire handshake via runtime::live_worker::execute_sync(cmd_irc_connect)
//   * MatrixRTC / Element Call (MSC3401 call.member build/parse/expiry,
//     MSC4143 rtc_foci well-known discovery, LiveKit /sfu/get JWT request/parse,
//     MSC3898 E2EE media frame key generation & forward-secret ratcheting,
//     rtc_call_session lifecycle & automatic key rotation on member eviction)
//   * Live /call slash command control plane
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

export module pchat.test.m10_m11;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.net.http;
import pchat.net.proxy;
import pchat.net.transport;
import pchat.proto.matrix.rtc;
import pchat.proto.irc.client;
import pchat.runtime.worker;

namespace {

#if defined(_WIN32)
using native_sock = SOCKET;
constexpr native_sock kInvalidSock = INVALID_SOCKET;
void close_native(native_sock s) { ::closesocket(s); }
#else
using native_sock = int;
constexpr native_sock kInvalidSock = -1;
void close_native(native_sock s) { ::close(s); }
#endif

struct loopback_server {
  native_sock listen_fd = kInvalidSock;
  std::uint16_t port = 0;

  bool bind_ephemeral() {
#if defined(_WIN32)
    WSADATA wsa{};
    (void)::WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    listen_fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd == kInvalidSock)
      return false;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(listen_fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0)
      return false;
    if (::listen(listen_fd, 4) != 0)
      return false;
    sockaddr_in bound{};
#if defined(_WIN32)
    int len = sizeof(bound);
#else
    socklen_t len = sizeof(bound);
#endif
    if (::getsockname(listen_fd, reinterpret_cast<sockaddr *>(&bound), &len) != 0)
      return false;
    port = ntohs(bound.sin_port);
    return port > 0;
  }

  ~loopback_server() {
    if (listen_fd != kInvalidSock)
      close_native(listen_fd);
  }
};

}  // namespace

extern "C++" int main() {
  using namespace pchat;

  // -------------------------------------------------------------------------
  // 1. Live loopback TCP stream_socket + cmd_irc_connect wire handshake
  // -------------------------------------------------------------------------
  {
    loopback_server srv;
    PCHAT_EXPECT(srv.bind_ephemeral());

    std::string server_received;
    std::thread peer([&] {
      native_sock c = ::accept(srv.listen_fd, nullptr, nullptr);
      if (c == kInvalidSock)
        return;
      char buf[1024];
      while (server_received.find("USER ") == std::string::npos && server_received.size() < 4096) {
        const int n = static_cast<int>(::recv(c, buf, sizeof(buf), 0));
        if (n <= 0)
          break;
        server_received.append(buf, static_cast<std::size_t>(n));
      }
      const std::string reply =
          "PING :loop1\r\n"
          ":loop.local CAP * LS :server-time message-tags\r\n"
          ":loop.local CAP * ACK :server-time message-tags\r\n"
          ":loop.local 001 tester :Welcome to Loopback IRCv3\r\n";
      (void)::send(c, reply.data(), static_cast<int>(reply.size()), 0);
      // Drain client PONG / CAP REQ / CAP END responses cleanly until client closes.
      while (::recv(c, buf, sizeof(buf), 0) > 0) {}
      close_native(c);
    });

    runtime::live_worker worker;
    proto::irc::irc_config icfg;
    icfg.server_host = "127.0.0.1";
    icfg.port = srv.port;
    icfg.use_tls = false;
    icfg.nick = "tester";
    icfg.sasl = proto::irc::sasl_mechanism::none;

    worker.execute_sync(runtime::cmd_irc_connect{core::room_id{"!prog:matrix"}, icfg, {}});
    peer.join();

    PCHAT_EXPECT(server_received.find("CAP LS 302") != std::string::npos);
    PCHAT_EXPECT(server_received.find("NICK tester") != std::string::npos);

    const auto events = worker.drain_events();
    PCHAT_EXPECT(events.size() == 1u);
    const auto *il = std::get_if<runtime::ev_irc_lines>(&events[0]);
    PCHAT_EXPECT(il != nullptr);
    PCHAT_EXPECT(il->error.empty());
    PCHAT_EXPECT(il->lines.size() >= 4u);
    PCHAT_EXPECT(il->lines[0] == "PING :loop1");
  }

  // -------------------------------------------------------------------------
  // 2. Direct stream_socket write/read roundtrip
  // -------------------------------------------------------------------------
  {
    loopback_server srv;
    PCHAT_EXPECT(srv.bind_ephemeral());
    std::thread echo([&] {
      native_sock c = ::accept(srv.listen_fd, nullptr, nullptr);
      if (c == kInvalidSock)
        return;
      char buf[128];
      const int n = static_cast<int>(::recv(c, buf, sizeof(buf), 0));
      if (n > 0)
        (void)::send(c, buf, n, 0);
      close_native(c);
    });

    net::stream_socket sock;
    PCHAT_EXPECT(sock.connect("127.0.0.1", srv.port, false, {}, 5'000));
    PCHAT_EXPECT(sock.is_open());
    PCHAT_EXPECT(!sock.is_tls());
    PCHAT_EXPECT(sock.write_text("HELLO_STREAM"));
    std::array<std::uint8_t, 64> rx{};
    const std::ptrdiff_t got = sock.read_some(rx);
    PCHAT_EXPECT(got == 12);
    PCHAT_EXPECT(std::string_view(reinterpret_cast<const char *>(rx.data()), 12) == "HELLO_STREAM");
    sock.close();
    PCHAT_EXPECT(!sock.is_open());
    echo.join();
  }

  // -------------------------------------------------------------------------
  // 3. MatrixRTC / Element Call (MSC3401, MSC4143, LiveKit SFU, MSC3898 E2EE)
  // -------------------------------------------------------------------------
  {
    using namespace proto::matrix::rtc;

    // MSC4143 .well-known rtc_foci discovery
    const std::string wk = R"({
      "m.homeserver": {"base_url": "https://progressive.chat"},
      "org.matrix.msc4143.rtc_foci": [
        {"type": "livekit", "livekit_service_url": "https://lk-jwt.progressive.chat", "livekit_alias": "!prog:matrix"}
      ]
    })";
    const auto foci = parse_well_known_rtc_foci(wk);
    PCHAT_EXPECT(foci.size() == 1u);
    PCHAT_EXPECT(foci[0].type == "livekit");
    PCHAT_EXPECT(foci[0].livekit_service_url == "https://lk-jwt.progressive.chat");

    // MSC3401 m.call.member state build + parse + expiry eviction
    call_membership cm;
    cm.user_id = "@anton:progressive.chat";
    cm.device_id = "IPAD_PRO";
    cm.call_id = "call-1";
    cm.created_ts = 1000;
    cm.expires_ts = 5000;
    cm.foci_preferred = foci;

    const std::string state_content = build_call_member_state_json(cm);
    const std::string full_event =
        R"({"type":"org.matrix.msc3401.call.member","sender":"@anton:progressive.chat","content":)" +
        state_content + "}";
    const auto ev_json = core::json::parse(full_event);
    PCHAT_EXPECT(ev_json.has_value());

    const auto active = parse_call_member_event(*ev_json, 3000);
    PCHAT_EXPECT(active.size() == 1u);
    PCHAT_EXPECT(active[0].device_id == "IPAD_PRO");
    PCHAT_EXPECT(active[0].foci_preferred.size() == 1u);

    const auto expired = parse_call_member_event(*ev_json, 6000);
    PCHAT_EXPECT(expired.empty());

    // LiveKit SFU /sfu/get request & response
    const auto sfu_req = build_sfu_token_request(
        "https://lk-jwt.progressive.chat/", "!prog:matrix", "IPAD_PRO", "oid-tok",
        "progressive.chat");
    PCHAT_EXPECT(sfu_req.url == "https://lk-jwt.progressive.chat/sfu/get");
    PCHAT_EXPECT(sfu_req.body.find("\"slot_id\":\"m.call#ROOM\"") != std::string::npos);

    const auto creds = parse_sfu_token_response(
        R"({"url":"wss://lk.progressive.chat","jwt":"eyJhbGciOiJIUzI1NiJ9.payload.sig"})");
    PCHAT_EXPECT(creds.valid);
    PCHAT_EXPECT(creds.websocket_url == "wss://lk.progressive.chat");

    // MSC3898 E2EE media key generation & ratcheting
    const auto k0 = generate_media_key(0, 1000);
    const auto k1 = ratchet_media_key(k0, 2000);
    PCHAT_EXPECT(k0.index == 0u);
    PCHAT_EXPECT(k1.index == 1u);
    PCHAT_EXPECT(k0.key != k1.key);
    const std::string keys_json = build_encryption_keys_json("call-1", "IPAD_PRO", k1);
    PCHAT_EXPECT(keys_json.find("\"call_id\":\"call-1\"") != std::string::npos);
    PCHAT_EXPECT(keys_json.find(k1.key_b64()) != std::string::npos);

    // rtc_call_session lifecycle + automatic E2EE key rotation when peer expires
    rtc_call_session sess;
    sess.begin_join(core::room_id{"!prog:matrix"}, "@anton:progressive.chat", "IPAD_PRO", 1000);
    PCHAT_EXPECT(sess.phase() == call_phase::discovering_focus);
    sess.set_discovered_focus(foci[0]);
    PCHAT_EXPECT(sess.phase() == call_phase::requesting_sfu_token);
    sess.mark_connected(creds, 1000);
    PCHAT_EXPECT(sess.phase() == call_phase::connected);
    PCHAT_EXPECT(sess.participants().size() == 1u);

    call_membership peer_m;
    peer_m.user_id = "@bob:progressive.chat";
    peer_m.device_id = "BOB_ANDROID";
    peer_m.created_ts = 1000;
    peer_m.expires_ts = 2500;
    sess.upsert_participant(peer_m);
    PCHAT_EXPECT(sess.participants().size() == 2u);
    PCHAT_EXPECT(sess.media_key().index == 0u);

    sess.evict_expired(3000);
    PCHAT_EXPECT(sess.participants().size() == 1u);
    PCHAT_EXPECT(sess.media_key().index == 1u);  // Forward-secret ratchet triggered!

    sess.toggle_mute();
    sess.toggle_video();
    sess.toggle_screen_share();
    PCHAT_EXPECT(sess.muted());
    PCHAT_EXPECT(sess.video_enabled());
    PCHAT_EXPECT(sess.screen_sharing());
    sess.leave();
    PCHAT_EXPECT(sess.phase() == call_phase::ended);
  }

  // -------------------------------------------------------------------------
  // 4. Live /call slash command control plane
  // -------------------------------------------------------------------------
  {
    core::chat_store chat;
    runtime::runtime_state rt;
    runtime::live_worker worker;
    const core::room_id room{"!prog:matrix"};

    const auto j = runtime::handle_slash_command("/call join !prog:matrix", room, chat, rt, worker);
    PCHAT_EXPECT(j.handled);
    PCHAT_EXPECT(j.message.find("Connected") != std::string::npos);
    PCHAT_EXPECT(rt.rtc_call.phase() == proto::matrix::rtc::call_phase::connected);

    const auto m = runtime::handle_slash_command("/call mute", room, chat, rt, worker);
    PCHAT_EXPECT(m.handled);
    PCHAT_EXPECT(m.message.find("MUTED") != std::string::npos);

    const auto v = runtime::handle_slash_command("/call video", room, chat, rt, worker);
    PCHAT_EXPECT(v.handled);
    PCHAT_EXPECT(v.message.find("ON") != std::string::npos);

    const auto rot = runtime::handle_slash_command("/call rotate", room, chat, rt, worker);
    PCHAT_EXPECT(rot.handled);
    PCHAT_EXPECT(rot.message.find("#1") != std::string::npos);

    const auto lv = runtime::handle_slash_command("/call leave", room, chat, rt, worker);
    PCHAT_EXPECT(lv.handled);
    PCHAT_EXPECT(rt.rtc_call.phase() == proto::matrix::rtc::call_phase::ended);
  }

  return pchat::test::finish("pchat-m10-m11");
}
