// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 99 + Milestone 100 (58th Headless C++26 CTest Suite -- Centennial Release):
//   * M99: Matrix Federation `.well-known` & Server Capabilities Probe (`/federation-check`
//          via live loopback `GET /.well-known/matrix/client` -> `GET /_matrix/client/versions`)
//          and Cross-Protocol Bridge Relay Rules (`/relay` with anti-loop guard + PCV1 Vault v4)
//   * M100: Deterministic 8-Pillar Centennial Self-Verification Suite (`/verify-all`),
//           Sandboxed Markdown Diagnostic Report Exporter (`/doctor-export`), `/doctor`
//           milestone 100 telemetry, `/` autocomplete, and Native C ABI
//           (`pchat_ios_verify_all_json`, `pchat_ios_relays_json`)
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

export module pchat.test.m99_m100;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.net.http;
import pchat.store.vault;
import pchat.proto.matrix.client;
import pchat.agent.executor;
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

class mock_m99_http_server {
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

  ~mock_m99_http_server() { stop(); }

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
        if (path == "/.well-known/matrix/client") {
          resp_body = R"({"m.homeserver":{"base_url":")" + base_url() + R"("}})";
        } else if (path == "/_matrix/client/versions") {
          resp_body =
              R"({"versions":["v1.11","v1.13","v1.15"],"unstable_features":{"org.matrix.msc4186":true}})";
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

  // 1. M99: Unit verification of Matrix federation target normalizer & capability evaluator
  {
    PCHAT_EXPECT(proto::matrix::normalize_homeserver_target("matrix.org/") == "https://matrix.org");
    const auto wk_req = proto::matrix::build_well_known_client_request("progressive.chat/");
    PCHAT_EXPECT(wk_req.method == "GET");
    PCHAT_EXPECT(wk_req.url == "https://progressive.chat/.well-known/matrix/client");

    net::http_response wk_resp;
    wk_resp.status_code = 200;
    wk_resp.body = R"({"m.homeserver":{"base_url":"https://matrix.progressive.chat/"}})";
    net::http_response ver_resp;
    ver_resp.status_code = 200;
    ver_resp.body =
        R"({"versions":["v1.11","v1.15"],"unstable_features":{"org.matrix.msc4186":true}})";
    const auto rep =
        proto::matrix::evaluate_federation_report("progressive.chat", wk_resp, ver_resp);
    PCHAT_EXPECT(rep.well_known_found);
    PCHAT_EXPECT(rep.resolved_homeserver == "https://matrix.progressive.chat");
    PCHAT_EXPECT(rep.versions_ok && rep.spec_versions.size() == 2u);
    PCHAT_EXPECT(rep.has_auth_media && rep.has_sliding_sync && rep.has_oidc);
  }

  // 2. M99: Live HTTP loopback for /federation-check
  mock_m99_http_server srv;
  PCHAT_EXPECT(srv.start(2));

  core::chat_store store;
  const core::room_id rid{"!centennial:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.name = "Centennial HQ";
    rs.encryption = core::encryption_state::verified;
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }

  const std::filesystem::path tmp_ws =
      std::filesystem::temp_directory_path() / "pchat_m99_m100_ws";
  std::error_code ec;
  std::filesystem::remove_all(tmp_ws, ec);
  std::filesystem::create_directories(tmp_ws, ec);

  runtime::runtime_state rt;
  rt.executor.set_workspace(tmp_ws);
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.access_token = "tok99";
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};

  runtime::live_worker worker;

  const auto fed_cmd = runtime::handle_slash_command(
      "/federation-check " + srv.base_url(), rid, store, rt, worker);
  PCHAT_EXPECT(fed_cmd.handled &&
               fed_cmd.message.find("Probing Matrix federation .well-known & /versions") !=
                   std::string::npos);

  std::vector<runtime::ev_notice> notices;
  for (int spin = 0; spin < 100 && notices.empty(); ++spin) {
    for (const auto &ev : worker.drain_events()) {
      if (const auto *n = std::get_if<runtime::ev_notice>(&ev))
        notices.push_back(*n);
    }
    if (notices.empty())
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  worker.stop();
  srv.stop();

  PCHAT_EXPECT(notices.size() == 1u);
  if (!notices.empty()) {
    PCHAT_EXPECT(!notices[0].is_error);
    PCHAT_EXPECT(notices[0].text.find("Federation Check [") != std::string::npos);
    PCHAT_EXPECT(notices[0].text.find("versions=3 (latest=v1.15)") != std::string::npos);
    PCHAT_EXPECT(notices[0].text.find("well_known=yes") != std::string::npos);
    PCHAT_EXPECT(notices[0].text.find("sliding_sync=yes") != std::string::npos);
    PCHAT_EXPECT(notices[0].text.find("auth_media=yes") != std::string::npos);
    PCHAT_EXPECT(notices[0].text.find("oidc=yes") != std::string::npos);
  }

  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 2u);
  if (reqs.size() >= 2u) {
    PCHAT_EXPECT(reqs[0].method == "GET" && reqs[0].path == "/.well-known/matrix/client");
    PCHAT_EXPECT(reqs[1].method == "GET" && reqs[1].path == "/_matrix/client/versions");
  }

  // 3. M99: Cross-Protocol Bridge Relay Rules (/relay) with anti-loop guard & Vault v4 persistence
  const auto rel_self =
      runtime::handle_slash_command("/relay add !r !r", rid, store, rt, worker);
  PCHAT_EXPECT(rel_self.handled &&
               rel_self.message.find("Rejected invalid relay rule") != std::string::npos);

  const auto rel_add = runtime::handle_slash_command(
      "/relay add !matrix:ex #irc:net [bridge]", rid, store, rt, worker);
  PCHAT_EXPECT(rel_add.handled &&
               rel_add.message.find("Added cross-protocol relay #1: !matrix:ex -> #irc:net") !=
                   std::string::npos);

  const auto rel_list = runtime::handle_slash_command("/relay list", rid, store, rt, worker);
  PCHAT_EXPECT(rel_list.handled &&
               rel_list.message.find("Cross-Protocol Relays (1):") != std::string::npos &&
               rel_list.message.find("#1 !matrix:ex -> #irc:net ([bridge])") != std::string::npos);

  const auto rel_fwd = runtime::handle_slash_command(
      "/relay test !matrix:ex hello world", rid, store, rt, worker);
  PCHAT_EXPECT(rel_fwd.handled &&
               rel_fwd.message.find("1 target(s): | #irc:net: [bridge] hello world") !=
                   std::string::npos);

  const auto rel_loop1 = runtime::handle_slash_command(
      "/relay test !matrix:ex [bridge] echo", rid, store, rt, worker);
  PCHAT_EXPECT(rel_loop1.handled &&
               rel_loop1.message.find("0 forwards (no rule or anti-loop blocked)") !=
                   std::string::npos);

  const auto rel_loop2 = runtime::handle_slash_command(
      "/relay test !matrix:ex [relay] echo", rid, store, rt, worker);
  PCHAT_EXPECT(rel_loop2.handled &&
               rel_loop2.message.find("0 forwards (no rule or anti-loop blocked)") !=
                   std::string::npos);

  const std::filesystem::path tmp_vault =
      std::filesystem::temp_directory_path() / "pchat_m99_m100_vault.pcv1";
  std::filesystem::remove(tmp_vault, ec);
  const auto snap_out = rt.capture_snapshot(nullptr, &store);
  PCHAT_EXPECT(store::save_encrypted_vault_file(tmp_vault, snap_out, "m100-pass"));
  const auto snap_in = store::load_encrypted_vault_file(tmp_vault, "m100-pass");
  PCHAT_EXPECT(snap_in.has_value());
  runtime::runtime_state rt_restored;
  rt_restored.apply_snapshot(*snap_in, nullptr, &store);
  PCHAT_EXPECT(rt_restored.relays.size() == 1u);
  if (!rt_restored.relays.rules().empty()) {
    PCHAT_EXPECT(rt_restored.relays.rules()[0].src_room == "!matrix:ex");
    PCHAT_EXPECT(rt_restored.relays.rules()[0].dst_room == "#irc:net");
    PCHAT_EXPECT(rt_restored.relays.rules()[0].prefix == "[bridge]");
  }
  std::filesystem::remove(tmp_vault, ec);

  // 4. M100: Deterministic 8-Pillar Centennial Self-Verification Suite (/verify-all)
  const auto ver_cmd = runtime::handle_slash_command("/verify-all", rid, store, rt, worker);
  PCHAT_EXPECT(ver_cmd.handled &&
               ver_cmd.message.find("Centennial Self-Verification (M100): 8/8 PASS") !=
                   std::string::npos);
  PCHAT_EXPECT(ver_cmd.message.find("Crypto/E2EE:OK") != std::string::npos);
  PCHAT_EXPECT(ver_cmd.message.find("PCV1 Vault v4:OK") != std::string::npos);
  PCHAT_EXPECT(ver_cmd.message.find("Multi-Protocol:OK") != std::string::npos);
  PCHAT_EXPECT(ver_cmd.message.find("Cordis/Linter:OK") != std::string::npos);
  PCHAT_EXPECT(ver_cmd.message.find("CodeIndex/Deps:OK") != std::string::npos);
  PCHAT_EXPECT(ver_cmd.message.find("Quasi-WM:OK") != std::string::npos);
  PCHAT_EXPECT(ver_cmd.message.find("Radio/Browser:OK") != std::string::npos);
  PCHAT_EXPECT(ver_cmd.message.find("Media/Privacy:OK") != std::string::npos);

  // 5. M100: Sandboxed Markdown Diagnostic Report Exporter (/doctor-export)
  const auto exp_bad =
      runtime::handle_slash_command("/doctor-export ../escape.md", rid, store, rt, worker);
  PCHAT_EXPECT(exp_bad.handled &&
               exp_bad.message.find("escapes workspace sandbox") != std::string::npos);

  const auto exp_ok =
      runtime::handle_slash_command("/doctor-export reports/m100.md", rid, store, rt, worker);
  PCHAT_EXPECT(exp_ok.handled &&
               exp_ok.message.find("Exported M100 diagnostic Markdown report") !=
                   std::string::npos);
  const std::filesystem::path md_path = tmp_ws / "reports" / "m100.md";
  PCHAT_EXPECT(std::filesystem::exists(md_path));
  {
    std::ifstream ifs(md_path, std::ios::binary);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    const std::string md = oss.str();
    PCHAT_EXPECT(md.find("# Progressive Chat M100 Diagnostic Report") != std::string::npos);
    PCHAT_EXPECT(md.find("8/8") != std::string::npos);
    PCHAT_EXPECT(md.find("\"milestone\":100") != std::string::npos);
    PCHAT_EXPECT(md.find("## Verification Pillars") != std::string::npos);
  }

  // 6. M100: /doctor Centennial telemetry, `/` autocomplete, and Native C ABI
  const std::string doc = rt.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc.find("\"milestone\":100") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"relay_rules\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"verify_all_passed\":8") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"verify_all_total\":8") != std::string::npos);

  const auto ac_fed = core::autocomplete::complete_composer_input("/fed", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_fed.items.empty() && ac_fed.items.front().insert_text == "/federation-check");
  const auto ac_rel = core::autocomplete::complete_composer_input("/rela", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_rel.items.empty() && ac_rel.items.front().insert_text == "/relay");
  const auto ac_ver = core::autocomplete::complete_composer_input("/ver", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_ver.items.empty() && ac_ver.items.front().insert_text == "/verify-all");
  const auto ac_de = core::autocomplete::complete_composer_input("/doctor-e", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_de.items.empty() && ac_de.items.front().insert_text == "/doctor-export");

  pchat_ios_engine_init();
  const std::string va_json = pchat_ios_verify_all_json();
  PCHAT_EXPECT(va_json.find("\"milestone\":100") != std::string::npos &&
               va_json.find("\"passed\":8") != std::string::npos &&
               va_json.find("\"total\":8") != std::string::npos &&
               va_json.find("\"all_pass\":true") != std::string::npos);

  const std::string r0 = pchat_ios_relays_json();
  PCHAT_EXPECT(r0 == "[]");
  pchat_ios_submit_input("/relay add !a:ex #b:irc [x]");
  const std::string r1 = pchat_ios_relays_json();
  PCHAT_EXPECT(r1.find("!a:ex") != std::string::npos &&
               r1.find("#b:irc") != std::string::npos &&
               r1.find("[x]") != std::string::npos);

  std::filesystem::remove_all(tmp_ws, ec);
  return pchat::test::finish("m99_m100");
}
