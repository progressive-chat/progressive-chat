// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 279 + Milestone 280 (148th Headless C++26 CTest Suite):
//   * M279: Live Native GUI Login Modal -> Real Loopback Matrix v3 Password Login ->
//           Autonomous `live_matrix_sync_driver` Bootstrap + Encrypted Disk Cache Open +
//           Initial `/sync` Timeline Ingestion & Grouped Trust Shield Clustering
//   * M280: 84-Pillar Live Native GUI & Daily-Driver UX Release Readiness Gate v19
//           (`/release-gate v19 [json]`, `/release-report v19 <path.md>`, `/doctor`, C ABI)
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
#include <sys/time.h>
#include <unistd.h>
#endif
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m279_m280;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

namespace {

#if defined(_WIN32)
using sock_t = SOCKET;
constexpr sock_t kBadSock = INVALID_SOCKET;
inline void close_sock(sock_t s) { ::closesocket(s); }
inline void set_sock_timeout(sock_t s, int ms) {
  const DWORD tv = static_cast<DWORD>(ms);
  (void)::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&tv), sizeof(tv));
}
#else
using sock_t = int;
constexpr sock_t kBadSock = -1;
inline void close_sock(sock_t s) { ::close(s); }
inline void set_sock_timeout(sock_t s, int ms) {
  timeval tv{};
  tv.tv_sec = ms / 1000;
  tv.tv_usec = (ms % 1000) * 1000;
  (void)::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
}
#endif

sock_t bind_loopback(std::uint16_t &port) {
#if defined(_WIN32)
  WSADATA wd{};
  (void)::WSAStartup(MAKEWORD(2, 2), &wd);
#endif
  sock_t ls = ::socket(AF_INET, SOCK_STREAM, 0);
  if (ls == kBadSock)
    return kBadSock;
  int yes = 1;
  (void)::setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&yes),
                     sizeof(yes));
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = 0;
  if (::bind(ls, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 || ::listen(ls, 8) != 0) {
    close_sock(ls);
    return kBadSock;
  }
  socklen_t alen = sizeof(addr);
  if (::getsockname(ls, reinterpret_cast<sockaddr *>(&addr), &alen) != 0) {
    close_sock(ls);
    return kBadSock;
  }
  port = ntohs(addr.sin_port);
  set_sock_timeout(ls, 5000);
  return ls;
}

void send_http_json(sock_t c, int status, std::string_view body) {
  const std::string hdr = "HTTP/1.1 " + std::to_string(status) +
                          " OK\r\nContent-Type: application/json\r\nContent-Length: " +
                          std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n";
  const std::string full = hdr + std::string(body);
  (void)::send(c, full.data(), static_cast<int>(full.size()), 0);
}

}  // namespace

extern "C++" int main() {
  // 1. M279: Live Loopback TCP Matrix Login Modal -> Sync Driver Bootstrap + Disk Cache + Sync.
  {
    std::uint16_t port = 0;
    sock_t ls = bind_loopback(port);
    PCHAT_EXPECT(ls != kBadSock && port != 0);

    std::atomic<int> served{0};
    std::thread srv([&]() {
      for (int i = 0; i < 2; ++i) {
        sock_t c = ::accept(ls, nullptr, nullptr);
        if (c == kBadSock)
          break;
        set_sock_timeout(c, 5000);
        char buf[4096]{};
        const int n = ::recv(c, buf, sizeof(buf) - 1, 0);
        const std::string req(buf, n > 0 ? static_cast<std::size_t>(n) : 0u);
        if (req.find("/_matrix/client/v3/login") != std::string::npos) {
          send_http_json(
              c, 200,
              R"json({"user_id":"@gui:loop","access_token":"tok_gui_279","device_id":"PCHATGUI1"})json");
          served.fetch_add(1);
        } else if (req.find("/_matrix/client/v3/sync") != std::string::npos) {
          send_http_json(
              c, 200,
              R"json({"next_batch":"s279_1","rooms":{"join":{"!livegui:loop":{"state":{"events":[{"type":"m.room.name","state_key":"","content":{"name":"Live GUI Loopback"}}]},"timeline":{"events":[{"type":"m.room.message","event_id":"$lg1","sender":"@alice:loop","origin_server_ts":1700000001000,"content":{"msgtype":"m.text","body":"Hello from live loopback homeserver!"}}]}}}}})json");
          served.fetch_add(1);
        } else {
          send_http_json(c, 404, R"json({"errcode":"M_NOT_FOUND"})json");
        }
        close_sock(c);
      }
      close_sock(ls);
    });

    core::chat_store chat;
    runtime::runtime_state rt;
    wm::rich_canvas::matrix_login_modal_model modal;
    modal.open("http://127.0.0.1:" + std::to_string(port));
    modal.set_credentials("@gui:loop", "LiveLoopSecret279!");

    const auto tmp_dir = std::filesystem::temp_directory_path() / "pchat_m279_gui_cache";
    std::error_code ec;
    std::filesystem::remove_all(tmp_dir, ec);

    const auto res = rt.login_and_bootstrap_sync_driver(modal, chat, true, tmp_dir.string());
    srv.join();

    PCHAT_EXPECT(served.load() == 2);
    PCHAT_EXPECT(res.ok);
    PCHAT_EXPECT(res.user_id == "@gui:loop");
    PCHAT_EXPECT(res.device_id == "PCHATGUI1");
    PCHAT_EXPECT(res.sync_driver_configured);
    PCHAT_EXPECT(res.initial_sync_ok);
    PCHAT_EXPECT(res.events_synced >= 1u);
    PCHAT_EXPECT(rt.matrix.connected);
    PCHAT_EXPECT(rt.sync_driver.is_configured());
    PCHAT_EXPECT(rt.disk_index.is_open());
    PCHAT_EXPECT(modal.phase() == wm::rich_canvas::login_phase::connected);
    PCHAT_EXPECT(modal.password().empty());
    PCHAT_EXPECT(modal.sync_driver_running());

    const auto *tl = chat.timeline_of("!livegui:loop");
    PCHAT_EXPECT(tl != nullptr && !tl->empty());
    if (tl != nullptr && !tl->empty()) {
      PCHAT_EXPECT(tl->back().body == "Hello from live loopback homeserver!");
      const auto grouped = wm::rich_canvas::build_grouped_timeline(*tl, {"@alice:loop"}, {});
      PCHAT_EXPECT(grouped.size() == tl->size());
    }
    std::filesystem::remove_all(tmp_dir, ec);
  }

  // 2. M280: 84-Pillar Live Native GUI Release Readiness Gate v19.
  {
    core::chat_store chat;
    runtime::runtime_state rt;
    runtime::live_worker worker;
    wm::workspace_manager wmm;
    const core::room_id rid{"!m280:progressive.chat"};

    const auto g19 = runtime::handle_slash_command("/release-gate v19", rid, chat, rt, worker, &wmm);
    PCHAT_EXPECT(g19.handled && g19.message.find("84/84 pillars READY") != std::string::npos);
    PCHAT_EXPECT(g19.message.find("Live-GUI-SAS-4S-RTC-Login-Models:OK") != std::string::npos);
    PCHAT_EXPECT(g19.message.find("Voyage-Skia-RoomSettings-Thread-SFrame:OK") != std::string::npos);
    PCHAT_EXPECT(g19.message.find("Native-Apple-Win32-7Tab-Matrix-SOTA:OK") != std::string::npos);
    PCHAT_EXPECT(g19.message.find("Live-Native-GUI-Wave-Gate19:OK") != std::string::npos);

    const auto g19j =
        runtime::handle_slash_command("/release-gate v19 json", rid, chat, rt, worker, &wmm);
    PCHAT_EXPECT(g19j.handled);
    PCHAT_EXPECT(g19j.message.find("\"gate_version\":19") != std::string::npos);
    PCHAT_EXPECT(g19j.message.find("\"passed\":84") != std::string::npos);
    PCHAT_EXPECT(g19j.message.find("\"ctest_suites\":148") != std::string::npos);
    PCHAT_EXPECT(g19j.message.find("\"verdict\":\"READY\"") != std::string::npos);

    const std::string doc = rt.run_doctor_diagnostics(chat, &wmm);
    PCHAT_EXPECT(doc.find("\"release_gate_v19_passed\":84") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"release_gate_v19_total\":84") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"release_gate_v19_verdict\":\"READY\"") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"live_native_gui_wave_complete\":true") != std::string::npos);

    const std::string md = rt.format_release_report_v19_markdown(chat, &wmm);
    PCHAT_EXPECT(md.find("Milestone 280 Live Native GUI Release Report (148 CTests, 84-Pillar Gate v19)") !=
                 std::string::npos);

    // Shared C ABI Gate v19 verification.
    pchat_ios_engine_init();
    const std::string abi19 = pchat_ios_release_gate_v19_json();
    PCHAT_EXPECT(abi19.find("\"gate_version\":19") != std::string::npos);
    PCHAT_EXPECT(abi19.find("\"passed\":84") != std::string::npos);
    PCHAT_EXPECT(abi19.find("\"verdict\":\"READY\"") != std::string::npos);
  }

  return pchat::test::finish("m279_m280");
}
