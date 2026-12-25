// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 87 + Milestone 88 (52nd Headless C++26 CTest Suite):
//   * M87: Matrix MSC2946 Spaces Hierarchy Explorer (`/space tree`, live HTTP loopback
//          + `parse_space_hierarchy_entries` + `ingest_space_hierarchy`), Matrix Spec
//          `m.room.canonical_alias` state PUT (`/canonical-alias <#alias|clear> [alt...]`),
//          and Voyage RLO/bidi spoofing inspector (`/sanitize` + counter tracking)
//   * M88: Cordis security posture & risk audit (`/audit-risk` under mode/policy/hooks/MCP),
//          sandboxed JSONL audit export (`/audit-export`), `/doctor` telemetry, `/`
//          autocomplete, and Native C ABI (`pchat_ios_security_posture_json`)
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

export module pchat.test.m87_m88;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.net.http;
import pchat.proto.matrix.client;
import pchat.agent.harness;
import pchat.agent.cordis;
import pchat.agent.executor;
import pchat.agent.protocols;
import pchat.theme.palette;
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

class mock_m87_http_server {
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

  ~mock_m87_http_server() { stop(); }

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
        if (path.find("/hierarchy") != std::string::npos) {
          resp_body =
              R"({"rooms":[{"room_id":"!sp87:progressive.chat","name":"Progressive Org","room_type":"m.space","num_joined_members":120,"join_rule":"public"},{"room_id":"!child87:progressive.chat","name":"Core Dev","num_joined_members":42,"join_rule":"restricted"}]})";
        } else if (path.find("/m.room.canonical_alias/") != std::string::npos) {
          resp_body = R"({"event_id":"$canon87"})";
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

  // 1. M87: Unit verification of Space Hierarchy parser & canonical alias PUT builder
  {
    const auto entries = proto::matrix::parse_space_hierarchy_entries(
        R"({"rooms":[{"room_id":"!s1:ex","name":"Root","room_type":"m.space","num_joined_members":9,"join_rule":"public"},{"room_id":"!c1:ex","name":"General","num_joined_members":5,"join_rule":"restricted"}]})");
    PCHAT_EXPECT(entries.size() == 2u);
    PCHAT_EXPECT(entries[0].room_id == "!s1:ex" && entries[0].room_type == "m.space" &&
                 entries[0].num_joined_members == 9u);
    PCHAT_EXPECT(entries[1].room_id == "!c1:ex" && entries[1].name == "General" &&
                 entries[1].join_rule == "restricted");

    const auto req_set = proto::matrix::build_set_canonical_alias_request(
        "https://hs.example", "tok", "!r:ex", "#main:ex", {"#alt1:ex"});
    PCHAT_EXPECT(req_set.method == "PUT");
    PCHAT_EXPECT(req_set.url.find("/state/m.room.canonical_alias/") != std::string::npos);
    PCHAT_EXPECT(req_set.body.find("\"alias\":\"#main:ex\"") != std::string::npos);
    PCHAT_EXPECT(req_set.body.find("\"alt_aliases\":[\"#alt1:ex\"]") != std::string::npos);

    const auto req_clr = proto::matrix::build_set_canonical_alias_request(
        "https://hs.example", "tok", "!r:ex", "", {});
    PCHAT_EXPECT(req_clr.body.find("\"alias\"") == std::string::npos);
  }

  // 2. M87: Live HTTP loopback for /space tree & /canonical-alias (set + clear)
  mock_m87_http_server srv;
  PCHAT_EXPECT(srv.start(3));

  core::chat_store store;
  const core::room_id rid{"!room87:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.name = "M87 Room";
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }

  const std::filesystem::path tmp_ws =
      std::filesystem::temp_directory_path() / "pchat_m87_m88_ws";
  std::error_code ec;
  std::filesystem::remove_all(tmp_ws, ec);
  std::filesystem::create_directories(tmp_ws, ec);

  runtime::runtime_state rt;
  rt.executor.set_workspace(tmp_ws);
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.access_token = "tok87";
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};

  runtime::live_worker worker;

  const auto sp_cmd =
      runtime::handle_slash_command("/space tree !sp87:progressive.chat", rid, store, rt, worker);
  PCHAT_EXPECT(sp_cmd.handled &&
               sp_cmd.message.find("Fetching Matrix Spaces hierarchy") != std::string::npos);

  const auto ca_set = runtime::handle_slash_command(
      "/canonical-alias #main:progressive.chat #alt:progressive.chat", rid, store, rt, worker);
  PCHAT_EXPECT(ca_set.handled &&
               ca_set.message.find("#main:progressive.chat") != std::string::npos);
  PCHAT_EXPECT(store.find_room(rid.value)->canonical_alias == "#main:progressive.chat");

  const auto ca_clr =
      runtime::handle_slash_command("/canonical-alias clear", rid, store, rt, worker);
  PCHAT_EXPECT(ca_clr.handled && ca_clr.message.find("(clearing)") != std::string::npos);
  PCHAT_EXPECT(store.find_room(rid.value)->canonical_alias.empty());

  std::vector<runtime::ev_notice> notices;
  for (int spin = 0; spin < 100 && notices.size() < 3u; ++spin) {
    for (const auto &ev : worker.drain_events()) {
      if (const auto *n = std::get_if<runtime::ev_notice>(&ev))
        notices.push_back(*n);
    }
    if (notices.size() < 3u)
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  worker.stop();
  srv.stop();

  PCHAT_EXPECT(notices.size() == 3u);
  PCHAT_EXPECT(notices[0].text.find("Space hierarchy [!sp87:progressive.chat] (2 room(s)):") !=
               std::string::npos);
  PCHAT_EXPECT(notices[0].text.find("Progressive Org [SPACE] (120m, public)") != std::string::npos);
  PCHAT_EXPECT(notices[0].text.find("Core Dev (42m, restricted)") != std::string::npos);
  PCHAT_EXPECT(!notices[0].space_hierarchy_json.empty());
  PCHAT_EXPECT(notices[0].space_hierarchy_parent == "!sp87:progressive.chat");

  const std::size_t linked = proto::matrix::ingest_space_hierarchy(
      store, core::space_id{notices[0].space_hierarchy_parent}, notices[0].space_hierarchy_json);
  PCHAT_EXPECT(linked == 1u);
  const auto *child_room = store.find_room("!child87:progressive.chat");
  PCHAT_EXPECT(child_room != nullptr && child_room->name == "Core Dev");

  // Offline /space tree should inspect local parent_spaces links
  rt.matrix.connected = false;
  const auto sp_local =
      runtime::handle_slash_command("/space tree !sp87:progressive.chat", rid, store, rt, worker);
  PCHAT_EXPECT(sp_local.handled &&
               sp_local.message.find("Core Dev (!child87:progressive.chat)") != std::string::npos);

  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 3u);
  PCHAT_EXPECT(reqs[0].method == "GET" &&
               reqs[0].path.find("/_matrix/client/v1/rooms/") != std::string::npos &&
               reqs[0].path.find("/hierarchy?limit=50&max_depth=2") != std::string::npos);
  PCHAT_EXPECT(reqs[1].method == "PUT" &&
               reqs[1].path.find("/state/m.room.canonical_alias/") != std::string::npos &&
               reqs[1].body.find("\"alias\":\"#main:progressive.chat\"") != std::string::npos &&
               reqs[1].body.find("\"#alt:progressive.chat\"") != std::string::npos);
  PCHAT_EXPECT(reqs[2].method == "PUT" &&
               reqs[2].path.find("/state/m.room.canonical_alias/") != std::string::npos &&
               reqs[2].body.find("\"alias\"") == std::string::npos);

  // 3. M87: Voyage /sanitize RLO bidi spoofing inspector
  const std::string spoof_cmd = std::string("/sanitize safe_\xE2\x80\xAE") + "gpj.exe";
  const auto san_bad = runtime::handle_slash_command(spoof_cmd, rid, store, rt, worker);
  PCHAT_EXPECT(san_bad.handled &&
               san_bad.message.find("Bidi spoofing neutralized (1 override(s) replaced):") !=
                   std::string::npos);
  PCHAT_EXPECT(san_bad.message.find("safe_[BIDI]gpj.exe") != std::string::npos);
  PCHAT_EXPECT(rt.bidi_spoofs_neutralized == 1u);

  const auto san_ok =
      runtime::handle_slash_command("/sanitize normal_file.jpg", rid, store, rt, worker);
  PCHAT_EXPECT(san_ok.handled && san_ok.message.find("Text clean") != std::string::npos);
  PCHAT_EXPECT(rt.bidi_spoofs_neutralized == 1u);

  // 4. M88: Cordis /audit-risk across build mode, deny hook, MCP tools & plan mode
  rt.agent_cfg.mode = agent::agent_mode::build;
  rt.agent_cfg.approvals = agent::approval_policy::full_auto_sandboxed;
  {
    runtime::mcp_server_binding b;
    b.server_name = "demo";
    b.tools.push_back(agent::protocols::mcp_tool_info{"query", "Query demo", "{}"});
    rt.mcp_servers.push_back(std::move(b));
  }

  const auto ar1 = runtime::handle_slash_command("/audit-risk", rid, store, rt, worker);
  PCHAT_EXPECT(ar1.handled && ar1.message.find("mode=build, hooks=0") != std::string::npos);
  PCHAT_EXPECT(ar1.message.find("ALLOW=13 ASK=0 DENY=0") != std::string::npos);
  PCHAT_EXPECT(ar1.message.find("mcp__demo__query:ALLOW") != std::string::npos);

  const auto hk = runtime::handle_slash_command("/hook add block-exec pre exec* deny", rid, store,
                                                rt, worker);
  PCHAT_EXPECT(hk.handled);

  const auto ar2 = runtime::handle_slash_command("/audit-risk", rid, store, rt, worker);
  PCHAT_EXPECT(ar2.handled && ar2.message.find("hooks=1") != std::string::npos);
  PCHAT_EXPECT(ar2.message.find("ALLOW=12 ASK=0 DENY=1") != std::string::npos);
  PCHAT_EXPECT(ar2.message.find("exec_command:DENY") != std::string::npos);

  const auto md_plan = runtime::handle_slash_command("/mode plan", rid, store, rt, worker);
  PCHAT_EXPECT(md_plan.handled);

  const auto ar3 = runtime::handle_slash_command("/audit-risk", rid, store, rt, worker);
  PCHAT_EXPECT(ar3.handled && ar3.message.find("mode=plan") != std::string::npos);
  PCHAT_EXPECT(ar3.message.find("ALLOW=7 ASK=0 DENY=6") != std::string::npos);
  PCHAT_EXPECT(ar3.message.find("write_file:DENY") != std::string::npos);
  PCHAT_EXPECT(ar3.message.find("mcp__demo__query:DENY") != std::string::npos);

  // 5. M88: Sandboxed Cordis JSONL audit log export (/audit-export)
  const auto ae_ok =
      runtime::handle_slash_command("/audit-export logs/cordis.jsonl", rid, store, rt, worker);
  PCHAT_EXPECT(ae_ok.handled && ae_ok.message.find("Exported ") != std::string::npos);
  {
    std::ifstream ifs(tmp_ws / "logs" / "cordis.jsonl");
    PCHAT_EXPECT(ifs.good());
    const std::string content((std::istreambuf_iterator<char>(ifs)),
                              std::istreambuf_iterator<char>());
    PCHAT_EXPECT(content.find("cordis:hook") != std::string::npos);
    PCHAT_EXPECT(content.find("block-exec") != std::string::npos);
  }
  const auto ae_esc =
      runtime::handle_slash_command("/audit-export ../escape.jsonl", rid, store, rt, worker);
  PCHAT_EXPECT(ae_esc.handled &&
               ae_esc.message.find("escapes workspace sandbox") != std::string::npos);

  // 6. M88: /doctor telemetry + `/` autocomplete + Native C ABI
  const std::string doc = rt.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc.find("\"bidi_spoofs_neutralized\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"audit_allowed_tools\":7") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"audit_denied_tools\":6") != std::string::npos);

  const auto ac_ca = core::autocomplete::complete_composer_input("/canon", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_ca.items.empty() && ac_ca.items.front().insert_text == "/canonical-alias");
  const auto ac_san = core::autocomplete::complete_composer_input("/sanit", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_san.items.empty() && ac_san.items.front().insert_text == "/sanitize");
  const auto ac_ar = core::autocomplete::complete_composer_input("/audit-r", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_ar.items.empty() && ac_ar.items.front().insert_text == "/audit-risk");
  const auto ac_ae = core::autocomplete::complete_composer_input("/audit-e", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_ae.items.empty() && ac_ae.items.front().insert_text == "/audit-export");

  pchat_ios_engine_init();
  const std::string sp_json = pchat_ios_security_posture_json();
  PCHAT_EXPECT(sp_json.find("\"agent_mode\":") != std::string::npos);
  PCHAT_EXPECT(sp_json.find("\"allowed_tools\":") != std::string::npos);
  PCHAT_EXPECT(sp_json.find("\"ask_tools\":") != std::string::npos);
  PCHAT_EXPECT(sp_json.find("\"denied_tools\":") != std::string::npos);
  PCHAT_EXPECT(sp_json.find("\"hooks\":") != std::string::npos);
  PCHAT_EXPECT(sp_json.find("\"bidi_spoofs_neutralized\":") != std::string::npos);
  PCHAT_EXPECT(sp_json.find("\"spaces\":") != std::string::npos);

  std::filesystem::remove_all(tmp_ws, ec);
  return pchat::test::finish("m87_m88");
}
