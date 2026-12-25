// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 79 + Milestone 80 test suite:
//   * M79: MSC4108/MSC3882 QR Code Login Rendezvous codec & `/login-qr`,
//          Matrix 1.2+ restricted Space join rules (`/join-rule restricted <space_id>`),
//          and client-side live room timeline filter (`/filter`)
//   * M80: Dynamic MCP tool registration into Cordis plugin_host (`/mcp ingest` + `/agent tools`),
//          LSP 3.17 diagnostics store (`/lsp ingest|diagnostics|clear`), `/doctor`, autocomplete,
//          and Native C ABI (`pchat_ios_set_room_filter`, `pchat_ios_switch_account`,
//          `pchat_ios_lsp_mcp_summary`)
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

export module pchat.test.m79_m80;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.proto.matrix.client;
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

class mock_m79_http_server {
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

  ~mock_m79_http_server() { stop(); }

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
        const std::string resp_body = R"({"event_id":"$jr79"})";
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

  // 1. M79: MSC4108 QR Code Login Rendezvous payload codec
  const auto qr_sess = proto::matrix::create_msc4108_qr_session(
      "https://rendezvous.progressive.chat/r/abc79", "https://matrix.progressive.chat");
  const std::string encoded = proto::matrix::encode_msc4108_qr_payload(qr_sess);
  PCHAT_EXPECT(encoded.starts_with("matrix-qr://"));
  const auto decoded = proto::matrix::parse_msc4108_qr_payload(encoded);
  PCHAT_EXPECT(decoded.has_value());
  PCHAT_EXPECT(decoded->version == 0x02u);
  PCHAT_EXPECT(decoded->mode == proto::matrix::qr_login_mode::reciprocate);
  PCHAT_EXPECT(decoded->rendezvous_url == "https://rendezvous.progressive.chat/r/abc79");
  PCHAT_EXPECT(decoded->homeserver_url == "https://matrix.progressive.chat");
  PCHAT_EXPECT(decoded->public_key == qr_sess.public_key);
  PCHAT_EXPECT(!proto::matrix::parse_msc4108_qr_payload("matrix-qr://AAAA").has_value());

  // 2. M79: Live HTTP loopback for Matrix 1.2+ restricted Space join_rules & /login-qr & /filter
  mock_m79_http_server srv;
  PCHAT_EXPECT(srv.start(1));

  core::chat_store store;
  const core::room_id rid{"!room79:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.name = "M79 Room";
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;

    core::timeline_event e1;
    e1.id = core::event_id{"$e1"};
    e1.room = rid;
    e1.sender = core::user_id{"@alice:progressive.chat"};
    e1.sender_display_name = "Alice";
    e1.body = "Hello plain message";
    store.append_event(std::move(e1));

    core::timeline_event e2;
    e2.id = core::event_id{"$e2"};
    e2.room = rid;
    e2.sender = core::user_id{"@bob:progressive.chat"};
    e2.sender_display_name = "Bob";
    e2.encrypted = true;
    e2.body = "Secret deploy plan for release";
    store.append_event(std::move(e2));

    core::timeline_event e3;
    e3.id = core::event_id{"$e3"};
    e3.room = rid;
    e3.sender = core::user_id{"@agent:local"};
    e3.sender_display_name = "Antigravity";
    e3.kind = core::message_kind::agent_response;
    e3.body = "Patch applied cleanly";
    store.append_event(std::move(e3));
  }

  runtime::runtime_state rt;
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.access_token = "tok79";
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};

  runtime::live_worker worker;

  const auto r_jr = runtime::handle_slash_command(
      "/join-rule restricted !space79:progressive.chat", rid, store, rt, worker);
  PCHAT_EXPECT(r_jr.handled && r_jr.message.find("allow_spaces=1") != std::string::npos);

  bool saw_jr = false;
  for (int spin = 0; spin < 100 && !saw_jr; ++spin) {
    for (const auto &ev : worker.drain_events()) {
      if (const auto *n = std::get_if<runtime::ev_notice>(&ev)) {
        if (n->text.find("m.room.join_rules") != std::string::npos)
          saw_jr = true;
      }
    }
    if (!saw_jr)
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  worker.stop();
  srv.stop();

  PCHAT_EXPECT(saw_jr);
  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 1u);
  PCHAT_EXPECT(reqs[0].method == "PUT" &&
               reqs[0].path.find("/state/m.room.join_rules") != std::string::npos);
  PCHAT_EXPECT(reqs[0].body.find("\"join_rule\":\"restricted\"") != std::string::npos);
  PCHAT_EXPECT(reqs[0].body.find("\"type\":\"m.room_membership\"") != std::string::npos);
  PCHAT_EXPECT(reqs[0].body.find("!space79:progressive.chat") != std::string::npos);

  // /login-qr slash commands
  const auto qr_gen = runtime::handle_slash_command(
      "/login-qr generate https://rz.example/s79 https://hs.example", rid, store, rt, worker);
  PCHAT_EXPECT(qr_gen.handled && !rt.last_qr_login_payload.empty());
  const auto qr_par = runtime::handle_slash_command("/login-qr parse " + rt.last_qr_login_payload,
                                                    rid, store, rt, worker);
  PCHAT_EXPECT(qr_par.handled && qr_par.message.find("https://rz.example/s79") != std::string::npos);
  PCHAT_EXPECT(qr_par.message.find("https://hs.example") != std::string::npos);

  // /filter client-side room timeline filtering
  const auto f1 = runtime::handle_slash_command("/filter sender:bob has:e2ee deploy", rid, store,
                                                rt, worker);
  PCHAT_EXPECT(f1.handled && f1.message.find("1/3 event(s) match") != std::string::npos);
  PCHAT_EXPECT(rt.active_timeline_filter.active());
  const auto f2 = runtime::handle_slash_command("/filter has:agent", rid, store, rt, worker);
  PCHAT_EXPECT(f2.handled && f2.message.find("1/3 event(s) match") != std::string::npos);
  const auto f_clr = runtime::handle_slash_command("/filter clear", rid, store, rt, worker);
  PCHAT_EXPECT(f_clr.handled && !rt.active_timeline_filter.active());

  // 3. M80: Dynamic MCP tool registration into Cordis plugin_host & /agent tools
  const std::string mcp_json =
      R"({"jsonrpc":"2.0","id":1,"result":{"tools":[{"name":"list_prs","description":"List open pull requests","inputSchema":{"type":"object"}}]}})";
  const auto m_ing =
      runtime::handle_slash_command("/mcp ingest github " + mcp_json, rid, store, rt, worker);
  PCHAT_EXPECT(m_ing.handled && m_ing.message.find("Registered 1 MCP tool") != std::string::npos);
  PCHAT_EXPECT(rt.mcp_tool_count() == 1u);
  PCHAT_EXPECT(rt.plugins.has_tool("mcp__github__list_prs"));

  const auto a_tools = runtime::handle_slash_command("/agent tools", rid, store, rt, worker);
  PCHAT_EXPECT(a_tools.handled &&
               a_tools.message.find("mcp__github__list_prs") != std::string::npos);

  // 4. M80: LSP 3.17 diagnostics store (/lsp ingest | diagnostics | clear)
  const std::string lsp_json =
      R"({"jsonrpc":"2.0","method":"textDocument/publishDiagnostics","params":{"uri":"file:///src/main.cc","diagnostics":[{"severity":1,"message":"missing semicolon","range":{"start":{"line":41,"character":7}}}]}})";
  const auto l_ing =
      runtime::handle_slash_command("/lsp ingest " + lsp_json, rid, store, rt, worker);
  PCHAT_EXPECT(l_ing.handled && rt.lsp_diagnostic_count() == 1u);

  const auto l_diag =
      runtime::handle_slash_command("/lsp diagnostics main.cc", rid, store, rt, worker);
  PCHAT_EXPECT(l_diag.handled &&
               l_diag.message.find("file:///src/main.cc:42:8 [E] missing semicolon") !=
                   std::string::npos);

  const auto l_clr = runtime::handle_slash_command("/lsp clear", rid, store, rt, worker);
  PCHAT_EXPECT(l_clr.handled && rt.lsp_diagnostic_count() == 0u);
  (void)runtime::handle_slash_command("/lsp ingest " + lsp_json, rid, store, rt, worker);

  // 5. M80: /doctor + autocomplete + Native C ABI
  const std::string doc = rt.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc.find("\"lsp_diagnostics\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"mcp_registered_tools\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"timeline_filter_active\":false") != std::string::npos);

  const auto ac_qr = core::autocomplete::complete_composer_input("/login-q", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_qr.items.empty() && ac_qr.items.front().insert_text == "/login-qr");
  const auto ac_fl = core::autocomplete::complete_composer_input("/filt", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_fl.items.empty() && ac_fl.items.front().insert_text == "/filter");
  const auto ac_mc = core::autocomplete::complete_composer_input("/mcp", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_mc.items.empty() && ac_mc.items.front().insert_text == "/mcp");
  const auto ac_ls = core::autocomplete::complete_composer_input("/lsp", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_ls.items.empty() && ac_ls.items.front().insert_text == "/lsp");

  pchat_ios_engine_init();
  pchat_ios_submit_input("/account add work matrix https://work.example @work:example");
  const std::string sw_res = pchat_ios_switch_account("work");
  PCHAT_EXPECT(sw_res.find("Switched active account to 'work'") != std::string::npos);

  const std::string fl_set = pchat_ios_set_room_filter("NOMATCH_TOKEN_999");
  PCHAT_EXPECT(fl_set.find("0/") != std::string::npos);
  PCHAT_EXPECT(std::string(pchat_ios_active_timeline_text()).empty());
  const std::string fl_clr = pchat_ios_set_room_filter(nullptr);
  PCHAT_EXPECT(fl_clr.find("Cleared") != std::string::npos);
  PCHAT_EXPECT(!std::string(pchat_ios_active_timeline_text()).empty());

  const std::string lm_json = pchat_ios_lsp_mcp_summary();
  PCHAT_EXPECT(lm_json.find("\"mcp_tools\":") != std::string::npos);
  PCHAT_EXPECT(lm_json.find("\"lsp_diagnostics\":") != std::string::npos);
  PCHAT_EXPECT(lm_json.find("\"accounts\":") != std::string::npos);

  return pchat::test::finish("m79_m80");
}
