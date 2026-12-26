// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 269 + Milestone 270 (143rd Headless C++26 CTest Suite):
//   * M269: Live MSC3814 Dehydrated Device End-to-End Lifecycle over REAL Loopback TCP
//           (Olm account + OTKs encrypted in pickle -> `PUT /dehydrated_device` ->
//            Bob delivers Olm-3DH `m.room_key` + Megolm message while Alice has ZERO online
//            devices -> Alice logs in -> `GET /dehydrated_device` -> tamper rejection ->
//            rehydrate OTKs -> `POST /dehydrated_device/{id}/events` -> 0 UTD decrypt!)
//   * M270: Live MSC4244 MLS-Matrix Group E2EE Wire Engine over REAL Loopback TCP
//           (Ed25519-verified KeyPackage upload -> Epoch 1 Commit & Welcome to Bob+Eve ->
//            Application message decrypt -> Kick Eve Epoch 2 Commit & Bob Rekey ->
//            Bob decrypts Epoch 2 while kicked Eve is cryptographically locked out!)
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

export module pchat.test.m269_m270;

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
  std::uint16_t port = 0;
  sock_t ls = bind_loopback(port);
  PCHAT_EXPECT(ls != kBadSock && port > 0u);

  std::string stored_dehydrated;
  std::string queued_dehyd_olm_content;
  std::vector<std::string> stored_kps;
  std::vector<std::string> captured_welcomes;
  std::vector<std::string> captured_mls_msgs;
  std::size_t mls_commits_seen = 0;

  // Server handles 13 real loopback HTTP requests (4 MSC3814 + 9 MSC4244).
  std::thread srv([&]() {
    for (int i = 0; i < 13; ++i) {
      sock_t c = ::accept(ls, nullptr, nullptr);
      if (c == kBadSock) break;
      const std::string req = read_http_req(c);
      const auto sep = req.find("\r\n\r\n");
      const std::string body = (sep != std::string::npos) ? req.substr(sep + 4u) : std::string{};

      if (req.starts_with("PUT /_matrix/client/unstable/org.matrix.msc3814.v1/dehydrated_device")) {
        stored_dehydrated = body;
        write_json(c, R"({"device_id":"DEHYD_A"})");
      } else if (req.starts_with("GET /_matrix/client/unstable/org.matrix.msc3814.v1/dehydrated_device")) {
        write_json(c, stored_dehydrated);
      } else if (req.find("/dehydrated_device/DEHYD_A/events") != std::string::npos) {
        const std::string evs =
            R"({"next_batch":"dh_2","events":[{"type":"m.room.encrypted","sender":"@bob:loop","content":)" +
            queued_dehyd_olm_content + R"(}]})";
        write_json(c, evs);
      } else if (req.find("/sendToDevice/m.room.encrypted/") != std::string::npos) {
        const auto d = core::json::parse(body);
        const auto *oc = d->find("messages")->find("@alice:loop")->find("DEHYD_A");
        queued_dehyd_olm_content = core::json::dump_canonical(*oc);
        write_json(c, "{}");
      } else if (req.find("/mls/key_packages/") != std::string::npos) {
        stored_kps.push_back(body);
        write_json(c, "{}");
      } else if (req.find("/sendToDevice/org.matrix.msc4244.mls.welcome/") != std::string::npos) {
        captured_welcomes.push_back(body);
        write_json(c, "{}");
      } else if (req.find("/send/org.matrix.msc4244.mls.commit/") != std::string::npos) {
        ++mls_commits_seen;
        write_json(c, R"({"event_id":"$mls_c"})");
      } else if (req.find("/send/org.matrix.msc4244.mls.message/") != std::string::npos) {
        captured_mls_msgs.push_back(body);
        write_json(c, R"({"event_id":"$mls_m"})");
      } else {
        write_json(c, "{}");
      }
      close_sock(c);
    }
    close_sock(ls);
  });

  const std::string hs = "http://127.0.0.1:" + std::to_string(port);

  // 1. M269: MSC3814 Dehydrated Device End-to-End Offline E2EE Catchup over REAL TCP!
  {
    crypto::key32 msc3814_key{};
    crypto::random_bytes(msc3814_key);

    auto dehyd_acct = crypto::olm::olm_account::create();
    const auto dehyd_otks = dehyd_acct.generate_one_time_keys(2u);
    PCHAT_EXPECT(dehyd_otks.size() == 2u);
    const std::string dehyd_c25519_b64 = dehyd_acct.curve25519_b64();
    const std::string dehyd_ed25519_b64 = dehyd_acct.ed25519_b64();
    const crypto::key32 dehyd_pub = dehyd_acct.identity_x25519.public_key;
    const crypto::key32 dehyd_otk_pub = dehyd_acct.one_time_keys.begin()->second.public_key;

    const auto bundle =
        proto::matrix::encrypt_dehydrated_device_pickle("DEHYD_A", dehyd_acct, msc3814_key);
    PCHAT_EXPECT(net::perform_http(proto::matrix::build_put_dehydrated_device_request(
                                       hs, "tok_a", bundle, dehyd_acct, "@alice:loop"))
                     .ok());

    // Alice goes offline (0 devices). Bob shares a Megolm room key (at index 0) via Olm 3DH
    // to `DEHYD_A`, then encrypts the offline message!
    auto bob_olm = crypto::olm::olm_account::create();
    auto bob_meg = crypto::olm::megolm_outbound_session::create();
    const std::string sid = bob_meg.session_id();

    proto::matrix::key_share_recipient rec;
    rec.user_id = "@alice:loop";
    rec.device_id = "DEHYD_A";
    rec.curve25519_b64 = dehyd_c25519_b64;
    rec.ed25519_b64 = dehyd_ed25519_b64;
    rec.curve25519_pub = dehyd_pub;
    rec.one_time_key_pub = dehyd_otk_pub;
    rec.allowed_by_trust = true;
    const std::array<proto::matrix::key_share_recipient, 1> recips = {rec};
    const auto share_batch = proto::matrix::build_megolm_room_key_share_request(
        hs, "tok_b", "tx_dh_1", "@bob:loop", "BDEV", bob_olm, "!offline:loop", bob_meg, recips);
    PCHAT_EXPECT(net::perform_http(share_batch.request).ok());
    const std::string offline_ct = bob_meg.encrypt_text(
        R"({"type":"m.room.message","content":{"body":"Arrived while Alice had zero online devices!"}})");

    // Alice logs in on a brand-new device -> fetches dehydrated pickle -> verifies tamper check -> rehydrates!
    const auto get_dh =
        net::perform_http(proto::matrix::build_get_dehydrated_device_request(hs, "tok_a2"));
    const auto parsed_dh = proto::matrix::parse_dehydrated_device_response(get_dh);
    PCHAT_EXPECT(parsed_dh.has_value());

    auto tampered_dh = *parsed_dh;
    tampered_dh.ciphertext_b64[0] = (tampered_dh.ciphertext_b64[0] == 'A') ? 'B' : 'A';
    PCHAT_EXPECT(!proto::matrix::decrypt_dehydrated_device_pickle(tampered_dh, msc3814_key).has_value());

    auto rehydrated = proto::matrix::decrypt_dehydrated_device_pickle(*parsed_dh, msc3814_key);
    PCHAT_EXPECT(rehydrated.has_value() && rehydrated->one_time_keys.size() == 2u);

    const auto ev_http = net::perform_http(
        proto::matrix::build_dehydrated_device_events_request(hs, "tok_a2", parsed_dh->device_id));
    PCHAT_EXPECT(ev_http.ok());
    proto::matrix::megolm_keyring alice_kr;
    const auto cu = proto::matrix::ingest_dehydrated_to_device_events(
        *rehydrated, "@alice:loop", ev_http.body, alice_kr);
    PCHAT_EXPECT(cu.ok && cu.keys_imported == 1u && cu.next_batch == "dh_2");

    const auto *inb = alice_kr.find_inbound(sid);
    PCHAT_EXPECT(inb != nullptr);
    const auto dec = inb->decrypt(offline_ct);
    PCHAT_EXPECT(dec.has_value());
    const std::string pt(reinterpret_cast<const char *>(dec->plaintext.data()), dec->plaintext.size());
    PCHAT_EXPECT(pt.find("Arrived while Alice had zero online devices!") != std::string::npos);
  }

  // 2. M270: MSC4244 MLS-Matrix Group E2EE Wire Engine over REAL TCP (3 Members -> Kick Eve -> Epoch 2)!
  {
    auto alice_id = crypto::e2ee::mls_identity::generate("@alice:loop");
    auto bob_id = crypto::e2ee::mls_identity::generate("@bob:loop");
    auto eve_id = crypto::e2ee::mls_identity::generate("@eve:loop");
    const auto bob_kp = bob_id.make_key_package();
    const auto eve_kp = eve_id.make_key_package();

    PCHAT_EXPECT(net::perform_http(proto::matrix::build_mls_key_package_upload_request(
                                       hs, "tok_b", "@bob:loop", "BDEV", bob_kp))
                     .ok());
    PCHAT_EXPECT(net::perform_http(proto::matrix::build_mls_key_package_upload_request(
                                       hs, "tok_e", "@eve:loop", "EDEV", eve_kp))
                     .ok());
    PCHAT_EXPECT(stored_kps.size() == 2u);

    const auto parsed_bob_kp = proto::matrix::parse_mls_key_package_json(stored_kps[0]);
    const auto parsed_eve_kp = proto::matrix::parse_mls_key_package_json(stored_kps[1]);
    PCHAT_EXPECT(parsed_bob_kp.has_value() && parsed_eve_kp.has_value());

    // Alice creates MLS group `!mls:loop`, stages Bob + Eve, commits Epoch 1!
    auto alice_grp = crypto::e2ee::mls_group::create("!mls:loop", alice_id);
    PCHAT_EXPECT(alice_grp.stage_add(*parsed_bob_kp) && alice_grp.stage_add(*parsed_eve_kp));
    const auto c1 = alice_grp.commit();
    PCHAT_EXPECT(c1.ok && c1.new_epoch == 1u && c1.welcomes.size() == 2u);

    PCHAT_EXPECT(net::perform_http(proto::matrix::build_mls_welcome_to_device_request(
                                       hs, "tok_a", "w_b1", "@bob:loop", "BDEV", c1.welcomes[0]))
                     .ok());
    PCHAT_EXPECT(net::perform_http(proto::matrix::build_mls_welcome_to_device_request(
                                       hs, "tok_a", "w_e1", "@eve:loop", "EDEV", c1.welcomes[1]))
                     .ok());
    PCHAT_EXPECT(net::perform_http(proto::matrix::build_mls_commit_event_request(
                                       hs, "tok_a", "!mls:loop", "cm1", c1))
                     .ok());

    // Bob & Eve parse Welcome wire JSON and join Epoch 1!
    const auto wb_doc = core::json::parse(captured_welcomes[0]);
    const auto we_doc = core::json::parse(captured_welcomes[1]);
    const auto wb = proto::matrix::parse_mls_welcome_json(
        *wb_doc->find("messages")->find("@bob:loop")->find("BDEV"));
    const auto we = proto::matrix::parse_mls_welcome_json(
        *we_doc->find("messages")->find("@eve:loop")->find("EDEV"));
    PCHAT_EXPECT(wb.has_value() && we.has_value());

    auto bob_grp = crypto::e2ee::mls_group::join_from_welcome(*wb, bob_id, alice_grp.tree());
    auto eve_grp = crypto::e2ee::mls_group::join_from_welcome(*we, eve_id, alice_grp.tree());
    PCHAT_EXPECT(bob_grp.has_value() && eve_grp.has_value());

    // Epoch 1 Application Message over wire: BOTH Bob & Eve decrypt cleanly!
    const auto ct1 = alice_grp.encrypt_application("MLS Epoch 1 Hello!");
    PCHAT_EXPECT(net::perform_http(proto::matrix::build_mls_application_event_request(
                                       hs, "tok_a", "!mls:loop", "mm1", ct1))
                     .ok());
    const auto wire_ct1 = proto::matrix::parse_mls_application_json(captured_mls_msgs[0]);
    PCHAT_EXPECT(wire_ct1.has_value());
    PCHAT_EXPECT(bob_grp->decrypt_application(*wire_ct1) == "MLS Epoch 1 Hello!");
    PCHAT_EXPECT(eve_grp->decrypt_application(*wire_ct1) == "MLS Epoch 1 Hello!");

    // Kick Eve -> Commit Epoch 2 -> Export Epoch 2 Rekey Welcome for Bob ONLY!
    PCHAT_EXPECT(alice_grp.stage_remove("@eve:loop"));
    const auto c2 = alice_grp.commit();
    PCHAT_EXPECT(c2.ok && c2.new_epoch == 2u);
    const auto bob_rekey = alice_grp.export_welcome_for_member(*parsed_bob_kp);
    PCHAT_EXPECT(bob_rekey.has_value());
    PCHAT_EXPECT(net::perform_http(proto::matrix::build_mls_welcome_to_device_request(
                                       hs, "tok_a", "w_b2", "@bob:loop", "BDEV", *bob_rekey))
                     .ok());
    PCHAT_EXPECT(net::perform_http(proto::matrix::build_mls_commit_event_request(
                                       hs, "tok_a", "!mls:loop", "cm2", c2))
                     .ok());

    const auto wb2_doc = core::json::parse(captured_welcomes[2]);
    const auto wb2 = proto::matrix::parse_mls_welcome_json(
        *wb2_doc->find("messages")->find("@bob:loop")->find("BDEV"));
    PCHAT_EXPECT(wb2.has_value());
    auto bob_grp2 = crypto::e2ee::mls_group::join_from_welcome(*wb2, bob_id, alice_grp.tree());
    PCHAT_EXPECT(bob_grp2.has_value() && bob_grp2->epoch() == 2u);

    // Epoch 2 Post-Kick Secret: Bob decrypts cleanly, kicked Eve is CRYPTOGRAPHICALLY LOCKED OUT!
    const auto ct2 = alice_grp.encrypt_application("MLS Epoch 2 Post-Kick Secret!");
    PCHAT_EXPECT(net::perform_http(proto::matrix::build_mls_application_event_request(
                                       hs, "tok_a", "!mls:loop", "mm2", ct2))
                     .ok());
    const auto wire_ct2 = proto::matrix::parse_mls_application_json(captured_mls_msgs[1]);
    PCHAT_EXPECT(wire_ct2.has_value());
    PCHAT_EXPECT(bob_grp2->decrypt_application(*wire_ct2) == "MLS Epoch 2 Post-Kick Secret!");
    PCHAT_EXPECT(!eve_grp->decrypt_application(*wire_ct2).has_value());

    // Register in `runtime_state::mls_matrix` & verify `/mls-matrix`, `/doctor`, and C ABI!
    core::chat_store chat;
    runtime::runtime_state rt;
    rt.mls_matrix.register_group("!mls:loop", std::move(alice_grp));
    rt.mls_matrix.record_dehydrated_rehydration(1u);
    rt.mls_matrix.record_mls_tx();
    runtime::live_worker worker;
    wm::workspace_manager wmm;
    const auto cmd = runtime::handle_slash_command(
        "/mls-matrix", core::room_id{"!mls:loop"}, chat, rt, worker, &wmm);
    PCHAT_EXPECT(cmd.handled && cmd.message.find("\"mls_groups\":1") != std::string::npos &&
                 cmd.message.find("\"dehydrated_keys_recovered\":1") != std::string::npos);
    const std::string doc = rt.run_doctor_diagnostics(chat, &wmm);
    PCHAT_EXPECT(doc.find("\"mls_matrix_groups\":1") != std::string::npos);

    pchat_ios_engine_init();
    const std::string dj = pchat_ios_dehydrated_mls_json();
    PCHAT_EXPECT(dj.find("\"mls_groups\":") != std::string::npos);
  }

  srv.join();
  PCHAT_EXPECT(mls_commits_seen == 2u && captured_welcomes.size() == 3u &&
               captured_mls_msgs.size() == 2u);
  return pchat::test::finish("m269_m270");
}
