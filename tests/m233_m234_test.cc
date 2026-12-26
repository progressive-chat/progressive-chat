// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 233 + Milestone 234 (125th Headless C++26 CTest Suite):
//   * M233: Real Cross-Platform Loopback TCP E2E Integration Harness (127.0.0.1:<ephemeral>)
//           verifying live `net::perform_http` Matrix `/login` -> Megolm E2EE `PUT /send` ->
//           `/sync` key import + real ciphertext decryption into `core::chat_store`
//   * M234: Live TCP Streaming OpenAI/DeepSeek SSE (`net::perform_http_stream` + `sse_parser` +
//           `agent::wire::parse_sse_data_line`) AND live TCP `net::stream_socket` IRCv3 wire E2E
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
#include "tests.h"

export module pchat.test.m233_m234;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.crypto.olm;
import pchat.net.http;
import pchat.net.proxy;
import pchat.net.transport;
import pchat.proto.matrix.client;
import pchat.proto.irc.client;
import pchat.agent.wire;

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

sock_t bind_loopback_listener(std::uint16_t &out_port) {
#if defined(_WIN32)
  WSADATA wd{};
  (void)::WSAStartup(MAKEWORD(2, 2), &wd);
#endif
  sock_t ls = ::socket(AF_INET, SOCK_STREAM, 0);
  if (ls == kBadSock)
    return kBadSock;
  int one = 1;
  (void)::setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&one),
                     sizeof(one));
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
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
  out_port = ::ntohs(addr.sin_port);
  return ls;
}

std::string read_http_request(sock_t c) {
  std::string raw;
  char buf[4096];
  std::size_t header_end = std::string::npos;
  std::size_t content_len = 0;
  for (int iter = 0; iter < 64; ++iter) {
    const auto n = ::recv(c, buf, sizeof(buf), 0);
    if (n <= 0)
      break;
    raw.append(buf, static_cast<std::size_t>(n));
    if (header_end == std::string::npos) {
      header_end = raw.find("\r\n\r\n");
      if (header_end != std::string::npos) {
        const std::string low = net::ascii_lower(std::string_view(raw).substr(0, header_end));
        if (const auto cl = low.find("content-length:"); cl != std::string::npos) {
          std::size_t p = cl + 15u;
          while (p < low.size() && (low[p] == ' ' || low[p] == '\t'))
            ++p;
          (void)std::from_chars(low.data() + p, low.data() + low.size(), content_len);
        }
      }
    }
    if (header_end != std::string::npos && raw.size() >= header_end + 4u + content_len)
      break;
  }
  return raw;
}

void write_all_sock(sock_t c, std::string_view data) {
  std::size_t off = 0;
  while (off < data.size()) {
    const auto n = ::send(c, data.data() + off, static_cast<int>(data.size() - off), 0);
    if (n <= 0)
      break;
    off += static_cast<std::size_t>(n);
  }
}

struct sse_collector_sink : net::http_stream_sink {
  net::sse_parser parser{};
  std::string thinking;
  std::string text;
  std::uint32_t in_tokens = 0;
  std::uint32_t out_tokens = 0;
  bool saw_done = false;
  int status_code = 0;

  bool on_headers(int status, const std::map<std::string, std::string, std::less<>> &) override {
    status_code = status;
    return status >= 200 && status < 300;
  }

  bool on_body_chunk(std::string_view chunk) override {
    for (const auto &ev : parser.feed(chunk)) {
      if (const auto d = agent::wire::parse_sse_data_line(ev.data)) {
        thinking += d->thinking_delta;
        text += d->text_delta;
        if (d->input_tokens > 0u) in_tokens = d->input_tokens;
        if (d->output_tokens > 0u) out_tokens = d->output_tokens;
        if (d->done) saw_done = true;
      }
    }
    return true;
  }
};

}  // namespace

extern "C++" int main() {
  // 1. M233 + M234: Real Loopback TCP HTTP/1.1 + Megolm E2EE + Live SSE Streaming Server.
  std::uint16_t http_port = 0;
  sock_t http_ls = bind_loopback_listener(http_port);
  PCHAT_EXPECT(http_ls != kBadSock && http_port > 0u);

  auto out_megolm = crypto::olm::megolm_outbound_session::create();
  const std::string megolm_key_b64 = out_megolm.session_key_b64();

  std::string captured_encrypted_content;
  bool saw_bearer_on_sync = false;
  std::thread http_srv([&]() {
    for (int req_i = 0; req_i < 4; ++req_i) {
      sock_t c = ::accept(http_ls, nullptr, nullptr);
      if (c == kBadSock)
        break;
      const std::string req = read_http_request(c);
      const auto hdr_end = req.find("\r\n\r\n");
      const std::string body =
          (hdr_end != std::string::npos) ? req.substr(hdr_end + 4u) : std::string{};
      std::string resp;

      if (req.starts_with("POST /_matrix/client/v3/login")) {
        const std::string jb =
            R"({"user_id":"@anton:loop.local","access_token":"syt_loopback_ok","device_id":"PCHAT_E2E","home_server":"loop.local"})";
        resp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
               std::to_string(jb.size()) + "\r\nConnection: close\r\n\r\n" + jb;
      } else if (req.find("/send/m.room.encrypted/") != std::string::npos) {
        captured_encrypted_content = body;
        const std::string jb = R"({"event_id":"$e2e_tcp_1"})";
        resp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
               std::to_string(jb.size()) + "\r\nConnection: close\r\n\r\n" + jb;
      } else if (req.starts_with("GET /_matrix/client/v3/sync")) {
        saw_bearer_on_sync = (req.find("Bearer syt_loopback_ok") != std::string::npos);
        const std::string jb =
            std::string(R"({"next_batch":"s_tcp_2","to_device":{"events":[{"type":"m.room_key","sender":"@anton:loop.local","content":{"algorithm":"m.megolm.v1.aes-sha2","room_id":"!tcp:loop.local","session_id":")") +
            out_megolm.session_id() + R"(","session_key":")" + megolm_key_b64 +
            R"("}}]},"rooms":{"join":{"!tcp:loop.local":{"state":{"events":[{"type":"m.room.name","state_key":"","content":{"name":"Loopback E2EE Room"}}]},"timeline":{"events":[{"event_id":"$e2e_tcp_1","type":"m.room.encrypted","sender":"@anton:loop.local","origin_server_ts":1735200000000,"content":)" +
            (captured_encrypted_content.empty() ? std::string("{}") : captured_encrypted_content) +
            R"(}]}}}}})";
        resp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
               std::to_string(jb.size()) + "\r\nConnection: close\r\n\r\n" + jb;
      } else if (req.starts_with("POST /v1/chat/completions")) {
        const std::string sse =
            "data: {\"choices\":[{\"delta\":{\"reasoning_content\":\"Checking C++26 modules...\"}}]}\n\n"
            "data: {\"choices\":[{\"delta\":{\"content\":\"Loopback \"}}]}\n\n"
            "data: {\"choices\":[{\"delta\":{\"content\":\"SSE OK!\"}}],\"usage\":{\"prompt_tokens\":42,\"completion_tokens\":9}}\n\n"
            "data: [DONE]\n\n";
        resp = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n" +
               sse;
      } else {
        resp = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
      }
      write_all_sock(c, resp);
      close_sock(c);
    }
    close_sock(http_ls);
  });

  const std::string base_url = "http://127.0.0.1:" + std::to_string(http_port);

  // Step 1A: Real TCP Matrix password login.
  const auto login_req =
      proto::matrix::build_password_login(base_url, "@anton:loop.local", "hunter2");
  const auto login_http = net::perform_http(login_req);
  const auto login_res = proto::matrix::parse_login_response(login_http);
  PCHAT_EXPECT(login_http.ok() && login_res.ok);
  PCHAT_EXPECT(login_res.user.value == "@anton:loop.local");
  PCHAT_EXPECT(login_res.access_token == "syt_loopback_ok");

  // Step 1B: Real TCP Megolm v1 encrypted message send.
  const auto send_req = proto::matrix::build_encrypted_room_message_request(
      base_url, login_res.access_token, "!tcp:loop.local", "txn_tcp_1", "sender_curve25519_key",
      login_res.device_id, out_megolm, "Hello over real TCP Megolm E2EE!");
  const auto send_http = net::perform_http(send_req);
  PCHAT_EXPECT(send_http.ok() && send_http.body.find("$e2e_tcp_1") != std::string::npos);

  // Step 1C: Real TCP Matrix /sync -> to_device Megolm room key import + live ciphertext decrypt!
  core::chat_store store;
  proto::matrix::megolm_keyring keyring;
  proto::matrix::sync_metrics metrics;
  const auto sync_req = proto::matrix::build_sync_request(base_url, login_res.access_token, "", 5000);
  const auto sync_http = net::perform_http(sync_req);
  PCHAT_EXPECT(sync_http.ok());
  const auto sync_out = proto::matrix::ingest_sync_response(
      store, core::account_id{"loop"}, login_res.user.value, sync_http.body, &metrics, &keyring);
  PCHAT_EXPECT(sync_out.ok);
  PCHAT_EXPECT(sync_out.next_batch == "s_tcp_2");
  PCHAT_EXPECT(sync_out.room_keys_imported == 1u);
  PCHAT_EXPECT(sync_out.decrypted_events == 1u);
  const auto *tl = store.timeline_of("!tcp:loop.local");
  PCHAT_EXPECT(tl != nullptr && !tl->empty() &&
               tl->back().body == "Hello over real TCP Megolm E2EE!" && tl->back().encrypted);

  // Step 2: Real TCP OpenAI/DeepSeek Live SSE Streaming (`net::perform_http_stream`).
  {
    const std::vector<agent::wire::chat_turn> turns = {{"user", "Verify TCP SSE", "", ""}};
    net::http_request sreq;
    sreq.method = "POST";
    sreq.url = base_url + "/v1/chat/completions";
    sreq.headers.push_back({"Content-Type", "application/json"});
    sreq.body = agent::wire::encode_openai_chat_request("deepseek-reasoner", turns, true);
    sse_collector_sink sink;
    const auto sresp = net::perform_http_stream(sreq, sink);
    PCHAT_EXPECT(sresp.ok() && sink.status_code == 200);
    PCHAT_EXPECT(sink.thinking == "Checking C++26 modules...");
    PCHAT_EXPECT(sink.text == "Loopback SSE OK!");
    PCHAT_EXPECT(sink.in_tokens == 42u && sink.out_tokens == 9u && sink.saw_done);
  }

  http_srv.join();
  PCHAT_EXPECT(saw_bearer_on_sync);

  // Step 3: Real raw-TCP IRCv3 wire round-trip via `net::stream_socket`.
  std::uint16_t irc_port = 0;
  sock_t irc_ls = bind_loopback_listener(irc_port);
  PCHAT_EXPECT(irc_ls != kBadSock && irc_port > 0u);
  std::string irc_rx_from_client;
  std::thread irc_srv([&]() {
    sock_t c = ::accept(irc_ls, nullptr, nullptr);
    if (c != kBadSock) {
      char ibuf[512];
      const auto n = ::recv(c, ibuf, sizeof(ibuf), 0);
      if (n > 0)
        irc_rx_from_client.assign(ibuf, static_cast<std::size_t>(n));
      write_all_sock(
          c, "@time=2026-12-26T20:00:00.000Z :alice!a@loop PRIVMSG #cpp26 :Live TCP IRCv3!\r\n");
      close_sock(c);
    }
    close_sock(irc_ls);
  });

  net::stream_socket sock;
  PCHAT_EXPECT(sock.connect("127.0.0.1", irc_port, false));
  PCHAT_EXPECT(sock.write_text("CAP LS 302\r\nNICK pchat_e2e\r\n"));
  std::string irc_line;
  std::array<std::uint8_t, 512> rbuf{};
  const auto rn = sock.read_some(rbuf);
  PCHAT_EXPECT(rn > 0);
  irc_line.assign(reinterpret_cast<const char *>(rbuf.data()), static_cast<std::size_t>(rn));
  sock.close();
  irc_srv.join();

  PCHAT_EXPECT(irc_rx_from_client.find("CAP LS 302") != std::string::npos);
  proto::irc::ircv3_session irc_sess(proto::irc::irc_config{});
  (void)irc_sess.on_line(irc_line, store);
  const auto *irc_tl = store.timeline_of("irc:irc.libera.chat/#cpp26");
  PCHAT_EXPECT(irc_tl != nullptr && !irc_tl->empty() &&
               irc_tl->back().body == "Live TCP IRCv3!");

  return pchat::test::finish("m233_m234");
}
