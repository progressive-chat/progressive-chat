// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 95 + Milestone 96 (56th Headless C++26 CTest Suite):
//   * M95: Matrix Arbitrary Account-Data DevTools (`/account-data get|set` via live HTTP
//          loopback), E2EE Security Score Audit (`/e2ee audit`, Grade A+..F + MITM blacklist
//          penalty), and Multi-Protocol Transport Diagnostics (`/net-diag`)
//   * M96: Workspace C++26 Module & Import Dependency Graph (`/deps`, forward imports & reverse
//          dependents), Cordis Tool Policy & Hook Dry-Run Simulator (`/simulate-tool`),
//          `/doctor`, `/` autocomplete, and Native C ABI (`pchat_ios_e2ee_audit_json`)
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

export module pchat.test.m95_m96;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.net.proxy;
import pchat.store.vault;
import pchat.proto.matrix.client;
import pchat.agent.harness;
import pchat.agent.cordis;
import pchat.agent.executor;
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

struct recorded_req {
  std::string method;
  std::string path;
  std::string body;
};

class mock_m95_http_server {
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

  ~mock_m95_http_server() { stop(); }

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
        if (method == "GET" && path.find("/account_data/com.progressive.prefs") != std::string::npos) {
          resp_body = R"({"compact":true,"theme":"voyage"})";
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

  // 1. M95: Live HTTP loopback for /account-data set + get
  mock_m95_http_server srv;
  PCHAT_EXPECT(srv.start(2));

  core::chat_store store;
  const core::room_id rid{"!sec95:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.name = "M95 E2EE Room";
    rs.encryption = core::encryption_state::none;
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }

  const std::filesystem::path tmp_ws =
      std::filesystem::temp_directory_path() / "pchat_m95_m96_ws";
  std::error_code ec;
  std::filesystem::remove_all(tmp_ws, ec);
  std::filesystem::create_directories(tmp_ws / "src", ec);
  {
    std::ofstream f(tmp_ws / "src" / "a.cc", std::ios::binary);
    f << "export module p.base;\nstruct Base {};\n";
  }
  {
    std::ofstream f(tmp_ws / "src" / "b.cc", std::ios::binary);
    f << "export module p.mid;\nimport std;\nimport p.base;\nstruct Mid {};\n";
  }
  {
    std::ofstream f(tmp_ws / "src" / "c.cc", std::ios::binary);
    f << "export module p.app;\nimport p.base;\nimport p.mid;\nstruct App {};\n";
  }

  runtime::runtime_state rt;
  rt.executor.set_workspace(tmp_ws);
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.access_token = "tok95";
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};

  runtime::live_worker worker;

  // Reject malformed JSON on /account-data set
  const auto ad_bad = runtime::handle_slash_command(
      "/account-data set com.progressive.prefs not-valid-json", rid, store, rt, worker);
  PCHAT_EXPECT(ad_bad.handled && ad_bad.message.find("Invalid JSON object") != std::string::npos);

  const auto ad_set = runtime::handle_slash_command(
      R"(/account-data set com.progressive.prefs {"compact":true,"theme":"voyage"})", rid, store,
      rt, worker);
  PCHAT_EXPECT(ad_set.handled &&
               ad_set.message.find("Updating Matrix account_data 'com.progressive.prefs'") !=
                   std::string::npos);

  const auto ad_get = runtime::handle_slash_command(
      "/account-data get com.progressive.prefs", rid, store, rt, worker);
  PCHAT_EXPECT(ad_get.handled &&
               ad_get.message.find("Fetching Matrix account_data 'com.progressive.prefs'") !=
                   std::string::npos);

  std::vector<runtime::ev_notice> notices;
  for (int spin = 0; spin < 100 && notices.size() < 2u; ++spin) {
    for (const auto &ev : worker.drain_events()) {
      if (const auto *n = std::get_if<runtime::ev_notice>(&ev))
        notices.push_back(*n);
    }
    if (notices.size() < 2u)
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  worker.stop();
  srv.stop();

  PCHAT_EXPECT(notices.size() == 2u);
  PCHAT_EXPECT(notices[0].text.find("Updated Matrix account_data 'com.progressive.prefs'") !=
               std::string::npos);
  PCHAT_EXPECT(notices[1].account_data_type == "com.progressive.prefs" &&
               notices[1].account_data_json.find("\"theme\":\"voyage\"") != std::string::npos);

  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 2u);
  if (reqs.size() >= 2u) {
    PCHAT_EXPECT(reqs[0].method == "PUT" &&
                 reqs[0].path.find("/account_data/com.progressive.prefs") != std::string::npos &&
                 reqs[0].body.find("\"compact\":true") != std::string::npos);
    PCHAT_EXPECT(reqs[1].method == "GET" &&
                 reqs[1].path.find("/account_data/com.progressive.prefs") != std::string::npos);
  }

  // 2. M95: E2EE Security Score Audit (/e2ee audit) + MITM blacklist penalty
  const auto e0 = runtime::handle_slash_command("/e2ee audit", rid, store, rt, worker);
  PCHAT_EXPECT(e0.handled && e0.message.find("Grade=F, score=0/100") != std::string::npos);

  store.find_room(rid.value)->encryption = core::encryption_state::verified;
  (void)rt.device_trust.observe_device("@anton:progressive.chat", "DEV1", "ed_key_1", "c_key_1");
  PCHAT_EXPECT(rt.device_trust.mark_verified("@anton:progressive.chat", "DEV1"));
  rt.key_backup_version = "1";
  rt.matrix.connected = false;
  (void)runtime::handle_slash_command("/e2ee dehydrate create", rid, store, rt, worker);
  const auto e1 = runtime::handle_slash_command("/e2ee audit", rid, store, rt, worker);
  PCHAT_EXPECT(e1.handled && e1.message.find("Grade=A, score=85/100") != std::string::npos &&
               e1.message.find("room_e2ee=yes") != std::string::npos &&
               e1.message.find("backup=yes") != std::string::npos &&
               e1.message.find("dehydrated=yes") != std::string::npos);

  // Blacklisting a compromised device drops verified bonus + applies -30 MITM penalty
  (void)rt.device_trust.observe_device("@bob:progressive.chat", "EVIL", "ed_evil", "c_evil");
  PCHAT_EXPECT(rt.device_trust.mark_blacklisted("@bob:progressive.chat", "EVIL"));
  const auto e2 = runtime::handle_slash_command("/e2ee audit", rid, store, rt, worker);
  PCHAT_EXPECT(e2.handled && e2.message.find("score=35/100") != std::string::npos &&
               e2.message.find("1blocked") != std::string::npos);

  // 3. M95: Multi-Protocol Transport Diagnostics (/net-diag)
  rt.matrix.connected = true;
  rt.proxy.kind = core::transport_proxy_kind::tor;
  rt.proxy.proxy_host = "127.0.0.1";
  rt.proxy.proxy_port = 9050;
  const auto nd = runtime::handle_slash_command("/net-diag", rid, store, rt, worker);
  PCHAT_EXPECT(nd.handled && nd.message.find("Matrix=connected") != std::string::npos &&
               nd.message.find("IRC=offline") != std::string::npos &&
               nd.message.find("XMPP=offline") != std::string::npos &&
               nd.message.find("Proxy=tor(127.0.0.1:9050)") != std::string::npos &&
               nd.message.find("Outbox=0") != std::string::npos);

  // 4. M96: Workspace Module Dependency Graph (/deps)
  const auto dep_sum = runtime::handle_slash_command("/deps", rid, store, rt, worker);
  PCHAT_EXPECT(dep_sum.handled &&
               dep_sum.message.find("nodes=3, edges=3") != std::string::npos);
  const auto dep_base = runtime::handle_slash_command("/deps p.base", rid, store, rt, worker);
  PCHAT_EXPECT(dep_base.handled &&
               dep_base.message.find("Dependencies [p.base]: imports(0)=none | imported_by(2)=p.app,p.mid") !=
                   std::string::npos);
  const auto dep_file = runtime::handle_slash_command("/deps b.cc", rid, store, rt, worker);
  PCHAT_EXPECT(dep_file.handled &&
               dep_file.message.find("Dependencies [p.mid]: imports(1)=p.base | imported_by(1)=p.app") !=
                   std::string::npos);

  // 5. M96: Cordis Tool Policy & Hook Dry-Run Simulator (/simulate-tool)
  rt.agent_cfg.mode = agent::agent_mode::build;
  rt.agent_cfg.approvals = agent::approval_policy::full_auto_sandboxed;
  const auto s1 = runtime::handle_slash_command("/simulate-tool write_file", rid, store, rt, worker);
  PCHAT_EXPECT(s1.handled && s1.message.find("-> ALLOW") != std::string::npos);
  const auto s2 =
      runtime::handle_slash_command("/simulate-tool write_file human", rid, store, rt, worker);
  PCHAT_EXPECT(s2.handled && s2.message.find("origin=human") != std::string::npos &&
               s2.message.find("-> ASK") != std::string::npos);
  const auto s3 =
      runtime::handle_slash_command("/simulate-tool read_file human", rid, store, rt, worker);
  PCHAT_EXPECT(s3.handled && s3.message.find("-> ALLOW") != std::string::npos);

  (void)runtime::handle_slash_command("/hook add no-shell pre exec* deny", rid, store, rt, worker);
  const auto s4 =
      runtime::handle_slash_command("/simulate-tool exec_command", rid, store, rt, worker);
  PCHAT_EXPECT(s4.handled && s4.message.find("-> DENY") != std::string::npos &&
               s4.message.find("no-shell:deny") != std::string::npos);

  (void)runtime::handle_slash_command("/mode plan", rid, store, rt, worker);
  const auto s5 = runtime::handle_slash_command("/simulate-tool edit_file", rid, store, rt, worker);
  PCHAT_EXPECT(s5.handled && s5.message.find("-> DENY") != std::string::npos &&
               s5.message.find("Read-only mode 'plan'") != std::string::npos);

  // 6. M96: /doctor telemetry + `/` autocomplete + Native C ABI
  const std::string doc = rt.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc.find("\"e2ee_grade\":\"D\"") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"e2ee_score\":35") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"dep_graph_nodes\":3") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"account_data_keys\":1") != std::string::npos);

  const auto ac_ad = core::autocomplete::complete_composer_input("/account-d", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_ad.items.empty() && ac_ad.items.front().insert_text == "/account-data");
  const auto ac_nd = core::autocomplete::complete_composer_input("/net-d", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_nd.items.empty() && ac_nd.items.front().insert_text == "/net-diag");
  const auto ac_dp = core::autocomplete::complete_composer_input("/dep", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_dp.items.empty() && ac_dp.items.front().insert_text == "/deps");
  const auto ac_sm = core::autocomplete::complete_composer_input("/sim", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_sm.items.empty() && ac_sm.items.front().insert_text == "/simulate-tool");

  pchat_ios_engine_init();
  const std::string ea_json = pchat_ios_e2ee_audit_json();
  PCHAT_EXPECT(ea_json.find("\"grade\":") != std::string::npos &&
               ea_json.find("\"score\":") != std::string::npos &&
               ea_json.find("\"room_encrypted\":") != std::string::npos &&
               ea_json.find("\"verified_devices\":") != std::string::npos &&
               ea_json.find("\"dep_graph_nodes\":") != std::string::npos);

  std::filesystem::remove_all(tmp_ws, ec);
  return pchat::test::finish("m95_m96");
}
