// SPDX-License-Identifier: AGPL-3.0-only
// M337-M338 tests: Battle-Tested 2-User Alice <-> Bob Matrix E2EE Loopback Interop:
// Olm/Megolm cross-client decrypt, GUI wire ops (react/edit/redact/typing/private receipt),
// EXIF-stripped AES-256-CTR PNG + PCM16 Voice upload -> Bob MSC3916 download & byte-exact decrypt,
// and backward /messages?dir=b history pagination.
module;
#include "tests.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

export module pchat.test.m337_m338;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.crypto.olm;
import pchat.proto.matrix;
import pchat.proto.matrix.client;
import pchat.runtime.worker;
import pchat.wm.layout;

namespace {

using namespace pchat;

#ifdef _WIN32
using sock_t = SOCKET;
constexpr sock_t kBadSock = INVALID_SOCKET;
inline void close_sock(sock_t s) { ::closesocket(s); }
#else
using sock_t = int;
constexpr sock_t kBadSock = -1;
inline void close_sock(sock_t s) { ::close(s); }
#endif

struct mock_matrix_hs {
  std::mutex mu;
  std::map<std::string, std::vector<std::uint8_t>, std::less<>> media_blobs;
  int media_seq = 1;
  int react_hits = 0;
  int edit_hits = 0;
  int redact_hits = 0;
  int typing_hits = 0;
  int private_receipt_hits = 0;
  int msc3916_dl_hits = 0;
  int messages_hits = 0;
  std::atomic<bool> stop{false};
  sock_t listen_fd = kBadSock;
  std::uint16_t port = 0;
  std::thread th;

  bool start() {
#ifdef _WIN32
    WSADATA wsa{};
    (void)::WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    listen_fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd == kBadSock)
      return false;
    int yes = 1;
    (void)::setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&yes),
                       sizeof(yes));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(listen_fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 ||
        ::listen(listen_fd, 16) != 0) {
      close_sock(listen_fd);
      listen_fd = kBadSock;
      return false;
    }
    socklen_t alen = sizeof(addr);
    if (::getsockname(listen_fd, reinterpret_cast<sockaddr *>(&addr), &alen) != 0) {
      close_sock(listen_fd);
      listen_fd = kBadSock;
      return false;
    }
    port = ntohs(addr.sin_port);
    th = std::thread([this] { serve(); });
    return true;
  }

  void shutdown() {
    stop.store(true);
    if (listen_fd != kBadSock) {
      sock_t wake = ::socket(AF_INET, SOCK_STREAM, 0);
      if (wake != kBadSock) {
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(port);
        (void)::connect(wake, reinterpret_cast<sockaddr *>(&addr), sizeof(addr));
        close_sock(wake);
      }
      close_sock(listen_fd);
      listen_fd = kBadSock;
    }
    if (th.joinable())
      th.join();
  }

  void serve() {
    while (!stop.load()) {
      sockaddr_in cli{};
      socklen_t clen = sizeof(cli);
      sock_t c = ::accept(listen_fd, reinterpret_cast<sockaddr *>(&cli), &clen);
      if (c == kBadSock)
        break;
      if (stop.load()) {
        close_sock(c);
        break;
      }
#ifdef _WIN32
      DWORD tv = 5000;
      (void)::setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&tv), sizeof(tv));
#else
      timeval tv{5, 0};
      (void)::setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif
      std::string req;
      char buf[4096];
      std::size_t hdr_end = std::string::npos;
      std::size_t content_len = 0;
      while (true) {
        const auto r = ::recv(c, buf, sizeof(buf), 0);
        if (r <= 0)
          break;
        req.append(buf, static_cast<std::size_t>(r));
        if (hdr_end == std::string::npos) {
          hdr_end = req.find("\r\n\r\n");
          if (hdr_end != std::string::npos) {
            std::string lower_hdr = req.substr(0, hdr_end);
            for (char &ch : lower_hdr) {
              if (ch >= 'A' && ch <= 'Z')
                ch = static_cast<char>(ch + ('a' - 'A'));
            }
            if (const auto cl = lower_hdr.find("content-length:"); cl != std::string::npos) {
              std::size_t p = cl + 15u;
              while (p < lower_hdr.size() && (lower_hdr[p] == ' ' || lower_hdr[p] == '\t'))
                ++p;
              std::size_t val = 0;
              while (p < lower_hdr.size() && lower_hdr[p] >= '0' && lower_hdr[p] <= '9') {
                val = val * 10u + static_cast<std::size_t>(lower_hdr[p] - '0');
                ++p;
              }
              content_len = val;
            }
          }
        }
        if (hdr_end != std::string::npos && req.size() >= hdr_end + 4u + content_len)
          break;
      }
      const std::string line = req.substr(0, req.find("\r\n"));
      const std::string body =
          (hdr_end != std::string::npos && req.size() >= hdr_end + 4u)
              ? req.substr(hdr_end + 4u, content_len)
              : std::string{};
      std::string status = "200 OK";
      std::string ctype = "application/json";
      std::string resp_body = "{}";

      if (line.find("/_matrix/media/v3/upload") != std::string::npos) {
        std::lock_guard<std::mutex> lk(mu);
        const std::string mid = "blob" + std::to_string(media_seq++);
        media_blobs[mid].assign(body.begin(), body.end());
        resp_body = "{\"content_uri\":\"mxc://mock.local/" + mid + "\"}";
      } else if (line.find("/_matrix/client/v1/media/download/mock.local/") != std::string::npos) {
        std::lock_guard<std::mutex> lk(mu);
        ++msc3916_dl_hits;
        const auto pos = line.find("/mock.local/") + 12u;
        const auto end = line.find_first_of(" ?", pos);
        const std::string mid =
            line.substr(pos, end == std::string::npos ? std::string::npos : (end - pos));
        if (auto it = media_blobs.find(mid); it != media_blobs.end()) {
          ctype = "application/octet-stream";
          resp_body.assign(reinterpret_cast<const char *>(it->second.data()), it->second.size());
        } else {
          status = "404 Not Found";
          resp_body = "{\"errcode\":\"M_NOT_FOUND\"}";
        }
      } else if (line.find("/m.reaction/") != std::string::npos) {
        ++react_hits;
        resp_body = "{\"event_id\":\"$rx1\"}";
      } else if (line.find("/m.room.message/") != std::string::npos) {
        if (body.find("m.replace") != std::string::npos)
          ++edit_hits;
        resp_body = "{\"event_id\":\"$ev1\"}";
      } else if (line.find("/redact/") != std::string::npos) {
        ++redact_hits;
        resp_body = "{\"event_id\":\"$red1\"}";
      } else if (line.find("/typing/") != std::string::npos) {
        ++typing_hits;
        resp_body = "{}";
      } else if (line.find("/receipt/m.read.private/") != std::string::npos) {
        ++private_receipt_hits;
        resp_body = "{}";
      } else if (line.find("/messages") != std::string::npos) {
        ++messages_hits;
        resp_body = R"json({"start":"t0","end":"t_older_1","chunk":[{"type":"m.room.message","event_id":"$old_bob_1","sender":"@alice:mock.local","origin_server_ts":1735200001000,"content":{"msgtype":"m.text","body":"Older paginated history message"}}]})json";
      }

      const std::string wire = "HTTP/1.1 " + status + "\r\nContent-Type: " + ctype +
                               "\r\nContent-Length: " + std::to_string(resp_body.size()) +
                               "\r\nConnection: close\r\n\r\n" + resp_body;
      std::size_t sent = 0;
      while (sent < wire.size()) {
        const auto n =
            ::send(c, wire.data() + sent, static_cast<int>(wire.size() - sent), 0);
        if (n <= 0)
          break;
        sent += static_cast<std::size_t>(n);
      }
      close_sock(c);
    }
  }
};

}  // namespace

extern "C++" int main() {
  // 1. M337: Two-User Alice <-> Bob Pure C++26 Megolm Group E2EE Roundtrip (0% Rust).
  {
    auto alice_out = crypto::olm::megolm_outbound_session::create();
    const std::string skey_b64 = alice_out.session_key_b64();
    PCHAT_EXPECT(!skey_b64.empty());
    auto bob_in = crypto::olm::megolm_inbound_session::import_session_key(skey_b64);
    PCHAT_EXPECT(bob_in.has_value());
    const std::string plain =
        R"json({"type":"m.room.message","room_id":"!e2ee:mock.local","content":{"msgtype":"m.text","body":"Hello Bob over pure C++26 Megolm!"}})json";
    const std::string ct = alice_out.encrypt_text(plain);
    PCHAT_EXPECT(!ct.empty());
    const auto dec = bob_in->decrypt(ct);
    PCHAT_EXPECT(dec.has_value());
    const std::string dec_text(reinterpret_cast<const char *>(dec->plaintext.data()),
                               dec->plaintext.size());
    PCHAT_EXPECT(dec_text == plain);
  }

  // 2. M337-M338: Live Loopback Two-User Alice <-> Bob Wire Ops, EXIF-Stripped AES-256-CTR Media
  //    & PCM16 Voice -> Bob MSC3916 Download/Decrypt + Backward /messages?dir=b Pagination!
  {
    mock_matrix_hs hs;
    PCHAT_EXPECT(hs.start());
    const std::string base = "http://127.0.0.1:" + std::to_string(hs.port);

    core::chat_store alice_store;
    runtime::runtime_state alice_rt;
    alice_rt.matrix.connected = true;
    alice_rt.matrix.homeserver = base;
    alice_rt.matrix.access_token = "tok_alice";
    alice_rt.matrix.user = core::user_id{"@alice:mock.local"};
    alice_rt.matrix.device_id = "ALICEDEV";
    alice_rt.strip_media_exif = true;
    alice_rt.read_receipt_mode = "private";

    core::chat_store bob_store;
    runtime::runtime_state bob_rt;
    bob_rt.matrix.connected = true;
    bob_rt.matrix.homeserver = base;
    bob_rt.matrix.access_token = "tok_bob";
    bob_rt.matrix.user = core::user_id{"@bob:mock.local"};
    bob_rt.matrix.device_id = "BOBDEV";

    const core::room_id rid{"!w9:mock.local"};
    const auto r1 = alice_rt.dispatch_gui_bubble_wire_op(rid.value, "$m1", "react", "+1");
    const auto r2 = alice_rt.dispatch_gui_bubble_wire_op(rid.value, "$m1", "edit", "Edited text");
    const auto r3 = alice_rt.dispatch_gui_bubble_wire_op(rid.value, "$m1", "redact", "cleanup");
    const auto r4 = alice_rt.dispatch_gui_bubble_wire_op(rid.value, "", "typing", "1");
    const auto r5 = alice_rt.dispatch_gui_bubble_wire_op(rid.value, "$m1", "receipt");
    PCHAT_EXPECT(r1.ok && r2.ok && r3.ok && r4.ok && r5.ok);
    PCHAT_EXPECT(hs.react_hits == 1 && hs.edit_hits == 1 && hs.redact_hits == 1 &&
                 hs.typing_hits == 1 && hs.private_receipt_hits == 1);

    // Alice uploads PNG with tEXt metadata -> Bob downloads over MSC3916 & decrypts byte-exact!
    static constexpr std::array<std::uint8_t, 69> kPngBase = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48,
        0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x02, 0x00, 0x00,
        0x00, 0x90, 0x77, 0x53, 0xDE, 0x00, 0x00, 0x00, 0x0C, 0x49, 0x44, 0x41, 0x54, 0x78,
        0x9C, 0x63, 0x60, 0xD8, 0x73, 0x05, 0x00, 0x02, 0x50, 0x01, 0x91, 0xDD, 0x57, 0x0E,
        0x45, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};
    const std::string meta = std::string("Comment") + '\0' + "GPS=51.50,-0.12";
    const std::uint32_t mlen = static_cast<std::uint32_t>(meta.size());
    std::vector<std::uint8_t> png_meta(kPngBase.begin(), kPngBase.begin() + 33);
    png_meta.push_back(static_cast<std::uint8_t>((mlen >> 24) & 0xFFu));
    png_meta.push_back(static_cast<std::uint8_t>((mlen >> 16) & 0xFFu));
    png_meta.push_back(static_cast<std::uint8_t>((mlen >> 8) & 0xFFu));
    png_meta.push_back(static_cast<std::uint8_t>(mlen & 0xFFu));
    png_meta.insert(png_meta.end(), {'t', 'E', 'X', 't'});
    png_meta.insert(png_meta.end(), meta.begin(), meta.end());
    png_meta.insert(png_meta.end(), {0x11u, 0x22u, 0x33u, 0x44u});
    png_meta.insert(png_meta.end(), kPngBase.begin() + 33, kPngBase.end());

    const auto up_img = alice_rt.upload_staged_attachment_live(
        alice_store, rid, "shot.png", "image/png", png_meta, true, "photo");
    PCHAT_EXPECT(up_img.ok && up_img.exif_stripped && up_img.encrypted &&
                 !up_img.encrypted_file_json.empty());

    const auto bob_img = bob_rt.fetch_and_cache_mxc_live(
        up_img.mxc_url, "shot.png", "image/png", up_img.encrypted_file_json);
    PCHAT_EXPECT(bob_img.ok && bob_img.decrypted && bob_img.bytes.size() == kPngBase.size());
    PCHAT_EXPECT(std::equal(bob_img.bytes.begin(), bob_img.bytes.end(), kPngBase.begin()));

    // Alice uploads PCM16 Voice -> Bob downloads & decrypts RIFF/WAVE over MSC3916!
    const auto up_voice = alice_rt.send_recorded_voice_wav_live(alice_store, rid, {}, 400u, true);
    PCHAT_EXPECT(up_voice.ok && !up_voice.encrypted_file_json.empty());
    const auto bob_voice = bob_rt.fetch_and_cache_mxc_live(
        up_voice.mxc_url, "voice_note.ogg", "audio/ogg", up_voice.encrypted_file_json);
    PCHAT_EXPECT(bob_voice.ok && bob_voice.decrypted && bob_voice.bytes.size() > 44u &&
                 bob_voice.bytes[0] == 'R' && bob_voice.bytes[8] == 'W');
    PCHAT_EXPECT(hs.msc3916_dl_hits == 2);

    // Bob backward history pagination (/messages?dir=b).
    const auto pag = bob_rt.paginate_room_history_live(bob_store, rid, 20);
    PCHAT_EXPECT(pag.ok && pag.events_added == 1u && hs.messages_hits == 1);
    PCHAT_EXPECT(bob_rt.room_prev_batches[rid.value] == "t_older_1");

    hs.shutdown();
  }

  return pchat::test::finish("m337_m338");
}
