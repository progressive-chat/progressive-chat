// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 69 + Milestone 70 test suite:
//   * M69: Matrix Spec 11.12.2 Megolm room key export/import (PBKDF2-HMAC-SHA512 + AES-256-CTR
//          + HMAC-SHA256) with decrypt round-trip & wrong-passphrase rejection, /edits revision
//          history, and /devtools event|state live Matrix state PUT
//   * M70: Cordis user-defined pre/post-tool hooks (/hook add|list|remove + blocking enforcement
//          + Vault v4 persistence), Hermes self-evolving skills (/skill save|show|use|list|delete
//          + live Gemini SSE dispatch + Vault v4), autocomplete, /doctor, and Native C ABI
//          pchat_ios_skills_hooks_json() / pchat_ios_worktree_diff_text()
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
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m69_m70;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.crypto.olm;
import pchat.store.vault;
import pchat.proto.matrix.client;
import pchat.agent.harness;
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

struct recorded_req {
  std::string method;
  std::string path;
  std::string body;
};

class mock_m69_m70_server {
 public:
  bool start(std::size_t expected_requests) {
    expected_requests_ = expected_requests;
    listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd_ == kInvalidSock)
      return false;
    int yes = 1;
    ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&yes),
                 sizeof(yes));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(listen_fd_, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0)
      return false;
    socklen_t len = sizeof(addr);
    if (::getsockname(listen_fd_, reinterpret_cast<sockaddr *>(&addr), &len) != 0)
      return false;
    port_ = ntohs(addr.sin_port);
    if (::listen(listen_fd_, 8) != 0)
      return false;
    thread_ = std::thread([this] { serve(); });
    return true;
  }

  void stop() {
    stop_.store(true, std::memory_order_relaxed);
    if (listen_fd_ != kInvalidSock) {
#if defined(_WIN32)
      ::shutdown(listen_fd_, SD_BOTH);
#else
      ::shutdown(listen_fd_, SHUT_RDWR);
#endif
      if (port_ != 0) {
        native_sock wake = ::socket(AF_INET, SOCK_STREAM, 0);
        if (wake != kInvalidSock) {
          sockaddr_in dst{};
          dst.sin_family = AF_INET;
          dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
          dst.sin_port = htons(port_);
          (void)::connect(wake, reinterpret_cast<sockaddr *>(&dst), sizeof(dst));
          close_native(wake);
        }
      }
      close_native(listen_fd_);
      listen_fd_ = kInvalidSock;
    }
    if (thread_.joinable())
      thread_.join();
  }

  ~mock_m69_m70_server() { stop(); }

  [[nodiscard]] std::string base_url() const {
    return "http://127.0.0.1:" + std::to_string(port_);
  }

  [[nodiscard]] std::vector<recorded_req> requests() const {
    std::lock_guard<std::mutex> lk(mu_);
    return requests_;
  }

 private:
  native_sock listen_fd_ = kInvalidSock;
  std::uint16_t port_ = 0;
  std::size_t expected_requests_ = 0;
  std::atomic<bool> stop_{false};
  std::thread thread_;
  mutable std::mutex mu_;
  std::vector<recorded_req> requests_;

  void serve() {
    for (std::size_t i = 0; i < expected_requests_ && !stop_.load(std::memory_order_relaxed); ++i) {
      native_sock c = ::accept(listen_fd_, nullptr, nullptr);
      if (c == kInvalidSock || stop_.load(std::memory_order_relaxed)) {
        if (c != kInvalidSock)
          close_native(c);
        break;
      }
      std::string raw;
      char buf[4096];
      std::size_t header_end = std::string::npos;
      std::size_t content_len = 0;
      for (;;) {
        const auto n = ::recv(c, buf, sizeof(buf), 0);
        if (n <= 0)
          break;
        raw.append(buf, static_cast<std::size_t>(n));
        if (header_end == std::string::npos) {
          header_end = raw.find("\r\n\r\n");
          if (header_end != std::string::npos) {
            std::string hdrs = raw.substr(0, header_end);
            for (char &ch : hdrs)
              ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (const auto cl = hdrs.find("content-length:"); cl != std::string::npos) {
              const auto eol = hdrs.find("\r\n", cl);
              std::string val = hdrs.substr(
                  cl + 15, eol == std::string::npos ? std::string::npos : eol - cl - 15);
              const auto first = val.find_first_not_of(" \t");
              if (first != std::string::npos) {
                val = val.substr(first);
                (void)std::from_chars(val.data(), val.data() + val.size(), content_len);
              }
            }
          }
        }
        if (header_end != std::string::npos && raw.size() >= header_end + 4 + content_len)
          break;
      }

      if (header_end != std::string::npos) {
        const auto first_eol = raw.find("\r\n");
        const std::string req_line = raw.substr(0, first_eol);
        const auto sp1 = req_line.find(' ');
        const auto sp2 = sp1 == std::string::npos ? std::string::npos : req_line.find(' ', sp1 + 1);
        const std::string method = sp1 == std::string::npos ? "" : req_line.substr(0, sp1);
        const std::string path = (sp1 != std::string::npos && sp2 != std::string::npos)
                                     ? req_line.substr(sp1 + 1, sp2 - sp1 - 1)
                                     : "";
        const std::string body = raw.substr(header_end + 4, content_len);
        {
          std::lock_guard<std::mutex> lk(mu_);
          requests_.push_back({method, path, body});
        }

        std::string ctype = "application/json";
        std::string resp_body = R"({"event_id":"$state69"})";
        if (path.find(":streamGenerateContent") != std::string::npos) {
          ctype = "text/event-stream";
          resp_body =
              "data: {\"candidates\":[{\"content\":{\"role\":\"model\",\"parts\":[{\"text\":\"Skill review OK.\"}]},\"finishReason\":\"STOP\"}],\"usageMetadata\":{\"promptTokenCount\":35,\"candidatesTokenCount\":10}}\n\n";
        }
        const std::string wire =
            "HTTP/1.1 200 OK\r\nContent-Type: " + ctype +
            "\r\nContent-Length: " + std::to_string(resp_body.size()) +
            "\r\nConnection: close\r\n\r\n" + resp_body;
        (void)::send(c, wire.data(), static_cast<int>(wire.size()), 0);
      }
      close_native(c);
    }
  }
};

}  // namespace

extern "C++" int main() {
  wsa_guard wsa;

  const std::filesystem::path tmp_ws =
      std::filesystem::temp_directory_path() / "pchat_m69_m70_ws";
  std::error_code ec;
  std::filesystem::remove_all(tmp_ws, ec);
  std::filesystem::create_directories(tmp_ws, ec);

  // 1. M69: Matrix Spec 11.12.2 Megolm Room Key Export/Import round-trip & decrypt proof
  core::chat_store store;
  const core::room_id sec_room{"!sec69:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = sec_room;
    rs.name = "Security Lab";
    rs.protocol = core::protocol_kind::matrix;
    rs.encryption = core::encryption_state::verified;
    store.rooms.push_back(std::move(rs));
    store.active_room = sec_room;

    core::timeline_event ev;
    ev.id = core::event_id{"$ev69"};
    ev.room = sec_room;
    ev.sender = core::user_id{"@anton:progressive.chat"};
    ev.sender_display_name = "Anton";
    ev.body = "Original draft v1";
    ev.outgoing = true;
    ev.encrypted = true;
    store.append_event(std::move(ev));
  }

  runtime::runtime_state rt_src;
  rt_src.executor.set_workspace(tmp_ws);
  auto &out_sess = rt_src.megolm.ensure_outbound(sec_room.value);
  const std::string sid = out_sess.session_id();
  const std::string secret_plain = R"({"type":"m.room.message","content":{"body":"Top Secret M69"}})";
  const std::string ct_b64 = out_sess.encrypt(std::span<const std::uint8_t>(
      reinterpret_cast<const std::uint8_t *>(secret_plain.data()), secret_plain.size()));

  runtime::live_worker worker;
  const auto r_exp = runtime::handle_slash_command(
      "/e2ee export-keys junk/megolm-keys.txt StrongPass69!", sec_room, store, rt_src, worker);
  PCHAT_EXPECT(r_exp.handled);
  PCHAT_EXPECT(r_exp.message.find("Exported 1 Megolm room key") != std::string::npos);

  // Verify armored Element/Voyage format on disk
  {
    std::ifstream ifs(tmp_ws / "junk" / "megolm-keys.txt");
    PCHAT_EXPECT(static_cast<bool>(ifs));
    const std::string raw((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    PCHAT_EXPECT(raw.find("-----BEGIN MEGOLM SESSION DATA-----") != std::string::npos);
    PCHAT_EXPECT(raw.find("-----END MEGOLM SESSION DATA-----") != std::string::npos);
  }

  // Fresh runtime: wrong passphrase rejected, right passphrase imports key and decrypts ciphertext!
  runtime::runtime_state rt_dst;
  rt_dst.executor.set_workspace(tmp_ws);
  const auto r_bad = runtime::handle_slash_command(
      "/e2ee import-keys junk/megolm-keys.txt WrongPass", sec_room, store, rt_dst, worker);
  PCHAT_EXPECT(r_bad.handled && r_bad.message.find("failed") != std::string::npos);
  PCHAT_EXPECT(rt_dst.megolm.inbound_count() == 0u);

  const auto r_imp = runtime::handle_slash_command(
      "/e2ee import-keys junk/megolm-keys.txt StrongPass69!", sec_room, store, rt_dst, worker);
  PCHAT_EXPECT(r_imp.handled && r_imp.message.find("Imported 1/1") != std::string::npos);
  const auto *imported_sess = rt_dst.megolm.find_inbound(sid);
  PCHAT_EXPECT(imported_sess != nullptr);
  const auto dec = imported_sess->decrypt(ct_b64);
  PCHAT_EXPECT(dec.has_value());
  const std::string dec_str(reinterpret_cast<const char *>(dec->plaintext.data()),
                            dec->plaintext.size());
  PCHAT_EXPECT(dec_str == secret_plain);

  // 2. M69: /edits history after /edit + sed, and /devtools event + live /devtools state PUT
  (void)runtime::handle_slash_command("/edit $ev69 Revised draft v2", sec_room, store, rt_dst, worker);
  (void)runtime::try_handle_sed_substitution("s/v2/v3-final/", sec_room, store, rt_dst, worker);
  const auto r_edits =
      runtime::handle_slash_command("/edits $ev69", sec_room, store, rt_dst, worker);
  PCHAT_EXPECT(r_edits.handled);
  PCHAT_EXPECT(r_edits.message.find("2 prior revision(s)") != std::string::npos);
  PCHAT_EXPECT(r_edits.message.find("Original draft v1") != std::string::npos);
  PCHAT_EXPECT(r_edits.message.find("Revised draft v2") != std::string::npos);
  PCHAT_EXPECT(r_edits.message.find("Revised draft v3-final") != std::string::npos);

  const auto r_dt_ev =
      runtime::handle_slash_command("/devtools event $ev69", sec_room, store, rt_dst, worker);
  PCHAT_EXPECT(r_dt_ev.handled);
  PCHAT_EXPECT(r_dt_ev.message.find("\"event_id\":\"$ev69\"") != std::string::npos);
  PCHAT_EXPECT(r_dt_ev.message.find("\"edit_count\":2") != std::string::npos);

  mock_m69_m70_server srv;
  PCHAT_EXPECT(srv.start(2));  // 1: /devtools state PUT, 2: /skill use live Gemini SSE

  rt_dst.matrix.connected = true;
  rt_dst.matrix.homeserver = srv.base_url();
  rt_dst.matrix.access_token = "tok69";
  rt_dst.matrix.user = core::user_id{"@anton:progressive.chat"};
  rt_dst.provider.kind = runtime::ai_provider_kind::gemini;
  rt_dst.provider.base_url = srv.base_url();
  rt_dst.provider.secret = "gem-key-70";
  rt_dst.provider.model_id = "gemini-2.5-pro";

  const auto r_dt_st = runtime::handle_slash_command(
      R"(/devtools state org.progressive.custom key=cfg {"mode":"strict","v":70})", sec_room, store,
      rt_dst, worker);
  PCHAT_EXPECT(r_dt_st.handled && r_dt_st.message.find("org.progressive.custom") != std::string::npos);

  // 3. M70: Cordis /hook enforcement + Vault v4 round-trip & Hermes /skill save|show|use
  const auto h_add = runtime::handle_slash_command(
      "/hook add block-exec pre run_command deny Shell disabled by policy", sec_room, store, rt_dst,
      worker);
  PCHAT_EXPECT(h_add.handled && rt_dst.tool_hooks.size() == 1u);

  const auto h_audit = runtime::handle_slash_command(
      "/hook add audit-read post list_* audit Log reads", sec_room, store, rt_dst, worker);
  PCHAT_EXPECT(h_audit.handled && rt_dst.tool_hooks.size() == 2u);

  // Even under full_auto_sandboxed, pre-hook deny blocks `/tool exec`!
  rt_dst.agent_cfg.approvals = agent::approval_policy::full_auto_sandboxed;
  const auto t_blk =
      runtime::handle_slash_command("/tool exec echo hi", sec_room, store, rt_dst, worker);
  PCHAT_EXPECT(t_blk.handled && t_blk.message.find("Blocked by Cordis hook 'block-exec'") !=
                                    std::string::npos);

  // Post-hook logs to Cordis agent_log on successful `/tool list .`
  const auto t_ok = runtime::handle_slash_command("/tool list .", sec_room, store, rt_dst, worker);
  PCHAT_EXPECT(t_ok.handled && t_ok.message.find("Tool list_dir OK") != std::string::npos);
  bool saw_post_hook_log = false;
  for (const auto &e : rt_dst.agent_log.entries())
    if (e.actor == "cordis:post_hook")
      saw_post_hook_log = true;
  PCHAT_EXPECT(saw_post_hook_log);

  // Hermes /skill save, show, and live /skill use with {{input}} expansion
  const auto sk_save = runtime::handle_slash_command(
      "/skill save audit-cpp Audit {{input}} for memory safety and C++26 purity.", sec_room, store,
      rt_dst, worker);
  PCHAT_EXPECT(sk_save.handled && rt_dst.memory.skill_count() == 1u);

  const auto sk_show =
      runtime::handle_slash_command("/skill show audit-cpp", sec_room, store, rt_dst, worker);
  PCHAT_EXPECT(sk_show.handled && sk_show.message.find("memory safety") != std::string::npos);

  const auto sk_use = runtime::handle_slash_command(
      "/skill use audit-cpp src/crypto/olm.cc", sec_room, store, rt_dst, worker);
  PCHAT_EXPECT(sk_use.handled && sk_use.message.find("uses=1") != std::string::npos);

  bool saw_state_notice = false;
  bool saw_skill_done = false;
  for (int spin = 0; spin < 100 && (!saw_state_notice || !saw_skill_done); ++spin) {
    for (const auto &ev : worker.drain_events()) {
      if (const auto *n = std::get_if<runtime::ev_notice>(&ev)) {
        if (n->text.find("org.progressive.custom") != std::string::npos)
          saw_state_notice = true;
      } else if (std::holds_alternative<runtime::ev_agent_done>(ev)) {
        saw_skill_done = true;
      }
    }
    if (!saw_state_notice || !saw_skill_done)
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  worker.stop();
  srv.stop();

  PCHAT_EXPECT(saw_state_notice);
  PCHAT_EXPECT(saw_skill_done);
  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 2u);
  bool saw_put_state = false;
  bool saw_gemini_skill = false;
  for (const auto &rq : reqs) {
    if (rq.method == "PUT" &&
        rq.path.find("/_matrix/client/v3/rooms/%21sec69%3Aprogressive.chat/state/"
                     "org.progressive.custom/cfg") != std::string::npos &&
        rq.body.find("\"mode\":\"strict\"") != std::string::npos) {
      saw_put_state = true;
    }
    if (rq.path.find(":streamGenerateContent") != std::string::npos &&
        rq.body.find("Audit src/crypto/olm.cc for memory safety") != std::string::npos) {
      saw_gemini_skill = true;
    }
  }
  PCHAT_EXPECT(saw_put_state);
  PCHAT_EXPECT(saw_gemini_skill);

  // Vault v4 round-trip preserves both Cordis hooks AND Hermes skills with usage_count!
  const auto snap = rt_dst.capture_snapshot(nullptr, &store);
  const std::filesystem::path vpath = tmp_ws / "vault70.pcv1";
  PCHAT_EXPECT(store::save_encrypted_vault_file(vpath, snap, "vault-pass-70"));
  const auto loaded = store::load_encrypted_vault_file(vpath, "vault-pass-70");
  PCHAT_EXPECT(loaded.has_value());
  runtime::runtime_state rt_restored;
  rt_restored.apply_snapshot(*loaded);
  PCHAT_EXPECT(rt_restored.tool_hooks.size() == 2u);
  PCHAT_EXPECT(rt_restored.memory.skill_count() == 1u);
  const auto *restored_sk = rt_restored.memory.find_skill("audit-cpp");
  PCHAT_EXPECT(restored_sk != nullptr && restored_sk->usage_count == 1u);

  // /doctor + autocomplete + Native C ABI pchat_ios_skills_hooks_json / worktree_diff
  const std::string doc = rt_restored.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc.find("\"cordis_hooks\":2") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"hermes_skills\":1") != std::string::npos);

  const auto ac_ed = core::autocomplete::complete_composer_input("/edits", store, &sec_room, {}, 8);
  PCHAT_EXPECT(!ac_ed.items.empty() && ac_ed.items.front().insert_text == "/edits");
  const auto ac_hk = core::autocomplete::complete_composer_input("/hook", store, &sec_room, {}, 8);
  PCHAT_EXPECT(!ac_hk.items.empty() && ac_hk.items.front().insert_text == "/hook");
  const auto ac_sk = core::autocomplete::complete_composer_input("/skill", store, &sec_room, {}, 8);
  PCHAT_EXPECT(!ac_sk.items.empty() && ac_sk.items.front().insert_text == "/skill");

  pchat_ios_engine_init();
  pchat_ios_submit_input("/hook add guard-rm pre delete_file deny Protect files");
  pchat_ios_submit_input("/skill save summarize Summarize {{input}} in 3 bullets");
  const std::string sh_json = pchat_ios_skills_hooks_json();
  PCHAT_EXPECT(sh_json.find("\"hook_count\":1") != std::string::npos);
  PCHAT_EXPECT(sh_json.find("\"skill_count\":1") != std::string::npos);
  PCHAT_EXPECT(sh_json.find("guard-rm:deny") != std::string::npos);
  PCHAT_EXPECT(sh_json.find("summarize") != std::string::npos);
  PCHAT_EXPECT(pchat_ios_worktree_diff_text() != nullptr);

  std::filesystem::remove_all(tmp_ws, ec);
  return pchat::test::finish("m69_m70");
}
