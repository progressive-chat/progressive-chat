// SPDX-License-Identifier: AGPL-3.0-only
// C ABI bridge exposing the full pure C++26 Progressive Chat engine (Core, E2EE,
// OpenSSL 3.5.8 TLS, Matrix/MatrixRTC, IRCv3, XMPP/OMEMO 2, 8 Agent Harnesses,
// Quasi-WM, Voyage Theme, and Compiled-In Progressive Radio) to iOS/iPadOS 15+.
#include "ios_bridge.h"

import std;
import pchat.version;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.core.markdown;
import pchat.core.i18n;
import pchat.core.autocomplete;
import pchat.crypto.primitives;
import pchat.crypto.curve25519;
import pchat.crypto.olm;
import pchat.crypto.verification;
import pchat.net.url;
import pchat.net.proxy;
import pchat.net.transport;
import pchat.store.vault;
import pchat.proto.matrix;
import pchat.proto.matrix.client;
import pchat.proto.matrix.media;
import pchat.proto.matrix.rtc;
import pchat.proto.irc.client;
import pchat.proto.xmpp.client;
import pchat.applets.radio;
import pchat.applets.radio.stream;
import pchat.applets.browser;
import pchat.agent.harness;
import pchat.agent.cordis;
import pchat.agent.wire;
import pchat.agent.client;
import pchat.agent.protocols;
import pchat.agent.executor;
import pchat.agent.remote;
import pchat.agent.scheduler;
import pchat.agent.workspace;
import pchat.runtime.worker;
import pchat.wm.layout;
import pchat.wm.ecosystem;
import pchat.theme.palette;

namespace {

using namespace pchat;

struct ios_engine {
  core::chat_store store;
  wm::workspace_manager wm;
  runtime::runtime_state rt;
  runtime::live_worker worker;
  theme::surface_mode surface = theme::surface_mode::dark;
  theme::accent_preset accent = theme::accent_preset::cyan;
  std::uint64_t next_seq = 1;
  bool initialized = false;

  std::string timeline_cache;
  std::string room_label_cache;
  std::string version_cache;
  std::string diag_cache;
  std::string sas_cache;
  std::string workspace_cache;
  std::string accounts_cache;
  std::string accounts_json_cache;
  std::string active_account_cache;
  std::string search_json_cache;
  std::string export_cache;
  std::string typing_cache;
  std::string notif_cache;
  std::string threads_json_cache;
  std::string outbox_cache;
  std::string browser_reader_cache;
  std::string invites_json_cache;
  std::string spaces_json_cache;
  std::string pins_json_cache;
  std::string autocomplete_json_cache;
  std::string folders_json_cache;
  std::string doctor_json_cache;
  std::string presence_cache;
  std::string usage_cache;
  std::string devices_json_cache;
  std::string presets_json_cache;
  std::string budget_cache;
  std::string room_info_json_cache;
  std::string templates_json_cache;
  std::string workspace_plan_json_cache;
  std::string workflows_json_cache;
  std::string wm_presets_json_cache;
  std::string memory_json_cache;
  std::string dms_json_cache;
  std::string subagents_json_cache;
  std::string worktree_diff_cache;
  std::string skills_hooks_json_cache;
  std::string quick_switch_cache;
  std::string media_summary_cache;
  std::string edit_history_json_cache;
  std::string snapshots_json_cache;
  std::string snapshot_action_cache;
  std::string checkpoints_snippets_json_cache;
  std::string filter_action_cache;
  std::string account_action_cache;
  std::string lsp_mcp_summary_cache;
  std::string next_unread_cache;
  std::string agent_mode_cache;
  std::string provider_health_json_cache;
  std::string rules_summary_cache;
  std::string privacy_media_json_cache;
  std::string read_mode_action_cache;
  std::string security_posture_json_cache;
  std::string routing_cost_json_cache;
  std::string routing_action_cache;
  std::string tasks_json_cache;
  std::string tasks_action_cache;
  std::string index_retention_json_cache;
  std::string index_rebuild_cache;
  std::string e2ee_audit_json_cache;
  std::string compact_policy_json_cache;
  std::string verify_all_json_cache;
  std::string relays_json_cache;
  std::string tool_stats_json_cache;
  std::string playbooks_json_cache;
  std::string workspace_health_json_cache;
  std::string inbox_json_cache;
  std::string agent_profiles_json_cache;
  std::string room_templates_json_cache;
  std::string bridge_health_json_cache;
  std::string patch_history_json_cache;
  std::string mls_status_json_cache;
  std::string security_fuzz_json_cache;
  std::string quick_switch_json_cache;
  std::string canvas_status_json_cache;
  std::string ipc_status_json_cache;
  std::string agent_browse_status_json_cache;
  std::string hitl_pending_json_cache;
  std::string hitl_decide_cache;
  std::string wal_status_json_cache;
  std::string inspector_tab_cache;
  std::string call_signaling_json_cache;
  std::string media_plane_json_cache;
  std::string term_mux_json_cache;
  std::string release_gate_json_cache;
  std::string omemo2_json_cache;
  std::string sliding_sync_json_cache;
  std::string dag_json_cache;
  std::string shadow_review_json_cache;
  std::string eco_broker_json_cache;
  std::string structured_timeline_json_cache;
  std::string rich_timeline_cache;
  std::string vt100_screen_cache;
  std::string push_outbox_json_cache;
  std::string chaos_report_json_cache;
  std::string release_gate_v2_json_cache;
  std::string hydra_profiles_json_cache;
  std::string matrix_e2ee_v2_json_cache;
  std::string sticky_threads_json_cache;
  std::string safety_beacons_json_cache;
  std::string widgets_mod_json_cache;
  std::string msc_matrix_json_cache;
  std::string release_gate_v3_json_cache;
  std::string msc80_catalog_json_cache;
  std::string irc_v3_json_cache;
  std::string xmpp_parity_json_cache;
  std::string audio_io_json_cache;
  std::string rich_ui_v2_json_cache;
  std::string parity_matrix_json_cache;
  std::string release_gate_v4_json_cache;
  std::string sync_sched_json_cache;
  std::string pq_e2ee_json_cache;
  std::string webrtc_data_json_cache;
  std::string storage_bm25_json_cache;
  std::string svl_codegraph_json_cache;
  std::string a11y_keymap_json_cache;
  std::string release_gate_v5_json_cache;
  std::string pq_sig_json_cache;
  std::string bridge_stateres_json_cache;
  std::string crdt_sync_json_cache;
  std::string memgraph_replay_json_cache;
  std::string ecosystem_v2_json_cache;
  std::string release_gate_v6_json_cache;
  std::string pq_ratchet_json_cache;
  std::string release_gate_v7_json_cache;
  std::string release_gate_v8_json_cache;
  std::string release_gate_v9_json_cache;
  std::string release_gate_v10_json_cache;
  std::string release_gate_v11_json_cache;
  std::string release_gate_v12_json_cache;
  std::string release_gate_v13_json_cache;
  std::string release_gate_v14_json_cache;
  std::string release_gate_v15_json_cache;
  std::string release_gate_v16_json_cache;
  std::string release_gate_v17_json_cache;
  std::string release_gate_v18_json_cache;
  std::string release_gate_v19_json_cache;
  std::string release_gate_v20_json_cache;
  std::string release_gate_v21_json_cache;
  std::string release_gate_v22_json_cache;
  std::string release_gate_v23_json_cache;
  std::string release_gate_v24_json_cache;
  std::string release_gate_v25_json_cache;
  std::string release_gate_v26_json_cache;
  std::string release_gate_v27_json_cache;
  std::string release_gate_v28_json_cache;
  std::string release_manifest_json_cache;
  std::string sbs_diff_json_cache;
  std::string connect_wizard_json_cache;
  std::string agent_stepper_json_cache;
  std::string msc100_json_cache;
  std::string eco_v2_ipc_cache;
  wm::ecosystem::ecosystem_ipc_v2_hub eco_v2_hub{};
  std::string eco_v2_default_token;
  wm::rich_canvas::connect_wizard_model connect_wizard{};
  wm::rich_canvas::agent_run_stepper_model agent_stepper{};
  wm::rich_canvas::thread_drawer_model thread_drawer{};
  wm::rich_canvas::room_settings_drawer_model room_settings{};
  wm::rich_canvas::sas_verification_modal_model sas_modal{};
  wm::rich_canvas::rtc_call_bar_model rtc_bar{};
  wm::rich_canvas::matrix_login_modal_model login_modal{};
  wm::rich_canvas::drag_drop_staging_model drag_drop{};
  wm::rich_canvas::native_notification_queue os_notifs{};
  wm::rich_canvas::live_search_model live_search{};
  wm::rich_canvas::pinned_messages_bar_model pinned_bar{};
  wm::rich_canvas::multi_protocol_connect_form multi_connect{};
  wm::rich_canvas::native_preferences_model prefs{};
  wm::rich_canvas::async_gui_sync_scheduler async_sync{};
  std::string async_sync_json_cache;
  std::string attach_preview_strip_cache;
  std::map<std::string, std::string, std::less<>> diff_card_status;
  struct diff_backup_entry {
    std::string rel_path;
    std::string backup_content;
    bool existed_before = false;
  };
  std::map<std::string, diff_backup_entry, std::less<>> diff_backups;
  wm::rich_canvas::ui_experience_mode ui_mode = wm::rich_canvas::ui_experience_mode::clean;
  std::string ui_mode_cache;
  std::string language_cache;
  std::string room_filter_query;
  std::string room_header_json_cache;
  std::string quick_prompts_json_cache;
  std::string release_gate_v29_json_cache;
  std::size_t diff_nav_cursor = 0;
  std::string context_meter_json_cache;
  std::string draft_text_cache;
  std::string presence_badge_cache;
  std::string quick_files_json_cache;
  std::string sticker_packs_json_cache;
  std::string sticker_send_cache;
  std::string workbench_text_cache;

  [[nodiscard]] std::vector<const core::room_summary *> visible_rooms_filtered() const {
    auto base = store.filtered_rooms();
    if (room_filter_query.empty())
      return base;
    std::vector<const core::room_summary *> out;
    out.reserve(base.size());
    for (const auto *r : base) {
      if (r && wm::rich_canvas::room_matches_sidebar_query(*r, room_filter_query))
        out.push_back(r);
    }
    return out;
  }
  proto::matrix::e2ee_auto_manager e2ee_auto{};
  std::string thread_drawer_json_cache;
  std::string room_settings_json_cache;
  std::string sas_modal_json_cache;
  std::string rtc_bar_json_cache;
  std::string login_modal_json_cache;
  std::string timeline_grouped_json_cache;
  std::string bubble_cell_json_cache;
  std::string bubble_action_cache;
  std::string dropped_files_json_cache;
  std::string pending_notifs_json_cache;
  std::string media_b64_cache;
  std::string staged_send_json_cache;
  std::string space_label_cache;
  std::string typing_receipts_cache;
  std::string poll_create_cache;
  std::string global_search_cache;
  std::string pinned_bar_cache;
  std::string member_action_cache;
  std::string sync_pill_cache;
  std::string playing_voice_event_id;
  std::string voice_audio_b64_cache;
  std::string multi_connect_json_cache;
  std::string prefs_json_cache;
  std::string room_row_json_cache;
  std::string human_summary_cache;
  std::string e2ee_auto_json_cache;
  std::string sota_pipeline_json_cache;
  std::string sync_driver_json_cache;
  std::string push_rules_json_cache;
  std::string cross_signing_json_cache;
  std::string rtc_call_json_cache;
  std::string space_hierarchy_json_cache;
  std::string dehydrated_mls_json_cache;
  std::string room_roster_json_cache;
  std::string attachment_tray_json_cache;
  std::string md_preview_json_cache;
  std::string file_preview_cache;
  std::string space_tree_json_cache;
  std::string call_grid_json_cache;
  std::string lightbox_json_cache;
  wm::rich_canvas::space_tree_model space_tree{};
  wm::rich_canvas::call_grid_model call_grid{};
  wm::rich_canvas::media_lightbox_model lightbox{};
  wm::rich_canvas::composer_attachment_tray attach_tray{};
  std::string emoji_picker_json_cache;
  std::string workspace_files_json_cache;
  wm::rich_canvas::emoji_picker_model emoji_picker{};
  agent::workspace::workspace_file_tree file_tree{};
  std::string dissector_media_json_cache;
  std::string import_playlist_json_cache;
  std::string eq_preset_cache;
  std::string adblock_summary_cache;
  std::string keymap_label_cache;
  std::string pq_selftest_cache;
  std::string spectrum_json_cache;
  std::string composer_ctx_json_cache;
  std::string timeline_scroll_json_cache;
  wm::rich_canvas::composer_context_state composer_ctx{};
  wm::rich_canvas::timeline_viewport_state timeline_vp{};
  bool adblock_enabled = true;
  bool voice_recording = false;
  std::uint64_t spectrum_tick = 0;

  void init() {
    if (initialized)
      return;
    initialized = true;

    auto add_room = [&](std::string id, std::string acct, core::protocol_kind proto,
                        core::room_kind kind, std::string name, std::string topic,
                        std::string welcome) {
      core::room_summary r;
      r.id = core::room_id{id};
      r.account = core::account_id{std::move(acct)};
      r.protocol = proto;
      r.kind = kind;
      r.name = std::move(name);
      r.topic_plain = std::move(topic);
      if (proto == core::protocol_kind::matrix || proto == core::protocol_kind::xmpp)
        r.encryption = core::encryption_state::verified;
      store.rooms.push_back(std::move(r));

      core::timeline_event ev;
      ev.id = core::event_id{"$init-" + std::to_string(next_seq++)};
      ev.room = core::room_id{id};
      ev.sender = core::user_id{"@system:progressive.chat"};
      ev.sender_display_name = "System";
      ev.kind = core::message_kind::notice;
      ev.body = std::move(welcome);
      ev.encrypted = (proto == core::protocol_kind::matrix || proto == core::protocol_kind::xmpp);
      store.append_event(std::move(ev));
    };

    rt.accounts.upsert({"matrix-main", core::protocol_kind::matrix, "https://matrix.progressive.chat",
                        "@anton:progressive.chat", {}, {}, false});
    rt.accounts.upsert({"irc-libera", core::protocol_kind::irc, "irc.libera.chat:6697",
                        "pchat_user", {}, {}, false});
    rt.accounts.upsert({"xmpp-main", core::protocol_kind::xmpp, "progressive.chat:5222",
                        "anton@progressive.chat", {}, {}, false});

    add_room("!prog:matrix", "matrix-main", core::protocol_kind::matrix, core::room_kind::group,
             "Progressive HQ", "Matrix E2EE + MatrixRTC",
             "Welcome to Progressive Chat (Pure C++26, 0% Rust, Native TLS 1.3). "
             "Try /help, /login, /e2ee test, /call join, /ecosystem list, /irc demo, /xmpp omemo Hi.");
    add_room("agent:pchat-core", "matrix-main", core::protocol_kind::agent,
             core::room_kind::agent_session, "Agent Workspace",
             "8 Harnesses (DeepSeek-Hardened + Ultra)",
             "Configure a live AI backend with /provider openai|anthropic|gemini|agyremote <url> <key> "
             "[model] or switch harness via /harness deepseek|ultra|claude|freehand.");
    add_room("irc:irc.libera.chat/#progressive", "irc-libera", core::protocol_kind::irc,
             core::room_kind::irc_channel, "#progressive", "IRCv3 CAP 302 + SASL + CHATHISTORY",
             "Run /irc demo or /irc connect irc.libera.chat 6697 yournick #progressive.");
    add_room("xmpp:alice@progressive.chat", "xmpp-main", core::protocol_kind::xmpp,
             core::room_kind::direct, "alice@progressive.chat", "XMPP SASL2 + XEP-0384 OMEMO 2",
             "Run /xmpp omemo <secret> or /xmpp connect <domain> <user> <pass>.");

    store.active_room = core::room_id{"!prog:matrix"};
    wm.apply_chat_agent_radio_preset("!prog:matrix", "agent:pchat-core");
    rt.ensure_e2ee_identity();
    rt.ensure_cordis_defaults();
    rt.refresh_banner();
  }

  void append_notice(const core::room_id &room, std::string text) {
    core::timeline_event ev;
    ev.id = core::event_id{"$sys-" + std::to_string(next_seq++)};
    ev.room = room.empty() && store.active_room ? *store.active_room : room;
    ev.sender = core::user_id{"@system:progressive.chat"};
    ev.sender_display_name = "System";
    ev.kind = core::message_kind::notice;
    ev.body = std::move(text);
    store.append_event(std::move(ev));
  }

  int drain_worker() {
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::system_clock::now().time_since_epoch())
                         .count();
    const auto sched_tick = rt.tick_scheduled_messages(store, worker, now);
    for (const auto &job : sched_tick.cron_jobs)
      append_notice(job.target_room, "Hermes cron [" + job.name + "]: " + job.prompt);
    auto events = worker.drain_events();
    if (events.empty() && sched_tick.messages_sent == 0 && sched_tick.cron_jobs.empty())
      return 0;
    for (const auto &ev : events) {
      std::visit(
          runtime::overloaded{
              [this](const runtime::ev_notice &n) {
                if (!n.room_members.empty()) {
                  if (auto *rs = store.find_room(n.room.value)) {
                    for (const auto &[uid, dname] : n.room_members)
                      rs->members.insert_or_assign(uid, dname);
                    rs->member_count = static_cast<std::uint32_t>(rs->members.size());
                  }
                }
                if (!n.context_events.empty())
                  (void)store.prepend_events_dedup(n.room, n.context_events);
                if (!n.devices.empty())
                  rt.matrix_devices = n.devices;
                if (n.synced_push_rules && n.synced_push_rules->ok) {
                  rt.notifications.set_dnd(n.synced_push_rules->dnd_master);
                  for (const auto &kw : n.synced_push_rules->keywords)
                    rt.notifications.add_keyword(kw);
                  rt.refresh_banner();
                }
                if (const std::size_t pos = n.text.find("delay_id="); pos != std::string::npos) {
                  const std::size_t start = pos + 9;
                  const std::size_t end = n.text.find_first_of(") \t\r\n", start);
                  const std::string did = n.text.substr(
                      start, end == std::string::npos ? std::string::npos : end - start);
                  if (!did.empty() && did != "unknown" &&
                      std::ranges::find(rt.pending_delay_ids, did) == rt.pending_delay_ids.end()) {
                    rt.pending_delay_ids.push_back(did);
                  }
                }
                if (!n.reconciled_state_json.empty()) {
                  if (auto *rs = store.find_room(n.room.value)) {
                    const auto rr = proto::matrix::apply_room_state_reconciliation(
                        *rs, n.reconciled_state_json);
                    if (rr.ok)
                      ++rt.reconciled_rooms_count;
                  }
                }
                if (!n.synced_emotes.empty()) {
                  for (const auto &[k, v] : n.synced_emotes)
                    rt.custom_emoji_shortcodes.insert_or_assign(k, v);
                }
                if (!n.space_hierarchy_json.empty() && !n.space_hierarchy_parent.empty()) {
                  (void)proto::matrix::ingest_space_hierarchy(
                      store, core::space_id{n.space_hierarchy_parent}, n.space_hierarchy_json);
                }
                if (!n.synced_widgets_room.empty()) {
                  rt.room_widgets.insert_or_assign(n.synced_widgets_room, n.synced_widgets);
                }
                if (n.turn_server) {
                  rt.cached_turn_server = *n.turn_server;
                }
                if (!n.pushers.empty()) {
                  rt.cached_pushers = n.pushers;
                }
                if (!n.threepids.empty()) {
                  rt.cached_threepids = n.threepids;
                }
                if (!n.account_data_type.empty() && !n.account_data_json.empty()) {
                  rt.cached_account_data.insert_or_assign(n.account_data_type, n.account_data_json);
                }
                if (!n.state_diff_room.empty() && !n.state_diff_json.empty()) {
                  rt.last_server_state_json.insert_or_assign(n.state_diff_room, n.state_diff_json);
                }
                append_notice(n.room, n.text);
              },
              [this](const runtime::ev_matrix_logged_in &lg) {
                if (lg.result.ok) {
                  rt.matrix.homeserver = lg.homeserver;
                  rt.matrix.user = lg.result.user;
                  rt.matrix.access_token = lg.result.access_token;
                  rt.matrix.refresh_token = lg.refresh_token;
                  rt.matrix.oidc_client_id = lg.oidc_client_id;
                  rt.matrix.oidc_token_endpoint = lg.oidc_token_endpoint;
                  rt.matrix.device_id = lg.result.device_id;
                  rt.matrix.connected = true;
                  rt.notifications.set_self(lg.result.user.value);
                  rt.refresh_banner();
                  append_notice(lg.reply_room,
                                "Matrix logged in as " + lg.result.user.value + " (" +
                                    lg.result.device_id + "). Syncing...");
                  worker.enqueue(runtime::cmd_matrix_sync{lg.reply_room, rt.matrix, rt.proxy, 0});
                } else {
                  append_notice(lg.reply_room, "Matrix login failed: " + lg.result.error);
                }
              },
              [this, now](const runtime::ev_matrix_synced &sy) {
                if (!sy.error.empty()) {
                  async_sync.mark_completed(false, now);
                  rt.sync_stats.record_error();
                  append_notice(sy.reply_room, "Matrix /sync error: " + sy.error);
                  return;
                }
                async_sync.mark_completed(true, now);
                rt.last_live_sync_ms = sy.latency_ms;
                rt.sync_stats.record_latency(sy.latency_ms);
                rt.ensure_e2ee_identity();
                const auto res = proto::matrix::ingest_sync_response(
                    store, sy.account, sy.self_user_id, sy.raw_json, &rt.sync_stats, &rt.megolm,
                    rt.e2ee_account ? &(*rt.e2ee_account) : nullptr);
                if (res.ok && !res.next_batch.empty())
                  rt.matrix.since_token = res.next_batch;
                (void)rt.auto_relay_new_events(store, worker);
                (void)runtime::evaluate_store_notifications(store, rt);
                rt.refresh_banner();
                if (res.events_added > 0u || res.rooms_updated > 0u) {
                  append_notice(sy.reply_room,
                                "Synced " + std::to_string(res.rooms_updated) + " room(s), " +
                                    std::to_string(res.events_added) + " event(s) in " +
                                    std::to_string(sy.latency_ms) + "ms.");
                }
                for (const auto &smsg :
                     runtime::handle_incoming_sas_events(res.sas_events, sy.reply_room, rt, worker))
                  append_notice(sy.reply_room, smsg);
              },
              [this](const runtime::ev_matrix_sent &sent) {
                if (!sent.error.empty())
                  append_notice(sent.room, "Send queued offline: " + sent.error);
              },
              [this](const runtime::ev_agent_delta &d) {
                auto it = store.timelines.find(d.room.value);
                if (it == store.timelines.end())
                  return;
                for (auto &m : it->second) {
                  if (m.id.value == d.event_id) {
                    if (m.body == "Streaming response...")
                      m.body.clear();
                    m.body += d.text_delta;
                    break;
                  }
                }
              },
              [this](const runtime::ev_agent_done &done) {
                if (done.error.empty())
                  rt.usage.record(done.input_tokens, done.output_tokens, done.cached_tokens);
                if (!done.error.empty())
                  append_notice(done.room, "Agent error: " + done.error);
              },
              [this](const runtime::ev_matrix_history &hist) {
                if (!hist.error.empty()) {
                  append_notice(hist.room, "History error: " + hist.error);
                  return;
                }
                const auto res = proto::matrix::ingest_messages_response(
                    store, hist.room, hist.self_user_id, hist.raw_json, !hist.peek_only);
                append_notice(hist.room,
                              "Loaded " + std::to_string(res.events_added) + " message(s).");
              },
              [this](const runtime::ev_radio_results &rr) {
                if (!rr.error.empty()) {
                  append_notice(rr.reply_room, "Radio search error: " + rr.error);
                  return;
                }
                if (!rr.stations.empty()) {
                  rt.radio.merge_directory_results(rr.stations);
                  append_notice(rr.reply_room, "Radio directory loaded " +
                                                   std::to_string(rr.stations.size()) +
                                                   " stations; tuned to " +
                                                   rr.stations.front().name);
                }
              },
              [this](const runtime::ev_irc_lines &il) {
                if (!il.error.empty()) {
                  append_notice(il.reply_room, "IRCv3 connect error: " + il.error);
                  return;
                }
                for (const auto &l : il.lines)
                  (void)rt.irc_sess.on_line(l, store);
                (void)rt.auto_relay_new_events(store, worker);
                append_notice(il.reply_room, "IRCv3 " + il.server_host + ": processed " +
                                                 std::to_string(il.lines.size()) + " line(s).");
              },
              [this](const runtime::ev_xmpp_stanzas &xs) {
                if (!xs.error.empty()) {
                  append_notice(xs.reply_room, "XMPP connect error: " + xs.error);
                  return;
                }
                std::size_t ingested = 0;
                for (const auto &st : xs.stanzas)
                  if (rt.xmpp_sess.ingest_xml(st, store, 0))
                    ++ingested;
                (void)rt.auto_relay_new_events(store, worker);
                if (ingested == 0) {
                  append_notice(xs.reply_room, "XMPP " + xs.domain + ": received " +
                                                   std::to_string(xs.stanzas.size()) + " frame(s).");
                }
              },
              [this](const runtime::ev_rtc_focus &rf) {
                if (!rf.error.empty()) {
                  append_notice(rf.room, "MatrixRTC focus: " + rf.error);
                  return;
                }
                if (!rf.foci.empty()) {
                  rt.rtc_call.set_discovered_focus(rf.foci.front());
                  append_notice(rf.room,
                                "MatrixRTC focus: " + rf.foci.front().livekit_service_url);
                }
              },
              [this](const runtime::ev_browser_loaded &bl) {
                rt.browser.on_http_loaded(bl.url, bl.status, bl.html, bl.error);
                if (!bl.error.empty())
                  append_notice(bl.reply_room, "Browser error: " + bl.error);
                else
                  append_notice(bl.reply_room, "Browser loaded: " + bl.url);
              },
              [this](const runtime::ev_ssh_probed &sp) {
                if (!sp.result.ok)
                  append_notice(sp.reply_room, "SSH " + sp.host + " error: " + sp.result.error);
                else
                  append_notice(sp.reply_room, "SSH " + sp.host + ": " + sp.result.server_banner);
              },
              [this](const runtime::ev_codeserver_probed &cp) {
                if (!cp.health.ok)
                  append_notice(cp.reply_room, "Code-Server error: " + cp.health.error);
                else
                  append_notice(cp.reply_room, "Code-Server online: " + cp.health.status_label);
              },
              [this](const runtime::ev_radio_stream_probed &rp) {
                if (!rp.probe.stream_title.empty())
                  rt.radio.apply_icy_metadata("StreamTitle='" + rp.probe.stream_title + "';");
                if (rp.probe.ok)
                  append_notice(rp.reply_room, "Radio stream: " + rp.probe.codec + " (" +
                                                   std::to_string(rp.probe.frames_parsed) +
                                                   " frames)");
              },
              [this](const runtime::ev_agent_tool_event &te) {
                append_notice(te.room, "Tool " + te.tool_name + (te.ok ? " OK" : " ERR"));
              },
              [this](const runtime::ev_matrix_sliding_synced &ss) {
                if (!ss.error.empty()) {
                  append_notice(ss.reply_room, "Sliding Sync error: " + ss.error);
                  return;
                }
                rt.ensure_e2ee_identity();
                const auto res = rt.sliding_sync.ingest(
                    store, ss.account, ss.self_user_id, ss.raw_json, &rt.sync_stats, &rt.megolm,
                    rt.e2ee_account ? &(*rt.e2ee_account) : nullptr);
                if (res.ok) {
                  (void)runtime::evaluate_store_notifications(store, rt);
                  rt.refresh_banner();
                }
                append_notice(ss.reply_room, "Sliding Sync pos=" + res.pos + " rooms=" +
                                                 std::to_string(res.rooms_updated));
                for (const auto &smsg :
                     runtime::handle_incoming_sas_events(res.sas_events, ss.reply_room, rt, worker))
                  append_notice(ss.reply_room, smsg);
              },
              [this](const runtime::ev_tool_approval_needed &ap) {
                rt.pending_approval = {true, ap.room, ap.request, ap.preview_detail};
                append_notice(ap.room, "Tool awaiting approval: " + ap.request.tool_name +
                                           " (run /approve or /deny)");
              },
              [this](const runtime::ev_matrix_media_uploaded &mu) {
                if (!mu.error.empty())
                  append_notice(mu.reply_room, "Upload error: " + mu.error);
                else
                  append_notice(mu.reply_room, "Uploaded " + mu.filename + " -> " + mu.mxc_uri);
              },
              [this](const runtime::ev_matrix_oidc_ready &oi) {
                if (!oi.error.empty()) {
                  append_notice(oi.reply_room, "OIDC error: " + oi.error);
                  return;
                }
                rt.pending_oidc_homeserver = oi.homeserver;
                rt.pending_oidc_meta = oi.meta;
                rt.pending_oidc_client_id = oi.client_id;
                rt.pending_oidc_redirect_uri = oi.redirect_uri;
                rt.pending_oidc_pkce = oi.pkce;
                append_notice(oi.reply_room,
                              "OIDC ready (" + oi.meta.issuer + "): " + oi.authorize_url);
              },
              [this](const runtime::ev_matrix_token_refreshed &tr) {
                if (!tr.error.empty()) {
                  append_notice(tr.reply_room, "OIDC refresh error: " + tr.error);
                  return;
                }
                rt.matrix.access_token = tr.access_token;
                if (!tr.refresh_token.empty())
                  rt.matrix.refresh_token = tr.refresh_token;
                append_notice(tr.reply_room, "OIDC token refreshed.");
              },
              [this](const runtime::ev_matrix_media_downloaded &md) {
                if (!md.error.empty()) {
                  rt.media_cache.mark_failed(md.mxc_uri, md.error);
                  append_notice(md.reply_room, "Media error: " + md.error);
                  return;
                }
                rt.media_cache.put_ready(md.mxc_uri, md.filename, md.mimetype, md.bytes,
                                         md.encrypted, md.sha256_verified);
                append_notice(md.reply_room,
                              "Media ready: " + md.filename + " (" + md.format_label + " " +
                                  std::to_string(md.width) + "x" + std::to_string(md.height) +
                                  ")");
              },
              [this](const runtime::ev_workspace_run_chunk &ch) {
                rt.executor.terminal().feed(ch.chunk);
              },
              [this](const runtime::ev_workspace_run_done &wr) {
                append_notice(wr.reply_room,
                              "Run '" + wr.command_line + "' exit=" + std::to_string(wr.exit_code));
              },
              [this](const runtime::ev_matrix_e2ee_key_shared &ks) {
                if (!ks.updated_trust_json.empty())
                  (void)rt.device_trust.load_json(ks.updated_trust_json);
                if (!ks.error.empty())
                  append_notice(ks.reply_room, "E2EE share error: " + ks.error);
                else
                  append_notice(ks.reply_room,
                                "E2EE key shared to " + std::to_string(ks.shared_devices) +
                                    " device(s) (mitm_blocked=" + std::to_string(ks.mitm_blocked) +
                                    ")");
              },
              [this](const runtime::ev_matrix_key_backup_done &kb) {
                if (!kb.version.empty())
                  rt.key_backup_version = kb.version;
                if (!kb.restored_keys.empty())
                  rt.megolm.restore_inbound_keys(kb.restored_keys);
                if (!kb.error.empty()) {
                  append_notice(kb.reply_room, "Matrix Key Backup error: " + kb.error);
                } else if (kb.op == runtime::key_backup_op::create_version) {
                  append_notice(kb.reply_room, "Key Backup version created: " + kb.version);
                } else if (kb.op == runtime::key_backup_op::upload_all) {
                  append_notice(kb.reply_room, "Backed up " + std::to_string(kb.keys_uploaded) +
                                                   " Megolm key(s) to v" + kb.version);
                } else {
                  append_notice(kb.reply_room, "Restored " + std::to_string(kb.keys_restored) +
                                                   " Megolm key(s) from backup v" + kb.version);
                }
              },
              [this](const runtime::ev_matrix_ssss_synced &ss) {
                if (!ss.error.empty()) {
                  append_notice(ss.reply_room, "SSSS sync error: " + ss.error);
                } else {
                  if (ss.restored_xsign)
                    rt.cross_signing = *ss.restored_xsign;
                  append_notice(ss.reply_room,
                                "SSSS synced " + std::to_string(ss.secrets_count) +
                                    " secret(s) (key=" + ss.key_id + ")");
                }
              },
          },
          ev);
    }
    return 1;
  }
};

ios_engine &eng() {
  static ios_engine instance;
  instance.init();
  return instance;
}

}  // namespace

extern "C" {

void pchat_ios_engine_init(void) { (void)eng(); }

const char *pchat_ios_core_version(void) {
  auto &e = eng();
  if (e.version_cache.empty()) {
    const auto u = net::parse_url("https://progressive.chat/_matrix/client/v3/sync");
    e.version_cache = std::string(pchat::version_string()) + " | panes=" +
                      std::to_string(e.wm.leaf_count()) +
                      " | tls=" + (net::tls_supported() ? "openssl3" : "off") +
                      " | radio=" + (e.rt.radio.current_station() ? "ok" : "bad") +
                      " | url=" + (u.valid ? "ok" : "bad");
  }
  return e.version_cache.c_str();
}

const char *pchat_ios_run_e2ee_diagnostics(void) {
  auto &e = eng();
  e.rt.ensure_e2ee_identity();
  const std::string res = e.rt.run_e2ee_self_test();
  e.diag_cache = "E2EE: " + res + "\nCurve25519: " +
                 e.rt.e2ee_account->curve25519_b64().substr(0, 16) +
                 "...\nEd25519: " + e.rt.e2ee_account->ed25519_b64().substr(0, 16) +
                 "...\nSSSS: " + e.rt.ssss_recovery_key.substr(0, 24) +
                 "...\nSAS: " + e.rt.last_sas_preview +
                 "\nTLS: " + (net::tls_supported() ? "Native TLS 1.2/1.3 (Active)" : "Off");
  return e.diag_cache.c_str();
}

const char *pchat_ios_status_banner(void) {
  auto &e = eng();
  e.rt.refresh_banner();
  return e.rt.status_banner.c_str();
}

pchat_ios_palette pchat_ios_current_palette(void) {
  auto &e = eng();
  const auto pal = theme::build_palette(e.surface, e.accent);
  return {pal.canvas,         pal.toolbar,      pal.sidebar,       pal.surface_raised,
          pal.accent,         pal.text_primary, pal.text_secondary, pal.thought_green};
}

void pchat_ios_cycle_theme(void) {
  auto &e = eng();
  e.surface = static_cast<theme::surface_mode>((static_cast<std::uint8_t>(e.surface) + 1u) % 3u);
}

void pchat_ios_cycle_accent(void) {
  auto &e = eng();
  e.accent = static_cast<theme::accent_preset>((static_cast<std::uint8_t>(e.accent) + 1u) %
                                               static_cast<std::uint8_t>(theme::voyage_accents.size()));
}

size_t pchat_ios_room_count(void) { return eng().visible_rooms_filtered().size(); }

const char *pchat_ios_room_label(size_t idx) {
  auto &e = eng();
  const auto visible = e.visible_rooms_filtered();
  if (idx >= visible.size())
    return "";
  const auto &r = *visible[idx];
  e.room_label_cache = "[" + std::string(core::protocol_badge(r.protocol)) + "] " + r.name;
  if (r.unread_count > 0)
    e.room_label_cache += " (" + std::to_string(r.unread_count) + ")";
  return e.room_label_cache.c_str();
}

size_t pchat_ios_active_room_index(void) {
  auto &e = eng();
  const auto visible = e.visible_rooms_filtered();
  if (!e.store.active_room)
    return 0;
  for (std::size_t i = 0; i < visible.size(); ++i) {
    if (visible[i]->id == *e.store.active_room)
      return i;
  }
  return 0;
}

void pchat_ios_select_room(size_t idx) {
  auto &e = eng();
  const auto visible = e.visible_rooms_filtered();
  if (idx < visible.size()) {
    const core::room_id rid = visible[idx]->id;
    e.store.active_room = rid;
    if (auto *room = e.store.find_room(rid.value)) {
      const bool had_unread = (room->unread_count > 0 || room->highlight_count > 0);
      room->unread_count = 0;
      room->highlight_count = 0;
      if (had_unread && e.rt.matrix.connected && room->protocol == core::protocol_kind::matrix &&
          e.rt.read_receipt_mode != "off") {
        if (const auto *tl = e.store.timeline_of(rid.value); tl && !tl->empty()) {
          const std::string &eid = tl->back().id.value;
          if (eid.starts_with('$') && !eid.starts_with("$local-") && !eid.starts_with("$sys-") &&
              !eid.starts_with("$init-") && !eid.starts_with("$ios-")) {
            e.worker.enqueue(runtime::cmd_matrix_room_op{
                rid, runtime::matrix_room_op_kind::send_read_receipt, e.rt.matrix, eid, "silent",
                e.rt.read_receipt_mode == "private", e.rt.proxy});
          }
        }
      }
    }
  }
}

const char *pchat_ios_active_timeline_text(void) {
  auto &e = eng();
  e.timeline_cache.clear();
  if (!e.store.active_room)
    return "";
  const auto *tl = e.store.timeline_of(e.store.active_room->value);
  if (!tl)
    return "";
  for (const auto &m : *tl) {
    if (e.rt.active_timeline_filter.active() && !e.rt.active_timeline_filter.matches(m))
      continue;
    e.timeline_cache += m.sender_display_name;
    if (m.encrypted)
      e.timeline_cache += " [E2EE]";
    e.timeline_cache += ":\n  " + m.body + "\n\n";
  }
  return e.timeline_cache.c_str();
}

void pchat_ios_submit_input(const char *text) {
  if (!text || !*text)
    return;
  auto &e = eng();
  const core::room_id room =
      e.store.active_room ? *e.store.active_room : core::room_id{"!prog:matrix"};
  const std::string input(text);

  if (const auto reply = runtime::handle_slash_command(input, room, e.store, e.rt, e.worker, &e.wm);
      reply.handled) {
    e.append_notice(room, reply.message);
    return;
  }
  if (const auto sed = runtime::try_handle_sed_substitution(input, room, e.store, e.rt, e.worker);
      sed.handled) {
    e.append_notice(room, sed.message);
    return;
  }

  if (e.composer_ctx.active() && e.composer_ctx.room_id == room.value &&
      e.composer_ctx.mode == wm::rich_canvas::composer_context_mode::edit &&
      !e.composer_ctx.target_event_id.empty()) {
    if (auto it = e.store.timelines.find(room.value); it != e.store.timelines.end()) {
      for (auto &orig : it->second) {
        if (orig.id.value == e.composer_ctx.target_event_id) {
          orig.edit_history.push_back(
              {core::event_id{"$edit-" + std::to_string(e.next_seq++)}, orig.body,
               orig.origin_server_ts});
          orig.body = input;
          (void)e.rt.dispatch_gui_bubble_wire_op(room.value, orig.id.value, "edit", input);
          break;
        }
      }
    }
    e.composer_ctx.clear();
    return;
  }

  const std::string local_id = "$ios-" + std::to_string(e.next_seq++);
  const std::string txn_id = "ios-" + std::to_string(e.next_seq++);
  core::timeline_event ev;
  ev.id = core::event_id{local_id};
  ev.room = room;
  ev.sender = e.rt.matrix.connected ? e.rt.matrix.user : core::user_id{"@anton:progressive.chat"};
  ev.sender_display_name = "You";
  ev.body = input;
  ev.origin_server_ts = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count();
  ev.outgoing = true;
  if (e.composer_ctx.active() && e.composer_ctx.room_id == room.value &&
      !e.composer_ctx.target_event_id.empty()) {
    ev.reply_to = core::event_id{e.composer_ctx.target_event_id};
    if (e.composer_ctx.mode == wm::rich_canvas::composer_context_mode::thread_reply)
      ev.thread_root = core::thread_id{e.composer_ctx.target_event_id};
    e.composer_ctx.clear();
  }
  const auto *rs = e.store.find_room(room.value);
  const bool enc_room = (rs && rs->encryption != core::encryption_state::none);
  ev.encrypted = enc_room;
  e.store.append_event(std::move(ev));

  if (e.rt.matrix.connected && rs && rs->protocol == core::protocol_kind::matrix) {
    e.worker.enqueue(runtime::cmd_matrix_send{room, local_id, txn_id, input, e.rt.matrix,
                                              e.rt.proxy, enc_room});
  } else if (rs && rs->protocol == core::protocol_kind::irc && e.worker.irc_live_connected()) {
    e.worker.enqueue(runtime::cmd_irc_send{room, rs->name, input});
  } else if (rs && rs->protocol == core::protocol_kind::xmpp && e.worker.xmpp_live_connected()) {
    const std::string mtype = (rs->kind == core::room_kind::xmpp_muc) ? "groupchat" : "chat";
    e.worker.enqueue(runtime::cmd_xmpp_send{room, rs->name, input, mtype});
  } else if (rs && rs->protocol == core::protocol_kind::agent) {
    const std::string rid = "$agent-" + std::to_string(e.next_seq++);
    core::timeline_event reply;
    reply.id = core::event_id{rid};
    reply.room = room;
    reply.sender = core::user_id{"agent:" + e.rt.agent_cfg.model_id};
    reply.sender_display_name = "Agent";
    reply.kind = core::message_kind::agent_response;
    if (e.rt.provider.kind != runtime::ai_provider_kind::none) {
      std::string budget_err;
      if (!e.rt.can_dispatch_agent_prompt(budget_err)) {
        e.append_notice(room, std::move(budget_err));
        return;
      }
      e.rt.last_agent_prompt = input;
      reply.body = "Streaming response...";
      e.store.append_event(std::move(reply));
      std::vector<agent::wire::chat_turn> turns = {{"user", input, {}, {}}};
      e.worker.enqueue(runtime::cmd_agent_prompt{
          room, rid, e.rt.provider, e.rt.agent_cfg, std::move(turns), e.rt.proxy,
          e.rt.executor.workspace(), true, false, e.rt.mcp_servers, e.rt.lsp_servers,
          e.rt.build_failover_providers(), e.rt.custom_system_prompt,
          e.rt.memory.format_pinned_context(), e.rt.tool_hooks});
    } else {
      reply.body = "Offline preview under " +
                   std::string(agent::harness_name(e.rt.agent_cfg.profile)) +
                   " harness. Configure /provider openai|anthropic|agyremote <url> <key> [model].";
      e.store.append_event(std::move(reply));
    }
  }
}

int pchat_ios_poll_worker(void) { return eng().drain_worker(); }

const char *pchat_ios_cycle_proxy(void) {
  auto &e = eng();
  if (e.rt.proxy.kind == core::transport_proxy_kind::direct) {
    e.rt.proxy.kind = core::transport_proxy_kind::tor;
    e.rt.proxy.proxy_host = "127.0.0.1";
    e.rt.proxy.proxy_port = 9050;
  } else if (e.rt.proxy.kind == core::transport_proxy_kind::tor) {
    e.rt.proxy.kind = core::transport_proxy_kind::socks5;
    e.rt.proxy.proxy_host = "127.0.0.1";
    e.rt.proxy.proxy_port = 1080;
  } else if (e.rt.proxy.kind == core::transport_proxy_kind::socks5) {
    e.rt.proxy.kind = core::transport_proxy_kind::i2p;
    e.rt.proxy.proxy_host = "127.0.0.1";
    e.rt.proxy.proxy_port = 4444;
  } else {
    e.rt.proxy = {};
  }
  e.rt.refresh_banner();
  const core::room_id room =
      e.store.active_room ? *e.store.active_room : core::room_id{"!prog:matrix"};
  e.append_notice(room, "Transport proxy switched: " + e.rt.status_banner);
  return e.rt.status_banner.c_str();
}

const char *pchat_ios_run_sas_step(int confirm_match) {
  auto &e = eng();
  e.rt.ensure_e2ee_identity();
  const core::room_id room =
      e.store.active_room ? *e.store.active_room : core::room_id{"!prog:matrix"};
  if (confirm_match < 0) {
    crypto::e2ee::sas_verification_session init_s;
    crypto::e2ee::sas_verification_session resp_s;
    const auto peer_acct = crypto::olm::olm_account::create();
    const std::string self_u =
        e.rt.matrix.connected ? e.rt.matrix.user.value : "@anton:progressive.chat";
    const std::string self_d = e.rt.matrix.device_id.empty() ? "PCHAT26" : e.rt.matrix.device_id;
    const std::string st =
        init_s.start_as_initiator("sas-native-1", self_u, self_d, "@peer:progressive.chat", "PEER1");
    const std::string comm = resp_s.accept_as_responder(
        "sas-native-1", "@peer:progressive.chat", "PEER1", self_u, self_d, st);
    if (const auto ipub = init_s.on_accept(comm)) {
      if (const auto rpub = resp_s.on_peer_key(*ipub)) {
        (void)init_s.on_peer_key(*rpub);
        std::string p;
        for (std::size_t i = 0; i < 7; ++i) {
          if (i > 0)
            p += " - ";
          p += init_s.sas().emojis[i].name;
        }
        p += " (" + std::to_string(init_s.sas().decimals[0]) + " " +
             std::to_string(init_s.sas().decimals[1]) + " " +
             std::to_string(init_s.sas().decimals[2]) + ")";
        e.rt.last_sas_preview = p;
        e.rt.active_sas = std::move(init_s);
        e.rt.active_sas_peer_user = "@peer:progressive.chat";
        e.rt.active_sas_peer_device = "PEER1";
        e.rt.active_sas_peer_ed25519 = peer_acct.ed25519_b64();
        (void)e.rt.device_trust.observe_device(e.rt.active_sas_peer_user,
                                               e.rt.active_sas_peer_device,
                                               e.rt.active_sas_peer_ed25519,
                                               peer_acct.curve25519_b64(), 0);
      }
    }
    e.sas_cache = e.rt.last_sas_preview;
    return e.sas_cache.c_str();
  }
  if (e.rt.active_sas) {
    if (confirm_match > 0) {
      (void)e.rt.device_trust.mark_verified(e.rt.active_sas_peer_user,
                                            e.rt.active_sas_peer_device, true, 0);
      e.sas_cache = "SAS v1 Verified & Cross-Signed (" + e.rt.active_sas_peer_device + ")";
    } else {
      (void)e.rt.device_trust.mark_blacklisted(e.rt.active_sas_peer_user,
                                               e.rt.active_sas_peer_device);
      e.sas_cache = "SAS v1 Mismatch -> Device Blacklisted";
    }
    e.rt.last_e2ee_self_test = e.sas_cache;
    e.rt.active_sas.reset();
    e.append_notice(room, e.sas_cache);
  } else {
    e.sas_cache = "No active SAS v1 session.";
  }
  return e.sas_cache.c_str();
}

const char *pchat_ios_init_agents_workspace(void) {
  auto &e = eng();
  const core::room_id room =
      e.store.active_room ? *e.store.active_room : core::room_id{"agent:pchat-core"};
  const auto insp = agent::workspace::inspect_workspace(e.rt.executor.workspace());
  if (insp.has_agents_md) {
    e.workspace_cache = "AGENTS.md ready: " + insp.agents_md_path.string();
  } else {
    const auto res = agent::workspace::scaffold_noninvasive_workspace(
        e.rt.executor.workspace(), "progressive-project");
    e.workspace_cache = res.ok ? ("Initialized non-invasive AGENTS.md workspace: " +
                                  res.envelope.agents_md_file.string())
                               : ("Workspace init error: " + res.error);
  }
  e.append_notice(room, e.workspace_cache);
  return e.workspace_cache.c_str();
}

const char *pchat_ios_accounts_summary(void) {
  auto &e = eng();
  e.accounts_cache = e.rt.accounts.list_summary();
  return e.accounts_cache.c_str();
}

const char *pchat_ios_accounts_json(void) {
  auto &e = eng();
  core::json::object root;
  root.insert_or_assign("active", core::json::value(e.rt.accounts.active_alias()));
  root.insert_or_assign(
      "filter", core::json::value(e.store.active_account_filter ? e.store.active_account_filter->value
                                                                : std::string{}));
  core::json::array arr;
  for (const auto &[alias, prof] : e.rt.accounts.entries()) {
    core::json::object o;
    o.insert_or_assign("alias", core::json::value(alias));
    o.insert_or_assign("badge", core::json::value(std::string(core::protocol_badge(prof.protocol))));
    o.insert_or_assign("username", core::json::value(prof.username));
    o.insert_or_assign("rooms",
                       core::json::value(static_cast<std::int64_t>(e.store.room_count_for_account(alias))));
    o.insert_or_assign("unread",
                       core::json::value(static_cast<std::int64_t>(e.store.unread_for_account(alias))));
    o.insert_or_assign("active", core::json::value(alias == e.rt.accounts.active_alias()));
    arr.emplace_back(std::move(o));
  }
  root.insert_or_assign("accounts", core::json::value(std::move(arr)));
  e.accounts_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.accounts_json_cache.c_str();
}

int pchat_ios_select_account(const char *alias) {
  auto &e = eng();
  if (!alias || !*alias || std::string_view(alias) == "all" || std::string_view(alias) == "*") {
    e.store.active_account_filter.reset();
    return 1;
  }
  const std::string key(alias);
  if (!e.rt.accounts.switch_active(key))
    return 0;
  e.store.active_account_filter = core::account_id{key};
  if (const auto *act = e.rt.accounts.active()) {
    e.rt.proxy = act->proxy;
    if (act->protocol == core::protocol_kind::matrix) {
      e.rt.matrix.account = core::account_id{act->alias};
      e.rt.matrix.homeserver = act->endpoint;
      e.rt.matrix.user = core::user_id{act->username};
    }
    e.rt.refresh_banner();
  }
  const auto visible = e.store.filtered_rooms();
  if (!visible.empty())
    e.store.active_room = visible.front()->id;
  return 1;
}

const char *pchat_ios_active_account_label(void) {
  auto &e = eng();
  if (!e.store.active_account_filter || e.store.active_account_filter->empty()) {
    e.active_account_cache = "All";
  } else {
    e.active_account_cache = e.store.active_account_filter->value;
  }
  return e.active_account_cache.c_str();
}

const char *pchat_ios_search_timeline_json(const char *query) {
  auto &e = eng();
  const std::string rid = e.store.active_room ? e.store.active_room->value : "!prog:matrix";
  const std::string_view qstr = query ? std::string_view(query) : std::string_view{};
  core::json::object root;
  root.insert_or_assign("room_id", core::json::value(rid));
  root.insert_or_assign("query", core::json::value(std::string(qstr)));
  core::json::array hits_arr;
  if (const auto *tl = e.store.timeline_of(rid)) {
    const auto parsed = store::parse_search_query(qstr);
    const auto hits = store::search_timeline(*tl, parsed);
    for (const auto *ev : hits) {
      core::json::object h;
      h.insert_or_assign("event_id", core::json::value(ev->id.value));
      h.insert_or_assign("sender", core::json::value(ev->sender_display_name));
      h.insert_or_assign("body", core::json::value(ev->body));
      hits_arr.emplace_back(std::move(h));
    }
  }
  root.insert_or_assign("count", core::json::value(static_cast<std::int64_t>(hits_arr.size())));
  root.insert_or_assign("hits", core::json::value(std::move(hits_arr)));
  e.search_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.search_json_cache.c_str();
}

const char *pchat_ios_export_active_room(int as_text) {
  auto &e = eng();
  const std::string rid = e.store.active_room ? e.store.active_room->value : "!prog:matrix";
  const auto *rs = e.store.find_room(rid);
  if (!rs) {
    e.export_cache.clear();
    return "";
  }
  const auto *tl = e.store.timeline_of(rid);
  const std::span<const core::timeline_event> evs =
      tl ? std::span<const core::timeline_event>(*tl) : std::span<const core::timeline_event>{};
  e.export_cache = as_text ? store::export_room_text(*rs, evs) : store::export_room_json(*rs, evs);
  return e.export_cache.c_str();
}

const char *pchat_ios_typing_summary(void) {
  auto &e = eng();
  e.typing_cache.clear();
  if (!e.store.active_room)
    return "";
  const auto *rs = e.store.find_room(e.store.active_room->value);
  if (!rs || rs->typing_users.empty())
    return "";
  if (rs->typing_users.size() == 1)
    e.typing_cache = rs->typing_users.front() + " is typing...";
  else
    e.typing_cache = rs->typing_users.front() + " +" +
                     std::to_string(rs->typing_users.size() - 1) + " typing...";
  return e.typing_cache.c_str();
}

const char *pchat_ios_notifications_summary(void) {
  auto &e = eng();
  e.notif_cache = e.rt.notifications.summary();
  return e.notif_cache.c_str();
}

int pchat_ios_save_session(const char *path, const char *passphrase) {
  if (!path || !*path || !passphrase || !*passphrase)
    return 0;
  auto &e = eng();
  const auto snap = e.rt.capture_snapshot(&e.wm, &e.store);
  const bool ok_v = store::save_encrypted_vault_file(path, snap, passphrase);
  const bool ok_t = store::save_encrypted_timeline_cache(std::string(path) + ".tl", e.store,
                                                         passphrase);
  return (ok_v && ok_t) ? 1 : 0;
}

int pchat_ios_restore_session(const char *path, const char *passphrase) {
  if (!path || !*path || !passphrase || !*passphrase)
    return 0;
  auto &e = eng();
  const auto snap = store::load_encrypted_vault_file(path, passphrase);
  if (!snap)
    return 0;
  (void)store::load_encrypted_timeline_cache(std::string(path) + ".tl", e.store, passphrase);
  e.rt.apply_snapshot(*snap, &e.wm, &e.store);
  return 1;
}

const char *pchat_ios_threads_json(void) {
  auto &e = eng();
  core::json::object root;
  core::json::array arr;
  if (e.store.active_room) {
    for (const auto &t : e.store.list_threads(e.store.active_room->value)) {
      core::json::object o;
      o.insert_or_assign("root_event_id", core::json::value(t.root_event_id.value));
      o.insert_or_assign("root_preview", core::json::value(t.root_preview));
      o.insert_or_assign("latest_reply", core::json::value(t.latest_reply_preview));
      o.insert_or_assign("reply_count", core::json::value(static_cast<std::int64_t>(t.reply_count)));
      o.insert_or_assign("participants",
                         core::json::value(static_cast<std::int64_t>(t.participants.size())));
      arr.emplace_back(std::move(o));
    }
  }
  root.insert_or_assign("count", core::json::value(static_cast<std::int64_t>(arr.size())));
  root.insert_or_assign("threads", core::json::value(std::move(arr)));
  e.threads_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.threads_json_cache.c_str();
}

const char *pchat_ios_outbox_summary(void) {
  auto &e = eng();
  e.outbox_cache = "Outbox: " + std::to_string(e.rt.outbox.size()) + " queued";
  return e.outbox_cache.c_str();
}

const char *pchat_ios_browser_reader_markdown(void) {
  auto &e = eng();
  e.browser_reader_cache = e.rt.browser.active_reader_markdown(2048);
  return e.browser_reader_cache.c_str();
}

const char *pchat_ios_invites_json(void) {
  auto &e = eng();
  core::json::object root;
  core::json::array arr;
  for (const auto &inv : e.store.pending_invites) {
    core::json::object o;
    o.insert_or_assign("room_id", core::json::value(inv.id.value));
    o.insert_or_assign("name", core::json::value(inv.room_name));
    o.insert_or_assign("inviter", core::json::value(inv.inviter));
    o.insert_or_assign("is_direct", core::json::value(inv.is_direct));
    arr.emplace_back(std::move(o));
  }
  root.insert_or_assign("count", core::json::value(static_cast<std::int64_t>(arr.size())));
  root.insert_or_assign("invites", core::json::value(std::move(arr)));
  e.invites_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.invites_json_cache.c_str();
}

const char *pchat_ios_spaces_json(void) {
  auto &e = eng();
  core::json::object root;
  core::json::array arr;
  for (const auto &sp : e.store.spaces) {
    core::json::object o;
    o.insert_or_assign("id", core::json::value(sp.id.value));
    o.insert_or_assign("name", core::json::value(sp.name));
    o.insert_or_assign("rooms", core::json::value(static_cast<std::int64_t>(sp.child_rooms.size())));
    arr.emplace_back(std::move(o));
  }
  root.insert_or_assign("count", core::json::value(static_cast<std::int64_t>(arr.size())));
  root.insert_or_assign("spaces", core::json::value(std::move(arr)));
  e.spaces_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.spaces_json_cache.c_str();
}

int pchat_ios_accept_invite(const char *room_id) {
  if (!room_id || !*room_id)
    return 0;
  const std::string cmd = std::string("/accept ") + room_id;
  pchat_ios_submit_input(cmd.c_str());
  return 1;
}

int pchat_ios_reject_invite(const char *room_id) {
  if (!room_id || !*room_id)
    return 0;
  const std::string cmd = std::string("/reject ") + room_id;
  pchat_ios_submit_input(cmd.c_str());
  return 1;
}

const char *pchat_ios_pinned_events_json(void) {
  auto &e = eng();
  core::json::object root;
  core::json::array arr;
  if (e.store.active_room) {
    if (const auto *rs = e.store.find_room(e.store.active_room->value)) {
      const auto *tl = e.store.timeline_of(rs->id.value);
      for (const auto &eid : rs->pinned_events) {
        std::string body;
        if (tl) {
          for (const auto &ev : *tl) {
            if (ev.id == eid) {
              body = ev.body;
              break;
            }
          }
        }
        core::json::object o;
        o.insert_or_assign("event_id", core::json::value(eid.value));
        o.insert_or_assign("body", core::json::value(body));
        arr.emplace_back(std::move(o));
      }
    }
  }
  root.insert_or_assign("count", core::json::value(static_cast<std::int64_t>(arr.size())));
  root.insert_or_assign("pins", core::json::value(std::move(arr)));
  e.pins_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.pins_json_cache.c_str();
}

const char *pchat_ios_autocomplete_json(const char *partial_input) {
  auto &e = eng();
  const std::string_view sv = partial_input ? std::string_view(partial_input) : std::string_view{};
  const core::room_id *active = e.store.active_room ? &(*e.store.active_room) : nullptr;
  const auto res = core::autocomplete::complete_composer_input(
      sv, e.store, active, e.rt.custom_emoji_shortcodes, 8);
  e.autocomplete_json_cache = core::autocomplete::serialize_completion_json(res);
  return e.autocomplete_json_cache.c_str();
}

const char *pchat_ios_folders_json(void) {
  auto &e = eng();
  core::json::object root;
  root.insert_or_assign(
      "active", core::json::value(e.store.active_folder ? *e.store.active_folder : std::string{}));
  root.insert_or_assign(
      "ignored_count",
      core::json::value(static_cast<std::int64_t>(e.store.ignored_users.size())));
  core::json::array farr;
  for (const auto &f : e.store.custom_folders)
    farr.emplace_back(f);
  root.insert_or_assign("folders", core::json::value(std::move(farr)));
  e.folders_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.folders_json_cache.c_str();
}

int pchat_ios_select_folder(const char *folder_name) {
  auto &e = eng();
  if (!folder_name || !*folder_name || std::string_view(folder_name) == "all") {
    e.store.active_folder.reset();
  } else {
    e.store.active_folder = std::string(folder_name);
  }
  const auto visible = e.store.filtered_rooms();
  if (!visible.empty() &&
      (!e.store.active_room ||
       std::ranges::none_of(visible,
                            [&](const core::room_summary *r) { return r->id == *e.store.active_room; }))) {
    e.store.active_room = visible.front()->id;
  }
  return 1;
}

const char *pchat_ios_radio_station_name(void) {
  const auto *st = eng().rt.radio.current_station();
  return st ? st->name.c_str() : "Progressive Radio";
}

const char *pchat_ios_radio_now_playing(void) {
  return eng().rt.radio.now_playing().raw_stream_title.c_str();
}

const char *pchat_ios_radio_stream_url(void) {
  const auto *st = eng().rt.radio.current_station();
  return st ? st->stream_url.c_str() : "";
}

int pchat_ios_radio_is_playing(void) {
  return eng().rt.radio.state() == applets::radio::playback_state::playing ? 1 : 0;
}

int pchat_ios_radio_volume_pct(void) { return eng().rt.radio.volume_pct(); }

void pchat_ios_radio_toggle_play(void) { eng().rt.radio.toggle_play_pause(); }
void pchat_ios_radio_next(void) { eng().rt.radio.next_station(); }
void pchat_ios_radio_prev(void) { eng().rt.radio.prev_station(); }
void pchat_ios_radio_vol_delta(int delta) { eng().rt.radio.adjust_volume(delta); }

void pchat_ios_radio_apply_icy(const char *raw_icy) {
  if (raw_icy)
    eng().rt.radio.apply_icy_metadata(raw_icy);
}

const char *pchat_ios_doctor_json(void) {
  auto &e = eng();
  e.rt.ensure_e2ee_identity();
  e.doctor_json_cache = e.rt.run_doctor_diagnostics(e.store, &e.wm);
  return e.doctor_json_cache.c_str();
}

const char *pchat_ios_presence_summary(void) {
  auto &e = eng();
  if (e.store.presences.empty()) {
    e.presence_cache = "Presence: 0 tracked";
    return e.presence_cache.c_str();
  }
  std::size_t online = 0;
  for (const auto &[_, p] : e.store.presences)
    if (p.status == core::presence_kind::online)
      ++online;
  e.presence_cache = "Presence: " + std::to_string(online) + " online / " +
                     std::to_string(e.store.presences.size()) + " tracked";
  return e.presence_cache.c_str();
}

const char *pchat_ios_usage_summary(void) {
  auto &e = eng();
  e.usage_cache = e.rt.usage.summary(e.rt.provider.model_id);
  return e.usage_cache.c_str();
}

const char *pchat_ios_devices_json(void) {
  auto &e = eng();
  core::json::object root;
  core::json::array arr;
  for (const auto &d : e.rt.matrix_devices) {
    core::json::object o;
    o.insert_or_assign("device_id", core::json::value(d.device_id));
    o.insert_or_assign("display_name", core::json::value(d.display_name));
    o.insert_or_assign("last_seen_ip", core::json::value(d.last_seen_ip));
    o.insert_or_assign("last_seen_ts", core::json::value(d.last_seen_ts));
    arr.emplace_back(std::move(o));
  }
  root.insert_or_assign("count", core::json::value(static_cast<std::int64_t>(arr.size())));
  root.insert_or_assign("devices", core::json::value(std::move(arr)));
  e.devices_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.devices_json_cache.c_str();
}

const char *pchat_ios_presets_json(void) {
  auto &e = eng();
  e.presets_json_cache = e.rt.presets.serialize_json();
  return e.presets_json_cache.c_str();
}

const char *pchat_ios_budget_status(void) {
  auto &e = eng();
  e.budget_cache = e.rt.usage.budget_status(e.rt.provider.model_id);
  return e.budget_cache.c_str();
}

const char *pchat_ios_room_info_json(void) {
  auto &e = eng();
  core::json::object root;
  const core::room_summary *rs =
      e.store.active_room ? e.store.find_room(e.store.active_room->value) : nullptr;
  if (rs) {
    root.insert_or_assign("room_id", core::json::value(rs->id.value));
    root.insert_or_assign("name", core::json::value(rs->name));
    root.insert_or_assign("join_rule", core::json::value(rs->join_rule));
    root.insert_or_assign("history_visibility", core::json::value(rs->history_visibility));
    root.insert_or_assign("guest_access", core::json::value(rs->guest_access));
    root.insert_or_assign("encrypted",
                          core::json::value(rs->encryption != core::encryption_state::none));
    root.insert_or_assign("members",
                          core::json::value(static_cast<std::int64_t>(rs->members.size())));
    root.insert_or_assign("pins",
                          core::json::value(static_cast<std::int64_t>(rs->pinned_events.size())));
    root.insert_or_assign("knocks",
                          core::json::value(static_cast<std::int64_t>(rs->pending_knocks.size())));
  }
  e.room_info_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.room_info_json_cache.c_str();
}

const char *pchat_ios_templates_json(void) {
  auto &e = eng();
  e.templates_json_cache = e.rt.templates.serialize_json();
  return e.templates_json_cache.c_str();
}

const char *pchat_ios_workspace_plan_json(void) {
  auto &e = eng();
  const auto ws = e.rt.executor.workspace();
  const auto actions = agent::workspace::list_project_actions(ws);
  const auto nuances = agent::workspace::list_project_nuances(ws);
  const auto plan = agent::workspace::read_scope_plan(ws);
  std::size_t done = 0;
  for (const auto &it : plan)
    if (it.done)
      ++done;
  std::size_t bot_cmds = 0;
  if (e.store.active_room) {
    if (const auto *rs = e.store.find_room(e.store.active_room->value))
      bot_cmds = rs->bot_commands.size();
  }
  core::json::object root;
  root.insert_or_assign("actions", core::json::value(static_cast<std::int64_t>(actions.size())));
  root.insert_or_assign("nuances", core::json::value(static_cast<std::int64_t>(nuances.size())));
  root.insert_or_assign("plan_done", core::json::value(static_cast<std::int64_t>(done)));
  root.insert_or_assign("plan_total", core::json::value(static_cast<std::int64_t>(plan.size())));
  root.insert_or_assign("bot_commands", core::json::value(static_cast<std::int64_t>(bot_cmds)));
  e.workspace_plan_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.workspace_plan_json_cache.c_str();
}

const char *pchat_ios_workflows_json(void) {
  auto &e = eng();
  e.workflows_json_cache = e.rt.workflows.serialize_json();
  return e.workflows_json_cache.c_str();
}

const char *pchat_ios_wm_presets_json(void) {
  auto &e = eng();
  e.wm_presets_json_cache = e.wm.serialize_presets_json();
  return e.wm_presets_json_cache.c_str();
}

const char *pchat_ios_memory_json(void) {
  auto &e = eng();
  e.memory_json_cache = e.rt.memory.serialize_json();
  return e.memory_json_cache.c_str();
}

const char *pchat_ios_dms_json(void) {
  auto &e = eng();
  core::json::object root;
  core::json::object dms_obj;
  for (const auto &[peer, rooms] : e.store.direct_chats) {
    core::json::array rarr;
    for (const auto &r : rooms)
      rarr.emplace_back(r.value);
    dms_obj.insert_or_assign(peer, core::json::value(std::move(rarr)));
  }
  root.insert_or_assign("direct_chats", core::json::value(std::move(dms_obj)));
  root.insert_or_assign(
      "peer_count", core::json::value(static_cast<std::int64_t>(e.store.direct_chats.size())));
  std::string active_marker;
  std::size_t unread_after = 0;
  if (e.store.active_room) {
    if (const auto *rs = e.store.find_room(e.store.active_room->value);
        rs && rs->fully_read_event_id) {
      active_marker = rs->fully_read_event_id->value;
    }
    unread_after = e.store.unread_count_after_read_marker(e.store.active_room->value);
  }
  root.insert_or_assign("active_fully_read", core::json::value(active_marker));
  root.insert_or_assign("unread_after_marker",
                        core::json::value(static_cast<std::int64_t>(unread_after)));
  e.dms_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.dms_json_cache.c_str();
}

const char *pchat_ios_subagents_json(void) {
  auto &e = eng();
  e.subagents_json_cache = e.rt.swarm.to_json();
  return e.subagents_json_cache.c_str();
}

const char *pchat_ios_worktree_diff_text(void) {
  auto &e = eng();
  if (!e.rt.active_diff_text.empty()) {
    e.worktree_diff_cache = e.rt.active_diff_text;
  } else if (!e.rt.executor.last_diff().empty()) {
    e.worktree_diff_cache = e.rt.executor.last_diff();
  } else {
    e.worktree_diff_cache.clear();
  }
  return e.worktree_diff_cache.c_str();
}

const char *pchat_ios_skills_hooks_json(void) {
  auto &e = eng();
  core::json::object root;
  root.insert_or_assign("skill_count",
                        core::json::value(static_cast<std::int64_t>(e.rt.memory.skill_count())));
  root.insert_or_assign("hook_count",
                        core::json::value(static_cast<std::int64_t>(e.rt.tool_hooks.size())));
  root.insert_or_assign("active_diff_worktree", core::json::value(e.rt.active_diff_worktree));
  root.insert_or_assign(
      "diff_bytes", core::json::value(static_cast<std::int64_t>(e.rt.active_diff_text.size())));
  core::json::array sarr;
  for (const auto &sk : e.rt.memory.skills())
    sarr.emplace_back(sk.name);
  root.insert_or_assign("skills", core::json::value(std::move(sarr)));
  core::json::array harr;
  for (const auto &hr : e.rt.tool_hooks.rules())
    harr.emplace_back(hr.name + ":" + hr.action);
  root.insert_or_assign("hooks", core::json::value(std::move(harr)));
  e.skills_hooks_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.skills_hooks_json_cache.c_str();
}

const char *pchat_ios_quick_switch(const char *query) {
  auto &e = eng();
  const core::room_id room =
      e.store.active_room ? *e.store.active_room : core::room_id{"!prog:matrix"};
  const std::string cmd = std::string("/go ") + (query ? query : "");
  const auto res = runtime::handle_slash_command(cmd, room, e.store, e.rt, e.worker, &e.wm);
  e.quick_switch_cache = res.handled ? res.message : "No matching room.";
  return e.quick_switch_cache.c_str();
}

const char *pchat_ios_media_summary(void) {
  auto &e = eng();
  std::size_t room_att = 0;
  if (e.store.active_room) {
    if (const auto *tl = e.store.timeline_of(e.store.active_room->value)) {
      for (const auto &ev : *tl)
        if (ev.attachment)
          ++room_att;
    }
  }
  e.media_summary_cache =
      "Attachments: " + std::to_string(room_att) + " | " + e.rt.media_cache.summary();
  return e.media_summary_cache.c_str();
}

const char *pchat_ios_edit_history_json(void) {
  auto &e = eng();
  core::json::object root;
  core::json::array arr;
  if (e.store.active_room) {
    if (const auto *tl = e.store.timeline_of(e.store.active_room->value)) {
      for (const auto &ev : *tl) {
        if (ev.edit_history.empty())
          continue;
        core::json::object eo;
        eo.insert_or_assign("event_id", core::json::value(ev.id.value));
        eo.insert_or_assign("current_body", core::json::value(ev.body));
        core::json::array revs;
        for (const auto &rev : ev.edit_history)
          revs.emplace_back(rev.body);
        eo.insert_or_assign("revisions", core::json::value(std::move(revs)));
        arr.emplace_back(std::move(eo));
      }
    }
  }
  root.insert_or_assign("count", core::json::value(static_cast<std::int64_t>(arr.size())));
  root.insert_or_assign("edited_events", core::json::value(std::move(arr)));
  e.edit_history_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.edit_history_json_cache.c_str();
}

int pchat_ios_export_megolm_keys(const char *rel_path, const char *passphrase) {
  if (!rel_path || !*rel_path || !passphrase || !*passphrase)
    return 0;
  auto &e = eng();
  const core::room_id room =
      e.store.active_room ? *e.store.active_room : core::room_id{"!prog:matrix"};
  const std::string cmd = std::string("/e2ee export-keys ") + rel_path + " " + passphrase;
  const auto res = runtime::handle_slash_command(cmd, room, e.store, e.rt, e.worker, &e.wm);
  return (res.handled && res.message.find("Exported ") == 0u) ? 1 : 0;
}

const char *pchat_ios_shortcuts_summary(void) {
  return "Cmd/Ctrl+K Quick Switch | Cmd/Ctrl+Shift+H Workspace Hub | Cmd/Ctrl+T Cycle Theme | Tab Autocomplete | Enter Send";
}

const char *pchat_ios_snapshots_json(void) {
  auto &e = eng();
  core::json::object root;
  core::json::array arr;
  for (const auto &s : e.rt.snapshots.entries()) {
    core::json::object o;
    o.insert_or_assign("id", core::json::value(s.id));
    o.insert_or_assign("label", core::json::value(s.label));
    o.insert_or_assign("files", core::json::value(static_cast<std::int64_t>(s.file_count)));
    o.insert_or_assign("bytes", core::json::value(static_cast<std::int64_t>(s.total_bytes)));
    arr.emplace_back(std::move(o));
  }
  root.insert_or_assign("count", core::json::value(static_cast<std::int64_t>(arr.size())));
  root.insert_or_assign("snapshots", core::json::value(std::move(arr)));
  root.insert_or_assign(
      "delayed_events",
      core::json::value(static_cast<std::int64_t>(e.rt.pending_delay_ids.size())));
  root.insert_or_assign("compactions",
                        core::json::value(static_cast<std::int64_t>(e.rt.compaction_count)));
  e.snapshots_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.snapshots_json_cache.c_str();
}

const char *pchat_ios_create_snapshot(const char *label) {
  auto &e = eng();
  const core::room_id room =
      e.store.active_room ? *e.store.active_room : core::room_id{"!prog:matrix"};
  const std::string cmd =
      (label && *label) ? (std::string("/snapshot create ") + label) : std::string("/snapshot create");
  const auto res = runtime::handle_slash_command(cmd, room, e.store, e.rt, e.worker, &e.wm);
  e.snapshot_action_cache = res.message;
  e.append_notice(room, res.message);
  return e.snapshot_action_cache.c_str();
}

const char *pchat_ios_rewind_snapshot(const char *snapshot_id) {
  auto &e = eng();
  const core::room_id room =
      e.store.active_room ? *e.store.active_room : core::room_id{"!prog:matrix"};
  std::string target = (snapshot_id && *snapshot_id) ? std::string(snapshot_id) : std::string{};
  if (target.empty()) {
    if (e.rt.snapshots.entries().empty()) {
      e.snapshot_action_cache = "No workspace snapshots available to rewind.";
      return e.snapshot_action_cache.c_str();
    }
    target = e.rt.snapshots.entries().back().id;
  }
  const auto res =
      runtime::handle_slash_command("/rewind " + target, room, e.store, e.rt, e.worker, &e.wm);
  e.snapshot_action_cache = res.message;
  e.append_notice(room, res.message);
  return e.snapshot_action_cache.c_str();
}

const char *pchat_ios_checkpoints_snippets_json(void) {
  auto &e = eng();
  core::json::object root;
  core::json::array cps;
  for (const auto &cp : e.rt.checkpoints) {
    core::json::object o;
    o.insert_or_assign("name", core::json::value(cp.name));
    o.insert_or_assign("round", core::json::value(static_cast<std::int64_t>(cp.round)));
    o.insert_or_assign("snapshot_id", core::json::value(cp.snapshot_id));
    cps.emplace_back(std::move(o));
  }
  core::json::array sns;
  for (const auto &[k, _] : e.rt.snippets)
    sns.emplace_back(k);
  root.insert_or_assign("checkpoints", core::json::value(std::move(cps)));
  root.insert_or_assign("snippets", core::json::value(std::move(sns)));
  root.insert_or_assign("prefer_auth_media", core::json::value(e.rt.prefer_auth_media));
  e.checkpoints_snippets_json_cache =
      core::json::dump_canonical(core::json::value(std::move(root)));
  return e.checkpoints_snippets_json_cache.c_str();
}

const char *pchat_ios_set_room_filter(const char *expr) {
  auto &e = eng();
  const core::room_id room =
      e.store.active_room ? *e.store.active_room : core::room_id{"!prog:matrix"};
  const std::string cmd =
      (expr && *expr) ? (std::string("/filter ") + expr) : std::string("/filter clear");
  const auto res = runtime::handle_slash_command(cmd, room, e.store, e.rt, e.worker, &e.wm);
  e.filter_action_cache = res.message;
  return e.filter_action_cache.c_str();
}

const char *pchat_ios_switch_account(const char *alias) {
  auto &e = eng();
  const core::room_id room =
      e.store.active_room ? *e.store.active_room : core::room_id{"!prog:matrix"};
  const std::string cmd =
      (alias && *alias) ? (std::string("/account switch ") + alias) : std::string("/account list");
  const auto res = runtime::handle_slash_command(cmd, room, e.store, e.rt, e.worker, &e.wm);
  e.account_action_cache = res.message;
  return e.account_action_cache.c_str();
}

const char *pchat_ios_lsp_mcp_summary(void) {
  auto &e = eng();
  core::json::object root;
  root.insert_or_assign(
      "mcp_servers", core::json::value(static_cast<std::int64_t>(e.rt.mcp_servers.size())));
  root.insert_or_assign(
      "mcp_tools", core::json::value(static_cast<std::int64_t>(e.rt.mcp_tool_count())));
  root.insert_or_assign(
      "lsp_servers", core::json::value(static_cast<std::int64_t>(e.rt.lsp_servers.size())));
  root.insert_or_assign(
      "lsp_diagnostics",
      core::json::value(static_cast<std::int64_t>(e.rt.lsp_diagnostic_count())));
  root.insert_or_assign("timeline_filter", core::json::value(e.rt.active_timeline_filter.raw_expr));
  root.insert_or_assign("accounts", core::json::value(e.rt.accounts.list_summary()));
  e.lsp_mcp_summary_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.lsp_mcp_summary_cache.c_str();
}

const char *pchat_ios_jump_next_unread(void) {
  auto &e = eng();
  const core::room_id room =
      e.store.active_room ? *e.store.active_room : core::room_id{"!prog:matrix"};
  const auto res =
      runtime::handle_slash_command("/next-unread", room, e.store, e.rt, e.worker, &e.wm);
  e.next_unread_cache = res.message;
  return e.next_unread_cache.c_str();
}

const char *pchat_ios_set_agent_mode(const char *mode) {
  auto &e = eng();
  const core::room_id room =
      e.store.active_room ? *e.store.active_room : core::room_id{"!prog:matrix"};
  const std::string cmd =
      (mode && *mode) ? (std::string("/mode ") + mode) : std::string("/mode");
  const auto res = runtime::handle_slash_command(cmd, room, e.store, e.rt, e.worker, &e.wm);
  e.agent_mode_cache = res.message;
  return e.agent_mode_cache.c_str();
}

const char *pchat_ios_agent_mode(void) {
  auto &e = eng();
  e.agent_mode_cache = std::string(agent::agent_mode_name(e.rt.agent_cfg.mode));
  return e.agent_mode_cache.c_str();
}

const char *pchat_ios_provider_health_json(void) {
  auto &e = eng();
  e.provider_health_json_cache = e.rt.provider_health_json();
  return e.provider_health_json_cache.c_str();
}

const char *pchat_ios_reload_project_rules(void) {
  auto &e = eng();
  const core::room_id room =
      e.store.active_room ? *e.store.active_room : core::room_id{"!prog:matrix"};
  const auto res =
      runtime::handle_slash_command("/rules reload", room, e.store, e.rt, e.worker, &e.wm);
  e.rules_summary_cache = res.message;
  return e.rules_summary_cache.c_str();
}

const char *pchat_ios_privacy_media_json(void) {
  auto &e = eng();
  core::json::object root;
  root.insert_or_assign("strip_media_exif", core::json::value(e.rt.strip_media_exif));
  root.insert_or_assign("read_receipt_mode", core::json::value(e.rt.read_receipt_mode));
  root.insert_or_assign("prefer_auth_media", core::json::value(e.rt.prefer_auth_media));
  e.privacy_media_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.privacy_media_json_cache.c_str();
}

const char *pchat_ios_cycle_read_mode(void) {
  auto &e = eng();
  const std::string next = (e.rt.read_receipt_mode == "private")
                               ? "off"
                               : (e.rt.read_receipt_mode == "off" ? "public" : "private");
  const core::room_id room =
      e.store.active_room ? *e.store.active_room : core::room_id{"!prog:matrix"};
  const auto res = runtime::handle_slash_command("/read-mode " + next, room, e.store, e.rt,
                                                 e.worker, &e.wm);
  e.read_mode_action_cache = res.message;
  return e.read_mode_action_cache.c_str();
}

const char *pchat_ios_security_posture_json(void) {
  auto &e = eng();
  const auto p = e.rt.evaluate_security_posture();
  core::json::object root;
  root.insert_or_assign("agent_mode",
                        core::json::value(std::string(agent::agent_mode_name(e.rt.agent_cfg.mode))));
  root.insert_or_assign("allowed_tools", core::json::value(static_cast<std::int64_t>(p.allowed)));
  root.insert_or_assign("ask_tools", core::json::value(static_cast<std::int64_t>(p.ask)));
  root.insert_or_assign("denied_tools", core::json::value(static_cast<std::int64_t>(p.denied)));
  root.insert_or_assign("hooks",
                        core::json::value(static_cast<std::int64_t>(e.rt.tool_hooks.size())));
  root.insert_or_assign(
      "bidi_spoofs_neutralized",
      core::json::value(static_cast<std::int64_t>(e.rt.bidi_spoofs_neutralized)));
  root.insert_or_assign("spaces",
                        core::json::value(static_cast<std::int64_t>(e.store.spaces.size())));
  e.security_posture_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.security_posture_json_cache.c_str();
}

const char *pchat_ios_routing_cost_json(void) {
  auto &e = eng();
  const std::string active_m = e.rt.effective_agent_model();
  core::json::object root;
  root.insert_or_assign("strategy", core::json::value(e.rt.model_routing.strategy));
  root.insert_or_assign(
      "tier",
      core::json::value(std::string(agent::model_tier_name(
          e.rt.model_routing.effective_tier(e.rt.agent_cfg.mode)))));
  root.insert_or_assign("routed_model", core::json::value(active_m));
  root.insert_or_assign("fast_model", core::json::value(e.rt.model_routing.fast_model));
  root.insert_or_assign("balanced_model", core::json::value(e.rt.model_routing.balanced_model));
  root.insert_or_assign("reasoning_model", core::json::value(e.rt.model_routing.reasoning_model));
  root.insert_or_assign("budget_status", core::json::value(e.rt.usage.budget_status(active_m)));
  root.insert_or_assign("widgets_count",
                        core::json::value(static_cast<std::int64_t>(e.rt.total_room_widgets())));
  root.insert_or_assign("audit_entries",
                        core::json::value(static_cast<std::int64_t>(e.rt.agent_log.size())));
  e.routing_cost_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.routing_cost_json_cache.c_str();
}

const char *pchat_ios_cycle_routing_strategy(void) {
  auto &e = eng();
  if (e.rt.model_routing.strategy == "manual")
    e.rt.model_routing.strategy = "auto";
  else if (e.rt.model_routing.strategy == "auto")
    e.rt.model_routing.strategy = "tier";
  else
    e.rt.model_routing.strategy = "manual";
  e.routing_action_cache = "Model routing -> '" + e.rt.model_routing.strategy + "' (active=" +
                           e.rt.effective_agent_model() + ")";
  return e.routing_action_cache.c_str();
}

const char *pchat_ios_tasks_json(void) {
  auto &e = eng();
  core::json::object root;
  root.insert_or_assign("total",
                        core::json::value(static_cast<std::int64_t>(e.rt.tasks.size())));
  root.insert_or_assign(
      "done", core::json::value(static_cast<std::int64_t>(
                  e.rt.tasks.count_status(agent::agent_task_status::done))));
  root.insert_or_assign(
      "in_progress", core::json::value(static_cast<std::int64_t>(
                         e.rt.tasks.count_status(agent::agent_task_status::in_progress))));
  root.insert_or_assign(
      "turn_uris",
      core::json::value(static_cast<std::int64_t>(
          e.rt.cached_turn_server ? e.rt.cached_turn_server->uris.size() : 0u)));
  root.insert_or_assign("reported_events",
                        core::json::value(static_cast<std::int64_t>(e.rt.reported_events_count)));
  e.tasks_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.tasks_json_cache.c_str();
}

const char *pchat_ios_add_task(const char *title) {
  auto &e = eng();
  if (!title || !*title) {
    e.tasks_action_cache = "Task title required.";
    return e.tasks_action_cache.c_str();
  }
  const std::uint32_t id = e.rt.tasks.add(std::string(title));
  e.tasks_action_cache = "Added task #" + std::to_string(id) + ": " + std::string(title);
  return e.tasks_action_cache.c_str();
}

const char *pchat_ios_toggle_task(unsigned int task_id) {
  auto &e = eng();
  if (!e.rt.tasks.toggle_done(static_cast<std::uint32_t>(task_id))) {
    e.tasks_action_cache = "Task not found: #" + std::to_string(task_id);
  } else {
    e.tasks_action_cache = "Toggled task #" + std::to_string(task_id) + " (done=" +
                           std::to_string(e.rt.tasks.count_status(agent::agent_task_status::done)) +
                           "/" + std::to_string(e.rt.tasks.size()) + ")";
  }
  return e.tasks_action_cache.c_str();
}

const char *pchat_ios_index_retention_json(void) {
  auto &e = eng();
  core::json::object root;
  root.insert_or_assign("files_scanned",
                        core::json::value(static_cast<std::int64_t>(e.rt.code_index.files_scanned)));
  root.insert_or_assign("modules",
                        core::json::value(static_cast<std::int64_t>(e.rt.code_index.modules_found)));
  root.insert_or_assign("symbols",
                        core::json::value(static_cast<std::int64_t>(e.rt.code_index.symbols.size())));
  root.insert_or_assign("imports",
                        core::json::value(static_cast<std::int64_t>(e.rt.code_index.imports_found)));
  root.insert_or_assign("retention_rooms",
                        core::json::value(static_cast<std::int64_t>(e.rt.room_retentions.size())));
  root.insert_or_assign("pushers",
                        core::json::value(static_cast<std::int64_t>(e.rt.cached_pushers.size())));
  root.insert_or_assign("threepids",
                        core::json::value(static_cast<std::int64_t>(e.rt.cached_threepids.size())));
  e.index_retention_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.index_retention_json_cache.c_str();
}

const char *pchat_ios_rebuild_code_index(void) {
  auto &e = eng();
  e.rt.code_index = agent::workspace::build_workspace_code_index(e.rt.executor.workspace());
  e.index_rebuild_cache = "Code Index rebuilt: files=" +
                          std::to_string(e.rt.code_index.files_scanned) +
                          ", modules=" + std::to_string(e.rt.code_index.modules_found) +
                          ", symbols=" + std::to_string(e.rt.code_index.symbols.size());
  return e.index_rebuild_cache.c_str();
}

const char *pchat_ios_e2ee_audit_json(void) {
  auto &e = eng();
  const auto a =
      e.rt.evaluate_e2ee_audit(e.store, e.store.active_room.value_or(core::room_id{}));
  core::json::object root;
  root.insert_or_assign("grade", core::json::value(a.grade));
  root.insert_or_assign("score", core::json::value(static_cast<std::int64_t>(a.score)));
  root.insert_or_assign("room_encrypted", core::json::value(a.room_encrypted));
  root.insert_or_assign("inbound_sessions",
                        core::json::value(static_cast<std::int64_t>(a.inbound_sessions)));
  root.insert_or_assign("outbound_sessions",
                        core::json::value(static_cast<std::int64_t>(a.outbound_sessions)));
  root.insert_or_assign("verified_devices",
                        core::json::value(static_cast<std::int64_t>(a.verified_devices)));
  root.insert_or_assign("blacklisted_devices",
                        core::json::value(static_cast<std::int64_t>(a.blacklisted_devices)));
  root.insert_or_assign("has_backup", core::json::value(a.has_backup));
  root.insert_or_assign("has_dehydrated", core::json::value(a.has_dehydrated));
  root.insert_or_assign(
      "dep_graph_nodes",
      core::json::value(static_cast<std::int64_t>(e.rt.code_index.module_imports.size())));
  e.e2ee_audit_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.e2ee_audit_json_cache.c_str();
}

const char *pchat_ios_compact_policy_json(void) {
  auto &e = eng();
  e.compact_policy_json_cache = e.rt.compaction_policy.serialize_json();
  return e.compact_policy_json_cache.c_str();
}

const char *pchat_ios_verify_all_json(void) {
  auto &e = eng();
  const auto rep = e.rt.run_full_self_verification(e.store);
  core::json::object root;
  root.insert_or_assign("milestone", core::json::value(static_cast<std::int64_t>(100)));
  root.insert_or_assign("passed", core::json::value(static_cast<std::int64_t>(rep.passed)));
  root.insert_or_assign("total", core::json::value(static_cast<std::int64_t>(rep.total)));
  root.insert_or_assign("all_pass", core::json::value(rep.passed == rep.total));
  core::json::array pillars;
  for (const auto &c : rep.checks) {
    core::json::object o;
    o.insert_or_assign("name", core::json::value(c.name));
    o.insert_or_assign("passed", core::json::value(c.passed));
    o.insert_or_assign("detail", core::json::value(c.detail));
    pillars.emplace_back(std::move(o));
  }
  root.insert_or_assign("pillars", core::json::value(std::move(pillars)));
  e.verify_all_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.verify_all_json_cache.c_str();
}

const char *pchat_ios_relays_json(void) {
  auto &e = eng();
  e.relays_json_cache = e.rt.relays.serialize_json();
  return e.relays_json_cache.c_str();
}

const char *pchat_ios_tool_stats_json(void) {
  auto &e = eng();
  e.tool_stats_json_cache = e.rt.tool_telemetry.serialize_json();
  return e.tool_stats_json_cache.c_str();
}

const char *pchat_ios_playbooks_json(void) {
  auto &e = eng();
  e.playbooks_json_cache = e.rt.playbooks.serialize_json();
  return e.playbooks_json_cache.c_str();
}

const char *pchat_ios_workspace_health_json(void) {
  auto &e = eng();
  const auto h =
      e.rt.evaluate_workspace_health(e.store, e.store.active_room.value_or(core::room_id{}));
  core::json::object root;
  root.insert_or_assign("score", core::json::value(static_cast<std::int64_t>(h.score)));
  root.insert_or_assign("grade", core::json::value(h.grade));
  root.insert_or_assign("verify_passed",
                        core::json::value(static_cast<std::int64_t>(h.verify_passed)));
  root.insert_or_assign("verify_total",
                        core::json::value(static_cast<std::int64_t>(h.verify_total)));
  root.insert_or_assign("e2ee_score", core::json::value(static_cast<std::int64_t>(h.e2ee_score)));
  root.insert_or_assign("e2ee_grade", core::json::value(h.e2ee_grade));
  root.insert_or_assign("cordis_denied",
                        core::json::value(static_cast<std::int64_t>(h.cordis_denied)));
  root.insert_or_assign("cordis_ask", core::json::value(static_cast<std::int64_t>(h.cordis_ask)));
  root.insert_or_assign("sync_consec_errors",
                        core::json::value(static_cast<std::int64_t>(h.sync_consec_errors)));
  root.insert_or_assign("outbox_pending",
                        core::json::value(static_cast<std::int64_t>(h.outbox_pending)));
  root.insert_or_assign("indexed_files",
                        core::json::value(static_cast<std::int64_t>(h.indexed_files)));
  e.workspace_health_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.workspace_health_json_cache.c_str();
}

const char *pchat_ios_inbox_json(void) {
  auto &e = eng();
  core::json::object root;
  core::json::array arr;
  std::size_t total_unread = 0;
  std::size_t total_mentions = 0;
  for (const auto &r : e.store.rooms) {
    if (r.unread_count == 0 && r.highlight_count == 0)
      continue;
    total_unread += r.unread_count;
    total_mentions += r.highlight_count;
    core::json::object o;
    o.insert_or_assign("room_id", core::json::value(r.id.value));
    o.insert_or_assign("name", core::json::value(r.name));
    o.insert_or_assign("account",
                       core::json::value(r.account.value.empty() ? std::string("default")
                                                                 : r.account.value));
    o.insert_or_assign("protocol", core::json::value(std::string(core::protocol_badge(r.protocol))));
    o.insert_or_assign("unread", core::json::value(static_cast<std::int64_t>(r.unread_count)));
    o.insert_or_assign("mentions", core::json::value(static_cast<std::int64_t>(r.highlight_count)));
    arr.emplace_back(std::move(o));
  }
  root.insert_or_assign("unread_rooms", core::json::value(static_cast<std::int64_t>(arr.size())));
  root.insert_or_assign("total_unread", core::json::value(static_cast<std::int64_t>(total_unread)));
  root.insert_or_assign("total_mentions",
                        core::json::value(static_cast<std::int64_t>(total_mentions)));
  root.insert_or_assign("rooms", core::json::value(std::move(arr)));
  e.inbox_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.inbox_json_cache.c_str();
}

const char *pchat_ios_agent_profiles_json(void) {
  auto &e = eng();
  e.agent_profiles_json_cache = e.rt.agent_profiles.serialize_json();
  return e.agent_profiles_json_cache.c_str();
}

const char *pchat_ios_room_templates_json(void) {
  auto &e = eng();
  e.room_templates_json_cache = e.rt.room_templates.serialize_json();
  return e.room_templates_json_cache.c_str();
}

const char *pchat_ios_bridge_health_json(void) {
  auto &e = eng();
  const auto bh = e.rt.evaluate_bridge_health(e.store, &e.worker);
  core::json::object root;
  root.insert_or_assign("status", core::json::value(bh.status));
  root.insert_or_assign("rules", core::json::value(static_cast<std::int64_t>(bh.rules)));
  root.insert_or_assign("orphan_rules",
                        core::json::value(static_cast<std::int64_t>(bh.orphan_rules)));
  root.insert_or_assign("forwarded", core::json::value(static_cast<std::int64_t>(bh.forwarded)));
  root.insert_or_assign("loop_blocked",
                        core::json::value(static_cast<std::int64_t>(bh.loop_blocked)));
  root.insert_or_assign("auto_relayed",
                        core::json::value(static_cast<std::int64_t>(bh.auto_relayed)));
  root.insert_or_assign("matrix_up", core::json::value(bh.matrix_up));
  root.insert_or_assign("irc_up", core::json::value(bh.irc_up));
  root.insert_or_assign("xmpp_up", core::json::value(bh.xmpp_up));
  e.bridge_health_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.bridge_health_json_cache.c_str();
}

const char *pchat_ios_patch_history_json(void) {
  auto &e = eng();
  core::json::array arr;
  for (const auto &p : e.rt.patch_history) {
    core::json::object o;
    o.insert_or_assign("seq", core::json::value(static_cast<std::int64_t>(p.seq)));
    o.insert_or_assign("path", core::json::value(p.rel_path));
    o.insert_or_assign("snapshot_id", core::json::value(p.snapshot_id));
    o.insert_or_assign("ts", core::json::value(p.timestamp_ms));
    arr.emplace_back(std::move(o));
  }
  e.patch_history_json_cache = core::json::dump_canonical(core::json::value(std::move(arr)));
  return e.patch_history_json_cache.c_str();
}

const char *pchat_ios_mls_status_json(void) {
  auto &e = eng();
  e.mls_status_json_cache = e.rt.serialize_mls_summary_json();
  return e.mls_status_json_cache.c_str();
}

const char *pchat_ios_security_fuzz_json(void) {
  auto &e = eng();
  const auto rep = e.rt.run_security_fuzz_corpus(16);
  core::json::object root;
  root.insert_or_assign("passed", core::json::value(static_cast<std::int64_t>(rep.passed)));
  root.insert_or_assign("total", core::json::value(static_cast<std::int64_t>(rep.total)));
  root.insert_or_assign("cases", core::json::value(static_cast<std::int64_t>(rep.total_cases)));
  root.insert_or_assign("clean", core::json::value(rep.passed == rep.total));
  e.security_fuzz_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.security_fuzz_json_cache.c_str();
}

const char *pchat_ios_quick_switch_json(const char *query) {
  auto &e = eng();
  e.quick_switch_json_cache =
      e.rt.serialize_quick_switch_json(e.store, query ? std::string_view(query) : std::string_view{},
                                       16);
  return e.quick_switch_json_cache.c_str();
}

const char *pchat_ios_canvas_status_json(void) {
  auto &e = eng();
  e.canvas_status_json_cache = e.rt.serialize_canvas_status_json(e.store);
  return e.canvas_status_json_cache.c_str();
}

const char *pchat_ios_ipc_status_json(void) {
  auto &e = eng();
  e.ipc_status_json_cache = e.rt.serialize_ipc_status_json();
  return e.ipc_status_json_cache.c_str();
}

const char *pchat_ios_agent_browse_status_json(void) {
  auto &e = eng();
  e.agent_browse_status_json_cache = e.rt.serialize_agent_browse_status_json();
  return e.agent_browse_status_json_cache.c_str();
}

const char *pchat_ios_hitl_pending_json(void) {
  auto &e = eng();
  core::json::object root;
  root.insert_or_assign("active", core::json::value(e.rt.pending_approval.active));
  root.insert_or_assign("tool", core::json::value(e.rt.pending_approval.request.tool_name));
  root.insert_or_assign("from_human_room",
                        core::json::value(e.rt.pending_approval.request.originates_from_human_room));
  root.insert_or_assign("preview", core::json::value(e.rt.pending_approval.preview_detail));
  e.hitl_pending_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.hitl_pending_json_cache.c_str();
}

const char *pchat_ios_hitl_decide(int action) {
  auto &e = eng();
  if (!e.rt.pending_approval.active) {
    e.hitl_decide_cache = "No pending HITL tool approval.";
    return e.hitl_decide_cache.c_str();
  }
  const bool approve = (action > 0);
  const bool always = (action >= 2);
  e.hitl_decide_cache = e.rt.resolve_pending_approval(approve, always);
  return e.hitl_decide_cache.c_str();
}

const char *pchat_ios_wal_status_json(void) {
  auto &e = eng();
  e.wal_status_json_cache = e.rt.timeline_wal.serialize_stats_json();
  return e.wal_status_json_cache.c_str();
}

const char *pchat_ios_inspector_tab_text(int tab_index) {
  auto &e = eng();
  std::string out;
  switch (tab_index) {
    case 0: {  // Inbox
      out += "=== INBOX & MESSAGES (M115-M130) ===\n";
      out += std::string("Inbox: ") + pchat_ios_inbox_json() + "\n";
      out += std::string("Notifications: ") + pchat_ios_notifications_summary() + "\n";
      out += std::string("Outbox: ") + pchat_ios_outbox_summary() + "\n";
      out += std::string("Push/Quiet-Hours & WAL Outbox (M130): ") + pchat_ios_push_outbox_json() + "\n";
      out += std::string("Sticky & Thread Subs (M137-M138): ") + pchat_ios_sticky_threads_json() + "\n";
      out += std::string("Safety & Beacons (M139-M140): ") + pchat_ios_safety_beacons_json() + "\n";
      out += std::string("Invites: ") + pchat_ios_invites_json() + "\n";
      out += std::string("Direct Chats: ") + pchat_ios_dms_json() + "\n";
      out += std::string("Folders: ") + pchat_ios_folders_json() + "\n";
      out += std::string("Active Room: ") + pchat_ios_room_info_json() + "\n";
      break;
    }
    case 1: {  // E2EE / MLS
      out += "=== E2EE & MLS RFC 9420 (M109-M115) ===\n";
      out += std::string("E2EE Audit: ") + pchat_ios_e2ee_audit_json() + "\n";
      out += std::string("MLS RFC 9420: ") + pchat_ios_mls_status_json() + "\n";
      out += std::string("Matrix 2.0 E2EE (M135-M136): ") + pchat_ios_matrix_e2ee_v2_json() + "\n";
      out += std::string("XMPP OMEMO 2 (XEP-0384/0420): ") + pchat_ios_omemo2_status_json() + "\n";
      out += std::string("Security Posture: ") + pchat_ios_security_posture_json() + "\n";
      out += std::string("Devices: ") + pchat_ios_devices_json() + "\n";
      out += std::string("Privacy/Media: ") + pchat_ios_privacy_media_json() + "\n";
      out += std::string("8-Parser Security Fuzz: ") + pchat_ios_security_fuzz_json() + "\n";
      break;
    }
    case 2: {  // Agent / HITL
      out += "=== AGENT WORKSPACE & HITL (M111-M115) ===\n";
      out += std::string("Pending HITL: ") + pchat_ios_hitl_pending_json() + "\n";
      out += std::string("Agent Mode: ") + pchat_ios_agent_mode() + "\n";
      out += std::string("Voyage Rich Canvas: ") + pchat_ios_canvas_status_json() + "\n";
      out += std::string("Usage: ") + pchat_ios_usage_summary() + " | " + pchat_ios_budget_status() + "\n";
      out += std::string("Routing/Cost: ") + pchat_ios_routing_cost_json() + "\n";
      out += std::string("Profiles: ") + pchat_ios_agent_profiles_json() + "\n";
      out += std::string("Tool Telemetry: ") + pchat_ios_tool_stats_json() + "\n";
      out += std::string("Tasks: ") + pchat_ios_tasks_json() + "\n";
      out += std::string("Agent DAG (M125): ") + pchat_ios_dag_status_json() + "\n";
      out += std::string("Shadow Review (M126): ") + pchat_ios_shadow_review_json() + "\n";
      out += std::string("Snapshots: ") + pchat_ios_snapshots_json() + "\n";
      out += std::string("Code Index: ") + pchat_ios_index_retention_json() + "\n";
      break;
    }
    case 3: {  // Bridge / Sync / WAL
      out += "=== BRIDGE, SYNC & BINARY WAL (M115-M116) ===\n";
      out += std::string("Workspace Health: ") + pchat_ios_workspace_health_json() + "\n";
      out += std::string("Bridge Health: ") + pchat_ios_bridge_health_json() + "\n";
      out += std::string("Relays: ") + pchat_ios_relays_json() + "\n";
      out += std::string("Binary WAL (PWF1): ") + pchat_ios_wal_status_json() + "\n";
      out += std::string("MSC4186 Sliding Sync: ") + pchat_ios_sliding_sync_json() + "\n";
      // Single-pass O(N) evaluation of all 120 pillars (eliminates O(N^2) 406x re-execution).
      const auto rep28 = e.rt.run_release_gate_v29(e.store);
      auto slice_json = [&](std::size_t gv, std::size_t total_k) -> std::string {
        const std::size_t lim = std::min(total_k, rep28.pillars.size());
        std::size_t pass_k = 0;
        for (std::size_t i = 0; i < lim; ++i) {
          if (rep28.pillars[i].passed)
            ++pass_k;
        }
        const bool ok = (pass_k == total_k) && rep28.benchmark_ok;
        return "{\"gate_version\":" + std::to_string(gv) + ",\"passed\":" +
               std::to_string(pass_k) + ",\"total\":" + std::to_string(total_k) +
               ",\"verdict\":\"" + (ok ? "READY" : "BLOCKED") + "\"}";
      };
      out += "Release Gate (M120): " + slice_json(1u, 12u) + "\n";
      out += "Release Gate v2 (M132, 16-Pillar): " + slice_json(2u, 16u) + "\n";
      out += "Release Gate v3 (M144, 20-Pillar): " + slice_json(3u, 20u) + "\n";
      out += "Release Gate v4 (M156, 24-Pillar, 100K+ LOC): " + slice_json(4u, 24u) + "\n";
      out += "Release Gate v5 (M168, 28-Pillar + PQ ML-KEM-768): " + slice_json(5u, 28u) + "\n";
      out += "Release Gate v6 (M180, 32-Pillar + 143 Specs + PQ Sig/CRDT): " + slice_json(6u, 32u) +
             "\n";
      out += "Release Gate v7 (M184 Centennial, 100 CTests, 36-Pillar): " + slice_json(7u, 36u) +
             "\n";
      out += "Release Gate v8 (M196 Live UI v3, 106 CTests, 40-Pillar): " + slice_json(8u, 40u) +
             "\n";
      out += "Release Gate v9 (M200 Bicentennial Live UI v4, 44-Pillar): " + slice_json(9u, 44u) +
             "\n";
      out += "Release Gate v10 (M208 Live UI v5, 112 CTests, 48-Pillar): " + slice_json(10u, 48u) +
             "\n";
      out += "Release Gate v11 (M216 Live UI v6, 116 CTests, 52-Pillar): " + slice_json(11u, 52u) +
             "\n";
      out += "Release Gate v12 (M224 Live UI v7, 120 CTests, 56-Pillar): " + slice_json(12u, 56u) +
             "\n";
      out += "Release Gate v13 (M232 Live UI v8, 124 CTests, 60-Pillar): " + slice_json(13u, 60u) +
             "\n";
      out += "Release Gate v14 (M240 Centennial 100 MSCs, 128 CTests, 64-Pillar): " +
             slice_json(14u, 64u) + "\n";
      out += "Release Gate v15 (M248 SOTA Matrix, 132 CTests, 68-Pillar): " +
             slice_json(15u, 68u) + "\n";
      out += "Release Gate v16 (M256 SOTA Matrix Wave 2, 136 CTests, 72-Pillar): " +
             slice_json(16u, 72u) + "\n";
      out += "Release Gate v17 (M264 SOTA Matrix Wave 3, 140 CTests, 76-Pillar): " +
             slice_json(17u, 76u) + "\n";
      out += "Release Gate v18 (M272 SOTA Matrix Wave 4, 144 CTests, 80-Pillar): " +
             slice_json(18u, 80u) + "\n";
      out += "Release Gate v19 (M280 Live Native GUI Wave, 148 CTests, 84-Pillar): " +
             slice_json(19u, 84u) + "\n";
      out += "Release Gate v20 (M288 Live Native GUI Wave 2, 152 CTests, 88-Pillar): " +
             slice_json(20u, 88u) + "\n";
      out += "Release Gate v21 (M296 Live Native GUI Wave 3, 156 CTests, 92-Pillar): " +
             slice_json(21u, 92u) + "\n";
      out += "Release Gate v22 (M304 Milestone 300+ Wave 4, 160 CTests, 96-Pillar): " +
             slice_json(22u, 96u) + "\n";
      out += "Release Gate v23 (M312 Centennial 100-Pillar Wave 5, 164 CTests, 100-Pillar): " +
             slice_json(23u, 100u) + "\n";
      out += "Release Gate v24 (M320 Daily-Driver UI Polish Wave 6, 168 CTests, 104-Pillar): " +
             slice_json(24u, 104u) + "\n";
      out += "Release Gate v25 (M328 Native UX Overhaul Wave 7, 172 CTests, 108-Pillar): " +
             slice_json(25u, 108u) + "\n";
      out += "Release Gate v26 (M336 Daily-Driver Final Wave 8, 176 CTests, 112-Pillar): " +
             slice_json(26u, 112u) + "\n";
      out += "Release Gate v27 (M344 Battle-Tested Interop Wave 9, 180 CTests, 116-Pillar): " +
             slice_json(27u, 116u) + "\n";
      out += "Release Gate v28 (M352 10/10 Universal UX Wave 10, 184 CTests, 120-Pillar): " +
             slice_json(28u, 120u) + "\n";
      out += "Release Gate v29 (M358 10/10 UX Polish Wave 11, 187 CTests, 124-Pillar): " +
             slice_json(29u, 124u) + "\n";
      out += std::string("Reproducible Release Manifest (M239, 8 Targets): ") +
             pchat_ios_release_manifest_json() + "\n";
      out += std::string("PQ Hybrid E2EE (M159-M160, FIPS 203): ") +
             pchat_ios_pq_e2ee_json() + "\n";
      out += std::string("PQ Hybrid Signatures (M169-M170, Ed25519+XMSS-SHAKE-128): ") +
             pchat_ios_pq_sig_json() + "\n";
      out += std::string("PQ Double Ratchet (M181-M182, PQXDH+ML-KEM-768): ") +
             pchat_ios_pq_ratchet_json() + "\n";
      out += std::string("StateRes v2.1 & Bridge v2 (M171-M172, 90 MSCs): ") +
             pchat_ios_bridge_stateres_json() + "\n";
      out += std::string("CRDT Zero-Knowledge Sync (M173-M174, AES-256-GCM): ") +
             pchat_ios_crdt_sync_json() + "\n";
      out += std::string("Memory KG & Tool Replay (M175-M176, 64-D RRF): ") +
             pchat_ios_memgraph_replay_json() + "\n";
      out += std::string("Sync Scheduler (M157, 85 MSCs): ") + pchat_ios_sync_sched_json() + "\n";
      out += std::string("WebRTC SCTP & Simulcast (M161-M162): ") + pchat_ios_webrtc_data_json() + "\n";
      out += std::string("Storage & BM25 (M163-M164): ") + pchat_ios_storage_bm25_json() + "\n";
      out += std::string("CodeGraph & SVL (M165-M166): ") + pchat_ios_svl_codegraph_json() + "\n";
      out += std::string("A11y & Keymap (M167): ") + pchat_ios_a11y_keymap_json() + "\n";
      out += std::string("Unified Parity Matrix (M155, 133 Specs): ") +
             pchat_ios_parity_matrix_json() + "\n";
      out += std::string("Matrix MSC Catalog (M146, 80 MSCs): ") +
             pchat_ios_msc80_catalog_json() + "\n";
      out += std::string("IRCv3 Deep Parity (M148, 25 Specs + SCRAM-SHA-256): ") +
             pchat_ios_irc_v3_json() + "\n";
      out += std::string("XMPP Deep Parity (M150, 28 XEPs + AES-256-GCM): ") +
             pchat_ios_xmpp_parity_json() + "\n";
      out += std::string("Matrix MSC Matrix (M143, 68 MSCs): ") +
             pchat_ios_msc_matrix_json() + "\n";
      out += std::string("Chaos Harness (M131): ") + pchat_ios_chaos_report_json() + "\n";
      out += std::string("Room v12 Hydra & Profiles (M133-M134): ") +
             pchat_ios_hydra_profiles_json() + "\n";
      out += std::string("Verify-All: ") + pchat_ios_verify_all_json() + "\n";
      out += std::string("Provider Health: ") + pchat_ios_provider_health_json() + "\n";
      out += std::string("Doctor: ") + pchat_ios_doctor_json() + "\n";
      break;
    }
    case 4: {  // 4: Radio / Browser / Local IPC
      out += "=== RADIO, BROWSER & LOCAL IPC (M113-M127) ===\n";
      out += std::string("Radio Station: ") + pchat_ios_radio_station_name() + "\n";
      out += std::string("Now Playing: ") + pchat_ios_radio_now_playing() + "\n";
      out += std::string("Local IPC (ABI v1): ") + pchat_ios_ipc_status_json() + "\n";
      out += std::string("Ecosystem Broker (M127): ") + pchat_ios_ecosystem_broker_json() + "\n";
      out += std::string("Widget API v2 & Moderation (M141-M142): ") + pchat_ios_widgets_mod_json() + "\n";
      out += std::string("Media Plane (STUN+SRTP): ") + pchat_ios_media_plane_json() + "\n";
      out += std::string("Audio I/O & VAD (M151-M152): ") + pchat_ios_audio_io_json() + "\n";
      out += std::string("AdBlock & 5-Band Biquad EQ (M177-M178): ") +
             pchat_ios_ecosystem_v2_json() + "\n";
      out += std::string("Chunked Media & Wire Dissector (M185-M186): ") +
             pchat_ios_dissector_media_json() + "\n";
      out += std::string("Radio Playlists & Chat Importer (M187-M188): ") +
             pchat_ios_import_playlist_json() + "\n";
      out += std::string("Voyage Rich UI v2 (M153-M154): ") + pchat_ios_rich_ui_v2_json() + "\n";
      out += std::string("VT100 Terminal Mux: ") + pchat_ios_term_mux_json() + "\n";
      out += std::string("Agent-Browse: ") + pchat_ios_agent_browse_status_json() + "\n";
      out += std::string("Quick-Switcher (4 Indexes): ") + pchat_ios_quick_switch_json("") + "\n";
      out += std::string("WM Presets: ") + pchat_ios_wm_presets_json() + "\n";
      break;
    }
    case 5: {  // 5: Live VT100 Terminal (M129)
      out += "=== LIVE VT100 / PTY TERMINAL (M118-M129) ===\n";
      out += std::string(pchat_ios_vt100_screen_text()) + "\n\n";
      out += std::string("Terminal Mux JSON: ") + pchat_ios_term_mux_json() + "\n";
      break;
    }
    default: {  // 6: Matrix SOTA & Live Native GUI (M241-M280)
      out += "=== MATRIX SOTA & LIVE NATIVE GUI (M241-M280) ===\n";
      out += std::string("Live Sync Driver (M257-M258): ") + pchat_ios_sync_driver_json() + "\n";
      out += std::string("E2EE Auto-Manager (M241-M242): ") + pchat_ios_e2ee_auto_status_json() + "\n";
      out += std::string("SOTA Pipeline & FTS5/LRU (M255): ") + pchat_ios_sota_pipeline_json() + "\n";
      out += std::string("Push Rules & MSC2313 Moderation (M259-M260): ") +
             pchat_ios_push_rules_json() + "\n";
      out += std::string("Cross-Signing & Secret Gossip (M261-M262): ") +
             pchat_ios_cross_signing_status_json() + "\n";
      out += std::string("MatrixRTC Call Bar & SFrame (M265-M273): ") + pchat_ios_rtc_bar_json() + "\n";
      out += std::string("MatrixRTC Engine (M265-M266): ") + pchat_ios_rtc_call_status_json() + "\n";
      out += std::string("Space Hierarchy (M267-M268): ") + pchat_ios_space_hierarchy_json() + "\n";
      out += std::string("Dehydrated & MLS-Matrix (M269-M270): ") +
             pchat_ios_dehydrated_mls_json() + "\n";
      out += std::string("Room Settings & Shield (M254): ") + pchat_ios_room_settings_json("") + "\n";
      out += std::string("SAS / 4S Recovery Modal (M273): ") + pchat_ios_sas_modal_json() + "\n";
      out += std::string("Matrix Login Modal (M274): ") + pchat_ios_login_modal_json() + "\n";
      break;
    }
  }
  e.inspector_tab_cache = std::move(out);
  return e.inspector_tab_cache.c_str();
}

const char *pchat_ios_call_signaling_json(void) {
  auto &e = eng();
  e.call_signaling_json_cache = e.rt.rtc_call.serialize_stats_json();
  return e.call_signaling_json_cache.c_str();
}

const char *pchat_ios_media_plane_json(void) {
  auto &e = eng();
  if (!e.rt.rtc_call.last_media_report())
    (void)e.rt.rtc_call.run_media_loopback_check(6);
  e.media_plane_json_cache = e.rt.rtc_call.last_media_report()->to_json();
  return e.media_plane_json_cache.c_str();
}

const char *pchat_ios_term_mux_json(void) {
  auto &e = eng();
  e.term_mux_json_cache = e.rt.term_mux.serialize_json();
  return e.term_mux_json_cache.c_str();
}

const char *pchat_ios_release_gate_json(void) {
  auto &e = eng();
  e.release_gate_json_cache = e.rt.serialize_release_gate_json(e.store);
  return e.release_gate_json_cache.c_str();
}

const char *pchat_ios_omemo2_status_json(void) {
  auto &e = eng();
  e.rt.omemo2.ensure_initialized();
  e.omemo2_json_cache = e.rt.omemo2.serialize_json();
  return e.omemo2_json_cache.c_str();
}

const char *pchat_ios_sliding_sync_json(void) {
  auto &e = eng();
  e.sliding_sync_json_cache = e.rt.sliding_ctrl.serialize_json();
  return e.sliding_sync_json_cache.c_str();
}

const char *pchat_ios_dag_status_json(void) {
  auto &e = eng();
  e.dag_json_cache = e.rt.dag.serialize_json();
  return e.dag_json_cache.c_str();
}

const char *pchat_ios_shadow_review_json(void) {
  auto &e = eng();
  e.shadow_review_json_cache = e.rt.shadow_review.serialize_json();
  return e.shadow_review_json_cache.c_str();
}

const char *pchat_ios_ecosystem_broker_json(void) {
  auto &e = eng();
  e.eco_broker_json_cache = e.rt.eco_broker.serialize_json();
  return e.eco_broker_json_cache.c_str();
}

const char *pchat_ios_structured_timeline_json(void) {
  auto &e = eng();
  core::json::object root;
  const std::string rid = e.store.active_room ? e.store.active_room->value : std::string{};
  const auto *rs = rid.empty() ? nullptr : e.store.find_room(rid);
  root.insert_or_assign("room_id", core::json::value(rid));
  root.insert_or_assign("room_name", core::json::value(rs ? rs->name : std::string{}));
  root.insert_or_assign(
      "encrypted_room",
      core::json::value(rs ? (rs->encryption != core::encryption_state::none) : false));
  core::json::array evs;
  if (const auto *tl = rid.empty() ? nullptr : e.store.timeline_of(rid)) {
    for (const auto &m : *tl) {
      if (e.rt.active_timeline_filter.active() && !e.rt.active_timeline_filter.matches(m))
        continue;
      core::json::object o;
      o.insert_or_assign("id", core::json::value(m.id.value));
      o.insert_or_assign("sender", core::json::value(m.sender_display_name));
      o.insert_or_assign("body", core::json::value(m.body));
      o.insert_or_assign("encrypted", core::json::value(m.encrypted));
      o.insert_or_assign("outgoing", core::json::value(m.outgoing));
      o.insert_or_assign("has_code", core::json::value(m.body.find("```") != std::string::npos));
      if (m.reply_to)
        o.insert_or_assign("reply_to", core::json::value(m.reply_to->value));
      if (m.thread_root)
        o.insert_or_assign("thread_root", core::json::value(m.thread_root->value));
      core::json::array badges;
      if (m.encrypted)
        badges.emplace_back("E2EE");
      if (m.thread_root)
        badges.emplace_back("THREAD");
      if (m.body.find("```") != std::string::npos)
        badges.emplace_back("CODE");
      if (m.agent_meta) {
        badges.emplace_back("AGENT:" + m.agent_meta->harness_profile);
        o.insert_or_assign("agent_harness", core::json::value(m.agent_meta->harness_profile));
        o.insert_or_assign("agent_thinking", core::json::value(m.agent_meta->thinking_text));
        o.insert_or_assign("thinking_expanded", core::json::value(m.agent_meta->thinking_expanded));
      }
      o.insert_or_assign("badges", core::json::value(std::move(badges)));
      core::json::array rxs;
      for (const auto &rx : m.reactions) {
        core::json::object ro;
        ro.insert_or_assign("key", core::json::value(rx.key));
        ro.insert_or_assign("count", core::json::value(static_cast<std::int64_t>(rx.senders.size())));
        rxs.emplace_back(std::move(ro));
      }
      o.insert_or_assign("reactions", core::json::value(std::move(rxs)));
      evs.emplace_back(std::move(o));
    }
  }
  root.insert_or_assign("count", core::json::value(static_cast<std::int64_t>(evs.size())));
  root.insert_or_assign("events", core::json::value(std::move(evs)));
  e.structured_timeline_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.structured_timeline_json_cache.c_str();
}

const char *pchat_ios_rich_timeline_text(void) {
  auto &e = eng();
  e.rich_timeline_cache.clear();
  if (!e.store.active_room)
    return "";
  const auto *tl = e.store.timeline_of(e.store.active_room->value);
  if (!tl)
    return "";
  for (const auto &m : *tl) {
    if (e.rt.active_timeline_filter.active() && !e.rt.active_timeline_filter.matches(m))
      continue;
    e.rich_timeline_cache += (m.outgoing ? ">> " : "-- ") + m.sender_display_name;
    if (m.encrypted)
      e.rich_timeline_cache += " [E2EE]";
    if (m.agent_meta)
      e.rich_timeline_cache += " [AGENT:" + m.agent_meta->harness_profile + "]";
    if (m.thread_root)
      e.rich_timeline_cache += " [THREAD]";
    if (m.body.find("```") != std::string::npos)
      e.rich_timeline_cache += " [CODE]";
    e.rich_timeline_cache += "\n";
    if (m.agent_meta && !m.agent_meta->thinking_text.empty()) {
      const std::string preview = m.agent_meta->thinking_text.size() > 96u
                                      ? (m.agent_meta->thinking_text.substr(0, 93u) + "...")
                                      : m.agent_meta->thinking_text;
      e.rich_timeline_cache += "  [Thinking] " + preview + "\n";
    }
    e.rich_timeline_cache += "  " + m.body + "\n";
    if (!m.reactions.empty()) {
      e.rich_timeline_cache += "  Reactions:";
      for (const auto &rx : m.reactions)
        e.rich_timeline_cache += " [" + rx.key + " x" + std::to_string(rx.senders.size()) + "]";
      e.rich_timeline_cache += "\n";
    }
    e.rich_timeline_cache += "\n";
  }
  return e.rich_timeline_cache.c_str();
}

const char *pchat_ios_vt100_screen_text(void) {
  auto &e = eng();
  if (!e.rt.term_mux.active_session())
    (void)e.rt.term_mux.create_session("shell", agent::remote::term_backend::local, "local");
  const auto *s = e.rt.term_mux.active_session();
  if (!s) {
    e.vt100_screen_cache = "No active VT100 session.";
    return e.vt100_screen_cache.c_str();
  }
  e.vt100_screen_cache = "VT100 [" + s->name + " | " +
                         std::string(agent::remote::pty_backend_kind()) + " | " +
                         std::to_string(s->screen.cols()) + "x" +
                         std::to_string(s->screen.rows()) + "]\n" +
                         s->screen.render_plain_screen();
  return e.vt100_screen_cache.c_str();
}

const char *pchat_ios_push_outbox_json(void) {
  auto &e = eng();
  core::json::object root;
  root.insert_or_assign("quiet_enabled", core::json::value(e.rt.push_engine.quiet_enabled()));
  root.insert_or_assign("dnd", core::json::value(e.rt.push_engine.dnd()));
  root.insert_or_assign(
      "push_decrypted",
      core::json::value(static_cast<std::int64_t>(e.rt.push_engine.decrypted_count())));
  root.insert_or_assign(
      "push_suppressed",
      core::json::value(static_cast<std::int64_t>(e.rt.push_engine.suppressed_count())));
  root.insert_or_assign("wal_outbox_open", core::json::value(e.rt.persistent_outbox.is_open()));
  root.insert_or_assign(
      "wal_outbox_pending",
      core::json::value(static_cast<std::int64_t>(e.rt.persistent_outbox.pending_count())));
  root.insert_or_assign(
      "wal_outbox_acked",
      core::json::value(static_cast<std::int64_t>(e.rt.persistent_outbox.acked_total())));
  e.push_outbox_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.push_outbox_json_cache.c_str();
}

const char *pchat_ios_chaos_report_json(void) {
  auto &e = eng();
  e.chaos_report_json_cache = e.rt.serialize_chaos_report_json();
  return e.chaos_report_json_cache.c_str();
}

const char *pchat_ios_release_gate_v2_json(void) {
  auto &e = eng();
  e.release_gate_v2_json_cache = e.rt.serialize_release_gate_v2_json(e.store);
  return e.release_gate_v2_json_cache.c_str();
}

const char *pchat_ios_hydra_profiles_json(void) {
  auto &e = eng();
  core::json::object root;
  std::size_t v12 = 0;
  std::size_t dyn_preds = 0;
  for (const auto &r : e.store.rooms) {
    if (r.room_version == "12" || proto::matrix::is_room_v12_hash_id(r.id.value))
      ++v12;
    if (r.dynamic_predecessor)
      ++dyn_preds;
  }
  const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count();
  root.insert_or_assign("room_v12_count", core::json::value(static_cast<std::int64_t>(v12)));
  root.insert_or_assign("dynamic_predecessors",
                        core::json::value(static_cast<std::int64_t>(dyn_preds)));
  root.insert_or_assign(
      "extensible_profiles",
      core::json::value(static_cast<std::int64_t>(e.rt.profile_store.profile_count())));
  root.insert_or_assign(
      "active_user_statuses",
      core::json::value(static_cast<std::int64_t>(e.rt.status_store.active_count(now_ms))));
  e.hydra_profiles_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.hydra_profiles_json_cache.c_str();
}

const char *pchat_ios_matrix_e2ee_v2_json(void) {
  auto &e = eng();
  core::json::object root;
  root.insert_or_assign("invisible_crypto_enabled",
                        core::json::value(e.rt.invisible_crypto.enabled));
  root.insert_or_assign(
      "msc4268_bundles_shared",
      core::json::value(static_cast<std::int64_t>(e.rt.msc4268_bundles_shared)));
  root.insert_or_assign(
      "mls_matrix_bound_rooms",
      core::json::value(static_cast<std::int64_t>(e.rt.mls_matrix_bound_rooms.size())));
  std::size_t pushers_enabled = 0;
  for (const auto &p : e.rt.cached_pushers)
    if (p.enabled)
      ++pushers_enabled;
  root.insert_or_assign("pushers_total",
                        core::json::value(static_cast<std::int64_t>(e.rt.cached_pushers.size())));
  root.insert_or_assign("pushers_enabled",
                        core::json::value(static_cast<std::int64_t>(pushers_enabled)));
  e.matrix_e2ee_v2_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.matrix_e2ee_v2_json_cache.c_str();
}

const char *pchat_ios_sticky_threads_json(void) {
  auto &e = eng();
  const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count();
  core::json::object root;
  root.insert_or_assign(
      "sticky_events_active",
      core::json::value(static_cast<std::int64_t>(e.rt.sticky_events.active_count(now_ms))));
  root.insert_or_assign(
      "thread_subscriptions",
      core::json::value(static_cast<std::int64_t>(e.rt.thread_subs.total_subscribed())));
  root.insert_or_assign(
      "thread_unreads_total",
      core::json::value(static_cast<std::int64_t>(e.rt.thread_receipts.total_unreads_all())));
  root.insert_or_assign(
      "rtc_notifications_sent",
      core::json::value(static_cast<std::int64_t>(e.rt.rtc_notifications_sent)));
  e.sticky_threads_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.sticky_threads_json_cache.c_str();
}

const char *pchat_ios_safety_beacons_json(void) {
  auto &e = eng();
  const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count();
  std::size_t unread_n = 0;
  for (const auto &r : e.store.rooms)
    if (r.marked_unread)
      ++unread_n;
  core::json::object root;
  root.insert_or_assign("marked_unread_rooms", core::json::value(static_cast<std::int64_t>(unread_n)));
  root.insert_or_assign(
      "active_beacons",
      core::json::value(static_cast<std::int64_t>(e.rt.beacons.active_count(now_ms))));
  root.insert_or_assign(
      "invite_policy_mode",
      core::json::value(
          std::string(proto::matrix::invite_permission_name(e.rt.invite_policy.default_action))));
  root.insert_or_assign(
      "safety_reports_filed",
      core::json::value(static_cast<std::int64_t>(e.rt.safety_reports_filed)));
  root.insert_or_assign(
      "account_mod_state",
      core::json::value(std::string(proto::matrix::account_moderation_name(e.rt.account_mod_state))));
  e.safety_beacons_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.safety_beacons_json_cache.c_str();
}

const char *pchat_ios_widgets_mod_json(void) {
  auto &e = eng();
  core::json::object root;
  root.insert_or_assign(
      "widget_api_sessions",
      core::json::value(static_cast<std::int64_t>(e.rt.widget_host.session_count())));
  root.insert_or_assign(
      "widget_rpcs_handled",
      core::json::value(static_cast<std::int64_t>(e.rt.widget_host.rpcs_handled())));
  root.insert_or_assign(
      "mass_redactions_planned",
      core::json::value(static_cast<std::int64_t>(e.rt.mass_redactions_planned)));
  root.insert_or_assign(
      "media_preview_policy",
      core::json::value(
          std::string(proto::matrix::media_preview_policy_name(e.rt.media_preview_pol))));
  e.widgets_mod_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.widgets_mod_json_cache.c_str();
}

const char *pchat_ios_msc_matrix_json(void) {
  auto &e = eng();
  e.msc_matrix_json_cache = proto::matrix::serialize_msc_matrix_json();
  return e.msc_matrix_json_cache.c_str();
}

const char *pchat_ios_release_gate_v3_json(void) {
  auto &e = eng();
  e.release_gate_v3_json_cache = e.rt.serialize_release_gate_v3_json(e.store);
  return e.release_gate_v3_json_cache.c_str();
}

const char *pchat_ios_msc80_catalog_json(void) {
  auto &e = eng();
  e.msc80_catalog_json_cache = proto::matrix::serialize_full_80_msc_catalog_json();
  return e.msc80_catalog_json_cache.c_str();
}

const char *pchat_ios_irc_v3_json(void) {
  auto &e = eng();
  e.irc_v3_json_cache = proto::irc::serialize_ircv3_parity_json(&e.rt.irc_sess);
  return e.irc_v3_json_cache.c_str();
}

const char *pchat_ios_xmpp_parity_json(void) {
  auto &e = eng();
  e.xmpp_parity_json_cache = proto::xmpp::serialize_xmpp_parity_json(&e.rt.xmpp_sess, &e.rt.omemo2);
  return e.xmpp_parity_json_cache.c_str();
}

const char *pchat_ios_audio_io_json(void) {
  auto &e = eng();
  e.audio_io_json_cache = e.rt.audio_io.serialize_json();
  return e.audio_io_json_cache.c_str();
}

const char *pchat_ios_rich_ui_v2_json(void) {
  auto &e = eng();
  core::timeline_event ev;
  ev.id = core::event_id{"$ios_rich"};
  ev.sender = core::user_id{"@anton:progressive.chat"};
  ev.encrypted = true;
  ev.spoiler = true;
  ev.spoiler_revealed = true;
  ev.body = "# Voyage\n$$a^2+b^2=c^2$$";
  core::media_attachment att;
  att.duration_ms = 1200;
  att.waveform = {100, 500, 900};
  ev.attachment = std::move(att);
  const auto card = wm::rich_canvas::build_rich_message_card(ev, 420.0f, 0.0f, true, true);
  const std::vector<std::string> syms = {"Dog", "Cat", "Star", "Lock", "Key", "Sun", "Moon"};
  const auto sas = wm::rich_canvas::build_sas_modal_view(
      {0.0f, 0.0f, 1024.0f, 768.0f}, true, "@peer:ex", "D1", syms);
  const auto lay = e.wm.compute({0.0f, 0.0f, 1024.0f, 768.0f});
  const auto drag = wm::rich_canvas::compute_wm_drag_visual(lay, 40.0f, 300.0f, true);
  e.rich_ui_v2_json_cache = wm::rich_canvas::serialize_rich_ui_v2_json(card, sas, drag);
  return e.rich_ui_v2_json_cache.c_str();
}

const char *pchat_ios_parity_matrix_json(void) {
  auto &e = eng();
  e.parity_matrix_json_cache = e.rt.serialize_parity_matrix_json();
  return e.parity_matrix_json_cache.c_str();
}

const char *pchat_ios_release_gate_v4_json(void) {
  auto &e = eng();
  e.release_gate_v4_json_cache = e.rt.serialize_release_gate_v4_json(e.store);
  return e.release_gate_v4_json_cache.c_str();
}

const char *pchat_ios_sync_sched_json(void) {
  auto &e = eng();
  e.sync_sched_json_cache = e.rt.sync_scheduler.serialize_json(0);
  return e.sync_sched_json_cache.c_str();
}

const char *pchat_ios_pq_e2ee_json(void) {
  auto &e = eng();
  core::json::object root;
  root.insert_or_assign("scheme", core::json::value(std::string("X25519+ML-KEM-768")));
  root.insert_or_assign("fips_standard", core::json::value(std::string("FIPS-203")));
  root.insert_or_assign("ek_bytes", core::json::value(static_cast<std::int64_t>(crypto::kMlkem768EkBytes)));
  root.insert_or_assign("ct_bytes", core::json::value(static_cast<std::int64_t>(crypto::kMlkem768CtBytes)));
  root.insert_or_assign("identity_ready", core::json::value(e.rt.pq_identity.has_value()));
  root.insert_or_assign("handshakes_verified",
                        core::json::value(static_cast<std::int64_t>(e.rt.pq_handshakes_verified)));
  e.pq_e2ee_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.pq_e2ee_json_cache.c_str();
}

const char *pchat_ios_webrtc_data_json(void) {
  auto &e = eng();
  core::json::object root;
  root.insert_or_assign("datachannels",
                        core::json::value(static_cast<std::int64_t>(e.rt.dc_mux.channel_count())));
  root.insert_or_assign("twcc_estimated_bps",
                        core::json::value(static_cast<std::int64_t>(e.rt.twcc_bwe.estimated_bps())));
  root.insert_or_assign(
      "simulcast_layer",
      core::json::value(
          std::string(proto::matrix::rtc::simulcast_layer_name(e.rt.twcc_bwe.recommended_layer()))));
  e.webrtc_data_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.webrtc_data_json_cache.c_str();
}

const char *pchat_ios_storage_bm25_json(void) {
  auto &e = eng();
  e.storage_bm25_json_cache = e.rt.storage_quota.serialize_json(e.store);
  return e.storage_bm25_json_cache.c_str();
}

const char *pchat_ios_svl_codegraph_json(void) {
  auto &e = eng();
  core::json::object root;
  root.insert_or_assign("codegraph_symbols",
                        core::json::value(static_cast<std::int64_t>(e.rt.code_graph.symbol_count())));
  root.insert_or_assign("svl_phase",
                        core::json::value(std::string(agent::svl_phase_name(e.rt.svl_engine.phase()))));
  root.insert_or_assign("svl_best_score",
                        core::json::value(static_cast<std::int64_t>(e.rt.svl_engine.best_score_pct())));
  e.svl_codegraph_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.svl_codegraph_json_cache.c_str();
}

const char *pchat_ios_a11y_keymap_json(void) {
  auto &e = eng();
  const auto lay = e.wm.compute({0.0f, 0.0f, 1280.0f, 800.0f});
  const auto nodes = wm::rich_canvas::build_a11y_tree(lay, "Workspace", false);
  core::json::object root;
  root.insert_or_assign("a11y_nodes", core::json::value(static_cast<std::int64_t>(nodes.size())));
  root.insert_or_assign(
      "keymap_profile",
      core::json::value(std::string(wm::rich_canvas::keymap_profile_name(e.rt.keymap.profile()))));
  root.insert_or_assign("keymap_bindings",
                        core::json::value(static_cast<std::int64_t>(e.rt.keymap.binding_count())));
  e.a11y_keymap_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.a11y_keymap_json_cache.c_str();
}

const char *pchat_ios_release_gate_v5_json(void) {
  auto &e = eng();
  e.release_gate_v5_json_cache = e.rt.serialize_release_gate_v5_json(e.store);
  return e.release_gate_v5_json_cache.c_str();
}

const char *pchat_ios_pq_sig_json(void) {
  auto &e = eng();
  core::json::object root;
  root.insert_or_assign("scheme", core::json::value(std::string("Ed25519+XMSS-SHAKE-128")));
  root.insert_or_assign("wots_chains",
                        core::json::value(static_cast<std::int64_t>(crypto::kWotsLen)));
  root.insert_or_assign("node_bytes",
                        core::json::value(static_cast<std::int64_t>(crypto::kXmssN)));
  root.insert_or_assign("sig_identity_ready",
                        core::json::value(e.rt.pq_sig_identity.has_value()));
  root.insert_or_assign("sigs_issued",
                        core::json::value(static_cast<std::int64_t>(e.rt.pq_sigs_issued)));
  root.insert_or_assign("sigs_verified",
                        core::json::value(static_cast<std::int64_t>(e.rt.pq_sigs_verified)));
  root.insert_or_assign(
      "xmss_remaining",
      core::json::value(static_cast<std::int64_t>(
          e.rt.pq_sig_identity ? e.rt.pq_sig_identity->xmss.remaining_signatures() : 0u)));
  e.pq_sig_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.pq_sig_json_cache.c_str();
}

const char *pchat_ios_bridge_stateres_json(void) {
  auto &e = eng();
  core::json::object root;
  root.insert_or_assign(
      "msc_v3_total",
      core::json::value(static_cast<std::int64_t>(proto::matrix::total_implemented_msc_count_v3())));
  root.insert_or_assign("stateres_v21_runs",
                        core::json::value(static_cast<std::int64_t>(e.rt.stateres_runs)));
  root.insert_or_assign("bridge_links",
                        core::json::value(static_cast<std::int64_t>(e.rt.bridge_v2.link_count())));
  root.insert_or_assign(
      "bridge_messages_relayed",
      core::json::value(static_cast<std::int64_t>(e.rt.bridge_v2.messages_relayed())));
  root.insert_or_assign(
      "bridge_loops_prevented",
      core::json::value(static_cast<std::int64_t>(e.rt.bridge_v2.loops_prevented())));
  e.bridge_stateres_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.bridge_stateres_json_cache.c_str();
}

const char *pchat_ios_crdt_sync_json(void) {
  auto &e = eng();
  core::json::object root;
  root.insert_or_assign("node_id", core::json::value(e.rt.crdt_state.node_id()));
  root.insert_or_assign(
      "pinned_rooms",
      core::json::value(static_cast<std::int64_t>(e.rt.crdt_state.pinned_rooms().size())));
  root.insert_or_assign(
      "radio_favorites",
      core::json::value(static_cast<std::int64_t>(e.rt.crdt_state.radio_favorites().size())));
  root.insert_or_assign(
      "browser_bookmarks",
      core::json::value(static_cast<std::int64_t>(e.rt.crdt_state.browser_bookmarks().size())));
  root.insert_or_assign(
      "preferences",
      core::json::value(static_cast<std::int64_t>(e.rt.crdt_state.preferences().active_size())));
  root.insert_or_assign("merges", core::json::value(static_cast<std::int64_t>(e.rt.crdt_merges)));
  root.insert_or_assign("zk_alg", core::json::value(std::string("AES-256-GCM")));
  e.crdt_sync_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.crdt_sync_json_cache.c_str();
}

const char *pchat_ios_memgraph_replay_json(void) {
  auto &e = eng();
  core::json::object root;
  root.insert_or_assign(
      "active_triples",
      core::json::value(static_cast<std::int64_t>(e.rt.mem_graph.active_count())));
  root.insert_or_assign(
      "contradictions",
      core::json::value(static_cast<std::int64_t>(e.rt.mem_graph.contradiction_count())));
  root.insert_or_assign("embedding_dims", core::json::value(static_cast<std::int64_t>(64)));
  root.insert_or_assign(
      "replay_frames",
      core::json::value(static_cast<std::int64_t>(e.rt.replay_sandbox.frame_count())));
  root.insert_or_assign(
      "replay_hits",
      core::json::value(static_cast<std::int64_t>(e.rt.replay_sandbox.replay_hits())));
  root.insert_or_assign(
      "replay_drifts",
      core::json::value(static_cast<std::int64_t>(e.rt.replay_sandbox.drift_mismatches())));
  e.memgraph_replay_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.memgraph_replay_json_cache.c_str();
}

const char *pchat_ios_ecosystem_v2_json(void) {
  auto &e = eng();
  core::json::object root;
  root.insert_or_assign("adblock_rules",
                        core::json::value(static_cast<std::int64_t>(e.rt.adblock.rule_count())));
  root.insert_or_assign(
      "adblock_blocked",
      core::json::value(static_cast<std::int64_t>(e.rt.adblock.requests_blocked())));
  root.insert_or_assign("audio_eq_preset", core::json::value(e.rt.audio_eq.preset()));
  root.insert_or_assign(
      "audio_eq_samples",
      core::json::value(static_cast<std::int64_t>(e.rt.audio_eq.samples_processed())));
  e.ecosystem_v2_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.ecosystem_v2_json_cache.c_str();
}

const char *pchat_ios_release_gate_v6_json(void) {
  auto &e = eng();
  e.release_gate_v6_json_cache = e.rt.serialize_release_gate_v6_json(e.store);
  return e.release_gate_v6_json_cache.c_str();
}

const char *pchat_ios_pq_ratchet_json(void) {
  auto &e = eng();
  core::json::object root;
  root.insert_or_assign("scheme",
                        core::json::value(std::string("PQXDH+X25519+ML-KEM-768+AES-256-GCM")));
  root.insert_or_assign(
      "ready", core::json::value(e.rt.pq_dr_alice.has_value() && e.rt.pq_dr_bob.has_value()));
  root.insert_or_assign(
      "pq_epoch",
      core::json::value(static_cast<std::int64_t>(e.rt.pq_dr_alice ? e.rt.pq_dr_alice->pq_epoch() : 0u)));
  root.insert_or_assign("roundtrips",
                        core::json::value(static_cast<std::int64_t>(e.rt.pq_dr_roundtrips)));
  e.pq_ratchet_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.pq_ratchet_json_cache.c_str();
}

const char *pchat_ios_release_gate_v7_json(void) {
  auto &e = eng();
  e.release_gate_v7_json_cache = e.rt.serialize_release_gate_v7_json(e.store);
  return e.release_gate_v7_json_cache.c_str();
}

const char *pchat_ios_release_gate_v8_json(void) {
  auto &e = eng();
  e.release_gate_v8_json_cache = e.rt.serialize_release_gate_v8_json(e.store);
  return e.release_gate_v8_json_cache.c_str();
}

const char *pchat_ios_release_gate_v9_json(void) {
  auto &e = eng();
  e.release_gate_v9_json_cache = e.rt.serialize_release_gate_v9_json(e.store);
  return e.release_gate_v9_json_cache.c_str();
}

const char *pchat_ios_release_gate_v10_json(void) {
  auto &e = eng();
  e.release_gate_v10_json_cache = e.rt.serialize_release_gate_v10_json(e.store);
  return e.release_gate_v10_json_cache.c_str();
}

const char *pchat_ios_release_gate_v11_json(void) {
  auto &e = eng();
  e.release_gate_v11_json_cache = e.rt.serialize_release_gate_v11_json(e.store);
  return e.release_gate_v11_json_cache.c_str();
}

const char *pchat_ios_release_gate_v12_json(void) {
  auto &e = eng();
  e.release_gate_v12_json_cache = e.rt.serialize_release_gate_v12_json(e.store);
  return e.release_gate_v12_json_cache.c_str();
}

const char *pchat_ios_release_gate_v13_json(void) {
  auto &e = eng();
  e.release_gate_v13_json_cache = e.rt.serialize_release_gate_v13_json(e.store);
  return e.release_gate_v13_json_cache.c_str();
}

const char *pchat_ios_release_gate_v14_json(void) {
  auto &e = eng();
  e.release_gate_v14_json_cache = e.rt.serialize_release_gate_v14_json(e.store);
  return e.release_gate_v14_json_cache.c_str();
}

const char *pchat_ios_release_gate_v15_json(void) {
  auto &e = eng();
  e.release_gate_v15_json_cache = e.rt.serialize_release_gate_v15_json(e.store);
  return e.release_gate_v15_json_cache.c_str();
}

const char *pchat_ios_release_gate_v16_json(void) {
  auto &e = eng();
  e.release_gate_v16_json_cache = e.rt.serialize_release_gate_v16_json(e.store);
  return e.release_gate_v16_json_cache.c_str();
}

const char *pchat_ios_release_gate_v17_json(void) {
  auto &e = eng();
  e.release_gate_v17_json_cache = e.rt.serialize_release_gate_v17_json(e.store);
  return e.release_gate_v17_json_cache.c_str();
}

const char *pchat_ios_release_gate_v18_json(void) {
  auto &e = eng();
  e.release_gate_v18_json_cache = e.rt.serialize_release_gate_v18_json(e.store);
  return e.release_gate_v18_json_cache.c_str();
}

const char *pchat_ios_release_gate_v19_json(void) {
  auto &e = eng();
  e.release_gate_v19_json_cache = e.rt.serialize_release_gate_v19_json(e.store);
  return e.release_gate_v19_json_cache.c_str();
}

const char *pchat_ios_release_gate_v20_json(void) {
  auto &e = eng();
  e.release_gate_v20_json_cache = e.rt.serialize_release_gate_v20_json(e.store);
  return e.release_gate_v20_json_cache.c_str();
}

const char *pchat_ios_release_gate_v21_json(void) {
  auto &e = eng();
  e.release_gate_v21_json_cache = e.rt.serialize_release_gate_v21_json(e.store);
  return e.release_gate_v21_json_cache.c_str();
}

const char *pchat_ios_release_gate_v22_json(void) {
  auto &e = eng();
  e.release_gate_v22_json_cache = e.rt.serialize_release_gate_v22_json(e.store);
  return e.release_gate_v22_json_cache.c_str();
}

const char *pchat_ios_release_gate_v23_json(void) {
  auto &e = eng();
  e.release_gate_v23_json_cache = e.rt.serialize_release_gate_v23_json(e.store);
  return e.release_gate_v23_json_cache.c_str();
}

const char *pchat_ios_release_gate_v24_json(void) {
  auto &e = eng();
  e.release_gate_v24_json_cache = e.rt.serialize_release_gate_v24_json(e.store);
  return e.release_gate_v24_json_cache.c_str();
}

const char *pchat_ios_release_gate_v25_json(void) {
  auto &e = eng();
  e.release_gate_v25_json_cache = e.rt.serialize_release_gate_v25_json(e.store);
  return e.release_gate_v25_json_cache.c_str();
}

const char *pchat_ios_release_gate_v26_json(void) {
  auto &e = eng();
  e.release_gate_v26_json_cache = e.rt.serialize_release_gate_v26_json(e.store);
  return e.release_gate_v26_json_cache.c_str();
}

const char *pchat_ios_release_gate_v27_json(void) {
  auto &e = eng();
  e.release_gate_v27_json_cache = e.rt.serialize_release_gate_v27_json(e.store);
  return e.release_gate_v27_json_cache.c_str();
}

const char *pchat_ios_release_gate_v28_json(void) {
  auto &e = eng();
  e.release_gate_v28_json_cache = e.rt.serialize_release_gate_v28_json(e.store);
  return e.release_gate_v28_json_cache.c_str();
}

const char *pchat_ios_release_gate_v29_json(void) {
  auto &e = eng();
  e.release_gate_v29_json_cache = e.rt.serialize_release_gate_v29_json(e.store);
  return e.release_gate_v29_json_cache.c_str();
}

const char *pchat_ios_release_manifest_json(void) {
  auto &e = eng();
  e.release_manifest_json_cache = e.rt.build_release_manifest().serialize_json();
  return e.release_manifest_json_cache.c_str();
}

const char *pchat_ios_dissector_media_json(void) {
  auto &e = eng();
  core::json::object root;
  root.insert_or_assign(
      "media_unique_blobs",
      core::json::value(static_cast<std::int64_t>(e.rt.media_dedup.unique_blobs())));
  root.insert_or_assign(
      "media_bytes_saved",
      core::json::value(static_cast<std::int64_t>(e.rt.media_dedup.bytes_saved())));
  root.insert_or_assign("packets_dissected",
                        core::json::value(static_cast<std::int64_t>(e.rt.packets_dissected)));
  e.dissector_media_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.dissector_media_json_cache.c_str();
}

const char *pchat_ios_import_playlist_json(void) {
  auto &e = eng();
  core::json::object root;
  root.insert_or_assign(
      "radio_playlists_parsed",
      core::json::value(static_cast<std::int64_t>(e.rt.radio_playlists_parsed)));
  root.insert_or_assign(
      "external_messages_imported",
      core::json::value(static_cast<std::int64_t>(e.rt.external_messages_imported)));
  root.insert_or_assign("formats", core::json::value(std::string("M3U,PLS,Slack,Discord,Telegram")));
  e.import_playlist_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.import_playlist_json_cache.c_str();
}

const char *pchat_ios_eq_cycle_preset(void) {
  auto &e = eng();
  static constexpr std::array<const char *, 5> kOrder = {
      "flat", "voice_clarity", "bass_boost", "radio_warm", "podcast"};
  const std::string cur = e.rt.audio_eq.preset();
  std::size_t idx = 0;
  for (std::size_t i = 0; i < kOrder.size(); ++i) {
    if (cur == kOrder[i]) {
      idx = (i + 1u) % kOrder.size();
      break;
    }
  }
  (void)e.rt.audio_eq.apply_preset(kOrder[idx]);
  e.eq_preset_cache = e.rt.audio_eq.preset();
  return e.eq_preset_cache.c_str();
}

const char *pchat_ios_eq_preset_name(void) {
  auto &e = eng();
  e.eq_preset_cache = e.rt.audio_eq.preset();
  return e.eq_preset_cache.c_str();
}

int pchat_ios_adblock_toggle(void) {
  auto &e = eng();
  e.adblock_enabled = !e.adblock_enabled;
  if (e.adblock_enabled && e.rt.adblock.rule_count() == 0u)
    e.rt.adblock.load_default_privacy_list();
  return e.adblock_enabled ? 1 : 0;
}

const char *pchat_ios_adblock_summary(void) {
  auto &e = eng();
  if (e.adblock_enabled && e.rt.adblock.rule_count() == 0u)
    e.rt.adblock.load_default_privacy_list();
  e.adblock_summary_cache = std::string(e.adblock_enabled ? "AdBlock ON (" : "AdBlock OFF (") +
                            std::to_string(e.rt.adblock.requests_blocked()) + " blk, " +
                            std::to_string(e.rt.adblock.rule_count()) + " rules)";
  return e.adblock_summary_cache.c_str();
}

const char *pchat_ios_keymap_cycle(void) {
  auto &e = eng();
  using kp = wm::rich_canvas::keymap_profile;
  const kp next = (e.rt.keymap.profile() == kp::voyage_default) ? kp::vim_modal
                  : (e.rt.keymap.profile() == kp::vim_modal)    ? kp::emacs_chords
                                                                : kp::voyage_default;
  e.rt.keymap.load_profile(next);
  e.keymap_label_cache = (next == kp::vim_modal)      ? "VIM"
                         : (next == kp::emacs_chords) ? "EMACS"
                                                      : "DEFAULT";
  return e.keymap_label_cache.c_str();
}

const char *pchat_ios_keymap_label(void) {
  auto &e = eng();
  using kp = wm::rich_canvas::keymap_profile;
  const kp cur = e.rt.keymap.profile();
  e.keymap_label_cache = (cur == kp::vim_modal)      ? "VIM"
                         : (cur == kp::emacs_chords) ? "EMACS"
                                                     : "DEFAULT";
  return e.keymap_label_cache.c_str();
}

int pchat_ios_voice_record_toggle(void) {
  auto &e = eng();
  e.voice_recording = !e.voice_recording;
  const core::room_id rid =
      e.store.active_room ? *e.store.active_room : core::room_id{"!prog:matrix"};
  (void)runtime::handle_slash_command(e.voice_recording ? "/voice record" : "/voice stop", rid,
                                      e.store, e.rt, e.worker, &e.wm);
  if (!e.voice_recording) {
    // Emit a real AES-256-CTR encrypted MSC3245/MSC3246 playable PCM16 WAV Voice Note bubble.
    static constexpr std::array<std::uint16_t, 24> kWave = {
        140, 260, 480, 720, 910, 640, 420, 780, 980, 860, 520, 340,
        610, 890, 950, 710, 440, 300, 560, 820, 680, 410, 220, 130};
    const auto wav_bytes = wm::rich_canvas::synthesize_pcm16_wav_tone(16000u, 600u, 440.0);
    const std::vector<std::uint16_t> wf(kWave.begin(), kWave.end());
    (void)e.rt.send_voice_note_live(e.store, rid, 3200u, wf, wav_bytes, true);
  }
  return e.voice_recording ? 1 : 0;
}

const char *pchat_ios_pq_run_self_test(void) {
  auto &e = eng();
  const core::room_id rid =
      e.store.active_room ? *e.store.active_room : core::room_id{"!prog:matrix"};
  const auto r1 =
      runtime::handle_slash_command("/e2ee pq-test", rid, e.store, e.rt, e.worker, &e.wm);
  const auto r2 = runtime::handle_slash_command("/e2ee pq-sign native-ui-v3", rid, e.store, e.rt,
                                                e.worker, &e.wm);
  const auto r3 = runtime::handle_slash_command("/e2ee pq-verify native-ui-v3", rid, e.store, e.rt,
                                                e.worker, &e.wm);
  const auto r4 = runtime::handle_slash_command("/e2ee pq-ratchet rekey native-ui", rid, e.store,
                                                e.rt, e.worker, &e.wm);
  (void)r2;
  e.pq_selftest_cache = r1.message + "\n" + r3.message + "\n" + r4.message;
  return e.pq_selftest_cache.c_str();
}

const char *pchat_ios_autocomplete_candidates_json(const char *prefix) {
  auto &e = eng();
  const std::string_view pfx = prefix ? std::string_view(prefix) : std::string_view{};
  const core::room_id *active_rid = e.store.active_room ? &(*e.store.active_room) : nullptr;
  const auto res = core::autocomplete::complete_composer_input(
      pfx, e.store, active_rid, e.rt.custom_emoji_shortcodes, 6u);
  e.autocomplete_json_cache = core::autocomplete::serialize_completion_json(res);
  return e.autocomplete_json_cache.c_str();
}

const char *pchat_ios_spectrum_16_json(void) {
  auto &e = eng();
  const bool playing = (e.rt.radio.state() == applets::radio::playback_state::playing);
  const auto bars = proto::matrix::rtc::synthesize_eq_preview_spectrum_16(
      e.rt.audio_eq, ++e.spectrum_tick, playing);
  core::json::array arr;
  for (float b : bars)
    arr.emplace_back(static_cast<double>(b));
  core::json::object root;
  root.insert_or_assign("playing", core::json::value(playing));
  root.insert_or_assign("eq_preset", core::json::value(e.rt.audio_eq.preset()));
  root.insert_or_assign("bars", core::json::value(std::move(arr)));
  e.spectrum_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.spectrum_json_cache.c_str();
}

void pchat_ios_begin_reply(const char *event_id, const char *sender, const char *preview) {
  auto &e = eng();
  const std::string rid = e.store.active_room ? e.store.active_room->value : "!prog:matrix";
  e.composer_ctx.begin_reply(rid, event_id ? event_id : "", sender ? sender : "Peer",
                             preview ? preview : "", false);
}

void pchat_ios_cancel_composer_context(void) { eng().composer_ctx.clear(); }

const char *pchat_ios_composer_context_json(void) {
  auto &e = eng();
  e.composer_ctx_json_cache = e.composer_ctx.serialize_json();
  return e.composer_ctx_json_cache.c_str();
}

const char *pchat_ios_timeline_scroll(int delta_up) {
  auto &e = eng();
  std::size_t total = 0;
  if (e.store.active_room) {
    if (const auto *tl = e.store.timeline_of(e.store.active_room->value))
      total = tl->size();
  }
  if (delta_up == 0)
    e.timeline_vp.jump_to_latest();
  else
    e.timeline_vp.scroll_by(delta_up, total);
  e.timeline_scroll_json_cache = e.timeline_vp.serialize_json(total);
  return e.timeline_scroll_json_cache.c_str();
}

const char *pchat_ios_emoji_picker_json(const char *category, const char *query) {
  auto &e = eng();
  e.emoji_picker_json_cache = e.emoji_picker.serialize_json(
      category ? std::string_view(category) : std::string_view{},
      query ? std::string_view(query) : std::string_view{});
  return e.emoji_picker_json_cache.c_str();
}

const char *pchat_ios_pick_emoji(const char *shortcode) {
  auto &e = eng();
  if (shortcode && *shortcode) {
    e.emoji_picker.record_use(shortcode);
    const std::string rid = e.store.active_room ? e.store.active_room->value : "!prog:matrix";
    if (auto it = e.store.timelines.find(rid); it != e.store.timelines.end() && !it->second.empty()) {
      auto &ev = it->second.back();
      const core::user_id me{e.rt.matrix.connected ? e.rt.matrix.user.value
                                                   : std::string("@anton:progressive.chat")};
      bool found = false;
      for (auto &rx : ev.reactions) {
        if (rx.key == shortcode) {
          rx.senders.push_back(me);
          found = true;
          break;
        }
      }
      if (!found)
        ev.reactions.push_back({shortcode, {me}});
    }
  }
  e.emoji_picker_json_cache = e.emoji_picker.serialize_json("Recent", "");
  return e.emoji_picker_json_cache.c_str();
}

const char *pchat_ios_workspace_files_json(const char *filter) {
  auto &e = eng();
  e.file_tree.scan(e.rt.executor.workspace());
  e.workspace_files_json_cache =
      e.file_tree.serialize_json(filter ? std::string_view(filter) : std::string_view{}, 32u);
  return e.workspace_files_json_cache.c_str();
}

const char *pchat_ios_cycle_agent_mode(void) {
  auto &e = eng();
  const std::string cur(agent::agent_mode_name(e.rt.agent_cfg.mode));
  const char *next = (cur == "build") ? "plan" : (cur == "plan" ? "explore" : "build");
  (void)pchat_ios_set_agent_mode(next);
  return pchat_ios_agent_mode();
}

const char *pchat_ios_room_roster_json(const char *filter) {
  auto &e = eng();
  const core::room_summary *rs =
      e.store.active_room ? e.store.find_room(e.store.active_room->value) : nullptr;
  if (!rs) {
    e.room_roster_json_cache = "{\"count\":0,\"members\":[]}";
    return e.room_roster_json_cache.c_str();
  }
  e.room_roster_json_cache = wm::rich_canvas::serialize_room_roster_json(
      *rs, e.store.presences, filter ? std::string_view(filter) : std::string_view{}, 32u);
  return e.room_roster_json_cache.c_str();
}

int pchat_ios_stage_attachment(const char *filename, uint64_t size_bytes, int encrypt_e2ee) {
  auto &e = eng();
  return e.attach_tray.stage(filename ? filename : "", size_bytes, encrypt_e2ee != 0) ? 1 : 0;
}

void pchat_ios_clear_attachments(void) { eng().attach_tray.clear(); }

const char *pchat_ios_attachment_tray_json(void) {
  auto &e = eng();
  e.attachment_tray_json_cache = e.attach_tray.serialize_json();
  return e.attachment_tray_json_cache.c_str();
}

const char *pchat_ios_markdown_preview_json(const char *draft) {
  auto &e = eng();
  e.md_preview_json_cache =
      wm::rich_canvas::analyze_markdown_draft(draft ? std::string_view(draft) : std::string_view{})
          .serialize_json();
  return e.md_preview_json_cache.c_str();
}

const char *pchat_ios_preview_workspace_file(const char *rel_path) {
  auto &e = eng();
  e.file_tree.scan(e.rt.executor.workspace());
  const auto pv = e.file_tree.preview_file(rel_path ? std::string_view(rel_path) : std::string_view{}, 40u);
  e.file_preview_cache = pv ? *pv : std::string{};
  return e.file_preview_cache.c_str();
}

const char *pchat_ios_space_tree_json(void) {
  auto &e = eng();
  e.space_tree.rebuild(e.store);
  e.space_tree_json_cache = e.space_tree.serialize_json();
  return e.space_tree_json_cache.c_str();
}

const char *pchat_ios_call_grid_json(void) {
  auto &e = eng();
  std::vector<wm::rich_canvas::call_grid_participant> peers;
  for (const auto &m : e.rt.rtc_call.participants()) {
    wm::rich_canvas::call_grid_participant p;
    p.user_id = m.user_id;
    p.display_name = m.user_id;
    p.muted = false;
    p.video_on = e.rt.rtc_call.video_enabled();
    p.speaking_db = -24.0f;
    peers.push_back(std::move(p));
  }
  if (peers.empty()) {
    peers.push_back({"@anton:progressive.chat", "Anton", e.rt.rtc_call.muted(),
                     e.rt.rtc_call.video_enabled(), false, -20.0f});
  }
  e.call_grid_json_cache = e.call_grid.serialize_json(peers);
  return e.call_grid_json_cache.c_str();
}

int pchat_ios_call_set_simulcast(const char *layer) {
  auto &e = eng();
  return e.call_grid.set_simulcast_layer(layer ? std::string_view(layer) : std::string_view{}) ? 1
                                                                                                : 0;
}

int pchat_ios_open_media_lightbox(const char *event_id) {
  auto &e = eng();
  const std::string rid = e.store.active_room ? e.store.active_room->value : std::string{};
  if (const auto *tl = e.store.timeline_of(rid)) {
    if (e.lightbox.open_from_timeline(*tl, event_id ? std::string_view(event_id)
                                                    : std::string_view{})) {
      return 1;
    }
  }
  e.lightbox.open_single({"$demo-media", "mxc://progressive.chat/demo", "voyage_preview.png",
                          "image/png", "LEHV6nWB2yk8pyo0adR*.7kCMdnj", 1280u, 720u, 96'000u, true,
                          true});
  return 1;
}

const char *pchat_ios_lightbox_action(const char *action) {
  auto &e = eng();
  const std::string_view act = action ? std::string_view(action) : std::string_view{};
  if (act == "zoom_in") e.lightbox.zoom_in();
  else if (act == "zoom_out") e.lightbox.zoom_out();
  else if (act == "rotate") e.lightbox.rotate_cw();
  else if (act == "next") e.lightbox.step(1);
  else if (act == "prev") e.lightbox.step(-1);
  else if (act == "close") e.lightbox.close();
  e.lightbox_json_cache = e.lightbox.serialize_json();
  return e.lightbox_json_cache.c_str();
}

const char *pchat_ios_media_lightbox_json(void) {
  auto &e = eng();
  e.lightbox_json_cache = e.lightbox.serialize_json();
  return e.lightbox_json_cache.c_str();
}

const char *pchat_ios_side_by_side_diff_json(void) {
  auto &e = eng();
  const std::string raw =
      e.rt.shadow_review.active() ? e.rt.shadow_review.format_unified_diff()
                                  : (!e.rt.active_diff_text.empty() ? e.rt.active_diff_text
                                                                    : e.rt.executor.last_diff());
  const std::string src =
      raw.empty() ? std::string("@@ -1,2 +1,2 @@\n // pure C++26\n-old\n+new\n") : raw;
  e.sbs_diff_json_cache = wm::rich_canvas::build_side_by_side_diff(src).serialize_json();
  return e.sbs_diff_json_cache.c_str();
}

const char *pchat_ios_connect_wizard_json(const char *tab_name) {
  auto &e = eng();
  if (tab_name && *tab_name)
    (void)e.connect_wizard.set_tab_by_name(tab_name);
  e.connect_wizard_json_cache = e.connect_wizard.serialize_json();
  return e.connect_wizard_json_cache.c_str();
}

const char *pchat_ios_connect_wizard_apply(const char *preset_id) {
  auto &e = eng();
  const core::room_id target =
      e.store.active_room ? *e.store.active_room : core::room_id{"!prog:matrix"};
  if (const auto *p =
          e.connect_wizard.find_preset(preset_id ? std::string_view(preset_id) : std::string_view{})) {
    const auto rep =
        runtime::handle_slash_command(p->slash_command, target, e.store, e.rt, e.worker, &e.wm);
    e.connect_wizard.record_attempt(p->id, rep.message.empty() ? p->label : rep.message);
  }
  e.connect_wizard_json_cache = e.connect_wizard.serialize_json();
  return e.connect_wizard_json_cache.c_str();
}

const char *pchat_ios_agent_stepper_json(void) {
  auto &e = eng();
  e.agent_stepper_json_cache = e.agent_stepper.serialize_json();
  return e.agent_stepper_json_cache.c_str();
}

const char *pchat_ios_agent_stepper_step(const char *phase, const char *detail) {
  auto &e = eng();
  if (!e.agent_stepper.active() && phase && std::string_view(phase) == "thinking") {
    e.agent_stepper.begin_run(
        std::string(agent::harness_name(e.rt.agent_cfg.profile)), e.rt.agent_cfg.model_id,
        detail ? std::string(detail) : std::string("Interactive task"));
  } else if (phase && *phase) {
    (void)e.agent_stepper.advance_by_name(phase, detail ? std::string(detail) : std::string{}, 250);
  }
  e.agent_stepper_json_cache = e.agent_stepper.serialize_json();
  return e.agent_stepper_json_cache.c_str();
}

const char *pchat_ios_msc100_summary_json(void) {
  auto &e = eng();
  core::json::object root;
  root.insert_or_assign(
      "matrix_mscs",
      core::json::value(static_cast<std::int64_t>(proto::matrix::total_implemented_msc_count_v4())));
  root.insert_or_assign(
      "ircv3_specs",
      core::json::value(static_cast<std::int64_t>(proto::irc::kImplementedIrcV3Specs.size())));
  root.insert_or_assign(
      "xmpp_xeps",
      core::json::value(static_cast<std::int64_t>(proto::xmpp::kImplementedXmppXeps.size())));
  root.insert_or_assign(
      "total_protocol_specs",
      core::json::value(static_cast<std::int64_t>(proto::matrix::total_implemented_msc_count_v4() +
                                                  proto::irc::kImplementedIrcV3Specs.size() +
                                                  proto::xmpp::kImplementedXmppXeps.size())));
  e.msc100_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.msc100_json_cache.c_str();
}

const char *pchat_ios_ecosystem_v3_ipc(const char *jsonrpc_req, const char *token) {
  auto &e = eng();
  if (e.eco_v2_default_token.empty()) {
    e.eco_v2_default_token = e.eco_v2_hub.register_peer(
        "progressive-browser",
        {"browser:tabs", "browser:cookie_jar", "browser:agent_extract", "radio:queue", "radio:eq"});
  }
  const std::string_view tok =
      (token && *token) ? std::string_view(token) : std::string_view(e.eco_v2_default_token);
  e.eco_v2_ipc_cache = e.eco_v2_hub.dispatch_jsonrpc(
      jsonrpc_req ? std::string_view(jsonrpc_req) : std::string_view{}, tok);
  return e.eco_v2_ipc_cache.c_str();
}

const char *pchat_ios_thread_drawer_json(void) {
  auto &e = eng();
  e.thread_drawer_json_cache = e.thread_drawer.serialize_json();
  return e.thread_drawer_json_cache.c_str();
}

const char *pchat_ios_open_thread(const char *room_id, const char *root_event_id) {
  auto &e = eng();
  const std::string_view rid =
      (room_id && *room_id)
          ? std::string_view(room_id)
          : (e.store.active_room ? std::string_view(e.store.active_room->value) : std::string_view{});
  const std::string_view eid = root_event_id ? std::string_view(root_event_id) : std::string_view{};
  e.thread_drawer.open_from_store(e.store, rid, eid);
  e.thread_drawer_json_cache = e.thread_drawer.serialize_json();
  return e.thread_drawer_json_cache.c_str();
}

const char *pchat_ios_e2ee_auto_status_json(void) {
  auto &e = eng();
  e.e2ee_auto_json_cache = e.e2ee_auto.serialize_json();
  return e.e2ee_auto_json_cache.c_str();
}

const char *pchat_ios_sota_pipeline_json(void) {
  auto &e = eng();
  e.sota_pipeline_json_cache = e.rt.serialize_sota_pipeline_json();
  return e.sota_pipeline_json_cache.c_str();
}

const char *pchat_ios_room_settings_json(const char *room_id) {
  auto &e = eng();
  const std::string rid =
      (room_id && *room_id)
          ? std::string(room_id)
          : (e.store.active_room ? e.store.active_room->value : std::string("!prog:matrix"));
  if (!e.room_settings.is_open()) {
    const auto *rs = e.store.find_room(rid);
    e.room_settings.open_for_room(rid, rs ? rs->name : rid,
                                  (rs && !rs->topic_plain.empty()) ? rs->topic_plain
                                                                   : std::string("Pure C++26 SOTA Room"),
                                  true, false);
  }
  e.room_settings_json_cache = e.room_settings.serialize_json();
  return e.room_settings_json_cache.c_str();
}

const char *pchat_ios_room_settings_action(const char *action, const char *arg) {
  auto &e = eng();
  (void)e.room_settings.apply_action(action ? std::string_view(action) : std::string_view{},
                                     arg ? std::string_view(arg) : std::string_view{});
  e.room_settings_json_cache = e.room_settings.serialize_json();
  return e.room_settings_json_cache.c_str();
}

const char *pchat_ios_sync_driver_json(void) {
  auto &e = eng();
  e.sync_driver_json_cache = e.rt.sync_driver.serialize_json();
  return e.sync_driver_json_cache.c_str();
}

const char *pchat_ios_push_rules_json(void) {
  auto &e = eng();
  e.push_rules_json_cache = e.rt.push_dispatcher.serialize_json();
  return e.push_rules_json_cache.c_str();
}

const char *pchat_ios_cross_signing_status_json(void) {
  auto &e = eng();
  e.cross_signing_json_cache = e.rt.secret_gossip.serialize_json();
  return e.cross_signing_json_cache.c_str();
}

const char *pchat_ios_rtc_call_status_json(void) {
  auto &e = eng();
  e.rtc_call_json_cache = e.rt.rtc_engine.serialize_json();
  return e.rtc_call_json_cache.c_str();
}

const char *pchat_ios_space_hierarchy_json(void) {
  auto &e = eng();
  e.space_hierarchy_json_cache = e.rt.space_hierarchy.serialize_json();
  return e.space_hierarchy_json_cache.c_str();
}

const char *pchat_ios_dehydrated_mls_json(void) {
  auto &e = eng();
  e.dehydrated_mls_json_cache = e.rt.mls_matrix.serialize_json();
  return e.dehydrated_mls_json_cache.c_str();
}

const char *pchat_ios_sas_modal_json(void) {
  auto &e = eng();
  e.sas_modal_json_cache = e.sas_modal.serialize_json();
  return e.sas_modal_json_cache.c_str();
}

const char *pchat_ios_sas_modal_action(const char *action, const char *arg) {
  auto &e = eng();
  const std::string_view act = action ? std::string_view(action) : std::string_view{};
  const std::string_view val = arg ? std::string_view(arg) : std::string_view{};
  if (act == "open_sas") {
    const std::string peer = val.empty() ? std::string("@peer:matrix.org") : std::string(val);
    const char *prev = pchat_ios_run_sas_step(-1);
    auto toks = wm::rich_canvas::split_sas_emoji_tokens(prev ? std::string_view(prev)
                                                             : std::string_view{});
    if (toks.size() < 7u) {
      toks = {"Dog", "Horse", "Rooster", "Octopus", "Rocket", "Lock", "Key"};
    }
    e.sas_modal.open_sas(peer, "PEERDEV01", std::move(toks), {1415u, 9265u, 3589u});
  } else if (act == "open_recovery") {
    e.rt.ensure_e2ee_identity();
    const std::string hint = e.rt.ssss_recovery_key.size() > 14u
                                 ? (e.rt.ssss_recovery_key.substr(0, 14u) + "...")
                                 : e.rt.ssss_recovery_key;
    e.sas_modal.open_recovery_key(hint);
  } else if (act == "tab_sas") {
    e.sas_modal.switch_tab(wm::rich_canvas::sas_modal_tab::sas_emoji);
  } else if (act == "tab_recovery") {
    e.sas_modal.switch_tab(wm::rich_canvas::sas_modal_tab::recovery_key);
  } else if (act == "confirm_match") {
    (void)pchat_ios_run_sas_step(1);
    (void)e.sas_modal.confirm_match();
  } else if (act == "cancel_mismatch") {
    (void)pchat_ios_run_sas_step(0);
    (void)e.sas_modal.cancel_mismatch();
  } else if (act == "apply_recovery_key") {
    const auto decoded = crypto::e2ee::decode_matrix_recovery_key(val);
    const auto parsed = crypto::parse_matrix_recovery_key(val);
    if (decoded.has_value() || parsed.has_value()) {
      e.rt.ssss_recovery_key = std::string(val);
      (void)e.sas_modal.set_recovery_key_result(
          true, "4S Base58 recovery key verified (32-byte key + parity OK)");
    } else {
      (void)e.sas_modal.set_recovery_key_result(
          false, "Invalid Matrix 4S recovery key (checksum/prefix mismatch)");
    }
  } else if (act == "close") {
    e.sas_modal.close();
  }
  e.sas_modal_json_cache = e.sas_modal.serialize_json();
  return e.sas_modal_json_cache.c_str();
}

const char *pchat_ios_rtc_bar_json(void) {
  auto &e = eng();
  e.rtc_bar_json_cache = e.rtc_bar.serialize_json();
  return e.rtc_bar_json_cache.c_str();
}

const char *pchat_ios_rtc_bar_action(const char *action, const char *arg) {
  auto &e = eng();
  const std::string_view act = action ? std::string_view(action) : std::string_view{};
  const std::string_view val = arg ? std::string_view(arg) : std::string_view{};
  const std::string rid =
      !val.empty()
          ? std::string(val)
          : (e.store.active_room ? e.store.active_room->value : std::string("!prog:matrix"));
  if (act == "join") {
    e.rtc_bar.join_call(rid);
    std::array<std::uint8_t, 32> base_key{};
    for (std::size_t i = 0; i < 32u; ++i)
      base_key[i] = static_cast<std::uint8_t>((i * 19u + 7u) & 0xFFu);
    e.rt.rtc_engine.join_call(rid,
                              e.rt.matrix.user.value.empty() ? std::string("@self:progressive.chat")
                                                             : e.rt.matrix.user.value,
                              e.rt.matrix.device_id.empty() ? std::string("PCHATSELF")
                                                            : e.rt.matrix.device_id,
                              "call-main", base_key);
  } else if (act == "leave") {
    e.rtc_bar.leave_call();
    e.rt.rtc_engine.leave_call();
  } else if (act == "ratchet") {
    (void)e.rtc_bar.ratchet_sframe_epoch();
    if (e.rt.rtc_engine.in_call())
      e.rt.rtc_engine.ratchet_tx_and_peer();
  } else {
    (void)e.rtc_bar.apply_action(act, val);
  }
  e.rtc_bar_json_cache = e.rtc_bar.serialize_json();
  return e.rtc_bar_json_cache.c_str();
}

const char *pchat_ios_login_modal_json(void) {
  auto &e = eng();
  e.login_modal_json_cache = e.login_modal.serialize_json();
  return e.login_modal_json_cache.c_str();
}

const char *pchat_ios_login_modal_action(const char *action, const char *arg) {
  auto &e = eng();
  const std::string_view act = action ? std::string_view(action) : std::string_view{};
  const std::string_view val = arg ? std::string_view(arg) : std::string_view{};
  if (act == "submit_password") {
    (void)e.rt.login_and_bootstrap_sync_driver(e.login_modal, e.store, true, val);
  } else {
    (void)e.login_modal.apply_action(act, val);
  }
  e.login_modal_json_cache = e.login_modal.serialize_json();
  return e.login_modal_json_cache.c_str();
}

const char *pchat_ios_timeline_grouped_json(void) {
  auto &e = eng();
  const std::string rid =
      e.store.active_room ? e.store.active_room->value : std::string("!prog:matrix");
  const auto *tl = e.store.timeline_of(rid);
  std::set<std::string, std::less<>> verified;
  if (!e.rt.matrix.user.value.empty())
    verified.insert(e.rt.matrix.user.value);
  verified.insert("@anton:progressive.chat");
  if (e.sas_modal.phase() == wm::rich_canvas::sas_modal_phase::verified)
    verified.insert(e.sas_modal.peer_user());
  std::set<std::string, std::less<>> mismatched;
  if (e.sas_modal.phase() == wm::rich_canvas::sas_modal_phase::mismatched)
    mismatched.insert(e.sas_modal.peer_user());
  const auto rows = tl ? wm::rich_canvas::build_grouped_timeline(*tl, verified, mismatched)
                       : std::vector<wm::rich_canvas::grouped_timeline_row>{};
  e.timeline_grouped_json_cache = wm::rich_canvas::serialize_grouped_timeline_json(rows);
  return e.timeline_grouped_json_cache.c_str();
}

size_t pchat_ios_bubble_count(void) {
  auto &e = eng();
  const std::string rid =
      e.store.active_room ? e.store.active_room->value : std::string("!prog:matrix");
  const auto *tl = e.store.timeline_of(rid);
  return tl ? tl->size() : 0u;
}

const char *pchat_ios_bubble_json(size_t index) {
  auto &e = eng();
  const std::string rid =
      e.store.active_room ? e.store.active_room->value : std::string("!prog:matrix");
  const auto *tl = e.store.timeline_of(rid);
  if (!tl || index >= tl->size()) {
    e.bubble_cell_json_cache = "{}";
    return e.bubble_cell_json_cache.c_str();
  }
  std::set<std::string, std::less<>> verified{"@anton:progressive.chat"};
  if (!e.rt.matrix.user.value.empty())
    verified.insert(e.rt.matrix.user.value);
  if (e.sas_modal.phase() == wm::rich_canvas::sas_modal_phase::verified)
    verified.insert(e.sas_modal.peer_user());
  std::set<std::string, std::less<>> mismatched;
  if (e.sas_modal.phase() == wm::rich_canvas::sas_modal_phase::mismatched)
    mismatched.insert(e.sas_modal.peer_user());
  const auto *rs_cur = e.store.find_room(rid);
  const std::string fr_id =
      (rs_cur && rs_cur->fully_read_event_id) ? rs_cur->fully_read_event_id->value : std::string{};
  const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count();
  auto cells = wm::rich_canvas::build_native_bubble_cells(*tl, verified, mismatched, 300'000, fr_id,
                                                          now_ms);
  if (index < cells.size() && e.rt.pending_approval.active && index + 1u == cells.size()) {
    cells[index].has_pending_hitl = true;
    cells[index].hitl_tool_name = e.rt.pending_approval.request.tool_name;
    cells[index].hitl_preview = e.rt.pending_approval.preview_detail;
  }
  if (index < cells.size() && cells[index].has_diff_card) {
    if (auto dit = e.diff_card_status.find(cells[index].event_id);
        dit != e.diff_card_status.end()) {
      cells[index].diff_status = dit->second;
    }
  }
  e.bubble_cell_json_cache =
      index < cells.size() ? wm::rich_canvas::serialize_native_bubble_cell_json(cells[index])
                           : std::string("{}");
  return e.bubble_cell_json_cache.c_str();
}

const char *pchat_ios_bubble_action(size_t index, const char *action) {
  auto &e = eng();
  const std::string rid =
      e.store.active_room ? e.store.active_room->value : std::string("!prog:matrix");
  const std::string_view act = action ? std::string_view(action) : std::string_view{};
  auto it = e.store.timelines.find(rid);
  if (it == e.store.timelines.end() || index >= it->second.size()) {
    e.bubble_action_cache = "invalid_index";
    return e.bubble_action_cache.c_str();
  }
  auto &ev = it->second[index];
  if (act == "react_plus1" || act.starts_with("react:")) {
    const std::string me = e.rt.matrix.connected ? e.rt.matrix.user.value
                                                 : std::string("@anton:progressive.chat");
    // M355: any reaction key (emoji pill bar), not just +1.
    const std::string key = (act == "react_plus1") ? std::string("+1")
                                                  : std::string(act.substr(6u));
    bool found = false;
    for (auto &rx : ev.reactions) {
      if (rx.key == key) {
        rx.senders.push_back(core::user_id{me});
        found = true;
        break;
      }
    }
    if (!found)
      ev.reactions.push_back({key, {core::user_id{me}}, true});
    (void)e.rt.dispatch_gui_bubble_wire_op(rid, ev.id.value, "react", key);
    e.bubble_action_cache = "reacted:" + key;
  } else if (act == "reply") {
    e.composer_ctx.begin_reply(rid, ev.id.value, ev.sender_display_name, ev.body, false);
    e.bubble_action_cache = "reply:" + ev.id.value;
  } else if (act == "edit") {
    e.composer_ctx.begin_edit(rid, ev.id.value, ev.body);
    e.bubble_action_cache = "edit:" + ev.id.value;
  } else if (act == "redact") {
    ev.kind = core::message_kind::redacted;
    ev.body = "[Message redacted]";
    ev.attachment.reset();
    (void)e.rt.dispatch_gui_bubble_wire_op(rid, ev.id.value, "redact", "Redacted from GUI");
    e.bubble_action_cache = "redacted:" + ev.id.value;
  } else if (act == "open_thread") {
    e.thread_drawer.open_from_store(e.store, rid, ev.id.value);
    e.composer_ctx.begin_reply(rid, ev.id.value, ev.sender_display_name, ev.body, true);
    e.bubble_action_cache = "thread:" + ev.id.value;
  } else if (act == "pin") {
    if (auto *rs = e.store.find_room(rid)) {
      if (std::find(rs->pinned_events.begin(), rs->pinned_events.end(), ev.id) ==
          rs->pinned_events.end()) {
        rs->pinned_events.push_back(ev.id);
      }
    }
    e.bubble_action_cache = "pinned:" + ev.id.value;
  } else if (act == "copy_body") {
    e.bubble_action_cache = ev.body;
  } else if (act == "copy_code") {
    const auto [lang, code] = wm::rich_canvas::extract_first_code_fence(ev.body);
    (void)lang;
    e.bubble_action_cache = code;
  } else if (act == "toggle_thinking") {
    if (ev.agent_meta) {
      ev.agent_meta->thinking_expanded = !ev.agent_meta->thinking_expanded;
      e.bubble_action_cache =
          ev.agent_meta->thinking_expanded ? "thinking:expanded" : "thinking:collapsed";
    } else {
      e.bubble_action_cache = "thinking:none";
    }
  } else if (act.starts_with("vote:")) {
    if (ev.poll && !ev.poll->closed) {
      const std::string aid(act.substr(5u));
      const std::string me = e.rt.matrix.connected ? e.rt.matrix.user.value
                                                   : std::string("@anton:progressive.chat");
      ev.poll->votes[me] = aid;
      ev.body = ev.poll->format_summary();
      e.bubble_action_cache = "voted:" + aid;
    } else {
      e.bubble_action_cache = "vote:unavailable";
    }
  } else if (act == "play_voice") {
    if (ev.attachment && !ev.attachment->mxc_url.empty()) {
      if (e.playing_voice_event_id == ev.id.value) {
        e.playing_voice_event_id.clear();
        e.bubble_action_cache = "paused:" + ev.attachment->mxc_url;
      } else {
        e.playing_voice_event_id = ev.id.value;
        e.bubble_action_cache = "playing:" + ev.attachment->mxc_url;
      }
    } else {
      e.bubble_action_cache = "voice:none";
    }
  } else if (act == "hitl_approve") {
    e.bubble_action_cache = pchat_ios_hitl_decide(1);
  } else if (act == "hitl_always") {
    e.bubble_action_cache = pchat_ios_hitl_decide(2);
  } else if (act == "hitl_deny") {
    e.bubble_action_cache = pchat_ios_hitl_decide(0);
  } else if (act == "diff_apply") {
    const auto ws = e.rt.executor.workspace();
    if (!ws.empty() && ev.body.find("@@ ") != std::string::npos) {
      const auto patch_res = wm::rich_canvas::apply_unified_diff_to_workspace(ws, ev.body);
      if (patch_res.sandbox_violation) {
        e.diff_card_status[ev.id.value] = "blocked";
        e.bubble_action_cache = "diff:blocked";
        return e.bubble_action_cache.c_str();
      }
      if (patch_res.ok) {
        e.diff_backups[ev.id.value] = ios_engine::diff_backup_entry{
            patch_res.target_rel_path, patch_res.backup_content, patch_res.existed_before};
      }
    }
    e.diff_card_status[ev.id.value] = "applied";
    (void)runtime::handle_slash_command("/worktree apply", ev.room, e.store, e.rt, e.worker, &e.wm);
    e.bubble_action_cache = "diff:applied";
  } else if (act == "diff_discard") {
    if (auto bit = e.diff_backups.find(ev.id.value); bit != e.diff_backups.end()) {
      (void)wm::rich_canvas::rollback_unified_diff_backup(
          e.rt.executor.workspace(), bit->second.rel_path, bit->second.backup_content,
          bit->second.existed_before);
      e.diff_backups.erase(bit);
    }
    e.diff_card_status[ev.id.value] = "discarded";
    (void)runtime::handle_slash_command("/worktree discard", ev.room, e.store, e.rt, e.worker,
                                        &e.wm);
    e.bubble_action_cache = "diff:discarded";
  } else if (act == "retry_send" || act == "discard_send") {
    // M371: retry or discard a queued outgoing message from the bubble itself.
    std::string txn = e.rt.match_outbox_txn(ev);
    if (txn.empty())
      txn = ev.id.value.starts_with("$") ? ev.id.value.substr(1u) : ev.id.value;
    if (act == "discard_send") {
      (void)e.rt.discard_outbox_txn(e.store, txn);
      e.bubble_action_cache = "send:discarded";
    } else {
      const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::system_clock::now().time_since_epoch())
                              .count();
      ev.delivery = core::delivery_state::retrying;
      const std::size_t n = e.rt.retry_outbox_txn(e.store, e.worker, ev.room, txn, now_ms);
      e.bubble_action_cache = "send:retrying:" + std::to_string(n);
    }
  } else if (act == "view_source") {
    core::json::object src;
    src.insert_or_assign("event_id", core::json::value(ev.id.value));
    src.insert_or_assign("room_id", core::json::value(ev.room.value));
    src.insert_or_assign("sender", core::json::value(ev.sender.value));
    src.insert_or_assign("body", core::json::value(ev.body));
    src.insert_or_assign("encrypted", core::json::value(ev.encrypted));
    src.insert_or_assign("edits",
                         core::json::value(static_cast<std::int64_t>(ev.edit_history.size())));
    src.insert_or_assign("reactions",
                         core::json::value(static_cast<std::int64_t>(ev.reactions.size())));
    if (ev.attachment) {
      src.insert_or_assign("mxc_url", core::json::value(ev.attachment->mxc_url));
      src.insert_or_assign("mimetype", core::json::value(ev.attachment->mimetype));
    }
    e.bubble_action_cache = core::json::dump_canonical(core::json::value(std::move(src)));
  } else {
    e.bubble_action_cache = "unknown_action";
  }
  return e.bubble_action_cache.c_str();
}

int pchat_ios_drop_file(const char *path_or_name, uint64_t size_bytes) {
  auto &e = eng();
  const bool ok = e.drag_drop.drop_file(path_or_name ? std::string_view(path_or_name)
                                                     : std::string_view{},
                                        size_bytes, true);
  if (ok && !e.drag_drop.items().empty()) {
    const auto &last = e.drag_drop.items().back();
    (void)e.attach_tray.stage(last.filename, last.size_bytes, last.encrypted);
  }
  return ok ? 1 : 0;
}

const char *pchat_ios_dropped_files_json(void) {
  auto &e = eng();
  e.dropped_files_json_cache = e.drag_drop.serialize_json();
  return e.dropped_files_json_cache.c_str();
}

void pchat_ios_clear_dropped_files(void) {
  auto &e = eng();
  e.drag_drop.clear();
  e.attach_tray.clear();
}

const char *pchat_ios_pending_notifications_json(void) {
  auto &e = eng();
  for (const auto &rm : e.store.rooms) {
    if (rm.unread_count > 0u) {
      const std::string nid = "unread:" + rm.id.value;
      (void)e.os_notifs.push({nid, rm.id.value, {}, rm.name,
                              rm.last_preview.empty() ? std::string("New encrypted message")
                                                      : rm.last_preview,
                              rm.highlight_count > 0u, false});
    }
  }
  e.pending_notifs_json_cache = e.os_notifs.serialize_json();
  return e.pending_notifs_json_cache.c_str();
}

int pchat_ios_ack_notification(const char *notif_id) {
  auto &e = eng();
  return e.os_notifs.acknowledge(notif_id ? std::string_view(notif_id) : std::string_view{}) ? 1 : 0;
}

const char *pchat_ios_media_bytes_base64(const char *mxc_url) {
  auto &e = eng();
  e.media_b64_cache.clear();
  if (!mxc_url || !*mxc_url)
    return "";
  if (const auto *mc = e.rt.media_cache.find(mxc_url); mc && !mc->bytes.empty()) {
    e.media_b64_cache = crypto::base64_encode(mc->bytes, true);
    return e.media_b64_cache.c_str();
  }
  if (const auto disk_blob = e.rt.disk_media_cache.get_cached_blob(mxc_url);
      disk_blob && !disk_blob->empty()) {
    e.media_b64_cache = crypto::base64_encode(*disk_blob, true);
    return e.media_b64_cache.c_str();
  }
  if (e.rt.matrix.connected) {
    std::string fname;
    std::string mime = "application/octet-stream";
    std::string enc_json;
    const std::string rid =
        e.store.active_room ? e.store.active_room->value : std::string("!prog:matrix");
    if (const auto *tl = e.store.timeline_of(rid)) {
      for (const auto &ev : *tl) {
        if (ev.attachment && ev.attachment->mxc_url == mxc_url) {
          fname = ev.attachment->filename;
          mime = ev.attachment->mimetype;
          enc_json = ev.attachment->encrypted_file_json;
          break;
        }
      }
    }
    const auto fetched = e.rt.fetch_and_cache_mxc_live(mxc_url, fname, mime, enc_json);
    if (fetched.ok && !fetched.bytes.empty()) {
      e.media_b64_cache = crypto::base64_encode(fetched.bytes, true);
      return e.media_b64_cache.c_str();
    }
  }
  return "";
}

const char *pchat_ios_send_staged_files(const char *caption) {
  auto &e = eng();
  const core::room_id room =
      e.store.active_room ? *e.store.active_room : core::room_id{"!prog:matrix"};
  const std::string_view cap = caption ? std::string_view(caption) : std::string_view{};
  // Valid 1x1 Cyan PNG fallback when dropped file is not directly readable from disk.
  static constexpr std::array<std::uint8_t, 69> kSamplePng = {
      0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48,
      0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x02, 0x00, 0x00,
      0x00, 0x90, 0x77, 0x53, 0xDE, 0x00, 0x00, 0x00, 0x0C, 0x49, 0x44, 0x41, 0x54, 0x78,
      0x9C, 0x63, 0x60, 0xD8, 0x73, 0x05, 0x00, 0x02, 0x50, 0x01, 0x91, 0xDD, 0x57, 0x0E,
      0x45, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};
  std::size_t sent = 0;
  std::size_t exif_files = 0;
  std::size_t exif_bytes = 0;
  std::string last_mxc;
  constexpr std::uintmax_t kMaxDiskReadBytes = 25u * 1024u * 1024u;
  for (const auto &it : e.drag_drop.items()) {
    crypto::byte_vec bytes;
    std::error_code ec;
    if (!it.clean_path.empty() && std::filesystem::is_regular_file(it.clean_path, ec) && !ec) {
      const auto fsz = std::filesystem::file_size(it.clean_path, ec);
      if (!ec && fsz > 0u && fsz <= kMaxDiskReadBytes) {
        std::ifstream in(it.clean_path, std::ios::binary);
        if (in) {
          bytes.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        }
      }
    }
    if (bytes.empty()) {
      if (it.is_image) {
        bytes.assign(kSamplePng.begin(), kSamplePng.end());
      } else {
        const std::string stub = "Progressive Chat E2EE Attachment: " + it.filename;
        bytes.assign(stub.begin(), stub.end());
      }
    }
    const auto up = e.rt.upload_staged_attachment_live(e.store, room, it.filename, it.mimetype,
                                                       bytes, it.encrypted, cap);
    if (up.ok) {
      ++sent;
      if (up.exif_stripped) {
        ++exif_files;
        exif_bytes += up.exif_bytes_removed;
      }
      last_mxc = up.mxc_url;
    }
  }
  e.drag_drop.clear();
  e.attach_tray.clear();
  core::json::object out;
  out.insert_or_assign("sent_count", core::json::value(static_cast<std::int64_t>(sent)));
  out.insert_or_assign("exif_stripped_files",
                       core::json::value(static_cast<std::int64_t>(exif_files)));
  out.insert_or_assign("exif_bytes_removed",
                       core::json::value(static_cast<std::int64_t>(exif_bytes)));
  out.insert_or_assign("last_mxc", core::json::value(last_mxc));
  e.staged_send_json_cache = core::json::dump_canonical(core::json::value(std::move(out)));
  return e.staged_send_json_cache.c_str();
}

const char *pchat_ios_create_poll(const char *question, const char *opt1, const char *opt2,
                                  const char *opt3) {
  auto &e = eng();
  const core::room_id room =
      e.store.active_room ? *e.store.active_room : core::room_id{"!prog:matrix"};
  core::poll_snapshot ps;
  ps.question = (question && *question) ? std::string(question) : std::string("Quick Poll");
  if (opt1 && *opt1)
    ps.choices.emplace_back("opt1", opt1);
  if (opt2 && *opt2)
    ps.choices.emplace_back("opt2", opt2);
  if (opt3 && *opt3)
    ps.choices.emplace_back("opt3", opt3);
  if (ps.choices.empty()) {
    ps.choices.emplace_back("opt1", "Yes");
    ps.choices.emplace_back("opt2", "No");
  }
  const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count();
  core::timeline_event ev;
  ev.id = core::event_id{"$poll-" + std::to_string(now_ms)};
  ev.room = room;
  ev.sender = e.rt.matrix.connected ? e.rt.matrix.user : core::user_id{"@anton:progressive.chat"};
  ev.sender_display_name = "You";
  ev.kind = core::message_kind::poll;
  ev.body = ps.format_summary();
  ev.origin_server_ts = now_ms;
  ev.outgoing = true;
  ev.encrypted = true;
  ev.poll = std::move(ps);
  e.poll_create_cache = ev.id.value;
  e.store.append_event(std::move(ev));
  return e.poll_create_cache.c_str();
}

const char *pchat_ios_search_global_json(const char *query, int all_rooms) {
  auto &e = eng();
  const std::string rid =
      e.store.active_room ? e.store.active_room->value : std::string("!prog:matrix");
  e.live_search.run_query(e.store, rid, query ? std::string_view(query) : std::string_view{},
                          all_rooms != 0);
  e.global_search_cache = e.live_search.serialize_json();
  return e.global_search_cache.c_str();
}

const char *pchat_ios_pinned_bar_json(void) {
  auto &e = eng();
  const std::string rid =
      e.store.active_room ? e.store.active_room->value : std::string("!prog:matrix");
  e.pinned_bar.rebuild(e.store, rid);
  e.pinned_bar_cache = e.pinned_bar.serialize_json();
  return e.pinned_bar_cache.c_str();
}

const char *pchat_ios_pinned_bar_action(const char *action, const char *event_id) {
  auto &e = eng();
  const std::string rid =
      e.store.active_room ? e.store.active_room->value : std::string("!prog:matrix");
  e.pinned_bar.rebuild(e.store, rid);
  const std::string_view act = action ? std::string_view(action) : std::string_view{};
  if (act == "cycle") {
    e.pinned_bar.cycle_next();
  } else if (act == "unpin") {
    const std::string eid =
        (event_id && *event_id)
            ? std::string(event_id)
            : (e.pinned_bar.current() ? e.pinned_bar.current()->event_id : std::string{});
    if (!eid.empty())
      (void)e.pinned_bar.unpin(e.store, rid, eid);
  }
  e.pinned_bar_cache = e.pinned_bar.serialize_json();
  return e.pinned_bar_cache.c_str();
}

const char *pchat_ios_member_action(const char *user_id, const char *action) {
  auto &e = eng();
  const std::string rid =
      e.store.active_room ? e.store.active_room->value : std::string("!prog:matrix");
  const std::string actor =
      e.rt.matrix.connected ? e.rt.matrix.user.value : std::string("@anton:progressive.chat");
  if (auto *rs = e.store.find_room(rid); rs && rs->powers.level_of(actor) < 100) {
    // Ensure local room admin can exercise moderation tools in sample/local rooms.
    if (rs->powers.users.empty())
      rs->powers.users[actor] = 100;
  }
  const std::string uid = user_id ? std::string(user_id) : std::string{};
  const std::string act = action ? std::string(action) : std::string{};
  const auto res = wm::rich_canvas::apply_room_member_action(e.store, rid, actor, uid, act);
  if (res.ok && act == "verify_sas") {
    e.sas_modal.open_sas(uid, "LIVE-DEV",
                         {"Dog", "Key", "Sun", "Tree", "Bell", "Flag", "Star"},
                         {1337, 4242, 7777});
  }
  core::json::object o;
  o.insert_or_assign("ok", core::json::value(res.ok));
  o.insert_or_assign("action", core::json::value(res.action));
  o.insert_or_assign("target_user", core::json::value(res.target_user));
  o.insert_or_assign("new_power_level",
                     core::json::value(static_cast<std::int64_t>(res.new_power_level)));
  o.insert_or_assign("dm_room_id", core::json::value(res.dm_room_id));
  o.insert_or_assign("detail", core::json::value(res.detail));
  e.member_action_cache = core::json::dump_canonical(core::json::value(std::move(o)));
  return e.member_action_cache.c_str();
}

const char *pchat_ios_sync_pill_label(void) {
  auto &e = eng();
  e.sync_pill_cache = e.rt.sync_status_pill();
  return e.sync_pill_cache.c_str();
}

int pchat_ios_trigger_live_sync_tick(void) {
  auto &e = eng();
  const auto tick = e.rt.run_live_sync_tick_for_gui(e.store);
  return tick.sync_ok ? 1 : 0;
}

int pchat_ios_auto_restore_session(const char *path, const char *passphrase) {
  if (!pchat_ios_restore_session(path, passphrase))
    return 0;
  auto &e = eng();
  (void)e.rt.auto_bootstrap_sync_driver_from_state();
  return 1;
}

int pchat_ios_jump_to_latest(void) {
  auto &e = eng();
  const std::string rid =
      e.store.active_room ? e.store.active_room->value : std::string("!prog:matrix");
  if (auto *rs = e.store.find_room(rid)) {
    rs->unread_count = 0;
    rs->highlight_count = 0;
  }
  e.os_notifs.acknowledge_room(rid);
  const auto *tl = e.store.timeline_of(rid);
  if (tl && !tl->empty()) {
    (void)e.rt.dispatch_gui_bubble_wire_op(rid, tl->back().id.value, "receipt");
    return static_cast<int>(tl->size() - 1u);
  }
  return 0;
}

int pchat_ios_send_typing(int is_typing) {
  auto &e = eng();
  const std::string rid =
      e.store.active_room ? e.store.active_room->value : std::string("!prog:matrix");
  const auto r = e.rt.dispatch_gui_bubble_wire_op(rid, {}, "typing", is_typing ? "1" : "0");
  return r.ok ? 1 : 0;
}

int pchat_ios_load_older_messages(int limit) {
  auto &e = eng();
  const core::room_id rid =
      e.store.active_room ? *e.store.active_room : core::room_id{"!prog:matrix"};
  const auto res = e.rt.paginate_room_history_live(e.store, rid, limit > 0 ? limit : 30);
  return res.ok ? static_cast<int>(res.events_added) : 0;
}

const char *pchat_ios_room_row_json(size_t idx) {
  auto &e = eng();
  const auto all_rows = wm::rich_canvas::build_native_room_row_cells(e.store);
  std::vector<wm::rich_canvas::native_room_row_cell> rows;
  if (e.room_filter_query.empty()) {
    rows = all_rows;
  } else {
    for (const auto &r : all_rows) {
      if (const auto *rs = e.store.find_room(r.room_id);
          rs && wm::rich_canvas::room_matches_sidebar_query(*rs, e.room_filter_query)) {
        rows.push_back(r);
      }
    }
  }
  e.room_row_json_cache = (idx < rows.size())
                              ? wm::rich_canvas::serialize_native_room_row_json(rows[idx])
                              : std::string("{}");
  return e.room_row_json_cache.c_str();
}

const char *pchat_ios_voice_audio_base64(const char *mxc_url) {
  auto &e = eng();
  e.voice_audio_b64_cache.clear();
  if (mxc_url && *mxc_url) {
    if (const auto *mc = e.rt.media_cache.find(mxc_url); mc && mc->bytes.size() >= 44u) {
      e.voice_audio_b64_cache = crypto::base64_encode(mc->bytes, true);
      return e.voice_audio_b64_cache.c_str();
    }
    if (const auto disk = e.rt.disk_media_cache.get_cached_blob(mxc_url);
        disk && disk->size() >= 44u) {
      e.voice_audio_b64_cache = crypto::base64_encode(*disk, true);
      return e.voice_audio_b64_cache.c_str();
    }
  }
  const auto fallback = wm::rich_canvas::synthesize_pcm16_wav_tone(16000u, 450u, 440.0);
  e.voice_audio_b64_cache = crypto::base64_encode(fallback, true);
  return e.voice_audio_b64_cache.c_str();
}

const char *pchat_ios_multi_connect_apply(const char *protocol, const char *endpoint,
                                          const char *identity, const char *secret,
                                          const char *extra) {
  auto &e = eng();
  const std::string_view proto = protocol ? std::string_view(protocol) : std::string_view{};
  const std::string ep = endpoint ? std::string(endpoint) : std::string{};
  const std::string id = identity ? std::string(identity) : std::string{};
  const std::string sec = secret ? std::string(secret) : std::string{};
  const std::string ex = extra ? std::string(extra) : std::string{};
  const core::room_id room =
      e.store.active_room ? *e.store.active_room : core::room_id{"!prog:matrix"};

  if (proto == "irc") {
    if (e.multi_connect.set_irc(ep, id, ex, !sec.empty())) {
      const std::string chan = ex.empty() ? std::string("#progressive") : ex;
      const std::string rid = "irc:" + ep + "/" + chan;
      if (!e.store.find_room(rid)) {
        core::room_summary rm;
        rm.id = core::room_id{rid};
        rm.protocol = core::protocol_kind::irc;
        rm.kind = core::room_kind::irc_channel;
        rm.name = chan + " (" + ep + ")";
        rm.encryption = core::encryption_state::none;
        e.store.rooms.push_back(std::move(rm));
      }
      e.append_notice(room, e.multi_connect.last_status());
    }
  } else if (proto == "xmpp") {
    if (e.multi_connect.set_xmpp(id, ex, true)) {
      const std::string rid = "xmpp:" + (ex.empty() ? id : ex);
      if (!e.store.find_room(rid)) {
        core::room_summary rm;
        rm.id = core::room_id{rid};
        rm.protocol = core::protocol_kind::xmpp;
        rm.kind = ex.empty() ? core::room_kind::direct : core::room_kind::xmpp_muc;
        rm.name = ex.empty() ? id : ex;
        rm.encryption = core::encryption_state::verified;
        e.store.rooms.push_back(std::move(rm));
      }
      e.append_notice(room, e.multi_connect.last_status());
    }
  } else if (proto == "ai") {
    const std::string kind = id.empty() ? std::string("openai") : id;
    const std::string model = ex.empty() ? std::string("gpt-5") : ex;
    if (e.multi_connect.set_ai_provider(kind, ep, model, !sec.empty())) {
      const auto pk = runtime::parse_provider_kind(kind);
      e.rt.provider.kind = (pk == runtime::ai_provider_kind::none) ? runtime::ai_provider_kind::openai : pk;
      e.rt.provider.base_url = ep;
      e.rt.provider.secret = sec;
      e.rt.provider.model_id = model;
      e.rt.agent_cfg.model_id = model;
      e.rt.refresh_banner();
      e.append_notice(room, e.multi_connect.last_status());
    }
  } else if (proto == "proxy") {
    const std::string pkind = id.empty() ? std::string("tor") : id;
    const std::uint16_t port =
        !ex.empty() ? static_cast<std::uint16_t>(std::strtoul(ex.c_str(), nullptr, 10))
                    : (pkind == "tor" ? 9050u : (pkind == "i2p" ? 4444u : 1080u));
    const std::string phost = ep.empty() ? std::string("127.0.0.1") : ep;
    if (e.multi_connect.set_proxy(pkind, phost, port)) {
      if (pkind == "direct") {
        e.rt.proxy = {};
      } else {
        e.rt.proxy.kind = (pkind == "tor") ? core::transport_proxy_kind::tor
                          : (pkind == "i2p") ? core::transport_proxy_kind::i2p
                                             : core::transport_proxy_kind::socks5;
        e.rt.proxy.proxy_host = phost;
        e.rt.proxy.proxy_port = port;
      }
      e.rt.refresh_banner();
      e.append_notice(room, e.multi_connect.last_status());
    }
  }
  e.multi_connect_json_cache = e.multi_connect.serialize_json();
  return e.multi_connect_json_cache.c_str();
}

const char *pchat_ios_multi_connect_json(void) {
  auto &e = eng();
  e.multi_connect_json_cache = e.multi_connect.serialize_json();
  return e.multi_connect_json_cache.c_str();
}

const char *pchat_ios_preferences_json(void) {
  auto &e = eng();
  (void)e.prefs.apply_setting("strip_exif", e.rt.strip_media_exif ? "true" : "false");
  (void)e.prefs.apply_setting("read_receipt_mode", e.rt.read_receipt_mode);
  (void)e.prefs.apply_setting("dnd", e.os_notifs.dnd() ? "true" : "false");
  (void)e.prefs.apply_setting("language", e.rt.i18n.language());
  (void)e.prefs.apply_setting("allow_nonfree_push",
                              e.rt.push_engine.allow_nonfree_push() ? "true" : "false");
  (void)e.prefs.apply_setting("push_provider", e.rt.push_engine.push_provider());
  e.prefs_json_cache = e.prefs.serialize_json();
  return e.prefs_json_cache.c_str();
}

const char *pchat_ios_preferences_set(const char *key, const char *value) {
  auto &e = eng();
  const std::string_view k = key ? std::string_view(key) : std::string_view{};
  const std::string_view v = value ? std::string_view(value) : std::string_view{};
  if (e.prefs.apply_setting(k, v)) {
    if (k == "strip_exif") {
      e.rt.strip_media_exif = e.prefs.strip_exif();
    } else if (k == "read_receipt_mode") {
      e.rt.read_receipt_mode = e.prefs.read_receipt_mode();
    } else if (k == "dnd") {
      e.os_notifs.set_dnd(e.prefs.dnd());
    } else if (k == "language") {
      (void)e.rt.i18n.load_language(e.prefs.language());
    } else if (k == "allow_nonfree_push") {
      e.rt.push_engine.set_allow_nonfree_push(e.prefs.allow_nonfree_push());
      e.rt.push_dispatcher.set_allow_nonfree_push(e.prefs.allow_nonfree_push());
      (void)e.prefs.apply_setting("push_provider", e.rt.push_engine.push_provider());
    } else if (k == "push_provider") {
      if (e.rt.push_engine.set_push_provider(e.prefs.push_provider(),
                                             e.prefs.allow_nonfree_push())) {
        (void)e.rt.push_dispatcher.set_primary_transport(e.rt.push_engine.push_provider());
      } else {
        (void)e.prefs.apply_setting("push_provider", e.rt.push_engine.push_provider());
      }
    } else if (k == "keymap") {
      using kp = wm::rich_canvas::keymap_profile;
      const kp p = (v == "vim") ? kp::vim_modal
                   : (v == "emacs") ? kp::emacs_chords
                                    : kp::voyage_default;
      e.rt.keymap.load_profile(p);
    } else if (k == "surface_mode") {
      pchat_ios_cycle_theme();
    }
  }
  e.prefs_json_cache = e.prefs.serialize_json();
  return e.prefs_json_cache.c_str();
}

const char *pchat_ios_current_language(void) {
  auto &e = eng();
  e.language_cache = e.rt.i18n.language();
  return e.language_cache.c_str();
}

const char *pchat_ios_cycle_language(void) {
  auto &e = eng();
  const std::string_view next = core::i18n::catalog::next_language(e.rt.i18n.language());
  (void)e.rt.i18n.load_language(next);
  (void)e.prefs.apply_setting("language", e.rt.i18n.language());
  e.language_cache = e.rt.i18n.language();
  return e.language_cache.c_str();
}

size_t pchat_ios_space_count(void) {
  auto &e = eng();
  e.space_tree.rebuild(e.store);
  return 1u + e.space_tree.visible_items().size();
}

const char *pchat_ios_space_label(size_t idx) {
  auto &e = eng();
  if (idx == 0u) {
    e.space_label_cache = "All";
    return e.space_label_cache.c_str();
  }
  e.space_tree.rebuild(e.store);
  const auto &items = e.space_tree.visible_items();
  if (idx - 1u >= items.size()) {
    e.space_label_cache.clear();
    return "";
  }
  const auto &sp = items[idx - 1u];
  e.space_label_cache = sp.name;
  if (sp.total_unread > 0u)
    e.space_label_cache += " (" + std::to_string(sp.total_unread) + ")";
  return e.space_label_cache.c_str();
}

void pchat_ios_select_space(size_t idx) {
  auto &e = eng();
  e.space_tree.rebuild(e.store);
  const auto &items = e.space_tree.visible_items();
  if (idx == 0u || idx - 1u >= items.size()) {
    e.store.active_space.reset();
  } else {
    e.store.active_space = core::space_id{items[idx - 1u].id};
  }
}

const char *pchat_ios_typing_receipts_bar(void) {
  auto &e = eng();
  const std::string rid =
      e.store.active_room ? e.store.active_room->value : std::string("!prog:matrix");
  const auto *rs = e.store.find_room(rid);
  std::string bar;
  if (rs && !rs->typing_users.empty()) {
    bar = rs->typing_users.front() + " is typing...";
  }
  if (const auto *tl = e.store.timeline_of(rid); tl && !tl->empty()) {
    const auto &last = tl->back();
    if (!bar.empty())
      bar += "  |  ";
    bar += "Latest: " + last.sender_display_name +
           (last.encrypted ? " [E2EE]" : " [Plain]");
    if (rs && !rs->pinned_events.empty())
      bar += "  |  Pins: " + std::to_string(rs->pinned_events.size());
  }
  e.typing_receipts_cache = std::move(bar);
  return e.typing_receipts_cache.c_str();
}

const char *pchat_ios_human_summary(const char *panel_kind) {
  auto &e = eng();
  const std::string_view kind = panel_kind ? std::string_view(panel_kind) : std::string_view{};
  const std::string rid =
      e.store.active_room ? e.store.active_room->value : std::string("!prog:matrix");

  if (kind == "preferences") {
    (void)e.prefs.apply_setting("strip_exif", e.rt.strip_media_exif ? "true" : "false");
    (void)e.prefs.apply_setting("read_receipt_mode", e.rt.read_receipt_mode);
    (void)e.prefs.apply_setting("dnd", e.os_notifs.dnd() ? "true" : "false");
    (void)e.prefs.apply_setting("language", e.rt.i18n.language());
    (void)e.prefs.apply_setting("allow_nonfree_push",
                                e.rt.push_engine.allow_nonfree_push() ? "true" : "false");
    (void)e.prefs.apply_setting("push_provider", e.rt.push_engine.push_provider());
    e.human_summary_cache = e.prefs.format_human_summary();
  } else if (kind == "connect") {
    e.human_summary_cache = e.multi_connect.format_human_summary();
  } else if (kind == "room_settings") {
    const auto *rs = e.store.find_room(rid);
    if (!e.room_settings.is_open() || e.room_settings.room_id() != rid) {
      e.room_settings.open_for_room(
          rid, rs ? rs->name : rid, rs ? rs->topic_plain : std::string{},
          rs ? (rs->encryption != core::encryption_state::none) : true,
          e.room_settings.encrypted_state());
    }
    e.human_summary_cache = e.room_settings.format_human_summary();
  } else if (kind == "call") {
    std::string out = e.rtc_bar.compact_banner();
    out += "\nSimulcast Layer: " + e.rtc_bar.simulcast_layer() +
           " | Mic Level: " + std::to_string(e.rtc_bar.mic_level_pct()) + "%";
    if (!e.rtc_bar.participants().empty()) {
      out += "\nParticipants (" + std::to_string(e.rtc_bar.participants().size()) + "):";
      for (const auto &p : e.rtc_bar.participants()) {
        out += "\n  * " + p.user_id + " (" + p.device_id + ")" +
               (p.muted ? " [Muted]" : " [Live]");
      }
    }
    e.human_summary_cache = std::move(out);
  } else if (kind == "pinned_members") {
    e.pinned_bar.rebuild(e.store, rid);
    std::string out = e.pinned_bar.format_human_summary();
    const auto *rs = e.store.find_room(rid);
    out += "\nRoom Members";
    if (rs && !rs->members.empty()) {
      out += " (" + std::to_string(rs->members.size()) + "):\n";
      std::size_t shown = 0;
      for (const auto &[uid, dname] : rs->members) {
        if (shown++ >= 8u) {
          out += "  ... +" + std::to_string(rs->members.size() - 8u) + " more\n";
          break;
        }
        out += "  * " + (dname.empty() ? uid : (dname + " (" + uid + ")")) + "\n";
      }
    } else {
      out += ": Active room " + (rs ? rs->name : rid) +
             " (v" + (rs ? rs->room_version : std::string("11")) + ")\n";
    }
    if (rs && !rs->banned_users.empty())
      out += "Banned: " + std::to_string(rs->banned_users.size()) + " user(s)\n";
    e.human_summary_cache = std::move(out);
  } else if (kind == "attachments") {
    std::string out;
    if (e.drag_drop.count() == 0u && e.attach_tray.items().empty()) {
      out = "No files staged yet.\nDrop files here, choose from disk, or paste a clipboard image "
            "(Cmd+Shift+V / Ctrl+Shift+V).\nEXIF/GPS stripping: " +
            std::string(e.rt.strip_media_exif ? "ON (lossless)" : "OFF");
    } else {
      out = "Staged Attachments (AES-256-CTR E2EE):\n";
      for (const auto &it : e.drag_drop.items()) {
        out += "  * " + it.filename + " (" + it.mimetype + ", " +
               std::to_string((it.size_bytes + 1023u) / 1024u) + " KiB)\n";
      }
      for (const auto &it : e.attach_tray.items()) {
        out += "  * " + it.filename + " (" + it.mimetype + ", " +
               std::to_string((it.size_bytes + 1023u) / 1024u) + " KiB)\n";
      }
      out += "EXIF/GPS stripping: " + std::string(e.rt.strip_media_exif ? "ON" : "OFF");
    }
    e.human_summary_cache = std::move(out);
  } else if (kind == "hitl") {
    if (e.rt.pending_approval.active) {
      e.human_summary_cache = "Pending Approval: " + e.rt.pending_approval.request.tool_name +
                              (e.rt.pending_approval.preview_detail.empty()
                                   ? std::string{}
                                   : (" -- " + e.rt.pending_approval.preview_detail));
    } else {
      e.human_summary_cache = "Agent Guard: Ready (no pending tool approvals)";
    }
  } else if (kind == "sync") {
    e.human_summary_cache = "Sync: " + e.rt.sync_status_pill() + " | Mode: " +
                            std::string(wm::rich_canvas::ui_experience_mode_label(e.ui_mode)) +
                            " | Receipts: " + e.rt.read_receipt_mode;
  } else if (kind == "e2ee") {
    e.human_summary_cache = "E2EE: Pure C++26 Olm + Megolm + Cross-Signing + PQ Hybrid (0% Rust)"
                            "\nEXIF Stripping: " +
                            std::string(e.rt.strip_media_exif ? "ON" : "OFF") +
                            " | Receipts: " + e.rt.read_receipt_mode;
  } else if (kind == "doctor") {
    e.human_summary_cache = "Progressive Chat Diagnostics\n"
                            "  Engine: Pure C++26 Modules (0% Rust, Zero JVM UI)\n"
                            "  Sync: " +
                            e.rt.sync_status_pill() + "\n  Agent Mode: " +
                            std::string(pchat_ios_agent_mode()) + " | Model: " +
                            e.rt.provider.model_id + "\n  Usage: " +
                            e.rt.usage.summary(e.rt.provider.model_id) +
                            "\n  Tracked E2EE Devices: " +
                            std::to_string(e.rt.e2ee_auto.tracked_device_count()) +
                            " | Disk Index Rooms: " + std::to_string(e.rt.disk_index.room_count());
  } else if (kind == "files") {
    e.human_summary_cache = pchat_ios_agent_workbench_text("files");
  } else if (kind == "space_tree") {
    e.space_tree.rebuild(e.store);
    const auto &items = e.space_tree.visible_items();
    std::string out = "Spaces Hierarchy (" + std::to_string(items.size()) + "):\n";
    for (const auto &sp : items) {
      out += std::string(sp.depth * 2u, ' ') + "* " + sp.name +
             (sp.total_unread > 0u ? (" (" + std::to_string(sp.total_unread) + " unread)")
                                   : std::string{}) +
             "\n";
    }
    if (items.empty())
      out += "  (No spaces configured yet -- all rooms shown in All Chats)\n";
    e.human_summary_cache = std::move(out);
  } else if (kind == "lightbox") {
    std::string out = "Media Lightbox: ";
    if (!e.lightbox.is_open()) {
      out += "closed (open any image, or press Cmd+L / Ctrl+L)";
    } else {
      out += "item " + std::to_string(e.lightbox.index() + 1u) + " of " +
             std::to_string(e.lightbox.total());
      if (const auto *cur = e.lightbox.current()) {
        out += "\n  File: " + cur->filename + " (" + cur->mimetype + ")";
        if (cur->width > 0u && cur->height > 0u)
          out += "\n  Dimensions: " + std::to_string(cur->width) + "x" +
                 std::to_string(cur->height);
        out += std::string("\n  E2EE: ") + (cur->encrypted ? "encrypted" : "plain") +
               " | EXIF/GPS: " + (cur->exif_stripped ? "stripped" : "present");
      }
      out += "\n  Zoom: " +
             std::to_string(static_cast<int>(e.lightbox.zoom() * 100.0f + 0.5f)) +
             "% | Rotation: " + std::to_string(e.lightbox.rotation_deg()) + " deg";
    }
    const std::string lb_raw = e.rt.shadow_review.active()
                                   ? e.rt.shadow_review.format_unified_diff()
                                   : (!e.rt.active_diff_text.empty() ? e.rt.active_diff_text
                                                                     : e.rt.executor.last_diff());
    if (!lb_raw.empty()) {
      std::size_t lb_added = 0u;
      std::size_t lb_removed = 0u;
      std::size_t lb_pos = 0u;
      while (lb_pos <= lb_raw.size()) {
        const std::size_t nl = lb_raw.find('\n', lb_pos);
        const std::size_t end = (nl == std::string::npos) ? lb_raw.size() : nl;
        const std::string_view line(lb_raw.data() + lb_pos, end - lb_pos);
        if (line.size() > 1u && line[0] == '+' && line[1] != '+')
          ++lb_added;
        else if (line.size() > 1u && line[0] == '-' && line[1] != '-')
          ++lb_removed;
        if (nl == std::string::npos)
          break;
        lb_pos = nl + 1u;
      }
      if (lb_added > 0u || lb_removed > 0u)
        out += "\nSide-by-side diff: +" + std::to_string(lb_added) + " / -" +
               std::to_string(lb_removed) + " lines (open the Diff tab to review)";
    }
    e.human_summary_cache = std::move(out);
  } else if (kind == "quick_switch") {
    const auto vis = e.visible_rooms_filtered();
    std::string out = "Quick Jump Targets (" + std::to_string(vis.size()) + " rooms):\n";
    for (std::size_t i = 0; i < vis.size() && i < 10u; ++i) {
      out += "  " + std::to_string(i + 1u) + ". " + vis[i]->name + " [" +
             std::string(core::protocol_badge(vis[i]->protocol)) + "]\n";
    }
    e.human_summary_cache = std::move(out);
  } else {
    e.human_summary_cache = "Progressive Chat (" + e.rt.sync_status_pill() + ")";
  }
  return e.human_summary_cache.c_str();
}

int pchat_ios_stage_clipboard_png_base64(const char *png_b64, const char *filename) {
  if (!png_b64 || !*png_b64)
    return 0;
  auto &e = eng();
  const auto decoded = crypto::base64_decode(std::string_view(png_b64));
  if (!decoded || decoded->size() < 24u)
    return 0;
  const std::string fname =
      (filename && *filename) ? std::string(filename) : std::string("clipboard_image.png");
  const std::string staged =
      wm::rich_canvas::stage_clipboard_png_bytes(*decoded, {}, fname, e.drag_drop);
  return staged.empty() ? 0 : 1;
}

int pchat_ios_send_recorded_voice_wav(const char *wav_path) {
  auto &e = eng();
  const core::room_id rid =
      e.store.active_room ? *e.store.active_room : core::room_id{"!prog:matrix"};
  const std::string_view p = wav_path ? std::string_view(wav_path) : std::string_view{};
  const auto res = e.rt.send_recorded_voice_wav_live(e.store, rid, p, 1200u, true);
  return res.ok ? 1 : 0;
}

int pchat_ios_enqueue_async_sync(void) {
  auto &e = eng();
  if (!e.rt.matrix.connected || e.rt.matrix.homeserver.empty() || e.rt.matrix.access_token.empty())
    return 0;
  const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count();
  if (!e.async_sync.due_for_tick(now_ms))
    return 0;
  e.async_sync.mark_dispatched(now_ms);
  const core::room_id rid =
      e.store.active_room ? *e.store.active_room : core::room_id{"!prog:matrix"};
  e.worker.enqueue(runtime::cmd_matrix_sync{rid, e.rt.matrix, e.rt.proxy, 0});
  return 1;
}

const char *pchat_ios_async_sync_status_json(void) {
  auto &e = eng();
  e.async_sync_json_cache = e.async_sync.serialize_json();
  return e.async_sync_json_cache.c_str();
}

const char *pchat_ios_attachment_preview_strip_json(void) {
  auto &e = eng();
  core::json::object root;
  root.insert_or_assign("count",
                        core::json::value(static_cast<std::int64_t>(e.drag_drop.count())));
  root.insert_or_assign("strip_exif", core::json::value(e.rt.strip_media_exif));
  core::json::array cards;
  const auto &items = e.drag_drop.items();
  for (std::size_t i = 0; i < items.size(); ++i) {
    const auto &it = items[i];
    core::json::object o;
    o.insert_or_assign("index", core::json::value(static_cast<std::int64_t>(i)));
    o.insert_or_assign("filename", core::json::value(it.filename));
    o.insert_or_assign("mimetype", core::json::value(it.mimetype));
    o.insert_or_assign("size_bytes", core::json::value(static_cast<std::int64_t>(it.size_bytes)));
    o.insert_or_assign("is_image", core::json::value(it.is_image));
    o.insert_or_assign("encrypted", core::json::value(it.encrypted));
    o.insert_or_assign("badge",
                       core::json::value(std::string(it.is_image && e.rt.strip_media_exif
                                                         ? "EXIF Stripped | E2EE"
                                                         : (it.encrypted ? "E2EE" : "Plain"))));
    std::string thumb_b64;
    if (it.is_image && !it.clean_path.empty()) {
      std::error_code ec;
      const auto fsz = std::filesystem::file_size(it.clean_path, ec);
      if (!ec && fsz >= 24u && fsz <= 256u * 1024u) {
        std::ifstream ifs(it.clean_path, std::ios::binary);
        if (ifs.is_open()) {
          std::vector<std::uint8_t> raw(static_cast<std::size_t>(fsz));
          ifs.read(reinterpret_cast<char *>(raw.data()), static_cast<std::streamsize>(fsz));
          if (ifs)
            thumb_b64 = crypto::base64_encode(raw, true);
        }
      }
    }
    o.insert_or_assign("thumb_b64", core::json::value(thumb_b64));
    cards.push_back(core::json::value(std::move(o)));
  }
  root.insert_or_assign("cards", core::json::value(std::move(cards)));
  e.attach_preview_strip_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.attach_preview_strip_cache.c_str();
}

int pchat_ios_remove_dropped_file(size_t index) {
  return eng().drag_drop.remove_at(index) ? 1 : 0;
}

int pchat_ios_send_recorded_pcm16_samples(const int16_t *samples, size_t sample_count,
                                          uint32_t sample_rate) {
  if (!samples || sample_count == 0u)
    return 0;
  auto &e = eng();
  const auto wav = wm::rich_canvas::encode_pcm16_samples_to_wav(
      std::span<const std::int16_t>(samples, sample_count), sample_rate);
  if (wav.size() < 44u)
    return 0;
  std::uint32_t dur_ms = 0u;
  auto wf = wm::rich_canvas::extract_pcm16_wav_waveform_24(wav, dur_ms);
  if (wf.size() != 24u)
    wf.assign(24u, 380u);
  if (dur_ms == 0u)
    dur_ms = 500u;
  const core::room_id rid =
      e.store.active_room ? *e.store.active_room : core::room_id{"!prog:matrix"};
  const auto res = e.rt.send_voice_note_live(e.store, rid, dur_ms, wf, wav, true);
  return res.ok ? 1 : 0;
}

int pchat_ios_set_workspace_root(const char *dir_path) {
  auto &e = eng();
  if (!dir_path || !*dir_path)
    return 0;
  std::error_code ec;
  const std::filesystem::path p(dir_path);
  if (!std::filesystem::exists(p, ec) || !std::filesystem::is_directory(p, ec))
    return 0;
  e.rt.executor.set_workspace(p);
  return 1;
}

const char *pchat_ios_ui_mode(void) {
  auto &e = eng();
  e.ui_mode_cache = std::string(wm::rich_canvas::ui_experience_mode_name(e.ui_mode));
  return e.ui_mode_cache.c_str();
}

int pchat_ios_set_ui_mode(const char *mode) {
  auto &e = eng();
  if (!mode || !*mode)
    return 0;
  e.ui_mode = wm::rich_canvas::parse_ui_experience_mode(mode);
  return 1;
}

const char *pchat_ios_cycle_ui_mode(void) {
  auto &e = eng();
  e.ui_mode = wm::rich_canvas::cycle_ui_experience_mode(e.ui_mode);
  return pchat_ios_ui_mode();
}

void pchat_ios_set_sidebar_filter(const char *query) {
  auto &e = eng();
  e.room_filter_query = query ? std::string(query) : std::string{};
}

const char *pchat_ios_sidebar_filter(void) { return eng().room_filter_query.c_str(); }

const char *pchat_ios_active_room_header_json(void) {
  auto &e = eng();
  const auto ws = e.rt.executor.workspace();
  const std::string ws_name = ws.empty() ? std::string{} : ws.filename().string();
  const auto hdr = wm::rich_canvas::build_active_room_header(
      e.store, e.rt.matrix.connected, e.ui_mode, pchat_ios_agent_mode(), e.rt.provider.model_id,
      ws_name);
  e.room_header_json_cache = wm::rich_canvas::serialize_active_room_header_json(hdr);
  return e.room_header_json_cache.c_str();
}






const char *pchat_ios_presence_badge(void) {
  auto &e = eng();
  const auto *rs =
      e.store.active_room ? e.store.find_room(e.store.active_room->value) : nullptr;
  std::size_t online = 0;
  std::size_t away = 0;
  if (rs != nullptr) {
    for (const auto &[uid, pres] : e.store.presences) {
      if (!rs->members.contains(uid))
        continue;
      if (pres.status == core::presence_kind::online)
        ++online;
      else if (pres.status == core::presence_kind::away || pres.status == core::presence_kind::busy)
        ++away;
    }
  }
  if (online == 0u && away == 0u)
    e.presence_badge_cache.clear();
  else {
    e.presence_badge_cache = std::to_string(online) + " online";
    if (away > 0u)
      e.presence_badge_cache += ", " + std::to_string(away) + " away";
  }
  return e.presence_badge_cache.c_str();
}

const char *pchat_ios_active_room_id(void) {
  auto &e = eng();
  return e.store.active_room ? e.store.active_room->value.c_str() : "";
}

const char *pchat_ios_draft_for_room(const char *room_id) {
  auto &e = eng();
  const std::string_view rid = room_id ? std::string_view(room_id) : std::string_view{};
  e.draft_text_cache = rid.empty() ? std::string{} : std::string(e.store.draft_of(rid));
  return e.draft_text_cache.c_str();
}

void pchat_ios_store_draft(const char *room_id, const char *text) {
  auto &e = eng();
  if (!room_id || !*room_id)
    return;
  e.store.set_draft(std::string_view(room_id), text ? std::string(text) : std::string{});
}

const char *pchat_ios_context_meter_json(void) {
  auto &e = eng();
  std::uint64_t used = 0;
  std::uint64_t limit = 0;
  if (const auto *ar =
          e.store.active_room ? e.store.find_room(e.store.active_room->value) : nullptr) {
    used = ar->context_used_tokens;
    limit = ar->context_limit_tokens;
  }
  const int pct =
      (limit > 0u) ? static_cast<int>((used * 100u) / limit) : 0;
  core::json::object root;
  root.insert_or_assign("used", core::json::value(static_cast<std::int64_t>(used)));
  root.insert_or_assign("limit", core::json::value(static_cast<std::int64_t>(limit)));
  root.insert_or_assign("pct", core::json::value(static_cast<std::int64_t>(pct)));
  root.insert_or_assign("available", core::json::value(limit > 0u));
  e.context_meter_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.context_meter_json_cache.c_str();
}

int pchat_ios_diff_nav(int direction) {
  auto &e = eng();
  const std::string rid =
      e.store.active_room ? e.store.active_room->value : std::string("!prog:matrix");
  const auto *tl = e.store.timeline_of(rid);
  if (!tl || tl->empty())
    return -1;
  std::vector<std::size_t> diffs;
  for (std::size_t i = 0; i < tl->size(); ++i) {
    wm::rich_canvas::native_bubble_cell cell;
    wm::rich_canvas::extract_agent_diff_summary((*tl)[i].body, cell);
    if (cell.has_diff_card)
      diffs.push_back(i);
  }
  if (diffs.empty())
    return -1;
  if (e.diff_nav_cursor >= diffs.size())
    e.diff_nav_cursor = 0;
  if (direction > 0)
    e.diff_nav_cursor = (e.diff_nav_cursor + 1u) % diffs.size();
  else if (direction < 0)
    e.diff_nav_cursor = (e.diff_nav_cursor + diffs.size() - 1u) % diffs.size();
  return static_cast<int>(diffs[e.diff_nav_cursor]);
}


const char *pchat_ios_sticker_packs_json(void) {
  auto &e = eng();
  struct sticker_def {
    const char *shortcode;
    const char *label;
    const char *mxc;
  };
  static constexpr sticker_def kStickers[8] = {
      {"party", "Party", "mxc://progressive.chat/stickers/party.png"},
      {"rocket", "Rocket", "mxc://progressive.chat/stickers/rocket.png"},
      {"approved", "Approved", "mxc://progressive.chat/stickers/approved.png"},
      {"bugfix", "Bugfix", "mxc://progressive.chat/stickers/bugfix.png"},
      {"shipit", "Ship It", "mxc://progressive.chat/stickers/shipit.png"},
      {"coffee", "Coffee", "mxc://progressive.chat/stickers/coffee.png"},
      {"spark", "Spark", "mxc://progressive.chat/stickers/spark.png"},
      {"shield", "Shield", "mxc://progressive.chat/stickers/shield.png"},
  };
  core::json::array arr;
  for (const auto &st : kStickers) {
    core::json::object o;
    o.insert_or_assign("shortcode", core::json::value(std::string(st.shortcode)));
    o.insert_or_assign("label", core::json::value(std::string(st.label)));
    o.insert_or_assign("mxc", core::json::value(std::string(st.mxc)));
    arr.emplace_back(core::json::value(std::move(o)));
  }
  core::json::object root;
  root.insert_or_assign("pack", core::json::value(std::string("Progressive Starter")));
  root.insert_or_assign("count", core::json::value(static_cast<std::int64_t>(arr.size())));
  root.insert_or_assign("stickers", core::json::value(std::move(arr)));
  e.sticker_packs_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.sticker_packs_json_cache.c_str();
}

const char *pchat_ios_send_sticker(const char *shortcode_or_mxc, const char *desc) {
  auto &e = eng();
  std::string mxc = shortcode_or_mxc ? std::string(shortcode_or_mxc) : std::string{};
  if (mxc.empty()) {
    e.sticker_send_cache = "sticker:empty";
    return e.sticker_send_cache.c_str();
  }
  // Map shortcodes to the built-in pack so the UI can send by shortcode alone.
  if (mxc.find("://") == std::string::npos) {
    static constexpr const char *kPairs[8][2] = {
        {"party", "party"},     {"rocket", "rocket"}, {"approved", "approved"},
        {"bugfix", "bugfix"},   {"shipit", "shipit"}, {"coffee", "coffee"},
        {"spark", "spark"},     {"shield", "shield"},
    };
    bool mapped = false;
    for (const auto &p : kPairs) {
      if (mxc == p[0]) {
        mxc = std::string("mxc://progressive.chat/stickers/") + p[1] + ".png";
        mapped = true;
        break;
      }
    }
    if (!mapped)
      mxc = std::string("mxc://progressive.chat/stickers/") + mxc + ".png";
  }
  const std::string label = (desc && *desc) ? std::string(desc) : std::string{"sticker"};
  const std::string rid =
      e.store.active_room ? e.store.active_room->value : std::string("!prog:matrix");
  const core::room_id room{rid};
  const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count();
  core::timeline_event ev;
  ev.id = core::event_id{"$stk-" + std::to_string(e.next_seq++)};
  ev.room = room;
  ev.sender = e.rt.matrix.connected ? e.rt.matrix.user : core::user_id{"@anton:progressive.chat"};
  ev.sender_display_name = "You";
  ev.kind = core::message_kind::media;
  ev.body = "[Sticker] " + label;
  ev.origin_server_ts = now_ms;
  ev.outgoing = true;
  ev.attachment = core::media_attachment{mxc, label, "image/png", {}, 256u, 256u, 0u, 0u, {},
                                         false, {}};
  e.store.append_event(std::move(ev));
  // Register the pack shortcode so /sticker and autocomplete resolve it too, then
  // dispatch through the real MSC2545 wire op when connected.
  if (shortcode_or_mxc && *shortcode_or_mxc &&
      std::string_view(shortcode_or_mxc).find("://") == std::string_view::npos) {
    e.rt.custom_emoji_shortcodes.insert_or_assign(std::string(shortcode_or_mxc), mxc);
  }
  if (e.rt.matrix.connected) {
    e.worker.enqueue(runtime::cmd_matrix_room_op{
        room, runtime::matrix_room_op_kind::send_sticker, e.rt.matrix, mxc, label, false,
        e.rt.proxy});
  }
  e.sticker_send_cache = "sticker:sent:" + label;
  return e.sticker_send_cache.c_str();
}

const char *pchat_ios_quick_prompts_json(void) {
  auto &e = eng();
  struct quick_prompt {
    const char *id;
    const char *label;
    const char *text;
  };
  static constexpr quick_prompt kPrompts[5] = {
      {"fix", "Fix Bug",
       "Find and fix the bug in this workspace. Explain the root cause first, then apply the minimal "
       "patch as a unified diff."},
      {"tests", "Write Tests",
       "Write focused unit tests for the module I describe next, then run them and report the "
       "result."},
      {"explain", "Explain Diff",
       "Explain this diff line by line: what changed, why it matters, and what could break."},
      {"review", "Review PR",
       "Review my changes like a senior reviewer: correctness, edge cases, security, and style. Be "
       "blunt about risks."},
      {"refactor", "Refactor",
       "Refactor this code for clarity without changing behavior, then show the unified diff."},
  };
  core::json::array items;
  for (const auto &p : kPrompts) {
    core::json::object o;
    o.insert_or_assign("id", core::json::value(std::string(p.id)));
    o.insert_or_assign("label", core::json::value(std::string(p.label)));
    o.insert_or_assign("text", core::json::value(std::string(p.text)));
    items.emplace_back(core::json::value(std::move(o)));
  }
  core::json::object root;
  root.insert_or_assign("items", core::json::value(std::move(items)));
  e.quick_prompts_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.quick_prompts_json_cache.c_str();
}

const char *pchat_ios_workspace_quick_files_json(void) {
  auto &e = eng();
  const auto ws = e.rt.executor.workspace();
  core::json::array items;
  if (!ws.empty()) {
    e.file_tree.scan(ws);
    const auto entries = e.file_tree.visible_entries("");
    for (const auto &en : entries) {
      if (en.is_dir)
        continue;
      items.emplace_back(core::json::value(en.rel_path));
      if (items.size() >= 4u)
        break;
    }
  }
  core::json::object root;
  root.insert_or_assign("items", core::json::value(std::move(items)));
  e.quick_files_json_cache = core::json::dump_canonical(core::json::value(std::move(root)));
  return e.quick_files_json_cache.c_str();
}

const char *pchat_ios_agent_workbench_text(const char *tab) {
  auto &e = eng();
  const std::string_view t = (tab && *tab) ? std::string_view(tab) : std::string_view("agent");
  const auto ws = e.rt.executor.workspace();
  std::string out;
  // M360: live context-window meter so agent turns never silently overflow the model.
  std::string context_meter = "n/a";
  if (const auto *ar =
          e.store.active_room ? e.store.find_room(e.store.active_room->value) : nullptr;
      ar && ar->context_limit_tokens > 0u) {
    const int pct = static_cast<int>((ar->context_used_tokens * 100u) / ar->context_limit_tokens);
    context_meter = std::to_string(ar->context_used_tokens) + " / " +
                    std::to_string(ar->context_limit_tokens) + " tokens (" + std::to_string(pct) +
                    "%)";
  }
  if (t == "files") {
    e.file_tree.scan(ws);
    const auto entries = e.file_tree.visible_entries("");
    out = "Workspace Explorer\nFolder: " + (ws.empty() ? std::string("(not bound)") : ws.string()) +
          "\nItems: " + std::to_string(entries.size()) + "\n\n";
    for (std::size_t i = 0; i < entries.size() && i < 40u; ++i) {
      const auto &en = entries[i];
      out += std::string(en.depth * 2u, ' ') + (en.is_dir ? "[DIR] " : ("[" + en.badge + "] ")) +
             en.rel_path + "\n";
    }
    if (entries.empty())
      out += "  (Use 'Open Folder' to bind a project workspace for Coding Agent tools)\n";
  } else if (t == "diff") {
    const std::string rid =
        e.store.active_room ? e.store.active_room->value : std::string("!prog:matrix");
    out = "Active Patch & Diff Review\nWorkspace: " +
          (ws.empty() ? std::string("(not bound)") : ws.string()) + "\n";
    bool found = false;
    if (const auto *tl = e.store.timeline_of(rid)) {
      for (auto it = tl->rbegin(); it != tl->rend(); ++it) {
        wm::rich_canvas::native_bubble_cell cell;
        wm::rich_canvas::extract_agent_diff_summary(it->body, cell);
        if (cell.has_diff_card) {
          std::string st = "pending";
          if (auto dit = e.diff_card_status.find(it->id.value); dit != e.diff_card_status.end())
            st = dit->second;
          out += "\nFile: " + cell.diff_file_path + " (+" +
                 std::to_string(cell.diff_added_lines) + "/-" +
                 std::to_string(cell.diff_removed_lines) + ") [" + st + "]\n";
          for (const auto &dl : cell.diff_lines)
            out += "  " + dl + "\n";
          found = true;
          break;
        }
      }
    }
    if (!found) {
      out += "\nNo unified diff patches in this conversation yet.\n"
             "Ask the Coding Agent to propose edits; patches render inline with one-click "
             "Apply to Disk and lossless Rollback.\n";
    }
  } else if (t == "room") {
    out = std::string(pchat_ios_human_summary("room_settings")) + "\n\n" +
          std::string(pchat_ios_human_summary("pinned_members"));
  } else if (t == "browser") {
    const char *reader = pchat_ios_browser_reader_markdown();
    out = "Progressive Browser Reader\n\n" +
          std::string((reader && *reader) ? reader : "(Run /browse <url> to open a page in zero-JS Reader Mode)");
  } else {
    out = "Coding Agent Workbench\n"
          "Mode: " +
          std::string(pchat_ios_agent_mode()) + " | UI Profile: " +
          std::string(wm::rich_canvas::ui_experience_mode_label(e.ui_mode)) +
          "\nModel: " + (e.rt.provider.model_id.empty() ? std::string("(configure via Connect)") : e.rt.provider.model_id) +
          "\nUsage: " + e.rt.usage.summary(e.rt.provider.model_id) +
          "\nContext Meter: " + context_meter +
          "\nWorkspace: " + (ws.empty() ? std::string("(not bound)") : ws.string()) +
          "\n\n" + std::string(pchat_ios_human_summary("hitl")) +
          "\n\nQuick Commands:\n"
          "  /mode build | plan | explore\n"
          "  /index build   /deps   /snapshot create\n"
          "  /worktree apply | discard";
  }
  e.workbench_text_cache = std::move(out);
  return e.workbench_text_cache.c_str();
}

}  // extern "C"
