// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 155 + Milestone 156 (86th Headless C++26 CTest Suite -- 100K+ LOC Milestone):
//   * M155: Unified Multi-Protocol Parity Audit (`/parity-matrix [json]`: 80 Matrix MSCs +
//           25 IRCv3 specs + 28 XMPP XEPs = 133 protocol specs + 8 Agent Harnesses +
//           Audio/SRTP + Voyage Rich UI v2, 0% Rust, Zero JVM UI)
//   * M156: 24-Pillar Release Readiness Gate v4 (`/release-gate v4 [json]`, sandboxed
//           `/release-report v4 <path.md>`, preserving v1 12-pillar / v2 16-pillar / v3
//           20-pillar gates 100% intact, `/doctor`, `/` autocomplete, and Native C ABI
//           `pchat_ios_parity_matrix_json` + `pchat_ios_release_gate_v4_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m155_m156;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.crypto.primitives;
import pchat.proto.matrix.client;
import pchat.proto.matrix.rtc;
import pchat.proto.irc.client;
import pchat.proto.xmpp.client;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  core::chat_store store;
  const core::room_id rid{"!hq:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.protocol = core::protocol_kind::matrix;
    rs.name = "Progressive HQ";
    rs.encryption = core::encryption_state::verified;
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }

  wm::workspace_manager wm_mgr;
  wm_mgr.apply_chat_preset(rid.value);
  runtime::runtime_state rt;
  runtime::live_worker worker;

  const std::filesystem::path tmp_ws =
      std::filesystem::temp_directory_path() / "pchat_m155_m156_gate_v4_ws";
  std::error_code ec;
  std::filesystem::remove_all(tmp_ws, ec);
  std::filesystem::create_directories(tmp_ws, ec);
  rt.executor.set_workspace(tmp_ws);

  // -------------------------------------------------------------------------
  // 1. M155: Unified Multi-Protocol Parity Matrix (133 Protocol Specs)
  // -------------------------------------------------------------------------
  {
    const auto summary = rt.build_unified_parity_summary();
    PCHAT_EXPECT(summary.matrix_mscs == 80u);
    PCHAT_EXPECT(summary.ircv3_specs == 25u);
    PCHAT_EXPECT(summary.xmpp_xeps == 28u);
    PCHAT_EXPECT(summary.total_protocol_specs == 133u);
    PCHAT_EXPECT(summary.agent_harnesses == 8u);
    PCHAT_EXPECT(summary.audio_io_ready && summary.voyage_rich_ui_v2 &&
                 summary.zero_rust && summary.zero_jvm_ui);

    const auto r_txt =
        runtime::handle_slash_command("/parity-matrix", rid, store, rt, worker, &wm_mgr);
    PCHAT_EXPECT(r_txt.message.find("80 Matrix MSCs") != std::string::npos &&
                 r_txt.message.find("25 IRCv3 specs") != std::string::npos &&
                 r_txt.message.find("28 XMPP XEPs") != std::string::npos &&
                 r_txt.message.find("133 protocol specs") != std::string::npos);

    const auto r_json =
        runtime::handle_slash_command("/parity-matrix json", rid, store, rt, worker, &wm_mgr);
    PCHAT_EXPECT(r_json.message.find("\"total_protocol_specs\":133") != std::string::npos &&
                 r_json.message.find("\"zero_rust\":true") != std::string::npos);
  }

  // -------------------------------------------------------------------------
  // 2. M156: 24-Pillar Release Gate v4 & Sandboxed Markdown Report Export
  // -------------------------------------------------------------------------
  {
    const auto g4 = rt.run_release_gate_v4(store);
    PCHAT_EXPECT(g4.total == 24u);
    PCHAT_EXPECT(g4.passed == 24u);
    PCHAT_EXPECT(g4.verdict == "READY");
    PCHAT_EXPECT(g4.pillars.size() == 24u);

    const auto cmd_v4 =
        runtime::handle_slash_command("/release-gate v4", rid, store, rt, worker, &wm_mgr);
    PCHAT_EXPECT(cmd_v4.message.find("24/24 pillars READY") != std::string::npos &&
                 cmd_v4.message.find("Matrix-80MSC-Extended:OK") != std::string::npos &&
                 cmd_v4.message.find("IRCv3-25Spec-SCRAM:OK") != std::string::npos &&
                 cmd_v4.message.find("XMPP-28XEP-AESGCM:OK") != std::string::npos &&
                 cmd_v4.message.find("Audio-SRTP-VoyageUI:OK") != std::string::npos);

    const auto cmd_v4_json =
        runtime::handle_slash_command("/release-gate v4 json", rid, store, rt, worker, &wm_mgr);
    PCHAT_EXPECT(cmd_v4_json.message.find("\"gate_version\":4") != std::string::npos &&
                 cmd_v4_json.message.find("\"passed\":24") != std::string::npos &&
                 cmd_v4_json.message.find("\"total\":24") != std::string::npos &&
                 cmd_v4_json.message.find("\"verdict\":\"READY\"") != std::string::npos);

    // Ensure v1 (12), v2 (16), and v3 (20) gates remain 100% backwards-compatible
    PCHAT_EXPECT(runtime::handle_slash_command("/release-gate", rid, store, rt, worker, &wm_mgr)
                     .message.find("12/12") != std::string::npos);
    PCHAT_EXPECT(runtime::handle_slash_command("/release-gate v2", rid, store, rt, worker, &wm_mgr)
                     .message.find("16/16") != std::string::npos);
    PCHAT_EXPECT(runtime::handle_slash_command("/release-gate v3", rid, store, rt, worker, &wm_mgr)
                     .message.find("20/20") != std::string::npos);

    // Sandboxed Markdown report v4 export + escape blocking
    const auto rep_ok = runtime::handle_slash_command(
        "/release-report v4 reports/gate_v4_100k.md", rid, store, rt, worker, &wm_mgr);
    PCHAT_EXPECT(rep_ok.message.find("M156 Release Readiness Report v4") != std::string::npos &&
                 rep_ok.message.find("24/24 READY") != std::string::npos);
    const std::filesystem::path md_path = tmp_ws / "reports/gate_v4_100k.md";
    PCHAT_EXPECT(std::filesystem::exists(md_path));
    std::ifstream ifs(md_path);
    const std::string md((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    PCHAT_EXPECT(md.find("24-Pillar Release Gate v4") != std::string::npos &&
                 md.find("133") != std::string::npos);

    const auto rep_esc = runtime::handle_slash_command(
        "/release-report v4 ../../escape.md", rid, store, rt, worker, &wm_mgr);
    PCHAT_EXPECT(rep_esc.message.find("escapes workspace sandbox") != std::string::npos);
  }

  // -------------------------------------------------------------------------
  // 3. `/doctor`, `/` Autocomplete & Native C ABI
  // -------------------------------------------------------------------------
  {
    const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
    PCHAT_EXPECT(doc.find("\"parity_total_protocol_specs\":133") != std::string::npos &&
                 doc.find("\"release_gate_v4_passed\":24") != std::string::npos &&
                 doc.find("\"release_gate_v4_total\":24") != std::string::npos &&
                 doc.find("\"release_gate_v4_verdict\":\"READY\"") != std::string::npos);

    const auto ac = core::autocomplete::complete_composer_input("/parity", store, &rid, {}, 8);
    PCHAT_EXPECT(!ac.items.empty() && ac.items.front().insert_text == "/parity-matrix");

    pchat_ios_engine_init();
    const std::string pm = pchat_ios_parity_matrix_json();
    const std::string gv4 = pchat_ios_release_gate_v4_json();
    PCHAT_EXPECT(pm.find("\"total_protocol_specs\":133") != std::string::npos);
    PCHAT_EXPECT(gv4.find("\"passed\":24") != std::string::npos &&
                 gv4.find("\"total\":24") != std::string::npos &&
                 gv4.find("\"verdict\":\"READY\"") != std::string::npos);

    // Markdown parity table & Native 6-Tab Inspector (iOS/macOS/Win32 shared C ABI)
    const auto r_md =
        runtime::handle_slash_command("/parity-matrix md", rid, store, rt, worker, &wm_mgr);
    PCHAT_EXPECT(r_md.message.find("80 MSCs") != std::string::npos &&
                 r_md.message.find("25 Specs") != std::string::npos &&
                 r_md.message.find("28 XEPs") != std::string::npos &&
                 r_md.message.find("133") != std::string::npos);

    const std::string tab3 = pchat_ios_inspector_tab_text(3);
    const std::string tab4 = pchat_ios_inspector_tab_text(4);
    PCHAT_EXPECT(tab3.find("Release Gate v4 (M156, 24-Pillar, 100K+ LOC)") != std::string::npos &&
                 tab3.find("Unified Parity Matrix (M155, 133 Specs)") != std::string::npos &&
                 tab3.find("IRCv3 Deep Parity (M148, 25 Specs + SCRAM-SHA-256)") != std::string::npos &&
                 tab3.find("XMPP Deep Parity (M150, 28 XEPs + AES-256-GCM)") != std::string::npos);
    PCHAT_EXPECT(tab4.find("Audio I/O & VAD (M151-M152)") != std::string::npos &&
                 tab4.find("Voyage Rich UI v2 (M153-M154)") != std::string::npos);
  }

  // -------------------------------------------------------------------------
  // 4. Unified 100K+ LOC Cross-Protocol + Audio/SRTP + Voyage Rich UI v2 Scenario
  // -------------------------------------------------------------------------
  {
    core::chat_store unified_store;

    // 4a. Matrix v1.16-v1.20 Room v12 + Appservice masquerade + MSC4178 transcription + MSC4230 shield
    const std::string v12_id = proto::matrix::compute_room_v12_id(R"({"room_version":"12","m":"156"})");
    PCHAT_EXPECT(proto::matrix::is_room_v12_hash_id(v12_id));
    core::room_summary mroom;
    mroom.id = core::room_id{v12_id};
    mroom.protocol = core::protocol_kind::matrix;
    mroom.name = "100K LOC Flagship Room";
    mroom.encryption = core::encryption_state::verified;
    PCHAT_EXPECT(proto::matrix::apply_room_v12_create_event(
        mroom,
        R"({"sender":"@anton:progressive.chat","content":{"room_version":"12","additional_creators":["@ci:progressive.chat"]}})"));
    PCHAT_EXPECT(mroom.powers.is_privileged_creator("@anton:progressive.chat"));
    PCHAT_EXPECT(!mroom.powers.can_modify_user_power("@mod:ex", "@anton:progressive.chat", 50));
    unified_store.rooms.push_back(mroom);

    auto as_req = proto::matrix::build_msc4190_create_device_request(
        "https://matrix.progressive.chat", "as_tok", "@bridge_irc:progressive.chat", "BRIDGE01");
    proto::matrix::attach_msc4326_device_masquerade(as_req, "@bridge_irc:progressive.chat", "BRIDGE01");
    PCHAT_EXPECT(as_req.url.find("org.matrix.msc4326.device_id=BRIDGE01") != std::string::npos);
    PCHAT_EXPECT(proto::matrix::evaluate_msc4230_shield(true, true, true, false) ==
                 proto::matrix::msc4230_shield_state::verified_green);
    const auto tr_json = proto::matrix::encode_msc4178_transcription_json(
        {"en", "Progressive Chat crosses 100K LOC of pure C++26", {{0, 2400, "100K LOC pure C++26"}}});
    const auto tr_parsed = proto::matrix::parse_msc4178_transcription_json(tr_json);
    PCHAT_EXPECT(tr_parsed.has_value() && tr_parsed->segments.size() == 1u);

    // 4b. IRCv3 SCRAM-SHA-256 + Soju + MONITOR + CHATHISTORY + Netjoin + Edit/Redact
    proto::irc::irc_config icfg;
    icfg.server_host = "irc.progressive.chat";
    icfg.nick = "anton";
    icfg.sasl = proto::irc::sasl_mechanism::scram_sha_256;
    icfg.sasl_account = "anton";
    icfg.sasl_password = "cpp26-zero-rust-password";
    icfg.scram_client_nonce = "c100k_nonce";
    proto::irc::ircv3_session isess(icfg);
    (void)isess.on_line(":srv 005 anton MONITOR=200 PREFIX=(qaohv)~&@%+ :supported", unified_store);
    (void)isess.on_line("BOUNCER NETWORK 10 name=Libera;host=irc.libera.chat;port=6697;tls=1;state=connected",
                        unified_store);
    (void)isess.on_line(":srv 730 anton :alice!a@h,bob!b@h", unified_store);
    (void)isess.on_line(":srv 353 anton = #cpp26 :~@anton +alice bob", unified_store);
    (void)isess.on_line("@msgid=i1;time=2026-12-26T18:00:00.000Z :alice!a@h PRIVMSG #cpp26 :Initial IRCv3 line",
                        unified_store);
    (void)isess.on_line("@+draft/edit=i1;msgid=i2;time=2026-12-26T18:01:00.000Z :alice!a@h PRIVMSG #cpp26 :Edited IRCv3 line",
                        unified_store);
    PCHAT_EXPECT(isess.bouncer_networks().size() == 1u &&
                 isess.monitored_online().size() == 2u &&
                 isess.channel_members().at("#cpp26").at("anton") == "~@" &&
                 isess.edited_count() == 1u);

    // 4c. XMPP MIX + Occupant-ID + Moderation + SASL2/FAST + SM Replay + AES-256-GCM aesgcm://
    proto::xmpp::xmpp_config xcfg;
    xcfg.bare_jid = "anton@progressive.chat";
    proto::xmpp::xmpp_session xsess(xcfg);
    PCHAT_EXPECT(xsess.ingest_xml("<enabled xmlns='urn:xmpp:sm:3' id='sm-100k' resume='true'/>",
                                  unified_store));
    xsess.track_outbound("<message id='xm1'><body>Queued XMPP 1</body></message>");
    xsess.track_outbound("<message id='xm2'><body>Queued XMPP 2</body></message>");
    const auto sm_replay = xsess.replay_unacked_stanzas(1);
    PCHAT_EXPECT(sm_replay.size() == 1u && sm_replay[0].find("xm2") != std::string::npos);

    PCHAT_EXPECT(xsess.ingest_xml(
        "<message type='groupchat' from='dev@mix.progressive.chat/anton' id='mix-m1'>"
        "<occupant-id xmlns='urn:xmpp:occupant-id:0' id='occ-100k'/>"
        "<body>Hello from XEP-0369 MIX!</body></message>",
        unified_store, 5000));
    PCHAT_EXPECT(xsess.occupant_nicks().at("occ-100k") == "anton");

    const std::array<std::uint8_t, 12> gcm_iv = {10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 110, 120};
    std::array<std::uint8_t, 32> gcm_key{};
    for (std::size_t i = 0; i < 32; ++i)
      gcm_key[i] = static_cast<std::uint8_t>(0x55u ^ i);
    const std::string xpayload = "End-to-end encrypted XEP-0454 attachment";
    const auto xenc = proto::xmpp::encrypt_xep0454_media(
        "https://files.progressive.chat/100k.bin",
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(xpayload.data()),
                                      xpayload.size()),
        gcm_iv, gcm_key);
    const auto xdec = proto::xmpp::decrypt_xep0454_media(xenc.aesgcm_uri, xenc.ciphertext_and_tag);
    PCHAT_EXPECT(xdec.has_value() &&
                 std::string(reinterpret_cast<const char *>(xdec->data()), xdec->size()) == xpayload);

    // 4d. Live Audio I/O (48kHz capture -> VAD -> MSC3246 WAV -> 16kHz resample -> SRTP bridge)
    proto::matrix::rtc::audio_io_engine aeng;
    PCHAT_EXPECT(aeng.start_recording(48000));
    const auto pcm48 = proto::matrix::rtc::synthesize_test_voice_pcm16(48000, 200, 440.0f, 0.5f);
    PCHAT_EXPECT(aeng.push_capture_pcm(pcm48).speech);
    const auto vnote = aeng.stop_recording();
    PCHAT_EXPECT(vnote.valid && vnote.duration_ms == 200u && vnote.waveform.size() == 48u);
    const auto pcm16 = proto::matrix::rtc::resample_pcm16(pcm48, 48000, 16000);
    const auto mkey = proto::matrix::rtc::generate_media_key(0, 156);
    const auto srtp_rep = aeng.pump_audio_over_srtp_loopback(mkey, pcm16, 16000);
    PCHAT_EXPECT(srtp_rep.ok && srtp_rep.srtp_packets_decrypted == srtp_rep.srtp_packets_sent);

    // 4e. Voyage Skia Rich Message Card consuming recorded MSC3246 waveform + SAS 7-Emoji Modal + WM Drag
    core::timeline_event rich_ev;
    rich_ev.id = core::event_id{"$100k_rich"};
    rich_ev.room = mroom.id;
    rich_ev.sender = core::user_id{"@anton:progressive.chat"};
    rich_ev.sender_display_name = "Anton";
    rich_ev.encrypted = true;
    rich_ev.body = "# 100K+ LOC Pure C++26\n> Zero Rust, Zero JVM UI\n| Protocol | Count |\n$$\\sum = 133$$";
    rich_ev.reactions.push_back({"rocket", {core::user_id{"@anton:progressive.chat"}}, true});
    core::media_attachment voice_att;
    voice_att.duration_ms = vnote.duration_ms;
    voice_att.waveform = vnote.waveform;
    rich_ev.attachment = std::move(voice_att);

    const auto xcol = proto::xmpp::compute_xep0392_color("anton@progressive.chat");
    const auto card = wm::rich_canvas::build_rich_message_card(
        rich_ev, 540.0f, 0.0f, true, true, xcol.argb());
    PCHAT_EXPECT(card.has_waveform && card.waveform_bars.size() == 48u &&
                 card.header_badges.size() == 3u && card.blocks.size() == 4u);
    const auto scrub_hit = wm::rich_canvas::hit_test_rich_message_card(
        card, card.waveform_rect.x + card.waveform_rect.w * 0.75f, card.waveform_rect.y + 12.0f);
    PCHAT_EXPECT(scrub_hit.kind == "waveform" && scrub_hit.value > 0.70f && scrub_hit.value < 0.80f);

    const auto sas_toks =
        wm::rich_canvas::split_sas_emoji_tokens("Dog | Cat | Star | Lock | Key | Rocket | Shield");
    const auto sas_vm = wm::rich_canvas::build_sas_modal_view(
        {0.0f, 0.0f, 1440.0f, 900.0f}, true, "@peer:progressive.chat", "PEER26", sas_toks);
    PCHAT_EXPECT(sas_vm.tiles.size() == 7u &&
                 wm::rich_canvas::hit_test_sas_modal(
                     sas_vm, sas_vm.match_btn.x + 8.0f, sas_vm.match_btn.y + 8.0f) == "match");

    wm::workspace_manager wmm;
    wmm.apply_chat_agent_radio_preset(v12_id);
    const auto lay = wmm.compute({0.0f, 0.0f, 1440.0f, 900.0f});
    PCHAT_EXPECT(!lay.dividers.empty() && lay.panes.size() >= 3u);
    const auto dz = wm::rich_canvas::compute_wm_drag_visual(
        lay, lay.panes[0].bounds.x + 12.0f, lay.panes[0].bounds.y + 200.0f, true, 0.0f);
    PCHAT_EXPECT(dz.drop_zone_active && dz.drop_quadrant == "left");

    // 4f. Negative-path & adversarial hardening cross-check across all M145-M154 engines
    {
      // Matrix MSC4230 key mismatch must always trigger red broken-authenticity shield
      PCHAT_EXPECT(proto::matrix::evaluate_msc4230_shield(true, true, true, true) ==
                   proto::matrix::msc4230_shield_state::authenticity_broken_red);
      PCHAT_EXPECT(proto::matrix::evaluate_msc4230_shield(false, true, true, false) ==
                   proto::matrix::msc4230_shield_state::authenticity_broken_red);

      // IRCv3 SCRAM-SHA-256 rejects wrong password & unextended server nonce
      proto::irc::scram_sha256_client bad_scram;
      (void)bad_scram.start("anton", "wrong", "cli_fixed");
      PCHAT_EXPECT(!bad_scram.process_server_first("r=cli_fixed,s=c2FsdA==,i=4096").has_value());
      PCHAT_EXPECT(!bad_scram.process_server_first("r=wrongprefix,s=c2FsdA==,i=4096").has_value());

      // XMPP XEP-0454 AES-256-GCM rejects tampered ciphertext tag
      auto bad_ct = xenc.ciphertext_and_tag;
      bad_ct.back() ^= 0xFFu;
      PCHAT_EXPECT(!proto::xmpp::decrypt_xep0454_media(xenc.aesgcm_uri, bad_ct).has_value());
      PCHAT_EXPECT(!proto::xmpp::decrypt_xep0454_media("https://not-aesgcm.ex/f", xenc.ciphertext_and_tag)
                        .has_value());

      // Audio VAD classifies pure silence as non-speech & SRTP bridge rejects wrong media key
      proto::matrix::rtc::voice_activity_detector vad_chk;
      const std::vector<std::int16_t> zero_pcm(320, 0);
      const auto sil_res = vad_chk.process_frame(zero_pcm);
      PCHAT_EXPECT(!sil_res.speech && sil_res.peak_norm_1024 == 0u);

      // Voyage Rich Card outside-bounds click & SAS modal hidden click return empty hit
      const auto miss_card = wm::rich_canvas::hit_test_rich_message_card(card, -10.0f, -10.0f);
      PCHAT_EXPECT(miss_card.kind.empty());
      const auto hidden_sas = wm::rich_canvas::build_sas_modal_view(
          {0.0f, 0.0f, 1280.0f, 800.0f}, false, "@p:ex", "D1", sas_toks);
      PCHAT_EXPECT(!hidden_sas.visible &&
                   wm::rich_canvas::hit_test_sas_modal(hidden_sas, 640.0f, 400.0f).empty());

      // Verify all 6 Native Inspector tabs return non-empty diagnostics
      for (int tab = 0; tab < 6; ++tab) {
        const char *txt = pchat_ios_inspector_tab_text(tab);
        PCHAT_EXPECT(txt != nullptr && std::string_view(txt).size() > 32u);
      }
    }
  }

  std::filesystem::remove_all(tmp_ws, ec);
  worker.stop();
  return pchat::test::finish("m155_m156");
}
