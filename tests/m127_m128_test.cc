// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 127 + Milestone 128 (72nd Headless C++26 CTest Suite):
//   * M127: Cross-App Live Ecosystem IPC Broker (`ecosystem_broker`: socket directory peer
//           discovery, HMAC-SHA256 challenge-response local auth with anti-replay nonces,
//           live bi-directional pub/sub `ecosystem.event` delivery over OS Local IPC,
//           exponential reconnect backoff, cross-app tab/session `ecosystem.handoff`, and
//           `/ecosystem discover|peers|auth|subscribe|publish|handoff|broker`)
//   * M128: Live Skia Voyage GUI Surface Models & Hit-Testing (`ansi16_to_argb`,
//           `build_vt100_pane_view`, `build_call_pip_view` + `hit_test_call_pip`,
//           `layout_quick_switch_overlay` + `move_quick_switch_selection` +
//           `hit_test_quick_switch`), `/doctor` telemetry, and C ABI (`pchat_ios_ecosystem_broker_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m127_m128;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.wm.layout;
import pchat.wm.ecosystem;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // -------------------------------------------------------------------------
  // 1. M127: Cross-App Live Ecosystem IPC Broker (Discovery, HMAC Auth, Pub/Sub, Handoff)
  // -------------------------------------------------------------------------
  const std::filesystem::path sock_dir =
      std::filesystem::temp_directory_path() / "pchat_m127_eco_dir";
  std::error_code ec;
  std::filesystem::remove_all(sock_dir, ec);
  std::filesystem::create_directories(sock_dir, ec);
  const std::string radio_ep = (sock_dir / "progressive_radio_m127.sock").string();

  {
    wm::ecosystem::ecosystem_broker radio_broker;
    radio_broker.set_self_app("progressive-radio");
    radio_broker.set_shared_secret("eco-secret-m127");

    wm::ecosystem::local_ipc_server radio_srv;
    PCHAT_EXPECT(radio_srv.start(
        radio_ep, [&](std::string_view raw) { return radio_broker.handle_rpc_message(raw); }));

    wm::ecosystem::ecosystem_broker chat_broker;
    chat_broker.set_self_app("progressive-chat");
    chat_broker.set_shared_secret("eco-secret-m127");

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    // POSIX AF_UNIX socket file exists inside sock_dir and must be auto-discovered
    const std::size_t found = chat_broker.discover_socket_directory(sock_dir);
    PCHAT_EXPECT(found >= 1u);
#endif
    chat_broker.register_peer("progressive_radio_m127", "progressive-radio", radio_ep);

    // Wrong shared secret must fail HMAC-SHA256 challenge-response handshake
    PCHAT_EXPECT(!chat_broker.authenticate_remote_peer("progressive_radio_m127", "wrong-token"));
    PCHAT_EXPECT(chat_broker.handshakes_rejected() >= 1u);

    // Valid shared secret must succeed over live OS Local IPC
    PCHAT_EXPECT(chat_broker.authenticate_remote_peer("progressive_radio_m127", "eco-secret-m127"));
    PCHAT_EXPECT(chat_broker.authenticated_peer_count() == 1u && chat_broker.handshakes_ok() >= 1u);

    // Anti-replay: reusing a consumed nonce must be rejected
    const std::string n1 = radio_broker.issue_challenge("replay-peer");
    const std::string mac1 =
        wm::ecosystem::ecosystem_broker::compute_auth_response("eco-secret-m127", "replay-peer", n1);
    PCHAT_EXPECT(radio_broker.verify_challenge_response("replay-peer", n1, mac1));
    PCHAT_EXPECT(!radio_broker.verify_challenge_response("replay-peer", n1, mac1));

    // Bi-directional pub/sub event delivery over live OS Local IPC
    PCHAT_EXPECT(chat_broker.subscribe("progressive_radio_m127", "theme.changed"));
    const std::size_t deliv =
        chat_broker.publish_event("theme.changed", "{\"surface\":\"oled\"}", true);
    PCHAT_EXPECT(deliv == 1u && chat_broker.events_delivered() == 1u);
    PCHAT_EXPECT(radio_broker.received_events().size() == 1u &&
                 radio_broker.received_events().front().topic == "theme.changed");

    // Live cross-app session/tab handoff over OS Local IPC
    wm::ecosystem::handoff_ticket t;
    t.target_app = "progressive-radio";
    t.url = "https://progressive.chat/docs";
    t.title = "Progressive Docs";
    t.room_id = "!hq:progressive.chat";
    PCHAT_EXPECT(chat_broker.send_handoff("progressive_radio_m127", t, true));
    PCHAT_EXPECT(radio_broker.received_handoffs().size() == 1u &&
                 radio_broker.received_handoffs().front().url == "https://progressive.chat/docs");

    // Exponential backoff on unreachable peer
    chat_broker.register_peer("dead_peer", "progressive-browser",
                              (sock_dir / "nonexistent_m127.sock").string());
    PCHAT_EXPECT(chat_broker.subscribe("dead_peer", "browser.tab_opened"));
    PCHAT_EXPECT(chat_broker.publish_event("browser.tab_opened", "{}", true) == 0u);
    const auto *dp = chat_broker.find_peer("dead_peer");
    PCHAT_EXPECT(dp && dp->reconnect_attempts == 1u && dp->next_backoff_ms == 500u);

    radio_srv.stop();
  }

  // -------------------------------------------------------------------------
  // 2. M128: Live Skia Voyage GUI Surface Models & Hit-Testing
  // -------------------------------------------------------------------------
  {
    PCHAT_EXPECT(wm::rich_canvas::ansi16_to_argb(2, false) == 0xFF9ECE6Au);
    PCHAT_EXPECT(wm::rich_canvas::ansi16_to_argb(6, true) == 0xFFA4FFFFu);

    const std::vector<std::string> tlines = {"$ echo hi", "hi", "ERR: sample"};
    const auto tv = wm::rich_canvas::build_vt100_pane_view("dev", "posix-pty", 100, 32, tlines, 16);
    PCHAT_EXPECT(tv.status_strip.find("VT100 [dev | posix-pty | 100x32]") != std::string::npos);
    PCHAT_EXPECT(tv.visible_lines.size() == 3u && tv.line_colors.size() == 3u);
    PCHAT_EXPECT(tv.line_colors[0] == wm::rich_canvas::ansi16_to_argb(6, true));
    PCHAT_EXPECT(tv.line_colors[2] == wm::rich_canvas::ansi16_to_argb(1, true));

    const wm::rect vp{0.0f, 0.0f, 1280.0f, 800.0f};
    const auto pip =
        wm::rich_canvas::build_call_pip_view(vp, true, "Connected", 3, 2, true, 14, false, true);
    PCHAT_EXPECT(pip.visible && pip.title.find("3 peer(s)") != std::string::npos &&
                 pip.metrics_line.find("E2EE #2 | STUN:OK | 14ms") != std::string::npos);
    PCHAT_EXPECT(wm::rich_canvas::hit_test_call_pip(pip, pip.mute_hit.x + 4.0f,
                                                    pip.mute_hit.y + 4.0f) == "mute");
    PCHAT_EXPECT(wm::rich_canvas::hit_test_call_pip(pip, pip.video_hit.x + 4.0f,
                                                    pip.video_hit.y + 4.0f) == "video");
    PCHAT_EXPECT(wm::rich_canvas::hit_test_call_pip(pip, pip.end_hit.x + 4.0f,
                                                    pip.end_hit.y + 4.0f) == "end");
    PCHAT_EXPECT(wm::rich_canvas::hit_test_call_pip(pip, 5.0f, 5.0f).empty());

    const auto qsm = wm::rich_canvas::layout_quick_switch_overlay(vp, true, 5, 1);
    PCHAT_EXPECT(qsm.visible && qsm.row_hits.size() == 5u && qsm.selected_index == 1u);
    PCHAT_EXPECT(wm::rich_canvas::move_quick_switch_selection(0, -1, 5) == 4u);
    PCHAT_EXPECT(wm::rich_canvas::move_quick_switch_selection(4, 1, 5) == 0u);
    const auto hit_row = wm::rich_canvas::hit_test_quick_switch(
        qsm, qsm.row_hits[2].x + 10.0f, qsm.row_hits[2].y + 10.0f);
    PCHAT_EXPECT(hit_row.has_value() && *hit_row == 2u);
  }

  // -------------------------------------------------------------------------
  // 3. Slash Commands (`/ecosystem ...`), `/doctor` & Native C ABI
  // -------------------------------------------------------------------------
  core::chat_store store;
  const core::room_id rid{"!hq:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.protocol = core::protocol_kind::matrix;
    rs.name = "HQ";
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }

  wm::workspace_manager wm_mgr;
  wm_mgr.apply_chat_preset(rid.value);
  runtime::runtime_state rt;
  runtime::live_worker worker;

  wm::ecosystem::ecosystem_broker peer_b;
  peer_b.set_self_app("progressive-browser");
  peer_b.set_shared_secret("m127-live-tok");
  const std::string browser_ep = (sock_dir / "progressive_browser_m127.sock").string();
  wm::ecosystem::local_ipc_server browser_srv;
  PCHAT_EXPECT(browser_srv.start(
      browser_ep, [&](std::string_view raw) { return peer_b.handle_rpc_message(raw); }));

  rt.eco_broker.register_peer("progressive_browser_m127", "progressive-browser", browser_ep);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/ecosystem auth progressive_browser_m127 m127-live-tok", rid, store, rt, worker,
                   &wm_mgr)
                   .message.find("AUTHENTICATED") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/ecosystem subscribe progressive_browser_m127 browser.tab_opened", rid, store,
                   rt, worker, &wm_mgr)
                   .message.find("Subscribed") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/ecosystem publish browser.tab_opened {\"url\":\"https://progressive.chat\"}",
                   rid, store, rt, worker, &wm_mgr)
                   .message.find("delivered to 1 peer(s)") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/ecosystem handoff progressive_browser_m127 https://progressive.chat Home", rid,
                   store, rt, worker, &wm_mgr)
                   .message.find("SENT") != std::string::npos);

  const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
  PCHAT_EXPECT(doc.find("\"eco_broker_peers\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"eco_broker_authed\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"eco_broker_events_delivered\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"eco_broker_handoffs\":1") != std::string::npos);

  pchat_ios_engine_init();
  const std::string bj = pchat_ios_ecosystem_broker_json();
  PCHAT_EXPECT(bj.find("\"abi\":1") != std::string::npos &&
               bj.find("\"peers_count\":") != std::string::npos);
  const std::string tab4 = pchat_ios_inspector_tab_text(4);
  PCHAT_EXPECT(tab4.find("Ecosystem Broker (M127):") != std::string::npos);

  browser_srv.stop();
  std::filesystem::remove_all(sock_dir, ec);
  worker.stop();
  return pchat::test::finish("m127_m128");
}
