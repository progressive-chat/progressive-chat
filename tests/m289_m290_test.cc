// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 289 + Milestone 290 (153rd Headless C++26 CTest Suite):
//   * M289: Live Encrypted Media Upload Pipeline (`upload_staged_attachment_live`:
//           AES-256-CTR + SHA-256 + REAL Loopback TCP `POST /_matrix/media/v3/upload` +
//           EncryptedFile v2 JSON + Disk LRU & Ready Media Cache Roundtrip)
//   * M290: Native Bubble Context Menu Actions (`edit` -> `edit_history`, `redact`,
//           `copy_body`, `view_source`), `pchat_ios_send_staged_files`, Space Filter C ABI,
//           and Live Typing/Receipts Strip C ABI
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

export module pchat.test.m289_m290;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.proto.matrix.media;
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
  // 1. M289: Live Encrypted Media Upload over REAL Loopback TCP (`POST /_matrix/media/v3/upload`).
  {
    std::uint16_t port = 0;
    sock_t ls = bind_loopback(port);
    PCHAT_EXPECT(ls != kBadSock && port != 0);

    std::string captured_body;
    bool got_upload_path = false;
    std::thread srv([&]() {
      sock_t c = ::accept(ls, nullptr, nullptr);
      if (c != kBadSock) {
        set_sock_timeout(c, 5000);
        std::string raw;
        char buf[4096];
        for (;;) {
          const int n = ::recv(c, buf, sizeof(buf), 0);
          if (n <= 0)
            break;
          raw.append(buf, static_cast<std::size_t>(n));
          const auto hdr_end = raw.find("\r\n\r\n");
          if (hdr_end != std::string::npos) {
            std::size_t cl = 0;
            const auto clp = raw.find("Content-Length:");
            if (clp != std::string::npos)
              cl = static_cast<std::size_t>(std::strtoull(raw.c_str() + clp + 15, nullptr, 10));
            if (raw.size() >= hdr_end + 4u + cl) {
              captured_body = raw.substr(hdr_end + 4u, cl);
              break;
            }
          }
        }
        got_upload_path = (raw.find("POST /_matrix/media/v3/upload") != std::string::npos);
        const std::string body = R"json({"content_uri":"mxc://loop/enc289"})json";
        const std::string resp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                                 std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
        (void)::send(c, resp.data(), static_cast<int>(resp.size()), 0);
        close_sock(c);
      }
      close_sock(ls);
    });

    core::chat_store chat;
    runtime::runtime_state rt;
    rt.matrix.homeserver = "http://127.0.0.1:" + std::to_string(port);
    rt.matrix.access_token = "tok_media_289";
    rt.matrix.user = core::user_id{"@alice:loop"};
    rt.matrix.connected = true;

    const auto tmp = std::filesystem::temp_directory_path() / "pchat_m289_media";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    PCHAT_EXPECT(rt.disk_media_cache.open(tmp, 4u * 1024u * 1024u));

    const std::string sample_plain = "PNG_SECRET_PIXELS_FOR_M289_E2EE_MEDIA_TEST";
    const auto up = rt.upload_staged_attachment_live(
        chat, core::room_id{"!m289:loop"}, "photo289.png", "image/png",
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(sample_plain.data()),
                                      sample_plain.size()),
        true, "Encrypted screenshot");
    srv.join();

    PCHAT_EXPECT(got_upload_path);
    PCHAT_EXPECT(up.ok && up.encrypted);
    PCHAT_EXPECT(up.mxc_url == "mxc://loop/enc289");
    PCHAT_EXPECT(captured_body.size() == sample_plain.size());
    PCHAT_EXPECT(captured_body != sample_plain);  // Wire bytes MUST be AES-256-CTR ciphertext!

    // Decrypt captured wire bytes using returned Matrix Spec v2 EncryptedFile JSON!
    const auto parsed_json = core::json::parse(up.encrypted_file_json);
    PCHAT_EXPECT(parsed_json.has_value());
    const auto enc_info = proto::matrix::media::parse_encrypted_file_json(*parsed_json);
    PCHAT_EXPECT(enc_info.has_value());
    const auto dec = proto::matrix::media::decrypt_matrix_attachment(
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(captured_body.data()),
                                      captured_body.size()),
        *enc_info);
    PCHAT_EXPECT(dec.has_value());
    PCHAT_EXPECT(std::string(dec->begin(), dec->end()) == sample_plain);

    // Disk LRU cache holds verified plaintext immediately for zero-latency native Lightbox!
    const auto cached = rt.disk_media_cache.get_cached_blob("mxc://loop/enc289");
    PCHAT_EXPECT(cached.has_value() &&
                 std::string(cached->begin(), cached->end()) == sample_plain);
    std::filesystem::remove_all(tmp, ec);
  }

  // 2. M290: Native Bubble Context Menu C ABI (Edit, Redact, Copy, View Source) +
  //          Staged File Send + Space Filter + Live Typing/Receipts Strip.
  {
    pchat_ios_engine_init();
    pchat_ios_submit_input("Original editable message");
    const std::size_t idx = pchat_ios_bubble_count() - 1u;

    PCHAT_EXPECT(std::string(pchat_ios_bubble_action(idx, "copy_body")) ==
                 "Original editable message");
    const std::string src = pchat_ios_bubble_action(idx, "view_source");
    PCHAT_EXPECT(src.find("\"event_id\"") != std::string::npos);

    PCHAT_EXPECT(std::string(pchat_ios_bubble_action(idx, "edit")).starts_with("edit:"));
    pchat_ios_submit_input("Edited native bubble text");
    const std::string b_ed = pchat_ios_bubble_json(idx);
    PCHAT_EXPECT(b_ed.find("Edited native bubble text") != std::string::npos);
    PCHAT_EXPECT(b_ed.find("\"edited\":true") != std::string::npos);

    PCHAT_EXPECT(std::string(pchat_ios_bubble_action(idx, "redact")).starts_with("redacted:"));
    const std::string b_red = pchat_ios_bubble_json(idx);
    PCHAT_EXPECT(b_red.find("\"redacted\":true") != std::string::npos);

    // Staged drag-and-drop image -> send -> real PNG base64 immediately ready for Lightbox!
    PCHAT_EXPECT(pchat_ios_drop_file("file:///tmp/demo_lightbox.png", 1024) == 1);
    const std::string sent_j = pchat_ios_send_staged_files("Demo photo");
    PCHAT_EXPECT(sent_j.find("\"sent_count\":1") != std::string::npos);
    const std::size_t m_idx = pchat_ios_bubble_count() - 1u;
    const std::string mb = pchat_ios_bubble_json(m_idx);
    const auto p_mxc = mb.find("\"media_mxc_url\":\"");
    PCHAT_EXPECT(p_mxc != std::string::npos);
    const auto e_mxc = mb.find('"', p_mxc + 17u);
    const std::string mxc = mb.substr(p_mxc + 17u, e_mxc - (p_mxc + 17u));
    const std::string png_b64 = pchat_ios_media_bytes_base64(mxc.c_str());
    PCHAT_EXPECT(png_b64.starts_with("iVBORw0KGgo"));  // Authentic PNG header in Base64!

    // Space filter & live typing/receipts strip C ABI.
    const std::size_t sp_n = pchat_ios_space_count();
    PCHAT_EXPECT(sp_n >= 1u);
    PCHAT_EXPECT(std::string(pchat_ios_space_label(0)).size() > 0u);
    pchat_ios_select_space(0);
    const std::string tbar = pchat_ios_typing_receipts_bar();
    PCHAT_EXPECT(!tbar.empty());
  }

  return pchat::test::finish("m289_m290");
}
