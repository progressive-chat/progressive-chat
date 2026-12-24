// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 30 + Milestone 31 test suite:
//   * M30: Live OIDC Authorization Code + PKCE (S256) + MSC2966 Dynamic Client
//     Registration + RFC 8252 Loopback Callback Listener (with constant-time
//     CSRF state rejection) + /account/whoami + Refresh Token + PCV1 Vault
//   * M30: MSC4186 Sliding Sync media attachment & read-receipt ingestion +
//     structured Public Room Directory payloads
//   * M31: Swarm Worktree atomic apply_swarm_worktree (modified + untracked new
//     files) + /worktree review|apply + toolchain-aware runner (repo/ cwd &
//     toolchain/bin prepended to PATH)
//   * M31: Live MSC3916 Authenticated Media download + AES-256-CTR decrypt +
//     constant-time SHA-256 tamper rejection + PNG header dimensions + media_cache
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

export module pchat.test.m30_m31;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.store.vault;
import pchat.net.url;
import pchat.net.proxy;
import pchat.net.http;
import pchat.net.transport;
import pchat.proto.matrix;
import pchat.proto.matrix.client;
import pchat.proto.matrix.oidc;
import pchat.proto.matrix.media;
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

void send_http_raw(native_sock c, std::string_view status, std::string_view ctype,
                   std::string_view body) {
  const std::string resp =
      "HTTP/1.1 " + std::string(status) + "\r\nContent-Type: " + std::string(ctype) +
      "\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" +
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

void test_m30_oidc_pkce_loopback_refresh_and_vault() {
  namespace mx = pchat::proto::matrix;

  // 1. URL decode & callback parser unit checks.
  PCHAT_EXPECT(net::url_decode("hello%20world+ok%21", true) == "hello world ok!");
  const auto parsed_cb = mx::parse_oidc_callback_target("/callback?code=c123&state=s%2D9");
  PCHAT_EXPECT(parsed_cb.ok && parsed_cb.code == "c123" && parsed_cb.state == "s-9");

  // 2. Start live mock OIDC + Matrix homeserver on loopback.
  auto [ls, port] = bind_loopback();
  PCHAT_EXPECT(ls != kInvalidSock && port != 0);
  const std::string base = "http://127.0.0.1:" + std::to_string(port);

  std::string captured_verifier;
  std::thread srv([&] {
    // Expect 5 HTTP requests: auth_metadata, register, token(code), whoami, token(refresh).
    for (int i = 0; i < 5; ++i) {
      native_sock c = ::accept(ls, nullptr, nullptr);
      if (c == kInvalidSock)
        break;
      const std::string req = read_http_full(c);
      if (req.find("/_matrix/client/v1/auth_metadata") != std::string::npos) {
        send_http_raw(c, "200 OK", "application/json",
                      R"({"issuer":")" + base + R"(","authorization_endpoint":")" + base +
                          R"(/oidc/auth","token_endpoint":")" + base +
                          R"(/oidc/token","registration_endpoint":")" + base + R"(/oidc/register"})");
      } else if (req.find("/oidc/register") != std::string::npos) {
        send_http_raw(c, "200 OK", "application/json", R"({"client_id":"dyn-pchat-01"})");
      } else if (req.find("/oidc/token") != std::string::npos) {
        if (req.find("grant_type=authorization_code") != std::string::npos) {
          if (const std::size_t vp = req.find("code_verifier="); vp != std::string::npos)
            captured_verifier = req.substr(vp + 14);
          send_http_raw(
              c, "200 OK", "application/json",
              R"({"access_token":"at_oidc_1","refresh_token":"rt_oidc_1","token_type":"Bearer","expires_in":3600})");
        } else if (req.find("grant_type=refresh_token") != std::string::npos &&
                   req.find("refresh_token=rt_oidc_1") != std::string::npos) {
          send_http_raw(
              c, "200 OK", "application/json",
              R"({"access_token":"at_oidc_2","refresh_token":"rt_oidc_2","token_type":"Bearer","expires_in":7200})");
        } else {
          send_http_raw(c, "400 Bad Request", "application/json",
                        R"({"error":"invalid_grant"})");
        }
      } else if (req.find("/_matrix/client/v3/account/whoami") != std::string::npos) {
        send_http_raw(c, "200 OK", "application/json",
                      R"({"user_id":"@anton:oidc.test","device_id":"OIDCDEV1"})");
      } else {
        send_http_raw(c, "404 Not Found", "application/json", R"({"errcode":"M_NOT_FOUND"})");
      }
      close_native(c);
    }
    close_native(ls);
  });

  // 3. Bind RFC 8252 loopback OIDC redirect listener.
  mx::oidc::oidc_loopback_listener listener;
  PCHAT_EXPECT(listener.bind_loopback(0));
  PCHAT_EXPECT(listener.port() != 0);
  const std::string redir = listener.redirect_uri();

  // 4. Discovery + MSC2966 Dynamic Client Registration + PKCE S256 generation.
  runtime::live_worker worker;
  worker.execute_sync(runtime::cmd_matrix_oidc{core::room_id{"!prog:matrix"}, base, {}, redir, true});
  auto evs1 = worker.drain_events();
  PCHAT_EXPECT(evs1.size() == 1u);
  const auto *ready = std::get_if<runtime::ev_matrix_oidc_ready>(&evs1[0]);
  PCHAT_EXPECT(ready != nullptr && ready->error.empty());
  PCHAT_EXPECT(ready->client_id == "dyn-pchat-01");
  PCHAT_EXPECT(ready->authorize_url.find("code_challenge_method=S256") != std::string::npos);
  PCHAT_EXPECT(!ready->pkce.verifier.empty() && !ready->pkce.state.empty());

  // 5. Loopback CSRF guard: wrong state MUST be rejected.
  {
    std::thread bad_browser([&] {
      net::http_request req;
      req.method = "GET";
      req.url = redir + "?code=evil_code&state=WRONG_STATE";
      const auto resp = net::perform_http(req);
      PCHAT_EXPECT(resp.status == 400);
    });
    const auto bad_cb = listener.wait_for_callback(ready->pkce.state, 5'000);
    bad_browser.join();
    PCHAT_EXPECT(!bad_cb.ok && bad_cb.code.empty());
    PCHAT_EXPECT(bad_cb.error.find("state mismatch") != std::string::npos);
  }

  // 6. Valid browser OIDC redirect delivers authorization code cleanly.
  mx::oidc_callback_params good_cb;
  {
    std::thread good_browser([&] {
      net::http_request req;
      req.method = "GET";
      req.url = redir + "?code=auth_code_99&state=" + net::url_encode(ready->pkce.state);
      const auto resp = net::perform_http(req);
      PCHAT_EXPECT(resp.status == 200);
    });
    good_cb = listener.wait_for_callback(ready->pkce.state, 5'000);
    good_browser.join();
  }
  PCHAT_EXPECT(good_cb.ok && good_cb.code == "auth_code_99" && good_cb.state == ready->pkce.state);
  listener.close();

  // 7. Exchange code + PKCE verifier -> access_token + refresh_token + /account/whoami.
  worker.execute_sync(runtime::cmd_matrix_oidc_exchange{
      core::room_id{"!prog:matrix"}, base, ready->meta, ready->client_id, redir, good_cb.code,
      ready->pkce.verifier, {}});
  auto evs2 = worker.drain_events();
  PCHAT_EXPECT(evs2.size() == 1u);
  const auto *logged = std::get_if<runtime::ev_matrix_logged_in>(&evs2[0]);
  PCHAT_EXPECT(logged != nullptr && logged->result.ok);
  PCHAT_EXPECT(logged->result.user.value == "@anton:oidc.test");
  PCHAT_EXPECT(logged->result.device_id == "OIDCDEV1");
  PCHAT_EXPECT(logged->result.access_token == "at_oidc_1");
  PCHAT_EXPECT(logged->refresh_token == "rt_oidc_1");
  PCHAT_EXPECT(captured_verifier == ready->pkce.verifier);

  // 8. Refresh access_token via refresh_token and persist in encrypted PCV1 Vault.
  runtime::runtime_state rt;
  rt.matrix.homeserver = base;
  rt.matrix.user = logged->result.user;
  rt.matrix.device_id = logged->result.device_id;
  rt.matrix.access_token = logged->result.access_token;
  rt.matrix.refresh_token = logged->refresh_token;
  rt.matrix.oidc_client_id = logged->oidc_client_id;
  rt.matrix.oidc_token_endpoint = logged->oidc_token_endpoint;
  rt.matrix.connected = true;

  worker.execute_sync(runtime::cmd_matrix_oidc_refresh{core::room_id{"!prog:matrix"}, rt.matrix, {}});
  srv.join();

  auto evs3 = worker.drain_events();
  PCHAT_EXPECT(evs3.size() == 1u);
  const auto *ref = std::get_if<runtime::ev_matrix_token_refreshed>(&evs3[0]);
  PCHAT_EXPECT(ref != nullptr && ref->error.empty());
  PCHAT_EXPECT(ref->access_token == "at_oidc_2" && ref->refresh_token == "rt_oidc_2");
  rt.matrix.access_token = ref->access_token;
  rt.matrix.refresh_token = ref->refresh_token;

  const auto vault_path = std::filesystem::temp_directory_path() / "pchat_m30_oidc_vault.pcv1";
  std::error_code ec;
  std::filesystem::remove(vault_path, ec);
  PCHAT_EXPECT(store::save_encrypted_vault_file(vault_path, rt.capture_snapshot(), "oidc-pass"));
  const auto restored_snap = store::load_encrypted_vault_file(vault_path, "oidc-pass");
  PCHAT_EXPECT(restored_snap.has_value());
  runtime::runtime_state rt2;
  rt2.apply_snapshot(*restored_snap);
  PCHAT_EXPECT(rt2.matrix.connected && rt2.matrix.access_token == "at_oidc_2");
  PCHAT_EXPECT(rt2.matrix.refresh_token == "rt_oidc_2");
  PCHAT_EXPECT(rt2.matrix.oidc_client_id == "dyn-pchat-01");
  PCHAT_EXPECT(rt2.matrix.oidc_token_endpoint == base + "/oidc/token");
  std::filesystem::remove(vault_path, ec);
}

void test_m30_sliding_sync_media_and_receipts() {
  namespace mx = pchat::proto::matrix;

  core::chat_store store;
  mx::sliding_sync_session ss;
  const std::string raw = R"({
    "pos": "s_pos_42",
    "lists": {
      "visible_rooms": {
        "count": 1,
        "ops": [{"op": "SYNC", "range": [0, 0], "room_ids": ["!media:test"]}]
      }
    },
    "rooms": {
      "!media:test": {
        "name": "Design Lab",
        "notification_count": 3,
        "highlight_count": 1,
        "timeline": [
          {
            "event_id": "$img1",
            "sender": "@bob:test",
            "origin_server_ts": 1735000001000,
            "type": "m.room.message",
            "content": {
              "msgtype": "m.image",
              "body": "diagram.png",
              "file": {
                "v": "v2",
                "url": "mxc://test/abc123",
                "iv": "AAAAAAAAAAAAAAAAAAAAAA",
                "hashes": {"sha256": "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"},
                "key": {"kty": "oct", "alg": "A256CTR", "ext": true, "key_ops": ["encrypt","decrypt"], "k": "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"}
              },
              "info": {
                "mimetype": "image/png",
                "w": 640,
                "h": 480,
                "size": 12345,
                "xyz.amorgan.blurhash": "LEHV6nWB2yk8pyo0adR*.7kCMdnj"
              }
            }
          }
        ]
      }
    },
    "extensions": {
      "receipts": {
        "rooms": {
          "!media:test": {
            "content": {
              "$img1": {
                "m.read.private": {
                  "@anton:test": {"ts": 1735000002000}
                }
              }
            }
          }
        }
      }
    }
  })";

  const auto out = ss.ingest(store, core::account_id{"mx"}, "@anton:test", raw);
  PCHAT_EXPECT(out.ok && out.pos == "s_pos_42" && out.events_added == 1u);
  const auto *rs = store.find_room("!media:test");
  PCHAT_EXPECT(rs != nullptr && rs->name == "Design Lab");
  // Private receipt from self cleared unread & highlight counters.
  PCHAT_EXPECT(rs->unread_count == 0u && rs->highlight_count == 0u);
  const auto *tl = store.timeline_of("!media:test");
  PCHAT_EXPECT(tl != nullptr && tl->size() == 1u);
  PCHAT_EXPECT((*tl)[0].kind == core::message_kind::media);
  PCHAT_EXPECT((*tl)[0].attachment.has_value());
  PCHAT_EXPECT((*tl)[0].attachment->encrypted &&
               (*tl)[0].attachment->mxc_url == "mxc://test/abc123" &&
               (*tl)[0].attachment->width == 640u && (*tl)[0].attachment->height == 480u &&
               (*tl)[0].attachment->blurhash == "LEHV6nWB2yk8pyo0adR*.7kCMdnj");
}

void test_m31_worktree_apply_and_toolchain_runner() {
  namespace ws = pchat::agent::workspace;

  const auto base = std::filesystem::temp_directory_path() / "pchat_m31_worktree_env";
  std::error_code ec;
  std::filesystem::remove_all(base, ec);

  const auto sc = ws::scaffold_noninvasive_workspace(base, "m31-demo");
  PCHAT_EXPECT(sc.ok);
  const auto env = sc.envelope;
  std::filesystem::create_directories(env.toolchain_dir / "bin", ec);

  // 1. Initialize clean repo inside `<project>/repo/`.
  PCHAT_EXPECT(ws::run_argv_capture({"git", "-C", env.repo_dir.string(), "init"}).exit_code == 0);
  (void)ws::run_argv_capture(
      {"git", "-C", env.repo_dir.string(), "config", "user.name", "Progressive Test"});
  (void)ws::run_argv_capture(
      {"git", "-C", env.repo_dir.string(), "config", "user.email", "test@progressive.chat"});
  {
    std::ofstream f(env.repo_dir / "README.md", std::ios::binary);
    f << "base-line\n";
  }
  (void)ws::run_argv_capture({"git", "-C", env.repo_dir.string(), "add", "README.md"});
  PCHAT_EXPECT(ws::run_argv_capture({"git", "-C", env.repo_dir.string(), "-c",
                                     "commit.gpgsign=false", "commit", "-m", "Base"})
                   .exit_code == 0);

  // 2. Create Swarm worktree via slash command, edit README.md AND create untracked feature.txt.
  core::chat_store chat;
  runtime::runtime_state rt;
  runtime::live_worker worker;
  rt.executor.set_workspace(base);

  const auto c_rep = runtime::handle_slash_command(
      "/worktree create coder-m31", core::room_id{"agent:pchat"}, chat, rt, worker);
  PCHAT_EXPECT(c_rep.handled && rt.active_worktrees.contains("coder-m31"));
  const auto wt_path = rt.active_worktrees.at("coder-m31").path;

  {
    std::ofstream f(wt_path / "README.md", std::ios::binary | std::ios::app);
    f << "swarm-applied-change\n";
  }
  {
    std::ofstream f(wt_path / "feature.txt", std::ios::binary);
    f << "new-file-from-worktree\n";
  }

  // Review loads diff into Diff Review pane state.
  const auto rev_rep = runtime::handle_slash_command(
      "/worktree review coder-m31", core::room_id{"agent:pchat"}, chat, rt, worker);
  PCHAT_EXPECT(rev_rep.handled && rt.active_diff_worktree == "coder-m31");
  PCHAT_EXPECT(rt.active_diff_text.find("+swarm-applied-change") != std::string::npos);

  // Apply atomically transfers both modified and new files into `<project>/repo/` and removes worktree.
  const auto app_rep = runtime::handle_slash_command(
      "/worktree apply coder-m31", core::room_id{"agent:pchat"}, chat, rt, worker);
  PCHAT_EXPECT(app_rep.handled && app_rep.message.find("Applied worktree") != std::string::npos);
  PCHAT_EXPECT(!rt.active_worktrees.contains("coder-m31"));
  PCHAT_EXPECT(rt.active_diff_worktree.empty());

  {
    std::ifstream orig(env.repo_dir / "README.md", std::ios::binary);
    std::string body((std::istreambuf_iterator<char>(orig)), std::istreambuf_iterator<char>());
    PCHAT_EXPECT(body.find("swarm-applied-change") != std::string::npos);
  }
  {
    std::ifstream nf(env.repo_dir / "feature.txt", std::ios::binary);
    std::string body((std::istreambuf_iterator<char>(nf)), std::istreambuf_iterator<char>());
    PCHAT_EXPECT(body.find("new-file-from-worktree") != std::string::npos);
  }

  // 3. Toolchain PATH builder & live `run_in_project_toolchain` (cwd = repo/, PATH starts with toolchain/bin).
  const std::string p1 = ws::build_toolchain_path_env(base, "/usr/bin");
  const std::string p2 = ws::build_toolchain_path_env(base, p1);
  PCHAT_EXPECT(p1 == p2);  // Deduplicated idempotently.

#if defined(_WIN32)
  const std::string py = "python";
#else
  const std::string py = "python3";
#endif
  const auto run_out = ws::run_in_project_toolchain(
      base, {py, "-c", "import os; print(os.getcwd() + '|||' + os.environ.get('PATH', ''))"});
  PCHAT_EXPECT(run_out.exit_code == 0);
  const std::size_t sep = run_out.output.find("|||");
  PCHAT_EXPECT(sep != std::string::npos);
  const std::string reported_cwd = run_out.output.substr(0, sep);
  const std::string reported_path = run_out.output.substr(sep + 3);
  PCHAT_EXPECT(reported_cwd.find("repo") != std::string::npos);
  PCHAT_EXPECT(reported_path.find("toolchain") != std::string::npos);

  std::filesystem::remove_all(base, ec);
}

void test_m31_e2ee_media_download_decrypt_and_cache() {
  namespace media = pchat::proto::matrix::media;

  // Build minimal valid 24-byte PNG header (320x240) and encrypt with AES-256-CTR + SHA-256.
  const crypto::byte_vec png_bytes = {
      0x89, 'P',  'N',  'G',  0x0D, 0x0A, 0x1A, 0x0A,  // PNG signature
      0x00, 0x00, 0x00, 0x0D, 'I',  'H',  'D',  'R',   // IHDR chunk header
      0x00, 0x00, 0x01, 0x40,                          // width = 320
      0x00, 0x00, 0x00, 0xF0                           // height = 240
  };
  const auto dims0 = media::inspect_image_dimensions(png_bytes);
  PCHAT_EXPECT(dims0.is_image && dims0.format_label == "PNG" && dims0.width == 320u &&
               dims0.height == 240u);

  auto enc = media::encrypt_matrix_attachment(png_bytes, "image/png");
  enc.info.url = "mxc://loop/good_png";
  const std::string enc_json =
      core::json::dump_canonical(media::serialize_encrypted_file_json(enc.info));

  auto tampered_ct = enc.ciphertext;
  tampered_ct[0] ^= 0xFFu;

  auto [ls, port] = bind_loopback();
  PCHAT_EXPECT(ls != kInvalidSock && port != 0);
  const std::string base = "http://127.0.0.1:" + std::to_string(port);

  std::thread srv([&] {
    for (int i = 0; i < 2; ++i) {
      native_sock c = ::accept(ls, nullptr, nullptr);
      if (c == kInvalidSock)
        break;
      const std::string req = read_http_full(c);
      if (req.find("/_matrix/client/v1/media/download/loop/good_png") != std::string::npos) {
        send_http_raw(c, "200 OK", "application/octet-stream",
                      std::string_view(reinterpret_cast<const char *>(enc.ciphertext.data()),
                                       enc.ciphertext.size()));
      } else {
        send_http_raw(c, "200 OK", "application/octet-stream",
                      std::string_view(reinterpret_cast<const char *>(tampered_ct.data()),
                                       tampered_ct.size()));
      }
      close_native(c);
    }
    close_native(ls);
  });

  runtime::live_worker worker;
  runtime::matrix_session sess;
  sess.homeserver = base;
  sess.access_token = "tok_media";
  sess.connected = true;

  // 1. Valid encrypted media downloads, verifies SHA-256, decrypts, and parses PNG 320x240.
  worker.execute_sync(runtime::cmd_matrix_media_download{
      core::room_id{"!prog:loop"}, "$ev1", sess, "mxc://loop/good_png", "preview.png", "image/png",
      enc_json, {}});
  // 2. Tampered ciphertext MUST fail constant-time SHA-256 verification.
  worker.execute_sync(runtime::cmd_matrix_media_download{
      core::room_id{"!prog:loop"}, "$ev2", sess, "mxc://loop/tampered_png", "evil.png", "image/png",
      enc_json, {}});
  srv.join();

  const auto evs = worker.drain_events();
  PCHAT_EXPECT(evs.size() == 2u);
  const auto *good = std::get_if<runtime::ev_matrix_media_downloaded>(&evs[0]);
  const auto *bad = std::get_if<runtime::ev_matrix_media_downloaded>(&evs[1]);
  PCHAT_EXPECT(good != nullptr && good->error.empty());
  PCHAT_EXPECT(good->encrypted && good->sha256_verified);
  PCHAT_EXPECT(good->format_label == "PNG" && good->width == 320u && good->height == 240u);
  PCHAT_EXPECT(good->bytes == png_bytes);

  PCHAT_EXPECT(bad != nullptr && !bad->error.empty() && bad->bytes.empty());

  media::media_cache cache;
  cache.put_ready(good->mxc_uri, good->filename, good->mimetype, good->bytes, good->encrypted,
                  good->sha256_verified);
  const auto *entry = cache.find("mxc://loop/good_png");
  PCHAT_EXPECT(entry != nullptr && entry->status == media::media_cache_status::ready &&
               entry->width == 320u && entry->sha256_verified);
}

}  // namespace

extern "C++" int main() {
  wsa_guard wsa;
  test_m30_oidc_pkce_loopback_refresh_and_vault();
  test_m30_sliding_sync_media_and_receipts();
  test_m31_worktree_apply_and_toolchain_runner();
  test_m31_e2ee_media_download_decrypt_and_cache();
  return ::pchat::test::finish("m30_m31");
}
