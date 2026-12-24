// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 28 + Milestone 29 + Issue #51 test suite:
//   * Matrix Room Operations (createRoom with E2EE, join, leave, publicRooms
//     directory, typing, m.read / m.read.private receipts, MSC3440 m.thread)
//   * Issue #51 Non-Invasive Agentic Coding Workspace Envelope (repo/,
//     agent-base/AGENTS.md, actions/, nuances.md, scope-plan.md, toolchain/,
//     junk/, worktrees/) + unobtrusive AGENTS.md onboarding hint
//   * Isolated Git Worktree Sandbox for Swarm workers (slug validation,
//     create_swarm_worktree, diff_swarm_worktree, remove_swarm_worktree)
//   * Full Cold-Restart PCV1 Vault v2 roundtrip (Matrix + Megolm + Device Trust
//     + Multi-Account Hub + Hermes Cron Scheduler + Swarm + Workspace Root)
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

export module pchat.test.m28_m29;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.crypto.olm;
import pchat.store.vault;
import pchat.net.proxy;
import pchat.net.http;
import pchat.proto.matrix.client;
import pchat.agent.harness;
import pchat.agent.swarm;
import pchat.agent.scheduler;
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
  if (::bind(ls, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 || ::listen(ls, 4) != 0) {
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
  char buf[2048];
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

void test_matrix_room_ops_threads_and_directory() {
  namespace mx = pchat::proto::matrix;

  // 1. Wire builders & parsers.
  const auto cr = mx::build_create_room_request("https://mx.test", "tok", "Core Team", "C++26",
                                                false, true);
  PCHAT_EXPECT(cr.method == "POST" && cr.url == "https://mx.test/_matrix/client/v3/createRoom");
  PCHAT_EXPECT(cr.body.find("m.room.encryption") != std::string::npos);
  PCHAT_EXPECT(cr.body.find("m.megolm.v1.aes-sha2") != std::string::npos);

  const auto jr = mx::build_join_room_request("https://mx.test", "tok", "#progressive:mx.test");
  PCHAT_EXPECT(jr.url.find("/_matrix/client/v3/join/%23progressive") != std::string::npos);

  const auto lr = mx::build_leave_room_request("https://mx.test", "tok", "!r:mx.test");
  PCHAT_EXPECT(lr.url.find("/leave") != std::string::npos);

  const auto tr = mx::build_typing_request("https://mx.test", "tok", "!r:mx.test", "@a:mx.test",
                                           true, 15'000);
  PCHAT_EXPECT(tr.method == "PUT" && tr.body.find("\"typing\":true") != std::string::npos);

  const auto rr = mx::build_read_receipt_request("https://mx.test", "tok", "!r:mx.test", "$ev9",
                                                 true);
  PCHAT_EXPECT(rr.url.find("/receipt/m.read.private/") != std::string::npos);

  const auto thr = mx::build_thread_reply_request("https://mx.test", "tok", "!r:mx.test", "txn1",
                                                  "$root1", "Thread reply!");
  PCHAT_EXPECT(thr.body.find("\"rel_type\":\"m.thread\"") != std::string::npos);
  PCHAT_EXPECT(thr.body.find("\"is_falling_back\":true") != std::string::npos);
  PCHAT_EXPECT(thr.body.find("\"event_id\":\"$root1\"") != std::string::npos);

  // 2. Live loopback HTTP verification of createRoom, publicRooms, and MSC3440 thread reply.
  auto [ls, port] = bind_loopback();
  PCHAT_EXPECT(ls != kInvalidSock && port != 0);
  std::thread srv([&] {
    for (int i = 0; i < 3; ++i) {
      native_sock c = ::accept(ls, nullptr, nullptr);
      if (c == kInvalidSock)
        break;
      const std::string req = read_http_full(c);
      if (req.find("/createRoom") != std::string::npos) {
        send_http_json(c, R"({"room_id":"!newroom:loop"})");
      } else if (req.find("/publicRooms") != std::string::npos) {
        send_http_json(
            c, R"({"chunk":[{"room_id":"!pub:loop","name":"Progressive HQ","num_joined_members":128}]})");
      } else {
        send_http_json(c, R"({"event_id":"$thr_ev_99"})");
      }
      close_native(c);
    }
    close_native(ls);
  });

  runtime::live_worker worker;
  runtime::matrix_session sess;
  sess.homeserver = "http://127.0.0.1:" + std::to_string(port);
  sess.access_token = "tok";
  sess.connected = true;

  worker.execute_sync(runtime::cmd_matrix_room_op{
      core::room_id{"!prog:loop"}, runtime::matrix_room_op_kind::create_room, sess, "Alpha",
      "Topic", false, {}});
  worker.execute_sync(runtime::cmd_matrix_room_op{
      core::room_id{"!prog:loop"}, runtime::matrix_room_op_kind::list_public_rooms, sess,
      "Progressive", {}, false, {}});
  worker.execute_sync(runtime::cmd_matrix_room_op{
      core::room_id{"!prog:loop"}, runtime::matrix_room_op_kind::send_thread_reply, sess, "$root1",
      "Hello thread", false, {}});
  srv.join();

  const auto evs = worker.drain_events();
  PCHAT_EXPECT(evs.size() == 3u);
  const auto *n0 = std::get_if<runtime::ev_notice>(&evs[0]);
  const auto *n1 = std::get_if<runtime::ev_notice>(&evs[1]);
  const auto *n2 = std::get_if<runtime::ev_notice>(&evs[2]);
  PCHAT_EXPECT(n0 && n0->text.find("!newroom:loop") != std::string::npos);
  PCHAT_EXPECT(n1 && n1->text.find("Progressive HQ(128)") != std::string::npos);
  PCHAT_EXPECT(n2 && n2->text.find("$thr_ev_99") != std::string::npos);
}

void test_issue51_noninvasive_workspace_and_git_worktree() {
  namespace ws = pchat::agent::workspace;

  const auto base = std::filesystem::temp_directory_path() / "pchat_m29_issue51_env";
  std::error_code ec;
  std::filesystem::remove_all(base, ec);
  std::filesystem::create_directories(base, ec);

  // 1. Before setup: unobtrusive AGENTS.md onboarding hint appears.
  const auto before = ws::inspect_workspace(base);
  PCHAT_EXPECT(!before.has_agents_md);
  PCHAT_EXPECT(before.unobtrusive_hint.find("setting up AGENTS.md") != std::string::npos);

  // 2. /workspace init creates the exact Issue #51 non-invasive envelope without cluttering repo/.
  core::chat_store chat;
  runtime::runtime_state rt;
  runtime::live_worker worker;
  const auto init_reply = runtime::handle_slash_command(
      "/workspace init " + base.string() + " demo-app", core::room_id{"agent:pchat"}, chat, rt,
      worker);
  PCHAT_EXPECT(init_reply.handled && init_reply.message.find("agent-base/AGENTS.md") != std::string::npos);

  const auto env = ws::project_envelope::from_root(base);
  PCHAT_EXPECT(std::filesystem::is_directory(env.repo_dir));
  PCHAT_EXPECT(std::filesystem::is_directory(env.agent_base_dir));
  PCHAT_EXPECT(std::filesystem::is_directory(env.actions_dir));
  PCHAT_EXPECT(std::filesystem::is_directory(env.toolchain_dir));
  PCHAT_EXPECT(std::filesystem::is_directory(env.junk_dir));
  PCHAT_EXPECT(std::filesystem::is_directory(env.worktrees_dir));
  PCHAT_EXPECT(std::filesystem::is_regular_file(env.agents_md_file));
  PCHAT_EXPECT(std::filesystem::is_regular_file(env.nuances_file));
  PCHAT_EXPECT(std::filesystem::is_regular_file(env.scope_plan_file));
  // Repo directory itself remains 100% clean (zero personal agent files inside repo/).
  PCHAT_EXPECT(std::filesystem::is_empty(env.repo_dir));

  const auto after = ws::inspect_workspace(base);
  PCHAT_EXPECT(after.has_agents_md && after.is_noninvasive_envelope &&
               after.unobtrusive_hint.empty());

  // Append a custom nuance and verify load_agent_context_overlay surfaces it cleanly.
  {
    std::ofstream ofs(env.nuances_file, std::ios::app);
    ofs << "- Use local toolchain/bin/gcc-15 for C++26 checks.\n";
  }
  const std::string overlay = ws::load_agent_context_overlay(base);
  PCHAT_EXPECT(overlay.find("AGENTS.md (demo-app)") != std::string::npos);
  PCHAT_EXPECT(overlay.find("gcc-15") != std::string::npos);

  // 3. Isolated Git Worktree Sandbox inside `<project>/repo/` & `<project>/worktrees/`.
  PCHAT_EXPECT(!ws::is_valid_worker_slug("../escape"));
  PCHAT_EXPECT(!ws::is_valid_worker_slug("bad;rm"));
  PCHAT_EXPECT(!ws::is_valid_worker_slug("-flag"));
  PCHAT_EXPECT(ws::is_valid_worker_slug("coder-1"));

  const auto git_init = ws::run_argv_capture({"git", "-C", env.repo_dir.string(), "init"});
  PCHAT_EXPECT(git_init.exit_code == 0);
  (void)ws::run_argv_capture(
      {"git", "-C", env.repo_dir.string(), "config", "user.name", "Progressive Test"});
  (void)ws::run_argv_capture(
      {"git", "-C", env.repo_dir.string(), "config", "user.email", "test@progressive.chat"});
  {
    std::ofstream f(env.repo_dir / "README.md", std::ios::binary);
    f << "original-line\n";
  }
  (void)ws::run_argv_capture({"git", "-C", env.repo_dir.string(), "add", "README.md"});
  const auto commit_r = ws::run_argv_capture(
      {"git", "-C", env.repo_dir.string(), "-c", "commit.gpgsign=false", "commit", "-m",
       "Initial commit"});
  PCHAT_EXPECT(commit_r.exit_code == 0);

  const auto wt = ws::create_swarm_worktree(env.repo_dir, env.worktrees_dir, "coder-1", "HEAD");
  PCHAT_EXPECT(wt.ok && std::filesystem::is_regular_file(wt.path / "README.md"));

  // Modify file ONLY inside isolated worktree -> main repo stays untouched!
  {
    std::ofstream f(wt.path / "README.md", std::ios::binary | std::ios::app);
    f << "isolated-worker-change\n";
  }
  const std::string diff = ws::diff_swarm_worktree(wt.path);
  PCHAT_EXPECT(diff.find("+isolated-worker-change") != std::string::npos);
  {
    std::ifstream orig(env.repo_dir / "README.md", std::ios::binary);
    std::string content((std::istreambuf_iterator<char>(orig)), std::istreambuf_iterator<char>());
    PCHAT_EXPECT(content.find("isolated-worker-change") == std::string::npos);
  }
  PCHAT_EXPECT(ws::remove_swarm_worktree(env.repo_dir, wt));
  PCHAT_EXPECT(!std::filesystem::exists(wt.path, ec));

  std::filesystem::remove_all(base, ec);
}

void test_full_cold_restart_pcv1_vault_persistence() {
  const auto vault_path = std::filesystem::temp_directory_path() / "pchat_m29_cold_restart.pcv1";
  std::error_code ec;
  std::filesystem::remove(vault_path, ec);

  const auto expected_ws = std::filesystem::temp_directory_path() / "pchat_m29_saved_ws";
  {
    runtime::runtime_state rt1;
    rt1.matrix.homeserver = "https://matrix.progressive.chat";
    rt1.matrix.user = core::user_id{"@anton:progressive.chat"};
    rt1.matrix.device_id = "PCHAT26";
    rt1.matrix.access_token = "syt_secret_token";
    rt1.matrix.connected = true;
    (void)rt1.megolm.ensure_outbound("!prog:matrix");

    (void)rt1.device_trust.observe_device("@bob:pchat", "BOB1", "ed_bob", "c_bob", 100);
    (void)rt1.device_trust.mark_verified("@bob:pchat", "BOB1", true, 200);
    (void)rt1.device_trust.observe_device("@eve:pchat", "EVE1", "ed_eve", "c_eve", 100);
    (void)rt1.device_trust.mark_blacklisted("@eve:pchat", "EVE1");

    rt1.accounts.upsert({"main", core::protocol_kind::matrix, "https://mx.a", "@a:a", "", {}, true});
    net::proxy_config tor_p;
    tor_p.kind = core::transport_proxy_kind::tor;
    tor_p.proxy_host = "127.0.0.1";
    tor_p.proxy_port = 9050;
    rt1.accounts.upsert({"tor-anon", core::protocol_kind::matrix, "http://a.onion", "@g:onion", "",
                         tor_p, false});
    PCHAT_EXPECT(rt1.accounts.switch_active("tor-anon"));

    PCHAT_EXPECT(rt1.scheduler.add_cron("digest", "0 9 * * *", "Morning summary",
                                        core::room_id{"!prog:matrix"})
                     .has_value());
    (void)rt1.scheduler.add_one_shot("remind", 1735689600000LL, "Ship release",
                                     core::room_id{"!prog:matrix"});

    rt1.swarm.set_parent_policy(agent::approval_policy::full_auto_sandboxed);
    PCHAT_EXPECT(rt1.swarm.spawn_worker("coder-1", agent::swarm::swarm_role::coder,
                                        agent::harness_profile::progressive_ultra,
                                        agent::approval_policy::full_auto_sandboxed, "claude",
                                        "share", 200'000, "Build M29", 0));
    PCHAT_EXPECT(rt1.swarm.spawn_worker("reviewer-1", agent::swarm::swarm_role::reviewer,
                                        agent::harness_profile::deepseek,
                                        agent::approval_policy::read_only_plan, "claude", "inherit",
                                        100'000, "Audit M29", 0));
    PCHAT_EXPECT(rt1.swarm.record_token_usage("coder-1", 12500));
    rt1.executor.set_workspace(expected_ws);

    const auto snap = rt1.capture_snapshot();
    PCHAT_EXPECT(store::save_encrypted_vault_file(vault_path, snap, "ultra-passphrase-2026"));
  }

  // Wrong passphrase MUST fail decryption.
  PCHAT_EXPECT(!store::load_encrypted_vault_file(vault_path, "wrong-pass").has_value());

  // Cold restart into brand-new runtime_state restores EVERY subsystem!
  const auto loaded = store::load_encrypted_vault_file(vault_path, "ultra-passphrase-2026");
  PCHAT_EXPECT(loaded.has_value());
  runtime::runtime_state rt2;
  rt2.apply_snapshot(*loaded);

  PCHAT_EXPECT(rt2.matrix.connected && rt2.matrix.user.value == "@anton:progressive.chat");
  PCHAT_EXPECT(rt2.megolm.inbound_count() == 1u);
  PCHAT_EXPECT(rt2.device_trust.should_encrypt_for("@bob:pchat", "BOB1", true));
  PCHAT_EXPECT(!rt2.device_trust.should_encrypt_for("@eve:pchat", "EVE1", false));
  PCHAT_EXPECT(rt2.accounts.count() == 2u);
  PCHAT_EXPECT(rt2.accounts.active() != nullptr && rt2.accounts.active()->alias == "tor-anon");
  PCHAT_EXPECT(rt2.accounts.active()->proxy.kind == core::transport_proxy_kind::tor);
  PCHAT_EXPECT(rt2.scheduler.size() == 2u);
  PCHAT_EXPECT(rt2.swarm.member_count() == 2u && rt2.swarm.total_tokens_used() == 12500u);
  PCHAT_EXPECT(rt2.executor.workspace() == expected_ws);

  std::filesystem::remove(vault_path, ec);
}

}  // namespace

extern "C++" int main() {
  wsa_guard wsa;
  test_matrix_room_ops_threads_and_directory();
  test_issue51_noninvasive_workspace_and_git_worktree();
  test_full_cold_restart_pcv1_vault_persistence();
  return ::pchat::test::finish("m28_m29");
}
