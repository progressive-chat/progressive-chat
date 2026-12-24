// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 20 + Milestone 21 test suite:
//   * Matrix Authenticated Media (MSC3916 download/thumbnail, upload) & Spec v2
//     EncryptedFile AES-256-CTR + SHA-256 attachment encryption/tamper rejection
//   * Live localhost loopback POST /_matrix/media/v3/upload via live_worker
//   * Multi-Agent Swarm Orchestrator (pchat.agent.swarm): worker spawn with
//     monotonic anti-escalation clamp, @mention/@all wakeups, token budget cap,
//     completion/kill lifecycle, JSON export, and /swarm slash commands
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

export module pchat.test.m20_m21;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.net.http;
import pchat.proto.matrix.media;
import pchat.agent.harness;
import pchat.agent.swarm;
import pchat.runtime.worker;

namespace {

#if defined(_WIN32)
using native_sock = SOCKET;
constexpr native_sock kInvalidSock = INVALID_SOCKET;
void close_native(native_sock s) { ::closesocket(s); }
#else
using native_sock = int;
constexpr native_sock kInvalidSock = -1;
void close_native(native_sock s) { ::close(s); }
#endif

struct loopback_server {
  native_sock listen_fd = kInvalidSock;
  std::uint16_t port = 0;

  bool bind_ephemeral() {
#if defined(_WIN32)
    WSADATA wsa{};
    (void)::WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    listen_fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd == kInvalidSock)
      return false;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(listen_fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0)
      return false;
    if (::listen(listen_fd, 4) != 0)
      return false;
    sockaddr_in bound{};
#if defined(_WIN32)
    int len = sizeof(bound);
#else
    socklen_t len = sizeof(bound);
#endif
    if (::getsockname(listen_fd, reinterpret_cast<sockaddr *>(&bound), &len) != 0)
      return false;
    port = ntohs(bound.sin_port);
    return port > 0;
  }

  ~loopback_server() {
    if (listen_fd != kInvalidSock)
      close_native(listen_fd);
  }
};

}  // namespace

extern "C++" int main() {
  using namespace pchat;

  // -------------------------------------------------------------------------
  // 1. Matrix MXC parsing, MSC3916 Authenticated Media & E2EE EncryptedFile v2
  // -------------------------------------------------------------------------
  {
    const auto mxc = proto::matrix::media::parse_mxc_uri("mxc://matrix.org/AbCdEf12345");
    PCHAT_EXPECT(mxc.valid && mxc.server_name == "matrix.org" && mxc.media_id == "AbCdEf12345");
    PCHAT_EXPECT(!proto::matrix::media::parse_mxc_uri("mxc://matrix.org/../etc").valid);
    PCHAT_EXPECT(!proto::matrix::media::parse_mxc_uri("https://matrix.org/foo").valid);

    const auto dl = proto::matrix::media::build_authenticated_media_download_request(
        "https://matrix.progressive.chat", "syt_token", "mxc://matrix.org/AbCdEf12345");
    PCHAT_EXPECT(dl.has_value());
    PCHAT_EXPECT(dl->url ==
                 "https://matrix.progressive.chat/_matrix/client/v1/media/download/matrix.org/AbCdEf12345");
    const auto thumb = proto::matrix::media::build_authenticated_thumbnail_request(
        "https://matrix.progressive.chat", "syt_token", "mxc://matrix.org/AbCdEf12345", 256, 256);
    PCHAT_EXPECT(thumb.has_value() &&
                 thumb->url.find("/_matrix/client/v1/media/thumbnail/matrix.org/AbCdEf12345") !=
                     std::string::npos);

    // AES-256-CTR + SHA-256 Matrix attachment encryption, JSON roundtrip, and tamper rejection
    const std::string sample_str = "Progressive Chat E2EE image/file payload bytes 0123456789!";
    const std::span<const std::uint8_t> plain_span(
        reinterpret_cast<const std::uint8_t *>(sample_str.data()), sample_str.size());
    auto enc = proto::matrix::media::encrypt_matrix_attachment(plain_span, "image/png");
    enc.info.url = "mxc://progressive.chat/enc99";
    PCHAT_EXPECT(enc.ciphertext.size() == plain_span.size());
    PCHAT_EXPECT(!std::equal(enc.ciphertext.begin(), enc.ciphertext.end(), plain_span.begin()));

    const auto json_val = proto::matrix::media::serialize_encrypted_file_json(enc.info);
    const auto parsed_info = proto::matrix::media::parse_encrypted_file_json(json_val);
    PCHAT_EXPECT(parsed_info.has_value());
    PCHAT_EXPECT(parsed_info->url == "mxc://progressive.chat/enc99");

    const auto dec = proto::matrix::media::decrypt_matrix_attachment(enc.ciphertext, *parsed_info);
    PCHAT_EXPECT(dec.has_value() && dec->size() == plain_span.size());
    PCHAT_EXPECT(std::equal(dec->begin(), dec->end(), plain_span.begin()));

    // Flip 1 bit of ciphertext -> SHA-256 integrity check MUST reject decryption!
    auto tampered = enc.ciphertext;
    tampered[0] ^= 0x01u;
    PCHAT_EXPECT(!proto::matrix::media::decrypt_matrix_attachment(tampered, *parsed_info).has_value());
  }

  // -------------------------------------------------------------------------
  // 2. Live localhost loopback E2EE media upload through runtime::live_worker
  // -------------------------------------------------------------------------
  {
    loopback_server srv;
    PCHAT_EXPECT(srv.bind_ephemeral());
    bool saw_upload_endpoint = false;
    std::thread peer([&] {
      native_sock c = ::accept(srv.listen_fd, nullptr, nullptr);
      if (c == kInvalidSock)
        return;
      std::string req;
      char buf[2048];
      for (int k = 0; k < 8; ++k) {
        const int n = static_cast<int>(::recv(c, buf, sizeof(buf), 0));
        if (n <= 0)
          break;
        req.append(buf, static_cast<std::size_t>(n));
        const std::size_t sep = req.find("\r\n\r\n");
        if (sep != std::string::npos && req.size() >= sep + 4 + 9)
          break;
      }
      saw_upload_endpoint = (req.find("POST /_matrix/media/v3/upload") != std::string::npos);
      const std::string reply =
          "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n"
          R"({"content_uri":"mxc://loopback.local/media777"})";
      (void)::send(c, reply.data(), static_cast<int>(reply.size()), 0);
      close_native(c);
    });

    runtime::live_worker worker;
    runtime::matrix_session ms;
    ms.homeserver = "http://127.0.0.1:" + std::to_string(srv.port);
    ms.access_token = "syt_live";
    ms.connected = true;
    const crypto::byte_vec payload = {'P', 'C', 'H', 'A', 'T', '_', 'P', 'N', 'G'};
    worker.execute_sync(runtime::cmd_matrix_media_upload{
        core::room_id{"!prog:matrix"}, ms, "photo.png", "image/png", payload, true, {}});
    peer.join();

    PCHAT_EXPECT(saw_upload_endpoint);
    const auto evs = worker.drain_events();
    PCHAT_EXPECT(evs.size() == 1u);
    const auto *mu = std::get_if<runtime::ev_matrix_media_uploaded>(&evs[0]);
    PCHAT_EXPECT(mu != nullptr && mu->error.empty());
    PCHAT_EXPECT(mu->mxc_uri == "mxc://loopback.local/media777");
    PCHAT_EXPECT(mu->encrypted);
    PCHAT_EXPECT(mu->encrypted_file_json.find("\"alg\":\"A256CTR\"") != std::string::npos);
  }

  // -------------------------------------------------------------------------
  // 3. Multi-Agent Swarm Orchestrator (pchat.agent.swarm) & /swarm commands
  // -------------------------------------------------------------------------
  {
    agent::swarm::swarm_orchestrator sw("Build Matrix Media",
                                        agent::approval_policy::auto_read_ask_write, 500'000);
    // Attempt to spawn a worker asking for full_auto_sandboxed under auto_read_ask_write parent
    // -> monotonic anti-escalation MUST clamp worker to auto_read_ask_write!
    PCHAT_EXPECT(sw.spawn_worker("coder", agent::swarm::swarm_role::coder,
                                 agent::harness_profile::progressive_ultra,
                                 agent::approval_policy::full_auto_sandboxed, "claude-sonnet-4-5",
                                 "share", 100'000, "Implement AES-256-CTR", 1000));
    PCHAT_EXPECT(!sw.spawn_worker("coder", agent::swarm::swarm_role::coder,
                                  agent::harness_profile::freehand,
                                  agent::approval_policy::read_only_plan, "m", "inherit", 10'000,
                                  "duplicate", 1001));
    const auto *coder = sw.find_member("coder");
    PCHAT_EXPECT(coder != nullptr);
    PCHAT_EXPECT(coder->approvals == agent::approval_policy::auto_read_ask_write);
    PCHAT_EXPECT(coder->state == agent::swarm::worker_state::working);

    // Waiting -> @mention wakeup -> token budget pause -> complete -> kill
    PCHAT_EXPECT(sw.set_worker_waiting("coder"));
    PCHAT_EXPECT(sw.find_member("coder")->state == agent::swarm::worker_state::waiting);
    (void)sw.post_message("reviewer", "Hey @coder please add SHA-256 tamper test", 2000);
    PCHAT_EXPECT(sw.find_member("coder")->state == agent::swarm::worker_state::working);

    PCHAT_EXPECT(sw.record_token_usage("coder", 40'000));
    PCHAT_EXPECT(!sw.record_token_usage("coder", 70'000));  // Exceeds 100k per-worker cap -> blocked!
    PCHAT_EXPECT(sw.find_member("coder")->state == agent::swarm::worker_state::blocked);

    PCHAT_EXPECT(sw.complete_worker("coder", "Media module verified", 3000));
    PCHAT_EXPECT(sw.find_member("coder")->state == agent::swarm::worker_state::done);
    PCHAT_EXPECT(sw.to_json().find("\"Build Matrix Media\"") != std::string::npos);

    // Live /swarm slash command workflow
    core::chat_store chat;
    runtime::runtime_state rt;
    runtime::live_worker worker;
    const core::room_id room{"agent:pchat-core"};
    const auto s1 = runtime::handle_slash_command(
        "/swarm spawn verifier verifier Run CTest across 8 platforms", room, chat, rt, worker);
    PCHAT_EXPECT(s1.handled && rt.swarm.member_count() == 1u);
    const auto s2 =
        runtime::handle_slash_command("/swarm post coordinator @verifier go", room, chat, rt, worker);
    PCHAT_EXPECT(s2.handled && rt.swarm.board().size() >= 2u);
    const auto s3 = runtime::handle_slash_command("/swarm status", room, chat, rt, worker);
    PCHAT_EXPECT(s3.handled && s3.message.find("verifier[verifier:working]") != std::string::npos);
    const auto s4 = runtime::handle_slash_command("/swarm kill verifier", room, chat, rt, worker);
    PCHAT_EXPECT(s4.handled &&
                 rt.swarm.find_member("verifier")->state == agent::swarm::worker_state::killed);
  }

  return pchat::test::finish("pchat-m20-m21");
}
