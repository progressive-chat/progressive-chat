// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 24 + Milestone 25 test suite:
//   * Live full-stack encrypted SSH v2 loopback server & ssh_client_session:
//     curve25519-sha256 KEX, RFC 8709 ssh-ed25519 hostkey verification, TOFU
//     & MITM hostkey mismatch rejection, chacha20-poly1305@openssh.com AEAD,
//     RFC 4252 Ed25519 publickey userauth, encrypted exec & SFTP v3 READ
//   * Live autonomous OpenAI SSE agent loop invoking a real external MCP stdio
//     subprocess tool (mcp__calc__add) under Cordis governance + HITL boundary
//   * MatrixRTC SFrame E2EE authenticated media frame encryption/tamper/ratchet,
//     WebRTC Unified Plan SDP/ICE codec, m.call.member PUT, and LiveKit WS URL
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

export module pchat.test.m24_m25;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.crypto.curve25519;
import pchat.net.http;
import pchat.proto.matrix.rtc;
import pchat.agent.harness;
import pchat.agent.wire;
import pchat.agent.protocols;
import pchat.agent.remote;
import pchat.agent.stdio_bridge;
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

std::pair<native_sock, std::uint16_t> bind_loopback() {
  native_sock ls = ::socket(AF_INET, SOCK_STREAM, 0);
  if (ls == kInvalidSock)
    return {kInvalidSock, 0};
  int yes = 1;
  ::setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&yes), sizeof(yes));
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = 0;
  if (::bind(ls, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 || ::listen(ls, 4) != 0) {
    close_native(ls);
    return {kInvalidSock, 0};
  }
  sockaddr_in bound{};
  socklen_t len = sizeof(bound);
  ::getsockname(ls, reinterpret_cast<sockaddr *>(&bound), &len);
  return {ls, ntohs(bound.sin_port)};
}

bool m24_send_all_raw(native_sock s, std::span<const std::uint8_t> data) {
  std::size_t off = 0;
  while (off < data.size()) {
    const int n = static_cast<int>(
        ::send(s, reinterpret_cast<const char *>(data.data() + off),
               static_cast<int>(data.size() - off), 0));
    if (n <= 0)
      return false;
    off += static_cast<std::size_t>(n);
  }
  return true;
}

bool send_all_str(native_sock s, std::string_view text) {
  return m24_send_all_raw(s, std::span<const std::uint8_t>(
                                 reinterpret_cast<const std::uint8_t *>(text.data()), text.size()));
}

// Read full HTTP request (headers + Content-Length body) cleanly on Linux, macOS, and WinHTTP.
std::string read_http_request_full(native_sock c) {
  std::string req;
  char buf[2048];
  std::size_t header_end = std::string::npos;
  std::size_t content_len = 0;
  for (int i = 0; i < 64; ++i) {
    const int n = static_cast<int>(::recv(c, buf, sizeof(buf), 0));
    if (n <= 0)
      break;
    req.append(buf, static_cast<std::size_t>(n));
    if (header_end == std::string::npos) {
      header_end = req.find("\r\n\r\n");
      if (header_end != std::string::npos) {
        std::string lower = req.substr(0, header_end);
        for (char &ch : lower)
          if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch - 'A' + 'a');
        if (const std::size_t cl = lower.find("content-length:"); cl != std::string::npos) {
          std::size_t p = cl + 15;
          while (p < lower.size() && lower[p] == ' ')
            ++p;
          std::size_t e = p;
          while (e < lower.size() && lower[e] >= '0' && lower[e] <= '9')
            ++e;
          (void)std::from_chars(lower.data() + p, lower.data() + e, content_len);
        }
      }
    }
    if (header_end != std::string::npos && req.size() >= header_end + 4 + content_len)
      break;
  }
  return req;
}

void run_mock_ssh_connection(native_sock c, const crypto::ed25519_keypair &host_kp,
                             const crypto::key32 &expected_client_pub, int channels_to_serve) {
  namespace rem = pchat::agent::remote;
  rem::ssh_transport_session tx;
  std::vector<std::uint8_t> rx;

  auto read_pkt = [&]() -> std::optional<std::vector<std::uint8_t>> {
    std::uint8_t buf[4096];
    for (int i = 0; i < 64; ++i) {
      if (auto p = tx.open_packet(rx)) {
        rx.erase(rx.begin(), rx.begin() + static_cast<std::ptrdiff_t>(p->second));
        return std::move(p->first);
      }
      const int n = static_cast<int>(::recv(c, reinterpret_cast<char *>(buf), sizeof(buf), 0));
      if (n <= 0)
        return std::nullopt;
      rx.insert(rx.end(), buf, buf + n);
    }
    return std::nullopt;
  };

  auto send_pkt = [&](std::span<const std::uint8_t> payload) {
    const auto w = tx.seal_packet(payload);
    return m24_send_all_raw(c, w);
  };

  // 1. Exchange banners.
  const std::string srv_banner = "SSH-2.0-OpenSSH_9.9_Mock";
  if (!send_all_str(c, srv_banner + "\r\n"))
    return;
  std::string cli_banner;
  {
    std::uint8_t buf[512];
    for (int i = 0; i < 16; ++i) {
      const std::string_view sv(reinterpret_cast<const char *>(rx.data()), rx.size());
      const std::size_t nl = sv.find('\n');
      if (nl != std::string_view::npos) {
        if (auto b = rem::parse_ssh_banner(sv.substr(0, nl + 1)))
          cli_banner = *b;
        rx.erase(rx.begin(), rx.begin() + static_cast<std::ptrdiff_t>(nl + 1));
        break;
      }
      const int n = static_cast<int>(::recv(c, reinterpret_cast<char *>(buf), sizeof(buf), 0));
      if (n <= 0)
        return;
      rx.insert(rx.end(), buf, buf + n);
    }
  }
  if (cli_banner.empty())
    return;

  // 2. KEXINIT + curve25519-sha256 + Ed25519 host signature.
  const auto srv_kex = rem::build_kexinit_payload();
  if (!send_pkt(srv_kex))
    return;
  const auto cli_kex = read_pkt();
  if (!cli_kex)
    return;
  const auto ecdh_init = read_pkt();
  if (!ecdh_init || ecdh_init->empty() || (*ecdh_init)[0] != rem::kSshMsgKexEcdhInit)
    return;
  rem::ssh_reader er(*ecdh_init);
  (void)er.get_byte();
  const auto cpub_vec = er.get_bytes();
  if (cpub_vec.size() != 32u)
    return;
  crypto::key32 cli_eph_pub{};
  std::copy_n(cpub_vec.data(), 32, cli_eph_pub.data());

  const auto srv_eph = crypto::generate_x25519_keypair();
  const auto shared = crypto::x25519_ecdh(srv_eph.secret, cli_eph_pub);
  if (!shared)
    return;
  const auto host_pub_blob = rem::encode_ssh_ed25519_pubkey(host_kp.public_key);
  const auto H = rem::compute_curve25519_exchange_hash(
      cli_banner, srv_banner, *cli_kex, srv_kex, host_pub_blob, cli_eph_pub, srv_eph.public_key,
      *shared);
  const auto host_sig = rem::sign_ssh_ed25519_exchange_hash(host_kp, H);
  if (!send_pkt(rem::build_kex_ecdh_reply(host_pub_blob, srv_eph.public_key, host_sig)))
    return;

  // 3. NEWKEYS -> activate chacha20-poly1305@openssh.com AEAD.
  const auto cli_nk = read_pkt();
  if (!cli_nk || cli_nk->empty() || (*cli_nk)[0] != rem::kSshMsgNewKeys)
    return;
  if (!send_pkt(rem::build_newkeys()))
    return;
  const auto keys = rem::derive_ssh_session_keys(*shared, H, H);
  tx.activate_chacha20_poly1305(keys.c2s_enc_key, keys.s2c_enc_key, false);

  // 4. Encrypted service request + Ed25519 publickey userauth.
  const auto svc = read_pkt();
  if (!svc || svc->empty() || (*svc)[0] != rem::kSshMsgServiceRequest)
    return;
  if (!send_pkt(rem::build_service_accept("ssh-userauth")))
    return;

  const auto auth = read_pkt();
  if (!auth)
    return;
  const auto user = rem::verify_userauth_publickey_ed25519(H, *auth, expected_client_pub);
  if (!user) {
    std::vector<std::uint8_t> fail = {rem::kSshMsgUserauthFailure};
    (void)send_pkt(fail);
    return;
  }
  std::vector<std::uint8_t> ok_pkt = {rem::kSshMsgUserauthSuccess};
  if (!send_pkt(ok_pkt))
    return;

  // 5. Serve encrypted exec / sftp channels.
  for (int ch_i = 0; ch_i < channels_to_serve; ++ch_i) {
    const auto open_pkt = read_pkt();
    if (!open_pkt || open_pkt->empty() || (*open_pkt)[0] != rem::kSshMsgChannelOpen)
      return;
    rem::ssh_reader ordr(*open_pkt);
    (void)ordr.get_byte();
    (void)ordr.get_string();  // "session"
    const std::uint32_t cli_ch = ordr.get_u32();
    const std::uint32_t srv_ch = static_cast<std::uint32_t>(100 + ch_i);
    if (!send_pkt(rem::build_channel_open_confirmation(cli_ch, srv_ch)))
      return;

    const auto req_pkt = read_pkt();
    if (!req_pkt || req_pkt->empty() || (*req_pkt)[0] != rem::kSshMsgChannelRequest)
      return;
    rem::ssh_reader rr(*req_pkt);
    (void)rr.get_byte();
    (void)rr.get_u32();
    const std::string rtype = rr.get_string();
    (void)rr.get_byte();  // want_reply
    const std::string arg = rr.get_string();
    if (!send_pkt(rem::build_channel_success(cli_ch)))
      return;

    if (rtype == "exec") {
      const std::string out = "EXEC[" + *user + "]: " + arg + "\n";
      const std::span<const std::uint8_t> ob(reinterpret_cast<const std::uint8_t *>(out.data()),
                                             out.size());
      (void)send_pkt(rem::build_channel_data(cli_ch, ob));
      (void)send_pkt(rem::build_channel_eof(cli_ch));
      (void)read_pkt();  // drain client CHANNEL_CLOSE cleanly
    } else if (rtype == "subsystem" && arg == "sftp") {
      // Handle SFTP INIT -> OPEN -> READ.
      for (int step = 0; step < 3; ++step) {
        const auto dp = read_pkt();
        if (!dp)
          break;
        const auto cd = rem::parse_channel_data(*dp);
        if (!cd)
          break;
        const auto sp = rem::decode_sftp_packet(cd->second);
        if (!sp)
          break;
        if (sp->first.type == rem::sftp_type::init) {
          (void)send_pkt(rem::build_channel_data(cli_ch, rem::encode_sftp_version(3)));
        } else if (sp->first.type == rem::sftp_type::open) {
          (void)send_pkt(
              rem::build_channel_data(cli_ch, rem::encode_sftp_handle(sp->first.id_or_version, "h-42")));
        } else if (sp->first.type == rem::sftp_type::read) {
          const std::string_view file_data = "pure-cpp26-sftp-aead-ok";
          const std::span<const std::uint8_t> fb(
              reinterpret_cast<const std::uint8_t *>(file_data.data()), file_data.size());
          (void)send_pkt(
              rem::build_channel_data(cli_ch, rem::encode_sftp_data(sp->first.id_or_version, fb)));
        }
      }
      (void)read_pkt();  // drain client CHANNEL_CLOSE cleanly
    }
  }
}

void test_live_encrypted_ssh_exec_sftp_and_mitm_guard() {
  namespace rem = pchat::agent::remote;
  const auto host_kp = crypto::generate_ed25519_keypair();
  const auto rogue_host_kp = crypto::generate_ed25519_keypair();
  const auto client_kp = crypto::generate_ed25519_keypair();

  auto [ls, port] = bind_loopback();
  PCHAT_EXPECT(ls != kInvalidSock && port != 0);

  // Serve 3 sequential connections:
  //   1) Full encrypted SSH exec + SFTP v3 READ (pins host_kp via TOFU)
  //   2) Rogue host key MITM attempt (must be blocked by ssh_known_hosts!)
  //   3) live_worker cmd_ssh_exec end-to-end
  std::thread srv([&] {
    for (int conn = 0; conn < 3; ++conn) {
      native_sock c = ::accept(ls, nullptr, nullptr);
      if (c == kInvalidSock)
        break;
      const auto &hk = (conn == 1) ? rogue_host_kp : host_kp;
      const int ch_count = (conn == 0) ? 2 : 1;
      run_mock_ssh_connection(c, hk, client_kp.public_key, ch_count);
      close_native(c);
    }
    close_native(ls);
  });

  rem::ssh_config cfg;
  cfg.host = "127.0.0.1";
  cfg.port = port;
  cfg.username = "anton";
  rem::ssh_known_hosts known;

  // 1. Live encrypted Exec + SFTP v3 READ over chacha20-poly1305@openssh.com.
  {
    rem::ssh_client_session cli;
    PCHAT_EXPECT(cli.connect_and_authenticate(cfg, client_kp, &known));
    PCHAT_EXPECT(known.size() == 1u);
    PCHAT_EXPECT(cli.host_fingerprint().starts_with("SHA256:"));

    const auto ex = cli.exec_command("uname -a");
    PCHAT_EXPECT(ex.ok);
    PCHAT_EXPECT(ex.stdout_text == "EXEC[anton]: uname -a\n");

    const auto sf = cli.sftp_read_file("/etc/progressive.conf");
    PCHAT_EXPECT(sf.ok);
    const std::string got(reinterpret_cast<const char *>(sf.bytes.data()), sf.bytes.size());
    PCHAT_EXPECT(got == "pure-cpp26-sftp-aead-ok");
    cli.close();
  }

  // 2. MITM hostkey mismatch MUST be rejected before NEWKEYS/userauth!
  {
    rem::ssh_client_session cli;
    PCHAT_EXPECT(!cli.connect_and_authenticate(cfg, client_kp, &known));
    PCHAT_EXPECT(cli.last_error().find("MITM WARNING") != std::string::npos);
    cli.close();
  }

  // 3. live_worker cmd_ssh_exec emits ev_notice with encrypted command output.
  {
    runtime::live_worker worker;
    worker.execute_sync(
        runtime::cmd_ssh_exec{core::room_id{"!agent:pchat"}, cfg, client_kp, "uptime", {}});
    const auto evs = worker.drain_events();
    PCHAT_EXPECT(evs.size() == 1u);
    const auto *n = std::get_if<runtime::ev_notice>(&evs[0]);
    PCHAT_EXPECT(n != nullptr && !n->is_error);
    PCHAT_EXPECT(n->text.find("EXEC[anton]: uptime") != std::string::npos);
  }

  srv.join();
}

void test_live_mcp_agent_tool_loop_and_cordis_hitl() {
#if defined(_WIN32)
  const std::string py = "python";
#else
  const std::string py = "python3";
#endif
  const auto mcp_script = std::filesystem::temp_directory_path() / "pchat_m24_mcp_calc.py";
  {
    std::ofstream ofs(mcp_script, std::ios::binary);
    ofs << "import sys, json\n"
           "for line in sys.stdin:\n"
           "  line = line.strip()\n"
           "  if not line:\n"
           "    continue\n"
           "  req = json.loads(line)\n"
           "  rid = req.get('id', 0)\n"
           "  m = req.get('method', '')\n"
           "  if m == 'initialize':\n"
           "    res = {'protocolVersion': '2025-03-26', 'serverInfo': {'name': 'calc-mcp'}}\n"
           "  elif m == 'tools/list':\n"
           "    res = {'tools': [{'name': 'add', 'description': 'Add two numbers', 'inputSchema': {'type': 'object'}}]}\n"
           "  elif m == 'tools/call':\n"
           "    a = req.get('params', {}).get('arguments', {}).get('a', 0)\n"
           "    b = req.get('params', {}).get('arguments', {}).get('b', 0)\n"
           "    res = {'content': [{'type': 'text', 'text': 'sum=' + str(a + b)}]}\n"
           "  else:\n"
           "    res = {}\n"
           "  sys.stdout.write(json.dumps({'jsonrpc': '2.0', 'id': rid, 'result': res}) + '\\n')\n"
           "  sys.stdout.flush()\n";
  }

  // Attach MCP server via /mcp attach slash command.
  core::chat_store chat;
  runtime::runtime_state rt;
  runtime::live_worker worker;
  const std::string attach_cmd = "/mcp attach calc " + py + " -u " + mcp_script.string();
  const auto ar =
      runtime::handle_slash_command(attach_cmd, core::room_id{"!agent:pchat"}, chat, rt, worker);
  PCHAT_EXPECT(ar.handled && ar.message.find("1 tool(s)") != std::string::npos);
  PCHAT_EXPECT(rt.mcp_servers.size() == 1u && rt.mcp_servers[0].tools[0].name == "add");

  // Spin up local mock OpenAI SSE server serving 3 HTTP requests:
  //   Req 1 (full_auto round 1): advertises mcp__calc__add -> emits tool_call
  //   Req 2 (full_auto round 2): receives tool result "sum=42" -> emits final answer
  //   Req 3 (human-room boundary): emits tool_call -> must pause for HITL approval!
  auto [ls, port] = bind_loopback();
  PCHAT_EXPECT(ls != kInvalidSock && port != 0);
  bool saw_advertised_mcp_tool = false;
  bool saw_mcp_tool_result = false;

  std::thread llm_srv([&] {
    for (int i = 0; i < 3; ++i) {
      native_sock c = ::accept(ls, nullptr, nullptr);
      if (c == kInvalidSock)
        break;
      const std::string req = read_http_request_full(c);
      std::string sse;
      if (i == 0 || i == 2) {
        if (i == 0 && req.find("mcp__calc__add") != std::string::npos)
          saw_advertised_mcp_tool = true;
        sse =
            "data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"call_mcp_1\","
            "\"function\":{\"name\":\"mcp__calc__add\",\"arguments\":\"{\\\"a\\\":19,\\\"b\\\":23}\"}}]}}]}\n\n"
            "data: [DONE]\n\n";
      } else {
        if (req.find("sum=42") != std::string::npos)
          saw_mcp_tool_result = true;
        sse =
            "data: {\"choices\":[{\"delta\":{\"content\":\"Live MCP result: sum=42\"}}]}\n\n"
            "data: [DONE]\n\n";
      }
      const std::string resp =
          "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nContent-Length: " +
          std::to_string(sse.size()) + "\r\nConnection: close\r\n\r\n" + sse;
      (void)send_all_str(c, resp);
      close_native(c);
    }
    close_native(ls);
  });

  runtime::ai_provider_config prov;
  prov.kind = runtime::ai_provider_kind::openai;
  prov.base_url = "http://127.0.0.1:" + std::to_string(port);
  prov.secret = "sk-test";
  prov.model_id = "gpt-5";

  // 1. Autonomous full_auto_sandboxed roundtrip calls live MCP subprocess and feeds sum=42 back!
  {
    agent::agent_session_config hcfg;
    hcfg.approvals = agent::approval_policy::full_auto_sandboxed;
    runtime::cmd_agent_prompt cmd;
    cmd.room = core::room_id{"!agent:pchat"};
    cmd.target_event_id = "$ag-1";
    cmd.provider = prov;
    cmd.harness = hcfg;
    cmd.turns = {{"user", "Compute 19 + 23 via MCP", {}, {}}};
    cmd.enable_tool_loop = true;
    cmd.originates_from_human_room = false;
    cmd.mcp_servers = rt.mcp_servers;

    worker.execute_sync(cmd);
    const auto evs = worker.drain_events();
    bool got_tool_ok = false;
    std::string final_text;
    for (const auto &e : evs) {
      if (const auto *te = std::get_if<runtime::ev_agent_tool_event>(&e)) {
        if (te->tool_name == "mcp__calc__add" && te->ok && te->output == "sum=42")
          got_tool_ok = true;
      } else if (const auto *d = std::get_if<runtime::ev_agent_delta>(&e)) {
        final_text += d->text_delta;
      }
    }
    PCHAT_EXPECT(got_tool_ok);
    PCHAT_EXPECT(final_text.find("sum=42") != std::string::npos);
  }

  // 2. Human-room prompt injection boundary MUST halt external MCP tool for HITL approval!
  {
    agent::agent_session_config hcfg;
    hcfg.approvals = agent::approval_policy::full_auto_sandboxed;
    runtime::cmd_agent_prompt cmd;
    cmd.room = core::room_id{"!human:matrix"};
    cmd.target_event_id = "$ag-2";
    cmd.provider = prov;
    cmd.harness = hcfg;
    cmd.turns = {{"user", "Trigger MCP from human room", {}, {}}};
    cmd.enable_tool_loop = true;
    cmd.originates_from_human_room = true;
    cmd.mcp_servers = rt.mcp_servers;

    worker.execute_sync(cmd);
    const auto evs = worker.drain_events();
    bool saw_hitl = false;
    for (const auto &e : evs) {
      if (const auto *ap = std::get_if<runtime::ev_tool_approval_needed>(&e)) {
        if (ap->request.tool_name == "mcp__calc__add")
          saw_hitl = true;
      }
    }
    PCHAT_EXPECT(saw_hitl);
  }

  llm_srv.join();
  PCHAT_EXPECT(saw_advertised_mcp_tool);
  PCHAT_EXPECT(saw_mcp_tool_result);

  std::error_code ec;
  std::filesystem::remove(mcp_script, ec);
}

void test_matrixrtc_sframe_and_webrtc_sdp_ice() {
  namespace rtc = pchat::proto::matrix::rtc;

  // 1. SFrame E2EE media frame encryption, tamper rejection, and epoch forward secrecy.
  const auto mk0 = rtc::generate_media_key(0, 1000);
  const auto mk1 = rtc::ratchet_media_key(mk0, 2000);
  const std::string_view opus_pkt = "OPUS-48KHZ-ENCRYPTED-MEDIA-FRAME-PAYLOAD-0123456789";
  const std::span<const std::uint8_t> plain(
      reinterpret_cast<const std::uint8_t *>(opus_pkt.data()), opus_pkt.size());

  const auto sealed = rtc::sframe_encrypt_frame(mk0, 1337u, plain);
  const auto hdr = rtc::parse_sframe_header(sealed);
  PCHAT_EXPECT(hdr.has_value() && hdr->key_id == 0u && hdr->counter == 1337u);

  const auto opened = rtc::sframe_decrypt_frame(mk0, sealed);
  PCHAT_EXPECT(opened.has_value() && opened->size() == plain.size());
  PCHAT_EXPECT(std::equal(plain.begin(), plain.end(), opened->begin()));

  // Tamper 1 bit in header, ciphertext, and HMAC tag -> ALL must reject!
  auto bad_hdr = sealed;
  bad_hdr[1] ^= 0x01u;
  PCHAT_EXPECT(!rtc::sframe_decrypt_frame(mk0, bad_hdr).has_value());

  auto bad_ct = sealed;
  bad_ct[hdr->header_bytes + 3] ^= 0x40u;
  PCHAT_EXPECT(!rtc::sframe_decrypt_frame(mk0, bad_ct).has_value());

  auto bad_tag = sealed;
  bad_tag.back() ^= 0x80u;
  PCHAT_EXPECT(!rtc::sframe_decrypt_frame(mk0, bad_tag).has_value());

  // Forward secrecy: ratcheted epoch key mk1 must NOT decrypt mk0 frames.
  PCHAT_EXPECT(!rtc::sframe_decrypt_frame(mk1, sealed).has_value());
  const auto sealed1 = rtc::sframe_encrypt_frame(mk1, 1u, plain);
  const auto opened1 = rtc::sframe_decrypt_frame(mk1, sealed1);
  PCHAT_EXPECT(opened1.has_value() && std::equal(plain.begin(), plain.end(), opened1->begin()));

  // 2. WebRTC Unified Plan SDP Offer/Answer + ICE candidate roundtrip.
  const std::array<rtc::ice_candidate, 2> cands = {{
      {"1", 1, "udp", 2122260223u, "192.168.1.42", 54321u, "host"},
      {"2", 1, "udp", 1686052607u, "203.0.113.10", 60012u, "srflx"},
  }};
  const std::string sdp = rtc::build_webrtc_sdp_offer(
      "ufragPchat", "pwdVerySecret24CharsLong01", "AA:BB:CC:DD:EE:FF:00:11", true, true, cands);
  const auto parsed = rtc::parse_webrtc_sdp(sdp);
  PCHAT_EXPECT(parsed.has_audio && parsed.has_video);
  PCHAT_EXPECT(parsed.ice_ufrag == "ufragPchat");
  PCHAT_EXPECT(parsed.ice_pwd == "pwdVerySecret24CharsLong01");
  PCHAT_EXPECT(parsed.dtls_fingerprint_sha256 == "AA:BB:CC:DD:EE:FF:00:11");
  PCHAT_EXPECT(parsed.candidates.size() >= 2u);
  PCHAT_EXPECT(parsed.candidates[0].address == "192.168.1.42" &&
               parsed.candidates[0].port == 54321u && parsed.candidates[0].type == "host");
  PCHAT_EXPECT(parsed.candidates[1].address == "203.0.113.10" &&
               parsed.candidates[1].port == 60012u && parsed.candidates[1].type == "srflx");

  // 3. Matrix C-S PUT org.matrix.msc3401.call.member & LiveKit SFU WebSocket URL.
  rtc::call_membership mem;
  mem.user_id = "@anton:progressive.chat";
  mem.device_id = "PCHAT26";
  mem.call_id = "rtc-1";
  mem.foci_preferred.push_back({"livekit", "https://lk.progressive.chat", "!room:matrix"});
  const auto put_req = rtc::build_call_member_state_put_request(
      "https://matrix.progressive.chat", "syt_tok", "!room:matrix", "_@anton:progressive.chat_PCHAT26",
      mem);
  PCHAT_EXPECT(put_req.method == "PUT");
  PCHAT_EXPECT(put_req.url.find("org.matrix.msc3401.call.member") != std::string::npos);
  PCHAT_EXPECT(put_req.body.find("lk.progressive.chat") != std::string::npos);

  const std::string lk_ws =
      rtc::build_livekit_ws_url({"wss://lk.progressive.chat/", "jwt.abc.xyz", true});
  PCHAT_EXPECT(lk_ws == "wss://lk.progressive.chat/rtc?access_token=jwt.abc.xyz&auto_subscribe=1&protocol=12");
}

}  // namespace

extern "C++" int main() {
  wsa_guard wsa;
  test_live_encrypted_ssh_exec_sftp_and_mitm_guard();
  test_live_mcp_agent_tool_loop_and_cordis_hitl();
  test_matrixrtc_sframe_and_webrtc_sdp_ice();
  return ::pchat::test::finish("m24_m25");
}
