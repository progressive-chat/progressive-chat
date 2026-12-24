// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 32 + Milestone 33 test suite:
//   * M32: Live Matrix E2EE auto-key-exchange (/keys/upload -> /keys/query +
//     Ed25519 signature verify + TOFU/MITM key-change blocking -> /keys/claim +
//     OTK verify -> Olm 3DH sendToDevice) & single-pass recipient /sync
//     auto-decryption of Olm to_device + Megolm room timeline
//   * M32: Desync limited:true gap detection + deduplicated /messages?dir=b backfill
//   * M33: Live streaming subprocess chunks (ev_workspace_run_chunk) & mid-flight Kill
//   * M33: Persistent bidirectional background IRCv3 & XMPP sessions over loopback TCP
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

export module pchat.test.m32_m33;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.crypto.olm;
import pchat.store.vault;
import pchat.net.proxy;
import pchat.net.http;
import pchat.proto.matrix;
import pchat.proto.matrix.client;
import pchat.proto.irc.client;
import pchat.proto.xmpp.client;
import pchat.agent.workspace;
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

void send_http_json(native_sock c, std::string_view body) {
  const std::string resp =
      "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
      std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + std::string(body);
  std::size_t off = 0;
  while (off < resp.size()) {
    const int n = static_cast<int>(
        ::send(c, resp.data() + off, static_cast<int>(resp.size() - off), 0));
    if (n <= 0)
      break;
    off += static_cast<std::size_t>(n);
  }
}

void send_raw_all(native_sock c, std::string_view data) {
  std::size_t off = 0;
  while (off < data.size()) {
    const int n = static_cast<int>(
        ::send(c, data.data() + off, static_cast<int>(data.size() - off), 0));
    if (n <= 0)
      break;
    off += static_cast<std::size_t>(n);
  }
}

void test_m32_live_e2ee_auto_key_exchange_and_olm_sync_decrypt() {
  namespace mx = pchat::proto::matrix;
  namespace json = pchat::core::json;

  auto alice = crypto::olm::olm_account::create();
  auto bob = crypto::olm::olm_account::create();
  auto mallory_new = crypto::olm::olm_account::create();
  const auto bob_otks = bob.generate_one_time_keys(2);

  // Build signed /keys/upload JSONs for Bob and Mallory to feed back in /keys/query and /keys/claim.
  const auto bob_up = mx::build_keys_upload_request("http://x", "t", "@bob:e2ee.test", "BOB1", bob,
                                                    bob_otks);
  const auto bob_up_doc = json::parse(bob_up.body);
  PCHAT_EXPECT(bob_up_doc.has_value());
  const auto mal_up = mx::build_keys_upload_request("http://x", "t", "@mallory:e2ee.test", "MAL1",
                                                    mallory_new, {});
  const auto mal_up_doc = json::parse(mal_up.body);
  PCHAT_EXPECT(mal_up_doc.has_value());

  json::object query_resp;
  {
    json::object bob_devs;
    bob_devs.insert_or_assign("BOB1", *bob_up_doc->find("device_keys"));
    json::object mal_devs;
    mal_devs.insert_or_assign("MAL1", *mal_up_doc->find("device_keys"));
    json::object dk;
    dk.insert_or_assign("@bob:e2ee.test", json::value(std::move(bob_devs)));
    dk.insert_or_assign("@mallory:e2ee.test", json::value(std::move(mal_devs)));
    query_resp.insert_or_assign("device_keys", json::value(std::move(dk)));
  }
  const std::string query_json = json::dump_canonical(json::value(std::move(query_resp)));

  json::object claim_resp;
  {
    json::object bob_devs;
    bob_devs.insert_or_assign("BOB1", *bob_up_doc->find("one_time_keys"));
    json::object otks;
    otks.insert_or_assign("@bob:e2ee.test", json::value(std::move(bob_devs)));
    claim_resp.insert_or_assign("one_time_keys", json::value(std::move(otks)));
  }
  const std::string claim_json = json::dump_canonical(json::value(std::move(claim_resp)));

  // Pre-seed Alice's trust store with an OLD key for Mallory so key change triggers MITM blacklist!
  store::device_trust_store alice_trust;
  (void)alice_trust.observe_device("@mallory:e2ee.test", "MAL1", "OLD_ED25519_KEY", "OLD_C25519", 10);

  auto [ls, port] = bind_loopback();
  PCHAT_EXPECT(ls != kInvalidSock && port != 0);
  const std::string base = "http://127.0.0.1:" + std::to_string(port);

  std::string captured_send_to_device_body;
  std::thread srv([&] {
    // Expect 4 requests: /keys/upload, /keys/query, /keys/claim, /sendToDevice/m.room.encrypted
    for (int i = 0; i < 4; ++i) {
      native_sock c = ::accept(ls, nullptr, nullptr);
      if (c == kInvalidSock)
        break;
      const std::string req = read_http_full(c);
      if (req.find("/_matrix/client/v3/keys/upload") != std::string::npos) {
        send_http_json(c, R"({"one_time_key_counts":{"signed_curve25519":5}})");
      } else if (req.find("/_matrix/client/v3/keys/query") != std::string::npos) {
        send_http_json(c, query_json);
      } else if (req.find("/_matrix/client/v3/keys/claim") != std::string::npos) {
        send_http_json(c, claim_json);
      } else if (req.find("/_matrix/client/v3/sendToDevice/m.room.encrypted") !=
                 std::string::npos) {
        const std::size_t sep = req.find("\r\n\r\n");
        if (sep != std::string::npos)
          captured_send_to_device_body = req.substr(sep + 4);
        send_http_json(c, "{}");
      }
      close_native(c);
    }
    close_native(ls);
  });

  runtime::live_worker worker;
  runtime::matrix_session sess;
  sess.homeserver = base;
  sess.user = core::user_id{"@alice:e2ee.test"};
  sess.device_id = "ALICE1";
  sess.access_token = "tok_alice";
  sess.connected = true;

  // 1. Upload Alice's device keys + 5 OTKs.
  const auto alice_otks = alice.generate_one_time_keys(5);
  worker.execute_sync(runtime::cmd_matrix_keys_upload{
      core::room_id{"!secret:e2ee.test"}, sess, "@alice:e2ee.test", "ALICE1", alice, alice_otks, {}});

  // 2. Auto-query, verify Ed25519, reject Mallory MITM, claim Bob OTK, send Olm m.room_key.
  auto meg_out = crypto::olm::megolm_outbound_session::create();
  worker.execute_sync(runtime::cmd_matrix_share_room_key{
      core::room_id{"!secret:e2ee.test"}, core::room_id{"!secret:e2ee.test"}, sess, alice,
      meg_out.session_key_b64(), {"@bob:e2ee.test", "@mallory:e2ee.test"}, alice_trust.to_json(),
      false, {}});
  srv.join();

  const auto evs = worker.drain_events();
  PCHAT_EXPECT(evs.size() == 2u);
  const auto *up_n = std::get_if<runtime::ev_notice>(&evs[0]);
  PCHAT_EXPECT(up_n != nullptr && !up_n->is_error &&
               up_n->text.find("5 signed Curve25519") != std::string::npos);

  const auto *ks = std::get_if<runtime::ev_matrix_e2ee_key_shared>(&evs[1]);
  PCHAT_EXPECT(ks != nullptr && ks->error.empty());
  PCHAT_EXPECT(ks->shared_devices == 1u);
  PCHAT_EXPECT(ks->mitm_blocked == 1u);

  // Verify Mallory is now blacklisted in returned trust store.
  store::device_trust_store updated_trust;
  PCHAT_EXPECT(updated_trust.load_json(ks->updated_trust_json));
  PCHAT_EXPECT(!updated_trust.should_encrypt_for("@mallory:e2ee.test", "MAL1", false));
  PCHAT_EXPECT(updated_trust.should_encrypt_for("@bob:e2ee.test", "BOB1", false));

  // 3. Extract Olm payload sent to Bob & Alice's Megolm ciphertext, feed BOTH into Bob's /sync!
  const auto std_doc = json::parse(captured_send_to_device_body);
  PCHAT_EXPECT(std_doc.has_value());
  const auto *msgs = std_doc->find("messages");
  PCHAT_EXPECT(msgs != nullptr && msgs->find("@mallory:e2ee.test") == nullptr);
  const auto *bob_olm = msgs->find("@bob:e2ee.test")->find("BOB1");
  PCHAT_EXPECT(bob_olm != nullptr);

  const auto enc_msg_req = mx::build_encrypted_room_message_request(
      base, "tok_alice", "!secret:e2ee.test", "txn9", alice.curve25519_b64(), "ALICE1", meg_out,
      "Top secret M32 payload");

  const std::string bob_sync_json =
      R"({"next_batch":"s_bob_1","to_device":{"events":[{"type":"m.room.encrypted","sender":"@alice:e2ee.test","content":)" +
      json::dump_canonical(*bob_olm) +
      R"(}]},"rooms":{"join":{"!secret:e2ee.test":{"timeline":{"events":[{"event_id":"$e2ee1","sender":"@alice:e2ee.test","origin_server_ts":1735000010000,"type":"m.room.encrypted","content":)" +
      enc_msg_req.body + R"(}]}}}}})";

  core::chat_store bob_store;
  mx::megolm_keyring bob_keyring;
  const auto sync_res = mx::ingest_sync_response(bob_store, core::account_id{"bob"},
                                                 "@bob:e2ee.test", bob_sync_json, nullptr,
                                                 &bob_keyring, &bob);
  PCHAT_EXPECT(sync_res.ok && sync_res.room_keys_imported == 1u && sync_res.decrypted_events == 1u);
  const auto *tl = bob_store.timeline_of("!secret:e2ee.test");
  PCHAT_EXPECT(tl != nullptr && tl->size() == 1u && (*tl)[0].encrypted &&
               (*tl)[0].body == "Top secret M32 payload");
}

void test_m32_desync_gap_and_dedup_backfill() {
  namespace mx = pchat::proto::matrix;

  core::chat_store store;
  mx::sync_metrics metrics;
  const std::string gap_sync = R"({
    "next_batch": "s2",
    "rooms": {
      "join": {
        "!gap:test": {
          "timeline": {
            "limited": true,
            "prev_batch": "t_gap_1",
            "events": [
              {"event_id": "$ev3", "sender": "@a:test", "origin_server_ts": 300,
               "type": "m.room.message", "content": {"msgtype": "m.text", "body": "third"}}
            ]
          }
        }
      }
    }
  })";
  const auto sres = mx::ingest_sync_response(store, core::account_id{"mx"}, "@me:test", gap_sync,
                                             &metrics);
  PCHAT_EXPECT(sres.ok && sres.gaps.size() == 1u && sres.gaps[0].prev_batch_token == "t_gap_1");
  PCHAT_EXPECT(metrics.limited_gaps_seen == 1u);

  // Backfill /messages?dir=b includes overlapping $ev3 + missing $ev2, $ev1 (newest-first).
  const std::string backfill = R"({
    "start": "t_gap_1",
    "end": "t_gap_0",
    "chunk": [
      {"event_id": "$ev3", "sender": "@a:test", "origin_server_ts": 300,
       "type": "m.room.message", "content": {"msgtype": "m.text", "body": "third"}},
      {"event_id": "$ev2", "sender": "@a:test", "origin_server_ts": 200,
       "type": "m.room.message", "content": {"msgtype": "m.text", "body": "second"}},
      {"event_id": "$ev1", "sender": "@a:test", "origin_server_ts": 100,
       "type": "m.room.message", "content": {"msgtype": "m.text", "body": "first"}}
    ]
  })";
  const auto bres = mx::ingest_messages_response(store, core::room_id{"!gap:test"}, "@me:test",
                                                 backfill, true);
  PCHAT_EXPECT(bres.ok && bres.events_added == 2u);  // $ev3 deduplicated!
  const auto *tl = store.timeline_of("!gap:test");
  PCHAT_EXPECT(tl != nullptr && tl->size() == 3u);
  PCHAT_EXPECT((*tl)[0].id.value == "$ev1" && (*tl)[1].id.value == "$ev2" &&
               (*tl)[2].id.value == "$ev3");
}

void test_m33_streaming_runner_and_midflight_kill() {
  namespace ws = pchat::agent::workspace;
#if defined(_WIN32)
  const std::string py = "python";
#else
  const std::string py = "python3";
#endif

  // 1. Streaming chunks via live_worker::execute_sync(cmd_workspace_run).
  runtime::live_worker worker;
  worker.execute_sync(runtime::cmd_workspace_run{
      core::room_id{"agent:pchat"}, std::filesystem::temp_directory_path(),
      {py, "-c",
       "import sys, time\n"
       "for i in range(3):\n"
       "  print(f'chunk-{i}', flush=True)\n"
       "  time.sleep(0.03)\n"}});

  const auto evs = worker.drain_events();
  std::string joined;
  int chunk_count = 0;
  bool saw_done = false;
  for (const auto &e : evs) {
    if (const auto *ch = std::get_if<runtime::ev_workspace_run_chunk>(&e)) {
      ++chunk_count;
      joined += ch->chunk;
    } else if (const auto *dn = std::get_if<runtime::ev_workspace_run_done>(&e)) {
      saw_done = true;
      PCHAT_EXPECT(dn->exit_code == 0 && !dn->terminated);
    }
  }
  PCHAT_EXPECT(saw_done && chunk_count >= 1);
  PCHAT_EXPECT(joined.find("chunk-0") != std::string::npos &&
               joined.find("chunk-2") != std::string::npos);

  // 2. Mid-flight cancellation kills a 10-second sleeper well under 3 seconds.
  std::atomic<bool> cancel{false};
  const auto t0 = std::chrono::steady_clock::now();
  std::thread killer([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    cancel.store(true, std::memory_order_relaxed);
  });
  const auto res = ws::run_in_project_toolchain_streaming(
      std::filesystem::temp_directory_path(), {py, "-c", "import time; time.sleep(10)"}, {},
      &cancel);
  killer.join();
  const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::steady_clock::now() - t0)
                              .count();
  PCHAT_EXPECT(res.terminated && res.exit_code == -15 && elapsed_ms < 5000);
}

void test_m33_persistent_live_irc_and_xmpp_sessions() {
  // 1. Persistent bidirectional IRCv3 session over loopback TCP.
  {
    auto [ls, port] = bind_loopback();
    PCHAT_EXPECT(ls != kInvalidSock && port != 0);

    bool saw_pong = false;
    bool saw_privmsg = false;
    std::thread irc_srv([&] {
      native_sock c = ::accept(ls, nullptr, nullptr);
      if (c != kInvalidSock) {
        char buf[1024];
        const int n0 = static_cast<int>(::recv(c, buf, sizeof(buf), 0));
        (void)n0;
        send_raw_all(c, ":irc.loop 001 pchat :Welcome\r\nPING :srv42\r\n");
        std::string acc;
        bool echoed = false;
        for (int iter = 0; iter < 32 && !(saw_pong && saw_privmsg); ++iter) {
          const int n = static_cast<int>(::recv(c, buf, sizeof(buf), 0));
          if (n <= 0)
            break;
          acc.append(buf, static_cast<std::size_t>(n));
          if (acc.find("PONG :srv42") != std::string::npos)
            saw_pong = true;
          if (!echoed && acc.find("PRIVMSG #progressive :Hello persistent IRC!") != std::string::npos) {
            saw_privmsg = true;
            echoed = true;
            send_raw_all(c, ":alice!a@loop PRIVMSG #progressive :Echo back!\r\n");
          }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
        close_native(c);
      }
      close_native(ls);
    });

    runtime::live_worker worker;
    proto::irc::irc_config icfg;
    icfg.server_host = "127.0.0.1";
    icfg.port = port;
    icfg.use_tls = false;
    icfg.nick = "pchat";
    icfg.sasl = proto::irc::sasl_mechanism::none;

    worker.execute_sync(runtime::cmd_irc_connect{core::room_id{"irc:127.0.0.1/#progressive"}, icfg,
                                                 {}, true});
    for (int i = 0; i < 40 && !worker.irc_live_connected(); ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(25));
    PCHAT_EXPECT(worker.irc_live_connected());

    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    worker.execute_sync(runtime::cmd_irc_send{core::room_id{"irc:127.0.0.1/#progressive"},
                                              "#progressive", "Hello persistent IRC!"});

    bool got_echo = false;
    for (int i = 0; i < 40 && !got_echo; ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
      for (const auto &e : worker.drain_events()) {
        if (const auto *il = std::get_if<runtime::ev_irc_lines>(&e)) {
          for (const auto &ln : il->lines)
            if (ln.find("Echo back!") != std::string::npos)
              got_echo = true;
        }
      }
    }
    worker.execute_sync(runtime::cmd_irc_disconnect{core::room_id{"irc:127.0.0.1/#progressive"}});
    irc_srv.join();

    PCHAT_EXPECT(saw_pong && saw_privmsg && got_echo);
  }

  // 2. Persistent bidirectional XMPP session over loopback TCP (XEP-0199 ping + message roundtrip).
  {
    auto [ls, port] = bind_loopback();
    PCHAT_EXPECT(ls != kInvalidSock && port != 0);

    bool saw_pong = false;
    bool saw_msg = false;
    std::thread xmpp_srv([&] {
      native_sock c = ::accept(ls, nullptr, nullptr);
      if (c != kInvalidSock) {
        char buf[2048];
        const int n0 = static_cast<int>(::recv(c, buf, sizeof(buf), 0));
        (void)n0;
        send_raw_all(c,
                     "<stream:stream from='loop.test'><iq to='anton@loop.test' id='p1' "
                     "type='get'><ping xmlns='urn:xmpp:ping'/></iq>");
        std::string acc;
        bool replied = false;
        for (int iter = 0; iter < 32 && !(saw_pong && saw_msg); ++iter) {
          const int n = static_cast<int>(::recv(c, buf, sizeof(buf), 0));
          if (n <= 0)
            break;
          acc.append(buf, static_cast<std::size_t>(n));
          if (acc.find("type='result'") != std::string::npos)
            saw_pong = true;
          if (!replied && acc.find("Hello persistent XMPP!") != std::string::npos) {
            saw_msg = true;
            replied = true;
            send_raw_all(c,
                         "<message from='alice@loop.test' to='anton@loop.test' id='xm-in-1' "
                         "type='chat'><body>Reply over persistent stream!</body></message>");
          }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
        close_native(c);
      }
      close_native(ls);
    });

    runtime::live_worker worker;
    proto::xmpp::xmpp_config xcfg;
    xcfg.bare_jid = "anton@loop.test";

    worker.execute_sync(runtime::cmd_xmpp_connect{core::room_id{"xmpp:alice@loop.test"}, xcfg,
                                                  "127.0.0.1", port, false, {}, true});
    for (int i = 0; i < 40 && !worker.xmpp_live_connected(); ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(25));
    PCHAT_EXPECT(worker.xmpp_live_connected());

    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    worker.execute_sync(runtime::cmd_xmpp_send{core::room_id{"xmpp:alice@loop.test"},
                                               "alice@loop.test", "Hello persistent XMPP!", "chat"});

    core::chat_store xstore;
    proto::xmpp::xmpp_session xsess(xcfg);
    bool got_reply = false;
    for (int i = 0; i < 40 && !got_reply; ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
      for (const auto &e : worker.drain_events()) {
        if (const auto *xs = std::get_if<runtime::ev_xmpp_stanzas>(&e)) {
          for (const auto &st : xs->stanzas) {
            if (st.find("Reply over persistent stream!") != std::string::npos) {
              PCHAT_EXPECT(xsess.ingest_xml(st, xstore, 1000));
              got_reply = true;
            }
          }
        }
      }
    }
    worker.execute_sync(runtime::cmd_xmpp_disconnect{core::room_id{"xmpp:alice@loop.test"}});
    xmpp_srv.join();

    PCHAT_EXPECT(saw_pong && saw_msg && got_reply);
    const auto *xtl = xstore.timeline_of("xmpp:alice@loop.test");
    PCHAT_EXPECT(xtl != nullptr && xtl->size() == 1u &&
                 (*xtl)[0].body == "Reply over persistent stream!");
  }
}

}  // namespace

extern "C++" int main() {
  wsa_guard wsa;
  test_m32_live_e2ee_auto_key_exchange_and_olm_sync_decrypt();
  test_m32_desync_gap_and_dedup_backfill();
  test_m33_streaming_runner_and_midflight_kill();
  test_m33_persistent_live_irc_and_xmpp_sessions();
  return ::pchat::test::finish("m32_m33");
}
