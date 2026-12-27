// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 301 + Milestone 302 (159th Headless C++26 CTest Suite):
//   * M301: Live Background `/sync` Auto-Loop (`run_live_sync_tick_for_gui`), PCV1 Vault
//           Auto-Restore -> `live_matrix_sync_driver` Bootstrap (`pchat_ios_auto_restore_session`),
//           Live Sync Pill (`pchat_ios_sync_pill_label`), & AES-256-CTR Encrypted MSC3245/MSC3246
//           Voice Note Waveform Bubble Engine (`send_voice_note_live` + `play_voice`)
//   * M302: Native macOS, iOS & Win32 Voice Note Waveform Rendering, Live Sync Pill,
//           Keychain/DPAPI Vault Auto-Login & `pchat_ios_jump_to_latest` Unread Clear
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

export module pchat.test.m301_m302;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.store.vault;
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
  if (::bind(ls, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 || ::listen(ls, 4) != 0) {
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

}  // namespace

extern "C++" int main() {
  // 1. M302: Encrypted MSC3245/MSC3246 Voice Note Waveform Bubble + Play/Pause + Jump to Latest!
  //    (Run before connecting the singleton engine to the temporary loopback server below.)
  {
    pchat_ios_engine_init();
    PCHAT_EXPECT(pchat_ios_voice_record_toggle() == 1);  // Start recording
    PCHAT_EXPECT(pchat_ios_voice_record_toggle() == 0);  // Stop -> emits encrypted Voice Note!

    const std::size_t idx = pchat_ios_bubble_count() - 1u;
    const std::string bj = pchat_ios_bubble_json(idx);
    PCHAT_EXPECT(bj.find("\"is_voice_note\":true") != std::string::npos);
    PCHAT_EXPECT(bj.find("\"voice_duration_ms\":3200") != std::string::npos);
    PCHAT_EXPECT(bj.find("\"voice_waveform\":[") != std::string::npos);

    const std::string p1 = pchat_ios_bubble_action(idx, "play_voice");
    PCHAT_EXPECT(p1.starts_with("playing:mxc://"));
    const std::string p2 = pchat_ios_bubble_action(idx, "play_voice");
    PCHAT_EXPECT(p2.starts_with("paused:mxc://"));

    const int latest = pchat_ios_jump_to_latest();
    PCHAT_EXPECT(latest == static_cast<int>(idx));
  }

  // 2. M301: Save Matrix session into PCV1 Vault v4 -> Auto-Restore -> Live Loopback TCP `/sync`!
  {
    std::uint16_t port = 0;
    sock_t ls = bind_loopback(port);
    PCHAT_EXPECT(ls != kBadSock && port != 0);

    bool got_sync = false;
    std::thread srv([&]() {
      sock_t c = ::accept(ls, nullptr, nullptr);
      if (c != kBadSock) {
        set_sock_timeout(c, 5000);
        char buf[4096];
        const int n = ::recv(c, buf, sizeof(buf) - 1, 0);
        if (n > 0) {
          std::string req(buf, static_cast<std::size_t>(n));
          got_sync = (req.find("GET /_matrix/client/v3/sync") != std::string::npos);
        }
        const std::string body =
            R"json({"next_batch":"s301_next","rooms":{"join":{"!m301:loop":{"timeline":{"events":[{"type":"m.room.message","event_id":"$ev301","sender":"@bob:loop","origin_server_ts":1735000001000,"content":{"msgtype":"m.text","body":"Live synced after vault restore!"}}]}}}}})json";
        const std::string resp =
            "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
            std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
        (void)::send(c, resp.data(), static_cast<int>(resp.size()), 0);
        close_sock(c);
      }
      close_sock(ls);
    });

    const auto tmp_vault = std::filesystem::temp_directory_path() / "pchat_m301_vault.pcv1";
    {
      runtime::runtime_state seed_rt;
      seed_rt.matrix.homeserver = "http://127.0.0.1:" + std::to_string(port);
      seed_rt.matrix.access_token = "tok_m301_vault";
      seed_rt.matrix.user = core::user_id{"@alice:loop"};
      seed_rt.matrix.device_id = "DEV301";
      seed_rt.matrix.connected = true;
      const auto snap = seed_rt.capture_snapshot();
      PCHAT_EXPECT(store::save_encrypted_vault_file(tmp_vault.string(), snap, "m301-key"));
    }

    PCHAT_EXPECT(pchat_ios_auto_restore_session(tmp_vault.string().c_str(), "m301-key") == 1);
    PCHAT_EXPECT(pchat_ios_trigger_live_sync_tick() == 1);
    srv.join();

    PCHAT_EXPECT(got_sync);
    const std::string pill = pchat_ios_sync_pill_label();
    PCHAT_EXPECT(pill.find("Live /sync #") != std::string::npos);

    std::error_code ec;
    std::filesystem::remove(tmp_vault, ec);
    std::filesystem::remove(tmp_vault.string() + ".tl", ec);
  }

  return pchat::test::finish("m301_m302");
}
