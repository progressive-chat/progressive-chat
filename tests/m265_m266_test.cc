// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 265 + Milestone 266 (141st Headless C++26 CTest Suite):
//   * M265: Live MatrixRTC Call Session Engine (`matrix_rtc_call_engine`: MSC4143
//           `m.call.member` join/leave HTTP state events over REAL Loopback TCP,
//           participant sync reconciliation with automatic forward-secret RFC 9605
//           SFrame epoch ratcheting on member leave, and live RFC 6455 LiveKit
//           WebSocket signaling over REAL Loopback TCP)
//   * M266: Real Loopback UDP (`SOCK_DGRAM`) RFC 3550 RTP + RFC 9605 SFrame AEAD
//           Media Plane (Opus + AV1 frames, replay rejection, 1-bit UDP tamper
//           rejection, post-leave forward secrecy) + `/rtc-call` & Shared C ABI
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

export module pchat.test.m265_m266;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.crypto.curve25519;
import pchat.net.http;
import pchat.net.ws;
import pchat.net.transport;
import pchat.proto.matrix.client;
import pchat.proto.matrix.rtc;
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

sock_t bind_tcp_loopback(std::uint16_t &port) {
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

sock_t bind_udp_loopback(std::uint16_t &port) {
#if defined(_WIN32)
  WSADATA wd{};
  (void)::WSAStartup(MAKEWORD(2, 2), &wd);
#endif
  sock_t s = ::socket(AF_INET, SOCK_DGRAM, 0);
  if (s == kBadSock) return kBadSock;
  set_sock_timeout(s, 5000);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  a.sin_port = 0;
  if (::bind(s, reinterpret_cast<sockaddr *>(&a), sizeof(a)) != 0) {
    close_sock(s);
    return kBadSock;
  }
  socklen_t len = sizeof(a);
  if (::getsockname(s, reinterpret_cast<sockaddr *>(&a), &len) != 0) {
    close_sock(s);
    return kBadSock;
  }
  port = ntohs(a.sin_port);
  return s;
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

void write_all(sock_t c, std::string_view data) {
  std::size_t off = 0;
  while (off < data.size()) {
    const auto n = ::send(c, data.data() + off, static_cast<int>(data.size() - off), 0);
    if (n <= 0) break;
    off += static_cast<std::size_t>(n);
  }
}

void write_json(sock_t c, std::string_view body) {
  const std::string resp =
      "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
      std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + std::string(body);
  write_all(c, resp);
}

}  // namespace

extern "C++" int main() {
  // 1. M265A: Real Loopback TCP MatrixRTC `m.call.member` Join/Sync/Leave + Auto SFrame Epoch Ratchet.
  std::uint16_t http_port = 0;
  sock_t http_ls = bind_tcp_loopback(http_port);
  PCHAT_EXPECT(http_ls != kBadSock && http_port > 0u);

  bool saw_join = false;
  bool saw_leave = false;
  int sync_n = 0;
  std::thread http_srv([&]() {
    for (int i = 0; i < 4; ++i) {
      sock_t c = ::accept(http_ls, nullptr, nullptr);
      if (c == kBadSock) break;
      const std::string req = read_http_req(c);
      if (req.find("/state/org.matrix.msc3401.call.member/") != std::string::npos) {
        if (req.find("\"memberships\":[]") != std::string::npos)
          saw_leave = true;
        else
          saw_join = true;
        write_json(c, R"({"event_id":"$rtc_st"})");
      } else if (req.starts_with("GET /_matrix/client/v3/sync")) {
        ++sync_n;
        if (sync_n == 1) {
          // 3 participants active: Alice, Bob, Eve!
          write_json(
              c,
              R"({"next_batch":"s_rtc_1","rooms":{"join":{"!call:loop":{"state":{"events":[{"type":"org.matrix.msc3401.call.member","state_key":"_@alice:loop_ADEV","sender":"@alice:loop","content":{"memberships":[{"application":"m.call","call_id":"c265","device_id":"ADEV","scope":"m.room","expires":9999999999999}]}},{"type":"org.matrix.msc3401.call.member","state_key":"_@bob:loop_BDEV","sender":"@bob:loop","content":{"memberships":[{"application":"m.call","call_id":"c265","device_id":"BDEV","scope":"m.room","expires":9999999999999}]}},{"type":"org.matrix.msc3401.call.member","state_key":"_@eve:loop_EDEV","sender":"@eve:loop","content":{"memberships":[{"application":"m.call","call_id":"c265","device_id":"EDEV","scope":"m.room","expires":9999999999999}]}}]}}}}})");
        } else {
          // Eve left the call -> memberships: []!
          write_json(
              c,
              R"({"next_batch":"s_rtc_2","rooms":{"join":{"!call:loop":{"state":{"events":[{"type":"org.matrix.msc3401.call.member","state_key":"_@alice:loop_ADEV","sender":"@alice:loop","content":{"memberships":[{"application":"m.call","call_id":"c265","device_id":"ADEV","scope":"m.room","expires":9999999999999}]}},{"type":"org.matrix.msc3401.call.member","state_key":"_@bob:loop_BDEV","sender":"@bob:loop","content":{"memberships":[{"application":"m.call","call_id":"c265","device_id":"BDEV","scope":"m.room","expires":9999999999999}]}},{"type":"org.matrix.msc3401.call.member","state_key":"_@eve:loop_EDEV","sender":"@eve:loop","content":{"memberships":[]}}]}}}}})");
        }
      } else {
        write_json(c, "{}");
      }
      close_sock(c);
    }
    close_sock(http_ls);
  });

  const std::string hs = "http://127.0.0.1:" + std::to_string(http_port);
  crypto::key32 media_key{};
  crypto::random_bytes(media_key);

  proto::matrix::rtc::matrix_rtc_call_engine alice_rtc, bob_rtc, eve_rtc;
  alice_rtc.join_call("!call:loop", "@alice:loop", "ADEV", "c265", media_key);
  bob_rtc.join_call("!call:loop", "@bob:loop", "BDEV", "c265", media_key);
  eve_rtc.join_call("!call:loop", "@eve:loop", "EDEV", "c265", media_key);
  bob_rtc.register_peer_cipher("@alice:loop|ADEV", 0u, media_key);
  eve_rtc.register_peer_cipher("@alice:loop|ADEV", 0u, media_key);

  proto::matrix::rtc::call_membership m_alice;
  m_alice.user_id = "@alice:loop";
  m_alice.device_id = "ADEV";
  m_alice.call_id = "c265";
  m_alice.expires_ts = 9999999999999;
  m_alice.foci_preferred.push_back({"livekit", "https://lk.loop", "!call:loop"});
  PCHAT_EXPECT(net::perform_http(proto::matrix::rtc::build_call_member_join_request(
                                     hs, "tok", "!call:loop", "_@alice:loop_ADEV", m_alice))
                   .ok());

  const auto sy1 = net::perform_http(proto::matrix::build_sync_request(hs, "tok", "", 2000));
  const auto parts1 = proto::matrix::rtc::parse_call_member_state_events(sy1.body, "!call:loop", 1000);
  PCHAT_EXPECT(parts1.size() == 3u);
  PCHAT_EXPECT(!alice_rtc.reconcile_participants(parts1));  // No one left yet!
  PCHAT_EXPECT(alice_rtc.participant_count() == 3u && alice_rtc.sframe_epoch() == 0u);

  // 2. M266: Real Loopback UDP (`SOCK_DGRAM`) RTP + RFC 9605 SFrame Media Stream (Epoch 0 & Post-Leave Epoch 1)!
  std::uint16_t udp_port = 0;
  sock_t udp_rx = bind_udp_loopback(udp_port);
  sock_t udp_tx = ::socket(AF_INET, SOCK_DGRAM, 0);
  PCHAT_EXPECT(udp_rx != kBadSock && udp_tx != kBadSock && udp_port > 0u);

  sockaddr_in dst{};
  dst.sin_family = AF_INET;
  dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  dst.sin_port = htons(udp_port);

  auto udp_roundtrip = [&](const crypto::byte_vec &pkt) -> crypto::byte_vec {
    (void)::sendto(udp_tx, reinterpret_cast<const char *>(pkt.data()), static_cast<int>(pkt.size()),
                   0, reinterpret_cast<const sockaddr *>(&dst), sizeof(dst));
    crypto::byte_vec buf(2048u);
    const auto n = ::recvfrom(udp_rx, reinterpret_cast<char *>(buf.data()),
                              static_cast<int>(buf.size()), 0, nullptr, nullptr);
    if (n <= 0) return {};
    buf.resize(static_cast<std::size_t>(n));
    return buf;
  };

  // Epoch 0 Opus voice frame over real UDP: Bob & Eve both decrypt, replay & tamper blocked!
  const std::string voice0 = "OPUS_48KHZ_LIVE_UDP_EPOCH_0";
  const auto rtp0 = alice_rtc.encrypt_rtp_sframe_packet(
      111u, 1u, 960u, 0x11223344u,
      std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(voice0.data()),
                                    voice0.size()));
  PCHAT_EXPECT(rtp0.has_value());
  const auto rx_pkt0 = udp_roundtrip(*rtp0);
  PCHAT_EXPECT(rx_pkt0.size() == rtp0->size());

  auto bad_udp = rx_pkt0;
  bad_udp.back() ^= 0x01u;
  PCHAT_EXPECT(!bob_rtc.decrypt_rtp_sframe_packet("@alice:loop|ADEV", bad_udp).has_value());

  const auto bob_dec0 = bob_rtc.decrypt_rtp_sframe_packet("@alice:loop|ADEV", rx_pkt0);
  PCHAT_EXPECT(bob_dec0.has_value() &&
               std::string(reinterpret_cast<const char *>(bob_dec0->data()), bob_dec0->size()) ==
                   voice0);
  PCHAT_EXPECT(!bob_rtc.decrypt_rtp_sframe_packet("@alice:loop|ADEV", rx_pkt0).has_value());  // Replay blocked!

  // Eve leaves call -> `/sync` triggers AUTOMATIC SFrame epoch ratchet (0 -> 1)!
  const auto sy2 = net::perform_http(proto::matrix::build_sync_request(hs, "tok", "s_rtc_1", 2000));
  const auto parts2 = proto::matrix::rtc::parse_call_member_state_events(sy2.body, "!call:loop", 1000);
  PCHAT_EXPECT(parts2.size() == 2u);
  PCHAT_EXPECT(alice_rtc.reconcile_participants(parts2));
  PCHAT_EXPECT(alice_rtc.sframe_epoch() == 1u && alice_rtc.auto_ratchets() == 1u);
  bob_rtc.ratchet_peer_rx("@alice:loop|ADEV");

  // Epoch 1 AV1 video keyframe over real UDP: Bob decrypts cleanly, departed Eve is LOCKED OUT!
  const std::string video1 = "AV1_KEYFRAME_POST_LEAVE_EPOCH_1";
  const auto rtp1 = alice_rtc.encrypt_rtp_sframe_packet(
      96u, 2u, 3000u, 0x11223344u,
      std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(video1.data()),
                                    video1.size()));
  PCHAT_EXPECT(rtp1.has_value());
  const auto rx_pkt1 = udp_roundtrip(*rtp1);
  PCHAT_EXPECT(!eve_rtc.decrypt_rtp_sframe_packet("@alice:loop|ADEV", rx_pkt1).has_value());
  const auto bob_dec1 = bob_rtc.decrypt_rtp_sframe_packet("@alice:loop|ADEV", rx_pkt1);
  PCHAT_EXPECT(bob_dec1.has_value() &&
               std::string(reinterpret_cast<const char *>(bob_dec1->data()), bob_dec1->size()) ==
                   video1);

  close_sock(udp_tx);
  close_sock(udp_rx);

  // Alice cleanly leaves call via `build_call_member_leave_request`.
  PCHAT_EXPECT(net::perform_http(proto::matrix::rtc::build_call_member_leave_request(
                                     hs, "tok", "!call:loop", "_@alice:loop_ADEV"))
                   .ok());
  http_srv.join();
  PCHAT_EXPECT(saw_join && saw_leave);

  // 3. M265B: Real Loopback TCP RFC 6455 LiveKit WebSocket Signaling Round-Trip!
  {
    std::uint16_t ws_port = 0;
    sock_t ws_ls = bind_tcp_loopback(ws_port);
    PCHAT_EXPECT(ws_ls != kBadSock && ws_port > 0u);
    const std::string client_key = "dGhlIHNhbXBsZSBub25jZQ==";
    const std::string expected_accept = net::ws::compute_accept_key(client_key);

    std::string server_saw_offer;
    std::thread ws_srv([&]() {
      sock_t c = ::accept(ws_ls, nullptr, nullptr);
      if (c != kBadSock) {
        set_sock_timeout(c, 5000);
        char buf[2048];
        const auto hn = ::recv(c, buf, sizeof(buf), 0);
        if (hn > 0) {
          const std::string up_resp =
              "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
              "Sec-WebSocket-Accept: " +
              expected_accept + "\r\n\r\n";
          write_all(c, up_resp);
          const auto fn = ::recv(c, buf, sizeof(buf), 0);
          if (fn > 0) {
            const auto dec = net::ws::decode_frame(std::span<const std::uint8_t>(
                reinterpret_cast<const std::uint8_t *>(buf), static_cast<std::size_t>(fn)));
            if (dec) {
              server_saw_offer.assign(reinterpret_cast<const char *>(dec->first.payload.data()),
                                      dec->first.payload.size());
              const std::string ans = proto::matrix::rtc::build_livekit_signal_json(
                  "answer", "!call:loop", "v=0 sdp-answer-ok", false);
              net::ws::frame af;
              af.op = net::ws::opcode::text;
              af.payload.assign(ans.begin(), ans.end());
              const auto enc = net::ws::encode_frame(af, false);
              write_all(c, std::string_view(reinterpret_cast<const char *>(enc.data()), enc.size()));
            }
          }
        }
        close_sock(c);
      }
      close_sock(ws_ls);
    });

    net::stream_socket ws_sock;
    PCHAT_EXPECT(ws_sock.connect("127.0.0.1", ws_port, false));
    PCHAT_EXPECT(ws_sock.write_text(proto::matrix::rtc::build_livekit_ws_upgrade_request(
        "127.0.0.1", ws_port, "/rtc?access_token=jwt265", client_key)));
    std::array<std::uint8_t, 1024> hbuf{};
    const auto hn = ws_sock.read_some(hbuf);
    PCHAT_EXPECT(hn > 0);
    const std::string hresp(reinterpret_cast<const char *>(hbuf.data()), static_cast<std::size_t>(hn));
    PCHAT_EXPECT(hresp.find("101 Switching Protocols") != std::string::npos &&
                 hresp.find(expected_accept) != std::string::npos);

    const std::string offer_js =
        proto::matrix::rtc::build_livekit_signal_json("offer", "!call:loop", "v=0 sdp-offer-265");
    net::ws::frame of;
    of.op = net::ws::opcode::text;
    of.payload.assign(offer_js.begin(), offer_js.end());
    PCHAT_EXPECT(ws_sock.write_all(net::ws::encode_frame(of, true)));

    std::array<std::uint8_t, 1024> fbuf{};
    const auto fn = ws_sock.read_some(fbuf);
    PCHAT_EXPECT(fn > 0);
    const auto dec = net::ws::decode_frame(
        std::span<const std::uint8_t>(fbuf.data(), static_cast<std::size_t>(fn)));
    PCHAT_EXPECT(dec.has_value());
    const std::string ans_js(reinterpret_cast<const char *>(dec->first.payload.data()),
                             dec->first.payload.size());
    PCHAT_EXPECT(ans_js.find("sdp-answer-ok") != std::string::npos);
    ws_sock.close();
    ws_srv.join();
    PCHAT_EXPECT(server_saw_offer.find("sdp-offer-265") != std::string::npos);
  }

  // 4. `/rtc-call`, `/doctor`, and Shared C ABI `pchat_ios_rtc_call_status_json`.
  {
    core::chat_store chat;
    runtime::runtime_state rt;
    rt.rtc_engine.join_call("!call:loop", "@alice:loop", "ADEV", "c265", media_key);
    runtime::live_worker worker;
    wm::workspace_manager wmm;
    const auto r1 = runtime::handle_slash_command(
        "/rtc-call ratchet", core::room_id{"!call:loop"}, chat, rt, worker, &wmm);
    PCHAT_EXPECT(r1.handled && r1.message.find("\"sframe_epoch\":1") != std::string::npos);
    const std::string doc = rt.run_doctor_diagnostics(chat, &wmm);
    PCHAT_EXPECT(doc.find("\"rtc_sframe_epoch\":1") != std::string::npos);

    pchat_ios_engine_init();
    const std::string cj = pchat_ios_rtc_call_status_json();
    PCHAT_EXPECT(cj.find("\"sframe_epoch\":") != std::string::npos);
  }

  return pchat::test::finish("m265_m266");
}
