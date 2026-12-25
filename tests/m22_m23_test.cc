// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 22 + Milestone 23 test suite:
//   * RFC 8439 ChaCha20 & Poly1305 official test vectors (pure C++26, 0% Rust)
//   * RFC 4253 §7.2 SSH session key derivation + OpenSSH
//     chacha20-poly1305@openssh.com AEAD transport (seal/open, sequence
//     monotonicity, constant-time 1-bit tamper & replay rejection)
//   * RFC 8709 / RFC 4252 ssh-ed25519 hostkey & publickey userauth
//   * Live cross-platform stdio_jsonrpc_client subprocess bridge (MCP NDJSON
//     & LSP 3.17 Content-Length) + live_worker cmd_stdio_probe
//   * Stable versioned C ABI & IPC Ecosystem Host (pchat_ecosystem_abi.h +
//     pchat.wm.ecosystem): ABI version guard, C vtable mount, Voyage theme
//     token broadcast, command dispatch, snapshot, IPC codec, and /ecosystem
module;
#include "pchat_ecosystem_abi.h"
#include "tests.h"

export module pchat.test.m22_m23;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.crypto.curve25519;
import pchat.agent.protocols;
import pchat.agent.remote;
import pchat.agent.stdio_bridge;
import pchat.wm.ecosystem;
import pchat.runtime.worker;

using namespace pchat;

struct mock_browser_state {
  std::uint32_t last_canvas = 0;
  std::uint32_t last_accent = 0;
  std::string current_url = "about:progressive";
  int command_count = 0;
};

extern "C" {

static pchat_eco_manifest mock_bad_abi_describe(void) {
  return {99u, "progressive.bad", "Bad ABI", "9.9.9", "AGPL-3.0-only", 0u};
}

static pchat_eco_manifest mock_browser_describe(void) {
  return {PCHAT_ECOSYSTEM_ABI_VERSION,
          "progressive.browser.cabi",
          "Progressive Browser Native",
          "0.2.0",
          "AGPL-3.0-only",
          1u};
}

static void *mock_browser_create(void) { return new mock_browser_state{}; }

static void mock_browser_destroy(void *inst) { delete static_cast<mock_browser_state *>(inst); }

static void mock_browser_on_theme(void *inst, const pchat_eco_theme_tokens *tok) {
  if (!inst || !tok)
    return;
  auto *st = static_cast<mock_browser_state *>(inst);
  st->last_canvas = tok->canvas_argb;
  st->last_accent = tok->accent_argb;
}

static std::size_t mock_browser_on_cmd(void *inst, const char *method, const char *params_json,
                                       char *out_buf, std::size_t out_cap) {
  auto *st = static_cast<mock_browser_state *>(inst);
  ++st->command_count;
  const std::string m = method ? method : "";
  std::string reply;
  if (m == "navigate" && params_json) {
    if (auto doc = core::json::parse(params_json); doc && doc->is_object()) {
      const auto u = doc->string_at("url", "");
      if (!u.empty())
        st->current_url = std::string(u);
    }
    reply = "{\"navigated\":\"" + st->current_url + "\"}";
  } else {
    reply = "{\"ok\":true,\"method\":\"" + m + "\"}";
  }
  const std::size_t n = std::min(reply.size(), out_cap);
  std::memcpy(out_buf, reply.data(), n);
  return n;
}

static std::size_t mock_browser_snapshot(void *inst, char *out_buf, std::size_t out_cap) {
  const auto *st = static_cast<const mock_browser_state *>(inst);
  const std::string snap = "{\"url\":\"" + st->current_url + "\",\"accent\":" +
                           std::to_string(st->last_accent) + ",\"canvas\":" +
                           std::to_string(st->last_canvas) + ",\"cmds\":" +
                           std::to_string(st->command_count) + "}";
  const std::size_t n = std::min(snap.size(), out_cap);
  std::memcpy(out_buf, snap.data(), n);
  return n;
}

}  // extern "C"

namespace {

void test_rfc8439_chacha20_and_poly1305() {
  // 1. RFC 8439 §2.4.2 ChaCha20 test vector.
  std::array<std::uint8_t, 32> key{};
  for (std::size_t i = 0; i < 32; ++i)
    key[i] = static_cast<std::uint8_t>(i);
  const std::array<std::uint8_t, 12> nonce = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                              0x00, 0x4A, 0x00, 0x00, 0x00, 0x00};
  const std::string_view pt =
      "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the "
      "future, sunscreen would be it.";
  std::vector<std::uint8_t> buf(pt.begin(), pt.end());
  agent::remote::chacha20_ietf_xor(key, nonce, 1u, buf);

  const std::array<std::uint8_t, 16> exp_head = {0x6e, 0x2e, 0x35, 0x9a, 0x25, 0x68, 0xf9, 0x80,
                                                 0x41, 0xba, 0x07, 0x28, 0xdd, 0x0d, 0x69, 0x81};
  const std::array<std::uint8_t, 4> exp_tail = {0x5e, 0x42, 0x87, 0x4d};
  PCHAT_EXPECT(buf.size() == 114u);
  PCHAT_EXPECT(std::equal(exp_head.begin(), exp_head.end(), buf.begin()));
  PCHAT_EXPECT(std::equal(exp_tail.begin(), exp_tail.end(), buf.end() - 4));

  // XOR again recovers exact plaintext.
  agent::remote::chacha20_ietf_xor(key, nonce, 1u, buf);
  PCHAT_EXPECT(std::string_view(reinterpret_cast<const char *>(buf.data()), buf.size()) == pt);

  // 2. RFC 8439 §2.5.2 Poly1305 test vector.
  const std::array<std::uint8_t, 32> otk = {
      0x85, 0xd6, 0xbe, 0x78, 0x57, 0x55, 0x6d, 0x33, 0x7f, 0x44, 0x52,
      0xfe, 0x42, 0xd5, 0x06, 0xa8, 0x01, 0x03, 0x80, 0x8a, 0xfb, 0x0d,
      0xb2, 0xfd, 0x4a, 0xbf, 0xf6, 0xaf, 0x41, 0x49, 0xf5, 0x1b};
  const std::string_view msg = "Cryptographic Forum Research Group";
  const auto tag = agent::remote::poly1305_mac(
      otk, std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(msg.data()),
                                         msg.size()));
  const std::array<std::uint8_t, 16> exp_tag = {0xa8, 0x06, 0x1d, 0xc1, 0x30, 0x51, 0x36, 0xc6,
                                                0xc2, 0x2b, 0x8b, 0xaf, 0x0c, 0x01, 0x27, 0xa9};
  PCHAT_EXPECT(tag == exp_tag);
}

void test_ssh_encrypted_transport_and_ed25519_auth() {
  namespace rem = pchat::agent::remote;

  // Ephemeral X25519 KEX + Ed25519 hostkey & client keypairs.
  const auto cli_eph = crypto::generate_x25519_keypair();
  const auto srv_eph = crypto::generate_x25519_keypair();
  const auto shared_c = crypto::x25519_ecdh(cli_eph.secret, srv_eph.public_key);
  const auto shared_s = crypto::x25519_ecdh(srv_eph.secret, cli_eph.public_key);
  PCHAT_EXPECT(shared_c.has_value() && shared_s.has_value());
  PCHAT_EXPECT(*shared_c == *shared_s);

  const auto host_kp = crypto::generate_ed25519_keypair();
  const auto client_kp = crypto::generate_ed25519_keypair();
  const auto host_pub_blob = rem::encode_ssh_ed25519_pubkey(host_kp.public_key);
  const auto parsed_host_pk = rem::parse_ssh_ed25519_pubkey(host_pub_blob);
  PCHAT_EXPECT(parsed_host_pk.has_value() && *parsed_host_pk == host_kp.public_key);

  const auto cli_kex = rem::build_kexinit_payload();
  const auto srv_kex = rem::build_kexinit_payload();
  const auto H = rem::compute_curve25519_exchange_hash(
      "SSH-2.0-ProgressiveChat_0.1", "SSH-2.0-OpenSSH_9.9", cli_kex, srv_kex, host_pub_blob,
      cli_eph.public_key, srv_eph.public_key, *shared_c);

  // RFC 8709 host signature verification + tamper rejection.
  const auto host_sig = rem::sign_ssh_ed25519_exchange_hash(host_kp, H);
  PCHAT_EXPECT(rem::verify_ssh_ed25519_host_signature(host_pub_blob, H, host_sig));
  auto tampered_H = H;
  tampered_H[0] ^= 0x01u;
  PCHAT_EXPECT(!rem::verify_ssh_ed25519_host_signature(host_pub_blob, tampered_H, host_sig));

  // RFC 4253 §7.2 session key derivation + NEWKEYS transition to ChaCha20-Poly1305.
  const auto keys = rem::derive_ssh_session_keys(*shared_c, H, H);
  PCHAT_EXPECT(keys.c2s_enc_key != keys.s2c_enc_key);

  rem::ssh_transport_session cli_tx;
  rem::ssh_transport_session srv_tx;

  // Cleartext NEWKEYS packet advances seq 0 -> 1.
  const auto nk_wire = cli_tx.seal_packet(rem::build_newkeys());
  const auto nk_open = srv_tx.open_packet(nk_wire);
  PCHAT_EXPECT(nk_open.has_value() && nk_open->first.size() == 1u &&
              nk_open->first[0] == rem::kSshMsgNewKeys);
  PCHAT_EXPECT(cli_tx.tx_seq() == 1u && srv_tx.rx_seq() == 1u);

  // Activate encrypted OpenSSH chacha20-poly1305@openssh.com transport.
  cli_tx.activate_chacha20_poly1305(keys.c2s_enc_key, keys.s2c_enc_key, true);
  srv_tx.activate_chacha20_poly1305(keys.c2s_enc_key, keys.s2c_enc_key, false);
  PCHAT_EXPECT(cli_tx.is_encrypted() && srv_tx.is_encrypted());

  // Encrypted SSH_MSG_SERVICE_REQUEST ("ssh-userauth").
  const auto svc_plain = rem::build_service_request("ssh-userauth");
  const auto svc_wire = cli_tx.seal_packet(svc_plain);
  const auto svc_open = srv_tx.open_packet(svc_wire);
  PCHAT_EXPECT(svc_open.has_value() && svc_open->first == svc_plain);
  PCHAT_EXPECT(srv_tx.rx_seq() == 2u);

  // Encrypted RFC 4252 ssh-ed25519 publickey userauth.
  const auto auth_plain = rem::build_userauth_publickey_ed25519(H, "anton", client_kp);
  const auto auth_wire = cli_tx.seal_packet(auth_plain);
  const auto auth_open = srv_tx.open_packet(auth_wire);
  PCHAT_EXPECT(auth_open.has_value() && auth_open->first == auth_plain);
  const auto authed_user =
      rem::verify_userauth_publickey_ed25519(H, auth_open->first, client_kp.public_key);
  PCHAT_EXPECT(authed_user.has_value() && *authed_user == "anton");
  // Wrong session ID must reject userauth signature!
  PCHAT_EXPECT(!rem::verify_userauth_publickey_ed25519(tampered_H, auth_open->first,
                                                      client_kp.public_key)
                   .has_value());

  // Reverse direction (server -> client) encrypted channel open.
  const auto ch_plain = rem::build_channel_open_session(7);
  const auto ch_wire = srv_tx.seal_packet(ch_plain);
  const auto ch_open = cli_tx.open_packet(ch_wire);
  PCHAT_EXPECT(ch_open.has_value() && ch_open->first == ch_plain);

  // Tamper tests: 1-bit flip in length, ciphertext body, and Poly1305 tag must ALL fail
  // without advancing rx_seq.
  const auto exec_plain = rem::build_exec_request(7, "cmake --build build --target pchat-tests");
  const auto exec_wire = cli_tx.seal_packet(exec_plain);
  const std::uint32_t seq_before = srv_tx.rx_seq();

  auto bad_len = exec_wire;
  bad_len[3] ^= 0x01u;
  PCHAT_EXPECT(!srv_tx.open_packet(bad_len).has_value());
  PCHAT_EXPECT(srv_tx.rx_seq() == seq_before);

  auto bad_body = exec_wire;
  bad_body[8] ^= 0x80u;
  PCHAT_EXPECT(!srv_tx.open_packet(bad_body).has_value());
  PCHAT_EXPECT(srv_tx.rx_seq() == seq_before);

  auto bad_tag = exec_wire;
  bad_tag.back() ^= 0x04u;
  PCHAT_EXPECT(!srv_tx.open_packet(bad_tag).has_value());
  PCHAT_EXPECT(srv_tx.rx_seq() == seq_before);

  // Untampered packet still decrypts cleanly after rejected tamper attempts!
  const auto exec_open = srv_tx.open_packet(exec_wire);
  PCHAT_EXPECT(exec_open.has_value() && exec_open->first == exec_plain);
  // Replay of same packet must fail because rx_seq moved forward.
  PCHAT_EXPECT(!srv_tx.open_packet(exec_wire).has_value());
}

void test_live_stdio_mcp_and_lsp_bridge() {
#if defined(_WIN32)
  const std::string py = "python";
#else
  const std::string py = "python3";
#endif
  const auto tmp = std::filesystem::temp_directory_path();
  const auto mcp_script = tmp / "pchat_m22_mock_mcp.py";
  const auto lsp_script = tmp / "pchat_m22_mock_lsp.py";

  {
    std::ofstream ofs(mcp_script, std::ios::binary);
    ofs << "import sys, json\n"
           "while True:\n"
           "  raw = sys.stdin.buffer.readline()\n"
           "  if not raw:\n"
           "    break\n"
           "  line = raw.decode('utf-8').strip()\n"
           "  if not line:\n"
           "    continue\n"
           "  req = json.loads(line)\n"
           "  rid = req.get('id', 0)\n"
           "  m = req.get('method', '')\n"
           "  if m == 'initialize':\n"
           "    res = {'protocolVersion': '2025-03-26', 'serverInfo': {'name': 'mock-mcp'}}\n"
           "  else:\n"
           "    res = {'tools': [{'name': 'echo_tool', 'description': 'Echo', 'inputSchema': {'type': 'object'}}]}\n"
           "  sys.stdout.write(json.dumps({'jsonrpc': '2.0', 'id': rid, 'result': res}) + '\\n')\n"
           "  sys.stdout.flush()\n";
  }
  {
    std::ofstream ofs(lsp_script, std::ios::binary);
    ofs << "import sys, json\n"
           "inp = sys.stdin.buffer\n"
           "out = sys.stdout.buffer\n"
           "hdr = b''\n"
           "while b'\\r\\n\\r\\n' not in hdr:\n"
           "  ch = inp.read(1)\n"
           "  if not ch:\n"
           "    break\n"
           "  hdr += ch\n"
           "n = int(hdr.decode('ascii').split(':')[1].strip())\n"
           "req = json.loads(inp.read(n).decode('utf-8'))\n"
           "body = json.dumps({'jsonrpc': '2.0', 'id': req['id'], 'result': {'capabilities': {'hoverProvider': True}}}).encode('utf-8')\n"
           "out.write(('Content-Length: ' + str(len(body)) + '\\r\\n\\r\\n').encode('ascii') + body)\n"
           "out.flush()\n";
  }

  // 1. Live MCP NDJSON subprocess roundtrip.
  {
    agent::stdio_bridge::stdio_jsonrpc_client mcp(agent::stdio_bridge::framing_mode::ndjson);
    PCHAT_EXPECT(mcp.spawn({py, "-u", mcp_script.string()}));
    PCHAT_EXPECT(mcp.send_json(agent::protocols::build_mcp_initialize(1)));
    const auto init_reply = mcp.read_json(15000);
    PCHAT_EXPECT(init_reply.has_value());
    PCHAT_EXPECT(init_reply->find("mock-mcp") != std::string::npos);

    PCHAT_EXPECT(mcp.send_json(agent::protocols::build_mcp_tools_list(2)));
    const auto tools_reply = mcp.read_json(15000);
    PCHAT_EXPECT(tools_reply.has_value());
    const auto tools = agent::protocols::parse_mcp_tools_list_response(*tools_reply);
    PCHAT_EXPECT(tools.size() == 1u && tools[0].name == "echo_tool");
    mcp.close();
  }

  // 2. Live LSP 3.17 Content-Length subprocess roundtrip.
  {
    agent::stdio_bridge::stdio_jsonrpc_client lsp(
        agent::stdio_bridge::framing_mode::content_length);
    PCHAT_EXPECT(lsp.spawn({py, "-u", lsp_script.string()}));
    PCHAT_EXPECT(lsp.send_raw(agent::protocols::build_lsp_initialize(7, "file:///workspace")));
    const auto init_reply = lsp.read_json(15000);
    PCHAT_EXPECT(init_reply.has_value());
    const auto doc = core::json::parse(*init_reply);
    PCHAT_EXPECT(doc && doc->int_at("id", 0) == 7);
    PCHAT_EXPECT(init_reply->find("hoverProvider") != std::string::npos);
    lsp.close();
  }

  // 3. live_worker synchronous cmd_stdio_probe emits ev_notice with MCP reply.
  {
    runtime::live_worker worker;
    worker.execute_sync(
        runtime::cmd_stdio_probe{core::room_id{"!agent:pchat"}, false,
                                 {py, "-u", mcp_script.string()}, {}});
    const auto evs = worker.drain_events();
    PCHAT_EXPECT(evs.size() == 1u);
    const auto *notice = std::get_if<runtime::ev_notice>(&evs[0]);
    PCHAT_EXPECT(notice != nullptr && !notice->is_error);
    PCHAT_EXPECT(notice->text.find("mock-mcp") != std::string::npos);
  }

  std::error_code ec;
  std::filesystem::remove(mcp_script, ec);
  std::filesystem::remove(lsp_script, ec);
}

void test_ecosystem_c_abi_and_ipc_host() {
  namespace eco = pchat::wm::ecosystem;

  eco::ecosystem_host host;

  // Reject mismatched ABI version.
  pchat_eco_vtable bad_vt{};
  bad_vt.describe = &mock_bad_abi_describe;
  bad_vt.create = &mock_browser_create;
  bad_vt.destroy = &mock_browser_destroy;
  PCHAT_EXPECT(!host.mount_c_abi(bad_vt));
  PCHAT_EXPECT(host.mounted_count() == 0u);

  // Mount valid ABI v1 plugin.
  pchat_eco_vtable good_vt{};
  good_vt.describe = &mock_browser_describe;
  good_vt.create = &mock_browser_create;
  good_vt.destroy = &mock_browser_destroy;
  good_vt.on_theme_changed = &mock_browser_on_theme;
  good_vt.on_command_json = &mock_browser_on_cmd;
  good_vt.snapshot_json = &mock_browser_snapshot;
  PCHAT_EXPECT(host.mount_c_abi(good_vt));
  PCHAT_EXPECT(!host.mount_c_abi(good_vt));  // Duplicate mount rejected.
  PCHAT_EXPECT(host.mounted_count() == 1u);

  // Broadcast Voyage theme tokens -> verify plugin received exact colors.
  host.broadcast_theme({0xFF000000u, 0xFF0E0E0Eu, 0xFF1A1A1Au, 0xFF00BCD4u, 0xFFFFFFFFu,
                        0xB3FFFFFFu});
  const auto nav_resp =
      host.dispatch("progressive.browser.cabi", "navigate", R"({"url":"https://progressive.chat"})");
  PCHAT_EXPECT(nav_resp.ok);
  PCHAT_EXPECT(nav_resp.result_json.find("https://progressive.chat") != std::string::npos);

  const std::string snap = host.snapshot_of("progressive.browser.cabi");
  const auto snap_doc = core::json::parse(snap);
  PCHAT_EXPECT(snap_doc && snap_doc->is_object());
  PCHAT_EXPECT(snap_doc->string_at("url", "") == "https://progressive.chat");
  PCHAT_EXPECT(snap_doc->int_at("accent", 0) == static_cast<std::int64_t>(0xFF00BCD4u));
  PCHAT_EXPECT(snap_doc->int_at("cmds", 0) == 1);

  // JSON-RPC 2.0 IPC envelope roundtrip (request + success/error responses).
  const std::string req_wire =
      eco::encode_ipc_request({42, "progressive.browser", "open_tab", R"({"url":"https://a.test"})"});
  const auto req_dec = eco::decode_ipc_request(req_wire);
  PCHAT_EXPECT(req_dec.has_value() && req_dec->id == 42 &&
              req_dec->target_applet == "progressive.browser" && req_dec->method == "open_tab");

  const std::string ok_wire = eco::encode_ipc_response({42, true, R"({"tab":1})", {}});
  const auto ok_dec = eco::decode_ipc_response(ok_wire);
  PCHAT_EXPECT(ok_dec.has_value() && ok_dec->ok && ok_dec->id == 42);

  const std::string err_wire = eco::encode_ipc_response({43, false, {}, "tab limit reached"});
  const auto err_dec = eco::decode_ipc_response(err_wire);
  PCHAT_EXPECT(err_dec.has_value() && !err_dec->ok && err_dec->error == "tab limit reached");

  // Slash commands /ecosystem list, ping, theme.
  core::chat_store chat;
  runtime::runtime_state rt;
  runtime::live_worker worker;
  const auto r1 =
      runtime::handle_slash_command("/ecosystem list", core::room_id{"!prog:matrix"}, chat, rt, worker);
  PCHAT_EXPECT(r1.handled && r1.message.find("progressive.browser") != std::string::npos &&
              r1.message.find("progressive.radio") != std::string::npos);

  const auto r2 = runtime::handle_slash_command("/ecosystem ping progressive.browser",
                                                core::room_id{"!prog:matrix"}, chat, rt, worker);
  PCHAT_EXPECT(r2.handled && r2.message.find("\"method\":\"ping\"") != std::string::npos);

  const auto r3 = runtime::handle_slash_command("/ecosystem theme", core::room_id{"!prog:matrix"},
                                                chat, rt, worker);
  PCHAT_EXPECT(r3.handled && r3.message.find("ABI v1") != std::string::npos);
}

}  // namespace

extern "C++" int main() {
  test_rfc8439_chacha20_and_poly1305();
  test_ssh_encrypted_transport_and_ed25519_auth();
  test_live_stdio_mcp_and_lsp_bridge();
  test_ecosystem_c_abi_and_ipc_host();
  return ::pchat::test::finish("m22_m23");
}
