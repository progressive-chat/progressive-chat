// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 67 + Milestone 68 test suite:
//   * M67: Read-only sandboxed git_log & git_branch tools, /subagent spawn|list|cancel with
//          live Gemini SSE delegation, /approval Cordis policy transitions, and /audit-log viewer
//   * M68: Progressive Browser bookmark add|list|remove, in-page find, sandboxed reader-export;
//          Progressive Radio favorites, jump, and sleep timer auto-stop; autocomplete; /doctor;
//          and Native C ABI pchat_ios_subagents_json()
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

export module pchat.test.m67_m68;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.applets.browser;
import pchat.applets.radio;
import pchat.agent.harness;
import pchat.agent.cordis;
import pchat.agent.wire;
import pchat.agent.executor;
import pchat.agent.swarm;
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

class mock_m67_sse_server {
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

  ~mock_m67_sse_server() { stop(); }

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

        const std::string sse_body =
            "data: {\"candidates\":[{\"content\":{\"role\":\"model\",\"parts\":[{\"text\":\"Subagent audit complete.\"}]},\"finishReason\":\"STOP\"}],\"usageMetadata\":{\"promptTokenCount\":40,\"candidatesTokenCount\":12}}\n\n";
        const std::string wire =
            "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nContent-Length: " +
            std::to_string(sse_body.size()) + "\r\nConnection: close\r\n\r\n" + sse_body;
        (void)::send(c, wire.data(), static_cast<int>(wire.size()), 0);
      }
      close_native(c);
    }
  }
};

}  // namespace

extern "C++" int main() {
  wsa_guard wsa;

  // 1. M67: Built-in sandboxed git_log & git_branch tool definitions + sandbox metachar defense
  const auto defs = agent::wire::default_sandbox_tool_definitions();
  bool has_git_log = false;
  bool has_git_branch = false;
  for (const auto &d : defs) {
    if (d.name == "git_log")
      has_git_log = true;
    if (d.name == "git_branch")
      has_git_branch = true;
  }
  PCHAT_EXPECT(has_git_log);
  PCHAT_EXPECT(has_git_branch);
  PCHAT_EXPECT(defs.size() == 11u);

  const std::filesystem::path tmp_ws =
      std::filesystem::temp_directory_path() / "pchat_m67_m68_ws";
  std::error_code ec;
  std::filesystem::remove_all(tmp_ws, ec);
  std::filesystem::create_directories(tmp_ws, ec);

  agent::exec::tool_executor exec(tmp_ws);
  agent::agent_session_config read_cfg;
  read_cfg.approvals = agent::approval_policy::auto_read_ask_write;

  // git_log must reject path traversal / shell metacharacters.
  agent::tool_request bad_log;
  bad_log.tool_name = "git_log";
  bad_log.risk = agent::tool_risk::read_only;
  bad_log.arguments_json = R"({"limit":5,"path":"../etc;whoami"})";
  PCHAT_EXPECT(!exec.execute(read_cfg, bad_log).ok);

  // 2. M67: /approval transitions, /audit-log, and /subagent spawn with live Gemini SSE
  mock_m67_sse_server srv;
  PCHAT_EXPECT(srv.start(1));

  core::chat_store store;
  const core::room_id agent_room{"agent:pchat-core"};
  {
    core::room_summary rs;
    rs.id = agent_room;
    rs.name = "Agent Workspace";
    rs.protocol = core::protocol_kind::agent;
    rs.kind = core::room_kind::agent_session;
    store.rooms.push_back(std::move(rs));
    store.active_room = agent_room;
  }

  runtime::runtime_state rt;
  rt.executor.set_workspace(tmp_ws);
  rt.provider.kind = runtime::ai_provider_kind::gemini;
  rt.provider.base_url = srv.base_url();
  rt.provider.secret = "gem-key-67";
  rt.provider.model_id = "gemini-2.5-pro";

  runtime::live_worker worker;

  const auto r_ap0 = runtime::handle_slash_command("/approval", agent_room, store, rt, worker);
  PCHAT_EXPECT(r_ap0.handled && r_ap0.message.find("auto-read") != std::string::npos);

  const auto r_ap1 =
      runtime::handle_slash_command("/approval read-only", agent_room, store, rt, worker);
  PCHAT_EXPECT(r_ap1.handled && rt.agent_cfg.approvals == agent::approval_policy::read_only_plan);

  const auto r_ap2 =
      runtime::handle_slash_command("/approval workspace-write", agent_room, store, rt, worker);
  PCHAT_EXPECT(r_ap2.handled &&
               rt.agent_cfg.approvals == agent::approval_policy::auto_workspace_ask_network);

  // Verify non-UI callers still cannot escalate from read_only_plan (anti-CVE-2026-82533).
  PCHAT_EXPECT(!agent::cordis::can_transition_approval_policy(
      agent::cordis::control_caller::agent_tool, agent::approval_policy::read_only_plan,
      agent::approval_policy::full_auto_sandboxed));

  // Spawn live subagent & verify Gemini SSE request carries role-scoped system instruction.
  const auto r_sub = runtime::handle_slash_command(
      "/subagent spawn researcher Inspect C++26 module graph", agent_room, store, rt, worker);
  PCHAT_EXPECT(r_sub.handled);
  PCHAT_EXPECT(r_sub.message.find("researcher-") != std::string::npos);
  PCHAT_EXPECT(rt.swarm.member_count() == 1u);

  bool saw_delta = false;
  bool saw_done = false;
  for (int spin = 0; spin < 100 && !saw_done; ++spin) {
    for (const auto &ev : worker.drain_events()) {
      if (const auto *d = std::get_if<runtime::ev_agent_delta>(&ev)) {
        if (d->text_delta.find("Subagent audit complete.") != std::string::npos)
          saw_delta = true;
      } else if (std::holds_alternative<runtime::ev_agent_done>(ev)) {
        saw_done = true;
      }
    }
    if (!saw_done)
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  worker.stop();
  srv.stop();

  PCHAT_EXPECT(saw_delta);
  PCHAT_EXPECT(saw_done);
  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 1u);
  PCHAT_EXPECT(reqs[0].path.find(":streamGenerateContent") != std::string::npos);
  PCHAT_EXPECT(reqs[0].body.find("role=researcher") != std::string::npos);
  PCHAT_EXPECT(reqs[0].body.find("Inspect C++26 module graph") != std::string::npos);

  const auto r_audit = runtime::handle_slash_command("/audit-log 5", agent_room, store, rt, worker);
  PCHAT_EXPECT(r_audit.handled);
  PCHAT_EXPECT(r_audit.message.find("cordis:approval") != std::string::npos);
  PCHAT_EXPECT(r_audit.message.find("subagent:researcher-") != std::string::npos);

  const auto r_slist = runtime::handle_slash_command("/subagent list", agent_room, store, rt, worker);
  PCHAT_EXPECT(r_slist.handled && r_slist.message.find("researcher-") != std::string::npos);

  // Extract spawned subagent name and cancel it cleanly.
  const std::size_t at_pos = r_sub.message.find('@');
  const std::size_t sp_pos = at_pos == std::string::npos ? std::string::npos
                                                         : r_sub.message.find(' ', at_pos + 1);
  PCHAT_EXPECT(at_pos != std::string::npos && sp_pos != std::string::npos);
  const std::string spawned_name = r_sub.message.substr(at_pos + 1, sp_pos - at_pos - 1);
  const auto r_cancel =
      runtime::handle_slash_command("/subagent cancel " + spawned_name, agent_room, store, rt, worker);
  PCHAT_EXPECT(r_cancel.handled && r_cancel.message.find("Cancelled subagent") != std::string::npos);
  PCHAT_EXPECT(rt.swarm.active_worker_count() == 0u);

  const std::string doc = rt.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc.find("\"swarm_members\":1") != std::string::npos);

  // 3. M68: Progressive Browser bookmark add|list|remove, find, and sandboxed reader-export
  rt.browser.on_http_loaded(
      "https://progressive.chat/docs", 200,
      "<html><head><title>Progressive C++26 Guide</title></head>"
      "<body><h1>Zero Rust Architecture</h1>"
      "<p>Pure C++26 modules power Matrix E2EE and the Quasi-WM engine.</p>"
      "<p>Progressive Browser runs zero JavaScript in Reader Mode.</p></body></html>");

  const auto b_add = runtime::handle_slash_command(
      "/browser bookmark add https://progressive.chat/docs", agent_room, store, rt, worker);
  PCHAT_EXPECT(b_add.handled && rt.browser.is_bookmarked("https://progressive.chat/docs"));

  const auto b_list =
      runtime::handle_slash_command("/browser bookmark list", agent_room, store, rt, worker);
  PCHAT_EXPECT(b_list.handled &&
               b_list.message.find("https://progressive.chat/docs") != std::string::npos);

  const auto b_find =
      runtime::handle_slash_command("/browser find quasi-wm", agent_room, store, rt, worker);
  PCHAT_EXPECT(b_find.handled && b_find.message.find("1 match(es)") != std::string::npos);
  PCHAT_EXPECT(b_find.message.find("Quasi-WM") != std::string::npos);

  const auto b_esc = runtime::handle_slash_command(
      "/browser reader-export ../../escape.md", agent_room, store, rt, worker);
  PCHAT_EXPECT(b_esc.handled && b_esc.message.find("escapes") != std::string::npos);

  const auto b_exp = runtime::handle_slash_command(
      "/browser reader-export junk/reader_m68.md", agent_room, store, rt, worker);
  PCHAT_EXPECT(b_exp.handled && b_exp.message.find("Exported Browser Reader Markdown") !=
                                    std::string::npos);
  {
    std::ifstream ifs(tmp_ws / "junk" / "reader_m68.md");
    PCHAT_EXPECT(static_cast<bool>(ifs));
    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    PCHAT_EXPECT(content.find("Progressive C++26 Guide") != std::string::npos);
    PCHAT_EXPECT(content.find("Quasi-WM") != std::string::npos);
  }

  const auto b_rem = runtime::handle_slash_command(
      "/browser bookmark remove progressive.chat/docs", agent_room, store, rt, worker);
  PCHAT_EXPECT(b_rem.handled && !rt.browser.is_bookmarked("https://progressive.chat/docs"));

  // 4. M68: Progressive Radio favorites, jump, and sleep timer auto-stop
  const auto rad_favs =
      runtime::handle_slash_command("/radio favorites", agent_room, store, rt, worker);
  PCHAT_EXPECT(rad_favs.handled && rad_favs.message.find("SomaFM Groove Salad") != std::string::npos);

  const auto rad_jump =
      runtime::handle_slash_command("/radio jump synthwave", agent_room, store, rt, worker);
  PCHAT_EXPECT(rad_jump.handled &&
               rad_jump.message.find("Nightride FM Synthwave") != std::string::npos);
  PCHAT_EXPECT(rt.radio.current_station() != nullptr &&
               rt.radio.current_station()->name == "Nightride FM Synthwave");

  rt.radio.play_current();
  PCHAT_EXPECT(rt.radio.state() == applets::radio::playback_state::playing);
  const auto rad_sleep =
      runtime::handle_slash_command("/radio sleep 10", agent_room, store, rt, worker);
  PCHAT_EXPECT(rad_sleep.handled && rad_sleep.message.find("10 minute(s)") != std::string::npos);

  const auto future_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::system_clock::now().time_since_epoch())
                             .count() +
                         15 * 60'000;
  const auto tick = rt.tick_scheduled_messages(store, worker, future_ms);
  PCHAT_EXPECT(!tick.cron_jobs.empty());
  PCHAT_EXPECT(rt.radio.state() == applets::radio::playback_state::stopped);

  // 5. Autocomplete (/subagent, /approval, /audit-log) & Native C ABI pchat_ios_subagents_json()
  const auto ac_sub =
      core::autocomplete::complete_composer_input("/subag", store, &agent_room, {}, 8);
  PCHAT_EXPECT(!ac_sub.items.empty() && ac_sub.items.front().insert_text == "/subagent");
  const auto ac_app =
      core::autocomplete::complete_composer_input("/approva", store, &agent_room, {}, 8);
  PCHAT_EXPECT(!ac_app.items.empty() && ac_app.items.front().insert_text == "/approval");
  const auto ac_aud =
      core::autocomplete::complete_composer_input("/audit-l", store, &agent_room, {}, 8);
  PCHAT_EXPECT(!ac_aud.items.empty() && ac_aud.items.front().insert_text == "/audit-log");

  pchat_ios_engine_init();
  pchat_ios_submit_input("/subagent spawn verifier Check CI matrix");
  const std::string sub_json = pchat_ios_subagents_json();
  PCHAT_EXPECT(sub_json.find("verifier-") != std::string::npos);
  PCHAT_EXPECT(sub_json.find("Check CI matrix") != std::string::npos);

  std::filesystem::remove_all(tmp_ws, ec);
  return pchat::test::finish("m67_m68");
}
