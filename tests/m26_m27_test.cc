// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 26 + Milestone 27 test suite:
//   * Matrix SAS v1 interactive verification state machine (commitment check,
//     7 emojis + 3 decimals agreement, hkdf-hmac-sha256.v2 MAC, MITM rejection)
//   * Batched Megolm m.room_key sharing over Olm to-device honoring
//     device_trust_store blacklisting, anti-unknown-key-share, and rotation
//   * Multi-Account Hub (/account add|switch|list with per-account proxy)
//   * Live LSP 3.17 code intelligence tool (lsp_definition) inside OpenAI SSE
//     autonomous agent loop over Content-Length stdio subprocess
//   * Hermes Persistent Cron & One-Shot Scheduler (5-field parser, UTC civil
//     matching, per-minute dedup, max_runs cap, JSON persistence, /cron)
//   * Live Local LLM Auto-Discovery (/v1/models + Ollama /api/tags fallback)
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

export module pchat.test.m26_m27;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.crypto.curve25519;
import pchat.crypto.olm;
import pchat.crypto.verification;
import pchat.store.vault;
import pchat.net.http;
import pchat.proto.matrix.client;
import pchat.agent.harness;
import pchat.agent.client;
import pchat.agent.protocols;
import pchat.agent.scheduler;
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
  if (::bind(ls, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 || ::listen(ls, 4) != 0) {
    close_native(ls);
    return {kInvalidSock, 0};
  }
  sockaddr_in bound{};
  socklen_t len = sizeof(bound);
  ::getsockname(ls, reinterpret_cast<sockaddr *>(&bound), &len);
  return {ls, ntohs(bound.sin_port)};
}

std::string read_http_request_full(native_sock c) {
  std::string req;
  char buf[2048];
  std::size_t header_end = std::string::npos;
  std::size_t content_len = 0;
  for (int i = 0; i < 64; ++i) {
    const int n = static_cast<int>(::recv(c, buf, sizeof(buf), 0));
    if (n <= 0)
      break;
    req.append(buf, static_cast<std::size_t>(n));
    if (header_end == std::string::npos) {
      header_end = req.find("\r\n\r\n");
      if (header_end != std::string::npos) {
        std::string lower = req.substr(0, header_end);
        for (char &ch : lower)
          if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch - 'A' + 'a');
        if (const std::size_t cl = lower.find("content-length:"); cl != std::string::npos) {
          std::size_t p = cl + 15;
          while (p < lower.size() && lower[p] == ' ')
            ++p;
          std::size_t e = p;
          while (e < lower.size() && lower[e] >= '0' && lower[e] <= '9')
            ++e;
          (void)std::from_chars(lower.data() + p, lower.data() + e, content_len);
        }
      }
    }
    if (header_end != std::string::npos && req.size() >= header_end + 4 + content_len)
      break;
  }
  return req;
}

void send_str(native_sock s, std::string_view text) {
  std::size_t off = 0;
  while (off < text.size()) {
    const int n = static_cast<int>(
        ::send(s, text.data() + off, static_cast<int>(text.size() - off), 0));
    if (n <= 0)
      break;
    off += static_cast<std::size_t>(n);
  }
}

void test_sas_v1_interactive_verification_fsm() {
  using namespace pchat::crypto::e2ee;
  const auto alice_acct = crypto::olm::olm_account::create();
  const auto bob_acct = crypto::olm::olm_account::create();

  // 1. Happy path: initiator <-> responder derive identical 7 emojis + 3 decimals & verify MACs.
  sas_verification_session alice;
  sas_verification_session bob;

  const std::string start_json =
      alice.start_as_initiator("txn-sas-1", "@alice:pchat", "ALICE1", "@bob:pchat", "BOB1");
  const std::string commitment =
      bob.accept_as_responder("txn-sas-1", "@bob:pchat", "BOB1", "@alice:pchat", "ALICE1", start_json);
  const auto alice_pub = alice.on_accept(commitment);
  PCHAT_EXPECT(alice_pub.has_value());

  const auto bob_pub = bob.on_peer_key(*alice_pub);
  PCHAT_EXPECT(bob_pub.has_value());
  const auto alice_ack = alice.on_peer_key(*bob_pub);
  PCHAT_EXPECT(alice_ack.has_value());

  for (std::size_t i = 0; i < 7; ++i)
    PCHAT_EXPECT(alice.sas().emojis[i].index == bob.sas().emojis[i].index);
  PCHAT_EXPECT(alice.sas().decimals == bob.sas().decimals);

  const auto alice_mac = alice.compute_local_mac(alice_acct.ed25519_b64());
  const auto bob_mac = bob.compute_local_mac(bob_acct.ed25519_b64());
  PCHAT_EXPECT(alice_mac.has_value() && bob_mac.has_value());
  PCHAT_EXPECT(alice.verify_peer_mac(bob_acct.ed25519_b64(), *bob_mac));
  PCHAT_EXPECT(bob.verify_peer_mac(alice_acct.ed25519_b64(), *alice_mac));
  PCHAT_EXPECT(alice.phase() == sas_phase::done && bob.phase() == sas_phase::done);

  // 2. MITM key-substitution attack against SHA-256 commitment MUST cancel immediately!
  sas_verification_session alice2;
  const std::string s2 =
      alice2.start_as_initiator("txn-sas-2", "@alice:pchat", "ALICE1", "@bob:pchat", "BOB1");
  sas_verification_session bob2;
  const std::string c2 =
      bob2.accept_as_responder("txn-sas-2", "@bob:pchat", "BOB1", "@alice:pchat", "ALICE1", s2);
  PCHAT_EXPECT(alice2.on_accept(c2).has_value());
  const auto rogue_kp = crypto::generate_x25519_keypair();
  const std::string rogue_pub = crypto::base64_encode(rogue_kp.public_key, false);
  PCHAT_EXPECT(!alice2.on_peer_key(rogue_pub).has_value());
  PCHAT_EXPECT(alice2.phase() == sas_phase::cancelled);
}

void test_megolm_auto_key_sharing_trust_and_rotation() {
  namespace mx = pchat::proto::matrix;

  auto alice = crypto::olm::olm_account::create();
  auto bob = crypto::olm::olm_account::create();
  auto eve = crypto::olm::olm_account::create();
  (void)bob.generate_one_time_keys(2);
  (void)eve.generate_one_time_keys(2);

  store::device_trust_store trust;
  PCHAT_EXPECT(trust.observe_device("@bob:pchat", "BOB1", bob.ed25519_b64(), bob.curve25519_b64()) ==
               store::observe_device_result::added_tofu);
  PCHAT_EXPECT(trust.mark_verified("@bob:pchat", "BOB1", true, 1000));
  PCHAT_EXPECT(trust.observe_device("@eve:pchat", "EVE1", eve.ed25519_b64(), eve.curve25519_b64()) ==
               store::observe_device_result::added_tofu);
  PCHAT_EXPECT(trust.mark_blacklisted("@eve:pchat", "EVE1"));

  mx::megolm_keyring alice_ring;
  auto &meg_out = alice_ring.ensure_outbound("!secret:pchat");

  const std::array<mx::key_share_recipient, 2> recips = {{
      {"@bob:pchat", "BOB1", bob.ed25519_b64(), bob.curve25519_b64(),
       bob.identity_x25519.public_key, bob.one_time_keys.begin()->second.public_key,
       trust.should_encrypt_for("@bob:pchat", "BOB1", true)},
      {"@eve:pchat", "EVE1", eve.ed25519_b64(), eve.curve25519_b64(),
       eve.identity_x25519.public_key, eve.one_time_keys.begin()->second.public_key,
       trust.should_encrypt_for("@eve:pchat", "EVE1", false)},
  }};

  const auto batch = mx::build_megolm_room_key_share_request(
      "https://matrix.pchat", "syt_tok", "txn-rk-1", "@alice:pchat", "ALICE1", alice,
      "!secret:pchat", meg_out, recips);
  PCHAT_EXPECT(batch.shared_devices == 1u && batch.blocked_devices == 1u);
  PCHAT_EXPECT(batch.request.body.find("@eve:pchat") == std::string::npos);
  PCHAT_EXPECT(batch.request.body.find("@bob:pchat") != std::string::npos);

  // Extract Bob's Olm to-device payload from the sendToDevice request body.
  const auto doc = core::json::parse(batch.request.body);
  PCHAT_EXPECT(doc && doc->is_object());
  const auto *msgs = doc->find("messages");
  const auto *bob_devs = msgs ? msgs->find("@bob:pchat") : nullptr;
  const auto *bob_olm = bob_devs ? bob_devs->find("BOB1") : nullptr;
  PCHAT_EXPECT(bob_olm != nullptr);

  // Anti-unknown-key-share: wrong recipient user must be rejected before key import.
  mx::megolm_keyring bob_ring;
  auto bob_copy = bob;
  PCHAT_EXPECT(!mx::receive_olm_room_key_to_device(bob_copy, "@mallory:pchat", *bob_olm, bob_ring)
                    .has_value());
  PCHAT_EXPECT(bob_ring.inbound_count() == 0u);

  // Valid recipient decrypts Olm 3DH and auto-imports Megolm m.room_key!
  const auto imported_sid =
      mx::receive_olm_room_key_to_device(bob, "@bob:pchat", *bob_olm, bob_ring);
  PCHAT_EXPECT(imported_sid.has_value() && *imported_sid == meg_out.session_id());

  // Encrypt room message with Alice's Megolm and decrypt with Bob's auto-shared key.
  const auto enc_req = mx::build_encrypted_room_message_request(
      "https://matrix.pchat", "syt_tok", "!secret:pchat", "txn-m-1", alice.curve25519_b64(),
      "ALICE1", meg_out, "Auto-shared Megolm secret!");
  const auto enc_content = core::json::parse(enc_req.body);
  PCHAT_EXPECT(enc_content.has_value());
  core::json::object ev_wrap;
  ev_wrap.insert_or_assign("type", core::json::value("m.room.encrypted"));
  ev_wrap.insert_or_assign("event_id", core::json::value("$ev1"));
  ev_wrap.insert_or_assign("sender", core::json::value("@alice:pchat"));
  ev_wrap.insert_or_assign("origin_server_ts", core::json::value(1735000000));
  ev_wrap.insert_or_assign("content", *enc_content);
  const auto *bob_in = bob_ring.find_inbound(*imported_sid);
  PCHAT_EXPECT(bob_in != nullptr);
  const auto dec_ev = mx::decrypt_megolm_event(core::room_id{"!secret:pchat"},
                                               core::json::value(std::move(ev_wrap)), "@bob:pchat",
                                               *bob_in);
  PCHAT_EXPECT(dec_ev.has_value() && dec_ev->body == "Auto-shared Megolm secret!");

  // Forward-secret outbound Megolm rotation produces a new session_id unknown to old keyring.
  const std::string old_sid = meg_out.session_id();
  auto &rotated = alice_ring.rotate_outbound("!secret:pchat");
  PCHAT_EXPECT(rotated.session_id() != old_sid);
  PCHAT_EXPECT(bob_ring.find_inbound(rotated.session_id()) == nullptr);
}

void test_multi_account_hub() {
  core::chat_store chat;
  runtime::runtime_state rt;
  runtime::live_worker worker;
  const core::room_id r{"!prog:matrix"};

  const auto a1 = runtime::handle_slash_command(
      "/account add main matrix https://matrix.progressive.chat @anton:progressive.chat direct", r,
      chat, rt, worker);
  const auto a2 = runtime::handle_slash_command(
      "/account add anon matrix http://hidden.onion @ghost:onion tor", r, chat, rt, worker);
  const auto a3 = runtime::handle_slash_command(
      "/account add libera irc irc.libera.chat anton_cpp socks5", r, chat, rt, worker);
  PCHAT_EXPECT(a1.handled && a2.handled && a3.handled);
  PCHAT_EXPECT(rt.accounts.count() == 3u);

  const auto sw = runtime::handle_slash_command("/account switch anon", r, chat, rt, worker);
  PCHAT_EXPECT(sw.handled && rt.proxy.kind == core::transport_proxy_kind::tor);
  PCHAT_EXPECT(rt.matrix.user.value == "@ghost:onion");
  PCHAT_EXPECT(rt.matrix.homeserver == "http://hidden.onion");
}

void test_live_lsp_tool_in_agent_loop_and_local_llm_discovery() {
#if defined(_WIN32)
  const std::string py = "python";
#else
  const std::string py = "python3";
#endif
  const auto lsp_script = std::filesystem::temp_directory_path() / "pchat_m27_mock_lsp.py";
  {
    std::ofstream ofs(lsp_script, std::ios::binary);
    ofs << "import sys, json\n"
           "inp = sys.stdin.buffer\n"
           "out = sys.stdout.buffer\n"
           "def read_msg():\n"
           "  hdr = b''\n"
           "  while b'\\r\\n\\r\\n' not in hdr:\n"
           "    c = inp.read(1)\n"
           "    if not c: return None\n"
           "    hdr += c\n"
           "  n = int(hdr.decode('ascii').split(':')[1].strip())\n"
           "  return json.loads(inp.read(n).decode('utf-8'))\n"
           "def write_msg(obj):\n"
           "  b = json.dumps(obj).encode('utf-8')\n"
           "  out.write(('Content-Length: ' + str(len(b)) + '\\r\\n\\r\\n').encode('ascii') + b)\n"
           "  out.flush()\n"
           "for _ in range(2):\n"
           "  req = read_msg()\n"
           "  if not req: break\n"
           "  if req.get('method') == 'initialize':\n"
           "    write_msg({'jsonrpc':'2.0','id':req['id'],'result':{'capabilities':{'definitionProvider':True}}})\n"
           "  else:\n"
           "    write_msg({'jsonrpc':'2.0','id':req['id'],'result':{'uri':'file:///workspace/src/core.cc','range':{'start':{'line':42,'character':4}}}})\n";
  }

  core::chat_store chat;
  runtime::runtime_state rt;
  runtime::live_worker worker;
  const std::string attach = "/lsp attach cpp " + py + " -u " + lsp_script.string();
  const auto lr =
      runtime::handle_slash_command(attach, core::room_id{"!agent:pchat"}, chat, rt, worker);
  PCHAT_EXPECT(lr.handled && rt.lsp_servers.size() == 1u);

  // Loopback HTTP server handles:
  //   1) Round 1 OpenAI SSE -> emits lsp_definition tool call
  //   2) Round 2 OpenAI SSE -> verifies tool result has line 42 & emits final answer
  //   3) GET /v1/models -> 404 (triggers Ollama fallback)
  //   4) GET /api/tags  -> 200 Ollama local models list
  auto [ls, port] = bind_loopback();
  PCHAT_EXPECT(ls != kInvalidSock && port != 0);
  bool saw_lsp_tool_schema = false;
  bool saw_lsp_line_42 = false;

  std::thread srv([&] {
    for (int i = 0; i < 4; ++i) {
      native_sock c = ::accept(ls, nullptr, nullptr);
      if (c == kInvalidSock)
        break;
      const std::string req = read_http_request_full(c);
      if (i == 0) {
        saw_lsp_tool_schema = (req.find("lsp_definition") != std::string::npos);
        const std::string sse =
            "data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"call_lsp_1\","
            "\"function\":{\"name\":\"lsp_definition\",\"arguments\":\"{\\\"language\\\":\\\"cpp\\\","
            "\\\"uri\\\":\\\"file:///workspace/src/main.cc\\\",\\\"line\\\":10,\\\"character\\\":2}\"}}]}}]}\n\n"
            "data: [DONE]\n\n";
        send_str(c, "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nContent-Length: " +
                        std::to_string(sse.size()) + "\r\nConnection: close\r\n\r\n" + sse);
      } else if (i == 1) {
        saw_lsp_line_42 = (req.find("src/core.cc") != std::string::npos &&
                           req.find("42") != std::string::npos);
        const std::string sse =
            "data: {\"choices\":[{\"delta\":{\"content\":\"Defined at src/core.cc:42\"}}]}\n\n"
            "data: [DONE]\n\n";
        send_str(c, "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nContent-Length: " +
                        std::to_string(sse.size()) + "\r\nConnection: close\r\n\r\n" + sse);
      } else if (req.starts_with("GET /v1/models")) {
        send_str(c, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
      } else {
        const std::string body =
            R"({"models":[{"name":"qwen2.5-coder:32b"},{"name":"deepseek-r1:14b"}]})";
        send_str(c, "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                        std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
      }
      close_native(c);
    }
    close_native(ls);
  });

  // 1. Live LSP 3.17 agent loop roundtrip.
  runtime::cmd_agent_prompt cmd;
  cmd.room = core::room_id{"!agent:pchat"};
  cmd.target_event_id = "$lsp-1";
  cmd.provider = {runtime::ai_provider_kind::openai, "http://127.0.0.1:" + std::to_string(port),
                  "sk-local", "qwen2.5-coder:32b"};
  cmd.harness.approvals = agent::approval_policy::auto_read_ask_write;  // LSP is read_only -> allowed!
  cmd.turns = {{"user", "Jump to definition", {}, {}}};
  cmd.lsp_servers = rt.lsp_servers;
  worker.execute_sync(cmd);

  bool got_lsp_event = false;
  std::string final_delta;
  for (const auto &ev : worker.drain_events()) {
    if (const auto *te = std::get_if<runtime::ev_agent_tool_event>(&ev)) {
      if (te->tool_name == "lsp_definition" && te->ok &&
          te->output.find("src/core.cc") != std::string::npos) {
        got_lsp_event = true;
      }
    } else if (const auto *d = std::get_if<runtime::ev_agent_delta>(&ev)) {
      final_delta += d->text_delta;
    }
  }
  PCHAT_EXPECT(got_lsp_event);
  PCHAT_EXPECT(final_delta.find("src/core.cc:42") != std::string::npos);

  // 2. Live Local LLM auto-discovery (/v1/models 404 -> Ollama /api/tags fallback).
  worker.execute_sync(runtime::cmd_discover_local_models{
      core::room_id{"!agent:pchat"}, "http://127.0.0.1:" + std::to_string(port), {}});
  const auto devs = worker.drain_events();
  PCHAT_EXPECT(devs.size() == 1u);
  const auto *notice = std::get_if<runtime::ev_notice>(&devs[0]);
  PCHAT_EXPECT(notice != nullptr && !notice->is_error);
  PCHAT_EXPECT(notice->text.find("qwen2.5-coder:32b") != std::string::npos);
  PCHAT_EXPECT(notice->text.find("deepseek-r1:14b") != std::string::npos);

  // Also test OpenAI /v1/models JSON parser directly.
  const auto oai_models =
      agent::client::parse_discovered_models(R"({"data":[{"id":"llama-3.3-70b"}]})");
  PCHAT_EXPECT(oai_models.size() == 1u && oai_models[0] == "llama-3.3-70b");

  srv.join();
  PCHAT_EXPECT(saw_lsp_tool_schema);
  PCHAT_EXPECT(saw_lsp_line_42);

  std::error_code ec;
  std::filesystem::remove(lsp_script, ec);
}

void test_hermes_cron_and_oneshot_scheduler() {
  namespace sch = pchat::agent::scheduler;

  // 2025-01-01 00:00:00 UTC is epoch 1735689600s (Wednesday -> dow=3).
  constexpr core::moment kJan1_2025_0915 = (1735689600LL + 9LL * 3600 + 15LL * 60) * 1000LL;
  const auto cal = sch::utc_from_epoch_ms(kJan1_2025_0915);
  PCHAT_EXPECT(cal.year == 2025 && cal.month == 1 && cal.day == 1 && cal.hour == 9 &&
               cal.minute == 15 && cal.dow == 3);

  sch::hermes_scheduler sched;
  // Invalid cron rejected.
  PCHAT_EXPECT(!sched.add_cron("bad", "75 * * * *", "nope", core::room_id{"!r:m"}).has_value());

  const auto cid = sched.add_cron("standup", "*/15 9-17 * * 1-5", "Summarize git commits",
                                  core::room_id{"!agent:pchat"}, 2);
  PCHAT_EXPECT(cid.has_value());
  const std::string tid =
      sched.add_one_shot("ping", kJan1_2025_0915 + 30'000LL, "Check CI", core::room_id{"!r:m"});
  PCHAT_EXPECT(!tid.empty() && sched.size() == 2u);

  // First tick at 09:15:00 fires cron (not one-shot yet).
  const auto f1 = sched.tick(kJan1_2025_0915);
  PCHAT_EXPECT(f1.size() == 1u && f1[0].name == "standup" && f1[0].runs_completed == 1u);

  // Second tick in the SAME minute (09:15:35) deduplicates cron, fires one-shot!
  const auto f2 = sched.tick(kJan1_2025_0915 + 35'000LL);
  PCHAT_EXPECT(f2.size() == 1u && f2[0].name == "ping");

  // Tick at 09:30:00 fires cron #2 and disables it (max_runs == 2).
  const auto f3 = sched.tick(kJan1_2025_0915 + 15LL * 60'000LL);
  PCHAT_EXPECT(f3.size() == 1u && f3[0].name == "standup" && f3[0].runs_completed == 2u);
  // Tick at 09:45:00 fires nothing because both jobs finished!
  PCHAT_EXPECT(sched.tick(kJan1_2025_0915 + 30LL * 60'000LL).empty());

  // JSON vault persistence roundtrip.
  const std::string saved = sched.serialize_json();
  sch::hermes_scheduler restored;
  PCHAT_EXPECT(restored.restore_json(saved) == 2u);
  PCHAT_EXPECT(restored.list_summary().find("standup") != std::string::npos);

  // Slash commands /cron add|list|remove.
  core::chat_store chat;
  runtime::runtime_state rt;
  runtime::live_worker worker;
  const auto cadd = runtime::handle_slash_command(
      "/cron add nightly 0 3 * * * Run full backup", core::room_id{"!r:m"}, chat, rt, worker);
  PCHAT_EXPECT(cadd.handled && cadd.message.find("cron-1") != std::string::npos);
  const auto clist = runtime::handle_slash_command("/cron list", core::room_id{"!r:m"}, chat, rt, worker);
  PCHAT_EXPECT(clist.handled && clist.message.find("nightly") != std::string::npos);
  const auto crem =
      runtime::handle_slash_command("/cron remove nightly", core::room_id{"!r:m"}, chat, rt, worker);
  PCHAT_EXPECT(crem.handled && rt.scheduler.size() == 0u);
}

}  // namespace

extern "C++" int main() {
  wsa_guard wsa;
  test_sas_v1_interactive_verification_fsm();
  test_megolm_auto_key_sharing_trust_and_rotation();
  test_multi_account_hub();
  test_live_lsp_tool_in_agent_loop_and_local_llm_discovery();
  test_hermes_cron_and_oneshot_scheduler();
  return ::pchat::test::finish("m26_m27");
}
