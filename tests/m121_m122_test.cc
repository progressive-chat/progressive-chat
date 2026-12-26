// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 121 + Milestone 122 (69th Headless C++26 CTest Suite):
//   * M121: Live OS PTY / Win32 Pipe Executor (`run_pty_command`, POSIX posix_openpt/fork +
//           Win32 CreatePipe/CreateProcessA + Sandbox fallback), dynamic `vt100_screen::resize`,
//           Cordis-guarded `/term exec <cmd>` & `/term resize <cols> <rows>`
//   * M122: Pure C++26 STUN (RFC 5389 Binding + XOR-MAPPED-ADDRESS + FINGERPRINT CRC32),
//           RTP v2 + 80-bit HMAC-SHA256 SRTP AEAD bound to MatrixRTC `media_encryption_key`,
//           64-bit Sliding-Window Anti-Replay Filter with 16-bit wrap-around, Adaptive Jitter
//           Buffer, Live Loopback UDP Media Pump (`/call media-test`), `/doctor`, and C ABI
//           (`pchat_ios_media_plane_json`, `pchat_ios_term_mux_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m121_m122;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.agent.harness;
import pchat.agent.remote;
import pchat.proto.matrix.rtc;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // -------------------------------------------------------------------------
  // 1. M121: Live OS PTY + Dynamic VT100 Screen Resize + Cordis-Guarded /term exec
  // -------------------------------------------------------------------------
  {
    agent::remote::vt100_screen scr(80, 24);
    scr.feed("\x1b[1;32mLIVE_PTY\x1b[0m");
    PCHAT_EXPECT(scr.cols() == 80u && scr.rows() == 24u);
    PCHAT_EXPECT(scr.row_text(0) == "LIVE_PTY");
    scr.resize(120, 40);
    PCHAT_EXPECT(scr.cols() == 120u && scr.rows() == 40u);
    PCHAT_EXPECT(scr.row_text(0) == "LIVE_PTY");
    scr.resize(20, 6);
    PCHAT_EXPECT(scr.cols() == 20u && scr.rows() == 6u);
    PCHAT_EXPECT(scr.row_text(0) == "LIVE_PTY");
  }

  const std::filesystem::path ws =
      std::filesystem::temp_directory_path() / "pchat_m121_m122_ws";
  std::error_code ec;
  std::filesystem::remove_all(ws, ec);
  std::filesystem::create_directories(ws, ec);

  {
    const std::string_view bk = agent::remote::pty_backend_kind();
    PCHAT_EXPECT(bk == "posix-pty" || bk == "win32-pipe" || bk == "sandbox-pty");
    const auto direct = agent::remote::run_pty_command("echo PCHAT_M121_DIRECT_OK", ws, 90, 28, 3000);
    PCHAT_EXPECT(direct.ok && direct.exit_code == 0 && !direct.timed_out);
    PCHAT_EXPECT(direct.output.find("PCHAT_M121_DIRECT_OK") != std::string::npos);
    PCHAT_EXPECT(direct.cols == 90u && direct.rows == 28u);
#if defined(__linux__) || defined(_WIN32)
    PCHAT_EXPECT(direct.live_os_pty);
#endif
  }

  // -------------------------------------------------------------------------
  // 2. M122: STUN (RFC 5389) + RTP/SRTP AEAD + Replay Window + Jitter + Live UDP Pump
  // -------------------------------------------------------------------------
  {
    const proto::matrix::rtc::stun_tx_id tx = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    const auto req = proto::matrix::rtc::build_stun_binding_request(tx, "ProgressiveChat/M122");
    const auto preq = proto::matrix::rtc::parse_stun_message(req);
    PCHAT_EXPECT(preq.has_value() && preq->msg_type == proto::matrix::rtc::kStunBindingRequest);
    PCHAT_EXPECT(preq->tx_id == tx && preq->software == "ProgressiveChat/M122");
    PCHAT_EXPECT(preq->has_fingerprint && preq->fingerprint_valid);

    const auto resp =
        proto::matrix::rtc::build_stun_binding_response(tx, {203, 0, 113, 42}, 54321u);
    const auto presp = proto::matrix::rtc::parse_stun_message(resp);
    PCHAT_EXPECT(presp.has_value() && presp->msg_type == proto::matrix::rtc::kStunBindingSuccess);
    PCHAT_EXPECT(presp->has_xor_mapped && presp->xor_mapped_ip == "203.0.113.42" &&
                 presp->xor_mapped_port == 54321u && presp->fingerprint_valid);

    // Tampered STUN fingerprint must be rejected
    auto bad_resp = resp;
    bad_resp.back() ^= 0xFFu;
    PCHAT_EXPECT(!proto::matrix::rtc::parse_stun_message(bad_resp).has_value());
  }

  {
    const auto k0 = proto::matrix::rtc::generate_media_key(0, 1000);
    const auto k1 = proto::matrix::rtc::ratchet_media_key(k0, 2000);

    proto::matrix::rtc::rtp_header hdr{};
    hdr.seq = 42;
    hdr.timestamp = 96000;
    hdr.marker = true;
    hdr.ssrc = 0x11223344u;
    const std::string msg = "Hello-MatrixRTC-SRTP-M122";
    const std::span<const std::uint8_t> sp(reinterpret_cast<const std::uint8_t *>(msg.data()),
                                           msg.size());

    const auto protected_pkt = proto::matrix::rtc::srtp_protect(hdr, sp, k0);
    const auto dec = proto::matrix::rtc::srtp_unprotect(protected_pkt, k0);
    PCHAT_EXPECT(dec.has_value() && dec->header.seq == 42u && dec->header.marker &&
                 dec->header.ssrc == 0x11223344u && dec->key_index == 0u);
    PCHAT_EXPECT(std::string(dec->payload.begin(), dec->payload.end()) == msg);

    // Wrong epoch key must fail authentication
    PCHAT_EXPECT(!proto::matrix::rtc::srtp_unprotect(protected_pkt, k1).has_value());

    // Tampered payload byte must fail authentication
    auto bad_pkt = protected_pkt;
    bad_pkt[proto::matrix::rtc::kRtpHeaderBytes + 2u] ^= 0x01u;
    PCHAT_EXPECT(!proto::matrix::rtc::srtp_unprotect(bad_pkt, k0).has_value());

    // 64-bit sliding-window anti-replay with 16-bit sequence wrap-around
    proto::matrix::rtc::srtp_replay_window rw;
    PCHAT_EXPECT(rw.check_and_accept(65534u));
    PCHAT_EXPECT(rw.check_and_accept(65535u));
    PCHAT_EXPECT(rw.check_and_accept(0u));
    PCHAT_EXPECT(rw.check_and_accept(1u));
    PCHAT_EXPECT(!rw.check_and_accept(65535u));  // duplicate replay
    PCHAT_EXPECT(!rw.check_and_accept(0u));      // duplicate replay
    PCHAT_EXPECT(rw.check_and_accept(100u));     // jump forward
    PCHAT_EXPECT(!rw.check_and_accept(1u));      // too old (> 64 behind)
    PCHAT_EXPECT(rw.replayed() == 2u && rw.too_old() == 1u && rw.accepted() == 5u);

    // Jitter buffer reordering + loss accounting
    proto::matrix::rtc::rtp_jitter_buffer jb;
    auto mk = [](std::uint16_t s) {
      proto::matrix::rtc::rtp_packet p;
      p.header.seq = s;
      return p;
    };
    jb.push(mk(10));
    jb.push(mk(13));
    jb.push(mk(11));  // out-of-order relative to 13
    const auto drained = jb.drain_ordered();
    PCHAT_EXPECT(drained.size() == 3u && drained[0].header.seq == 10u &&
                 drained[1].header.seq == 11u && drained[2].header.seq == 13u);
    PCHAT_EXPECT(jb.reordered_count() == 1u && jb.lost_count() == 1u);

    // Full live UDP loopback media pump (STUN + SRTP + Reorder + Replay + Tamper)
    const auto lrep = proto::matrix::rtc::run_loopback_media_test(k0, 8);
    PCHAT_EXPECT(lrep.ok && lrep.stun_ok && lrep.frames_verified == 8u);
    PCHAT_EXPECT(lrep.tampered_rejected == 1u && lrep.replays_rejected == 1u &&
                 lrep.reordered_recovered >= 1u);
    PCHAT_EXPECT(!lrep.mapped_address.empty() && lrep.mapped_port > 0u);
  }

  // -------------------------------------------------------------------------
  // 3. Slash Commands (`/term resize`, `/term exec`, `/call media-test`), `/doctor` & C ABI
  // -------------------------------------------------------------------------
  core::chat_store store;
  const core::room_id agent_rid{"agent:pchat-core"};
  {
    core::room_summary rs;
    rs.id = agent_rid;
    rs.protocol = core::protocol_kind::agent;
    rs.name = "Agent Core";
    store.rooms.push_back(std::move(rs));
    store.active_room = agent_rid;
  }

  wm::workspace_manager wm_mgr;
  wm_mgr.apply_chat_preset(agent_rid.value);
  runtime::runtime_state rt;
  rt.executor.set_workspace(ws);
  rt.ensure_cordis_defaults();
  runtime::live_worker worker;

  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/term new pty1 local", agent_rid, store, rt, worker, &wm_mgr)
                   .message.find("Created VT100 terminal session 'pty1'") != std::string::npos);
  const auto rsz = runtime::handle_slash_command(
      "/term resize 100 32", agent_rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(rsz.handled && rsz.message.find("100x32") != std::string::npos);

  // Cordis default policy must require HITL approval before executing OS shell PTY command
  const auto ex_hitl = runtime::handle_slash_command(
      "/term exec echo M121_EXEC_OK", agent_rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(ex_hitl.handled && ex_hitl.message.find("requires confirmation") != std::string::npos);

  // Approve sandboxed execution and verify real output lands in VT100 screen grid
  rt.agent_cfg.approvals = agent::approval_policy::full_auto_sandboxed;
  const auto ex_ok = runtime::handle_slash_command(
      "/term exec echo M121_EXEC_OK", agent_rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(ex_ok.handled && ex_ok.message.find("exit=0") != std::string::npos);
  const auto scr_cmd =
      runtime::handle_slash_command("/term screen", agent_rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(scr_cmd.handled && scr_cmd.message.find("M121_EXEC_OK") != std::string::npos);

  // Live MatrixRTC/Jingle STUN + SRTP Media Plane slash command
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/call offer video", agent_rid, store, rt, worker, &wm_mgr)
                   .handled);
  const auto mt = runtime::handle_slash_command(
      "/call media-test 8", agent_rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(mt.handled && mt.message.find("VERIFIED") != std::string::npos &&
               mt.message.find("SRTP=8/8") != std::string::npos &&
               mt.message.find("tampered_blocked=1") != std::string::npos &&
               mt.message.find("replays_blocked=1") != std::string::npos);

  // /doctor telemetry, `/` autocomplete & Native C ABI
  const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
  PCHAT_EXPECT(doc.find("\"pty_backend\":") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"term_mux_commands\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"rtc_stun_ok\":true") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"rtc_srtp_verified\":8") != std::string::npos);

  const auto ac_term = core::autocomplete::complete_composer_input("/ter", store, &agent_rid, {}, 8);
  PCHAT_EXPECT(!ac_term.items.empty() &&
               ac_term.items.front().detail.find("exec|resize") != std::string::npos);

  pchat_ios_engine_init();
  const std::string mp_json = pchat_ios_media_plane_json();
  PCHAT_EXPECT(mp_json.find("\"ok\":true") != std::string::npos &&
               mp_json.find("\"stun_ok\":true") != std::string::npos &&
               mp_json.find("\"frames_verified\":6") != std::string::npos);
  const std::string tm_json = pchat_ios_term_mux_json();
  PCHAT_EXPECT(tm_json.find("\"pty_backend\":") != std::string::npos &&
               tm_json.find("\"commands_executed\":") != std::string::npos);
  const std::string tab4 = pchat_ios_inspector_tab_text(4);
  PCHAT_EXPECT(tab4.find("Media Plane (STUN+SRTP):") != std::string::npos &&
               tab4.find("VT100 Terminal Mux:") != std::string::npos);

  std::filesystem::remove_all(ws, ec);
  worker.stop();
  return pchat::test::finish("m121_m122");
}
