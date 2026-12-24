// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 34 + Milestone 35 test suite:
//   * M34: Matrix Server-Side Key Backup (m.megolm_backup.v1.curve25519-aes-sha2
//     crypto + live loopback /room_keys/version & /room_keys/keys upload/restore
//     + wrong-key rejection)
//   * M34: Live Cross-Signing Bootstrap (/keys/device_signing/upload +
//     /keys/signatures/upload with full Ed25519 canonical signature verification)
//   * M34: Multi-Account Switcher hub (entries() + per-account Tor/SOCKS5/Direct switching)
//   * M35: Agent Session Context Compaction (compact_conversation_turns + /compact)
//   * M35: Encrypted PCV1 Vault v3 cold-restart persistence of Hermes memory,
//     skills, backup version, and append-only session_log with post-restart /fork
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

export module pchat.test.m34_m35;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.crypto.curve25519;
import pchat.crypto.olm;
import pchat.crypto.verification;
import pchat.store.vault;
import pchat.net.proxy;
import pchat.net.http;
import pchat.proto.matrix;
import pchat.proto.matrix.client;
import pchat.agent.harness;
import pchat.agent.wire;
import pchat.agent.cordis;
import pchat.agent.protocols;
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
  if (::bind(ls, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 || ::listen(ls, 8) != 0) {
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

void test_key_backup_crypto() {
  crypto::key32 raw_secret{};
  crypto::random_bytes(raw_secret);
  const auto kp = crypto::e2ee::megolm_backup_keypair_from_secret(raw_secret);
  const std::string payload = R"({"algorithm":"m.megolm.v1.aes-sha2","session_key":"secret123"})";

  const auto enc = crypto::e2ee::encrypt_megolm_backup_session(kp.public_key, payload);
  PCHAT_EXPECT(enc.has_value());
  PCHAT_EXPECT(!enc->ephemeral_b64.empty());
  PCHAT_EXPECT(!enc->ciphertext_b64.empty());
  PCHAT_EXPECT(!enc->mac_b64.empty());

  const auto dec = crypto::e2ee::decrypt_megolm_backup_session(kp.secret, *enc);
  PCHAT_EXPECT(dec.has_value() && *dec == payload);

  // Wrong recovery key must fail MAC check.
  crypto::key32 wrong_secret = raw_secret;
  wrong_secret[0] ^= 0xFFu;
  PCHAT_EXPECT(!crypto::e2ee::decrypt_megolm_backup_session(wrong_secret, *enc).has_value());

  // Tampered MAC must be rejected.
  auto tampered = *enc;
  tampered.mac_b64[0] = (tampered.mac_b64[0] == 'A') ? 'B' : 'A';
  PCHAT_EXPECT(!crypto::e2ee::decrypt_megolm_backup_session(kp.secret, tampered).has_value());
}

void test_live_key_backup_and_cross_signing_loopback() {
  wsa_guard wsa;
  auto [ls, port] = bind_loopback();
  PCHAT_EXPECT(ls != kInvalidSock && port != 0);

  std::string stored_version_auth_data;
  std::string stored_rooms_json;
  bool verified_version_sigs = false;
  bool verified_xsign_chain = false;
  bool verified_device_sig_by_ssk = false;

  runtime::runtime_state rt;
  rt.matrix.homeserver = "http://127.0.0.1:" + std::to_string(port);
  rt.matrix.user = core::user_id{"@alice:example.org"};
  rt.matrix.device_id = "ALICE_DEV1";
  rt.matrix.access_token = "tok_backup_test";
  rt.matrix.connected = true;
  rt.ensure_e2ee_identity();

  const std::string expected_msk = rt.cross_signing->master_b64();
  const std::string expected_ssk = rt.cross_signing->self_signing_b64();
  const std::string expected_dev_ed = rt.e2ee_account->ed25519_b64();

  // Expect 6 HTTP requests:
  //   1. POST /room_keys/version
  //   2. PUT  /room_keys/keys?version=7
  //   3. GET  /room_keys/keys?version=7 (wrong key restore attempt)
  //   4. GET  /room_keys/keys?version=7 (real key restore)
  //   5. POST /keys/device_signing/upload
  //   6. POST /keys/signatures/upload
  std::thread srv([&] {
    for (int step = 0; step < 6; ++step) {
      native_sock c = ::accept(ls, nullptr, nullptr);
      if (c == kInvalidSock)
        break;
      const std::string raw = read_http_full(c);
      const std::size_t hend = raw.find("\r\n\r\n");
      const std::string head = hend == std::string::npos ? raw : raw.substr(0, hend);
      const std::string body = hend == std::string::npos ? std::string{} : raw.substr(hend + 4);

      if (head.find("POST /_matrix/client/v3/room_keys/version") != std::string::npos) {
        if (auto doc = core::json::parse(body); doc && doc->is_object()) {
          if (doc->string_at("algorithm", "") == "m.megolm_backup.v1.curve25519-aes-sha2") {
            if (const auto *ad = doc->find("auth_data"); ad && ad->is_object()) {
              stored_version_auth_data = core::json::dump_canonical(*ad);
              const std::string canon = proto::matrix::canonical_signing_json(*ad->as_object());
              if (const auto *sigs = ad->find("signatures"); sigs && sigs->is_object()) {
                if (const auto *us = sigs->find("@alice:example.org"); us && us->is_object()) {
                  const bool ok_msk = crypto::olm::verify_canonical_signature(
                      expected_msk, canon, us->string_at("ed25519:" + expected_msk, ""));
                  const bool ok_dev = crypto::olm::verify_canonical_signature(
                      expected_dev_ed, canon, us->string_at("ed25519:ALICE_DEV1", ""));
                  verified_version_sigs = ok_msk && ok_dev;
                }
              }
            }
          }
        }
        send_http_json(c, R"({"version":"7"})");
      } else if (head.find("PUT /_matrix/client/v3/room_keys/keys?version=7") !=
                 std::string::npos) {
        stored_rooms_json = body;
        send_http_json(c, R"({"count":1,"etag":"1"})");
      } else if (head.find("GET /_matrix/client/v3/room_keys/keys?version=7") !=
                 std::string::npos) {
        send_http_json(c, stored_rooms_json);
      } else if (head.find("POST /_matrix/client/v3/keys/device_signing/upload") !=
                 std::string::npos) {
        if (auto doc = core::json::parse(body); doc && doc->is_object()) {
          const auto *msk = doc->find("master_key");
          const auto *ssk = doc->find("self_signing_key");
          const auto *usk = doc->find("user_signing_key");
          if (msk && msk->is_object() && ssk && ssk->is_object() && usk && usk->is_object()) {
            const auto check_sig = [](const core::json::value &obj, std::string_view signer_pub,
                                      std::string_view key_id) {
              const std::string canon = proto::matrix::canonical_signing_json(*obj.as_object());
              const auto *sigs = obj.find("signatures");
              const auto *us = (sigs && sigs->is_object()) ? sigs->find("@alice:example.org") : nullptr;
              if (!us || !us->is_object())
                return false;
              return crypto::olm::verify_canonical_signature(signer_pub, canon,
                                                             us->string_at(key_id, ""));
            };
            const bool msk_by_dev = check_sig(*msk, expected_dev_ed, "ed25519:ALICE_DEV1");
            const bool ssk_by_msk = check_sig(*ssk, expected_msk, "ed25519:" + expected_msk);
            const bool usk_by_msk = check_sig(*usk, expected_msk, "ed25519:" + expected_msk);
            verified_xsign_chain = msk_by_dev && ssk_by_msk && usk_by_msk;
          }
        }
        send_http_json(c, "{}");
      } else if (head.find("POST /_matrix/client/v3/keys/signatures/upload") !=
                 std::string::npos) {
        if (auto doc = core::json::parse(body); doc && doc->is_object()) {
          if (const auto *um = doc->find("@alice:example.org"); um && um->is_object()) {
            if (const auto *dev = um->find("ALICE_DEV1"); dev && dev->is_object()) {
              const std::string canon = proto::matrix::canonical_signing_json(*dev->as_object());
              const auto *sigs = dev->find("signatures");
              const auto *us = (sigs && sigs->is_object()) ? sigs->find("@alice:example.org") : nullptr;
              if (us && us->is_object()) {
                verified_device_sig_by_ssk = crypto::olm::verify_canonical_signature(
                    expected_ssk, canon, us->string_at("ed25519:" + expected_ssk, ""));
              }
            }
          }
        }
        send_http_json(c, R"({"failures":{}})");
      } else {
        send_http_json(c, R"({"errcode":"M_NOT_FOUND"})", "404 Not Found");
      }
      close_native(c);
    }
  });

  // Encrypt a Megolm message before uploading the key backup.
  const std::string room_id = "!backup:example.org";
  auto &meg = rt.megolm.ensure_outbound(room_id);
  const std::string sid = meg.session_id();
  const std::string encrypted_msg = meg.encrypt_text("Secret backed up in M34!");

  runtime::live_worker worker;
  // 1. Create backup version
  worker.execute_sync(runtime::cmd_matrix_key_backup{
      core::room_id{room_id}, runtime::key_backup_op::create_version, rt.matrix,
      rt.ssss_recovery_key, {}, {}, rt.e2ee_account->curve25519_b64(), rt.cross_signing,
      rt.e2ee_account, rt.proxy});
  auto evs1 = worker.drain_events();
  PCHAT_EXPECT(evs1.size() == 1u);
  const auto *kb1 = std::get_if<runtime::ev_matrix_key_backup_done>(&evs1[0]);
  PCHAT_EXPECT(kb1 != nullptr && kb1->error.empty() && kb1->version == "7");
  rt.key_backup_version = kb1->version;

  // 2. Upload Megolm inbound keys
  worker.execute_sync(runtime::cmd_matrix_key_backup{
      core::room_id{room_id}, runtime::key_backup_op::upload_all, rt.matrix, rt.ssss_recovery_key,
      rt.key_backup_version, rt.megolm.exported_inbound_keys(), rt.e2ee_account->curve25519_b64(),
      rt.cross_signing, rt.e2ee_account, rt.proxy});
  auto evs2 = worker.drain_events();
  PCHAT_EXPECT(evs2.size() == 1u);
  const auto *kb2 = std::get_if<runtime::ev_matrix_key_backup_done>(&evs2[0]);
  PCHAT_EXPECT(kb2 != nullptr && kb2->error.empty() && kb2->keys_uploaded == 1u);

  // 3. Restore with WRONG SSSS recovery key -> must fail cleanly
  crypto::key32 wrong_raw{};
  crypto::random_bytes(wrong_raw);
  const std::string wrong_rk = crypto::format_matrix_recovery_key(wrong_raw);
  worker.execute_sync(runtime::cmd_matrix_key_backup{
      core::room_id{room_id}, runtime::key_backup_op::restore_all, rt.matrix, wrong_rk,
      rt.key_backup_version, {}, {}, std::nullopt, std::nullopt, rt.proxy});
  auto evs3 = worker.drain_events();
  PCHAT_EXPECT(evs3.size() == 1u);
  const auto *kb3 = std::get_if<runtime::ev_matrix_key_backup_done>(&evs3[0]);
  PCHAT_EXPECT(kb3 != nullptr && kb3->keys_restored == 0u && kb3->keys_failed == 1u &&
              !kb3->error.empty());

  // 4. Wipe local keyring and restore with REAL SSSS recovery key -> must decrypt original message!
  rt.megolm = proto::matrix::megolm_keyring{};
  PCHAT_EXPECT(rt.megolm.inbound_count() == 0u);
  worker.execute_sync(runtime::cmd_matrix_key_backup{
      core::room_id{room_id}, runtime::key_backup_op::restore_all, rt.matrix, rt.ssss_recovery_key,
      rt.key_backup_version, {}, {}, std::nullopt, std::nullopt, rt.proxy});
  auto evs4 = worker.drain_events();
  PCHAT_EXPECT(evs4.size() == 1u);
  const auto *kb4 = std::get_if<runtime::ev_matrix_key_backup_done>(&evs4[0]);
  PCHAT_EXPECT(kb4 != nullptr && kb4->error.empty() && kb4->keys_restored == 1u);
  rt.megolm.restore_inbound_keys(kb4->restored_keys);
  const auto *inb = rt.megolm.find_inbound(sid);
  PCHAT_EXPECT(inb != nullptr);
  const auto decrypted = inb->decrypt(encrypted_msg);
  PCHAT_EXPECT(decrypted.has_value());
  const std::string plain(reinterpret_cast<const char *>(decrypted->plaintext.data()),
                          decrypted->plaintext.size());
  PCHAT_EXPECT(plain == "Secret backed up in M34!");

  // 5 & 6. Live Cross-Signing Bootstrap upload + own-device signature upload
  worker.execute_sync(runtime::cmd_matrix_cross_signing_upload{
      core::room_id{room_id}, rt.matrix, *rt.cross_signing, *rt.e2ee_account, rt.proxy});
  auto evs5 = worker.drain_events();
  PCHAT_EXPECT(evs5.size() == 1u);
  const auto *nt = std::get_if<runtime::ev_notice>(&evs5[0]);
  PCHAT_EXPECT(nt != nullptr && !nt->is_error &&
              nt->text.find("Cross-signing uploaded") != std::string::npos);

  srv.join();
  close_native(ls);

  PCHAT_EXPECT(verified_version_sigs);
  PCHAT_EXPECT(verified_xsign_chain);
  PCHAT_EXPECT(verified_device_sig_by_ssk);
}

void test_multi_account_switcher_hub() {
  core::chat_store chat;
  runtime::runtime_state rt;
  runtime::live_worker worker;
  const core::room_id room{"!prog:matrix"};

  auto r1 = runtime::handle_slash_command(
      "/account add primary matrix https://matrix.org @alice:matrix.org", room, chat, rt, worker);
  auto r2 = runtime::handle_slash_command(
      "/account add onion matrix http://matrix.onion @anon:onion tor", room, chat, rt, worker);
  auto r3 = runtime::handle_slash_command(
      "/account add libera irc irc.libera.chat pchat_nick socks5", room, chat, rt, worker);
  PCHAT_EXPECT(r1.handled && r2.handled && r3.handled);
  PCHAT_EXPECT(rt.accounts.count() == 3u);
  PCHAT_EXPECT(rt.accounts.entries().size() == 3u);
  PCHAT_EXPECT(rt.accounts.active_alias() == "primary");

  auto sw1 = runtime::handle_slash_command("/account switch onion", room, chat, rt, worker);
  PCHAT_EXPECT(sw1.handled);
  PCHAT_EXPECT(rt.accounts.active_alias() == "onion");
  PCHAT_EXPECT(rt.proxy.kind == core::transport_proxy_kind::tor);
  PCHAT_EXPECT(rt.matrix.homeserver == "http://matrix.onion");
  PCHAT_EXPECT(rt.matrix.user.value == "@anon:onion");

  auto sw2 = runtime::handle_slash_command("/account switch libera", room, chat, rt, worker);
  PCHAT_EXPECT(sw2.handled);
  PCHAT_EXPECT(rt.accounts.active_alias() == "libera");
  PCHAT_EXPECT(rt.proxy.kind == core::transport_proxy_kind::socks5);
}

void test_agent_context_compaction_and_vault_v3_fork() {
  // 1. Direct compact_conversation_turns behavior
  std::vector<agent::wire::chat_turn> turns;
  turns.push_back({"system", "Immutable Cordis system preamble.", {}, {}});
  for (int i = 1; i <= 10; ++i) {
    turns.push_back({"user",
                     "Round " + std::to_string(i) + " detailed technical specification " +
                         std::string(120, 'x'),
                     {},
                     {}});
    turns.push_back({"assistant",
                     "Analysis for round " + std::to_string(i) + " " + std::string(120, 'y'),
                     {},
                     {}});
  }
  const auto untouched = agent::wire::compact_conversation_turns(turns, 100'000, 4);
  PCHAT_EXPECT(!untouched.did_compact && untouched.turns.size() == turns.size());

  const auto compacted = agent::wire::compact_conversation_turns(turns, 1200, 4);
  PCHAT_EXPECT(compacted.did_compact);
  PCHAT_EXPECT(compacted.compacted_turns == 16u);
  // 1 system + 1 compacted summary + 4 recent turns = 6 turns
  PCHAT_EXPECT(compacted.turns.size() == 6u);
  PCHAT_EXPECT(compacted.turns[0].role == "system");
  PCHAT_EXPECT(compacted.turns[1].text.find("[Compacted context summary of 16 earlier turn(s)]") !=
              std::string::npos);
  PCHAT_EXPECT(compacted.turns.back().text == turns.back().text);
  PCHAT_EXPECT(compacted.chars_after < compacted.chars_before);

  // 2. /compact slash command on a populated room
  core::chat_store chat;
  runtime::runtime_state rt;
  runtime::live_worker worker;
  const core::room_id room{"agent:pchat-core"};
  for (int i = 0; i < 8; ++i) {
    core::timeline_event ev;
    ev.id = core::event_id{"$c-" + std::to_string(i)};
    ev.room = room;
    ev.body = "Long agent turn #" + std::to_string(i) + " " + std::string(100, 'z');
    ev.kind = (i % 2 == 0) ? core::message_kind::text : core::message_kind::agent_response;
    chat.append_event(std::move(ev));
  }
  const auto crep = runtime::handle_slash_command("/compact 400", room, chat, rt, worker);
  PCHAT_EXPECT(crep.handled && crep.message.find("Compacted 4 turn(s)") != std::string::npos);

  // 3. Vault v3 cold-restart persistence of Hermes memory, skills, backup version & session_log
  rt.memory.upsert("workspace", "compiler", "Clang 23 C++26 modules", 100);
  rt.memory.upsert("global", "zero_rust", "Strict 0% Rust policy", 200);
  rt.memory.register_skill({"ci-watch", "Poll GitHub Actions cleanly", "skills/ci.md", true});
  rt.key_backup_version = "7";
  rt.agent_log = agent::cordis::session_log{};
  (void)rt.agent_log.append(1, 0, 1000, agent::cordis::log_entry_kind::user_prompt, "user",
                            "Round 1 goal");
  (void)rt.agent_log.append(2, 0, 2000, agent::cordis::log_entry_kind::assistant_text, "agent",
                            "Round 2 plan");
  (void)rt.agent_log.append(3, 0, 3000, agent::cordis::log_entry_kind::checkpoint, "user",
                            "Round 3 checkpoint");

  const std::filesystem::path vault_path =
      std::filesystem::temp_directory_path() / "pchat_m35_vault_v3_test.pcv1";
  const auto snap = rt.capture_snapshot();
  PCHAT_EXPECT(store::save_encrypted_vault_file(vault_path, snap, "vault-v3-secret"));

  // Cold-restart into a brand-new runtime_state
  const auto loaded = store::load_encrypted_vault_file(vault_path, "vault-v3-secret");
  PCHAT_EXPECT(loaded.has_value());
  runtime::runtime_state rt2;
  rt2.apply_snapshot(*loaded);

  PCHAT_EXPECT(rt2.key_backup_version == "7");
  PCHAT_EXPECT(rt2.memory.memory_count() == 2u);
  PCHAT_EXPECT(rt2.memory.skill_count() == 1u);
  const auto hits = rt2.memory.recall("clang", 5);
  PCHAT_EXPECT(hits.size() == 1u && hits[0]->key == "compiler");
  PCHAT_EXPECT(rt2.agent_log.size() == 3u);
  PCHAT_EXPECT(rt2.current_round >= 4u);

  // Time-travel /fork 2 AFTER cold restart must prune round 3 cleanly!
  const auto frep = runtime::handle_slash_command("/fork 2", room, chat, rt2, worker);
  PCHAT_EXPECT(frep.handled);
  PCHAT_EXPECT(rt2.agent_log.size() == 2u);
  PCHAT_EXPECT(rt2.agent_log.entries().back().round == 2u);

  std::error_code ec;
  std::filesystem::remove(vault_path, ec);
}

}  // namespace

int main() {
  test_key_backup_crypto();
  test_live_key_backup_and_cross_signing_loopback();
  test_multi_account_switcher_hub();
  test_agent_context_compaction_and_vault_v3_fork();
  return pchat::test::finish("m34_m35");
}
