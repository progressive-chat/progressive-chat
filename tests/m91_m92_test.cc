// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 91 + Milestone 92 (54th Headless C++26 CTest Suite):
//   * M91: Matrix Content Abuse Reporting (`POST /_matrix/client/v3/rooms/{roomId}/report/{eventId}`
//          via `/report`), Granular Power-Levels Promotion/Demotion (`/promote`, `/demote` updating
//          `m.room.power_levels`), and Matrix VoIP TURN Server Discovery
//          (`GET /_matrix/client/v3/voip/turnServer` via `/turn-info`)
//   * M92: Persistent Multi-Step Agentic Task Board (`/task add|list|start|done|fail|remove|clear`
//          + PCV1 Vault v4 persistence), Pre-Send Prompt Secret & Bidi Security Linter
//          (`/lint-prompt`), `/doctor`, `/` autocomplete, and Native C ABI
//          (`pchat_ios_tasks_json`, `pchat_ios_add_task`, `pchat_ios_toggle_task`)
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

export module pchat.test.m91_m92;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.net.http;
import pchat.store.vault;
import pchat.proto.matrix.client;
import pchat.agent.harness;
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

class mock_m91_http_server {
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
    if (::listen(listen_fd_, 16) != 0)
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

  ~mock_m91_http_server() { stop(); }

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
        std::string resp_body = "{}";
        if (path.find("/voip/turnServer") != std::string::npos) {
          resp_body =
              R"({"username":"1700000000:@anton:progressive.chat","password":"hmac_demo_value","ttl":86400,"uris":["turn:turn.progressive.chat:3478?transport=udp","turns:turn.progressive.chat:5349?transport=tcp"]})";
        } else if (path.find("/m.room.power_levels") != std::string::npos) {
          resp_body = R"({"event_id":"$pl91"})";
        }
        const std::string wire =
            "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
            std::to_string(resp_body.size()) + "\r\nConnection: close\r\n\r\n" + resp_body;
        (void)::send(c, wire.data(), static_cast<int>(wire.size()), 0);
      }
      close_native(c);
    }
  }
};

}  // namespace

extern "C++" int main() {
  wsa_guard wsa;

  // 1. M91: Unit verification of report builder & TURN server parser
  {
    const auto rep_req = proto::matrix::build_report_event_request(
        "https://hs.example", "tok", "!r:ex", "$ev1", -999, "Spam link");
    PCHAT_EXPECT(rep_req.method == "POST");
    PCHAT_EXPECT(rep_req.url.find("/report/%24ev1") != std::string::npos);
    PCHAT_EXPECT(rep_req.body.find("\"score\":-100") != std::string::npos);
    PCHAT_EXPECT(rep_req.body.find("\"reason\":\"Spam link\"") != std::string::npos);

    const auto ts = proto::matrix::parse_turn_server_response(
        R"({"username":"u1","password":"p1","ttl":3600,"uris":["turn:a.ex:3478","stun:a.ex:3478"]})");
    PCHAT_EXPECT(ts.has_value() && ts->has_turn() && ts->uris.size() == 2u && ts->ttl == 3600u);
  }

  // 2. M91: Live HTTP loopback for /report, /promote, /demote & /turn-info
  mock_m91_http_server srv;
  PCHAT_EXPECT(srv.start(4));

  core::chat_store store;
  const core::room_id rid{"!room91:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.name = "M91 Security Room";
    rs.powers.users["@anton:progressive.chat"] = 100;
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }

  runtime::runtime_state rt;
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.access_token = "tok91";
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};

  runtime::live_worker worker;

  const auto rep_cmd = runtime::handle_slash_command(
      "/report $bad91 -80 Phishing spam message", rid, store, rt, worker);
  PCHAT_EXPECT(rep_cmd.handled &&
               rep_cmd.message.find("Submitting Matrix content report") != std::string::npos);
  PCHAT_EXPECT(rt.reported_events_count == 1u);

  const auto prom_cmd = runtime::handle_slash_command(
      "/promote @elena:progressive.chat mod", rid, store, rt, worker);
  PCHAT_EXPECT(prom_cmd.handled && prom_cmd.message.find("PL 50") != std::string::npos);
  PCHAT_EXPECT(store.find_room(rid.value)->powers.level_of("@elena:progressive.chat") == 50);

  const auto dem_cmd = runtime::handle_slash_command(
      "/demote @elena:progressive.chat", rid, store, rt, worker);
  PCHAT_EXPECT(dem_cmd.handled && dem_cmd.message.find("PL 0") != std::string::npos);
  PCHAT_EXPECT(store.find_room(rid.value)->powers.level_of("@elena:progressive.chat") == 0);

  const auto turn_cmd = runtime::handle_slash_command("/turn-info", rid, store, rt, worker);
  PCHAT_EXPECT(turn_cmd.handled &&
               turn_cmd.message.find("Querying Matrix VoIP TURN server") != std::string::npos);

  std::vector<runtime::ev_notice> notices;
  for (int spin = 0; spin < 100 && notices.size() < 4u; ++spin) {
    for (const auto &ev : worker.drain_events()) {
      if (const auto *n = std::get_if<runtime::ev_notice>(&ev))
        notices.push_back(*n);
    }
    if (notices.size() < 4u)
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  worker.stop();
  srv.stop();

  PCHAT_EXPECT(notices.size() == 4u);
  PCHAT_EXPECT(notices[0].text.find("Reported Matrix event $bad91 (score=-80)") !=
               std::string::npos);
  PCHAT_EXPECT(notices[1].text.find("Updated m.room.power_levels for @elena:progressive.chat") !=
               std::string::npos);
  PCHAT_EXPECT(notices[2].text.find("Updated m.room.power_levels for @elena:progressive.chat") !=
               std::string::npos);
  PCHAT_EXPECT(notices[3].text.find("Matrix VoIP TURN Server: 2 URI(s), ttl=86400s, auth=hmac-set") !=
               std::string::npos);
  PCHAT_EXPECT(notices[3].turn_server.has_value() && notices[3].turn_server->uris.size() == 2u);
  rt.cached_turn_server = *notices[3].turn_server;

  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 4u);
  PCHAT_EXPECT(reqs[0].method == "POST" && reqs[0].path.find("/report/") != std::string::npos &&
               reqs[0].body.find("\"score\":-80") != std::string::npos &&
               reqs[0].body.find("Phishing spam message") != std::string::npos);
  PCHAT_EXPECT(reqs[1].method == "PUT" &&
               reqs[1].path.find("/state/m.room.power_levels") != std::string::npos &&
               reqs[1].body.find("\"@elena:progressive.chat\":50") != std::string::npos &&
               reqs[1].body.find("\"@anton:progressive.chat\":100") != std::string::npos);
  PCHAT_EXPECT(reqs[2].method == "PUT" &&
               reqs[2].body.find("\"@elena:progressive.chat\":0") != std::string::npos);
  PCHAT_EXPECT(reqs[3].method == "GET" && reqs[3].path == "/_matrix/client/v3/voip/turnServer");

  // 3. M92: Persistent Agent Task Board (/task) + PCV1 Vault v4 persistence
  const auto t1 = runtime::handle_slash_command("/task add Audit E2EE module @security", rid, store,
                                                rt, worker);
  PCHAT_EXPECT(t1.handled && t1.message.find("Added task #1: Audit E2EE module [@security]") !=
                                 std::string::npos);
  const auto t2 =
      runtime::handle_slash_command("/task add Benchmark blurhash", rid, store, rt, worker);
  PCHAT_EXPECT(t2.handled && t2.message.find("Added task #2:") != std::string::npos);
  const auto t_start = runtime::handle_slash_command("/task start 1", rid, store, rt, worker);
  PCHAT_EXPECT(t_start.handled && t_start.message.find("Task #1 -> in_progress") != std::string::npos);
  const auto t_done = runtime::handle_slash_command("/task done 2", rid, store, rt, worker);
  PCHAT_EXPECT(t_done.handled && t_done.message.find("Task #2 -> done") != std::string::npos);
  const auto t_list = runtime::handle_slash_command("/task list", rid, store, rt, worker);
  PCHAT_EXPECT(t_list.handled && t_list.message.find("(2 total, 1 done)") != std::string::npos &&
               t_list.message.find("[in_progress] Audit E2EE module (@security)") !=
                   std::string::npos);

  const std::filesystem::path tmp_vault =
      std::filesystem::temp_directory_path() / "pchat_m91_m92_vault.pcv1";
  std::error_code ec;
  std::filesystem::remove(tmp_vault, ec);
  const auto snap_out = rt.capture_snapshot(nullptr, &store);
  PCHAT_EXPECT(store::save_encrypted_vault_file(tmp_vault, snap_out, "m92-pass"));
  const auto snap_in = store::load_encrypted_vault_file(tmp_vault, "m92-pass");
  PCHAT_EXPECT(snap_in.has_value());
  runtime::runtime_state rt_restored;
  rt_restored.apply_snapshot(*snap_in, nullptr, &store);
  PCHAT_EXPECT(rt_restored.tasks.size() == 2u);
  PCHAT_EXPECT(rt_restored.tasks.count_status(agent::agent_task_status::done) == 1u);
  PCHAT_EXPECT(rt_restored.tasks.count_status(agent::agent_task_status::in_progress) == 1u);
  std::filesystem::remove(tmp_vault, ec);

  // 4. M92: Pre-Send Prompt Secret & Bidi Linter (/lint-prompt)
  const auto lp_ok = runtime::handle_slash_command(
      "/lint-prompt Refactor C++26 module exports for cleaner diagnostics", rid, store, rt, worker);
  PCHAT_EXPECT(lp_ok.handled && lp_ok.message.find("Prompt Lint [SAFE,") != std::string::npos &&
               lp_ok.message.find("clean (0 secrets, 0 bidi overrides)") != std::string::npos);

  // Construct synthetic secret shapes dynamically to avoid static scanner false positives
  const std::string fake_anthropic = std::string("sk-") + "ant-" + "demo0123456789abcdef99";
  const std::string fake_matrix = std::string("syt") + "_demo_token_1234567890ab";
  const std::string bad_prompt =
      "/lint-prompt Use key " + fake_anthropic + " and " + fake_matrix + " \xE2\x80\xAE" + "txt";
  const auto lp_bad = runtime::handle_slash_command(bad_prompt, rid, store, rt, worker);
  PCHAT_EXPECT(lp_bad.handled &&
               lp_bad.message.find("Prompt Lint [BLOCKED_RISK,") != std::string::npos);
  PCHAT_EXPECT(lp_bad.message.find("[HIGH:anthropic_api_key]") != std::string::npos);
  PCHAT_EXPECT(lp_bad.message.find("[HIGH:matrix_access_token]") != std::string::npos);
  PCHAT_EXPECT(lp_bad.message.find("[WARN:bidi_override]") != std::string::npos);

  // 5. M92: /doctor telemetry + `/` autocomplete + Native C ABI
  const std::string doc = rt.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc.find("\"tasks_total\":2") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"tasks_done\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"reported_events\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"turn_uris\":2") != std::string::npos);

  const auto ac_rep = core::autocomplete::complete_composer_input("/repo", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_rep.items.empty() && ac_rep.items.front().insert_text == "/report");
  const auto ac_pr = core::autocomplete::complete_composer_input("/prom", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_pr.items.empty() && ac_pr.items.front().insert_text == "/promote");
  const auto ac_dm = core::autocomplete::complete_composer_input("/dem", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_dm.items.empty() && ac_dm.items.front().insert_text == "/demote");
  const auto ac_tu = core::autocomplete::complete_composer_input("/turn", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_tu.items.empty() && ac_tu.items.front().insert_text == "/turn-info");
  const auto ac_ta = core::autocomplete::complete_composer_input("/task", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_ta.items.empty() && ac_ta.items.front().insert_text == "/task");
  const auto ac_lp = core::autocomplete::complete_composer_input("/lint", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_lp.items.empty() && ac_lp.items.front().insert_text == "/lint-prompt");

  pchat_ios_engine_init();
  const std::string add_r = pchat_ios_add_task("Verify iOS IPA");
  PCHAT_EXPECT(add_r.find("Added task #1: Verify iOS IPA") != std::string::npos);
  const std::string tog_r = pchat_ios_toggle_task(1);
  PCHAT_EXPECT(tog_r.find("done=1/1") != std::string::npos);
  const std::string tj = pchat_ios_tasks_json();
  PCHAT_EXPECT(tj.find("\"total\":1") != std::string::npos &&
               tj.find("\"done\":1") != std::string::npos &&
               tj.find("\"turn_uris\":") != std::string::npos);

  return pchat::test::finish("m91_m92");
}
