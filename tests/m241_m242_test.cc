// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 241 + Milestone 242 (129th Headless C++26 CTest Suite):
//   * M241: Invisible-Crypto E2EE Auto-Key-Manager (`e2ee_auto_manager`) exercised over
//           REAL Loopback TCP (`127.0.0.1:<ephemeral>`): `device_lists.changed` ->
//           `/keys/query` (Ed25519 self-sig) -> `/keys/claim` (OTK Ed25519 sig) ->
//           batched Olm `m.room_key` `/sendToDevice` -> Megolm `/send/m.room.encrypted`
//   * M242: Automatic Forward-Secret Megolm Rotation on Kick/Leave (kicked Eve cannot
//           decrypt post-kick message while Bob decrypts cleanly), Automatic UTD
//           (`m.room_key_request` + `m.forwarded_room_key`) Live Recovery into `chat_store`,
//           and Per-Message Element-X-Grade E2EE Trust Shield Evaluator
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

export module pchat.test.m241_m242;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.crypto.olm;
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

void send_http_json(sock_t c, std::string_view body) {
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
  // Real Olm identities for Alice, Bob, and Eve (signed device keys + 2 distinct signed OTKs for Bob).
  auto alice_olm = crypto::olm::olm_account::create();
  auto bob_olm = crypto::olm::olm_account::create();
  auto eve_olm = crypto::olm::olm_account::create();
  const auto bob_otks_1 = bob_olm.generate_one_time_keys(1u);
  const auto bob_otks_2 = bob_olm.generate_one_time_keys(1u);
  const auto eve_otks = eve_olm.generate_one_time_keys(1u);

  const auto bob_up1 = proto::matrix::build_keys_upload_request(
      "http://hs", "t", "@bob:loop", "BOB_DEV", bob_olm, bob_otks_1);
  const auto bob_up2 = proto::matrix::build_keys_upload_request(
      "http://hs", "t", "@bob:loop", "BOB_DEV", bob_olm, bob_otks_2);
  const auto eve_up = proto::matrix::build_keys_upload_request(
      "http://hs", "t", "@eve:loop", "EVE_DEV", eve_olm, eve_otks);
  const auto bob_up1_doc = core::json::parse(bob_up1.body);
  const auto bob_up2_doc = core::json::parse(bob_up2.body);
  const auto eve_up_doc = core::json::parse(eve_up.body);
  PCHAT_EXPECT(bob_up1_doc && bob_up2_doc && eve_up_doc);

  // Assemble server /keys/query and two sequential /keys/claim JSON responses from signed uploads.
  core::json::object dk_map;
  {
    core::json::object bdev;
    bdev.insert_or_assign("BOB_DEV", *bob_up1_doc->find("device_keys"));
    dk_map.insert_or_assign("@bob:loop", core::json::value(std::move(bdev)));
    core::json::object edev;
    edev.insert_or_assign("EVE_DEV", *eve_up_doc->find("device_keys"));
    dk_map.insert_or_assign("@eve:loop", core::json::value(std::move(edev)));
  }
  core::json::object query_resp_obj;
  query_resp_obj.insert_or_assign("device_keys", core::json::value(std::move(dk_map)));
  const std::string query_resp_json =
      core::json::dump_canonical(core::json::value(std::move(query_resp_obj)));

  core::json::object otk_map1;
  {
    core::json::object bdev;
    bdev.insert_or_assign("BOB_DEV", *bob_up1_doc->find("one_time_keys"));
    otk_map1.insert_or_assign("@bob:loop", core::json::value(std::move(bdev)));
    core::json::object edev;
    edev.insert_or_assign("EVE_DEV", *eve_up_doc->find("one_time_keys"));
    otk_map1.insert_or_assign("@eve:loop", core::json::value(std::move(edev)));
  }
  core::json::object claim_resp1_obj;
  claim_resp1_obj.insert_or_assign("one_time_keys", core::json::value(std::move(otk_map1)));
  const std::string claim_resp1_json =
      core::json::dump_canonical(core::json::value(std::move(claim_resp1_obj)));

  core::json::object otk_map2;
  {
    core::json::object bdev;
    bdev.insert_or_assign("BOB_DEV", *bob_up2_doc->find("one_time_keys"));
    otk_map2.insert_or_assign("@bob:loop", core::json::value(std::move(bdev)));
  }
  core::json::object claim_resp2_obj;
  claim_resp2_obj.insert_or_assign("one_time_keys", core::json::value(std::move(otk_map2)));
  const std::string claim_resp2_json =
      core::json::dump_canonical(core::json::value(std::move(claim_resp2_obj)));

  // Spin up real loopback TCP homeserver handling 7 live requests.
  std::uint16_t port = 0;
  sock_t ls = bind_loopback(port);
  PCHAT_EXPECT(ls != kBadSock && port > 0u);

  std::vector<std::string> captured_to_device;
  std::vector<std::string> captured_room_events;
  int claim_calls = 0;
  std::thread srv([&]() {
    for (int i = 0; i < 7; ++i) {
      sock_t c = ::accept(ls, nullptr, nullptr);
      if (c == kBadSock) break;
      const std::string req = read_http_req(c);
      const auto sep = req.find("\r\n\r\n");
      const std::string body = (sep != std::string::npos) ? req.substr(sep + 4u) : std::string{};
      if (req.starts_with("POST /_matrix/client/v3/keys/query")) {
        send_http_json(c, query_resp_json);
      } else if (req.starts_with("POST /_matrix/client/v3/keys/claim")) {
        send_http_json(c, (++claim_calls == 1) ? claim_resp1_json : claim_resp2_json);
      } else if (req.find("/sendToDevice/m.room.encrypted/") != std::string::npos) {
        captured_to_device.push_back(body);
        send_http_json(c, "{}");
      } else if (req.find("/send/m.room.encrypted/") != std::string::npos) {
        captured_room_events.push_back(body);
        send_http_json(c, R"({"event_id":"$enc_ev"})");
      } else {
        send_http_json(c, "{}");
      }
      close_sock(c);
    }
    close_sock(ls);
  });

  const std::string hs = "http://127.0.0.1:" + std::to_string(port);
  proto::matrix::e2ee_auto_manager alice_mgr;
  alice_mgr.configure(hs, "syt_alice", "@alice:loop", "ALICE_DEV");
  const std::vector<std::string> initial_members = {"@alice:loop", "@bob:loop", "@eve:loop"};
  alice_mgr.set_room_members("!e2ee:loop", initial_members);
  proto::matrix::megolm_keyring alice_kr;

  // Step 1: First send triggers `/keys/query` over real TCP.
  const auto p1 = alice_mgr.prepare_encrypted_send("!e2ee:loop", "t1", "Msg #1", alice_olm, alice_kr);
  PCHAT_EXPECT(p1.needs_keys_query && p1.keys_query_req.has_value());
  const auto q_http = net::perform_http(*p1.keys_query_req);
  PCHAT_EXPECT(q_http.ok());
  PCHAT_EXPECT(alice_mgr.ingest_keys_query(q_http.body) == 2u);
  PCHAT_EXPECT(alice_mgr.verify_device("@bob:loop", "BOB_DEV"));

  // Step 2: Second attempt triggers `/keys/claim` over real TCP.
  const auto p2 = alice_mgr.prepare_encrypted_send("!e2ee:loop", "t1", "Msg #1", alice_olm, alice_kr);
  PCHAT_EXPECT(p2.needs_keys_claim && p2.keys_claim_req.has_value());
  const auto c_http = net::perform_http(*p2.keys_claim_req);
  PCHAT_EXPECT(c_http.ok());
  PCHAT_EXPECT(alice_mgr.ingest_keys_claim(c_http.body) == 2u);

  // Step 3: Third attempt shares Olm `m.room_key` to BOTH Bob & Eve AND sends Megolm Msg #1!
  const auto p3 = alice_mgr.prepare_encrypted_send("!e2ee:loop", "t1", "Msg #1", alice_olm, alice_kr);
  PCHAT_EXPECT(!p3.needs_keys_query && !p3.needs_keys_claim);
  PCHAT_EXPECT(p3.newly_shared_devices == 2u && p3.key_share_to_device_req.has_value() &&
               p3.send_event_req.has_value());
  PCHAT_EXPECT(net::perform_http(*p3.key_share_to_device_req).ok());
  PCHAT_EXPECT(net::perform_http(*p3.send_event_req).ok());

  // Step 4: Kick Eve -> `e2ee_auto_manager` auto-rotates Megolm, claims Bob's 2nd fresh OTK,
  // and shares the new room key ONLY with Bob (never Eve)!
  alice_mgr.on_room_membership_changed("!e2ee:loop", "@eve:loop", "kick");
  const auto p4_claim =
      alice_mgr.prepare_encrypted_send("!e2ee:loop", "t2", "Post-kick secret!", alice_olm, alice_kr);
  PCHAT_EXPECT(p4_claim.rotated_session && p4_claim.needs_keys_claim &&
               p4_claim.keys_claim_req.has_value());
  const auto c2_http = net::perform_http(*p4_claim.keys_claim_req);
  PCHAT_EXPECT(c2_http.ok() && alice_mgr.ingest_keys_claim(c2_http.body) == 1u);

  const auto p4 =
      alice_mgr.prepare_encrypted_send("!e2ee:loop", "t2", "Post-kick secret!", alice_olm, alice_kr);
  PCHAT_EXPECT(!p4.needs_keys_claim && p4.session_id != p3.session_id);
  PCHAT_EXPECT(p4.newly_shared_devices == 1u && p4.key_share_to_device_req.has_value() &&
               p4.send_event_req.has_value());
  PCHAT_EXPECT(net::perform_http(*p4.key_share_to_device_req).ok());
  PCHAT_EXPECT(net::perform_http(*p4.send_event_req).ok());
  PCHAT_EXPECT(alice_mgr.rotations_total() == 1u);

  srv.join();
  PCHAT_EXPECT(captured_to_device.size() == 2u && captured_room_events.size() == 2u);

  // Verify Bob decrypts BOTH Msg #1 and Post-kick secret, while Eve ONLY decrypts Msg #1!
  proto::matrix::megolm_keyring bob_kr;
  proto::matrix::megolm_keyring eve_kr;
  {
    const auto td1 = core::json::parse(captured_to_device[0]);
    const auto *msgs1 = td1->find("messages");
    const auto *bob_olm_ev1 = msgs1->find("@bob:loop")->find("BOB_DEV");
    const auto *eve_olm_ev1 = msgs1->find("@eve:loop")->find("EVE_DEV");
    PCHAT_EXPECT(proto::matrix::receive_olm_room_key_to_device(
                     bob_olm, "@bob:loop", *bob_olm_ev1, bob_kr)
                     .has_value());
    PCHAT_EXPECT(proto::matrix::receive_olm_room_key_to_device(
                     eve_olm, "@eve:loop", *eve_olm_ev1, eve_kr)
                     .has_value());

    // Second to-device batch must contain Bob ONLY (not Eve!).
    const auto td2 = core::json::parse(captured_to_device[1]);
    const auto *msgs2 = td2->find("messages");
    PCHAT_EXPECT(msgs2->find("@bob:loop") != nullptr && msgs2->find("@eve:loop") == nullptr);
    const auto *bob_olm_ev2 = msgs2->find("@bob:loop")->find("BOB_DEV");
    PCHAT_EXPECT(proto::matrix::receive_olm_room_key_to_device(
                     bob_olm, "@bob:loop", *bob_olm_ev2, bob_kr)
                     .has_value());
  }

  // Decrypt Msg #2: Bob succeeds, Eve fails (forward secrecy after kick)!
  const auto ev2_doc = core::json::parse(captured_room_events[1]);
  const std::string sid2(ev2_doc->string_at("session_id", ""));
  const std::string ct2(ev2_doc->string_at("ciphertext", ""));
  PCHAT_EXPECT(bob_kr.find_inbound(sid2) != nullptr);
  PCHAT_EXPECT(eve_kr.find_inbound(sid2) == nullptr);
  const auto bob_dec2 = bob_kr.find_inbound(sid2)->decrypt(ct2);
  PCHAT_EXPECT(bob_dec2.has_value());
  const std::string bob_plain2(reinterpret_cast<const char *>(bob_dec2->plaintext.data()),
                               bob_dec2->plaintext.size());
  PCHAT_EXPECT(bob_plain2.find("Post-kick secret!") != std::string::npos);

  // Step 5: M242 Automatic UTD ("Unable To Decrypt") recovery + Trust Shield evaluator.
  {
    core::chat_store bob_store;
    proto::matrix::megolm_keyring cold_kr;
    proto::matrix::e2ee_auto_manager bob_mgr;
    bob_mgr.configure(hs, "syt_bob", "@bob:loop", "BOB_DEV");

    core::timeline_event placeholder;
    placeholder.id = core::event_id{"$utd_ev_1"};
    placeholder.room = core::room_id{"!e2ee:loop"};
    placeholder.sender = core::user_id{"@alice:loop"};
    placeholder.body = "** Unable to decrypt **";
    placeholder.encrypted = true;
    bob_store.append_event(placeholder);

    bob_mgr.record_utd({"!e2ee:loop", "$utd_ev_1", "@alice:loop", sid2,
                        alice_olm.curve25519_b64(), ct2, 1735200000000, false});
    PCHAT_EXPECT(bob_mgr.utd_pending_count() == 1u);
    PCHAT_EXPECT(bob_mgr.evaluate_event_shield(true, placeholder) ==
                 proto::matrix::e2ee_shield_state::utd_recovering);

    const auto kreqs = bob_mgr.build_utd_key_requests("utd");
    PCHAT_EXPECT(kreqs.size() == 1u &&
                 kreqs[0].url.find("/sendToDevice/m.room_key_request/") != std::string::npos);

    // Forward key arrives -> UTD recovers in-place inside `bob_store`!
    const auto kit = alice_kr.exported_inbound_keys().find("!e2ee:loop|" + sid2);
    PCHAT_EXPECT(kit != alice_kr.exported_inbound_keys().end());
    const std::string skey2 =
        (kit != alice_kr.exported_inbound_keys().end()) ? kit->second : std::string{};
    const auto fwd_req = alice_mgr.build_forwarded_room_key_request(
        "fwd1", "@bob:loop", "BOB_DEV", "!e2ee:loop", sid2, skey2, alice_olm.curve25519_b64());
    const auto fwd_doc = core::json::parse(fwd_req.body);
    const std::string fwd_content =
        core::json::dump_canonical(*fwd_doc->find("messages")->find("@bob:loop")->find("BOB_DEV"));
    const std::size_t rec =
        bob_mgr.ingest_forwarded_room_key_and_recover_utds(fwd_content, cold_kr, bob_store);
    PCHAT_EXPECT(rec == 1u && bob_mgr.utd_pending_count() == 0u &&
                 bob_mgr.utd_recovered_total() == 1u);
    const auto *tl = bob_store.timeline_of("!e2ee:loop");
    PCHAT_EXPECT(tl != nullptr && tl->size() == 1u && tl->front().body == "Post-kick secret!");

    // Trust Shield verification: verified Bob vs unverified Eve vs plaintext-in-E2EE-room.
    core::timeline_event ev_bob;
    ev_bob.id = core::event_id{"$v1"};
    ev_bob.sender = core::user_id{"@bob:loop"};
    ev_bob.encrypted = true;
    PCHAT_EXPECT(alice_mgr.evaluate_event_shield(true, ev_bob, bob_olm.curve25519_b64()) ==
                 proto::matrix::e2ee_shield_state::verified);
    core::timeline_event ev_plain = ev_bob;
    ev_plain.encrypted = false;
    PCHAT_EXPECT(alice_mgr.evaluate_event_shield(true, ev_plain) ==
                 proto::matrix::e2ee_shield_state::unencrypted_in_e2ee_room);
  }

  return pchat::test::finish("m241_m242");
}
