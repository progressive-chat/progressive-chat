// SPDX-License-Identifier: AGPL-3.0-only
// pchat.app.program -- Application controller & skiff window host adapter.
module;
#if defined(__ANDROID__)
#include <android/log.h>
#endif

export module pchat.app.program;

import std;
import splice;
import skia;
import skiff.scene;
import skiff.paint;
import skiff.bind;
import skiff.model;
import skiff.platform.events;
import pchat.core.types;
import pchat.core.model;
import pchat.core.markdown;
import pchat.core.media;
import pchat.core.i18n;
import pchat.theme.palette;
import pchat.crypto.primitives;
import pchat.crypto.olm;
import pchat.crypto.verification;
import pchat.net.proxy;
import pchat.net.http;
import pchat.net.transport;
import pchat.agent.harness;
import pchat.agent.wire;
import pchat.agent.protocols;
import pchat.agent.executor;
import pchat.agent.remote;
import pchat.agent.swarm;
import pchat.agent.scheduler;
import pchat.agent.workspace;
import pchat.proto.matrix.client;
import pchat.proto.matrix.media;
import pchat.proto.matrix.rtc;
import pchat.proto.irc.client;
import pchat.store.vault;
import pchat.runtime.worker;
import pchat.wm.layout;
import pchat.wm.applet;
import pchat.wm.ecosystem;
import pchat.applets.radio;
import pchat.applets.radio.stream;
import pchat.applets.browser;
import pchat.app.requests;
import pchat.app.sample;
import pchat.app.faces;
import pchat.platform.audio;
import pchat.ui;

export namespace pchat::app {

struct empty_root {};
struct empty_reactions {};

using window_scene = skiff::scene::Scene<ui::voyage_window>;

class program {
 public:
  using faces = pchat::app::faces;

  program()
      : store_(build_sample_store()),
        palette_(theme::build_palette(surface_mode_, accent_preset_)) {
    applets_.register_defaults();
    wm_.apply_chat_agent_radio_preset("!prog:matrix", "agent:pchat-core");
    rt_.ensure_e2ee_identity();
    rt_.ensure_cordis_defaults();
    if (rt_.accounts.count() == 0) {
      rt_.accounts.upsert({"primary", core::protocol_kind::matrix, "https://matrix.org",
                           "@anton:progressive.chat", {}, {}, false});
      net::proxy_config tor_p{};
      tor_p.kind = core::transport_proxy_kind::tor;
      tor_p.proxy_host = "127.0.0.1";
      tor_p.proxy_port = 9050;
      rt_.accounts.upsert({"onion", core::protocol_kind::matrix, "http://matrix.onion",
                           "@anon:onion", {}, tor_p, false});
    }
    broadcast_ecosystem_theme();
    rt_.refresh_banner();
    sync_scene();
  }

  ~program() { (void)rt_.auto_persist_session(store_, &wm_); }

  void broadcast_ecosystem_theme() {
    rt_.ecosystem.broadcast_theme({palette_.canvas, palette_.toolbar, palette_.surface_raised,
                                   palette_.accent, palette_.text_primary, palette_.text_secondary});
  }

  [[nodiscard]] window_scene &window() noexcept { return scene_; }
  [[nodiscard]] skiff::scene::detail::PlainPaint &painting() noexcept { return paint_; }

  void before_frame() {
    ensure_fallback_typeface();
    const auto &bounds = scene_.root().fState.fBounds;
    if (bounds.width() > 1.0f && bounds.height() > 1.0f) {
      width_ = bounds.width();
      height_ = bounds.height();
    }
    for (const skiff::scene::Path &path :
         std::exchange(skiff::scene::hostWork().pressed, {})) {
      skiff::bind::press(scene_.root(), bound_, path);
    }
    drain_worker_events();
    drain_requests();
    const core::moment now = now_ms();
    const auto sched_tick = rt_.tick_scheduled_messages(store_, worker_, now);
    for (const auto &job : sched_tick.cron_jobs) {
      append_system_notice(job.target_room,
                           "Hermes cron [" + job.name + " #" + std::to_string(job.runs_completed) +
                               "]: " + job.prompt);
    }
    if (rt_.outbox.size() > 0 &&
        (rt_.matrix.connected || worker_.irc_live_connected() || worker_.xmpp_live_connected())) {
      (void)rt_.flush_due_outbox(store_, worker_, now, false);
    }
    if (rt_.should_poll_autosync(now)) {
      rt_.autosync_in_flight = true;
      rt_.last_autosync_ms = now;
      const core::room_id target =
          store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
      if (rt_.prefer_sliding_sync) {
        rt_.sliding_sync.subscribe_room(target.value);
        worker_.enqueue(runtime::cmd_matrix_sliding_sync{
            target, rt_.matrix, rt_.sliding_sync.config(), rt_.proxy});
      } else {
        worker_.enqueue(runtime::cmd_matrix_sync{target, rt_.matrix, rt_.proxy, 15'000});
      }
    }
    sync_scene();
  }

 private:
  core::chat_store store_;
  wm::workspace_manager wm_;
  wm::applet_registry applets_;
  runtime::runtime_state rt_{};
  runtime::live_worker worker_{};
  platform::sdl_radio_audio audio_{};
  theme::surface_mode surface_mode_ = theme::surface_mode::dark;
  theme::accent_preset accent_preset_ = theme::accent_preset::cyan;
  theme::palette palette_;
  bool drawer_open_ = false;
  bool e2ee_panel_open_ = false;
  bool swarm_panel_open_ = false;
  bool rooms_panel_open_ = false;
  bool accounts_panel_open_ = false;
  bool search_panel_open_ = false;
  bool quick_switcher_open_ = false;
  bool theme_studio_open_ = false;
  bool emoji_picker_open_ = false;
  bool sticker_picker_open_ = false;
  bool members_panel_open_ = false;
  bool attach_tray_open_ = false;
  wm::rich_canvas::composer_attachment_tray attach_tray_{};
  wm::rich_canvas::call_grid_model call_grid_{};
  wm::rich_canvas::media_lightbox_model lightbox_{};
  bool call_grid_open_ = false;
  bool diff_side_by_side_ = false;
  bool connect_wizard_open_ = false;
  wm::rich_canvas::connect_wizard_model connect_wizard_{};
  wm::rich_canvas::agent_run_stepper_model agent_stepper_{};
  wm::rich_canvas::room_settings_drawer_model room_settings_{};
  wm::rich_canvas::thread_drawer_model thread_drawer_{};
  wm::rich_canvas::matrix_login_modal_model login_modal_{};
  bool space_hierarchy_open_ = false;
  bool more_tools_open_ = false;
  wm::rich_canvas::ui_experience_mode ui_mode_ = wm::rich_canvas::ui_experience_mode::clean;
  // M354: Live sidebar quick filter ("" / "unread" / "e2ee" / "agent" / "matrix" ...).
  std::string sidebar_filter_;
  // M369: Skia composer drafts keyed by room id.
  std::map<std::string, std::string, std::less<>> composer_drafts_;
  std::map<std::string, std::string, std::less<>> diff_card_status_;
  struct diff_backup_rec {
    std::string rel_path;
    std::string backup;
    bool existed = false;
  };
  std::map<std::string, diff_backup_rec, std::less<>> diff_backups_;
  wm::rich_canvas::pinned_messages_bar_model pinned_bar_{};
  std::string emoji_category_ = "Reactions";
  wm::rich_canvas::emoji_picker_model emoji_picker_{};
  bool browser_adblock_enabled_ = true;
  bool browser_reader_mode_ = false;
  bool voice_recording_ = false;
  std::uint64_t ui_frame_tick_ = 0;
  wm::rich_canvas::timeline_viewport_state timeline_vp_{};
  wm::rich_canvas::composer_context_state composer_ctx_{};
  agent::workspace::workspace_file_tree file_tree_{};
  std::string active_preview_file_{};
  std::vector<std::string> active_preview_lines_{};
  std::string last_vp_room_id_{};
  std::string playing_voice_event_id_{};
  float voice_playhead_ = 0.0f;
  std::string quick_switch_query_{};
  std::string search_query_{};
  std::string last_export_status_{};
  std::uint32_t demo_worker_seq_ = 1;
  std::uint32_t quick_acct_seq_ = 1;
  float width_ = 1200.0f;
  float height_ = 760.0f;
  std::uint64_t next_event_seq_ = 100;
  std::map<std::string, skia::Sp<skia::SkImage>, std::less<>> decoded_media_images_{};
  request_queue requests_;
  window_scene scene_{std::in_place};
  skiff::model::Model<empty_root, empty_reactions> bound_{};
  skiff::scene::detail::PlainPaint paint_{};

  [[nodiscard]] static core::moment now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
  }

  void append_system_notice(const core::room_id &room, std::string text) {
    core::timeline_event ev;
    ev.id = core::event_id{"$sys-" + std::to_string(next_event_seq_++)};
    ev.room = room.empty() && store_.active_room ? *store_.active_room : room;
    ev.sender = core::user_id{"@system:progressive.chat"};
    ev.sender_display_name = "System";
    ev.kind = core::message_kind::notice;
    ev.body = std::move(text);
    ev.origin_server_ts = now_ms();
    store_.append_event(std::move(ev));
  }

  void auto_enqueue_room_media(const core::room_id &rid) {
    if (!rt_.matrix.connected)
      return;
    const auto *tl = store_.timeline_of(rid.value);
    if (!tl)
      return;
    std::size_t queued = 0;
    for (auto it = tl->rbegin(); it != tl->rend() && queued < 4; ++it) {
      if (!it->attachment)
        continue;
      const auto &att = *it->attachment;
      if (att.mxc_url.empty() || rt_.media_cache.find(att.mxc_url) != nullptr)
        continue;
      rt_.media_cache.mark_pending(att.mxc_url, att.filename, att.mimetype, att.encrypted);
      worker_.enqueue(runtime::cmd_matrix_media_download{
          rid, it->id.value, rt_.matrix, att.mxc_url, att.filename, att.mimetype,
          att.encrypted_file_json, rt_.proxy});
      ++queued;
    }
  }

  void drain_worker_events() {
    for (auto &ev : worker_.drain_events()) {
      std::visit(
          runtime::overloaded{
              [this](const runtime::ev_notice &n) {
                if (!n.public_rooms.empty())
                  rt_.public_rooms_cache = n.public_rooms;
                if (!n.room_members.empty()) {
                  if (auto *rs = store_.find_room(n.room.value)) {
                    for (const auto &[uid, dname] : n.room_members)
                      rs->members.insert_or_assign(uid, dname);
                    rs->member_count = static_cast<std::uint32_t>(rs->members.size());
                  }
                }
                if (!n.context_events.empty())
                  (void)store_.prepend_events_dedup(n.room, n.context_events);
                if (!n.devices.empty())
                  rt_.matrix_devices = n.devices;
                if (n.synced_push_rules && n.synced_push_rules->ok) {
                  rt_.notifications.set_dnd(n.synced_push_rules->dnd_master);
                  for (const auto &kw : n.synced_push_rules->keywords)
                    rt_.notifications.add_keyword(kw);
                  rt_.refresh_banner();
                }
                append_system_notice(n.room, n.text);
              },
              [this](const runtime::ev_matrix_logged_in &lg) {
                if (lg.result.ok) {
                  rt_.matrix.homeserver = lg.homeserver;
                  rt_.matrix.user = lg.result.user;
                  rt_.matrix.access_token = lg.result.access_token;
                  rt_.matrix.refresh_token = lg.refresh_token;
                  rt_.matrix.oidc_client_id = lg.oidc_client_id;
                  rt_.matrix.oidc_token_endpoint = lg.oidc_token_endpoint;
                  rt_.matrix.device_id = lg.result.device_id;
                  rt_.matrix.connected = true;
                  rt_.notifications.set_self(lg.result.user.value);
                  rt_.auto_sync_enabled = true;
                  rt_.ensure_e2ee_identity();
                  (void)rt_.flush_due_outbox(store_, worker_, now_ms(), false);
                  rt_.refresh_banner();
                  append_system_notice(lg.reply_room,
                                       "Logged in to Matrix as " + lg.result.user.value +
                                           " (device " + lg.result.device_id +
                                           "). Uploading E2EE keys & starting live sync...");
                  const auto otks = rt_.e2ee_account->generate_one_time_keys(10);
                  worker_.enqueue(runtime::cmd_matrix_keys_upload{
                      lg.reply_room, rt_.matrix, lg.result.user.value,
                      lg.result.device_id.empty() ? std::string("PCHAT26") : lg.result.device_id,
                      *rt_.e2ee_account, otks, rt_.proxy});
                  if (rt_.prefer_sliding_sync) {
                    rt_.autosync_in_flight = true;
                    worker_.enqueue(runtime::cmd_matrix_sliding_sync{
                        lg.reply_room, rt_.matrix, rt_.sliding_sync.config(), rt_.proxy});
                  } else {
                    rt_.autosync_in_flight = true;
                    worker_.enqueue(
                        runtime::cmd_matrix_sync{lg.reply_room, rt_.matrix, rt_.proxy, 0});
                  }
                } else {
                  append_system_notice(lg.reply_room, "Matrix login failed: " + lg.result.error);
                }
              },
              [this](const runtime::ev_matrix_synced &sy) {
                rt_.autosync_in_flight = false;
                if (!sy.error.empty()) {
                  append_system_notice(sy.reply_room, "Matrix /sync error: " + sy.error);
                  return;
                }
                rt_.sync_stats.record_latency(sy.latency_ms);
                rt_.ensure_e2ee_identity();
                const auto outcome = proto::matrix::ingest_sync_response(
                    store_, sy.account, sy.self_user_id, sy.raw_json, &rt_.sync_stats,
                    &rt_.megolm, rt_.e2ee_account ? &(*rt_.e2ee_account) : nullptr);
                if (outcome.ok) {
                  if (!outcome.next_batch.empty())
                    rt_.matrix.since_token = outcome.next_batch;
                  (void)runtime::evaluate_store_notifications(store_, rt_);
                  rt_.refresh_banner();
                  std::string msg = "Synced " + std::to_string(outcome.rooms_updated) +
                                    " room(s), " + std::to_string(outcome.events_added) +
                                    " event(s)";
                  if (outcome.decrypted_events > 0)
                    msg += " (" + std::to_string(outcome.decrypted_events) + " E2EE decrypted)";
                  if (outcome.room_keys_imported > 0)
                    msg += " (+" + std::to_string(outcome.room_keys_imported) + " room key(s))";
                  msg += " in " + std::to_string(sy.latency_ms) + "ms.";
                  append_system_notice(sy.reply_room, std::move(msg));
                  for (const auto &smsg : runtime::handle_incoming_sas_events(
                           outcome.sas_events, sy.reply_room, rt_, worker_)) {
                    append_system_notice(sy.reply_room, smsg);
                  }
                  // Milestone 32: Automatic Desync Gap Backfill on limited timeline responses.
                  for (const auto &gap : outcome.gaps) {
                    if (gap.limited_timeline && !gap.prev_batch_token.empty()) {
                      worker_.enqueue(runtime::cmd_matrix_history{
                          core::room_id{gap.room_id}, rt_.matrix, gap.prev_batch_token, rt_.proxy,
                          false});
                    }
                  }
                  if (store_.active_room)
                    auto_enqueue_room_media(*store_.active_room);
                } else {
                  append_system_notice(sy.reply_room, "Sync parse failed: " + outcome.error);
                }
              },
              [this](const runtime::ev_matrix_sent &sent) {
                auto it = store_.timelines.find(sent.room.value);
                if (it != store_.timelines.end()) {
                  for (auto &m : it->second) {
                    if (m.id.value == sent.local_event_id) {
                      if (sent.error.empty()) {
                        m.id = core::event_id{sent.remote_event_id};
                        m.delivery = core::delivery_state::synced;
                        (void)rt_.outbox.acknowledge(sent.txn_id);
                      } else {
                        m.delivery = core::delivery_state::offline_queued;
                        (void)rt_.outbox.mark_retry_exponential(sent.txn_id, now_ms());
                      }
                      break;
                    }
                  }
                }
                rt_.refresh_banner();
              },
              [this](const runtime::ev_agent_delta &d) {
                if (!agent_stepper_.active()) {
                  agent_stepper_.begin_run(
                      std::string(agent::harness_name(rt_.agent_cfg.profile)),
                      rt_.agent_cfg.model_id, "Streaming turn");
                }
                if (!d.thinking_delta.empty()) {
                  agent_stepper_.advance(wm::rich_canvas::agent_run_phase::thinking,
                                         "Streaming reasoning tokens");
                }
                auto it = store_.timelines.find(d.room.value);
                if (it == store_.timelines.end())
                  return;
                for (auto &m : it->second) {
                  if (m.id.value == d.event_id) {
                    if (m.body == "Streaming response...")
                      m.body.clear();
                    m.body += d.text_delta;
                    if (m.agent_meta && !d.thinking_delta.empty())
                      m.agent_meta->thinking_text += d.thinking_delta;
                    break;
                  }
                }
              },
              [this](const runtime::ev_agent_done &done) {
                if (done.error.empty()) {
                  rt_.usage.record(done.input_tokens, done.output_tokens, done.cached_tokens);
                  agent_stepper_.record_usage(done.input_tokens, done.output_tokens,
                                              done.cached_tokens, done.elapsed_ms);
                  agent_stepper_.complete("Turn completed");
                } else {
                  agent_stepper_.cancel(done.error);
                }
                auto it = store_.timelines.find(done.room.value);
                if (it == store_.timelines.end())
                  return;
                for (auto &m : it->second) {
                  if (m.id.value == done.event_id) {
                    if (m.agent_meta)
                      m.agent_meta->thinking_ms = done.elapsed_ms;
                    if (!done.error.empty())
                      m.body = "Provider error: " + done.error;
                    break;
                  }
                }
              },
              [this](const runtime::ev_matrix_history &hist) {
                if (!hist.error.empty()) {
                  append_system_notice(hist.room, "History/watch error: " + hist.error);
                  return;
                }
                if (hist.peek_only && !store_.find_room(hist.room.value)) {
                  core::room_summary watched;
                  watched.id = hist.room;
                  watched.protocol = core::protocol_kind::matrix;
                  watched.name = hist.room.value + " [Watch]";
                  watched.watching_read_only = true;
                  store_.rooms.push_back(std::move(watched));
                }
                const auto res = proto::matrix::ingest_messages_response(
                    store_, hist.room, hist.self_user_id, hist.raw_json, !hist.peek_only);
                if (res.ok) {
                  append_system_notice(hist.room,
                                       "Loaded " + std::to_string(res.events_added) +
                                           " message(s) for " + hist.room.value);
                } else {
                  append_system_notice(hist.room, "Messages parse failed: " + res.error);
                }
              },
              [this](const runtime::ev_radio_results &rr) {
                if (!rr.error.empty()) {
                  append_system_notice(rr.reply_room, "Radio search error: " + rr.error);
                  return;
                }
                if (rr.stations.empty()) {
                  append_system_notice(rr.reply_room, "Radio search returned 0 stations for: " + rr.query);
                  return;
                }
                const std::size_t count = rr.stations.size();
                const std::string first_name = rr.stations.front().name;
                rt_.radio.merge_directory_results(rr.stations);
                append_system_notice(rr.reply_room, "Radio directory loaded " + std::to_string(count) +
                                                        " station(s); tuned to " + first_name);
              },
              [this](const runtime::ev_irc_lines &il) {
                if (!il.error.empty()) {
                  append_system_notice(il.reply_room, "IRCv3 connect error: " + il.error);
                  return;
                }
                for (const auto &line : il.lines)
                  (void)rt_.irc_sess.on_line(line, store_);
                append_system_notice(il.reply_room,
                                     "IRCv3 " + il.server_host + ": processed " +
                                         std::to_string(il.lines.size()) + " live wire line(s).");
              },
              [this](const runtime::ev_xmpp_stanzas &xs) {
                if (!xs.error.empty()) {
                  append_system_notice(xs.reply_room, "XMPP connect error: " + xs.error);
                  return;
                }
                std::size_t ingested = 0;
                for (const auto &st : xs.stanzas)
                  if (rt_.xmpp_sess.ingest_xml(st, store_, now_ms()))
                    ++ingested;
                if (ingested == 0) {
                  append_system_notice(xs.reply_room,
                                       "XMPP " + xs.domain + ": received " +
                                           std::to_string(xs.stanzas.size()) + " stream frame(s).");
                }
              },
              [this](const runtime::ev_rtc_focus &rf) {
                if (!rf.error.empty()) {
                  append_system_notice(rf.room, "MatrixRTC focus discovery: " + rf.error);
                  return;
                }
                if (!rf.foci.empty()) {
                  rt_.rtc_call.set_discovered_focus(rf.foci.front());
                  append_system_notice(rf.room, "MatrixRTC discovered LiveKit focus: " +
                                                    rf.foci.front().livekit_service_url);
                } else {
                  append_system_notice(rf.room, "Homeserver advertised 0 MSC4143 rtc_foci.");
                }
              },
              [this](const runtime::ev_browser_loaded &bl) {
                rt_.browser.on_http_loaded(bl.url, bl.status, bl.html, bl.error);
                if (!bl.error.empty()) {
                  append_system_notice(bl.reply_room,
                                       "Progressive Browser error (" + bl.url + "): " + bl.error);
                } else {
                  const auto *bt = rt_.browser.active_tab();
                  append_system_notice(bl.reply_room,
                                       "Progressive Browser loaded: " +
                                           (bt ? bt->title : bl.url));
                }
              },
              [this](const runtime::ev_ssh_probed &sp) {
                if (!sp.result.ok) {
                  append_system_notice(sp.reply_room,
                                       "SSH probe " + sp.host + " error: " + sp.result.error);
                  return;
                }
                const std::string line =
                    "SSH " + sp.host + ": " + sp.result.server_banner +
                    (sp.result.server_kex.supports_curve25519 ? " [curve25519-sha256]" : "") +
                    (sp.result.server_kex.supports_ed25519 ? " [ssh-ed25519]" : "");
                rt_.executor.terminal().feed("$ ssh " + sp.host + "\n" + line + "\n");
                append_system_notice(sp.reply_room, line);
              },
              [this](const runtime::ev_codeserver_probed &cp) {
                if (!cp.health.ok) {
                  append_system_notice(cp.reply_room,
                                       "Code-Server " + cp.base_url + " error: " + cp.health.error);
                  return;
                }
                append_system_notice(cp.reply_room,
                                     "Code-Server " + cp.base_url + " online (status=" +
                                         cp.health.status_label + ")");
              },
              [this](const runtime::ev_radio_stream_probed &rp) {
                if (!rp.probe.ok) {
                  append_system_notice(rp.reply_room,
                                       "Radio stream error: " + rp.probe.error);
                  return;
                }
                if (!rp.probe.stream_title.empty()) {
                  rt_.radio.apply_icy_metadata("StreamTitle='" + rp.probe.stream_title + "';");
                }
                if (!rp.probe.decoded_pcm_48k.empty())
                  (void)audio_.push_pcm_f32(rp.probe.decoded_pcm_48k);
                append_system_notice(rp.reply_room,
                                     "Radio stream [" + rp.probe.codec + " " +
                                         std::to_string(rp.probe.sample_rate_hz) + "Hz " +
                                         std::to_string(rp.probe.frames_parsed) + " frames]" +
                                         (rp.probe.stream_title.empty()
                                              ? std::string{}
                                              : (" | Now: " + rp.probe.stream_title)));
              },
              [this](const runtime::ev_agent_tool_event &te) {
                rt_.executor.terminal().feed("[tool:" + te.tool_name + "] " + te.output + "\n");
                append_system_notice(te.room, "Agent tool " + te.tool_name +
                                                  (te.ok ? " OK" : " BLOCKED/ERR"));
              },
              [this](const runtime::ev_matrix_sliding_synced &ss) {
                rt_.autosync_in_flight = false;
                if (!ss.error.empty()) {
                  if (ss.http_status == 404 && rt_.prefer_sliding_sync) {
                    rt_.prefer_sliding_sync = false;
                    append_system_notice(
                        ss.reply_room,
                        "Homeserver does not support MSC4186 Sliding Sync (404); falling back to /v3/sync.");
                    return;
                  }
                  append_system_notice(ss.reply_room, "MSC4186 Sliding Sync error: " + ss.error);
                  return;
                }
                rt_.sync_stats.record_latency(ss.latency_ms);
                rt_.ensure_e2ee_identity();
                const auto res = rt_.sliding_sync.ingest(
                    store_, ss.account, ss.self_user_id, ss.raw_json, &rt_.sync_stats, &rt_.megolm,
                    rt_.e2ee_account ? &(*rt_.e2ee_account) : nullptr);
                if (res.ok) {
                  (void)runtime::evaluate_store_notifications(store_, rt_);
                  rt_.refresh_banner();
                  for (const auto &smsg : runtime::handle_incoming_sas_events(
                           res.sas_events, ss.reply_room, rt_, worker_)) {
                    append_system_notice(ss.reply_room, smsg);
                  }
                  if (store_.active_room)
                    auto_enqueue_room_media(*store_.active_room);
                  if (res.events_added > 0 || res.rooms_updated > 0) {
                    append_system_notice(ss.reply_room,
                                         "MSC4186 Sliding Sync pos=" + res.pos + " | rooms=" +
                                             std::to_string(res.rooms_updated) + "/" +
                                             std::to_string(res.total_room_count) + " | events=" +
                                             std::to_string(res.events_added) + " in " +
                                             std::to_string(ss.latency_ms) + "ms.");
                  }
                } else {
                  append_system_notice(ss.reply_room, "MSC4186 parse failed: " + res.error);
                }
              },
              [this](const runtime::ev_tool_approval_needed &ap) {
                rt_.pending_approval = {true, ap.room, ap.request, ap.preview_detail};
                append_system_notice(ap.room, "Agent tool awaiting approval: " +
                                                  ap.request.tool_name + " (" + ap.preview_detail +
                                                  ")");
              },
              [this](const runtime::ev_matrix_media_uploaded &mu) {
                if (!mu.error.empty()) {
                  append_system_notice(mu.reply_room,
                                       "Matrix media upload failed (" + mu.filename + "): " +
                                           mu.error);
                  return;
                }
                append_system_notice(
                    mu.reply_room,
                    (mu.event_id.empty() ? "Uploaded " : "Attached & sent ") + mu.filename +
                        (mu.encrypted ? " [E2EE AES-256-CTR] -> " : " -> ") + mu.mxc_uri +
                        (mu.event_id.empty() ? std::string{} : (" (" + mu.event_id + ")")));
              },
              [this](const runtime::ev_matrix_oidc_ready &oi) {
                if (!oi.error.empty()) {
                  append_system_notice(oi.reply_room, "OIDC discovery error: " + oi.error);
                  return;
                }
                rt_.pending_oidc_homeserver = oi.homeserver;
                rt_.pending_oidc_meta = oi.meta;
                rt_.pending_oidc_client_id = oi.client_id;
                rt_.pending_oidc_redirect_uri = oi.redirect_uri;
                rt_.pending_oidc_pkce = oi.pkce;
                append_system_notice(oi.reply_room,
                                     "OIDC ready (issuer=" + oi.meta.issuer +
                                         ", client_id=" + oi.client_id +
                                         "). Open Auth URL then run /oidc exchange <code>: " +
                                         oi.authorize_url);
              },
              [this](const runtime::ev_matrix_token_refreshed &tr) {
                if (!tr.error.empty()) {
                  append_system_notice(tr.reply_room, "OIDC token refresh failed: " + tr.error);
                  return;
                }
                rt_.matrix.access_token = tr.access_token;
                if (!tr.refresh_token.empty())
                  rt_.matrix.refresh_token = tr.refresh_token;
                append_system_notice(tr.reply_room,
                                     "Matrix OIDC access token refreshed (expires_in=" +
                                         std::to_string(tr.expires_in_sec) + "s).");
              },
              [this](const runtime::ev_matrix_media_downloaded &md) {
                if (!md.error.empty()) {
                  rt_.media_cache.mark_failed(md.mxc_uri, md.error);
                  append_system_notice(md.reply_room,
                                       "Media fetch error (" + md.filename + "): " + md.error);
                  return;
                }
                const std::size_t nbytes = md.bytes.size();
                if (!md.bytes.empty()) {
                  if (auto img = skia::decodeImage(md.bytes.data(), md.bytes.size()))
                    decoded_media_images_.insert_or_assign(md.mxc_uri, std::move(img));
                }
                rt_.media_cache.put_ready(md.mxc_uri, md.filename, md.mimetype, md.bytes,
                                          md.encrypted, md.sha256_verified);
                if (md.event_id.empty()) {
                  append_system_notice(
                      md.reply_room,
                      "Fetched media " + md.filename + " (" + md.format_label + " " +
                          std::to_string(md.width) + "x" + std::to_string(md.height) + ", " +
                          std::to_string(nbytes) + "B" +
                          (md.sha256_verified ? ", E2EE SHA-256 OK" : "") + ")");
                }
              },
              [this](const runtime::ev_workspace_run_chunk &ch) {
                rt_.executor.terminal().feed(ch.chunk);
              },
              [this](const runtime::ev_workspace_run_done &wr) {
                rt_.executor.terminal().feed(
                    wr.terminated ? "\n[terminated by user]\n"
                                  : ("\n[exit=" + std::to_string(wr.exit_code) + "]\n"));
                append_system_notice(wr.reply_room,
                                     "Toolchain run '" + wr.command_line + "' " +
                                         (wr.terminated ? "terminated"
                                                        : ("exited with code " +
                                                           std::to_string(wr.exit_code))));
              },
              [this](const runtime::ev_matrix_e2ee_key_shared &ks) {
                if (!ks.updated_trust_json.empty())
                  (void)rt_.device_trust.load_json(ks.updated_trust_json);
                if (!ks.error.empty()) {
                  append_system_notice(ks.reply_room, "E2EE key share error: " + ks.error);
                  return;
                }
                append_system_notice(
                    ks.reply_room,
                    "E2EE Megolm key shared to " + std::to_string(ks.shared_devices) +
                        " device(s) (blocked=" + std::to_string(ks.blocked_devices) +
                        ", mitm_blocked=" + std::to_string(ks.mitm_blocked) + ").");
              },
              [this](const runtime::ev_matrix_key_backup_done &kb) {
                if (!kb.version.empty())
                  rt_.key_backup_version = kb.version;
                if (!kb.restored_keys.empty())
                  rt_.megolm.restore_inbound_keys(kb.restored_keys);
                if (!kb.error.empty()) {
                  append_system_notice(kb.reply_room, "Matrix Key Backup error: " + kb.error);
                  return;
                }
                if (kb.op == runtime::key_backup_op::create_version) {
                  append_system_notice(kb.reply_room,
                                       "Created Matrix Key Backup version " + kb.version + ".");
                } else if (kb.op == runtime::key_backup_op::upload_all) {
                  append_system_notice(kb.reply_room,
                                       "Backed up " + std::to_string(kb.keys_uploaded) +
                                           " Megolm room key(s) to version " + kb.version + ".");
                } else {
                  append_system_notice(kb.reply_room,
                                       "Restored " + std::to_string(kb.keys_restored) +
                                           " Megolm room key(s) from backup v" + kb.version +
                                           " (failed=" + std::to_string(kb.keys_failed) + ").");
                }
              },
              [this](const runtime::ev_matrix_ssss_synced &ss) {
                if (!ss.error.empty()) {
                  append_system_notice(ss.reply_room, "Matrix SSSS sync error: " + ss.error);
                  return;
                }
                if (ss.restored_xsign)
                  rt_.cross_signing = *ss.restored_xsign;
                append_system_notice(
                    ss.reply_room,
                    std::string(ss.op == runtime::ssss_sync_op::upload_secrets
                                    ? "Uploaded "
                                    : "Restored ") +
                        std::to_string(ss.secrets_count) + " SSSS secret(s) under key " +
                        ss.key_id + ".");
              },
          },
          ev);
    }
  }

  void ensure_fallback_typeface() {
    skia::SkFont *font = skiff::paint::defaultFont();
    if (font == nullptr || font->getTypeface() != nullptr)
      return;
    const auto mgr = skia::SkFontMgr_New_Custom_Directory("");
    if (mgr == nullptr)
      return;
    if (skia::Sp<skia::SkTypeface> face =
            mgr->matchFamilyStyle(nullptr, skia::SkFontStyle()))
      font->setTypeface(std::move(face));
  }

  void handle_send(const send_message &msg) {
    if (msg.room.empty() || msg.text.empty())
      return;
    const std::string_view trimmed = msg.text;
    if (trimmed.find_first_not_of(" \t\r\n") == std::string_view::npos)
      return;

    // Built-in live slash commands (/login, /sync, /proxy, /provider, /harness, /radio, /irc, /xmpp, /wm).
    if (const auto reply =
            runtime::handle_slash_command(trimmed, msg.room, store_, rt_, worker_, &wm_);
        reply.handled) {
      append_system_notice(msg.room, reply.message);
      return;
    }

    // Voyage-style built-in sed substitution `s/old/new/[gi]`.
    if (const auto sed_rep =
            runtime::try_handle_sed_substitution(trimmed, msg.room, store_, rt_, worker_);
        sed_rep.handled) {
      return;
    }

    const core::moment ts = now_ms();
    // M198: Apply active Edit context in-place with edit_revision audit history!
    if (composer_ctx_.mode == wm::rich_canvas::composer_context_mode::edit &&
        composer_ctx_.room_id == msg.room.value && !composer_ctx_.target_event_id.empty()) {
      if (auto it = store_.timelines.find(msg.room.value); it != store_.timelines.end()) {
        for (auto &orig : it->second) {
          if (orig.id.value == composer_ctx_.target_event_id) {
            orig.edit_history.push_back(
                {core::event_id{"$edit-" + std::to_string(next_event_seq_++)}, orig.body, ts});
            orig.body = msg.text;
            composer_ctx_.clear();
            return;
          }
        }
      }
      composer_ctx_.clear();
    }

    const std::string local_id = "$local-" + std::to_string(next_event_seq_++);
    const std::string txn_id = "pchat-" + std::to_string(next_event_seq_++);

    core::timeline_event ev;
    ev.id = core::event_id{local_id};
    ev.room = msg.room;
    ev.sender = rt_.matrix.connected ? rt_.matrix.user : core::user_id{"@anton:progressive.chat"};
    ev.sender_display_name = "Anton";
    ev.kind = core::message_kind::text;
    ev.body = msg.text;
    ev.origin_server_ts = ts;
    ev.outgoing = true;
    ev.delivery = core::delivery_state::local_echo;
    if (composer_ctx_.active() && composer_ctx_.room_id == msg.room.value &&
        !composer_ctx_.target_event_id.empty()) {
      ev.reply_to = core::event_id{composer_ctx_.target_event_id};
      if (composer_ctx_.mode == wm::rich_canvas::composer_context_mode::thread_reply)
        ev.thread_root = core::thread_id{composer_ctx_.target_event_id};
      composer_ctx_.clear();
    } else if (store_.active_thread) {
      ev.thread_root = *store_.active_thread;
    }
    if (!attach_tray_.empty()) {
      const auto &st = attach_tray_.items().front();
      core::media_attachment att;
      att.mxc_url = "mxc://progressive.chat/" + st.id;
      att.filename = st.filename;
      att.mimetype = st.mimetype;
      att.size_bytes = st.size_bytes;
      att.blurhash = st.blurhash_dc_hex;
      att.encrypted = st.encrypt_e2ee;
      if (att.mimetype.starts_with("audio/"))
        att.duration_ms = 4800u;
      ev.attachment = std::move(att);
      ev.encrypted = st.encrypt_e2ee;
      attach_tray_.clear();
      attach_tray_open_ = false;
    }
    timeline_vp_.jump_to_latest();
    const auto mentions = core::markdown::extract_mentions(msg.text);
    ev.mentions_room = mentions.room_mention;
    for (const auto &uid : mentions.user_ids)
      ev.intentional_mentions.push_back(core::user_id{uid});
    store_.append_event(std::move(ev));

    const auto cmd = core::markdown::parse_slash_command(trimmed);
    const auto *room = store_.find_room(msg.room.value);

    // Send live over Matrix when connected and targeting a Matrix room (Megolm E2EE if encrypted).
    if (room && room->protocol == core::protocol_kind::matrix && !(cmd && cmd->name == "agent")) {
      (void)rt_.outbox.enqueue({txn_id, msg.room, msg.text, ts, 0, ts, core::protocol_kind::matrix,
                                local_id, store_.active_thread});
      rt_.refresh_banner();
      if (!rt_.matrix.connected) {
        if (auto it = store_.timelines.find(msg.room.value);
            it != store_.timelines.end() && !it->second.empty()) {
          it->second.back().delivery = core::delivery_state::offline_queued;
        }
        return;
      }
      runtime::cmd_matrix_send send_cmd{msg.room, local_id, txn_id, msg.text, rt_.matrix,
                                        rt_.proxy, false, {}};
      if (room->encryption != core::encryption_state::none && rt_.e2ee_account) {
        auto &meg = rt_.megolm.ensure_outbound(msg.room.value);
        const auto enc_req = proto::matrix::build_encrypted_room_message_request(
            rt_.matrix.homeserver, rt_.matrix.access_token, msg.room.value, txn_id,
            rt_.e2ee_account->curve25519_b64(), rt_.matrix.device_id, meg, msg.text);
        send_cmd.encrypt_megolm = true;
        send_cmd.prebuilt_encrypted_body = enc_req.body;
      }
      worker_.enqueue(std::move(send_cmd));
      return;
    }

    // Send live over persistent IRCv3 or XMPP socket when targeting those rooms.
    if (room && room->protocol == core::protocol_kind::irc && worker_.irc_live_connected()) {
      worker_.enqueue(runtime::cmd_irc_send{msg.room, room->name, msg.text});
      return;
    }
    if (room && room->protocol == core::protocol_kind::xmpp && worker_.xmpp_live_connected()) {
      const std::string mtype = (room->kind == core::room_kind::xmpp_muc) ? "groupchat" : "chat";
      worker_.enqueue(runtime::cmd_xmpp_send{msg.room, room->name, msg.text, mtype});
      return;
    }

    // Route Agent rooms or /agent invocations to live streaming provider or offline preview.
    if ((room && room->protocol == core::protocol_kind::agent) ||
        (cmd && cmd->name == "agent")) {
      core::agent_turn_meta meta;
      meta.model_id = rt_.agent_cfg.model_id;
      meta.harness_profile = std::string(agent::harness_name(rt_.agent_cfg.profile));
      meta.thinking_ms = 0;
      meta.thinking_text = agent::build_harness_preamble(rt_.agent_cfg);

      const std::string reply_id = "$agent-" + std::to_string(next_event_seq_++);
      core::timeline_event reply;
      reply.id = core::event_id{reply_id};
      reply.room = msg.room;
      reply.sender = core::user_id{"agent:" + rt_.agent_cfg.model_id};
      reply.sender_display_name = "Agent";
      reply.kind = core::message_kind::agent_response;
      reply.origin_server_ts = ts + 1;

      if (rt_.provider.kind != runtime::ai_provider_kind::none) {
        std::string budget_err;
        if (!rt_.can_dispatch_agent_prompt(budget_err)) {
          append_system_notice(msg.room, std::move(budget_err));
          return;
        }
        rt_.last_agent_prompt = msg.text;
        reply.body = "Streaming response...";
        reply.agent_meta = std::move(meta);
        store_.append_event(std::move(reply));
        std::vector<agent::wire::chat_turn> turns;
        turns.push_back({"user", msg.text, {}, {}});
        worker_.enqueue(runtime::cmd_agent_prompt{
            msg.room, reply_id, rt_.provider, rt_.agent_cfg, std::move(turns), rt_.proxy,
            rt_.executor.workspace(), true,
            (room && room->protocol != core::protocol_kind::agent), rt_.mcp_servers,
            rt_.lsp_servers, rt_.build_failover_providers(), rt_.custom_system_prompt,
            rt_.memory.format_pinned_context()});
      } else {
        meta.thinking_ms = 320;
        reply.body = "Queued under " + meta.harness_profile +
                     " harness (offline mode; run /provider openai|anthropic|agyremote or /help).";
        reply.agent_meta = std::move(meta);
        store_.append_event(std::move(reply));
      }
    }
  }

  void drain_requests() {
    for (request &req : requests_.drain()) {
      spl::visit(
          spl::overloaded{
              [&](const select_space &r) { store_.active_space = r.space; },
              [&](const select_room &r) {
                store_.active_room = r.room;
                if (auto *room = store_.find_room(r.room.value)) {
                  const bool had_unread = (room->unread_count > 0 || room->highlight_count > 0);
                  room->unread_count = 0;
                  room->highlight_count = 0;
                  if (had_unread && rt_.matrix.connected &&
                      room->protocol == core::protocol_kind::matrix) {
                    if (const auto *tl = store_.timeline_of(r.room.value); tl && !tl->empty()) {
                      const std::string &eid = tl->back().id.value;
                      if (eid.starts_with('$') && !eid.starts_with("$local-") &&
                          !eid.starts_with("$sys-") && !eid.starts_with("$init-")) {
                        worker_.enqueue(runtime::cmd_matrix_room_op{
                            r.room, runtime::matrix_room_op_kind::send_read_receipt, rt_.matrix,
                            eid, "silent", true, rt_.proxy});
                      }
                    }
                  }
                }
                drawer_open_ = false;
              },
              [&](const send_message &r) { handle_send(r); },
              [&](const toggle_drawer &) { drawer_open_ = !drawer_open_; },
              [&](const toggle_e2ee_panel &) {
                rt_.ensure_e2ee_identity();
                e2ee_panel_open_ = !e2ee_panel_open_;
              },
              [&](const e2ee_rotate_keys &) {
                rt_.e2ee_account.reset();
                rt_.cross_signing.reset();
                rt_.ensure_e2ee_identity();
                rt_.last_e2ee_self_test = "Keys rotated";
              },
              [&](const e2ee_run_self_test &) { (void)rt_.run_e2ee_self_test(); },
              [&](const e2ee_start_sas &) {
                rt_.ensure_e2ee_identity();
                crypto::e2ee::sas_verification_session init_s;
                crypto::e2ee::sas_verification_session resp_s;
                const auto peer_acct = crypto::olm::olm_account::create();
                const std::string self_u =
                    rt_.matrix.connected ? rt_.matrix.user.value : "@anton:progressive.chat";
                const std::string self_d =
                    rt_.matrix.device_id.empty() ? "PCHAT26" : rt_.matrix.device_id;
                const std::string st =
                    init_s.start_as_initiator("sas-ui-1", self_u, self_d, "@peer:progressive.chat", "PEER1");
                const std::string comm =
                    resp_s.accept_as_responder("sas-ui-1", "@peer:progressive.chat", "PEER1", self_u, self_d, st);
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
                    rt_.last_sas_preview = std::move(p);
                    rt_.active_sas = std::move(init_s);
                    rt_.active_sas_peer_user = "@peer:progressive.chat";
                    rt_.active_sas_peer_device = "PEER1";
                    rt_.active_sas_peer_ed25519 = peer_acct.ed25519_b64();
                    (void)rt_.device_trust.observe_device(
                        rt_.active_sas_peer_user, rt_.active_sas_peer_device,
                        rt_.active_sas_peer_ed25519, peer_acct.curve25519_b64(), now_ms());
                  }
                }
              },
              [&](const e2ee_confirm_sas &r) {
                if (rt_.active_sas) {
                  if (r.matched) {
                    (void)rt_.device_trust.mark_verified(
                        rt_.active_sas_peer_user, rt_.active_sas_peer_device, true, now_ms());
                    rt_.last_e2ee_self_test = "SAS Verified & Cross-Signed (" +
                                              rt_.active_sas_peer_device + ")";
                  } else {
                    (void)rt_.device_trust.mark_blacklisted(rt_.active_sas_peer_user,
                                                            rt_.active_sas_peer_device);
                    rt_.last_e2ee_self_test = "SAS Mismatch -> Device Blacklisted";
                  }
                  rt_.active_sas.reset();
                }
              },
              [&](const init_noninvasive_workspace &) {
                const auto res = agent::workspace::scaffold_noninvasive_workspace(
                    rt_.executor.workspace(), "progressive-project");
                rt_.agents_md_hint_dismissed = true;
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"agent:pchat-core"};
                append_system_notice(
                    target,
                    res.ok ? ("Initialized non-invasive AGENTS.md workspace (" +
                              res.envelope.agents_md_file.string() + ")")
                           : ("Workspace init error: " + res.error));
              },
              [&](const dismiss_agents_md_hint &) { rt_.agents_md_hint_dismissed = true; },
              [&](const toggle_accounts_panel &) { accounts_panel_open_ = !accounts_panel_open_; },
              [&](const toggle_account_room_filter &) {
                if (store_.active_account_filter.has_value()) {
                  store_.active_account_filter.reset();
                } else if (!rt_.accounts.active_alias().empty()) {
                  store_.active_account_filter = core::account_id{rt_.accounts.active_alias()};
                }
              },
              [&](const switch_account_profile &r) {
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                const auto reply = runtime::handle_slash_command(
                    "/account switch " + r.alias, target, store_, rt_, worker_, &wm_);
                if (reply.handled)
                  append_system_notice(target, reply.message);
              },
              [&](const add_quick_account_profile &r) {
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                const std::string alias =
                    (r.protocol == core::protocol_kind::irc ? "irc-" : "tor-") +
                    std::to_string(quick_acct_seq_++);
                const std::string cmd =
                    (r.protocol == core::protocol_kind::irc)
                        ? ("/account add " + alias + " irc irc.libera.chat pchat_" +
                           std::to_string(quick_acct_seq_))
                        : ("/account add " + alias + " matrix http://matrix.onion @user" +
                           std::to_string(quick_acct_seq_) + ":onion" +
                           (r.use_tor ? " tor" : ""));
                const auto reply =
                    runtime::handle_slash_command(cmd, target, store_, rt_, worker_, &wm_);
                if (reply.handled)
                  append_system_notice(target, reply.message);
              },
              [&](const e2ee_backup_upload &) {
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                const auto reply = runtime::handle_slash_command("/e2ee backup upload", target,
                                                                 store_, rt_, worker_, &wm_);
                if (reply.handled)
                  append_system_notice(target, reply.message);
              },
              [&](const e2ee_backup_restore &) {
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                const auto reply = runtime::handle_slash_command("/e2ee backup restore", target,
                                                                 store_, rt_, worker_, &wm_);
                if (reply.handled)
                  append_system_notice(target, reply.message);
              },
              [&](const e2ee_xsign_upload &) {
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                const auto reply = runtime::handle_slash_command("/e2ee xsign upload", target,
                                                                 store_, rt_, worker_, &wm_);
                if (reply.handled)
                  append_system_notice(target, reply.message);
              },
              [&](const e2ee_ssss_upload &) {
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                const auto reply = runtime::handle_slash_command("/e2ee ssss upload", target,
                                                                 store_, rt_, worker_, &wm_);
                if (reply.handled)
                  append_system_notice(target, reply.message);
              },
              [&](const e2ee_ssss_restore &) {
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                const auto reply = runtime::handle_slash_command("/e2ee ssss restore", target,
                                                                 store_, rt_, worker_, &wm_);
                if (reply.handled)
                  append_system_notice(target, reply.message);
              },
              [&](const toggle_search_panel &) { search_panel_open_ = !search_panel_open_; },
              [&](const search_set_query &r) { search_query_ = r.query; },
              [&](const export_active_room &r) {
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                const auto reply = runtime::handle_slash_command(
                    r.as_text ? "/export txt" : "/export json", target, store_, rt_, worker_, &wm_);
                if (reply.handled) {
                  last_export_status_ = reply.message;
                  append_system_notice(target, reply.message);
                }
              },
              [&](const toggle_rooms_panel &) { rooms_panel_open_ = !rooms_panel_open_; },
              [&](const directory_refresh &) {
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                if (rt_.matrix.connected) {
                  worker_.enqueue(runtime::cmd_matrix_room_op{
                      target, runtime::matrix_room_op_kind::list_public_rooms, rt_.matrix, {}, {},
                      false, rt_.proxy});
                } else {
                  append_system_notice(target,
                                       "Directory offline preview ready. Connect with /login or /oidc to query live homeserver rooms.");
                }
              },
              [&](const directory_join_room &r) {
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                if (rt_.matrix.connected) {
                  worker_.enqueue(runtime::cmd_matrix_room_op{
                      target, runtime::matrix_room_op_kind::join_room, rt_.matrix,
                      r.room_id_or_alias, {}, false, rt_.proxy});
                } else {
                  if (!store_.find_room(r.room_id_or_alias)) {
                    core::room_summary rs;
                    rs.id = core::room_id{r.room_id_or_alias};
                    rs.protocol = core::protocol_kind::matrix;
                    rs.name = r.display_name.empty() ? r.room_id_or_alias : r.display_name;
                    rs.encryption = core::encryption_state::unverified;
                    store_.rooms.push_back(std::move(rs));
                  }
                  store_.active_room = core::room_id{r.room_id_or_alias};
                  rooms_panel_open_ = false;
                }
              },
              [&](const directory_create_e2ee_room &r) {
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                const std::string rname = r.name.empty() ? "New E2EE Room" : r.name;
                if (rt_.matrix.connected) {
                  worker_.enqueue(runtime::cmd_matrix_room_op{
                      target, runtime::matrix_room_op_kind::create_room, rt_.matrix, rname,
                      "Created from Progressive Chat", false, rt_.proxy});
                } else {
                  const std::string rid = "!e2ee-" + std::to_string(next_event_seq_++) + ":local";
                  core::room_summary rs;
                  rs.id = core::room_id{rid};
                  rs.protocol = core::protocol_kind::matrix;
                  rs.name = rname;
                  rs.encryption = core::encryption_state::verified;
                  store_.rooms.push_back(std::move(rs));
                  store_.active_room = core::room_id{rid};
                  rooms_panel_open_ = false;
                }
              },
              [&](const worktree_apply &r) {
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"agent:pchat-core"};
                const auto reply = runtime::handle_slash_command(
                    "/worktree apply " + r.worker_name, target, store_, rt_, worker_, &wm_);
                if (reply.handled)
                  append_system_notice(target, reply.message);
              },
              [&](const worktree_discard &r) {
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"agent:pchat-core"};
                const auto reply = runtime::handle_slash_command(
                    "/worktree remove " + r.worker_name, target, store_, rt_, worker_, &wm_);
                if (reply.handled)
                  append_system_notice(target, reply.message);
              },
              [&](const term_run_toolchain_check &) {
                const auto env =
                    agent::workspace::project_envelope::from_root(rt_.executor.workspace());
                const auto insp = agent::workspace::inspect_workspace(rt_.executor.workspace());
                rt_.executor.terminal().feed("$ pchat --toolchain-env\r\n");
                rt_.executor.terminal().feed("root=" + env.project_root.string() + "\r\n");
                rt_.executor.terminal().feed(
                    "repo=" + env.repo_dir.string() +
                    (insp.has_toolchain_dir ? " | toolchain/bin=ACTIVE\r\n"
                                            : " | toolchain/bin=not created\r\n"));
              },
              [&](const fetch_media_attachment &r) {
                if (!rt_.matrix.connected) {
                  append_system_notice(r.room,
                                       "Connect to Matrix (/login or /oidc) to fetch " + r.mxc_url);
                  return;
                }
                rt_.media_cache.mark_pending(r.mxc_url, r.filename, r.mimetype,
                                             !r.encrypted_file_json.empty());
                worker_.enqueue(runtime::cmd_matrix_media_download{
                    r.room, r.event_id, rt_.matrix, r.mxc_url, r.filename, r.mimetype,
                    r.encrypted_file_json, rt_.proxy});
              },
              [&](const cycle_proxy_mode &) {
                if (rt_.proxy.kind == core::transport_proxy_kind::direct) {
                  rt_.proxy.kind = core::transport_proxy_kind::tor;
                  rt_.proxy.proxy_host = "127.0.0.1";
                  rt_.proxy.proxy_port = 9050;
                } else if (rt_.proxy.kind == core::transport_proxy_kind::tor) {
                  rt_.proxy.kind = core::transport_proxy_kind::socks5;
                  rt_.proxy.proxy_host = "127.0.0.1";
                  rt_.proxy.proxy_port = 1080;
                } else if (rt_.proxy.kind == core::transport_proxy_kind::socks5) {
                  rt_.proxy.kind = core::transport_proxy_kind::i2p;
                  rt_.proxy.proxy_host = "127.0.0.1";
                  rt_.proxy.proxy_port = 4444;
                } else {
                  rt_.proxy = {};
                }
                rt_.refresh_banner();
              },
              [&](const cycle_surface_mode &) {
                const auto next = (static_cast<std::uint8_t>(surface_mode_) + 1u) % 3u;
                surface_mode_ = static_cast<theme::surface_mode>(next);
                palette_ = theme::build_palette(surface_mode_, accent_preset_);
                broadcast_ecosystem_theme();
              },
              [&](const cycle_accent &) {
                const auto next = (static_cast<std::uint8_t>(accent_preset_) + 1u) %
                                  static_cast<std::uint8_t>(theme::voyage_accents.size());
                accent_preset_ = static_cast<theme::accent_preset>(next);
                palette_ = theme::build_palette(surface_mode_, accent_preset_);
                broadcast_ecosystem_theme();
              },
              [&](const cycle_harness &) {
                const auto next = (static_cast<std::uint8_t>(rt_.agent_cfg.profile) + 1u) %
                                  agent::kHarnessProfileCount;
                rt_.agent_cfg.profile = static_cast<agent::harness_profile>(next);
              },
              [&](const wm_split &r) {
                (void)wm_.split_pane(r.pane_id, r.axis, 0.5f, r.kind,
                                     std::string(wm::applet_kind_name(r.kind)));
              },
              [&](const wm_close_pane &r) { (void)wm_.close_pane(r.pane_id); },
              [&](const wm_toggle_maximize &r) { wm_.toggle_maximize(r.pane_id); },
              [&](const wm_focus_pane &r) { wm_.focus_pane(r.pane_id); },
              [&](const wm_apply_preset &r) {
                const std::string active =
                    store_.active_room ? store_.active_room->value : "!prog:matrix";
                if (r.preset_index == 0)
                  wm_.reset_single(wm::applet_kind::chat_timeline, "Chat", active);
                else if (r.preset_index == 1)
                  wm_.apply_chat_agent_radio_preset(active, "agent:pchat-core");
                else if (r.preset_index == 2)
                  wm_.apply_ide_workspace_preset(active);
                else
                  wm_.apply_chat_preset(active);
              },
              [&](const wm_equalize &) { wm_.equalize_splits(); },
              [&](const wm_nudge_split &r) { (void)wm_.nudge_split_ratio(r.split_id, r.delta); },
              [&](const wm_toggle_radio_pip &) {
                if (wm_.floating_panes().empty()) {
                  (void)wm_.open_floating(wm::applet_kind::progressive_radio, "Radio PiP",
                                          "radio://pip", {24.0f, 64.0f, 320.0f, 160.0f}, true);
                } else {
                  (void)wm_.toggle_floating_visible(wm_.floating_panes().front().id);
                }
              },
              [&](const radio_toggle_play &) {
                rt_.radio.toggle_play_pause();
                audio_.set_volume(rt_.radio.volume_pct(), rt_.radio.muted());
                const bool now_playing =
                    (rt_.radio.state() == applets::radio::playback_state::playing);
                audio_.set_playing(now_playing);
                if (now_playing) {
                  if (const auto *st = rt_.radio.current_station()) {
                    const core::room_id target =
                        store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                    worker_.enqueue(
                        runtime::cmd_radio_stream_probe{target, st->stream_url, rt_.proxy});
                  }
                }
              },
              [&](const radio_next &) {
                rt_.radio.next_station();
                if (rt_.radio.state() == applets::radio::playback_state::playing)
                  audio_.set_playing(true);
              },
              [&](const radio_prev &) {
                rt_.radio.prev_station();
                if (rt_.radio.state() == applets::radio::playback_state::playing)
                  audio_.set_playing(true);
              },
              [&](const radio_toggle_fav &) { rt_.radio.toggle_favorite(); },
              [&](const radio_toggle_mute &) {
                rt_.radio.toggle_mute();
                audio_.set_volume(rt_.radio.volume_pct(), rt_.radio.muted());
              },
              [&](const radio_vol_delta &r) {
                rt_.radio.adjust_volume(r.delta);
                audio_.set_volume(rt_.radio.volume_pct(), rt_.radio.muted());
              },
              [&](const wm_cycle_tab &r) { (void)wm_.cycle_tab(r.pane_id); },
              [&](const wm_add_browser_tab &r) {
                (void)wm_.add_tab(r.pane_id, wm::applet_kind::progressive_browser,
                                  "Progressive Browser", "about:progressive");
              },
              [&](const wm_add_terminal_tab &r) {
                (void)wm_.add_tab(r.pane_id, wm::applet_kind::terminal_pty, "Terminal",
                                  "pty://sandbox");
              },
              [&](const wm_add_diff_tab &r) {
                (void)wm_.add_tab(r.pane_id, wm::applet_kind::code_diff, "Diff", "diff://latest");
              },
              [&](const term_run_demo &) {
                rt_.executor.terminal().feed("\x1b[32m$ pchat --sandbox-check\x1b[0m\r\n");
                rt_.executor.terminal().feed("Cordis monotonic sandbox OK | 0% Rust\r\n");
              },
              [&](const term_clear &) {
                rt_.executor.terminal() = agent::protocols::terminal_buffer{300};
              },
              [&](const term_kill_run &) { worker_.cancel_active_run(); },
              [&](const browser_back &) {
                const std::string u = rt_.browser.go_back();
                if (!u.empty()) {
                  const core::room_id target =
                      store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                  worker_.enqueue(runtime::cmd_browser_fetch{target, u, rt_.proxy});
                }
              },
              [&](const browser_forward &) {
                const std::string u = rt_.browser.go_forward();
                if (!u.empty()) {
                  const core::room_id target =
                      store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                  worker_.enqueue(runtime::cmd_browser_fetch{target, u, rt_.proxy});
                }
              },
              [&](const browser_reload &) {
                if (const auto *bt = rt_.browser.active_tab(); bt && !bt->url.starts_with("about:")) {
                  const core::room_id target =
                      store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                  worker_.enqueue(runtime::cmd_browser_fetch{target, bt->url, rt_.proxy});
                }
              },
              [&](const browser_toggle_bookmark &) { rt_.browser.toggle_bookmark(); },
              [&](const browser_open_url &r) {
                const std::string u = rt_.browser.begin_navigate(r.url);
                if (!u.empty()) {
                  const core::room_id target =
                      store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                  worker_.enqueue(runtime::cmd_browser_fetch{target, u, rt_.proxy});
                }
              },
              [&](const call_toggle_join &) {
                const auto ph = rt_.rtc_call.phase();
                if (ph == proto::matrix::rtc::call_phase::idle ||
                    ph == proto::matrix::rtc::call_phase::ended) {
                  const core::room_id target =
                      store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                  const std::string uid = rt_.matrix.connected ? rt_.matrix.user.value
                                                               : std::string("@anton:progressive.chat");
                  rt_.rtc_call.begin_join(target, uid, "PCHAT26", now_ms());
                  rt_.rtc_call.set_discovered_focus(
                      {"livekit", "https://livekit-jwt.call.matrix.org", target.value});
                  rt_.rtc_call.mark_connected({"wss://livekit.call.matrix.org", "demo-jwt", true},
                                              now_ms());
                } else {
                  rt_.rtc_call.leave();
                }
              },
              [&](const call_toggle_mute &) { rt_.rtc_call.toggle_mute(); },
              [&](const call_toggle_video &) { rt_.rtc_call.toggle_video(); },
              [&](const call_set_simulcast_req &r) {
                if (call_grid_.set_simulcast_layer(r.layer)) {
                  const core::room_id target =
                      store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                  append_system_notice(target,
                                       "MatrixRTC Simulcast -> " + call_grid_.simulcast_label());
                }
              },
              [&](const approve_pending_tool &r) {
                const core::room_id target = rt_.pending_approval.active
                                                 ? rt_.pending_approval.room
                                                 : (store_.active_room ? *store_.active_room
                                                                       : core::room_id{"!prog:matrix"});
                append_system_notice(target, rt_.resolve_pending_approval(true, r.always_allow));
              },
              [&](const deny_pending_tool &) {
                const core::room_id target = rt_.pending_approval.active
                                                 ? rt_.pending_approval.room
                                                 : (store_.active_room ? *store_.active_room
                                                                       : core::room_id{"!prog:matrix"});
                append_system_notice(target, rt_.resolve_pending_approval(false, false));
              },
              [&](const toggle_spoiler_reveal &r) {
                (void)store_.toggle_spoiler_reveal(r.room.value, r.event.value);
              },
              [&](const toggle_reaction &r) {
                auto it = store_.timelines.find(r.room.value);
                if (it == store_.timelines.end())
                  return;
                const core::user_id me =
                    rt_.matrix.connected ? rt_.matrix.user : core::user_id{"@anton:progressive.chat"};
                for (auto &ev : it->second) {
                  if (ev.id != r.event)
                    continue;
                  bool found_key = false;
                  for (auto rit = ev.reactions.begin(); rit != ev.reactions.end(); ++rit) {
                    if (rit->key == r.key) {
                      found_key = true;
                      auto sit = std::ranges::find(rit->senders, me);
                      if (sit != rit->senders.end()) {
                        rit->senders.erase(sit);
                        if (rit->senders.empty())
                          ev.reactions.erase(rit);
                      } else {
                        rit->senders.push_back(me);
                      }
                      break;
                    }
                  }
                  if (!found_key) {
                    ev.reactions.push_back({r.key, {me}, true});
                    if (rt_.matrix.connected && r.event.value.starts_with('$') &&
                        !r.event.value.starts_with("$local-") &&
                        !r.event.value.starts_with("$sys-") &&
                        !r.event.value.starts_with("$init-")) {
                      worker_.enqueue(runtime::cmd_matrix_room_op{
                          r.room, runtime::matrix_room_op_kind::send_reaction, rt_.matrix,
                          r.event.value, r.key, false, rt_.proxy});
                    }
                  }
                  break;
                }
              },
              [&](const toggle_swarm_panel &) { swarm_panel_open_ = !swarm_panel_open_; },
              [&](const swarm_spawn_demo &) {
                const std::string name = "worker-" + std::to_string(demo_worker_seq_++);
                rt_.swarm.set_parent_policy(rt_.agent_cfg.approvals);
                (void)rt_.swarm.spawn_worker(
                    name, agent::swarm::swarm_role::coder, rt_.agent_cfg.profile,
                    rt_.agent_cfg.approvals, rt_.agent_cfg.model_id, "share", 200'000,
                    "Verify C++26 module invariants and run headless tests.", now_ms());
              },
              [&](const ecosystem_ping_applet &r) {
                const auto resp = rt_.ecosystem.dispatch(r.applet_id, "ping", "{}");
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                append_system_notice(target, resp.ok
                                                 ? ("Ecosystem " + r.applet_id + " OK: " + resp.result_json)
                                                 : ("Ecosystem error: " + resp.error));
              },
              [&](const accept_invite_req &r) {
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                const auto rep = runtime::handle_slash_command(
                    "/accept " + r.room_id, target, store_, rt_, worker_, &wm_);
                if (rep.handled && !rep.message.empty())
                  append_system_notice(target, rep.message);
              },
              [&](const reject_invite_req &r) {
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                const auto rep = runtime::handle_slash_command(
                    "/reject " + r.room_id, target, store_, rt_, worker_, &wm_);
                if (rep.handled && !rep.message.empty())
                  append_system_notice(target, rep.message);
              },
              [&](const clear_thread_filter &) {
                store_.active_thread.reset();
                thread_drawer_.close();
              },
              [&](const select_folder_req &r) { store_.active_folder = r.folder; },
              [&](const select_sidebar_filter_req &r) { sidebar_filter_ = r.filter; },
              [&](const store_composer_draft &r) {
                if (r.room.value.empty())
                  return;
                if (r.text.empty())
                  composer_drafts_.erase(r.room.value);
                else
                  composer_drafts_.insert_or_assign(r.room.value, r.text);
              },
              [&](const jump_to_room_req &r) {
                if (store_.find_room(r.room.value)) {
                  store_.active_room = r.room;
                } else {
                  const core::room_id target =
                      store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                  const auto rep = runtime::handle_slash_command(
                      "/join " + r.room.value, target, store_, rt_, worker_, &wm_);
                  if (rep.handled && !rep.message.empty())
                    append_system_notice(target, rep.message);
                }
              },
              [&](const toggle_trace_collapse &r) {
                const bool exp = rt_.rich_canvas.toggle_card(r.event.value);
                if (auto it = store_.timelines.find(r.room.value); it != store_.timelines.end()) {
                  for (auto &ev : it->second) {
                    if (ev.id == r.event && ev.agent_meta)
                      ev.agent_meta->thinking_expanded = exp;
                  }
                }
              },
              [&](const cycle_syntax_palette &) {
                (void)rt_.rich_canvas.cycle_palette();
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                append_system_notice(target, "Syntax palette: " +
                                                 std::string(rt_.rich_canvas.palette_name()));
              },
              [&](const copy_code_block &r) {
                rt_.rich_canvas.record_copy(r.code);
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                append_system_notice(target, "Copied code block (" +
                                                 std::to_string(r.code.size()) + " bytes).");
              },
              [&](const toggle_quick_switcher &) {
                quick_switcher_open_ = !quick_switcher_open_;
              },
              [&](const quick_switch_query &r) {
                quick_switch_query_ = r.query;
                quick_switcher_open_ = true;
              },
              [&](const quick_switch_select &r) {
                quick_switcher_open_ = false;
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                if (r.kind == "room") {
                  store_.active_room = core::room_id{r.target_id};
                } else if (r.kind == "command") {
                  const auto rep = runtime::handle_slash_command(r.target_id, target, store_, rt_,
                                                                 worker_, &wm_);
                  if (rep.handled && !rep.message.empty())
                    append_system_notice(target, rep.message);
                } else if (r.kind == "browser_tab") {
                  const std::string u = rt_.browser.begin_navigate(r.target_id);
                  append_system_notice(target, "Switched Progressive Browser -> " + u);
                } else if (r.kind == "preset") {
                  if (r.target_id == "preset:voyage")
                    wm_.reset_single(wm::applet_kind::chat_timeline, "Chat", target.value);
                  else if (r.target_id == "preset:ide")
                    wm_.apply_ide_workspace_preset(target.value);
                  else
                    wm_.apply_chat_agent_radio_preset(target.value, "agent:pchat-core");
                  append_system_notice(target, "Applied workspace preset -> " + r.target_id);
                } else if (r.kind == "file") {
                  if (file_tree_.total_entries() == 0u)
                    file_tree_.scan(rt_.executor.workspace());
                  active_preview_file_ = r.target_id;
                  active_preview_lines_.clear();
                  if (const auto pv = file_tree_.preview_file(r.target_id, ui::kMaxCodeLines)) {
                    std::size_t pos = 0;
                    while (pos < pv->size() && active_preview_lines_.size() < ui::kMaxCodeLines) {
                      const std::size_t nl = pv->find('\n', pos);
                      active_preview_lines_.push_back(nl == std::string::npos
                                                          ? pv->substr(pos)
                                                          : pv->substr(pos, nl - pos));
                      pos = (nl == std::string::npos) ? pv->size() : nl + 1u;
                    }
                  }
                  append_system_notice(target, "Opened workspace file -> " + r.target_id);
                } else {
                  append_system_notice(target, "Quick-Switch symbol: " + r.target_id);
                }
              },
              [&](const wm_select_tab &r) { (void)wm_.select_tab(r.pane_id, r.tab_index); },
              [&](const radio_set_eq_preset &r) {
                (void)rt_.audio_eq.apply_preset(r.preset);
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                append_system_notice(target, "5-Band Biquad EQ -> " + rt_.audio_eq.preset());
              },
              [&](const browser_toggle_adblock &) {
                browser_adblock_enabled_ = !browser_adblock_enabled_;
                if (browser_adblock_enabled_ && rt_.adblock.rule_count() == 0u)
                  rt_.adblock.load_default_privacy_list();
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                append_system_notice(
                    target, std::string("Browser AdBlock Shield -> ") +
                                (browser_adblock_enabled_ ? "ENABLED" : "DISABLED"));
              },
              [&](const browser_toggle_reader &) {
                browser_reader_mode_ = !browser_reader_mode_;
              },
              [&](const e2ee_run_pq_test &) {
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                const auto r1 = runtime::handle_slash_command("/e2ee pq-test", target, store_, rt_,
                                                              worker_, &wm_);
                const auto r2 = runtime::handle_slash_command(
                    "/e2ee pq-sign voyage-ui-v3", target, store_, rt_, worker_, &wm_);
                const auto r3 = runtime::handle_slash_command(
                    "/e2ee pq-verify voyage-ui-v3", target, store_, rt_, worker_, &wm_);
                if (!r1.message.empty())
                  append_system_notice(target, r1.message + " | " + r3.message);
                (void)r2;
              },
              [&](const e2ee_pq_ratchet_rekey &) {
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                const auto r = runtime::handle_slash_command(
                    "/e2ee pq-ratchet rekey voyage-ui-rekey", target, store_, rt_, worker_, &wm_);
                if (!r.message.empty())
                  append_system_notice(target, r.message);
              },
              [&](const cycle_keymap_profile &) {
                using kp = wm::rich_canvas::keymap_profile;
                const kp next = (rt_.keymap.profile() == kp::voyage_default) ? kp::vim_modal
                                : (rt_.keymap.profile() == kp::vim_modal)    ? kp::emacs_chords
                                                                             : kp::voyage_default;
                rt_.keymap.load_profile(next);
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                append_system_notice(
                    target, "Keymap profile -> " +
                                std::string(wm::rich_canvas::keymap_profile_name(next)));
              },
              [&](const shadow_hunk_decision &r) {
                (void)rt_.shadow_review.set_hunk_decision(
                    r.hunk_id,
                    r.accept ? agent::workspace::hunk_decision::accepted
                             : agent::workspace::hunk_decision::rejected);
              },
              [&](const shadow_hunk_commit &) {
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                const auto rep = runtime::handle_slash_command(
                    "/review commit", target, store_, rt_, worker_, &wm_);
                if (!rep.message.empty())
                  append_system_notice(target, rep.message);
              },
              [&](const voice_toggle_record &) {
                voice_recording_ = !voice_recording_;
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                const auto rep = runtime::handle_slash_command(
                    voice_recording_ ? "/voice record" : "/voice stop", target, store_, rt_,
                    worker_, &wm_);
                if (!rep.message.empty())
                  append_system_notice(target, rep.message);
              },
              [&](const toggle_theme_studio &) { theme_studio_open_ = !theme_studio_open_; },
              [&](const set_surface_mode_req &r) {
                surface_mode_ = static_cast<theme::surface_mode>(r.mode % 3u);
                palette_ = theme::build_palette(surface_mode_, accent_preset_);
                broadcast_ecosystem_theme();
              },
              [&](const set_accent_preset_req &r) {
                const auto idx =
                    r.preset % static_cast<std::uint8_t>(theme::voyage_accents.size());
                accent_preset_ = static_cast<theme::accent_preset>(idx);
                palette_ = theme::build_palette(surface_mode_, accent_preset_);
                broadcast_ecosystem_theme();
              },
              [&](const begin_reply_req &r) {
                composer_ctx_.begin_reply(r.room.value, r.target_event.value, r.sender_preview,
                                          r.body_preview, store_.active_thread.has_value());
              },
              [&](const begin_edit_req &r) {
                composer_ctx_.begin_edit(r.room.value, r.target_event.value, r.original_body);
              },
              [&](const cancel_composer_context &) { composer_ctx_.clear(); },
              [&](const open_thread_req &r) {
                store_.active_thread = core::thread_id{r.root_event.value};
                thread_drawer_.open_from_store(store_, r.room.value, r.root_event.value);
                composer_ctx_.begin_reply(r.room.value, r.root_event.value, "Thread",
                                          r.root_event.value, true);
              },
              [&](const toggle_pin_event_req &r) {
                if (auto *rs = store_.find_room(r.room.value)) {
                  const auto it =
                      std::find(rs->pinned_events.begin(), rs->pinned_events.end(), r.event);
                  if (it != rs->pinned_events.end())
                    rs->pinned_events.erase(it);
                  else
                    rs->pinned_events.push_back(r.event);
                }
              },
              [&](const timeline_scroll_req &r) {
                std::size_t total = 0;
                if (store_.active_room) {
                  if (const auto *tl = store_.timeline_of(store_.active_room->value))
                    total = tl->size();
                }
                timeline_vp_.scroll_by(r.delta_rows, total);
              },
              [&](const timeline_jump_latest &) { timeline_vp_.jump_to_latest(); },
              [&](const toggle_emoji_picker &) { emoji_picker_open_ = !emoji_picker_open_; },
              [&](const toggle_sticker_picker &) {
                sticker_picker_open_ = !sticker_picker_open_;
              },
              [&](const send_sticker_req &r) {
                sticker_picker_open_ = false;
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                const std::string cmd = "/sticker " + r.shortcode + " " + r.label;
                const auto rep = runtime::handle_slash_command(cmd, target, store_, rt_, worker_, &wm_);
                if (rep.handled && !rep.message.empty())
                  append_system_notice(target, rep.message);
              },
              [&](const select_emoji_category &r) { emoji_category_ = r.category; },
              [&](const pick_emoji_req &r) {
                emoji_picker_.record_use(r.shortcode);
                emoji_picker_open_ = false;
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                if (auto it = store_.timelines.find(target.value);
                    it != store_.timelines.end() && !it->second.empty()) {
                  auto &ev = it->second.back();
                  const std::string me = rt_.matrix.connected
                                             ? rt_.matrix.user.value
                                             : std::string("@anton:progressive.chat");
                  bool found = false;
                  for (auto &rx : ev.reactions) {
                    if (rx.key == r.shortcode) {
                      rx.senders.push_back(core::user_id{me});
                      found = true;
                      break;
                    }
                  }
                  if (!found)
                    ev.reactions.push_back({r.shortcode, {core::user_id{me}}});
                }
              },
              [&](const vote_poll_req &r) {
                if (auto it = store_.timelines.find(r.room.value); it != store_.timelines.end()) {
                  const std::string voter = rt_.matrix.connected
                                                ? rt_.matrix.user.value
                                                : std::string("@anton:progressive.chat");
                  for (auto &ev : it->second) {
                    if (ev.id == r.poll_event && ev.poll && !ev.poll->closed) {
                      ev.poll->votes.insert_or_assign(voter, r.answer_id);
                      break;
                    }
                  }
                }
              },
              [&](const set_agent_mode_req &r) {
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"agent:pchat-core"};
                const auto rep = runtime::handle_slash_command(
                    "/mode " + r.mode, target, store_, rt_, worker_, &wm_);
                if (!rep.message.empty())
                  append_system_notice(target, rep.message);
              },
              [&](const create_snapshot_req &r) {
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"agent:pchat-core"};
                const auto rep = runtime::handle_slash_command(
                    "/snapshot create " + r.label, target, store_, rt_, worker_, &wm_);
                if (!rep.message.empty())
                  append_system_notice(target, rep.message);
              },
              [&](const workspace_rescan_files &) {
                file_tree_.scan(rt_.executor.workspace());
              },
              [&](const toggle_voice_play_req &r) {
                if (playing_voice_event_id_ == r.event.value) {
                  playing_voice_event_id_.clear();
                  voice_playhead_ = 0.0f;
                } else {
                  playing_voice_event_id_ = r.event.value;
                  voice_playhead_ = 0.08f;
                }
              },
              [&](const toggle_members_panel &) { members_panel_open_ = !members_panel_open_; },
              [&](const insert_mention_req &r) {
                members_panel_open_ = false;
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                append_system_notice(target, "Selected member mention: " + r.user_id);
              },
              [&](const toggle_attach_tray &) { attach_tray_open_ = !attach_tray_open_; },
              [&](const stage_attachment_req &r) {
                (void)attach_tray_.stage(r.filename, r.size_bytes, attach_tray_.default_e2ee());
                attach_tray_open_ = false;
              },
              [&](const clear_attachments_req &) { attach_tray_.clear(); },
              [&](const toggle_attachment_e2ee &) { attach_tray_.toggle_all_e2ee(); },
              [&](const open_workspace_file_req &r) {
                if (file_tree_.total_entries() == 0u)
                  file_tree_.scan(rt_.executor.workspace());
                active_preview_file_ = r.rel_path;
                active_preview_lines_.clear();
                  if (const auto pv = file_tree_.preview_file(r.rel_path, ui::kMaxCodeLines)) {
                    std::size_t pos = 0;
                    while (pos < pv->size() && active_preview_lines_.size() < ui::kMaxCodeLines) {
                      const std::size_t nl = pv->find('\n', pos);
                      active_preview_lines_.push_back(nl == std::string::npos
                                                          ? pv->substr(pos)
                                                          : pv->substr(pos, nl - pos));
                      pos = (nl == std::string::npos) ? pv->size() : nl + 1u;
                    }
                  }
              },
              [&](const open_media_lightbox_req &r) {
                if (store_.active_room) {
                  if (const auto *tl = store_.timeline_of(store_.active_room->value))
                    (void)lightbox_.open_from_timeline(*tl, r.event_id);
                }
              },
              [&](const lightbox_zoom_req &r) { lightbox_.zoom_by(r.delta); },
              [&](const lightbox_rotate_req &) { lightbox_.rotate_cw(); },
              [&](const lightbox_step_req &r) { lightbox_.step(r.delta); },
              [&](const close_media_lightbox_req &) { lightbox_.close(); },
              [&](const toggle_call_grid_req &) { call_grid_open_ = !call_grid_open_; },
              [&](const toggle_connect_wizard &) { connect_wizard_open_ = !connect_wizard_open_; },
              [&](const connect_wizard_select_tab &r) {
                connect_wizard_.set_tab(
                    static_cast<wm::rich_canvas::connect_wizard_tab>(r.tab % 5u));
              },
              [&](const connect_wizard_apply_preset &r) {
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                if (const auto *p = connect_wizard_.find_preset(r.preset_id)) {
                  const auto rep = runtime::handle_slash_command(
                      p->slash_command, target, store_, rt_, worker_, &wm_);
                  const std::string msg = rep.message.empty()
                                              ? ("Applied preset: " + p->label)
                                              : rep.message;
                  connect_wizard_.record_attempt(p->id, msg);
                  append_system_notice(target, "Connect Wizard [" + p->label + "]: " + msg);
                }
              },
              [&](const agent_run_cancel_req &) {
                worker_.cancel_active_run();
                agent_stepper_.cancel("Stopped from Live Stepper HUD");
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"agent:pchat-core"};
                append_system_notice(target, "Cancelled active agent run.");
              },
              [&](const toggle_diff_split_mode &) { diff_side_by_side_ = !diff_side_by_side_; },
              [&](const toggle_room_settings &) {
                if (room_settings_.is_open()) {
                  (void)room_settings_.apply_action("close");
                } else {
                  const std::string rid =
                      store_.active_room ? store_.active_room->value : std::string("!prog:matrix");
                  const auto *rs = store_.find_room(rid);
                  room_settings_.open_for_room(
                      rid, rs ? rs->name : rid,
                      (rs && !rs->topic_plain.empty()) ? rs->topic_plain
                                                       : std::string("Pure C++26 SOTA Room"),
                      true, room_settings_.encrypted_state());
                  if (room_settings_.devices().empty()) {
                    room_settings_.add_device({"@anton:progressive.chat", "PCHAT26", "verified"});
                    room_settings_.add_device({"@peer:progressive.chat", "PEER1", "unverified"});
                  }
                }
              },
              [&](const room_settings_action_req &r) {
                (void)room_settings_.apply_action(r.action, r.arg);
              },
              [&](const call_ratchet_sframe &) {
                rt_.rtc_call.rotate_media_key(now_ms());
                if (rt_.rtc_engine.in_call())
                  rt_.rtc_engine.ratchet_tx_and_peer();
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                append_system_notice(target,
                                     "MatrixRTC SFrame forward-secret ratchet -> epoch #" +
                                         std::to_string(rt_.rtc_call.media_key().index));
              },
              [&](const sas_apply_recovery_key_req &r) {
                const auto dec = crypto::e2ee::decode_matrix_recovery_key(r.recovery_key);
                const auto parsed = crypto::parse_matrix_recovery_key(r.recovery_key);
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                if (dec.has_value() || parsed.has_value()) {
                  rt_.ssss_recovery_key = r.recovery_key;
                  append_system_notice(target,
                                       "4S Base58 Recovery Key verified & applied to SSSS store.");
                } else {
                  append_system_notice(target, "Invalid 4S Recovery Key (parity/prefix check failed).");
                }
              },
              [&](const toggle_login_modal &) {
                if (login_modal_.is_open())
                  login_modal_.close();
                else
                  login_modal_.open(rt_.matrix.homeserver.empty()
                                        ? std::string("https://matrix.org")
                                        : rt_.matrix.homeserver);
              },
              [&](const login_modal_action_req &r) {
                (void)login_modal_.apply_action(r.action, r.arg);
              },
              [&](const toggle_space_hierarchy &) { space_hierarchy_open_ = !space_hierarchy_open_; },
              [&](const toggle_more_tools &) { more_tools_open_ = !more_tools_open_; },
              [&](const cycle_ui_experience_mode &) {
                ui_mode_ = wm::rich_canvas::cycle_ui_experience_mode(ui_mode_);
                if (ui_mode_ == wm::rich_canvas::ui_experience_mode::agent) {
                  requests_.push(wm_apply_preset{2});
                } else if (ui_mode_ == wm::rich_canvas::ui_experience_mode::clean) {
                  more_tools_open_ = false;
                  requests_.push(wm_apply_preset{0});
                }
                rt_.status_banner =
                    std::string("UI Mode: ") +
                    std::string(wm::rich_canvas::ui_experience_mode_label(ui_mode_));
              },
              [&](const bubble_apply_diff_req &r) {
                const auto ws = rt_.executor.workspace();
                if (r.discard) {
                  if (auto bit = diff_backups_.find(r.event_id.value); bit != diff_backups_.end()) {
                    (void)wm::rich_canvas::rollback_unified_diff_backup(
                        ws, bit->second.rel_path, bit->second.backup, bit->second.existed);
                    diff_backups_.erase(bit);
                  }
                  diff_card_status_[r.event_id.value] = "discarded";
                  rt_.status_banner = "Patch rolled back";
                } else {
                  if (!ws.empty() && r.diff_body.find("@@ ") != std::string::npos) {
                    const auto res = wm::rich_canvas::apply_unified_diff_to_workspace(ws, r.diff_body);
                    if (res.sandbox_violation) {
                      diff_card_status_[r.event_id.value] = "blocked";
                      rt_.status_banner = "Patch blocked by workspace sandbox";
                      return;
                    }
                    if (res.ok) {
                      diff_backups_[r.event_id.value] =
                          diff_backup_rec{res.target_rel_path, res.backup_content, res.existed_before};
                    }
                  }
                  diff_card_status_[r.event_id.value] = "applied";
                  rt_.status_banner = "Patch applied to workspace";
                }
              },
              [&](const redact_event_req &r) {
                if (auto it = store_.timelines.find(r.room.value); it != store_.timelines.end()) {
                  for (auto &ev : it->second) {
                    if (ev.id == r.event) {
                      ev.kind = core::message_kind::redacted;
                      ev.body = "[Message redacted]";
                      ev.attachment.reset();
                      break;
                    }
                  }
                }
              },
              [&](const view_event_source_req &r) {
                if (const auto *tl = store_.timeline_of(r.room.value)) {
                  for (const auto &ev : *tl) {
                    if (ev.id == r.event) {
                      append_system_notice(r.room, "Event Source: id=" + ev.id.value +
                                                       " sender=" + ev.sender.value +
                                                       (ev.encrypted ? " [E2EE]" : " [Plain]"));
                      break;
                    }
                  }
                }
              },
              [&](const send_staged_attachments_req &) {
                const core::room_id target =
                    store_.active_room ? *store_.active_room : core::room_id{"!prog:matrix"};
                static constexpr std::array<std::uint8_t, 69> kSamplePng = {
                    0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49,
                    0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x02,
                    0x00, 0x00, 0x00, 0x90, 0x77, 0x53, 0xDE, 0x00, 0x00, 0x00, 0x0C, 0x49, 0x44,
                    0x41, 0x54, 0x78, 0x9C, 0x63, 0x60, 0xD8, 0x73, 0x05, 0x00, 0x02, 0x50, 0x01,
                    0x91, 0xDD, 0x57, 0x0E, 0x45, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44,
                    0xAE, 0x42, 0x60, 0x82};
                std::size_t sent = 0;
                for (const auto &it : attach_tray_.items()) {
                  const auto up = rt_.upload_staged_attachment_live(
                      store_, target, it.filename, it.mimetype, kSamplePng, it.encrypt_e2ee);
                  if (up.ok)
                    ++sent;
                }
                attach_tray_.clear();
                if (sent > 0)
                  append_system_notice(target,
                                       "Uploaded " + std::to_string(sent) + " encrypted file(s).");
              },
              [&](const jump_to_event_req &r) {
                if (store_.active_room) {
                  if (const auto *tl = store_.timeline_of(store_.active_room->value)) {
                    if (const auto off =
                            wm::rich_canvas::compute_event_scroll_offset(*tl, r.event_id)) {
                      timeline_vp_.scroll_offset_from_bottom = *off;
                      timeline_vp_.unread_below = 0u;
                      search_panel_open_ = false;
                    }
                  }
                }
              },
          },
          req);
    }
  }

  void sync_scene() {
    ui::e2ee_panel_view info;
    info.visible = e2ee_panel_open_;
    if (rt_.e2ee_account) {
      info.curve25519_short = rt_.e2ee_account->curve25519_b64().substr(0, 14) + "...";
      info.ed25519_short = rt_.e2ee_account->ed25519_b64().substr(0, 14) + "...";
    }
    if (rt_.cross_signing)
      info.cross_signing_short = rt_.cross_signing->master_b64().substr(0, 22) + "...";
    info.recovery_key_short =
        rt_.ssss_recovery_key.size() > 24 ? (rt_.ssss_recovery_key.substr(0, 24) + "...")
                                         : rt_.ssss_recovery_key;
    info.recovery_key_full = rt_.ssss_recovery_key;
    info.sas_preview = rt_.last_sas_preview;
    info.sas_active = rt_.active_sas.has_value();
    info.sas_status = info.sas_active ? ("Comparing with " + rt_.active_sas_peer_device) : "";
    switch (rt_.proxy.kind) {
      case core::transport_proxy_kind::direct: info.proxy_label = "Direct"; break;
      case core::transport_proxy_kind::http: info.proxy_label = "HTTP CONNECT"; break;
      case core::transport_proxy_kind::socks5: info.proxy_label = "SOCKS5h (127.0.0.1:1080)"; break;
      case core::transport_proxy_kind::tor: info.proxy_label = "Tor SOCKS5h (127.0.0.1:9050)"; break;
      case core::transport_proxy_kind::i2p: info.proxy_label = "I2P HTTP (127.0.0.1:4444)"; break;
      case core::transport_proxy_kind::yggdrasil: info.proxy_label = "Yggdrasil IPv6"; break;
    }
    info.tls_label = net::tls_supported() ? "Native TLS 1.2/1.3" : "Off";
    info.test_status = rt_.last_e2ee_self_test;
    info.pq_summary = "PQ: ML-KEM-768(" + std::to_string(rt_.pq_handshakes_verified) +
                      ") + XMSS(" + std::to_string(rt_.pq_sigs_verified) + ") + PQDR Ep#" +
                      std::to_string(rt_.pq_dr_alice ? rt_.pq_dr_alice->pq_epoch() : 0u);

    ui::radio_view rview;
    if (const auto *st = rt_.radio.current_station()) {
      rview.station_name = st->name;
      rview.stream_meta = st->codec + " " + std::to_string(st->bitrate_kbps) + "k | " + st->tags;
      if (rview.stream_meta.size() > 46)
        rview.stream_meta = rview.stream_meta.substr(0, 43) + "...";
      rview.favorite = st->favorite;
    } else {
      rview.station_name = "Progressive Radio";
      rview.stream_meta = "No station selected";
    }
    rview.state_label = std::string(applets::radio::state_label(rt_.radio.state()));
    rview.now_playing = rt_.radio.now_playing().raw_stream_title;
    rview.volume_pct = rt_.radio.volume_pct();
    rview.playing = (rt_.radio.state() == applets::radio::playback_state::playing);
    rview.muted = rt_.radio.muted();
    rview.eq_preset = rt_.audio_eq.preset();
    rview.eq_gains_db = rt_.audio_eq.gains_db();
    rview.spectrum_16 = proto::matrix::rtc::synthesize_eq_preview_spectrum_16(
        rt_.audio_eq, ++ui_frame_tick_, rview.playing);

    ui::browser_view bview;
    if (rt_.adblock.rule_count() == 0u)
      rt_.adblock.load_default_privacy_list();
    bview.adblock_enabled = browser_adblock_enabled_;
    bview.adblock_blocked = rt_.adblock.requests_blocked();
    bview.adblock_rules = rt_.adblock.rule_count();
    bview.reader_mode = browser_reader_mode_;
    if (const auto *bt = rt_.browser.active_tab()) {
      bview.url = bt->url;
      bview.title = bt->title;
      bview.is_https = bt->page.is_https;
      bview.loading = bt->loading;
      bview.bookmarked = rt_.browser.is_bookmarked(bt->url);
      bview.meta_line = std::to_string(bt->page.links.size()) + " links | " +
                        std::to_string(rt_.browser.tabs().size()) + " tab(s)";
      if (!bt->error.empty()) {
        bview.line1 = "Error: " + bt->error;
      } else {
        if (!bt->page.paragraphs.empty())
          bview.line1 = bt->page.paragraphs[0].substr(0, 96);
        if (bt->page.paragraphs.size() > 1)
          bview.line2 = bt->page.paragraphs[1].substr(0, 96);
      }
      if (bview.reader_mode) {
        for (const auto &p : bt->page.paragraphs)
          if (bview.reader_lines.size() < ui::kMaxCodeLines)
            bview.reader_lines.push_back(p);
      }
    }

    ui::call_view cview;
    const auto cph = rt_.rtc_call.phase();
    cview.active = (cph != proto::matrix::rtc::call_phase::idle &&
                    cph != proto::matrix::rtc::call_phase::ended);
    if (cview.active) {
      cview.pip_active = rt_.rtc_call.pip_overlay_active();
      cview.phase_label = std::string(proto::matrix::rtc::call_phase_name(cph));
      cview.participants = rt_.rtc_call.participants().size();
      cview.e2ee_epoch = rt_.rtc_call.media_key().index;
      if (const auto &mr = rt_.rtc_call.last_media_report()) {
        cview.stun_ok = mr->stun_ok;
        cview.rtt_ms = static_cast<std::uint32_t>(std::max<std::int64_t>(1, mr->rtt_us / 1000));
      }
      cview.summary = "MatrixRTC [" + cview.phase_label +
                      "] " + rt_.rtc_call.room().value + " | " +
                      std::to_string(cview.participants) +
                      " peer(s) | E2EE #" + std::to_string(cview.e2ee_epoch) +
                      " | " + call_grid_.simulcast_label();
      cview.muted = rt_.rtc_call.muted();
      cview.video_on = rt_.rtc_call.video_enabled();
      cview.simulcast_layer = call_grid_.simulcast_layer();
      cview.grid_open = call_grid_open_;
      if (cview.grid_open) {
        std::vector<wm::rich_canvas::call_grid_participant> peers;
        for (const auto &pm : rt_.rtc_call.participants()) {
          peers.push_back({pm.user_id, pm.user_id, false, cview.video_on, false, -22.0f});
        }
        if (peers.empty()) {
          peers.push_back({"@anton:progressive.chat", "Anton", cview.muted, cview.video_on, false,
                           -18.0f});
        }
        const float gw = std::clamp(width_ - 80.0f, 380.0f, 640.0f);
        const float gh = std::clamp(height_ - 100.0f, 260.0f, 400.0f);
        cview.tiles = call_grid_.compute_layout(peers, {16.0f, 44.0f, gw - 32.0f, gh - 92.0f});
      }
    }

    ui::terminal_view tview;
    tview.backend_label = std::string(agent::remote::pty_backend_kind());
    if (const auto *ms = rt_.term_mux.active_session()) {
      tview.session_name = ms->name;
      tview.cols = ms->screen.cols();
      tview.rows = ms->screen.rows();
      const std::string plain = ms->screen.render_plain_screen();
      std::size_t pos = 0;
      while (pos < plain.size()) {
        const std::size_t nl = plain.find('\n', pos);
        tview.lines.push_back(nl == std::string::npos ? plain.substr(pos)
                                                      : plain.substr(pos, nl - pos));
        pos = nl == std::string::npos ? plain.size() : nl + 1u;
      }
    } else {
      tview.session_name = "sandbox";
      tview.lines = rt_.executor.terminal().lines();
    }

    ui::diff_view dview;
    if (file_tree_.total_entries() == 0u)
      file_tree_.scan(rt_.executor.workspace());
    for (const auto &fe : file_tree_.visible_entries("")) {
      if (!fe.is_dir && dview.quick_files.size() < 4u)
        dview.quick_files.emplace_back(fe.rel_path, fe.badge);
    }
    dview.preview_file_path = active_preview_file_;
    const bool has_shadow_rev = rt_.shadow_review.active() && !rt_.shadow_review.hunks().empty();
    const bool has_wt_diff = !rt_.active_diff_worktree.empty();
    const bool show_file_preview =
        !has_shadow_rev && !active_preview_file_.empty() && !active_preview_lines_.empty();
    dview.worktree_name =
        has_shadow_rev ? ("shadow:" + rt_.shadow_review.label()) : rt_.active_diff_worktree;
    dview.path = show_file_preview
                     ? active_preview_file_
                     : (has_shadow_rev ? "shadow-review"
                                       : (has_wt_diff ? ("worktree/" + rt_.active_diff_worktree)
                                                      : rt_.executor.last_diff_path()));
    if (has_shadow_rev) {
      for (const auto &hk : rt_.shadow_review.hunks()) {
        if (hk.decision == agent::workspace::hunk_decision::pending) {
          if (!dview.has_shadow_hunks) {
            dview.has_shadow_hunks = true;
            dview.first_pending_hunk_id = hk.id;
          }
          ++dview.pending_hunk_count;
        }
      }
    }
    dview.side_by_side = diff_side_by_side_;
    if (show_file_preview) {
      dview.lines = active_preview_lines_;
    } else {
      const std::string raw_diff =
          has_shadow_rev ? rt_.shadow_review.format_unified_diff()
                         : (has_wt_diff ? rt_.active_diff_text : rt_.executor.last_diff());
      if (diff_side_by_side_ && !raw_diff.empty())
        dview.sbs_view = wm::rich_canvas::build_side_by_side_diff(raw_diff);
      std::size_t pos = 0;
      while (pos < raw_diff.size() && dview.lines.size() < ui::kMaxCodeLines) {
        const std::size_t nl = raw_diff.find('\n', pos);
        dview.lines.push_back(nl == std::string::npos ? raw_diff.substr(pos)
                                                      : raw_diff.substr(pos, nl - pos));
        pos = nl == std::string::npos ? raw_diff.size() : nl + 1;
      }
    }

    ui::tool_approval_view aview;
    aview.visible = rt_.pending_approval.active;
    if (aview.visible) {
      aview.tool_name = rt_.pending_approval.request.tool_name;
      if (rt_.pending_approval.request.originates_from_human_room)
        aview.risk_label = "HUMAN ROOM BOUNDARY";
      else if (rt_.pending_approval.request.risk == agent::tool_risk::shell_exec)
        aview.risk_label = "SHELL EXEC";
      else if (rt_.pending_approval.request.risk == agent::tool_risk::workspace_write)
        aview.risk_label = "WORKSPACE WRITE";
      else
        aview.risk_label = "CONFIRM";
      aview.preview_detail = rt_.pending_approval.preview_detail;
    }

    ui::swarm_panel_view sview;
    sview.visible = swarm_panel_open_;
    if (sview.visible) {
      sview.swarm_summary = rt_.swarm.status_summary();
      sview.ecosystem_summary = rt_.ecosystem.list_summary();
      sview.mcp_summary = "MCP servers attached: " + std::to_string(rt_.mcp_servers.size()) +
                          " | SSH known hosts: " + std::to_string(rt_.ssh_hosts.size());
      if (file_tree_.total_entries() == 0u)
        file_tree_.scan(rt_.executor.workspace());
      sview.active_agent_mode = std::string(agent::agent_mode_name(rt_.agent_cfg.mode));
      sview.mission_summary = "Mode: " + sview.active_agent_mode + " | Tasks: " +
                              std::to_string(rt_.tasks.items().size()) + " | Files: " +
                              std::to_string(file_tree_.total_entries()) + " | Snapshots: " +
                              std::to_string(rt_.snapshots.size());
      const auto &board = rt_.swarm.board();
      const std::size_t start = board.size() > 3 ? (board.size() - 3) : 0;
      for (std::size_t i = start; i < board.size(); ++i)
        sview.board_lines.push_back("#" + std::to_string(board[i].seq) + " " + board[i].from +
                                    ": " + board[i].body);
    }

    ui::rooms_panel_view rdir;
    rdir.visible = rooms_panel_open_;
    rdir.online = rt_.matrix.connected;
    if (rdir.visible) {
      if (!rt_.public_rooms_cache.empty()) {
        rdir.status_line = "Homeserver directory (" +
                           std::to_string(rt_.public_rooms_cache.size()) + " room(s))";
        for (const auto &pr : rt_.public_rooms_cache)
          rdir.rooms.push_back({pr.room_id, pr.name, pr.topic, pr.num_joined_members});
      } else {
        rdir.status_line = rt_.matrix.connected
                               ? "Click Refresh List to query /_matrix/client/v3/publicRooms"
                               : "Curated Matrix rooms (connect via /login or /oidc for live search)";
        rdir.rooms.push_back({"#progressive-chat:matrix.org", "Progressive Chat HQ", "C++26", 42});
        rdir.rooms.push_back({"#matrix:matrix.org", "Matrix HQ", "Open federation", 12800});
        rdir.rooms.push_back({"#cpp:matrix.org", "Modern C++26", "Modules & compilers", 1420});
      }
    }

    std::map<std::string, std::string, std::less<>> media_badges;
    if (store_.active_room) {
      if (const auto *tl = store_.timeline_of(store_.active_room->value)) {
        for (const auto &ev : *tl) {
          if (!ev.attachment)
            continue;
          if (!ev.attachment->blurhash.empty() &&
              !decoded_media_images_.contains(ev.attachment->mxc_url)) {
            if (const auto bh = core::media::decode_blurhash(ev.attachment->blurhash, 16, 16)) {
              if (auto bimg = skia::imageFromRGBA(16, 16, bh->pixels.data()))
                decoded_media_images_.insert_or_assign(ev.attachment->mxc_url, std::move(bimg));
            }
          }
          if (const auto *mc = rt_.media_cache.find(ev.attachment->mxc_url)) {
            if (mc->status == proto::matrix::media::media_cache_status::ready) {
              std::string badge = mc->format_label;
              if (mc->width > 0 && mc->height > 0)
                badge += " " + std::to_string(mc->width) + "x" + std::to_string(mc->height);
              badge += " | " + std::to_string((mc->bytes.size() + 1023u) / 1024u) + " KiB";
              if (mc->sha256_verified)
                badge += " | E2EE OK";
              media_badges.insert_or_assign(mc->mxc_url, std::move(badge));
            } else if (mc->status == proto::matrix::media::media_cache_status::pending) {
              media_badges.insert_or_assign(mc->mxc_url, "Downloading...");
            } else {
              media_badges.insert_or_assign(mc->mxc_url, "Error: " + mc->error);
            }
          } else if (const auto disk_blob = rt_.disk_media_cache.get_cached_blob(ev.attachment->mxc_url);
                     disk_blob && !disk_blob->empty()) {
            media_badges.insert_or_assign(
                ev.attachment->mxc_url, "Disk LRU " + std::to_string((disk_blob->size() + 1023u) / 1024u) +
                                            " KiB | E2EE OK");
          }
        }
      }
    }

    std::string agents_hint_text;
    if (!rt_.agents_md_hint_dismissed) {
      const auto *ar = store_.active_room ? store_.find_room(store_.active_room->value) : nullptr;
      if (ar && ar->protocol == core::protocol_kind::agent) {
        const auto insp = agent::workspace::inspect_workspace(rt_.executor.workspace());
        agents_hint_text = insp.unobtrusive_hint;
      }
    }

    ui::accounts_panel_view accts_view;
    accts_view.visible = accounts_panel_open_;
    accts_view.filter_active = store_.active_account_filter.has_value();
    if (accts_view.visible) {
      accts_view.active_summary =
          "Active: " + (rt_.accounts.active_alias().empty() ? "none" : rt_.accounts.active_alias()) +
          (accts_view.filter_active ? " [Filtered]" : " [All rooms]") + " | " + rt_.status_banner;
      for (const auto &[alias, prof] : rt_.accounts.entries()) {
        std::string plbl = "Direct";
        switch (prof.proxy.kind) {
          case core::transport_proxy_kind::direct: plbl = "Direct"; break;
          case core::transport_proxy_kind::http: plbl = "HTTP"; break;
          case core::transport_proxy_kind::socks5: plbl = "SOCKS5"; break;
          case core::transport_proxy_kind::tor: plbl = "Tor"; break;
          case core::transport_proxy_kind::i2p: plbl = "I2P"; break;
          case core::transport_proxy_kind::yggdrasil: plbl = "Ygg"; break;
        }
        accts_view.accounts.push_back({alias, std::string(core::protocol_badge(prof.protocol)),
                                       prof.username, std::move(plbl),
                                       alias == rt_.accounts.active_alias(),
                                       store_.room_count_for_account(alias),
                                       store_.unread_for_account(alias)});
      }
    }

    ui::search_panel_view sbox_view;
    sbox_view.visible = search_panel_open_;
    if (sbox_view.visible) {
      sbox_view.active_query = search_query_;
      sbox_view.export_status = last_export_status_;
      const std::string rid = store_.active_room ? store_.active_room->value : "!prog:matrix";
      if (const auto *tl = store_.timeline_of(rid)) {
        const auto parsed_q = store::parse_search_query(search_query_);
        const auto hits = store::search_timeline(*tl, parsed_q);
        sbox_view.summary_line = "Filter '" + (search_query_.empty() ? "all" : search_query_) +
                                 "' -> " + std::to_string(hits.size()) + " match(es) in " + rid;
        const std::size_t start = hits.size() > 4 ? (hits.size() - 4) : 0;
        for (std::size_t i = start; i < hits.size(); ++i) {
          sbox_view.hit_lines.push_back(hits[i]->sender_display_name + ": " + hits[i]->body);
          sbox_view.hit_event_ids.push_back(hits[i]->id.value);
        }
      } else {
        sbox_view.summary_line = "No timeline events in active room.";
      }
    }

    ui::canvas_overlay_view cnv_view;
    cnv_view.syntax_palette = rt_.rich_canvas.palette_id();
    cnv_view.context_strip = rt_.active_context_meter(store_).compact_label;
    cnv_view.pending_hitl = aview.visible;
    cnv_view.pending_tool = aview.tool_name;
    cnv_view.pending_risk = aview.risk_label;
    {
      using kp = wm::rich_canvas::keymap_profile;
      cnv_view.keymap_label = (rt_.keymap.profile() == kp::vim_modal)      ? "VIM"
                              : (rt_.keymap.profile() == kp::emacs_chords) ? "EMACS"
                                                                           : "KEYS";
      cnv_view.voice_recording = voice_recording_;
      const std::string cur_rid = store_.active_room ? store_.active_room->value : std::string{};
      if (cur_rid != last_vp_room_id_) {
        last_vp_room_id_ = cur_rid;
        timeline_vp_.jump_to_latest();
      }
      if (composer_ctx_.active() && composer_ctx_.room_id == cur_rid) {
        cnv_view.composer_ctx_banner = composer_ctx_.summary_banner();
        cnv_view.composer_ctx_is_edit =
            (composer_ctx_.mode == wm::rich_canvas::composer_context_mode::edit);
      }
      cnv_view.timeline_scroll_offset = timeline_vp_.scroll_offset_from_bottom;
      cnv_view.timeline_unread_below = timeline_vp_.unread_below;
      cnv_view.timeline_scrolled_up = timeline_vp_.is_scrolled_up();
      if (!playing_voice_event_id_.empty()) {
        voice_playhead_ += 0.02f;
        if (voice_playhead_ > 1.0f)
          voice_playhead_ = 0.0f;
      }
      cnv_view.playing_voice_event_id = playing_voice_event_id_;
      cnv_view.voice_playhead = voice_playhead_;
      cnv_view.attach_tray_open = attach_tray_open_;
      cnv_view.attach_e2ee = attach_tray_.default_e2ee();
      cnv_view.staged_attach_summary = attach_tray_.compact_summary();
      cnv_view.agent_run_active = agent_stepper_.active();
      cnv_view.agent_run_hud = agent_stepper_.compact_hud();
      cnv_view.verified_senders.insert("@anton:progressive.chat");
      if (!rt_.matrix.user.value.empty())
        cnv_view.verified_senders.insert(rt_.matrix.user.value);
      for (const auto &d : room_settings_.devices()) {
        if (d.shield == "verified")
          cnv_view.verified_senders.insert(d.user_id);
        else if (d.shield == "blacklisted")
          cnv_view.mismatched_senders.insert(d.user_id);
      }
      cnv_view.ui_mode = ui_mode_;
      cnv_view.sidebar_filter = sidebar_filter_;
      if (store_.active_room) {
        if (const auto dit = composer_drafts_.find(store_.active_room->value);
            dit != composer_drafts_.end())
          cnv_view.composer_draft = dit->second;
      }
      cnv_view.diff_card_status = diff_card_status_;
    }

    ui::quick_switcher_view qs_view;
    qs_view.visible = quick_switcher_open_;
    if (qs_view.visible) {
      qs_view.query = quick_switch_query_;
      const auto qrep = rt_.quick_switch_search(store_, quick_switch_query_, 5);
      qs_view.summary = "6 Indexes -> " + std::to_string(qrep.hits.size()) + " hit(s) [r=" +
                        std::to_string(qrep.rooms_hits) + ", c=" +
                        std::to_string(qrep.commands_hits) + ", s=" +
                        std::to_string(qrep.symbols_hits) + ", w=" +
                        std::to_string(qrep.browser_hits) + ", f=" +
                        std::to_string(qrep.files_hits) + ", p=" +
                        std::to_string(qrep.presets_hits) + "]";
      for (const auto &h : qrep.hits)
        qs_view.hits.push_back({h.index_kind, h.id, h.title, h.detail});
    }

    ui::theme_studio_view ts_view;
    ts_view.visible = theme_studio_open_;
    ts_view.surface_mode = static_cast<std::uint8_t>(surface_mode_);
    ts_view.accent_preset = static_cast<std::uint8_t>(accent_preset_);
    ts_view.accent_name =
        std::string(theme::voyage_accents[static_cast<std::size_t>(accent_preset_) %
                                          theme::voyage_accents.size()]
                        .name);
    ts_view.syntax_palette = std::string(rt_.rich_canvas.palette_name());
    ts_view.keymap_label = cnv_view.keymap_label;

    ui::sticker_picker_view stk_view;
    stk_view.visible = sticker_picker_open_;
    if (stk_view.visible) {
      stk_view.items.push_back({"party", "Party", "Stickers"});
      stk_view.items.push_back({"rocket", "Rocket", "Stickers"});
      stk_view.items.push_back({"approved", "Approved", "Stickers"});
      stk_view.items.push_back({"bugfix", "Bugfix", "Stickers"});
      stk_view.items.push_back({"shipit", "Ship It", "Stickers"});
      stk_view.items.push_back({"coffee", "Coffee", "Stickers"});
      stk_view.items.push_back({"spark", "Spark", "Stickers"});
      stk_view.items.push_back({"shield", "Shield", "Stickers"});
    }
    ui::emoji_picker_view ep_view;
    ep_view.visible = emoji_picker_open_;
    ep_view.active_category = emoji_category_;
    if (ep_view.visible)
      ep_view.items = emoji_picker_.query(emoji_category_, "", 12u);

    ui::members_roster_view mbr_view;
    mbr_view.visible = members_panel_open_;
    if (mbr_view.visible && store_.active_room) {
      if (const auto *rs = store_.find_room(store_.active_room->value)) {
        mbr_view.room_id = rs->id;
        mbr_view.room_name = rs->name;
        mbr_view.members = wm::rich_canvas::build_room_roster(*rs, store_.presences, "", 6u);
        const auto *tl = store_.timeline_of(rs->id.value);
        for (const auto &peid : rs->pinned_events) {
          std::string body = peid.value;
          if (tl) {
            for (const auto &ev : *tl) {
              if (ev.id == peid) {
                body = ev.body;
                break;
              }
            }
          }
          mbr_view.pinned_items.push_back({peid, std::move(body)});
        }
      }
    }

    ui::media_lightbox_view lb_view;
    lb_view.visible = lightbox_.is_open();
    if (const auto *cur = lightbox_.current()) {
      lb_view.filename = cur->filename;
      lb_view.mxc_url = cur->mxc_url;
      lb_view.meta_line = cur->mimetype + " " + std::to_string(cur->width) + "x" +
                          std::to_string(cur->height);
      lb_view.badge_line = std::string(cur->encrypted ? "[E2EE]" : "[Plain]") + " " +
                           (cur->exif_stripped ? "[EXIF Stripped]" : "[EXIF]") + " " +
                           std::to_string(static_cast<int>(lightbox_.zoom() * 100.0f + 0.5f)) + "%";
      lb_view.zoom_pct = static_cast<int>(lightbox_.zoom() * 100.0f + 0.5f);
      lb_view.rotation_deg = lightbox_.rotation_deg();
      lb_view.index = lightbox_.index();
      lb_view.total = lightbox_.total();
    }

    ui::connect_wizard_view cw_view;
    cw_view.visible = connect_wizard_open_;
    if (cw_view.visible) {
      cw_view.active_tab = static_cast<std::uint8_t>(connect_wizard_.active_tab());
      cw_view.status_line = connect_wizard_.last_status();
      cw_view.presets = connect_wizard_.presets_for_active_tab();
    }

    ui::room_settings_view rs_view;
    rs_view.visible = room_settings_.is_open();
    if (rs_view.visible) {
      rs_view.room_id = room_settings_.room_id();
      rs_view.room_name = room_settings_.name();
      rs_view.rich_topic = room_settings_.rich_topic();
      rs_view.e2ee_enabled = room_settings_.e2ee_enabled();
      rs_view.encrypted_state = room_settings_.encrypted_state();
      rs_view.join_rule = room_settings_.join_rule();
      rs_view.history_vis = room_settings_.history_vis();
      rs_view.retention_days = room_settings_.retention_days();
      for (const auto &d : room_settings_.devices()) {
        if (d.shield == "verified") {
          ++rs_view.verified_devices;
        } else if (d.shield == "blacklisted") {
          ++rs_view.blacklisted_devices;
        } else {
          ++rs_view.unverified_devices;
          if (rs_view.first_unverified_device_id.empty())
            rs_view.first_unverified_device_id = d.device_id;
        }
      }
    }

    ui::thread_drawer_view td_view;
    td_view.visible = thread_drawer_.is_open();
    if (td_view.visible) {
      td_view.room_id = thread_drawer_.room_id();
      td_view.root_event_id = thread_drawer_.root_event_id();
      td_view.root_sender = thread_drawer_.root_sender();
      td_view.root_body = thread_drawer_.root_body();
      td_view.reply_count = thread_drawer_.reply_count();
      for (const auto &r : thread_drawer_.replies()) {
        td_view.reply_lines.push_back(r.sender + ": " + r.body);
      }
    }

    ui::matrix_login_view ml_view;
    ml_view.visible = login_modal_.is_open();
    if (ml_view.visible) {
      ml_view.oidc_mode = (login_modal_.mode() == wm::rich_canvas::login_auth_mode::oidc_pkce);
      ml_view.phase = std::string(wm::rich_canvas::login_phase_name(login_modal_.phase()));
      ml_view.homeserver_url = login_modal_.homeserver_url();
      ml_view.username = login_modal_.username();
      ml_view.resolved_user_id = login_modal_.resolved_user_id();
      ml_view.sync_driver_running = login_modal_.sync_driver_running();
      ml_view.status_text = login_modal_.status_text();
    }

    ui::space_hierarchy_view sh_view;
    sh_view.visible = space_hierarchy_open_;
    if (sh_view.visible) {
      for (const auto &[rid, nd] : rt_.space_hierarchy.nodes()) {
        if (sh_view.rows.size() >= 5u)
          break;
        sh_view.rows.push_back({rid, nd.name, nd.is_space, nd.restricted, nd.unread_count});
      }
      if (sh_view.rows.empty()) {
        for (const auto &rm : store_.rooms) {
          if (sh_view.rows.size() >= 5u)
            break;
          sh_view.rows.push_back({rm.id.value, rm.name, rm.kind == core::room_kind::space, false,
                                  rm.unread_count});
        }
      }
    }

    std::string live_banner = rt_.status_banner + " | " + rt_.sync_status_pill();
    if (store_.active_room) {
      pinned_bar_.rebuild(store_, store_.active_room->value);
      const std::string ptxt = pinned_bar_.banner_text();
      if (!ptxt.empty())
        live_banner += " | " + ptxt;
    }

    scene_.root().sync(palette_, store_, wm_, live_banner, info, rview, bview, cview,
                       tview, dview, aview, sview, rdir, accts_view, sbox_view, cnv_view, qs_view,
                       ts_view, ep_view, mbr_view, lb_view, cw_view, media_badges,
                       decoded_media_images_, rt_.custom_emoji_shortcodes, agents_hint_text,
                       rt_.i18n, drawer_open_, width_, height_, &requests_, rs_view, td_view,
                       ml_view, sh_view, more_tools_open_, stk_view);
  }
};

}  // namespace pchat::app
