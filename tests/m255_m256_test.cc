// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 255 + Milestone 256 (136th Headless C++26 CTest Suite):
//   * M255: Pure C++26 RFC 9605 SFrame E2EE Media Frame Cipher (`sframe_cipher`:
//           AES-256-GCM AEAD + compact KID/CTR header AAD, 1-bit header & ciphertext
//           tamper rejection, strict monotonic anti-replay, forward-secret epoch ratchet)
//           + REAL Loopback TCP MSC4143 LiveKit SFU JWT Focus Discovery & `/sfu/get`
//   * M256: 72-Pillar SOTA Matrix Wave 2 Release Readiness Gate v16
//           (`/release-gate v16 [json]`, `/release-report v16`, `/doctor`, C ABI)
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

export module pchat.test.m255_m256;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.crypto.curve25519;
import pchat.net.http;
import pchat.net.transport;
import pchat.proto.matrix.rtc;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

namespace {

#if defined(_WIN32)
using sock_t = SOCKET;
constexpr sock_t kBadSock = INVALID_SOCKET;
inline void close_sock(sock_t s) { ::closesocket(s); }
#else
using sock_t = int;
constexpr sock_t kBadSock = -1;
inline void close_sock(sock_t s) { ::close(s); }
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
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  a.sin_port = 0;
  if (::bind(ls, reinterpret_cast<sockaddr *>(&a), sizeof(a)) != 0 || ::listen(ls, 8) != 0) {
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

std::string read_req(sock_t c) {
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
  // 1. M255A: Pure C++26 RFC 9605 SFrame E2EE Media Frame Encryption, Tamper Detection & Epoch Ratchet.
  {
    crypto::key32 base_key{};
    crypto::random_bytes(base_key);
    proto::matrix::rtc::sframe_cipher alice_tx, bob_rx, eve_rx;
    alice_tx.set_base_key(2u, base_key);
    bob_rx.set_base_key(2u, base_key);
    eve_rx.set_base_key(2u, base_key);

    const std::string opus_frame = "OPUS_48KHZ_VOICE_FRAME_001";
    const auto wire1 = alice_tx.encrypt_frame(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t *>(opus_frame.data()), opus_frame.size()));
    PCHAT_EXPECT(wire1.has_value() && wire1->size() > opus_frame.size() + 16u);

    // 1-bit tamper in SFrame header AAD MUST fail authentication!
    auto bad_hdr = *wire1;
    bad_hdr[1] ^= 0x01u;
    PCHAT_EXPECT(!bob_rx.decrypt_frame(bad_hdr).has_value());

    // 1-bit tamper in ciphertext/tag MUST fail authentication!
    auto bad_ct = *wire1;
    bad_ct.back() ^= 0x80u;
    PCHAT_EXPECT(!bob_rx.decrypt_frame(bad_ct).has_value());

    // Authentic frame decrypts cleanly; exact replay MUST be blocked!
    const auto dec1 = bob_rx.decrypt_frame(*wire1);
    PCHAT_EXPECT(dec1.has_value() &&
                 std::string(reinterpret_cast<const char *>(dec1->data()), dec1->size()) ==
                     opus_frame);
    PCHAT_EXPECT(!bob_rx.decrypt_frame(*wire1).has_value());
    PCHAT_EXPECT(bob_rx.replays_blocked() == 1u);

    // Eve leaves call -> Alice & Bob ratchet epoch -> Eve CANNOT decrypt epoch 1 frames!
    alice_tx.ratchet_epoch();
    bob_rx.ratchet_epoch();
    PCHAT_EXPECT(alice_tx.epoch() == 1u && alice_tx.kid() == 3u);
    const std::string post_leave = "AV1_VIDEO_KEYFRAME_POST_LEAVE";
    const auto wire2 = alice_tx.encrypt_frame(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t *>(post_leave.data()), post_leave.size()));
    PCHAT_EXPECT(wire2.has_value());
    PCHAT_EXPECT(!eve_rx.decrypt_frame(*wire2).has_value());
    const auto dec2 = bob_rx.decrypt_frame(*wire2);
    PCHAT_EXPECT(dec2.has_value() &&
                 std::string(reinterpret_cast<const char *>(dec2->data()), dec2->size()) ==
                     post_leave);
  }

  // 2. M255B: Real Loopback TCP MSC4143 `.well-known` LiveKit Focus Discovery & `/sfu/get` JWT Exchange.
  {
    std::uint16_t port = 0;
    sock_t ls = bind_loopback(port);
    PCHAT_EXPECT(ls != kBadSock && port > 0u);
    const std::string base = "http://127.0.0.1:" + std::to_string(port);

    std::thread sfu_srv([&]() {
      for (int i = 0; i < 2; ++i) {
        sock_t c = ::accept(ls, nullptr, nullptr);
        if (c == kBadSock) break;
        const std::string req = read_req(c);
        if (req.starts_with("GET /.well-known/matrix/client")) {
          write_json(c, R"({"org.matrix.msc4143.rtc_foci":[{"type":"livekit","livekit_service_url":")" +
                            base + R"("}]})");
        } else if (req.starts_with("POST /sfu/get")) {
          write_json(c, R"({"url":"wss://livekit.progressive.chat","jwt":"eyJ.sota_lk.sig"})");
        } else {
          write_json(c, "{}");
        }
        close_sock(c);
      }
      close_sock(ls);
    });

    net::http_request wk;
    wk.method = "GET";
    wk.url = base + "/.well-known/matrix/client";
    const auto wk_http = net::perform_http(wk);
    const auto foci = proto::matrix::rtc::parse_well_known_rtc_foci(wk_http.body);
    PCHAT_EXPECT(foci.size() == 1u && foci[0].type == "livekit");

    const auto sfu_req = proto::matrix::rtc::build_sfu_token_request(
        foci[0].livekit_service_url, "!call:progressive.chat", "DEV_LK", "oid_tok_255",
        "progressive.chat");
    const auto sfu_http = net::perform_http(sfu_req);
    const auto creds = proto::matrix::rtc::parse_sfu_token_response(sfu_http.body);
    PCHAT_EXPECT(creds.valid && creds.jwt == "eyJ.sota_lk.sig");
    const std::string ws_url = proto::matrix::rtc::build_livekit_ws_url(creds);
    PCHAT_EXPECT(ws_url.find("wss://livekit.progressive.chat") != std::string::npos);
    sfu_srv.join();
  }

  // 3. M256: 72-Pillar SOTA Matrix Wave 2 Release Readiness Gate v16 + `/doctor` + C ABI.
  {
    core::chat_store chat;
    runtime::runtime_state rt;
    runtime::live_worker worker;
    wm::workspace_manager wmm;
    const core::room_id rid{"!m256:progressive.chat"};

    const auto g16 = runtime::handle_slash_command("/release-gate v16", rid, chat, rt, worker, &wmm);
    PCHAT_EXPECT(g16.handled && g16.message.find("72/72 pillars READY") != std::string::npos);
    PCHAT_EXPECT(g16.message.find("MatrixRTC-RFC9605-SFrame-Gate16:OK") != std::string::npos);

    const auto g16j =
        runtime::handle_slash_command("/release-gate v16 json", rid, chat, rt, worker, &wmm);
    PCHAT_EXPECT(g16j.handled && g16j.message.find("\"milestone\":256") != std::string::npos);
    PCHAT_EXPECT(g16j.message.find("\"gate_version\":16") != std::string::npos);
    PCHAT_EXPECT(g16j.message.find("\"passed\":72") != std::string::npos);
    PCHAT_EXPECT(g16j.message.find("\"total\":72") != std::string::npos);
    PCHAT_EXPECT(g16j.message.find("\"ctest_suites\":136") != std::string::npos);
    PCHAT_EXPECT(g16j.message.find("\"verdict\":\"READY\"") != std::string::npos);

    const std::string doc = rt.run_doctor_diagnostics(chat, &wmm);
    PCHAT_EXPECT(doc.find("\"release_gate_v16_passed\":72") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"release_gate_v16_total\":72") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"sframe_rfc9605_e2ee\":true") != std::string::npos);

    const std::string md = rt.format_release_report_v16_markdown(chat, &wmm);
    PCHAT_EXPECT(md.find("Milestone 256 SOTA Matrix Wave 2 Release Report (136 CTests, 72-Pillar Gate v16)") !=
                 std::string::npos);

    pchat_ios_engine_init();
    const std::string gj = pchat_ios_release_gate_v16_json();
    PCHAT_EXPECT(gj.find("\"gate_version\":16") != std::string::npos);
    PCHAT_EXPECT(gj.find("\"passed\":72") != std::string::npos);
    PCHAT_EXPECT(gj.find("\"verdict\":\"READY\"") != std::string::npos);
  }

  return pchat::test::finish("m255_m256");
}
