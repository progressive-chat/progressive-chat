// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 8 + Milestone 9 test suite:
//   * IRCv3 client state machine (CAP 302 multi-line, SASL PLAIN chunking, STS,
//     server-time ISO-8601, CHATHISTORY & draft/multiline batches, CTCP ACTION,
//     TAGMSG typing/reactions, TOPIC, MARKREAD, PING->PONG)
//   * XMPP client & pure C++26 XEP-0384 OMEMO 2 (SASL2+Bind2, XEP-0198 SM replay,
//     XEP-0313 MAM, XEP-0280 Carbon + OMEMO, XEP-0308 Correction, XEP-0444 Reactions,
//     XEP-0424 Retraction, XEP-0363 HTTP Upload, XEP-0454 aesgcm:// URI codec)
//   * Quasi-WM interactive hit-test/drag/nudge/equalize, narrow mobile collapse,
//     floating PiP lifecycle, and canonical JSON layout save/load roundtrip
//   * Compiled-in Progressive Radio applet (curated stations, ICY metadata,
//     radio-browser.info search request/parser, adaptive wake cadence, slash cmds)
module;
#include "tests.h"

export module pchat.test.m8_m9;

import std;
import pchat.core.types;
import pchat.core.xml;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.crypto.curve25519;
import pchat.net.http;
import pchat.proto.irc;
import pchat.proto.irc.client;
import pchat.proto.xmpp;
import pchat.proto.xmpp.client;
import pchat.wm.layout;
import pchat.applets.radio;
import pchat.runtime.worker;

extern "C++" int main() {
  using namespace pchat;

  // -------------------------------------------------------------------------
  // 1. IRCv3 live client state machine
  // -------------------------------------------------------------------------
  {
    const auto sts = proto::irc::parse_sts_value("port=6697,duration=2592000,preload");
    PCHAT_EXPECT(sts.valid);
    PCHAT_EXPECT(sts.tls_port == 6697u);
    PCHAT_EXPECT(sts.duration_seconds == 2592000);
    PCHAT_EXPECT(sts.preload);

    const core::moment ts_ms = proto::irc::parse_iso8601_ms("2026-12-23T22:00:00.123Z");
    PCHAT_EXPECT(ts_ms > 1'700'000'000'000LL);
    PCHAT_EXPECT((ts_ms % 1000) == 123);

    // 400-byte SASL PLAIN chunking for long credentials
    const std::string long_secret(360, 'A');
    const auto chunks = proto::irc::build_sasl_plain_lines("alice", "alice", long_secret);
    PCHAT_EXPECT(chunks.size() >= 2);
    PCHAT_EXPECT(chunks[0].starts_with("AUTHENTICATE "));
    PCHAT_EXPECT(chunks[0].size() <= 415);

    proto::irc::irc_config cfg;
    cfg.server_host = "irc.libera.chat";
    cfg.nick = "anton";
    cfg.sasl = proto::irc::sasl_mechanism::plain;
    cfg.sasl_account = "anton";
    cfg.sasl_password = "secret";
    cfg.auto_join_channels = {"#progressive"};

    proto::irc::ircv3_session sess(cfg);
    core::chat_store store;

    const auto reg = sess.start_registration();
    PCHAT_EXPECT(reg.size() == 3u);
    PCHAT_EXPECT(reg[0] == "CAP LS 302\r\n");

    const auto pong = sess.on_line("PING :libera.ping", store);
    PCHAT_EXPECT(pong.size() == 1u);
    PCHAT_EXPECT(pong[0] == "PONG :libera.ping\r\n");

    // Multi-line CAP LS 302
    PCHAT_EXPECT(sess.on_line(
                         ":irc.libera.chat CAP * LS * :sasl=PLAIN server-time batch "
                         "sts=port=6697,duration=86400",
                         store)
                     .empty());
    const auto req = sess.on_line(
        ":irc.libera.chat CAP * LS :draft/chathistory draft/multiline message-tags", store);
    PCHAT_EXPECT(req.size() == 1u);
    PCHAT_EXPECT(req[0].starts_with("CAP REQ :"));
    PCHAT_EXPECT(sess.discovered_sts().valid);
    PCHAT_EXPECT(sess.discovered_sts().tls_port == 6697u);

    const auto ack_reply = sess.on_line(
        ":irc.libera.chat CAP * ACK :sasl server-time batch draft/chathistory draft/multiline "
        "message-tags",
        store);
    PCHAT_EXPECT(ack_reply.size() == 1u);
    PCHAT_EXPECT(ack_reply[0] == "AUTHENTICATE PLAIN\r\n");

    const auto auth_payload = sess.on_line("AUTHENTICATE +", store);
    PCHAT_EXPECT(!auth_payload.empty());
    PCHAT_EXPECT(auth_payload[0].starts_with("AUTHENTICATE "));

    const auto sasl_ok =
        sess.on_line(":irc.libera.chat 903 anton :SASL authentication successful", store);
    PCHAT_EXPECT(sess.is_sasl_authenticated());
    PCHAT_EXPECT(sasl_ok.size() == 1u);
    PCHAT_EXPECT(sasl_ok[0] == "CAP END\r\n");

    const auto welcome = sess.on_line(":irc.libera.chat 001 anton :Welcome", store);
    PCHAT_EXPECT(sess.is_registered());
    PCHAT_EXPECT(welcome.size() == 2u);
    PCHAT_EXPECT(welcome[0] == "JOIN #progressive\r\n");
    PCHAT_EXPECT(welcome[1] == "CHATHISTORY LATEST #progressive * 50\r\n");

    // CHATHISTORY batch + TAGMSG reaction + typing + TOPIC + MARKREAD
    (void)sess.on_line(":irc.libera.chat BATCH +h1 chathistory #progressive", store);
    (void)sess.on_line(
        "@batch=h1;msgid=m1;time=2026-12-23T22:01:00.500Z :alice!a@h PRIVMSG #progressive :Hello "
        "IRCv3",
        store);
    (void)sess.on_line(
        "@batch=h1;msgid=m2;time=2026-12-23T22:02:00.000Z :bob!b@h PRIVMSG #progressive :\x01"
        "ACTION waves\x01",
        store);
    (void)sess.on_line(":irc.libera.chat BATCH -h1", store);

    // draft/multiline batch (line break + concat)
    (void)sess.on_line(":irc.libera.chat BATCH +ml1 draft/multiline #progressive", store);
    (void)sess.on_line("@batch=ml1;msgid=m3 :alice!a@h PRIVMSG #progressive :Line one", store);
    (void)sess.on_line(
        "@batch=ml1;draft/multiline-concat :alice!a@h PRIVMSG #progressive : continued", store);
    (void)sess.on_line("@batch=ml1 :alice!a@h PRIVMSG #progressive :Line two", store);
    (void)sess.on_line(":irc.libera.chat BATCH -ml1", store);

    (void)sess.on_line("@+draft/typing=active :bob!b@h TAGMSG #progressive", store);
    (void)sess.on_line("@+draft/react=+1;+draft/reply=m1 :bob!b@h TAGMSG #progressive", store);
    (void)sess.on_line(":alice!a@h TOPIC #progressive :Pure C++26 IRCv3", store);

    const auto *room = store.find_room("irc:irc.libera.chat/#progressive");
    PCHAT_EXPECT(room != nullptr);
    PCHAT_EXPECT(room->topic_plain == "Pure C++26 IRCv3");
    PCHAT_EXPECT(room->typing_users.size() == 1u);

    const auto *tl = store.timeline_of("irc:irc.libera.chat/#progressive");
    PCHAT_EXPECT(tl != nullptr);
    PCHAT_EXPECT(tl->size() == 3u);
    PCHAT_EXPECT((*tl)[0].body == "Hello IRCv3");
    PCHAT_EXPECT((*tl)[0].reactions.size() == 1u);
    PCHAT_EXPECT((*tl)[0].reactions[0].key == "+1");
    PCHAT_EXPECT((*tl)[1].kind == core::message_kind::emote);
    PCHAT_EXPECT((*tl)[1].body == "waves");
    PCHAT_EXPECT((*tl)[2].body == "Line one continued\nLine two");

    (void)sess.on_line("@+draft/typing=done :bob!b@h TAGMSG #progressive", store);
    PCHAT_EXPECT(room->typing_users.empty());
  }

  // -------------------------------------------------------------------------
  // 2. XMPP client, XEP-0198 SM, MAM, Carbons, Edits, Retraction & OMEMO 2
  // -------------------------------------------------------------------------
  {
    PCHAT_EXPECT(proto::xmpp::build_stream_open("progressive.chat").find("jabber:client") !=
                 std::string::npos);
    PCHAT_EXPECT(proto::xmpp::build_starttls().find("xmpp-tls") != std::string::npos);
    PCHAT_EXPECT(
        proto::xmpp::build_sasl2_bind2_auth("anton", "pw", "ipad").find("urn:xmpp:sasl:2") !=
        std::string::npos);
    PCHAT_EXPECT(proto::xmpp::build_mam_query("q1", "alice@progressive.chat", 25)
                     .find("urn:xmpp:mam:2") != std::string::npos);
    PCHAT_EXPECT(proto::xmpp::build_muc_join("dev@conference.progressive.chat", "anton")
                     .find("protocol/muc") != std::string::npos);
    PCHAT_EXPECT(proto::xmpp::build_http_upload_request("u1", "upload.progressive.chat", "pic.png",
                                                        4096, "image/png")
                     .find("urn:xmpp:http:upload:0") != std::string::npos);

    // XEP-0454 aesgcm:// URI encode + decode roundtrip
    std::array<std::uint8_t, 12> iv{};
    std::array<std::uint8_t, 32> key{};
    for (std::size_t i = 0; i < iv.size(); ++i)
      iv[i] = static_cast<std::uint8_t>(i + 1);
    for (std::size_t i = 0; i < key.size(); ++i)
      key[i] = static_cast<std::uint8_t>(0xA0u + i);
    const std::string aes_uri =
        proto::xmpp::encode_aesgcm_uri("https://upload.progressive.chat/file.bin", iv, key);
    PCHAT_EXPECT(aes_uri.starts_with("aesgcm://upload.progressive.chat/file.bin#"));
    const auto decoded = proto::xmpp::decode_aesgcm_uri(aes_uri);
    PCHAT_EXPECT(decoded.valid);
    PCHAT_EXPECT(decoded.https_url == "https://upload.progressive.chat/file.bin");
    PCHAT_EXPECT(decoded.iv == iv);
    PCHAT_EXPECT(decoded.key == key);

    proto::xmpp::xmpp_config xcfg;
    xcfg.bare_jid = "anton@progressive.chat";
    xcfg.omemo_device_id = 1337;
    proto::xmpp::xmpp_session xsess(xcfg);
    core::chat_store store;

    // XEP-0198 Stream Management unacked replay queue + ack draining
    xsess.track_outbound("<message id='o1'/>");
    xsess.track_outbound("<message id='o2'/>");
    xsess.track_outbound("<message id='o3'/>");
    PCHAT_EXPECT(xsess.pending_replay_count() == 3u);
    PCHAT_EXPECT(xsess.ingest_xml("<a xmlns='urn:xmpp:sm:3' h='2'/>", store));
    PCHAT_EXPECT(xsess.pending_replay_count() == 1u);

    // XEP-0313 MAM archive message
    PCHAT_EXPECT(xsess.ingest_xml(
        "<message to='anton@progressive.chat'><result xmlns='urn:xmpp:mam:2' id='mam-1'>"
        "<forwarded xmlns='urn:xmpp:forward:0'>"
        "<message from='alice@progressive.chat/desk' to='anton@progressive.chat' id='x1' "
        "type='chat'><body>Hello from MAM</body></message>"
        "</forwarded></result></message>",
        store, 1000));

    // XEP-0308 Last Message Correction + XEP-0444 Reactions + XEP-0424 Retraction
    PCHAT_EXPECT(xsess.ingest_xml(
        "<message from='alice@progressive.chat/desk' to='anton@progressive.chat' id='x1-edit' "
        "type='chat'><body>Hello from MAM (edited)</body>"
        "<replace xmlns='urn:xmpp:message-correct:0' id='x1'/></message>",
        store, 2000));
    PCHAT_EXPECT(xsess.ingest_xml(
        "<message from='alice@progressive.chat/desk' to='anton@progressive.chat' id='x1-react' "
        "type='chat'><reactions xmlns='urn:xmpp:reactions:0' id='x1'>"
        "<reaction>check</reaction></reactions></message>",
        store, 3000));

    const auto *xtl = store.timeline_of("xmpp:alice@progressive.chat");
    PCHAT_EXPECT(xtl != nullptr);
    PCHAT_EXPECT(xtl->size() == 1u);
    PCHAT_EXPECT((*xtl)[0].body == "Hello from MAM (edited)");
    PCHAT_EXPECT((*xtl)[0].edit_history.size() == 1u);
    PCHAT_EXPECT((*xtl)[0].reactions.size() == 1u);
    PCHAT_EXPECT((*xtl)[0].reactions[0].key == "check");

    PCHAT_EXPECT(xsess.ingest_xml(
        "<message from='alice@progressive.chat/desk' to='anton@progressive.chat' id='x1-ret' "
        "type='chat'><retract xmlns='urn:xmpp:message-retract:1' id='x1'/></message>",
        store, 4000));
    PCHAT_EXPECT((*xtl)[0].kind == core::message_kind::redacted);

    // XEP-0384 OMEMO 2 pure C++26 encrypt + decrypt inside XEP-0280 Carbon wrapper
    const auto omemo = proto::xmpp::build_omemo_stanza(
        "anton@progressive.chat", "omemo-1", 4242, 1337, xsess.omemo_keypair().public_key,
        "Top secret OMEMO 2 payload");
    PCHAT_EXPECT(omemo.has_value());
    std::string inner_omemo = *omemo;
    inner_omemo.insert(inner_omemo.find("to='"), "from='alice@progressive.chat/phone' ");
    const std::string carbon_omemo =
        "<message from='anton@progressive.chat' to='anton@progressive.chat/desk'>"
        "<received xmlns='urn:xmpp:carbons:2'><forwarded xmlns='urn:xmpp:forward:0'>" +
        inner_omemo + "</forwarded></received></message>";
    PCHAT_EXPECT(xsess.ingest_xml(carbon_omemo, store, 5000));
    PCHAT_EXPECT(xtl->size() == 2u);
    PCHAT_EXPECT((*xtl)[1].encrypted);
    PCHAT_EXPECT((*xtl)[1].body == "Top secret OMEMO 2 payload");
    const auto *xroom = store.find_room("xmpp:alice@progressive.chat");
    PCHAT_EXPECT(xroom != nullptr);
    PCHAT_EXPECT(xroom->encryption == core::encryption_state::verified);

    // Tampered OMEMO ciphertext must be rejected by HMAC verification
    std::string tampered = *omemo;
    const std::size_t pl = tampered.find("<payload>") + 9;
    tampered[pl] = (tampered[pl] == 'A') ? 'B' : 'A';
    const auto tampered_el = core::xml::parse(tampered);
    PCHAT_EXPECT(tampered_el.has_value());
    PCHAT_EXPECT(!proto::xmpp::decrypt_omemo_stanza(*tampered_el, 1337,
                                                    xsess.omemo_keypair().secret)
                      .has_value());
  }

  // -------------------------------------------------------------------------
  // 3. Quasi-WM hit-test/drag/equalize, mobile collapse, PiP & JSON persistence
  // -------------------------------------------------------------------------
  {
    wm::workspace_manager mgr;
    mgr.apply_chat_agent_radio_preset("!prog:matrix", "agent:pchat-core");
    PCHAT_EXPECT(mgr.leaf_count() == 3u);

    const wm::rect vp{0.0f, 0.0f, 1200.0f, 800.0f};
    const auto layout1 = mgr.compute(vp, 4.0f, 520.0f);
    PCHAT_EXPECT(layout1.panes.size() == 3u);
    PCHAT_EXPECT(layout1.dividers.size() == 2u);

    const auto &div0 = layout1.dividers[0];
    const auto hit = wm::workspace_manager::hit_test_divider(
        layout1, div0.bounds.x + 1.0f, div0.bounds.y + 40.0f, 10.0f);
    PCHAT_EXPECT(hit.has_value());
    PCHAT_EXPECT(*hit == div0.split_node_id);
    PCHAT_EXPECT(
        !wm::workspace_manager::hit_test_divider(layout1, 10.0f, 10.0f, 2.0f).has_value());

    PCHAT_EXPECT(mgr.drag_divider_to(div0.split_node_id, vp, 900.0f, 400.0f));
    const auto layout_dragged = mgr.compute(vp, 4.0f, 520.0f);
    PCHAT_EXPECT(layout_dragged.dividers[0].bounds.x > div0.bounds.x + 150.0f);

    PCHAT_EXPECT(mgr.nudge_split_ratio(div0.split_node_id, -0.10f));
    mgr.equalize_splits();
    const auto layout_eq = mgr.compute(vp, 4.0f, 520.0f);
    PCHAT_EXPECT(layout_eq.dividers[0].bounds.x >= 595.0f &&
                 layout_eq.dividers[0].bounds.x <= 605.0f);

    // Narrow phone viewport collapses cleanly to 1 pane while keeping full split tree intact
    const auto mobile = mgr.compute({0.0f, 0.0f, 390.0f, 844.0f}, 4.0f, 520.0f);
    PCHAT_EXPECT(mobile.panes.size() == 1u);
    PCHAT_EXPECT(mobile.dividers.size() == 0u);
    PCHAT_EXPECT(mgr.leaf_count() == 3u);

    // Floating PiP + canonical JSON persistence roundtrip
    const auto pip_id = mgr.open_floating(wm::applet_kind::progressive_radio, "Radio PiP",
                                          "radio://pip", {20.0f, 60.0f, 320.0f, 150.0f}, true);
    PCHAT_EXPECT(mgr.floating_panes().size() == 1u);
    PCHAT_EXPECT(mgr.toggle_floating_visible(pip_id));
    PCHAT_EXPECT(!mgr.floating_panes()[0].visible);

    const std::string saved = mgr.save_layout_json();
    wm::workspace_manager restored;
    PCHAT_EXPECT(restored.load_layout_json(saved));
    PCHAT_EXPECT(restored.leaf_count() == 3u);
    PCHAT_EXPECT(restored.floating_panes().size() == 1u);
    PCHAT_EXPECT(restored.floating_panes()[0].tab.title == "Radio PiP");
    PCHAT_EXPECT(!restored.floating_panes()[0].visible);
    PCHAT_EXPECT(restored.close_floating(restored.floating_panes()[0].id));
    PCHAT_EXPECT(restored.floating_panes().empty());
  }

  // -------------------------------------------------------------------------
  // 4. Compiled-in Progressive Radio applet & M8/M9 slash commands
  // -------------------------------------------------------------------------
  {
    applets::radio::radio_controller radio;
    PCHAT_EXPECT(radio.stations().size() == 5u);
    PCHAT_EXPECT(radio.state() == applets::radio::playback_state::stopped);
    PCHAT_EXPECT(std::isinf(radio.next_wake_ms(true)));

    radio.play_current();
    PCHAT_EXPECT(radio.state() == applets::radio::playback_state::playing);
    PCHAT_EXPECT(radio.next_wake_ms(true) == 95.0);
    PCHAT_EXPECT(radio.next_wake_ms(false) == 1000.0);

    const std::string first_name = radio.current_station()->name;
    radio.next_station();
    PCHAT_EXPECT(radio.current_station()->name != first_name);
    radio.prev_station();
    PCHAT_EXPECT(radio.current_station()->name == first_name);

    radio.set_volume(80);
    radio.adjust_volume(-25);
    PCHAT_EXPECT(radio.volume_pct() == 55);
    radio.toggle_mute();
    PCHAT_EXPECT(radio.volume_pct() == 0);
    radio.toggle_mute();
    PCHAT_EXPECT(radio.volume_pct() == 55);

    const auto icy =
        applets::radio::parse_icy_metadata("StreamTitle='Boards of Canada - Roygbiv';StreamUrl='';");
    PCHAT_EXPECT(icy.artist == "Boards of Canada");
    PCHAT_EXPECT(icy.title == "Roygbiv");
    radio.apply_icy_metadata("StreamTitle='Aphex Twin - Xtal';");
    PCHAT_EXPECT(radio.now_playing().artist == "Aphex Twin");
    PCHAT_EXPECT(radio.now_playing().title == "Xtal");

    const auto search_req = applets::radio::build_directory_search_request("synthwave", 10);
    PCHAT_EXPECT(search_req.url.find("radio-browser.info/json/stations/search?name=synthwave") !=
                 std::string::npos);
    const auto parsed_stations = applets::radio::parse_directory_stations(
        R"([{"stationuuid":"u1","name":"Nightride FM","url_resolved":"https://stream.nightride.fm/nightride.m4a","tags":"synthwave","countrycode":"EU","codec":"AAC","bitrate":160}])");
    PCHAT_EXPECT(parsed_stations.size() == 1u);
    PCHAT_EXPECT(parsed_stations[0].name == "Nightride FM");
    PCHAT_EXPECT(parsed_stations[0].bitrate_kbps == 160u);

    // M8/M9 live slash commands through runtime worker
    core::chat_store chat;
    runtime::runtime_state rt;
    runtime::live_worker worker;
    wm::workspace_manager wm_mgr;
    wm_mgr.apply_chat_agent_radio_preset("!prog:matrix", "agent:pchat-core");
    const core::room_id room{"!prog:matrix"};

    const auto r_play =
        runtime::handle_slash_command("/radio play", room, chat, rt, worker, &wm_mgr);
    PCHAT_EXPECT(r_play.handled);
    PCHAT_EXPECT(r_play.message.find("Playing") != std::string::npos);

    const auto r_irc = runtime::handle_slash_command("/irc demo", room, chat, rt, worker, &wm_mgr);
    PCHAT_EXPECT(r_irc.handled);
    PCHAT_EXPECT(r_irc.message.find("sasl=OK") != std::string::npos);
    PCHAT_EXPECT(chat.find_room("irc:irc.libera.chat/#progressive") != nullptr);

    const auto r_xmpp =
        runtime::handle_slash_command("/xmpp omemo Hello OMEMO", room, chat, rt, worker, &wm_mgr);
    PCHAT_EXPECT(r_xmpp.handled);
    PCHAT_EXPECT(r_xmpp.message.find("PASS") != std::string::npos);
    PCHAT_EXPECT(chat.find_room("xmpp:alice@progressive.chat") != nullptr);

    const auto r_wm_eq =
        runtime::handle_slash_command("/wm equalize", room, chat, rt, worker, &wm_mgr);
    PCHAT_EXPECT(r_wm_eq.handled);
    const auto r_wm_pip = runtime::handle_slash_command("/wm pip", room, chat, rt, worker, &wm_mgr);
    PCHAT_EXPECT(r_wm_pip.handled);
    PCHAT_EXPECT(wm_mgr.floating_panes().size() == 1u);
    const auto r_wm_save =
        runtime::handle_slash_command("/wm save", room, chat, rt, worker, &wm_mgr);
    PCHAT_EXPECT(r_wm_save.handled);
    PCHAT_EXPECT(r_wm_save.message.find("leaves=3") != std::string::npos);
  }

  return pchat::test::finish("pchat-m8-m9");
}
