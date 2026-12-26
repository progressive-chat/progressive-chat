// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 245 + Milestone 246 (131st Headless C++26 CTest Suite):
//   * M245: Disk-Backed LRU Authenticated Media (`MSC3916` + 404 `/v3/` Fallback +
//           Spec v2 AES-256-CTR + Constant-Time SHA-256 Integrity & Tamper Rejection)
//           exercised over REAL Loopback TCP (`127.0.0.1:<ephemeral>`) + Disk Restart
//   * M246: Live MSC3440/MSC4180 Thread Drawer Model, Room Typing/Read-Receipt/Delivery
//           Badges & Shared C ABI (`pchat_ios_thread_drawer_json`, `pchat_ios_open_thread`,
//           `pchat_ios_e2ee_auto_status_json`)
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

export module pchat.test.m245_m246;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.net.http;
import pchat.net.transport;
import pchat.proto.matrix.media;
import pchat.wm.layout;

using namespace pchat;

namespace {

#if defined(_WIN32)
using sock_t = SOCKET;
constexpr sock_t kBadSock = INVALID_SOCKET;
inline void close_sock(sock_t s) { ::closesocket(s); }
#else
using sock_t = int;
constexpr sock_t kBadSock = -1;
inline void close_sock(sock_t s) { ::close(s); }
#endif

sock_t bind_loopback(std::uint16_t &port) {
#if defined(_WIN32)
  WSADATA wd{};
  (void)::WSAStartup(MAKEWORD(2, 2), &wd);
#endif
  sock_t ls = ::socket(AF_INET, SOCK_STREAM, 0);
  if (ls == kBadSock) return kBadSock;
  int one = 1;
  (void)::setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&one), sizeof(one));
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
  a.sin_port = 0;
  if (::bind(ls, reinterpret_cast<sockaddr *>(&a), sizeof(a)) != 0 || ::listen(ls, 8) != 0) {
    close_sock(ls);
    return kBadSock;
  }
  socklen_t len = sizeof(a);
  if (::getsockname(ls, reinterpret_cast<sockaddr *>(&a), &len) != 0) {
    close_sock(ls);
    return kBadSock;
  }
  port = ::ntohs(a.sin_port);
  return ls;
}

std::string read_http_req(sock_t c) {
  std::string raw;
  char buf[4096];
  std::size_t hdr_end = std::string::npos;
  std::size_t clen = 0;
  for (int i = 0; i < 64; ++i) {
    const auto n = ::recv(c, buf, sizeof(buf), 0);
    if (n <= 0) break;
    raw.append(buf, static_cast<std::size_t>(n));
    if (hdr_end == std::string::npos) {
      hdr_end = raw.find("\r\n\r\n");
      if (hdr_end != std::string::npos) {
        const std::string low = net::ascii_lower(std::string_view(raw).substr(0, hdr_end));
        if (const auto p = low.find("content-length:"); p != std::string::npos) {
          std::size_t q = p + 15u;
          while (q < low.size() && (low[q] == ' ' || low[q] == '\t')) ++q;
          (void)std::from_chars(low.data() + q, low.data() + low.size(), clen);
        }
      }
    }
    if (hdr_end != std::string::npos && raw.size() >= hdr_end + 4u + clen) break;
  }
  return raw;
}

void write_http(sock_t c, int status, std::string_view ctype, std::string_view body) {
  const std::string hdr = "HTTP/1.1 " + std::to_string(status) +
                          (status == 200 ? " OK" : " Not Found") + "\r\nContent-Type: " +
                          std::string(ctype) + "\r\nContent-Length: " + std::to_string(body.size()) +
                          "\r\nConnection: close\r\n\r\n";
  std::string wire = hdr;
  wire.append(body);
  std::size_t off = 0;
  while (off < wire.size()) {
    const auto n = ::send(c, wire.data() + off, static_cast<int>(wire.size() - off), 0);
    if (n <= 0) break;
    off += static_cast<std::size_t>(n);
  }
}

}  // namespace

extern "C++" int main() {
  const auto cache_dir = std::filesystem::temp_directory_path() / "pchat_m245_m246_media_cache";
  std::error_code ec;
  std::filesystem::remove_all(cache_dir, ec);

  // 1. M245: Real Loopback TCP Upload -> MSC3916 Auth Download -> 404 v3 Fallback -> AES-256-CTR Decrypt -> Disk LRU!
  const std::string secret_payload = "Pure C++26 SOTA Matrix Encrypted Photo Bytes 1234567890!";
  const auto enc = proto::matrix::media::encrypt_matrix_attachment(
      std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(secret_payload.data()),
                                    secret_payload.size()),
      "image/png");
  const std::string enc_body(reinterpret_cast<const char *>(enc.ciphertext.data()),
                             enc.ciphertext.size());

  std::uint16_t port = 0;
  sock_t ls = bind_loopback(port);
  PCHAT_EXPECT(ls != kBadSock && port > 0u);

  std::string uploaded_ct;
  std::thread srv([&]() {
    for (int i = 0; i < 4; ++i) {
      sock_t c = ::accept(ls, nullptr, nullptr);
      if (c == kBadSock) break;
      const std::string req = read_http_req(c);
      const auto sep = req.find("\r\n\r\n");
      const std::string body = (sep != std::string::npos) ? req.substr(sep + 4u) : std::string{};
      if (req.starts_with("POST /_matrix/media/v3/upload")) {
        uploaded_ct = body;
        write_http(c, 200, "application/json", R"({"content_uri":"mxc://loop.local/enc_photo_1"})");
      } else if (req.starts_with("GET /_matrix/client/v1/media/download/loop.local/enc_photo_1")) {
        if (req.find("Bearer syt_media") != std::string::npos)
          write_http(c, 200, "application/octet-stream", uploaded_ct);
        else
          write_http(c, 404, "application/json", R"({"errcode":"M_UNAUTHORIZED"})");
      } else if (req.starts_with("GET /_matrix/client/v1/media/download/loop.local/legacy_1")) {
        write_http(c, 404, "application/json", R"({"errcode":"M_UNRECOGNIZED"})");
      } else if (req.starts_with("GET /_matrix/media/v3/download/loop.local/legacy_1")) {
        write_http(c, 200, "text/plain", "Legacy v3 Media OK");
      } else {
        write_http(c, 404, "application/json", "{}");
      }
      close_sock(c);
    }
    close_sock(ls);
  });

  const std::string hs = "http://127.0.0.1:" + std::to_string(port);
  {
    proto::matrix::media::disk_authenticated_media_cache cache;
    PCHAT_EXPECT(cache.open(cache_dir, 300u));

    // Step 1A: Upload AES-256-CTR ciphertext over real TCP.
    const auto up_req = proto::matrix::media::build_media_upload_request(
        hs, "syt_media", "photo.enc", "application/octet-stream", enc.ciphertext);
    const auto up_http = net::perform_http(up_req);
    const auto mxc = proto::matrix::media::parse_media_upload_response(up_http);
    PCHAT_EXPECT(mxc.has_value() && *mxc == "mxc://loop.local/enc_photo_1");

    // Step 1B: Download via MSC3916 authenticated endpoint & verify SHA-256 + AES-256-CTR decrypt!
    const auto dl_req = proto::matrix::media::build_authenticated_media_download_request(
        hs, "syt_media", *mxc);
    PCHAT_EXPECT(dl_req.has_value());
    const auto dl_http = net::perform_http(*dl_req);
    auto info = enc.info;
    info.url = *mxc;
    const auto ing = cache.ingest_downloaded_media(*mxc, dl_http, info);
    PCHAT_EXPECT(ing.ok && ing.decrypted && ing.sha256_verified);
    const std::string recovered(reinterpret_cast<const char *>(ing.bytes.data()), ing.bytes.size());
    PCHAT_EXPECT(recovered == secret_payload);

    // Step 1C: Tampered ciphertext MUST be rejected BEFORE disk caching!
    net::http_response tampered = dl_http;
    tampered.body[0] = static_cast<char>(tampered.body[0] ^ 0xFF);
    const auto bad = cache.ingest_downloaded_media("mxc://loop.local/tampered", tampered, info);
    PCHAT_EXPECT(!bad.ok && !cache.get_cached_blob("mxc://loop.local/tampered").has_value());

    // Step 1D: MSC3916 404 -> automatic legacy `/_matrix/media/v3/download` fallback!
    const auto leg_auth = proto::matrix::media::build_authenticated_media_download_request(
        hs, "syt_media", "mxc://loop.local/legacy_1");
    const auto leg_r1 = net::perform_http(*leg_auth);
    PCHAT_EXPECT(leg_r1.status == 404);
    const auto leg_fb = proto::matrix::media::build_legacy_media_download_request(
        hs, "syt_media", "mxc://loop.local/legacy_1");
    const auto leg_r2 = net::perform_http(*leg_fb);
    const auto ing2 =
        cache.ingest_downloaded_media("mxc://loop.local/legacy_1", leg_r2, std::nullopt, "text/plain");
    PCHAT_EXPECT(ing2.ok);

    // Step 1E: Byte-quota LRU eviction when inserting a 260-byte blob into 300B quota.
    std::vector<std::uint8_t> big(260u, 0x42u);
    PCHAT_EXPECT(cache.put_verified_blob("mxc://loop.local/big_evictor", big, "application/octet-stream",
                                         false, true));
    PCHAT_EXPECT(cache.evictions_total() >= 1u && cache.total_bytes() <= 300u);
  }
  srv.join();

  // Reopen disk media cache after restart -> verify persistent disk hit!
  {
    proto::matrix::media::disk_authenticated_media_cache reopened;
    PCHAT_EXPECT(reopened.open(cache_dir, 300u));
    const auto blob = reopened.get_cached_blob("mxc://loop.local/big_evictor");
    PCHAT_EXPECT(blob.has_value() && blob->size() == 260u && reopened.disk_hits() == 1u);
  }
  std::filesystem::remove_all(cache_dir, ec);

  // 2. M246: Live Thread Drawer (MSC3440/MSC4180) + Room Typing/Receipts/Delivery Badges + C ABI.
  {
    core::chat_store st;
    core::timeline_event root_ev;
    root_ev.id = core::event_id{"$troot1"};
    root_ev.room = core::room_id{"!r:ex"};
    root_ev.sender = core::user_id{"@alice:ex"};
    root_ev.sender_display_name = "Alice";
    root_ev.body = "Start SOTA thread";
    root_ev.encrypted = true;
    st.append_event(root_ev);

    core::timeline_event rep_ev;
    rep_ev.id = core::event_id{"$trep1"};
    rep_ev.room = core::room_id{"!r:ex"};
    rep_ev.sender = core::user_id{"@bob:ex"};
    rep_ev.sender_display_name = "Bob";
    rep_ev.body = "Reply inside thread";
    rep_ev.thread_root = core::thread_id{"$troot1"};
    rep_ev.encrypted = true;
    st.append_event(rep_ev);

    wm::rich_canvas::thread_drawer_model td;
    td.open_from_store(st, "!r:ex", "$troot1", 2u, 1u);
    PCHAT_EXPECT(td.is_open() && td.reply_count() == 1u && td.unread_count() == 2u);
    td.mark_read();
    PCHAT_EXPECT(td.unread_count() == 0u && td.highlight_count() == 0u);

    wm::rich_canvas::room_live_status_model ls_mod;
    ls_mod.set_typing_users({"Alice", "Bob", "Carol"});
    PCHAT_EXPECT(ls_mod.format_typing_banner() == "Alice, Bob and 1 more are typing...");
    ls_mod.record_read_receipt("$troot1", "@bob:ex");
    PCHAT_EXPECT(ls_mod.read_by_count("$troot1") == 1u);
    PCHAT_EXPECT(wm::rich_canvas::format_delivery_badge(core::delivery_state::local_echo, true) ==
                 "[Sending...]");
    PCHAT_EXPECT(wm::rich_canvas::format_delivery_badge(core::delivery_state::failed, true) ==
                 "[!Failed]");
    PCHAT_EXPECT(wm::rich_canvas::format_delivery_badge(core::delivery_state::synced, true) ==
                 "[Sent]");

    pchat_ios_engine_init();
    const std::string tdj = pchat_ios_open_thread("!prog:matrix", "$e1");
    PCHAT_EXPECT(tdj.find("\"open\":true") != std::string::npos);
    const std::string ej = pchat_ios_e2ee_auto_status_json();
    PCHAT_EXPECT(ej.find("\"tracked_devices\":") != std::string::npos);
  }

  return pchat::test::finish("m245_m246");
}
