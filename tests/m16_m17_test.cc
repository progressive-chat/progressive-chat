// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 16 + Milestone 17 test suite:
//   * Pure C++26 SSH v2 framing (RFC 4253), curve25519-sha256 KEXINIT & RFC 8731
//     exchange hash, RFC 4254 channel/pty/exec/sftp requests, SFTP v3 binary codec
//   * Live localhost TCP SSH v2 banner + KEXINIT probe via live_worker (cmd_ssh_probe)
//   * Code-Server /healthz & WebSocket upgrade + AgyRemote tool RPC
//   * Autonomous 2-round OpenAI SSE tool-calling loop executing real sandboxed
//     read_file through live_worker::execute_sync(cmd_agent_prompt)
//   * Icecast/ICY byte-accurate demuxer, MP3/AAC-ADTS/OggS frame parsers,
//     streaming WAV PCM16 -> 48kHz stereo resampler, and live HTTP Icecast probe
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

export module pchat.test.m16_m17;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.crypto.curve25519;
import pchat.net.http;
import pchat.net.proxy;
import pchat.agent.harness;
import pchat.agent.wire;
import pchat.agent.client;
import pchat.agent.remote;
import pchat.applets.radio;
import pchat.applets.radio.stream;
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

std::vector<std::uint8_t> make_test_wav_pcm16_44k(std::size_t frames) {
  const std::uint32_t data_bytes = static_cast<std::uint32_t>(frames * 4u);
  const std::uint32_t riff_size = 36u + data_bytes;
  std::vector<std::uint8_t> out;
  out.reserve(44u + data_bytes);
  auto put4 = [&](const char *tag) {
    for (int i = 0; i < 4; ++i)
      out.push_back(static_cast<std::uint8_t>(tag[i]));
  };
  auto le16 = [&](std::uint16_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
  };
  auto le32 = [&](std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFFu));
  };
  put4("RIFF");
  le32(riff_size);
  put4("WAVE");
  put4("fmt ");
  le32(16u);
  le16(1u);      // PCM
  le16(2u);      // stereo
  le32(44100u);  // sample rate
  le32(44100u * 4u);
  le16(4u);
  le16(16u);
  put4("data");
  le32(data_bytes);
  for (std::size_t i = 0; i < frames; ++i) {
    const std::int16_t s = static_cast<std::int16_t>(
        12000.0 * std::sin(2.0 * 3.14159265 * 440.0 * static_cast<double>(i) / 44100.0));
    le16(static_cast<std::uint16_t>(s));
    le16(static_cast<std::uint16_t>(s));
  }
  return out;
}

}  // namespace

extern "C++" int main() {
  using namespace pchat;

  // -------------------------------------------------------------------------
  // 1. SSH v2 binary framing, KEXINIT, RFC 8731 hash, Channel/PTY/SFTP v3 codec
  // -------------------------------------------------------------------------
  {
    const auto banner = agent::remote::parse_ssh_banner("SSH-2.0-OpenSSH_9.9p1\r\n");
    PCHAT_EXPECT(banner.has_value() && *banner == "SSH-2.0-OpenSSH_9.9p1");

    const auto kex_payload = agent::remote::build_kexinit_payload();
    const auto packet = agent::remote::encode_ssh_packet(kex_payload);
    const auto decoded = agent::remote::decode_ssh_packet(packet);
    PCHAT_EXPECT(decoded.has_value());
    PCHAT_EXPECT(decoded->second == packet.size());
    const auto parsed_kex = agent::remote::parse_kexinit_payload(decoded->first);
    PCHAT_EXPECT(parsed_kex.has_value());
    PCHAT_EXPECT(parsed_kex->supports_curve25519);
    PCHAT_EXPECT(parsed_kex->supports_ed25519);

    const auto c_kp = crypto::generate_x25519_keypair();
    const auto s_kp = crypto::generate_x25519_keypair();
    const auto shared = crypto::x25519_ecdh(c_kp.secret, s_kp.public_key);
    PCHAT_EXPECT(shared.has_value());
    const std::vector<std::uint8_t> host_blob = {0x00, 0x00, 0x00, 0x0B, 's', 's', 'h'};
    const auto h1 = agent::remote::compute_curve25519_exchange_hash(
        "SSH-2.0-ProgressiveChat_0.1", "SSH-2.0-OpenSSH_9.9", kex_payload, kex_payload, host_blob,
        c_kp.public_key, s_kp.public_key, *shared);
    const auto h2 = agent::remote::compute_curve25519_exchange_hash(
        "SSH-2.0-ProgressiveChat_0.1", "SSH-2.0-OpenSSH_9.9", kex_payload, kex_payload, host_blob,
        c_kp.public_key, s_kp.public_key, *shared);
    PCHAT_EXPECT(h1 == h2);

    const auto ch_open = agent::remote::build_channel_open_session(0);
    PCHAT_EXPECT(!ch_open.empty() && ch_open[0] == agent::remote::kSshMsgChannelOpen);
    const auto pty = agent::remote::build_pty_req(0, "xterm-256color", 120, 40);
    PCHAT_EXPECT(!pty.empty() && pty[0] == agent::remote::kSshMsgChannelRequest);
    const auto ex = agent::remote::build_exec_request(0, "uname -a");
    PCHAT_EXPECT(!ex.empty());
    const auto sub = agent::remote::build_subsystem_request(0, "sftp");
    PCHAT_EXPECT(!sub.empty());

    // SFTP v3 binary packet encode/decode roundtrip
    const auto sftp_init = agent::remote::encode_sftp_init(3);
    const auto dec_init = agent::remote::decode_sftp_packet(sftp_init);
    PCHAT_EXPECT(dec_init.has_value());
    PCHAT_EXPECT(dec_init->first.type == agent::remote::sftp_type::init);
    PCHAT_EXPECT(dec_init->first.id_or_version == 3u);

    const auto sftp_dir = agent::remote::encode_sftp_opendir(77, "/workspace");
    const auto dec_dir = agent::remote::decode_sftp_packet(sftp_dir);
    PCHAT_EXPECT(dec_dir.has_value());
    PCHAT_EXPECT(dec_dir->first.type == agent::remote::sftp_type::opendir);
    PCHAT_EXPECT(dec_dir->first.id_or_version == 77u);

    const std::array<std::uint8_t, 4> payload = {'t', 'e', 's', 't'};
    const auto sftp_wr = agent::remote::encode_sftp_write(88, "h1", 0, payload);
    const auto dec_wr = agent::remote::decode_sftp_packet(sftp_wr);
    PCHAT_EXPECT(dec_wr.has_value() && dec_wr->first.type == agent::remote::sftp_type::write);
  }

  // -------------------------------------------------------------------------
  // 2. Live localhost loopback SSH v2 handshake probe via live_worker
  // -------------------------------------------------------------------------
  {
    loopback_server srv;
    PCHAT_EXPECT(srv.bind_ephemeral());
    std::thread peer([&] {
      native_sock c = ::accept(srv.listen_fd, nullptr, nullptr);
      if (c == kInvalidSock)
        return;
      char buf[512];
      (void)::recv(c, buf, sizeof(buf), 0);
      const std::string banner = "SSH-2.0-OpenSSH_9.9_Loopback\r\n";
      const auto kex_pkt = agent::remote::encode_ssh_packet(agent::remote::build_kexinit_payload());
      (void)::send(c, banner.data(), static_cast<int>(banner.size()), 0);
      (void)::send(c, reinterpret_cast<const char *>(kex_pkt.data()),
                   static_cast<int>(kex_pkt.size()), 0);
      // Drain remaining client bytes before close so BSD/macOS TCP does not emit RST.
      char drain[256];
      while (::recv(c, drain, sizeof(drain), 0) > 0) {
      }
      close_native(c);
    });

    runtime::live_worker worker;
    agent::remote::ssh_config cfg;
    cfg.host = "127.0.0.1";
    cfg.port = srv.port;
    worker.execute_sync(runtime::cmd_ssh_probe{core::room_id{"!prog:matrix"}, cfg, {}});
    peer.join();

    const auto evs = worker.drain_events();
    PCHAT_EXPECT(evs.size() == 1u);
    const auto *sp = std::get_if<runtime::ev_ssh_probed>(&evs[0]);
    PCHAT_EXPECT(sp != nullptr);
    PCHAT_EXPECT(sp->result.ok);
    PCHAT_EXPECT(sp->result.server_banner == "SSH-2.0-OpenSSH_9.9_Loopback");
    PCHAT_EXPECT(sp->result.server_kex.supports_curve25519);
    PCHAT_EXPECT(sp->result.server_kex.supports_ed25519);
  }

  // -------------------------------------------------------------------------
  // 3. Code-Server /healthz live loopback probe + WS upgrade + AgyRemote RPC
  // -------------------------------------------------------------------------
  {
    const auto ws_up = agent::remote::build_code_server_ws_upgrade(
        {"http://127.0.0.1:8080", "tok123", "/srv/app"}, "dGhlIHNhbXBsZSBub25jZQ==");
    PCHAT_EXPECT(ws_up.find("Upgrade: websocket") != std::string::npos);
    PCHAT_EXPECT(ws_up.find("code-server-session=tok123") != std::string::npos);

    const auto agy_tool = agent::remote::build_agyremote_tool_rpc(
        "http://127.0.0.1:24190", "csrf_secret", "read_file", R"({"path":"CMakeLists.txt"})");
    PCHAT_EXPECT(agy_tool.url.find("WorkspaceService/ExecuteTool") != std::string::npos);

    loopback_server srv;
    PCHAT_EXPECT(srv.bind_ephemeral());
    std::thread peer([&] {
      native_sock c = ::accept(srv.listen_fd, nullptr, nullptr);
      if (c == kInvalidSock)
        return;
      char buf[1024];
      (void)::recv(c, buf, sizeof(buf), 0);
      const std::string reply =
          "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n"
          R"({"status":"alive","lastHeartbeat":1735000000})";
      (void)::send(c, reply.data(), static_cast<int>(reply.size()), 0);
      close_native(c);
    });

    runtime::live_worker worker;
    agent::remote::code_server_config cfg;
    cfg.base_url = "http://127.0.0.1:" + std::to_string(srv.port);
    worker.execute_sync(runtime::cmd_codeserver_probe{core::room_id{"agent:pchat-core"}, cfg, {}});
    peer.join();

    const auto evs = worker.drain_events();
    PCHAT_EXPECT(evs.size() == 1u);
    const auto *cp = std::get_if<runtime::ev_codeserver_probed>(&evs[0]);
    PCHAT_EXPECT(cp != nullptr && cp->health.ok && cp->health.status_label == "alive");
  }

  // -------------------------------------------------------------------------
  // 4. Autonomous 2-round LLM tool-calling loop over live localhost OpenAI SSE
  // -------------------------------------------------------------------------
  {
    const std::filesystem::path sandbox =
        std::filesystem::temp_directory_path() / "pchat_m16_toolloop_sandbox";
    std::error_code ec;
    std::filesystem::remove_all(sandbox, ec);
    std::filesystem::create_directories(sandbox, ec);
    {
      std::ofstream f(sandbox / "secret_note.txt", std::ios::binary);
      f << "MAGIC_TOKEN_4242\n";
    }

    // Verify tool schema encoding & Anthropic stream_accumulator tool assembly
    const auto defs = agent::wire::default_sandbox_tool_definitions();
    PCHAT_EXPECT(defs.size() >= 5u);
    agent::client::stream_accumulator anth_acc;
    anth_acc.feed_bytes(
        "data: {\"type\":\"content_block_start\",\"content_block\":{\"type\":\"tool_use\","
        "\"id\":\"toolu_1\",\"name\":\"read_file\"}}\n\n"
        "data: {\"type\":\"content_block_delta\",\"delta\":{\"type\":\"input_json_delta\","
        "\"partial_json\":\"{\\\"path\\\":\\\"secret_note.txt\\\"}\"}}\n\n"
        "data: {\"type\":\"message_stop\"}\n\n");
    PCHAT_EXPECT(anth_acc.tool_calls().size() == 1u);
    PCHAT_EXPECT(anth_acc.tool_calls()[0].name == "read_file");
    PCHAT_EXPECT(anth_acc.tool_calls()[0].arguments_json.find("secret_note.txt") != std::string::npos);

    loopback_server srv;
    PCHAT_EXPECT(srv.bind_ephemeral());
    bool saw_tool_output_in_round2 = false;
    std::thread peer([&] {
      // Round 1: return SSE tool_call requesting read_file("secret_note.txt")
      {
        native_sock c = ::accept(srv.listen_fd, nullptr, nullptr);
        if (c != kInvalidSock) {
          char buf[4096];
          (void)::recv(c, buf, sizeof(buf), 0);
          const std::string r1 =
              "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n"
              "data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"id\":\"call_1\","
              "\"function\":{\"name\":\"read_file\",\"arguments\":\"{\\\"path\\\":\\\"secret_note.txt\\\"}\"}}]}}]}\n\n"
              "data: [DONE]\n\n";
          (void)::send(c, r1.data(), static_cast<int>(r1.size()), 0);
          close_native(c);
        }
      }
      // Round 2: inspect incoming tool turn containing MAGIC_TOKEN_4242 and reply
      {
        native_sock c = ::accept(srv.listen_fd, nullptr, nullptr);
        if (c != kInvalidSock) {
          std::string req_body;
          char buf[4096];
          for (int k = 0; k < 16; ++k) {
            const int n = static_cast<int>(::recv(c, buf, sizeof(buf), 0));
            if (n <= 0)
              break;
            req_body.append(buf, static_cast<std::size_t>(n));
            if (req_body.find("MAGIC_TOKEN_4242") != std::string::npos)
              break;
          }
          saw_tool_output_in_round2 = (req_body.find("MAGIC_TOKEN_4242") != std::string::npos);
          const std::string r2 =
              "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n"
              "data: {\"choices\":[{\"delta\":{\"content\":\"Found MAGIC_TOKEN_4242\"}}]}\n\n"
              "data: [DONE]\n\n";
          (void)::send(c, r2.data(), static_cast<int>(r2.size()), 0);
          close_native(c);
        }
      }
    });

    runtime::live_worker worker;
    runtime::ai_provider_config prov;
    prov.kind = runtime::ai_provider_kind::openai;
    prov.base_url = "http://127.0.0.1:" + std::to_string(srv.port);
    prov.secret = "sk-test";
    prov.model_id = "gpt-5";
    agent::agent_session_config hcfg;
    hcfg.approvals = agent::approval_policy::auto_read_ask_write;

    worker.execute_sync(runtime::cmd_agent_prompt{
        core::room_id{"agent:pchat-core"},
        "$agent-1",
        prov,
        hcfg,
        {{"user", "Read secret_note.txt", {}, {}}},
        {},
        sandbox,
        true,
        false});
    peer.join();

    PCHAT_EXPECT(saw_tool_output_in_round2);
    const auto evs = worker.drain_events();
    bool got_tool_ev = false;
    std::string streamed_text;
    for (const auto &ev : evs) {
      if (const auto *te = std::get_if<runtime::ev_agent_tool_event>(&ev)) {
        if (te->tool_name == "read_file" && te->ok &&
            te->output.find("MAGIC_TOKEN_4242") != std::string::npos)
          got_tool_ev = true;
      } else if (const auto *d = std::get_if<runtime::ev_agent_delta>(&ev)) {
        streamed_text += d->text_delta;
      }
    }
    PCHAT_EXPECT(got_tool_ev);
    PCHAT_EXPECT(streamed_text.find("Found MAGIC_TOKEN_4242") != std::string::npos);
    std::filesystem::remove_all(sandbox, ec);
  }

  // -------------------------------------------------------------------------
  // 5. Icecast/ICY demuxer, MP3/AAC/Ogg parsers, WAV 48kHz resampler + live probe
  // -------------------------------------------------------------------------
  {
    // MP3 MPEG-1 Layer III 128kbps 44.1kHz stereo frame header: FF FB 90 00
    const std::array<std::uint8_t, 4> mp3_hdr = {0xFFu, 0xFBu, 0x90u, 0x00u};
    const auto mp3 = applets::radio::stream::parse_mpeg_audio_header(mp3_hdr);
    PCHAT_EXPECT(mp3.valid && mp3.layer == 3 && mp3.bitrate_kbps == 128u &&
                 mp3.sample_rate_hz == 44100u && mp3.channels == 2u && mp3.frame_bytes == 417u);

    // AAC-LC ADTS 48kHz stereo frame header (frame_len = 256)
    const std::array<std::uint8_t, 7> adts_hdr = {0xFFu, 0xF1u, 0x4Cu, 0x80u, 0x20u, 0x00u, 0xFCu};
    const auto adts = applets::radio::stream::parse_adts_header(adts_hdr);
    PCHAT_EXPECT(adts.valid && adts.sample_rate_hz == 48000u && adts.channels == 2u &&
                 adts.frame_bytes == 256u);

    // OggS page header
    std::array<std::uint8_t, 28> ogg_hdr{};
    ogg_hdr[0] = 'O';
    ogg_hdr[1] = 'g';
    ogg_hdr[2] = 'g';
    ogg_hdr[3] = 'S';
    ogg_hdr[26] = 1u;
    ogg_hdr[27] = 10u;
    const auto ogg = applets::radio::stream::parse_ogg_page(ogg_hdr);
    PCHAT_EXPECT(ogg.valid && ogg.page_bytes == 38u);

    // Byte-by-byte Icecast ICY demuxer test (metaint = 8)
    applets::radio::stream::icy_stream_demuxer demux(8);
    const std::string meta = "StreamTitle='Daft Punk - Voyager';";
    std::string padded_meta = meta;
    while (padded_meta.size() % 16u != 0u)
      padded_meta.push_back('\0');
    std::vector<std::uint8_t> wire = {1, 2, 3, 4, 5, 6, 7, 8};
    wire.push_back(static_cast<std::uint8_t>(padded_meta.size() / 16u));
    for (char ch : padded_meta)
      wire.push_back(static_cast<std::uint8_t>(ch));
    wire.insert(wire.end(), {9, 10, 11, 12});

    std::vector<std::uint8_t> collected_audio;
    std::string collected_title;
    for (std::uint8_t byte : wire) {
      auto res = demux.feed(std::span<const std::uint8_t>(&byte, 1));
      collected_audio.insert(collected_audio.end(), res.audio_bytes.begin(), res.audio_bytes.end());
      for (const auto &m : res.metadata_updates)
        collected_title = m.raw_stream_title;
    }
    PCHAT_EXPECT(collected_audio.size() == 12u);
    PCHAT_EXPECT(collected_title == "Daft Punk - Voyager");

    // WAV PCM16 44.1kHz -> 48kHz stereo resampler + live Icecast HTTP probe
    const auto wav = make_test_wav_pcm16_44k(441);
    applets::radio::stream::wav_pcm_decoder dec;
    const auto pcm48 = dec.decode_to_stereo_48k(wav);
    PCHAT_EXPECT(dec.ready() && pcm48.size() >= 900u);  // ~480 stereo frames = 960 floats

    loopback_server srv;
    PCHAT_EXPECT(srv.bind_ephemeral());
    std::thread peer([&] {
      native_sock c = ::accept(srv.listen_fd, nullptr, nullptr);
      if (c == kInvalidSock)
        return;
      char buf[1024];
      (void)::recv(c, buf, sizeof(buf), 0);
      const std::size_t metaint = wav.size();
      std::string icy = "StreamTitle='SomaFM - Live Test';";
      while (icy.size() % 16u != 0u)
        icy.push_back('\0');
      std::string resp =
          "HTTP/1.1 200 OK\r\nContent-Type: audio/wav\r\nicy-name: TestRadio\r\n"
          "icy-metaint: " +
          std::to_string(metaint) + "\r\nConnection: close\r\n\r\n";
      (void)::send(c, resp.data(), static_cast<int>(resp.size()), 0);
      (void)::send(c, reinterpret_cast<const char *>(wav.data()), static_cast<int>(wav.size()), 0);
      const std::uint8_t mlen = static_cast<std::uint8_t>(icy.size() / 16u);
      (void)::send(c, reinterpret_cast<const char *>(&mlen), 1, 0);
      (void)::send(c, icy.data(), static_cast<int>(icy.size()), 0);
      close_native(c);
    });

    runtime::live_worker worker;
    worker.execute_sync(runtime::cmd_radio_stream_probe{
        core::room_id{"!prog:matrix"},
        "http://127.0.0.1:" + std::to_string(srv.port) + "/stream.wav",
        {}});
    peer.join();

    const auto evs = worker.drain_events();
    PCHAT_EXPECT(evs.size() == 1u);
    const auto *rp = std::get_if<runtime::ev_radio_stream_probed>(&evs[0]);
    PCHAT_EXPECT(rp != nullptr && rp->probe.ok);
    PCHAT_EXPECT(rp->probe.codec == "WAV/PCM");
    PCHAT_EXPECT(rp->probe.stream_title == "SomaFM - Live Test");
    PCHAT_EXPECT(!rp->probe.decoded_pcm_48k.empty());
  }

  // -------------------------------------------------------------------------
  // 6. Slash commands (/backend, /ssh, /codeserver, /radio stream)
  // -------------------------------------------------------------------------
  {
    core::chat_store chat;
    runtime::runtime_state rt;
    runtime::live_worker worker;
    const core::room_id room{"!prog:matrix"};

    const auto b_ssh = runtime::handle_slash_command("/backend ssh", room, chat, rt, worker);
    PCHAT_EXPECT(b_ssh.handled && rt.agent_cfg.backend == agent::execution_backend::ssh_pty);
    const auto b_cs = runtime::handle_slash_command("/backend codeserver", room, chat, rt, worker);
    PCHAT_EXPECT(b_cs.handled && rt.agent_cfg.backend == agent::execution_backend::code_server);
  }

  return pchat::test::finish("pchat-m16-m17");
}
