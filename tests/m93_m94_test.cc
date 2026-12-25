// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 93 + Milestone 94 (55th Headless C++26 CTest Suite):
//   * M93: Matrix MSC1763 Room Retention (`m.room.retention` via `/retention show|set|clear`),
//          Push Gateways Audit (`GET /_matrix/client/v3/pushers` & `POST .../pushers/set` via
//          `/pushers list|delete`), and Account 3PID Audit (`GET /_matrix/client/v3/account/3pid`
//          via `/3pid`)
//   * M94: Zero-Dependency Pure C++26 Workspace Code Indexer (`/index build|search|stats`),
//          In-Process Core Engine Micro-Benchmark (`/bench-core`), `/doctor`, `/` autocomplete,
//          and Native C ABI (`pchat_ios_index_retention_json`, `pchat_ios_rebuild_code_index`)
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

export module pchat.test.m93_m94;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.net.http;
import pchat.proto.matrix.client;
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

class mock_m93_http_server {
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

  ~mock_m93_http_server() { stop(); }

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
        if (path == "/_matrix/client/v3/pushers") {
          resp_body =
              R"({"pushers":[{"app_id":"org.progressive.ios","pushkey":"pk_ios","kind":"http","app_display_name":"Progressive Chat","device_display_name":"iPad","data":{"url":"https://push.progressive.chat/_matrix/push/v1/notify"}},{"app_id":"org.unifiedpush.demo","pushkey":"pk_up","kind":"http","data":{"url":"https://up.progressive.chat"}}]})";
        } else if (path == "/_matrix/client/v3/account/3pid") {
          resp_body =
              R"({"threepids":[{"medium":"email","address":"anton@progressive.chat","added_at":1700000000,"validated_at":1700000010},{"medium":"msisdn","address":"491700000000","added_at":1700000020,"validated_at":1700000030}]})";
        } else if (path.find("/m.room.retention") != std::string::npos) {
          resp_body = R"({"event_id":"$ret93"})";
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

  // 1. M93: Unit checks for m.room.retention, pushers & 3PID parsers
  {
    const auto rp = proto::matrix::parse_room_retention_content(
        R"({"min_lifetime":86400000,"max_lifetime":2592000000})");
    PCHAT_EXPECT(rp.configured && rp.min_lifetime_ms == 86400000ULL &&
                 rp.max_lifetime_ms == 2592000000ULL);
    const auto dp = proto::matrix::build_delete_pusher_request("https://hs.ex", "tok", "app.id",
                                                               "pk1");
    PCHAT_EXPECT(dp.method == "POST" && dp.body.find("\"kind\":null") != std::string::npos);
  }

  // 2. M93: Live HTTP loopback for /retention (set + clear), /pushers (list + delete) & /3pid
  mock_m93_http_server srv;
  PCHAT_EXPECT(srv.start(5));

  core::chat_store store;
  const core::room_id rid{"!room93:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.name = "M93 Hygiene Room";
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }

  const std::filesystem::path tmp_ws =
      std::filesystem::temp_directory_path() / "pchat_m93_m94_ws";
  std::error_code ec;
  std::filesystem::remove_all(tmp_ws, ec);
  std::filesystem::create_directories(tmp_ws / "src", ec);
  std::filesystem::create_directories(tmp_ws / "scripts", ec);
  std::filesystem::create_directories(tmp_ws / ".git", ec);
  {
    std::ofstream f(tmp_ws / "src" / "demo.cc", std::ios::binary);
    f << "export module demo.engine;\nimport std;\nstruct WidgetEngine {\n  int x = 0;\n};\n"
         "enum class WidgetState { idle };\nclass WidgetRouter {};\n";
  }
  {
    std::ofstream f(tmp_ws / "scripts" / "helper.py", std::ios::binary);
    f << "def scan_symbols():\n    return True\n";
  }
  {
    std::ofstream f(tmp_ws / ".git" / "ignored.cc", std::ios::binary);
    f << "struct MustSkipGit {};\n";
  }

  runtime::runtime_state rt;
  rt.executor.set_workspace(tmp_ws);
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.access_token = "tok93";
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};

  runtime::live_worker worker;

  const auto ret_set = runtime::handle_slash_command("/retention set 1 30", rid, store, rt, worker);
  PCHAT_EXPECT(ret_set.handled && ret_set.message.find("1d..30d") != std::string::npos);
  const auto ret_show = runtime::handle_slash_command("/retention show", rid, store, rt, worker);
  PCHAT_EXPECT(ret_show.handled &&
               ret_show.message.find("min=1d, max=30d") != std::string::npos);
  const auto ret_clr = runtime::handle_slash_command("/retention clear", rid, store, rt, worker);
  PCHAT_EXPECT(ret_clr.handled &&
               ret_clr.message.find("Clearing Matrix m.room.retention") != std::string::npos);
  // Restore one retention entry locally for /doctor check
  rt.room_retentions[rid.value] = {86400000ULL, 2592000000ULL, true};

  const auto push_ls = runtime::handle_slash_command("/pushers list", rid, store, rt, worker);
  PCHAT_EXPECT(push_ls.handled &&
               push_ls.message.find("Querying Matrix push gateways") != std::string::npos);
  const auto push_del = runtime::handle_slash_command(
      "/pushers delete org.progressive.ios pk_ios", rid, store, rt, worker);
  PCHAT_EXPECT(push_del.handled &&
               push_del.message.find("Deleting Matrix pusher 'org.progressive.ios'") !=
                   std::string::npos);
  const auto tp_ls = runtime::handle_slash_command("/3pid list", rid, store, rt, worker);
  PCHAT_EXPECT(tp_ls.handled &&
               tp_ls.message.find("Querying Matrix account 3PIDs") != std::string::npos);

  std::vector<runtime::ev_notice> notices;
  for (int spin = 0; spin < 100 && notices.size() < 5u; ++spin) {
    for (const auto &ev : worker.drain_events()) {
      if (const auto *n = std::get_if<runtime::ev_notice>(&ev))
        notices.push_back(*n);
    }
    if (notices.size() < 5u)
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  worker.stop();
  srv.stop();

  PCHAT_EXPECT(notices.size() == 5u);
  PCHAT_EXPECT(notices[0].text.find("Updated m.room.retention") != std::string::npos &&
               notices[0].text.find("1d..30d") != std::string::npos);
  PCHAT_EXPECT(notices[1].text.find("(cleared)") != std::string::npos);
  PCHAT_EXPECT(notices[2].text.find("Matrix Push Gateways (2):") != std::string::npos &&
               notices[2].pushers.size() == 2u);
  PCHAT_EXPECT(notices[3].text.find("Deleted Matrix pusher 'org.progressive.ios'") !=
               std::string::npos);
  PCHAT_EXPECT(notices[4].text.find("Matrix Account 3PIDs (2):") != std::string::npos &&
               notices[4].threepids.size() == 2u);
  rt.cached_pushers = notices[2].pushers;
  rt.cached_threepids = notices[4].threepids;

  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 5u);
  PCHAT_EXPECT(reqs[0].method == "PUT" &&
               reqs[0].path.find("/state/m.room.retention") != std::string::npos &&
               reqs[0].body.find("\"min_lifetime\":86400000") != std::string::npos &&
               reqs[0].body.find("\"max_lifetime\":2592000000") != std::string::npos);
  PCHAT_EXPECT(reqs[1].method == "PUT" && reqs[1].body == "{}");
  PCHAT_EXPECT(reqs[2].method == "GET" && reqs[2].path == "/_matrix/client/v3/pushers");
  PCHAT_EXPECT(reqs[3].method == "POST" && reqs[3].path == "/_matrix/client/v3/pushers/set" &&
               reqs[3].body.find("\"kind\":null") != std::string::npos);
  PCHAT_EXPECT(reqs[4].method == "GET" && reqs[4].path == "/_matrix/client/v3/account/3pid");

  // 3. M94: Pure C++26 Workspace Code Indexer (/index build|search|stats)
  const auto idx_b = runtime::handle_slash_command("/index build", rid, store, rt, worker);
  PCHAT_EXPECT(idx_b.handled &&
               idx_b.message.find("files=2, modules=1, symbols=5, imports=1") != std::string::npos);

  const auto idx_s1 =
      runtime::handle_slash_command("/index search WidgetEngine", rid, store, rt, worker);
  PCHAT_EXPECT(idx_s1.handled &&
               idx_s1.message.find("[struct] WidgetEngine (src/demo.cc:") != std::string::npos);
  const auto idx_s2 =
      runtime::handle_slash_command("/index search scan_symbols", rid, store, rt, worker);
  PCHAT_EXPECT(idx_s2.handled &&
               idx_s2.message.find("[func] scan_symbols (scripts/helper.py:") != std::string::npos);
  const auto idx_skip =
      runtime::handle_slash_command("/index search MustSkipGit", rid, store, rt, worker);
  PCHAT_EXPECT(idx_skip.handled &&
               idx_skip.message.find("0 symbols matching") != std::string::npos);

  // 4. M94: In-Process Pure C++26 Core Micro-Benchmark (/bench-core)
  const auto bench = runtime::handle_slash_command("/bench-core", rid, store, rt, worker);
  PCHAT_EXPECT(bench.handled &&
               bench.message.find("Core Micro-Bench (pure C++26): sha256x512=") !=
                   std::string::npos);
  PCHAT_EXPECT(bench.message.find("hkdfx128=") != std::string::npos &&
               bench.message.find("blurhashx256=") != std::string::npos &&
               bench.message.find("jsonx256=") != std::string::npos &&
               bench.message.find("lintx256=") != std::string::npos &&
               bench.message.find("total=") != std::string::npos);

  // 5. M94: /doctor telemetry + `/` autocomplete + Native C ABI
  const std::string doc = rt.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc.find("\"code_index_files\":2") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"code_index_symbols\":5") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"retention_rooms\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"cached_pushers\":2") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"cached_threepids\":2") != std::string::npos);

  const auto ac_ret = core::autocomplete::complete_composer_input("/rete", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_ret.items.empty() && ac_ret.items.front().insert_text == "/retention");
  const auto ac_pus = core::autocomplete::complete_composer_input("/pus", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_pus.items.empty() && ac_pus.items.front().insert_text == "/pushers");
  const auto ac_3p = core::autocomplete::complete_composer_input("/3p", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_3p.items.empty() && ac_3p.items.front().insert_text == "/3pid");
  const auto ac_ind = core::autocomplete::complete_composer_input("/ind", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_ind.items.empty() && ac_ind.items.front().insert_text == "/index");
  const auto ac_ben = core::autocomplete::complete_composer_input("/ben", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_ben.items.empty() && ac_ben.items.front().insert_text == "/bench-core");

  pchat_ios_engine_init();
  const std::string reb = pchat_ios_rebuild_code_index();
  PCHAT_EXPECT(reb.find("Code Index rebuilt:") != std::string::npos);
  const std::string ir_json = pchat_ios_index_retention_json();
  PCHAT_EXPECT(ir_json.find("\"files_scanned\":") != std::string::npos &&
               ir_json.find("\"modules\":") != std::string::npos &&
               ir_json.find("\"symbols\":") != std::string::npos &&
               ir_json.find("\"retention_rooms\":") != std::string::npos &&
               ir_json.find("\"pushers\":") != std::string::npos &&
               ir_json.find("\"threepids\":") != std::string::npos);

  std::filesystem::remove_all(tmp_ws, ec);
  return pchat::test::finish("m93_m94");
}
