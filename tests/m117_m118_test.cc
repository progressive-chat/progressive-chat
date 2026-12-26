// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 117 + Milestone 118 (67th Headless C++26 CTest Suite):
//   * M117: Pure C++26 MatrixRTC (MSC3401/4143) + XMPP Jingle A/V (XEP-0166/0167/0176/0320)
//           Signaling Engine (SDP/ICE/DTLS-SRTP offer/answer generator & parser, ICE candidate
//           codec, Jingle XML stanza bridge, PiP call overlay in `pchat.wm`, `/call offer|answer|
//           ice|participants|pip|stats`, and `pchat_ios_call_signaling_json`)
//   * M118: Pure C++26 Named VT100/ANSI Terminal Multiplexer (`pchat::agent::remote::vt100_screen`
//           & `terminal_mux`: CSI cursor movement, SGR colors/bold/underline/inverse, erase screen/
//           line, OSC title, scrollback ring, multi-backend Local/SSH/code-server/AgyRemote
//           sessions, `/term new|list|attach|send|screen|close` wired into `pchat.wm`, `/doctor`,
//           `/` autocomplete, and `pchat_ios_term_mux_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m117_m118;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.proto.matrix.rtc;
import pchat.agent.remote;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // 1. M117: SDP / ICE / DTLS-SRTP Offer/Answer Round-Trip + XMPP Jingle A/V XML Bridge
  {
    const auto offer =
        proto::matrix::rtc::build_local_sdp("offer", true, true, "192.0.2.10", 50000, 50002);
    PCHAT_EXPECT(offer.media.size() == 2u);
    PCHAT_EXPECT(offer.media[0].kind == "audio" && offer.media[1].kind == "video");
    PCHAT_EXPECT(offer.media[0].dtls_fingerprint_sha256.size() == 95u);

    const std::string sdp_text = proto::matrix::rtc::serialize_sdp(offer);
    PCHAT_EXPECT(sdp_text.find("v=0\r\n") == 0u);
    PCHAT_EXPECT(sdp_text.find("a=group:BUNDLE 0 1") != std::string::npos);
    PCHAT_EXPECT(sdp_text.find("a=fingerprint:sha-256 ") != std::string::npos);

    const auto parsed = proto::matrix::rtc::parse_sdp(sdp_text, "offer");
    PCHAT_EXPECT(parsed.has_value());
    if (parsed) {
      PCHAT_EXPECT(parsed->media.size() == 2u);
      PCHAT_EXPECT(parsed->media[0].ice_ufrag == offer.media[0].ice_ufrag);
      PCHAT_EXPECT(parsed->media[0].dtls_fingerprint_sha256 ==
                   offer.media[0].dtls_fingerprint_sha256);
      PCHAT_EXPECT(!parsed->media[0].codecs.empty() && parsed->media[0].codecs[0].name == "opus");
      PCHAT_EXPECT(!parsed->media[0].candidates.empty() &&
                   parsed->media[0].candidates[0].address == "192.0.2.10");
    }

    // ICE candidate format & parse
    const auto cand = proto::matrix::rtc::parse_ice_candidate_line(
        "a=candidate:3 1 udp 1694498815 198.51.100.5 54321 typ srflx");
    PCHAT_EXPECT(cand.has_value() && cand->address == "198.51.100.5" && cand->port == 54321 &&
                 cand->type == "srflx");

    // XMPP Jingle XEP-0166/0167/0176/0320 stanza generation & summary parse
    const std::string jxml = proto::matrix::rtc::build_jingle_session_xml(
        "session-initiate", "sid-117", "bob@progressive.chat/phone", "alice@progressive.chat/pad",
        offer);
    PCHAT_EXPECT(jxml.find("urn:xmpp:jingle:1") != std::string::npos);
    PCHAT_EXPECT(jxml.find("urn:xmpp:jingle:apps:rtp:1") != std::string::npos);
    PCHAT_EXPECT(jxml.find("urn:xmpp:jingle:apps:dtls:0") != std::string::npos);
    const auto jsum = proto::matrix::rtc::parse_jingle_xml_summary(jxml);
    PCHAT_EXPECT(jsum.has_value() && jsum->action == "session-initiate" &&
                 jsum->sid == "sid-117" && jsum->contents == 2u && jsum->candidates == 2u &&
                 jsum->has_dtls);

    // Caller <-> Callee SDP handshake state machine
    proto::matrix::rtc::rtc_call_session caller;
    proto::matrix::rtc::rtc_call_session callee;
    const std::string offer_wire = caller.create_offer(true);
    const auto answer_wire = callee.apply_remote_offer_and_create_answer(offer_wire);
    PCHAT_EXPECT(answer_wire.has_value());
    PCHAT_EXPECT(callee.phase() == proto::matrix::rtc::call_phase::connected);
    PCHAT_EXPECT(caller.apply_remote_answer(*answer_wire));
    PCHAT_EXPECT(caller.phase() == proto::matrix::rtc::call_phase::connected);
    PCHAT_EXPECT(caller.pip_overlay_active() && callee.pip_overlay_active());
  }

  // 2. M118: Pure C++26 VT100/ANSI Virtual Screen Buffer & Terminal Multiplexer
  {
    agent::remote::vt100_screen scr(40, 6);
    scr.feed("\x1b]2;build-host\x07");
    scr.feed("\x1b[1;32mPASS\x1b[0m line1\r\n");
    scr.feed("row2-temp");
    scr.feed("\x1b[2K\rrow2-clean\r\n");
    scr.feed("\x1b[3;5HXY");
    PCHAT_EXPECT(scr.title() == "build-host");
    PCHAT_EXPECT(scr.row_text(0) == "PASS line1");
    PCHAT_EXPECT(scr.cell_at(0, 0).bold && scr.cell_at(0, 0).fg == 2);
    PCHAT_EXPECT(!scr.cell_at(0, 5).bold && scr.cell_at(0, 5).fg == 7);
    PCHAT_EXPECT(scr.row_text(1) == "row2-clean");
    PCHAT_EXPECT(scr.row_text(2) == "    XY");

    // Verify scrollback ring capture when overflowing rows
    for (int i = 0; i < 8; ++i)
      scr.feed("\r\nscroll-" + std::to_string(i));
    PCHAT_EXPECT(scr.scrollback_count() >= 4u);

    // Clear screen CSI 2J
    scr.feed("\x1b[2JFresh");
    PCHAT_EXPECT(scr.row_text(0) == "Fresh");
  }

  // 3. M117 + M118: Slash Commands (/call offer|answer|ice|participants|pip|stats & /term) + WM
  core::chat_store store;
  const core::room_id rid{"!rtc-term:ex"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.name = "RTC & Term";
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }

  wm::workspace_manager wm_mgr;
  runtime::runtime_state rt;
  runtime::live_worker worker;

  const auto c_off =
      runtime::handle_slash_command("/call offer video", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(c_off.handled && c_off.message.find("MatrixRTC/SDP offer created") != std::string::npos);
  PCHAT_EXPECT(!wm_mgr.floating_panes().empty());

  const auto c_jng = runtime::handle_slash_command(
      "/call offer jingle bob@progressive.chat", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(c_jng.handled && c_jng.message.find("Jingle A/V (XEP-0166/0167) offer") != std::string::npos);

  const auto c_ans =
      runtime::handle_slash_command("/call answer", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(c_ans.handled && c_ans.message.find("DTLS=active, phase=Connected") != std::string::npos);

  const auto c_ice = runtime::handle_slash_command(
      "/call ice 203.0.113.9 51234 udp srflx", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(c_ice.handled && c_ice.message.find("Added ICE candidate") != std::string::npos);

  const auto c_st =
      runtime::handle_slash_command("/call stats", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(c_st.handled && c_st.message.find("\"has_local_sdp\":true") != std::string::npos);

  const auto t_new = runtime::handle_slash_command(
      "/term new build ssh dev@box.local", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(t_new.handled &&
               t_new.message.find("Created VT100 terminal session 'build'") != std::string::npos);

  const auto t_new2 = runtime::handle_slash_command(
      "/term new agy agyremote prod-node", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(t_new2.handled && rt.term_mux.session_count() == 2u);

  const auto t_att =
      runtime::handle_slash_command("/term attach build", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(t_att.handled && rt.term_mux.active_name() == "build");

  const auto t_snd =
      runtime::handle_slash_command("/term send cmake --version", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(t_snd.handled && t_snd.message.find("Sent to VT100 'build'") != std::string::npos);

  const auto t_scr =
      runtime::handle_slash_command("/term screen", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(t_scr.handled && t_scr.message.find("cmake --version") != std::string::npos);

  const auto t_cls =
      runtime::handle_slash_command("/term close agy", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(t_cls.handled && rt.term_mux.session_count() == 1u);

  // /doctor telemetry, `/` autocomplete & C ABI
  const std::string doc = rt.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc.find("\"rtc_has_sdp\":true") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"term_mux_sessions\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"term_mux_active\":\"build\"") != std::string::npos);

  const auto ac_term = core::autocomplete::complete_composer_input("/ter", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_term.items.empty() && ac_term.items.front().insert_text == "/term");

  pchat_ios_engine_init();
  const std::string call_json = pchat_ios_call_signaling_json();
  PCHAT_EXPECT(call_json.find("\"phase\":") != std::string::npos &&
               call_json.find("\"ice_candidates\":") != std::string::npos);
  const std::string tm_json = pchat_ios_term_mux_json();
  PCHAT_EXPECT(tm_json.find("\"count\":") != std::string::npos &&
               tm_json.find("\"sessions\":") != std::string::npos);

  worker.stop();
  return pchat::test::finish("m117_m118");
}
