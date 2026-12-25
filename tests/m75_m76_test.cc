// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 75 + Milestone 76 test suite:
//   * M75: MSC3765 rich topic parsing (/sync & Sliding Sync) & sending (`/topic plain |html=rich`),
//          `/room-info` rich_topic reporting, and MSC4140 server-delayed events
//          (`/delayed send-in`, `/delayed cancel`)
//   * M76: Pure C++26 workspace snapshots (`/snapshot create|list|diff|rewind` & `/rewind`),
//          `/compact` + `/context-stats` compaction telemetry, `/doctor`, autocomplete,
//          and Native C ABI pchat_ios_snapshots_json()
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

export module pchat.test.m75_m76;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.proto.matrix.client;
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

class mock_m75_http_server {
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

  ~mock_m75_http_server() { stop(); }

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
        std::string resp_body = R"({"event_id":"$m75"})";
        if (path.find("org.matrix.msc4140.delay=") != std::string::npos)
          resp_body = R"({"delay_id":"dly75-abc"})";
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

  // 1. M75: MSC3765 rich topic ingestion via Sliding Sync (`m.topic: {"m.text": [...]}`)
  core::chat_store store;
  proto::matrix::sliding_sync_session ss;
  const std::string ss_json = R"({
    "pos": "p75",
    "rooms": {
      "!rich75:progressive.chat": {
        "name": "Rich Topic Room",
        "required_state": [
          {
            "type": "m.room.topic",
            "content": {
              "topic": "Welcome to C++26",
              "m.topic": {
                "m.text": [
                  {"mimetype": "text/plain", "body": "Welcome to C++26"},
                  {"mimetype": "text/html", "body": "<b>Welcome</b> to <code>C++26</code>"}
                ]
              }
            }
          }
        ]
      }
    }
  })";
  const auto ss_res = ss.ingest(store, core::account_id{"matrix-main"}, "@anton:progressive.chat",
                                ss_json);
  PCHAT_EXPECT(ss_res.ok);
  const auto *rr = store.find_room("!rich75:progressive.chat");
  PCHAT_EXPECT(rr != nullptr);
  PCHAT_EXPECT(rr->topic_plain == "Welcome to C++26");
  PCHAT_EXPECT(rr->topic_html == "<b>Welcome</b> to <code>C++26</code>");

  // 2. M75: Live HTTP loopback for /topic (MSC3765 rich HTML) & /delayed (MSC4140 send-in + cancel)
  mock_m75_http_server srv;
  PCHAT_EXPECT(srv.start(3));

  const core::room_id rid{"!rich75:progressive.chat"};
  store.active_room = rid;

  const std::filesystem::path tmp_ws =
      std::filesystem::temp_directory_path() / "pchat_m75_m76_ws";
  std::error_code ec;
  std::filesystem::remove_all(tmp_ws, ec);
  std::filesystem::create_directories(tmp_ws / "src", ec);
  {
    std::ofstream f(tmp_ws / "src" / "main.cc", std::ios::binary);
    f << "int version() { return 75; }\n";
  }

  runtime::runtime_state rt;
  rt.executor.set_workspace(tmp_ws);
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.access_token = "tok75";
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};

  runtime::live_worker worker;

  const auto r_top = runtime::handle_slash_command(
      "/topic Release v75 |html=<strong>Release v75</strong>", rid, store, rt, worker);
  PCHAT_EXPECT(r_top.handled && r_top.message.find("MSC3765") != std::string::npos);

  const auto r_info = runtime::handle_slash_command("/room-info", rid, store, rt, worker);
  PCHAT_EXPECT(r_info.handled && r_info.message.find("rich_topic=yes") != std::string::npos);
  PCHAT_EXPECT(r_info.message.find("topic='Release v75'") != std::string::npos);

  const auto r_dly = runtime::handle_slash_command(
      "/delayed send-in 30 Scheduled ping from M75", rid, store, rt, worker);
  PCHAT_EXPECT(r_dly.handled && r_dly.message.find("MSC4140") != std::string::npos);

  const auto r_can =
      runtime::handle_slash_command("/delayed cancel dly75-abc", rid, store, rt, worker);
  PCHAT_EXPECT(r_can.handled && r_can.message.find("dly75-abc") != std::string::npos);

  std::size_t notices = 0;
  bool saw_delay_id = false;
  for (int spin = 0; spin < 100 && notices < 3; ++spin) {
    for (const auto &ev : worker.drain_events()) {
      if (const auto *n = std::get_if<runtime::ev_notice>(&ev)) {
        ++notices;
        if (n->text.find("delay_id=dly75-abc") != std::string::npos)
          saw_delay_id = true;
      }
    }
    if (notices < 3)
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  worker.stop();
  srv.stop();

  PCHAT_EXPECT(notices == 3u);
  PCHAT_EXPECT(saw_delay_id);
  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 3u);
  PCHAT_EXPECT(reqs[0].path.find("/state/m.room.topic") != std::string::npos);
  PCHAT_EXPECT(reqs[0].body.find("<strong>Release v75</strong>") != std::string::npos);
  PCHAT_EXPECT(reqs[1].path.find("org.matrix.msc4140.delay=30000") != std::string::npos);
  PCHAT_EXPECT(reqs[2].method == "POST");
  PCHAT_EXPECT(reqs[2].path.find("/_matrix/client/unstable/org.matrix.msc4140/delayed_events/dly75-abc") !=
               std::string::npos);
  PCHAT_EXPECT(reqs[2].body.find("\"action\":\"cancel\"") != std::string::npos);

  // 3. M76: Pure C++26 Workspace Snapshots (/snapshot create|list|diff & /rewind)
  const auto s_cr =
      runtime::handle_slash_command("/snapshot create before-refactor", rid, store, rt, worker);
  PCHAT_EXPECT(s_cr.handled && s_cr.message.find("snap-1") != std::string::npos);
  PCHAT_EXPECT(rt.snapshots.size() == 1u);

  // Mutate an existing file and create an extra untracked file
  {
    std::ofstream f(tmp_ws / "src" / "main.cc", std::ios::binary | std::ios::trunc);
    f << "int version() { return 999; }\n";
    std::ofstream g(tmp_ws / "src" / "scratch.cc", std::ios::binary | std::ios::trunc);
    g << "// extra\n";
  }
  const auto s_diff =
      runtime::handle_slash_command("/snapshot diff snap-1", rid, store, rt, worker);
  PCHAT_EXPECT(s_diff.handled);
  PCHAT_EXPECT(s_diff.message.find("modified=1") != std::string::npos);
  PCHAT_EXPECT(s_diff.message.find("added=1") != std::string::npos);

  // /rewind snap-1 must restore main.cc and remove scratch.cc!
  const auto s_rw = runtime::handle_slash_command("/rewind snap-1", rid, store, rt, worker);
  PCHAT_EXPECT(s_rw.handled && s_rw.message.find("restored 1") != std::string::npos);
  PCHAT_EXPECT(s_rw.message.find("removed 1") != std::string::npos);
  PCHAT_EXPECT(!std::filesystem::exists(tmp_ws / "src" / "scratch.cc", ec));
  {
    std::ifstream ifs(tmp_ws / "src" / "main.cc");
    const std::string restored((std::istreambuf_iterator<char>(ifs)),
                               std::istreambuf_iterator<char>());
    PCHAT_EXPECT(restored.find("return 75;") != std::string::npos);
  }

  // 4. M76: /compact telemetry + /context-stats + /doctor + autocomplete + Native C ABI
  for (int i = 0; i < 10; ++i) {
    core::timeline_event ev;
    ev.id = core::event_id{"$c" + std::to_string(i)};
    ev.room = rid;
    ev.sender = core::user_id{"@anton:progressive.chat"};
    ev.body = std::string(120, 'X');
    store.append_event(std::move(ev));
  }
  const auto r_cmp = runtime::handle_slash_command("/compact 300", rid, store, rt, worker);
  PCHAT_EXPECT(r_cmp.handled && rt.compaction_count == 1u && rt.compacted_chars_saved > 0u);

  const auto r_cs = runtime::handle_slash_command("/context-stats", rid, store, rt, worker);
  PCHAT_EXPECT(r_cs.handled && r_cs.message.find("compactions=1") != std::string::npos);
  PCHAT_EXPECT(r_cs.message.find("snapshots=1") != std::string::npos);

  const std::string doc = rt.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc.find("\"workspace_snapshots\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"context_compactions\":1") != std::string::npos);

  const auto ac_dl = core::autocomplete::complete_composer_input("/delay", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_dl.items.empty() && ac_dl.items.front().insert_text == "/delayed");
  const auto ac_sn = core::autocomplete::complete_composer_input("/snap", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_sn.items.empty() && ac_sn.items.front().insert_text == "/snapshot");
  const auto ac_rw = core::autocomplete::complete_composer_input("/rewin", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_rw.items.empty() && ac_rw.items.front().insert_text == "/rewind");

  pchat_ios_engine_init();
  const std::string sn_json = pchat_ios_snapshots_json();
  PCHAT_EXPECT(sn_json.find("\"snapshots\":[") != std::string::npos);
  PCHAT_EXPECT(sn_json.find("\"compactions\":") != std::string::npos);

  std::filesystem::remove_all(tmp_ws, ec);
  return pchat::test::finish("m75_m76");
}
