// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 97 + Milestone 98 (57th Headless C++26 CTest Suite):
//   * M97: Matrix Federated Public Room Directory (`/directory [query] [server]` via
//          `POST /_matrix/client/v3/publicRooms?server=...`) and Room Local vs Server
//          State Drift Audit (`/state-diff` + `diff_room_state_against_server`)
//   * M98: Smart Context Compaction Policy (`/compact-policy` + PCV1 Vault v4 persistence),
//          Transitive Workspace Refactor Blast-Radius Report (`/impact`), `/doctor`, `/`
//          autocomplete, and Native C ABI (`pchat_ios_compact_policy_json`)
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

export module pchat.test.m97_m98;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.net.http;
import pchat.store.vault;
import pchat.proto.matrix.client;
import pchat.agent.harness;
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

class mock_m97_http_server {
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

  ~mock_m97_http_server() { stop(); }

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
        if (path.find("/publicRooms") != std::string::npos) {
          resp_body =
              R"({"chunk":[{"room_id":"!cpp:matrix.org","name":"C++26 Lounge","canonical_alias":"#cpp26:matrix.org","num_joined_members":512},{"room_id":"!prog:matrix.org","name":"Progressive Chat","canonical_alias":"#pchat:matrix.org","num_joined_members":99}]})";
        } else if (path.find("/state") != std::string::npos) {
          resp_body =
              R"([{"type":"m.room.name","state_key":"","content":{"name":"Updated Server Name"}},{"type":"m.room.canonical_alias","state_key":"","content":{"alias":"#synced:progressive.chat"}},{"type":"m.room.join_rules","state_key":"","content":{"join_rule":"public"}},{"type":"m.room.encryption","state_key":"","content":{"algorithm":"m.megolm.v1.aes-sha2"}}])";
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

  // 1. M97: Unit verification of federated publicRooms builder
  {
    const auto req = proto::matrix::build_public_rooms_request("https://hs.ex", "tok", "cpp", 20,
                                                               "matrix.org");
    PCHAT_EXPECT(req.method == "POST");
    PCHAT_EXPECT(req.url == "https://hs.ex/_matrix/client/v3/publicRooms?server=matrix.org");
    PCHAT_EXPECT(req.body.find("\"generic_search_term\":\"cpp\"") != std::string::npos);
  }

  // 2. M97: Live HTTP loopback for /directory & /state-diff
  mock_m97_http_server srv;
  PCHAT_EXPECT(srv.start(2));

  core::chat_store store;
  const core::room_id rid{"!room97:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.name = "Old Local Name";
    rs.join_rule = "invite";
    rs.encryption = core::encryption_state::none;
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }

  const std::filesystem::path tmp_ws =
      std::filesystem::temp_directory_path() / "pchat_m97_m98_ws";
  std::error_code ec;
  std::filesystem::remove_all(tmp_ws, ec);
  std::filesystem::create_directories(tmp_ws / "src", ec);
  {
    std::ofstream f(tmp_ws / "src" / "core.cc", std::ios::binary);
    f << "export module p.core;\nstruct CoreToken {};\n";
  }
  {
    std::ofstream f(tmp_ws / "src" / "net.cc", std::ios::binary);
    f << "export module p.net;\nimport p.core;\n";
  }
  {
    std::ofstream f(tmp_ws / "src" / "proto.cc", std::ios::binary);
    f << "export module p.proto;\nimport p.net;\n";
  }
  {
    std::ofstream f(tmp_ws / "src" / "ui.cc", std::ios::binary);
    f << "export module p.ui;\nimport p.proto;\n";
  }

  runtime::runtime_state rt;
  rt.executor.set_workspace(tmp_ws);
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.access_token = "tok97";
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};

  runtime::live_worker worker;

  const auto dir_cmd =
      runtime::handle_slash_command("/directory cpp matrix.org", rid, store, rt, worker);
  PCHAT_EXPECT(dir_cmd.handled &&
               dir_cmd.message.find("on matrix.org for 'cpp'") != std::string::npos);

  const auto sd_cmd = runtime::handle_slash_command("/state-diff", rid, store, rt, worker);
  PCHAT_EXPECT(sd_cmd.handled &&
               sd_cmd.message.find("Fetching server room state for drift audit") !=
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
  if (notices.size() >= 2u) {
    PCHAT_EXPECT(notices[0].text.find("Federated Directory [matrix.org] (2 room(s)):") !=
                 std::string::npos);
    PCHAT_EXPECT(notices[0].text.find("C++26 Lounge #cpp26:matrix.org (512m)") !=
                 std::string::npos);
    PCHAT_EXPECT(notices[1].state_diff_room == rid.value && !notices[1].state_diff_json.empty());
    rt.last_server_state_json[notices[1].state_diff_room] = notices[1].state_diff_json;
  }

  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 2u);
  if (reqs.size() >= 2u) {
    PCHAT_EXPECT(reqs[0].method == "POST" &&
                 reqs[0].path == "/_matrix/client/v3/publicRooms?server=matrix.org");
    PCHAT_EXPECT(reqs[1].method == "GET" && reqs[1].path.find("/state") != std::string::npos);
  }

  const auto diff1 = runtime::handle_slash_command("/state-diff local", rid, store, rt, worker);
  PCHAT_EXPECT(diff1.handled && diff1.message.find("4 field(s) differ:") != std::string::npos);
  PCHAT_EXPECT(diff1.message.find("name: 'Old Local Name' -> 'Updated Server Name'") !=
               std::string::npos);
  PCHAT_EXPECT(diff1.message.find("canonical_alias: '' -> '#synced:progressive.chat'") !=
               std::string::npos);
  PCHAT_EXPECT(diff1.message.find("join_rule: 'invite' -> 'public'") != std::string::npos);
  PCHAT_EXPECT(diff1.message.find("encryption: 'plain' -> 'encrypted'") != std::string::npos);

  // Reconcile local state -> drift drops to 0
  (void)proto::matrix::apply_room_state_reconciliation(
      *store.find_room(rid.value), rt.last_server_state_json[rid.value]);
  const auto diff0 = runtime::handle_slash_command("/state-diff local", rid, store, rt, worker);
  PCHAT_EXPECT(diff0.handled &&
               diff0.message.find("0 diffs (local state matches server)") != std::string::npos);

  // 3. M98: Smart Context Compaction Policy (/compact-policy) + PCV1 Vault v4 persistence
  const auto cp_bad =
      runtime::handle_slash_command("/compact-policy threshold 5", rid, store, rt, worker);
  PCHAT_EXPECT(cp_bad.handled &&
               cp_bad.message.find("Invalid threshold percentage") != std::string::npos);
  (void)runtime::handle_slash_command("/compact-policy threshold 70", rid, store, rt, worker);
  (void)runtime::handle_slash_command("/compact-policy keep-turns 10", rid, store, rt, worker);
  const auto cp_pr =
      runtime::handle_slash_command("/compact-policy pin-rules off", rid, store, rt, worker);
  PCHAT_EXPECT(cp_pr.handled &&
               cp_pr.message.find("threshold=70%, keep_turns=10, pin_rules=off") !=
                   std::string::npos);
  PCHAT_EXPECT(rt.compaction_policy.should_compact(70'000, 100'000));
  PCHAT_EXPECT(!rt.compaction_policy.should_compact(69'000, 100'000));

  const std::filesystem::path tmp_vault =
      std::filesystem::temp_directory_path() / "pchat_m97_m98_vault.pcv1";
  std::filesystem::remove(tmp_vault, ec);
  const auto snap_out = rt.capture_snapshot(nullptr, &store);
  PCHAT_EXPECT(store::save_encrypted_vault_file(tmp_vault, snap_out, "m98-pass"));
  const auto snap_in = store::load_encrypted_vault_file(tmp_vault, "m98-pass");
  PCHAT_EXPECT(snap_in.has_value());
  runtime::runtime_state rt_restored;
  rt_restored.apply_snapshot(*snap_in, nullptr, &store);
  PCHAT_EXPECT(rt_restored.compaction_policy.trigger_pct == 70u);
  PCHAT_EXPECT(rt_restored.compaction_policy.keep_recent_turns == 10u);
  PCHAT_EXPECT(!rt_restored.compaction_policy.pin_project_rules);
  std::filesystem::remove(tmp_vault, ec);

  // 4. M98: Transitive Workspace Refactor Blast-Radius Report (/impact)
  const auto imp_hi = runtime::handle_slash_command("/impact CoreToken", rid, store, rt, worker);
  PCHAT_EXPECT(imp_hi.handled && imp_hi.message.find("risk=high") != std::string::npos);
  PCHAT_EXPECT(imp_hi.message.find("direct_files(1)=src/core.cc") != std::string::npos);
  PCHAT_EXPECT(imp_hi.message.find("reverse_dependents(3)=p.net,p.proto,p.ui") !=
               std::string::npos);

  const auto imp_lo = runtime::handle_slash_command("/impact p.ui", rid, store, rt, worker);
  PCHAT_EXPECT(imp_lo.handled && imp_lo.message.find("risk=low") != std::string::npos &&
               imp_lo.message.find("reverse_dependents(0)=none") != std::string::npos);

  // 5. M98: /doctor telemetry + `/` autocomplete + Native C ABI
  const std::string doc = rt.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc.find("\"compact_auto\":true") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"compact_threshold_pct\":70") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"compact_keep_turns\":10") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"compact_pin_rules\":false") != std::string::npos);

  const auto ac_dir = core::autocomplete::complete_composer_input("/dire", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_dir.items.empty() && ac_dir.items.front().insert_text == "/directory");
  const auto ac_sd = core::autocomplete::complete_composer_input("/state-d", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_sd.items.empty() && ac_sd.items.front().insert_text == "/state-diff");
  const auto ac_cp = core::autocomplete::complete_composer_input("/compact-p", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_cp.items.empty() && ac_cp.items.front().insert_text == "/compact-policy");
  const auto ac_imp = core::autocomplete::complete_composer_input("/imp", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_imp.items.empty() && ac_imp.items.front().insert_text == "/impact");

  pchat_ios_engine_init();
  const std::string cp_json = pchat_ios_compact_policy_json();
  PCHAT_EXPECT(cp_json.find("\"auto_compact\":true") != std::string::npos &&
               cp_json.find("\"trigger_pct\":80") != std::string::npos &&
               cp_json.find("\"keep_recent_turns\":6") != std::string::npos &&
               cp_json.find("\"pin_project_rules\":true") != std::string::npos);

  std::filesystem::remove_all(tmp_ws, ec);
  return pchat::test::finish("m97_m98");
}
