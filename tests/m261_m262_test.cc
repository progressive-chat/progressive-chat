// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 261 + Milestone 262 (139th Headless C++26 CTest Suite):
//   * M261: Multi-Device Cross-Signing Upload (`POST /keys/device_signing/upload` +
//           SSK Own-Device Signature + USK Peer Master Signature via
//           `POST /keys/signatures/upload`) exercised over REAL Loopback TCP
//   * M262: Olm-3DH Encrypted SSSS Secret Gossip (`m.secret.request` / `m.secret.send`
//           via `secret_gossip_orchestrator`): strict rejection of untrusted/unverified
//           devices, encrypted `m.megolm_backup.v1` transfer to verified Device B,
//           `request_cancellation`, and zero-recovery-key Server Key Backup v1 restore
//           with 0 UTDs + `/secret-gossip` & Shared C ABI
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

export module pchat.test.m261_m262;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.crypto.curve25519;
import pchat.crypto.olm;
import pchat.crypto.verification;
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
  // Real identities: Alice's Device A (existing), Device B (new verified), Device C (unverified), and Bob.
  auto dev_a = crypto::olm::olm_account::create();
  auto dev_b = crypto::olm::olm_account::create();
  auto dev_c = crypto::olm::olm_account::create();
  const auto dev_b_otks = dev_b.generate_one_time_keys(1u);
  const auto dev_c_otks = dev_c.generate_one_time_keys(1u);

  const auto alice_xs = crypto::e2ee::cross_signing_bundle::create("@alice:loop");
  const auto bob_xs = crypto::e2ee::cross_signing_bundle::create("@bob:loop");

  std::uint16_t port = 0;
  sock_t ls = bind_loopback(port);
  PCHAT_EXPECT(ls != kBadSock && port > 0u);

  bool saw_device_signing = false;
  std::size_t sig_uploads = 0;
  std::string stored_backup_json = "{}";
  std::string captured_secret_req_body;
  std::string captured_olm_secret_send_body;
  bool saw_cancellation = false;

  std::thread srv([&]() {
    for (int i = 0; i < 9; ++i) {
      sock_t c = ::accept(ls, nullptr, nullptr);
      if (c == kBadSock) break;
      const std::string req = read_http_req(c);
      const auto sep = req.find("\r\n\r\n");
      const std::string body = (sep != std::string::npos) ? req.substr(sep + 4u) : std::string{};

      if (req.starts_with("POST /_matrix/client/v3/keys/device_signing/upload")) {
        saw_device_signing = (body.find("master_key") != std::string::npos &&
                              body.find("self_signing_key") != std::string::npos &&
                              body.find("user_signing_key") != std::string::npos);
        write_json(c, "{}");
      } else if (req.starts_with("POST /_matrix/client/v3/keys/signatures/upload")) {
        ++sig_uploads;
        write_json(c, R"({"failures":{}})");
      } else if (req.starts_with("POST /_matrix/client/v3/room_keys/version")) {
        write_json(c, R"({"version":"1"})");
      } else if (req.starts_with("PUT /_matrix/client/v3/room_keys/keys")) {
        stored_backup_json = body;
        write_json(c, R"({"count":1,"etag":"e261"})");
      } else if (req.starts_with("GET /_matrix/client/v3/room_keys/keys")) {
        write_json(c, stored_backup_json);
      } else if (req.find("/sendToDevice/m.secret.request/") != std::string::npos) {
        if (body.find("request_cancellation") != std::string::npos)
          saw_cancellation = true;
        else
          captured_secret_req_body = body;
        write_json(c, "{}");
      } else if (req.find("/sendToDevice/m.room.encrypted/") != std::string::npos) {
        captured_olm_secret_send_body = body;
        write_json(c, "{}");
      } else {
        write_json(c, "{}");
      }
      close_sock(c);
    }
    close_sock(ls);
  });

  const std::string hs = "http://127.0.0.1:" + std::to_string(port);

  // 1. M261: Upload Cross-Signing Bundle + SSK Device B signature + USK Bob Master signature!
  {
    const auto up_xs = proto::matrix::build_device_signing_upload_request(
        hs, "tok_a", "@alice:loop", alice_xs, &dev_a, "DEV_A", true);
    PCHAT_EXPECT(net::perform_http(up_xs).ok());

    const auto ssk_req = proto::matrix::build_signatures_upload_request(
        hs, "tok_a", "@alice:loop", "DEV_B", dev_b, alice_xs);
    PCHAT_EXPECT(net::perform_http(ssk_req).ok());

    // Cryptographically verify Bob's Master Key signature produced by Alice's USK!
    const auto usk_req = proto::matrix::build_peer_master_signature_upload_request(
        hs, "tok_a", "@alice:loop", "@bob:loop", bob_xs.master_b64(), alice_xs);
    PCHAT_EXPECT(net::perform_http(usk_req).ok());
    const auto usk_doc = core::json::parse(usk_req.body);
    PCHAT_EXPECT(usk_doc.has_value());
    const auto *peer_obj = usk_doc->find("@bob:loop")->find(bob_xs.master_b64());
    const std::string sig_b64(peer_obj->find("signatures")
                                  ->find("@alice:loop")
                                  ->string_at("ed25519:" + alice_xs.user_signing_b64(), ""));
    PCHAT_EXPECT(!sig_b64.empty());
    PCHAT_EXPECT(crypto::olm::verify_canonical_signature(
        alice_xs.user_signing_b64(),
        crypto::e2ee::cross_signing_bundle::canonical_subkey("@bob:loop", "master",
                                                             bob_xs.master.public_key),
        sig_b64));
  }

  // 2. M262: Device A backs up Megolm history -> Device B requests `m.megolm_backup.v1` ->
  //          Device A rejects unverified Device C, encrypts Olm `m.secret.send` for verified Device B ->
  //          Device B restores Server Key Backup v1 & decrypts history with 0 UTDs!
  crypto::key32 backup_secret{};
  crypto::random_bytes(backup_secret);
  const std::string backup_secret_b64 = crypto::base64_encode(backup_secret, false);
  const auto backup_kp = crypto::e2ee::megolm_backup_keypair_from_secret(backup_secret);

  proto::matrix::megolm_keyring kr_a;
  auto &meg = kr_a.ensure_outbound("!gossip:loop");
  const std::string sid = meg.session_id();
  const std::string archived_ct =
      meg.encrypt_text(R"({"type":"m.room.message","content":{"body":"Zero-recovery-key gossip works!"}})");

  PCHAT_EXPECT(net::perform_http(proto::matrix::build_room_keys_version_create_request(
                                     hs, "tok_a", crypto::base64_encode(backup_kp.public_key, false)))
                   .ok());
  PCHAT_EXPECT(net::perform_http(proto::matrix::build_room_keys_put_request(
                                     hs, "tok_a", "1", backup_kp.public_key,
                                     kr_a.exported_inbound_keys(), dev_a.curve25519_b64()))
                   .ok());

  // Populate Alice's `e2ee_auto_manager` with Device B (verified) and Device C (unverified).
  proto::matrix::e2ee_auto_manager mgr_a;
  mgr_a.configure(hs, "tok_a", "@alice:loop", "DEV_A");
  const auto up_b = proto::matrix::build_keys_upload_request(hs, "tok_b", "@alice:loop", "DEV_B",
                                                             dev_b, dev_b_otks);
  const auto up_c = proto::matrix::build_keys_upload_request(hs, "tok_c", "@alice:loop", "DEV_C",
                                                             dev_c, dev_c_otks);
  const auto doc_b = core::json::parse(up_b.body);
  const auto doc_c = core::json::parse(up_c.body);
  {
    core::json::object adevs;
    adevs.insert_or_assign("DEV_B", *doc_b->find("device_keys"));
    adevs.insert_or_assign("DEV_C", *doc_c->find("device_keys"));
    core::json::object dkm;
    dkm.insert_or_assign("@alice:loop", core::json::value(std::move(adevs)));
    core::json::object qr;
    qr.insert_or_assign("device_keys", core::json::value(std::move(dkm)));
    PCHAT_EXPECT(mgr_a.ingest_keys_query(core::json::dump_canonical(core::json::value(std::move(qr)))) == 2u);

    core::json::object aotks;
    aotks.insert_or_assign("DEV_B", *doc_b->find("one_time_keys"));
    aotks.insert_or_assign("DEV_C", *doc_c->find("one_time_keys"));
    core::json::object om;
    om.insert_or_assign("@alice:loop", core::json::value(std::move(aotks)));
    core::json::object cr;
    cr.insert_or_assign("one_time_keys", core::json::value(std::move(om)));
    PCHAT_EXPECT(mgr_a.ingest_keys_claim(core::json::dump_canonical(core::json::value(std::move(cr)))) == 2u);
    PCHAT_EXPECT(mgr_a.verify_device("@alice:loop", "DEV_B"));  // DEV_B verified; DEV_C stays unverified!
  }

  proto::matrix::secret_gossip_orchestrator gossip_a;
  gossip_a.configure(hs, "tok_a", "@alice:loop", "DEV_A");
  gossip_a.store_local_secret("m.megolm_backup.v1", backup_secret_b64);

  // SECURITY NEGATIVE TEST 1: Unverified Device C MUST be rejected!
  const std::string evil_req_c =
      R"({"action":"request","name":"m.megolm_backup.v1","request_id":"req_c","requesting_device_id":"DEV_C"})";
  PCHAT_EXPECT(!gossip_a.handle_secret_request_and_build_olm_send(evil_req_c, "@alice:loop", dev_a, mgr_a)
                    .has_value());
  // SECURITY NEGATIVE TEST 2: Cross-user attacker MUST be rejected!
  PCHAT_EXPECT(!gossip_a.handle_secret_request_and_build_olm_send(evil_req_c, "@mallory:evil", dev_a, mgr_a)
                    .has_value());
  PCHAT_EXPECT(gossip_a.requests_rejected_untrusted() == 2u);

  // Legitimate verified Device B requests `m.megolm_backup.v1` over REAL TCP!
  proto::matrix::secret_gossip_orchestrator gossip_b;
  gossip_b.configure(hs, "tok_b", "@alice:loop", "DEV_B");
  const auto sreq_http = gossip_b.build_secret_request("req_b_262", "m.megolm_backup.v1");
  PCHAT_EXPECT(net::perform_http(sreq_http).ok());

  const auto sreq_doc = core::json::parse(captured_secret_req_body);
  const std::string req_b_content = core::json::dump_canonical(
      *sreq_doc->find("messages")->find("@alice:loop")->find("*"));
  const auto ssend_req =
      gossip_a.handle_secret_request_and_build_olm_send(req_b_content, "@alice:loop", dev_a, mgr_a);
  PCHAT_EXPECT(ssend_req.has_value() && gossip_a.secrets_sent() == 1u);
  PCHAT_EXPECT(net::perform_http(*ssend_req).ok());

  // Device B decrypts Olm `m.secret.send` -> cancels request -> restores backup -> 0 UTDs!
  const auto ssend_doc = core::json::parse(captured_olm_secret_send_body);
  const auto *olm_ev_b = ssend_doc->find("messages")->find("@alice:loop")->find("DEV_B");
  const auto got_secret = gossip_b.receive_olm_secret_send(dev_b, *olm_ev_b);
  PCHAT_EXPECT(got_secret.has_value() && got_secret->first == "m.megolm_backup.v1" &&
               got_secret->second == backup_secret_b64);
  PCHAT_EXPECT(gossip_b.secrets_received() == 1u && gossip_b.pending_request_count() == 0u);

  PCHAT_EXPECT(net::perform_http(gossip_b.build_secret_request_cancellation("req_b_262")).ok());

  const auto raw_key = crypto::base64_decode(got_secret->second);
  PCHAT_EXPECT(raw_key.has_value() && raw_key->size() == 32u);
  crypto::key32 recovered_k{};
  std::copy(raw_key->begin(), raw_key->end(), recovered_k.begin());

  const auto get_bk = net::perform_http(proto::matrix::build_room_keys_get_request(hs, "tok_b", "1"));
  PCHAT_EXPECT(get_bk.ok());
  proto::matrix::megolm_keyring kr_b;
  const auto restored =
      proto::matrix::parse_and_decrypt_room_keys_backup(get_bk.body, recovered_k, &kr_b);
  PCHAT_EXPECT(restored.ok && restored.keys_restored == 1u && restored.keys_failed == 0u);
  const auto *inb = kr_b.find_inbound(sid);
  PCHAT_EXPECT(inb != nullptr);
  const auto dec = inb->decrypt(archived_ct);
  PCHAT_EXPECT(dec.has_value());
  const std::string pt(reinterpret_cast<const char *>(dec->plaintext.data()), dec->plaintext.size());
  PCHAT_EXPECT(pt.find("Zero-recovery-key gossip works!") != std::string::npos);

  srv.join();
  PCHAT_EXPECT(saw_device_signing && sig_uploads == 2u && saw_cancellation);

  // 3. `/secret-gossip` slash command + Shared C ABI `pchat_ios_cross_signing_status_json`.
  {
    core::chat_store chat;
    runtime::runtime_state rt;
    runtime::live_worker worker;
    wm::workspace_manager wmm;
    const auto sc = runtime::handle_slash_command(
        "/secret-gossip", core::room_id{"!gossip:loop"}, chat, rt, worker, &wmm);
    PCHAT_EXPECT(sc.handled && sc.message.find("\"secrets_sent\":0") != std::string::npos);

    pchat_ios_engine_init();
    const std::string cj = pchat_ios_cross_signing_status_json();
    PCHAT_EXPECT(cj.find("\"requests_rejected_untrusted\":") != std::string::npos);
  }

  return pchat::test::finish("m261_m262");
}
