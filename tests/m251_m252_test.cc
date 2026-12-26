// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 251 + Milestone 252 (134th Headless C++26 CTest Suite):
//   * M251: Live 6-Step Matrix SAS 7-Emoji To-Device Verification (`sas_to_device_orchestrator`)
//           exercised over REAL Loopback TCP (`127.0.0.1:<ephemeral>`) — identical 7 emojis &
//           3 decimals derived on Alice & Bob, constant-time MAC verification, automatic trust
//           promotion in `e2ee_auto_manager` (`unverified_device` -> `verified` shield)
//   * M252: Official 4S Base58 Recovery Key (`EsT...` with XOR parity check) & Full Server Key
//           Backup Disaster Recovery (`m.megolm_backup.v1.curve25519-aes-sha2` over REAL TCP:
//           `POST /room_keys/version` -> `PUT /room_keys/keys` -> device wipe -> 4S recovery ->
//           `GET /room_keys/keys` -> 0 UTD decryption!)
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

export module pchat.test.m251_m252;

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

std::string unwrap_to_device_payload(std::string_view put_body, std::string_view user,
                                     std::string_view dev) {
  const auto doc = core::json::parse(put_body);
  if (!doc) return {};
  const auto *m = doc->find("messages");
  const auto *u = m ? m->find(user) : nullptr;
  const auto *d = u ? u->find(dev) : nullptr;
  return d ? core::json::dump_canonical(*d) : std::string{};
}

}  // namespace

extern "C++" int main() {
  // 1. M252: Official 4S Base58 Recovery Key Codec (`EsT...` with XOR parity integrity).
  crypto::key32 recovery_secret{};
  crypto::random_bytes(recovery_secret);
  const std::string rec_str = crypto::e2ee::encode_matrix_recovery_key(recovery_secret);
  PCHAT_EXPECT(rec_str.starts_with("Es") && rec_str.find(' ') != std::string::npos);
  const auto decoded_rec = crypto::e2ee::decode_matrix_recovery_key(rec_str);
  PCHAT_EXPECT(decoded_rec.has_value() && crypto::constant_time_equal(*decoded_rec, recovery_secret));

  // Flip 1 character -> parity mismatch MUST fail cleanly!
  std::string corrupted = rec_str;
  corrupted.back() = (corrupted.back() == 'A') ? 'B' : 'A';
  PCHAT_EXPECT(!crypto::e2ee::decode_matrix_recovery_key(corrupted).has_value());

  // 2. Spin up REAL Loopback TCP Homeserver handling 13 live requests (10 SAS + 3 Key Backup).
  std::uint16_t port = 0;
  sock_t ls = bind_loopback(port);
  PCHAT_EXPECT(ls != kBadSock && port > 0u);

  std::string stored_backup_keys_json = "{}";
  std::size_t sas_to_device_hits = 0;
  std::thread srv([&]() {
    for (int i = 0; i < 13; ++i) {
      sock_t c = ::accept(ls, nullptr, nullptr);
      if (c == kBadSock) break;
      const std::string req = read_http_req(c);
      const auto sep = req.find("\r\n\r\n");
      const std::string body = (sep != std::string::npos) ? req.substr(sep + 4u) : std::string{};
      if (req.find("/sendToDevice/m.key.verification.") != std::string::npos) {
        ++sas_to_device_hits;
        write_json(c, "{}");
      } else if (req.starts_with("POST /_matrix/client/v3/room_keys/version")) {
        write_json(c, R"({"version":"1"})");
      } else if (req.starts_with("PUT /_matrix/client/v3/room_keys/keys")) {
        stored_backup_keys_json = body;
        write_json(c, R"({"count":1,"etag":"e1"})");
      } else if (req.starts_with("GET /_matrix/client/v3/room_keys/keys")) {
        write_json(c, stored_backup_keys_json);
      } else {
        write_json(c, "{}");
      }
      close_sock(c);
    }
    close_sock(ls);
  });

  const std::string hs = "http://127.0.0.1:" + std::to_string(port);

  // 3. M251: Full 6-Step Alice <-> Bob SAS 7-Emoji Verification over REAL Loopback TCP.
  {
    auto alice_olm = crypto::olm::olm_account::create();
    auto bob_olm = crypto::olm::olm_account::create();

    // Seed Bob's device into Alice's `e2ee_auto_manager` as initially unverified.
    proto::matrix::e2ee_auto_manager alice_mgr;
    alice_mgr.configure(hs, "tok_a", "@alice:loop", "ADEV");
    const auto bob_up = proto::matrix::build_keys_upload_request(hs, "tok_b", "@bob:loop", "BDEV", bob_olm);
    const auto bob_up_doc = core::json::parse(bob_up.body);
    core::json::object bdev_m;
    bdev_m.insert_or_assign("BDEV", *bob_up_doc->find("device_keys"));
    core::json::object dk_m;
    dk_m.insert_or_assign("@bob:loop", core::json::value(std::move(bdev_m)));
    core::json::object q_m;
    q_m.insert_or_assign("device_keys", core::json::value(std::move(dk_m)));
    PCHAT_EXPECT(alice_mgr.ingest_keys_query(core::json::dump_canonical(core::json::value(std::move(q_m)))) == 1u);

    core::timeline_event bob_ev;
    bob_ev.id = core::event_id{"$e_bob"};
    bob_ev.sender = core::user_id{"@bob:loop"};
    bob_ev.encrypted = true;
    PCHAT_EXPECT(alice_mgr.evaluate_event_shield(true, bob_ev, bob_olm.curve25519_b64()) ==
                 proto::matrix::e2ee_shield_state::unverified_device);

    proto::matrix::sas_to_device_orchestrator alice_sas;
    proto::matrix::sas_to_device_orchestrator bob_sas;
    alice_sas.configure(hs, "tok_a", "@alice:loop", "ADEV", alice_olm.ed25519_b64());
    bob_sas.configure(hs, "tok_b", "@bob:loop", "BDEV", bob_olm.ed25519_b64());

    // Request -> Ready -> Start -> Accept -> Key(A) -> Key(B) -> MAC(A) -> MAC(B) -> Done(A) -> Done(B) (10 HTTP PUTs).
    const auto r_req = alice_sas.build_request_event("tx_sas_1", "@bob:loop", "BDEV");
    PCHAT_EXPECT(net::perform_http(r_req).ok());
    const auto r_rdy = bob_sas.build_ready_event("tx_sas_1", "@alice:loop", "ADEV");
    PCHAT_EXPECT(net::perform_http(r_rdy).ok());
    const auto r_sta = alice_sas.build_start_event();
    PCHAT_EXPECT(net::perform_http(r_sta).ok());
    const std::string start_canon = unwrap_to_device_payload(r_sta.body, "@bob:loop", "BDEV");

    const auto r_acc = bob_sas.handle_start_and_build_accept(start_canon);
    PCHAT_EXPECT(net::perform_http(r_acc).ok());
    const auto acc_doc = core::json::parse(unwrap_to_device_payload(r_acc.body, "@alice:loop", "ADEV"));
    const auto r_akey = alice_sas.handle_accept_and_build_key(acc_doc->string_at("commitment", ""));
    PCHAT_EXPECT(r_akey.has_value() && net::perform_http(*r_akey).ok());
    const auto akey_doc = core::json::parse(unwrap_to_device_payload(r_akey->body, "@bob:loop", "BDEV"));

    const auto r_bkey = bob_sas.handle_peer_key(akey_doc->string_at("key", ""), true);
    PCHAT_EXPECT(r_bkey.has_value() && net::perform_http(*r_bkey).ok());
    const auto bkey_doc = core::json::parse(unwrap_to_device_payload(r_bkey->body, "@alice:loop", "ADEV"));
    (void)alice_sas.handle_peer_key(bkey_doc->string_at("key", ""), false);

    // BOTH Alice and Bob MUST derive the EXACT SAME 7 SAS emojis & 3 decimals!
    PCHAT_EXPECT(alice_sas.format_emojis_csv() == bob_sas.format_emojis_csv());
    PCHAT_EXPECT(alice_sas.session().sas().decimals == bob_sas.session().sas().decimals);

    const auto r_amac = alice_sas.build_mac_event();
    const auto r_bmac = bob_sas.build_mac_event();
    PCHAT_EXPECT(r_amac.has_value() && r_bmac.has_value());
    PCHAT_EXPECT(net::perform_http(*r_amac).ok() && net::perform_http(*r_bmac).ok());

    const auto amac_doc = core::json::parse(unwrap_to_device_payload(r_amac->body, "@bob:loop", "BDEV"));
    const auto bmac_doc = core::json::parse(unwrap_to_device_payload(r_bmac->body, "@alice:loop", "ADEV"));
    const auto r_adone = alice_sas.verify_peer_mac_and_done(
        bob_olm.ed25519_b64(),
        bmac_doc->find("mac")->string_at("ed25519:BDEV", ""),
        bmac_doc->string_at("keys", ""), &alice_mgr);
    const auto r_bdone = bob_sas.verify_peer_mac_and_done(
        alice_olm.ed25519_b64(),
        amac_doc->find("mac")->string_at("ed25519:ADEV", ""),
        amac_doc->string_at("keys", ""));
    PCHAT_EXPECT(r_adone.has_value() && r_bdone.has_value());
    PCHAT_EXPECT(net::perform_http(*r_adone).ok() && net::perform_http(*r_bdone).ok());

    // Bob's device shield is now automatically promoted to `verified`!
    PCHAT_EXPECT(alice_mgr.evaluate_event_shield(true, bob_ev, bob_olm.curve25519_b64()) ==
                 proto::matrix::e2ee_shield_state::verified);
  }

  // 4. M252: Full Device-Loss Disaster Recovery via `m.megolm_backup.v1.curve25519-aes-sha2` over REAL TCP!
  {
    const auto backup_kp = crypto::e2ee::megolm_backup_keypair_from_secret(recovery_secret);
    const std::string backup_pub_b64 = crypto::base64_encode(backup_kp.public_key, false);

    proto::matrix::megolm_keyring original_kr;
    auto &meg = original_kr.ensure_outbound("!vault:loop");
    const std::string sid = meg.session_id();
    const std::string archived_ct = meg.encrypt_text(R"({"type":"m.room.message","content":{"body":"Recovered after device loss!"}})");

    const auto ver_req =
        proto::matrix::build_room_keys_version_create_request(hs, "tok_a", backup_pub_b64);
    const auto ver_http = net::perform_http(ver_req);
    PCHAT_EXPECT(ver_http.ok());

    const auto put_req = proto::matrix::build_room_keys_put_request(
        hs, "tok_a", "1", backup_kp.public_key, original_kr.exported_inbound_keys(), "sender_c25519");
    PCHAT_EXPECT(net::perform_http(put_req).ok());

    // Simulate TOTAL DEVICE WIPE -> brand-new keyring + recover from Base58 `EsT...` string ONLY!
    const auto recovered_secret = crypto::e2ee::decode_matrix_recovery_key(rec_str);
    PCHAT_EXPECT(recovered_secret.has_value());
    const auto get_req = proto::matrix::build_room_keys_get_request(hs, "tok_a", "1");
    const auto get_http = net::perform_http(get_req);
    PCHAT_EXPECT(get_http.ok());

    proto::matrix::megolm_keyring wiped_kr;
    const auto restored = proto::matrix::parse_and_decrypt_room_keys_backup(
        get_http.body, *recovered_secret, &wiped_kr);
    PCHAT_EXPECT(restored.ok && restored.keys_restored == 1u && restored.keys_failed == 0u);
    const auto *inb = wiped_kr.find_inbound(sid);
    PCHAT_EXPECT(inb != nullptr);
    const auto dec = inb->decrypt(archived_ct);
    PCHAT_EXPECT(dec.has_value());
    const std::string pt(reinterpret_cast<const char *>(dec->plaintext.data()), dec->plaintext.size());
    PCHAT_EXPECT(pt.find("Recovered after device loss!") != std::string::npos);
  }

  srv.join();
  PCHAT_EXPECT(sas_to_device_hits == 10u);
  return pchat::test::finish("m251_m252");
}
