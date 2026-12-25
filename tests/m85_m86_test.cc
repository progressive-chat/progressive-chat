// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 85 + Milestone 86 (51st Headless C++26 CTest Suite):
//   * M85: O(1) BlurHash DC average RGB extractor (`/media blurhash`), unified JPEG/PNG
//          EXIF/GPS privacy sanitizer (`sanitize_image_metadata`, `/media strip-exif`),
//          and MSC2285 privacy read receipt modes (`/read-mode public|private|off` + live
//          HTTP loopback verification + PCV1 Vault v4 persistence)
//   * M86: Codex-style dry-run unified diff preview (`preview_apply_patch`, `/patch-preview`
//          with zero disk mutation & sandbox escape rejection), `/doctor`, autocomplete, and
//          Native C ABI (`pchat_ios_privacy_media_json`, `pchat_ios_cycle_read_mode`)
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

export module pchat.test.m85_m86;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.media;
import pchat.core.autocomplete;
import pchat.store.vault;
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

class mock_m85_http_server {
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

  ~mock_m85_http_server() { stop(); }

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
        const std::string resp_body = "{}";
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

  // 1. M85: O(1) BlurHash DC average RGB extraction
  core::media::rgba_image cyan_img;
  cyan_img.width = 4;
  cyan_img.height = 4;
  for (std::size_t i = 0; i < 16; ++i) {
    cyan_img.pixels.push_back(0x00u);
    cyan_img.pixels.push_back(0xBCu);
    cyan_img.pixels.push_back(0xD4u);
    cyan_img.pixels.push_back(0xFFu);
  }
  const auto bh = core::media::encode_blurhash(cyan_img.pixels, 4, 4, 4, 3);
  PCHAT_EXPECT(bh.has_value());
  const auto dc = core::media::decode_blurhash_average_rgb(*bh);
  PCHAT_EXPECT(dc.has_value());
  PCHAT_EXPECT(dc->r <= 10u && dc->g >= 175u && dc->g <= 200u && dc->b >= 200u && dc->b <= 225u);
  PCHAT_EXPECT(!core::media::decode_blurhash_average_rgb("invalid").has_value());

  // 2. M85: Unified JPEG EXIF/GPS privacy sanitizer
  std::vector<std::uint8_t> dirty_jpg = {
      0xFFu, 0xD8u,              // SOI
      0xFFu, 0xE1u, 0x00u, 0x12u,  // APP1 (length 18 = 2 + 16 payload bytes)
      'E',   'x',   'i',   'f',  0x00u, 0x00u, 'G', 'P', 'S', '_', 'S', 'E', 'C', 'R', 'E', 'T',
      0xFFu, 0xDAu, 0x00u, 0x02u,  // SOS
      0x11u, 0x22u,              // scan bytes
      0xFFu, 0xD9u               // EOI
  };
  const auto san = core::media::sanitize_image_metadata(dirty_jpg);
  PCHAT_EXPECT(san.format == "JPEG" && san.stripped && san.bytes_removed > 0u);
  const std::string san_str(san.data.begin(), san.data.end());
  PCHAT_EXPECT(san_str.find("GPS_SECRET") == std::string::npos);

  // 3. M85: Live HTTP loopback for /read-mode private -> off -> public & /media commands
  mock_m85_http_server srv;
  PCHAT_EXPECT(srv.start(2));

  core::chat_store store;
  const core::room_id rid{"!priv85:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.name = "Privacy Room";
    rs.unread_count = 1;
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;

    core::timeline_event ev;
    ev.id = core::event_id{"$ev85"};
    ev.room = rid;
    ev.sender = core::user_id{"@alice:progressive.chat"};
    ev.body = "Latest message";
    store.append_event(std::move(ev));
  }

  const std::filesystem::path tmp_ws =
      std::filesystem::temp_directory_path() / "pchat_m85_m86_ws";
  const std::filesystem::path tmp_vault =
      std::filesystem::temp_directory_path() / "pchat_m85_m86_vault.pcv1";
  std::error_code ec;
  std::filesystem::remove_all(tmp_ws, ec);
  std::filesystem::remove(tmp_vault, ec);
  std::filesystem::create_directories(tmp_ws / "src", ec);
  {
    std::ofstream f(tmp_ws / "src" / "demo.cc", std::ios::binary);
    f << "int answer = 41;\n";
  }

  runtime::runtime_state rt;
  rt.executor.set_workspace(tmp_ws);
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.access_token = "tok85";
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};

  runtime::live_worker worker;

  const auto m_bh = runtime::handle_slash_command("/media blurhash " + *bh, rid, store, rt, worker);
  PCHAT_EXPECT(m_bh.handled && m_bh.message.find("BlurHash DC average color: #") != std::string::npos);

  const auto m_ex_off = runtime::handle_slash_command("/media strip-exif off", rid, store, rt, worker);
  PCHAT_EXPECT(m_ex_off.handled && !rt.strip_media_exif);
  const auto m_ex_on = runtime::handle_slash_command("/media strip-exif on", rid, store, rt, worker);
  PCHAT_EXPECT(m_ex_on.handled && rt.strip_media_exif);

  // Default read_receipt_mode == "private" -> sends m.read.private
  const auto rd1 = runtime::handle_slash_command("/read", rid, store, rt, worker);
  PCHAT_EXPECT(rd1.handled);

  // Mode "off" -> sends NO HTTP request
  const auto rm_off = runtime::handle_slash_command("/read-mode off", rid, store, rt, worker);
  PCHAT_EXPECT(rm_off.handled && rt.read_receipt_mode == "off");
  const auto rd2 = runtime::handle_slash_command("/read", rid, store, rt, worker);
  PCHAT_EXPECT(rd2.handled && rd2.message.find("no network receipt sent") != std::string::npos);

  // Mode "public" -> sends m.read
  const auto rm_pub = runtime::handle_slash_command("/read-mode public", rid, store, rt, worker);
  PCHAT_EXPECT(rm_pub.handled && rt.read_receipt_mode == "public");
  const auto rd3 = runtime::handle_slash_command("/read", rid, store, rt, worker);
  PCHAT_EXPECT(rd3.handled);

  std::size_t notices = 0;
  for (int spin = 0; spin < 100 && notices < 2; ++spin) {
    for (const auto &ev : worker.drain_events()) {
      if (std::holds_alternative<runtime::ev_notice>(ev))
        ++notices;
    }
    if (notices < 2)
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  worker.stop();
  srv.stop();

  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 2u);
  PCHAT_EXPECT(reqs[0].path.find("/receipt/m.read.private/") != std::string::npos);
  PCHAT_EXPECT(reqs[1].path.find("/receipt/m.read/") != std::string::npos);

  // PCV1 Vault v4 persistence for strip_media_exif & read_receipt_mode
  const auto snap_out = rt.capture_snapshot(nullptr, &store);
  PCHAT_EXPECT(store::save_encrypted_vault_file(tmp_vault, snap_out, "m85-pass"));
  const auto snap_in = store::load_encrypted_vault_file(tmp_vault, "m85-pass");
  PCHAT_EXPECT(snap_in.has_value());
  runtime::runtime_state rt_restored;
  rt_restored.apply_snapshot(*snap_in, nullptr, &store);
  PCHAT_EXPECT(rt_restored.strip_media_exif);
  PCHAT_EXPECT(rt_restored.read_receipt_mode == "public");

  // 4. M86: Codex-style dry-run unified diff preview (/patch-preview, zero disk writes!)
  const auto pp = runtime::handle_slash_command(
      "/patch-preview src/demo.cc answer = 41|answer = 42", rid, store, rt, worker);
  PCHAT_EXPECT(pp.handled && pp.message.find("Dry-run patch valid") != std::string::npos);
  PCHAT_EXPECT(pp.message.find("-int answer = 41;") != std::string::npos);
  PCHAT_EXPECT(pp.message.find("+int answer = 42;") != std::string::npos);
  {
    std::ifstream ifs(tmp_ws / "src" / "demo.cc");
    const std::string on_disk((std::istreambuf_iterator<char>(ifs)),
                              std::istreambuf_iterator<char>());
    PCHAT_EXPECT(on_disk == "int answer = 41;\n");  // Strictly untouched!
  }
  const auto pp_esc = runtime::handle_slash_command(
      "/patch-preview ../outside.txt a|b", rid, store, rt, worker);
  PCHAT_EXPECT(pp_esc.handled && pp_esc.message.find("escapes workspace sandbox") != std::string::npos);

  // 5. M86: /doctor + autocomplete + Native C ABI
  const std::string doc = rt.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc.find("\"strip_media_exif\":true") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"read_receipt_mode\":\"public\"") != std::string::npos);

  const auto ac_rm = core::autocomplete::complete_composer_input("/read-m", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_rm.items.empty() && ac_rm.items.front().insert_text == "/read-mode");
  const auto ac_pp = core::autocomplete::complete_composer_input("/patch-p", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_pp.items.empty() && ac_pp.items.front().insert_text == "/patch-preview");

  pchat_ios_engine_init();
  const std::string pm1 = pchat_ios_privacy_media_json();
  PCHAT_EXPECT(pm1.find("\"strip_media_exif\":true") != std::string::npos);
  PCHAT_EXPECT(pm1.find("\"read_receipt_mode\":\"private\"") != std::string::npos);
  const std::string c1 = pchat_ios_cycle_read_mode();
  PCHAT_EXPECT(c1.find("'off'") != std::string::npos);
  const std::string c2 = pchat_ios_cycle_read_mode();
  PCHAT_EXPECT(c2.find("'public'") != std::string::npos);
  const std::string c3 = pchat_ios_cycle_read_mode();
  PCHAT_EXPECT(c3.find("'private'") != std::string::npos);

  std::filesystem::remove_all(tmp_ws, ec);
  std::filesystem::remove(tmp_vault, ec);
  return pchat::test::finish("m85_m86");
}
