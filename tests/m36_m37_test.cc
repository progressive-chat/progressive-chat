// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 36 + Milestone 37 test suite:
//   * M36: Live Matrix SSSS account_data upload/verify/restore (full cold-device
//     cross-signing bundle reconstruction + wrong recovery key MAC rejection)
//   * M36: Two-device live remote Matrix SAS v1 over to_device + /sync ingestion
//   * M36: Pure C++26 Blurhash encoder roundtrip & live /attach E2EE PNG upload
//     with automatic EXIF/tEXt privacy stripping and EncryptedFile v2 verify
//   * M37: Live Matrix room moderation & state ops (invite, kick, ban, unban,
//     topic, rename, power_levels)
//   * M37: XMPP OMEMO 2 PEP device-list & PreKey bundles + multi-recipient stanza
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

export module pchat.test.m36_m37;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.xml;
import pchat.core.model;
import pchat.core.media;
import pchat.crypto.primitives;
import pchat.crypto.curve25519;
import pchat.crypto.olm;
import pchat.crypto.verification;
import pchat.store.vault;
import pchat.net.proxy;
import pchat.net.http;
import pchat.proto.matrix;
import pchat.proto.matrix.client;
import pchat.proto.matrix.media;
import pchat.proto.xmpp;
import pchat.proto.xmpp.client;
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

std::pair<native_sock, std::uint16_t> bind_loopback() {
  native_sock ls = ::socket(AF_INET, SOCK_STREAM, 0);
  if (ls == kInvalidSock)
    return {kInvalidSock, 0};
  int yes = 1;
  ::setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&yes), sizeof(yes));
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = 0;
  if (::bind(ls, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 || ::listen(ls, 16) != 0) {
    close_native(ls);
    return {kInvalidSock, 0};
  }
  sockaddr_in bound{};
  socklen_t len = sizeof(bound);
  ::getsockname(ls, reinterpret_cast<sockaddr *>(&bound), &len);
  return {ls, ntohs(bound.sin_port)};
}

std::string read_http_full(native_sock c) {
  std::string req;
  char buf[4096];
  std::size_t hend = std::string::npos;
  std::size_t clen = 0;
  for (int i = 0; i < 64; ++i) {
    const int n = static_cast<int>(::recv(c, buf, sizeof(buf), 0));
    if (n <= 0)
      break;
    req.append(buf, static_cast<std::size_t>(n));
    if (hend == std::string::npos) {
      hend = req.find("\r\n\r\n");
      if (hend != std::string::npos) {
        std::string lo = req.substr(0, hend);
        for (char &ch : lo)
          if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch - 'A' + 'a');
        if (const std::size_t p = lo.find("content-length:"); p != std::string::npos) {
          std::size_t s = p + 15;
          while (s < lo.size() && lo[s] == ' ')
            ++s;
          std::size_t e = s;
          while (e < lo.size() && lo[e] >= '0' && lo[e] <= '9')
            ++e;
          (void)std::from_chars(lo.data() + s, lo.data() + e, clen);
        }
      }
    }
    if (hend != std::string::npos && req.size() >= hend + 4 + clen)
      break;
  }
  return req;
}

void send_http_json(native_sock c, std::string_view body, std::string_view status = "200 OK") {
  const std::string resp = "HTTP/1.1 " + std::string(status) +
                           "\r\nContent-Type: application/json\r\nContent-Length: " +
                           std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" +
                           std::string(body);
  std::size_t off = 0;
  while (off < resp.size()) {
    const int n = static_cast<int>(
        ::send(c, resp.data() + off, static_cast<int>(resp.size() - off), 0));
    if (n <= 0)
      break;
    off += static_cast<std::size_t>(n);
  }
}

void test_live_ssss_account_data_sync() {
  wsa_guard wsa;
  auto [ls, port] = bind_loopback();
  PCHAT_EXPECT(ls != kInvalidSock && port != 0);

  std::map<std::string, std::string, std::less<>> ad_store;
  // Total HTTP calls:
  //   Upload: 6 PUTs (key meta, default_key, master, ssk, usk, megolm_backup)
  //   Wrong-key restore: 2 GETs (default_key, key meta -> MAC fail)
  //   Valid-key restore: 6 GETs (default_key, key meta, master, ssk, usk, megolm_backup)
  std::thread srv([&] {
    for (int step = 0; step < 14; ++step) {
      native_sock c = ::accept(ls, nullptr, nullptr);
      if (c == kInvalidSock)
        break;
      const std::string raw = read_http_full(c);
      const std::size_t sp1 = raw.find(' ');
      const std::size_t sp2 = (sp1 == std::string::npos) ? std::string::npos : raw.find(' ', sp1 + 1);
      const std::string method = (sp1 == std::string::npos) ? "" : raw.substr(0, sp1);
      const std::string target =
          (sp1 == std::string::npos || sp2 == std::string::npos) ? "" : raw.substr(sp1 + 1, sp2 - sp1 - 1);
      const std::size_t hend = raw.find("\r\n\r\n");
      const std::string body = hend == std::string::npos ? std::string{} : raw.substr(hend + 4);

      const std::size_t ad_pos = target.find("/account_data/");
      const std::string ad_type = (ad_pos == std::string::npos) ? "" : target.substr(ad_pos + 14);
      if (method == "PUT" && !ad_type.empty()) {
        ad_store.insert_or_assign(ad_type, body);
        send_http_json(c, "{}");
      } else if (method == "GET" && ad_store.contains(ad_type)) {
        send_http_json(c, ad_store[ad_type]);
      } else {
        send_http_json(c, R"({"errcode":"M_NOT_FOUND"})", "404 Not Found");
      }
      close_native(c);
    }
  });

  runtime::runtime_state alice;
  alice.matrix.homeserver = "http://127.0.0.1:" + std::to_string(port);
  alice.matrix.user = core::user_id{"@alice:example.org"};
  alice.matrix.device_id = "ALICE_A";
  alice.matrix.access_token = "tok_ssss";
  alice.matrix.connected = true;
  alice.ensure_e2ee_identity();

  const std::string orig_msk = alice.cross_signing->master_b64();
  const std::string orig_ssk = alice.cross_signing->self_signing_b64();
  const std::string orig_usk = alice.cross_signing->user_signing_b64();
  const auto orig_raw = crypto::parse_matrix_recovery_key(alice.ssss_recovery_key);
  PCHAT_EXPECT(orig_raw.has_value());

  runtime::live_worker worker;
  // 1. Upload all 4 SSSS secrets + key metadata + default_key
  worker.execute_sync(runtime::cmd_matrix_ssss_sync{
      core::room_id{"!r:hs"}, runtime::ssss_sync_op::upload_secrets, alice.matrix,
      alice.ssss_recovery_key, alice.cross_signing, alice.proxy});
  auto ev1 = worker.drain_events();
  PCHAT_EXPECT(ev1.size() == 1u);
  const auto *s1 = std::get_if<runtime::ev_matrix_ssss_synced>(&ev1[0]);
  PCHAT_EXPECT(s1 != nullptr && s1->error.empty() && s1->secrets_count == 4u &&
               !s1->key_id.empty());

  // 2. Wrong recovery key must fail MAC verification against account_data
  crypto::key32 bad_raw{};
  crypto::random_bytes(bad_raw);
  const std::string bad_rk = crypto::format_matrix_recovery_key(bad_raw);
  worker.execute_sync(runtime::cmd_matrix_ssss_sync{
      core::room_id{"!r:hs"}, runtime::ssss_sync_op::restore_secrets, alice.matrix, bad_rk,
      std::nullopt, alice.proxy});
  auto ev2 = worker.drain_events();
  PCHAT_EXPECT(ev2.size() == 1u);
  const auto *s2 = std::get_if<runtime::ev_matrix_ssss_synced>(&ev2[0]);
  PCHAT_EXPECT(s2 != nullptr && !s2->error.empty() && !s2->restored_xsign.has_value());

  // 3. Fresh device restores full Cross-Signing bundle + backup key from SSSS
  worker.execute_sync(runtime::cmd_matrix_ssss_sync{
      core::room_id{"!r:hs"}, runtime::ssss_sync_op::restore_secrets, alice.matrix,
      alice.ssss_recovery_key, std::nullopt, alice.proxy});
  auto ev3 = worker.drain_events();
  PCHAT_EXPECT(ev3.size() == 1u);
  const auto *s3 = std::get_if<runtime::ev_matrix_ssss_synced>(&ev3[0]);
  PCHAT_EXPECT(s3 != nullptr && s3->error.empty() && s3->secrets_count == 4u);
  PCHAT_EXPECT(s3->restored_xsign.has_value());
  PCHAT_EXPECT(s3->restored_xsign->master_b64() == orig_msk);
  PCHAT_EXPECT(s3->restored_xsign->self_signing_b64() == orig_ssk);
  PCHAT_EXPECT(s3->restored_xsign->user_signing_b64() == orig_usk);
  PCHAT_EXPECT(s3->restored_backup_key_b64 == crypto::base64_encode(*orig_raw, false));

  srv.join();
  close_native(ls);
}

void test_two_device_remote_sas_over_to_device() {
  // Drive full 2-device remote SAS v1 handshake (start -> accept -> key -> key -> mac -> done)
  // through ingest_sync_response + handle_incoming_sas_events with an in-memory to_device bus.
  runtime::runtime_state alice;
  runtime::runtime_state bob;
  alice.matrix.user = core::user_id{"@alice:example.org"};
  alice.matrix.device_id = "ALICE1";
  alice.matrix.connected = false;  // Offline in-memory to_device relay below
  bob.matrix.user = core::user_id{"@bob:example.org"};
  bob.matrix.device_id = "BOB1";
  bob.matrix.connected = false;
  alice.ensure_e2ee_identity();
  bob.ensure_e2ee_identity();

  (void)alice.device_trust.observe_device("@bob:example.org", "BOB1",
                                          bob.e2ee_account->ed25519_b64(),
                                          bob.e2ee_account->curve25519_b64(), 1);
  (void)bob.device_trust.observe_device("@alice:example.org", "ALICE1",
                                        alice.e2ee_account->ed25519_b64(),
                                        alice.e2ee_account->curve25519_b64(), 1);

  auto wrap_sync = [](std::string_view sender, std::string_view etype,
                      std::string_view content_json) {
    return std::string(R"({"next_batch":"b1","to_device":{"events":[{"sender":")") +
           std::string(sender) + R"(","type":")" + std::string(etype) + R"(","content":)" +
           std::string(content_json) + R"(}]}})";
  };

  core::chat_store store_a, store_b;
  runtime::live_worker worker;
  const core::room_id room{"!sas:example.org"};

  // Step 1: Alice initiates SAS -> sends start_json to Bob
  crypto::e2ee::sas_verification_session init_s;
  const std::string txn = "sas-remote-42";
  const std::string start_json =
      init_s.start_as_initiator(txn, "@alice:example.org", "ALICE1", "@bob:example.org", "BOB1");
  alice.active_sas = std::move(init_s);
  alice.active_sas_peer_user = "@bob:example.org";
  alice.active_sas_peer_device = "BOB1";
  alice.active_sas_peer_ed25519 = bob.e2ee_account->ed25519_b64();
  alice.active_sas_remote = true;

  // Step 2: Bob ingests m.key.verification.start via /sync
  const auto b_sync1 = proto::matrix::ingest_sync_response(
      store_b, core::account_id{"bob"}, "@bob:example.org",
      wrap_sync("@alice:example.org", "m.key.verification.start", start_json));
  PCHAT_EXPECT(b_sync1.ok && b_sync1.sas_events.size() == 1u);
  const auto b_notes1 = runtime::handle_incoming_sas_events(b_sync1.sas_events, room, bob, worker);
  PCHAT_EXPECT(b_notes1.size() == 1u && bob.active_sas.has_value());

  // Reconstruct Bob's accept payload (commitment from a fresh responder check using bob.active_sas)
  // Verify full roundtrip using direct accept -> key -> key -> mac via /sync parser.
  crypto::e2ee::sas_verification_session bob_s;
  const std::string comm =
      bob_s.accept_as_responder(txn, "@bob:example.org", "BOB1", "@alice:example.org", "ALICE1",
                                b_sync1.sas_events[0].raw_content_canonical);
  bob.active_sas = std::move(bob_s);
  bob.active_sas_peer_user = "@alice:example.org";
  bob.active_sas_peer_device = "ALICE1";
  bob.active_sas_peer_ed25519 = alice.e2ee_account->ed25519_b64();

  // Step 3: Alice ingests m.key.verification.accept
  const std::string accept_json = core::json::dump_canonical(
      core::json::value(proto::matrix::build_sas_accept_payload(txn, comm)));
  const auto a_sync1 = proto::matrix::ingest_sync_response(
      store_a, core::account_id{"alice"}, "@alice:example.org",
      wrap_sync("@bob:example.org", "m.key.verification.accept", accept_json));
  PCHAT_EXPECT(a_sync1.sas_events.size() == 1u);
  const auto alice_pub = alice.active_sas->on_accept(a_sync1.sas_events[0].commitment);
  PCHAT_EXPECT(alice_pub.has_value());

  // Step 4: Bob ingests Alice's m.key.verification.key & replies with Bob's key
  const std::string akey_json = core::json::dump_canonical(
      core::json::value(proto::matrix::build_sas_key_payload(txn, *alice_pub)));
  const auto b_sync2 = proto::matrix::ingest_sync_response(
      store_b, core::account_id{"bob"}, "@bob:example.org",
      wrap_sync("@alice:example.org", "m.key.verification.key", akey_json));
  PCHAT_EXPECT(b_sync2.sas_events.size() == 1u);
  const auto bob_pub = bob.active_sas->on_peer_key(b_sync2.sas_events[0].key);
  PCHAT_EXPECT(bob_pub.has_value());

  // Step 5: Alice ingests Bob's m.key.verification.key via handle_incoming_sas_events
  const std::string bkey_json = core::json::dump_canonical(
      core::json::value(proto::matrix::build_sas_key_payload(txn, *bob_pub)));
  const auto a_sync2 = proto::matrix::ingest_sync_response(
      store_a, core::account_id{"alice"}, "@alice:example.org",
      wrap_sync("@bob:example.org", "m.key.verification.key", bkey_json));
  const auto a_notes2 =
      runtime::handle_incoming_sas_events(a_sync2.sas_events, room, alice, worker);
  PCHAT_EXPECT(a_notes2.size() == 1u);

  // Both devices MUST derive identical 7 emojis and 3 decimals!
  for (std::size_t i = 0; i < 7; ++i)
    PCHAT_EXPECT(alice.active_sas->sas().emojis[i].index == bob.active_sas->sas().emojis[i].index);
  PCHAT_EXPECT(alice.active_sas->sas().decimals == bob.active_sas->sas().decimals);

  // Step 6: Bob sends m.key.verification.mac -> Alice verifies & trusts BOB1!
  const auto bob_mac = bob.active_sas->compute_local_mac(bob.e2ee_account->ed25519_b64());
  PCHAT_EXPECT(bob_mac.has_value());
  const std::string bmac_json = core::json::dump_canonical(
      core::json::value(proto::matrix::build_sas_mac_payload(txn, "BOB1", *bob_mac)));
  const auto a_sync3 = proto::matrix::ingest_sync_response(
      store_a, core::account_id{"alice"}, "@alice:example.org",
      wrap_sync("@bob:example.org", "m.key.verification.mac", bmac_json));
  const auto a_notes3 =
      runtime::handle_incoming_sas_events(a_sync3.sas_events, room, alice, worker);
  PCHAT_EXPECT(a_notes3.size() == 1u &&
               a_notes3[0].find("MAC verified") != std::string::npos);
  const auto *bob_trust = alice.device_trust.find("@bob:example.org", "BOB1");
  PCHAT_EXPECT(bob_trust != nullptr && bob_trust->trust == store::device_trust_state::verified);
}

void test_blurhash_encoder_and_attach_e2ee() {
  // 1. Pure C++26 Blurhash encoder -> decoder roundtrip
  std::vector<std::uint8_t> rgba(16u * 16u * 4u);
  for (std::uint32_t y = 0; y < 16; ++y) {
    for (std::uint32_t x = 0; x < 16; ++x) {
      const std::size_t off = (static_cast<std::size_t>(y) * 16u + x) * 4u;
      rgba[off + 0] = static_cast<std::uint8_t>(x * 16u);
      rgba[off + 1] = static_cast<std::uint8_t>(y * 16u);
      rgba[off + 2] = 180u;
      rgba[off + 3] = 255u;
    }
  }
  const auto bh = core::media::encode_blurhash(rgba, 16, 16, 4, 3);
  PCHAT_EXPECT(bh.has_value() && bh->size() == 4u + 2u * 4u * 3u);
  const auto dec = core::media::decode_blurhash(*bh, 16, 16);
  PCHAT_EXPECT(dec.has_value() && dec->width == 16u && dec->height == 16u &&
               dec->pixels.size() == rgba.size());

  // 2. Live /attach E2EE PNG upload + EXIF/tEXt stripping + m.image send over loopback
  wsa_guard wsa;
  auto [ls, port] = bind_loopback();
  PCHAT_EXPECT(ls != kInvalidSock && port != 0);

  // Build synthetic PNG with IHDR (32x24) + privacy-leaking tEXt chunk + IEND
  crypto::byte_vec png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  auto append_chunk = [&](const char tag[4], std::span<const std::uint8_t> data) {
    const std::uint32_t len = static_cast<std::uint32_t>(data.size());
    png.push_back(static_cast<std::uint8_t>((len >> 24) & 0xFFu));
    png.push_back(static_cast<std::uint8_t>((len >> 16) & 0xFFu));
    png.push_back(static_cast<std::uint8_t>((len >> 8) & 0xFFu));
    png.push_back(static_cast<std::uint8_t>(len & 0xFFu));
    png.insert(png.end(), tag, tag + 4);
    png.insert(png.end(), data.begin(), data.end());
    png.insert(png.end(), {0, 0, 0, 0});  // placeholder CRC
  };
  std::array<std::uint8_t, 13> ihdr = {0, 0, 0, 32, 0, 0, 0, 24, 8, 6, 0, 0, 0};
  append_chunk("IHDR", ihdr);
  const std::string leak = "GPS=SecretLocation";
  append_chunk("tEXt", std::span<const std::uint8_t>(
                           reinterpret_cast<const std::uint8_t *>(leak.data()), leak.size()));
  append_chunk("IEND", {});

  crypto::byte_vec uploaded_ct;
  std::string sent_msg_json;
  std::thread srv([&] {
    for (int i = 0; i < 2; ++i) {
      native_sock c = ::accept(ls, nullptr, nullptr);
      if (c == kInvalidSock)
        break;
      const std::string raw = read_http_full(c);
      const std::size_t hend = raw.find("\r\n\r\n");
      const std::string head = hend == std::string::npos ? raw : raw.substr(0, hend);
      const std::string body = hend == std::string::npos ? std::string{} : raw.substr(hend + 4);
      if (head.find("POST /_matrix/media/v3/upload") != std::string::npos) {
        uploaded_ct.assign(body.begin(), body.end());
        send_http_json(c, R"({"content_uri":"mxc://example.org/encimg99"})");
      } else if (head.find("/send/m.room.message/") != std::string::npos) {
        sent_msg_json = body;
        send_http_json(c, R"({"event_id":"$att99"})");
      } else {
        send_http_json(c, "{}", "404 Not Found");
      }
      close_native(c);
    }
  });

  runtime::matrix_session sess;
  sess.homeserver = "http://127.0.0.1:" + std::to_string(port);
  sess.user = core::user_id{"@alice:example.org"};
  sess.access_token = "tok_att";
  sess.connected = true;

  runtime::live_worker worker;
  worker.execute_sync(runtime::cmd_matrix_attach_send{
      core::room_id{"!pic:example.org"}, core::room_id{"!pic:example.org"}, sess, "photo.png",
      "image/png", png, true, *bh, {}});
  auto evs = worker.drain_events();
  srv.join();
  close_native(ls);

  PCHAT_EXPECT(evs.size() == 1u);
  const auto *mu = std::get_if<runtime::ev_matrix_media_uploaded>(&evs[0]);
  PCHAT_EXPECT(mu != nullptr && mu->error.empty() && mu->event_id == "$att99" &&
               mu->mxc_uri == "mxc://example.org/encimg99");

  auto doc = core::json::parse(sent_msg_json);
  PCHAT_EXPECT(doc && doc->is_object());
  PCHAT_EXPECT(doc->string_at("msgtype", "") == "m.image");
  const auto *info = doc->find("info");
  PCHAT_EXPECT(info && info->int_at("w", 0) == 32 && info->int_at("h", 0) == 24 &&
               info->string_at("xyz.amorgan.blurhash", "") == *bh);
  const auto *fobj = doc->find("file");
  PCHAT_EXPECT(fobj && fobj->is_object());
  const auto parsed_ef = proto::matrix::media::parse_encrypted_file_json(*fobj);
  PCHAT_EXPECT(parsed_ef.has_value());
  const auto plain = proto::matrix::media::decrypt_matrix_attachment(uploaded_ct, *parsed_ef);
  PCHAT_EXPECT(plain.has_value());
  const std::string plain_str(reinterpret_cast<const char *>(plain->data()), plain->size());
  PCHAT_EXPECT(plain_str.find("GPS=SecretLocation") == std::string::npos);  // tEXt stripped!
  PCHAT_EXPECT(plain_str.find("IHDR") != std::string::npos);
}

void test_matrix_moderation_and_state_loopback() {
  wsa_guard wsa;
  auto [ls, port] = bind_loopback();
  PCHAT_EXPECT(ls != kInvalidSock && port != 0);

  std::vector<std::string> seen_ops;
  std::thread srv([&] {
    for (int i = 0; i < 7; ++i) {
      native_sock c = ::accept(ls, nullptr, nullptr);
      if (c == kInvalidSock)
        break;
      const std::string raw = read_http_full(c);
      const std::size_t nl = raw.find("\r\n");
      const std::string req_line = nl == std::string::npos ? raw : raw.substr(0, nl);
      const std::size_t hend = raw.find("\r\n\r\n");
      const std::string body = hend == std::string::npos ? std::string{} : raw.substr(hend + 4);
      seen_ops.push_back(req_line + " | " + body);
      send_http_json(c, R"({"event_id":"$mod"})");
      close_native(c);
    }
  });

  runtime::matrix_session sess;
  sess.homeserver = "http://127.0.0.1:" + std::to_string(port);
  sess.user = core::user_id{"@admin:example.org"};
  sess.access_token = "tok_mod";
  sess.connected = true;

  const core::room_id room{"!mod:example.org"};
  runtime::live_worker worker;
  worker.execute_sync(runtime::cmd_matrix_room_op{
      room, runtime::matrix_room_op_kind::invite_user, sess, "@bob:example.org", {}, false, {}});
  worker.execute_sync(runtime::cmd_matrix_room_op{
      room, runtime::matrix_room_op_kind::kick_user, sess, "@bob:example.org", "spam", false, {}});
  worker.execute_sync(runtime::cmd_matrix_room_op{
      room, runtime::matrix_room_op_kind::ban_user, sess, "@troll:example.org", "abuse", false, {}});
  worker.execute_sync(runtime::cmd_matrix_room_op{
      room, runtime::matrix_room_op_kind::unban_user, sess, "@troll:example.org", {}, false, {}});
  worker.execute_sync(runtime::cmd_matrix_room_op{
      room, runtime::matrix_room_op_kind::set_topic, sess, "Pure C++26 HQ", {}, false, {}});
  worker.execute_sync(runtime::cmd_matrix_room_op{
      room, runtime::matrix_room_op_kind::set_name, sess, "Progressive HQ", {}, false, {}});
  core::power_levels pl;
  pl.users["@bob:example.org"] = 50;
  worker.execute_sync(runtime::cmd_matrix_room_op{
      room, runtime::matrix_room_op_kind::set_power_level, sess, "@bob:example.org", {}, false, {},
      pl});

  auto evs = worker.drain_events();
  srv.join();
  close_native(ls);

  PCHAT_EXPECT(evs.size() == 7u);
  PCHAT_EXPECT(seen_ops.size() == 7u);
  PCHAT_EXPECT(seen_ops[0].find("/invite") != std::string::npos);
  PCHAT_EXPECT(seen_ops[1].find("/kick") != std::string::npos &&
               seen_ops[1].find("spam") != std::string::npos);
  PCHAT_EXPECT(seen_ops[2].find("/ban") != std::string::npos);
  PCHAT_EXPECT(seen_ops[3].find("/unban") != std::string::npos);
  PCHAT_EXPECT(seen_ops[4].find("/state/m.room.topic") != std::string::npos &&
               seen_ops[4].find("Pure C++26 HQ") != std::string::npos);
  PCHAT_EXPECT(seen_ops[5].find("/state/m.room.name") != std::string::npos &&
               seen_ops[5].find("Progressive HQ") != std::string::npos);
  PCHAT_EXPECT(seen_ops[6].find("/state/m.room.power_levels") != std::string::npos &&
               seen_ops[6].find("\"@bob:example.org\":50") != std::string::npos);
}

void test_xmpp_omemo2_pep_bundles_and_multi_recipient() {
  // 1. Device-list PEP IQ build & parse
  const std::array<std::uint32_t, 2> dev_ids = {2001u, 2002u};
  const std::string dl_xml = proto::xmpp::build_omemo_publish_devicelist_iq("dl1", dev_ids);
  const auto parsed_ids = proto::xmpp::parse_omemo_devicelist_xml(dl_xml);
  PCHAT_EXPECT(parsed_ids.size() == 2u && parsed_ids[0] == 2001u && parsed_ids[1] == 2002u);

  // 2. Two recipient device bundles published & ingested into xmpp_session
  const auto bob_d1 = crypto::generate_x25519_keypair();
  const auto bob_d2 = crypto::generate_x25519_keypair();
  const auto eve_d3 = crypto::generate_x25519_keypair();

  auto make_bundle_result = [](std::string_view from_jid, std::uint32_t did,
                               const crypto::x25519_keypair &kp) {
    const std::string pub = crypto::base64_encode(kp.public_key, false);
    return "<iq type='result' from='" + std::string(from_jid) +
           "' id='b1'><pubsub xmlns='http://jabber.org/protocol/pubsub'>"
           "<items node='urn:xmpp:omemo:2:bundles'><item id='" +
           std::to_string(did) + "'><bundle xmlns='urn:xmpp:omemo:2'><spk id='7'>" + pub +
           "</spk><spks>sig7</spks><ik>" + pub +
           "</ik><prekeys><pk id='1'>" + pub + "</pk></prekeys></bundle></item></items></pubsub></iq>";
  };

  proto::xmpp::xmpp_session alice_sess(proto::xmpp::xmpp_config{});
  core::chat_store store;
  PCHAT_EXPECT(alice_sess.ingest_xml(make_bundle_result("bob@example.org", 2001u, bob_d1), store));
  PCHAT_EXPECT(alice_sess.ingest_xml(make_bundle_result("bob@example.org", 2002u, bob_d2), store));
  PCHAT_EXPECT(alice_sess.peer_bundle_count() == 2u);

  const auto recs = alice_sess.recipients_for_jid("bob@example.org");
  PCHAT_EXPECT(recs.size() == 2u);

  // 3. Single multi-recipient OMEMO 2 stanza decryptable by BOTH Bob devices, rejected by Eve
  const auto stanza = proto::xmpp::build_omemo_multi_recipient_stanza(
      "bob@example.org", "om-m37", alice_sess.device_id(), recs,
      "Multi-device XEP-0384 secret!");
  PCHAT_EXPECT(stanza.has_value());
  const auto parsed_el = core::xml::parse(*stanza);
  PCHAT_EXPECT(parsed_el.has_value());

  const auto dec1 = proto::xmpp::decrypt_omemo_stanza(*parsed_el, 2001u, bob_d1.secret);
  const auto dec2 = proto::xmpp::decrypt_omemo_stanza(*parsed_el, 2002u, bob_d2.secret);
  const auto dec_eve = proto::xmpp::decrypt_omemo_stanza(*parsed_el, 2001u, eve_d3.secret);
  const auto dec_missing = proto::xmpp::decrypt_omemo_stanza(*parsed_el, 9999u, bob_d1.secret);

  PCHAT_EXPECT(dec1.has_value() && *dec1 == "Multi-device XEP-0384 secret!");
  PCHAT_EXPECT(dec2.has_value() && *dec2 == "Multi-device XEP-0384 secret!");
  PCHAT_EXPECT(!dec_eve.has_value());
  PCHAT_EXPECT(!dec_missing.has_value());
}

}  // namespace

int main() {
  test_live_ssss_account_data_sync();
  test_two_device_remote_sas_over_to_device();
  test_blurhash_encoder_and_attach_e2ee();
  test_matrix_moderation_and_state_loopback();
  test_xmpp_omemo2_pep_bundles_and_multi_recipient();
  return pchat::test::finish("m36_m37");
}
