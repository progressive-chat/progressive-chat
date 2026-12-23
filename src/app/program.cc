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
import pchat.theme.palette;
import pchat.agent.harness;
import pchat.agent.wire;
import pchat.proto.matrix.client;
import pchat.store.vault;
import pchat.runtime.worker;
import pchat.wm.layout;
import pchat.wm.applet;
import pchat.app.requests;
import pchat.app.sample;
import pchat.app.faces;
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
    rt_.refresh_banner();
    sync_scene();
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
    sync_scene();
  }

 private:
  core::chat_store store_;
  wm::workspace_manager wm_;
  wm::applet_registry applets_;
  runtime::runtime_state rt_{};
  runtime::live_worker worker_{};
  theme::surface_mode surface_mode_ = theme::surface_mode::dark;
  theme::accent_preset accent_preset_ = theme::accent_preset::cyan;
  theme::palette palette_;
  bool drawer_open_ = false;
  float width_ = 1200.0f;
  float height_ = 760.0f;
  std::uint64_t next_event_seq_ = 100;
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

  void drain_worker_events() {
    for (auto &ev : worker_.drain_events()) {
      std::visit(
          runtime::overloaded{
              [this](const runtime::ev_notice &n) { append_system_notice(n.room, n.text); },
              [this](const runtime::ev_matrix_logged_in &lg) {
                if (lg.result.ok) {
                  rt_.matrix.homeserver = lg.homeserver;
                  rt_.matrix.user = lg.result.user;
                  rt_.matrix.access_token = lg.result.access_token;
                  rt_.matrix.device_id = lg.result.device_id;
                  rt_.matrix.connected = true;
                  rt_.refresh_banner();
                  append_system_notice(lg.reply_room,
                                       "Logged in to Matrix as " + lg.result.user.value +
                                           " (device " + lg.result.device_id + "). Syncing...");
                  worker_.enqueue(
                      runtime::cmd_matrix_sync{lg.reply_room, rt_.matrix, rt_.proxy, 0});
                } else {
                  append_system_notice(lg.reply_room, "Matrix login failed: " + lg.result.error);
                }
              },
              [this](const runtime::ev_matrix_synced &sy) {
                if (!sy.error.empty()) {
                  append_system_notice(sy.reply_room, "Matrix /sync error: " + sy.error);
                  return;
                }
                rt_.sync_stats.record_latency(sy.latency_ms);
                const auto outcome = proto::matrix::ingest_sync_response(
                    store_, sy.account, sy.self_user_id, sy.raw_json, &rt_.sync_stats);
                if (outcome.ok) {
                  if (!outcome.next_batch.empty())
                    rt_.matrix.since_token = outcome.next_batch;
                  rt_.refresh_banner();
                  append_system_notice(sy.reply_room,
                                       "Synced " + std::to_string(outcome.rooms_updated) +
                                           " room(s), " + std::to_string(outcome.events_added) +
                                           " event(s) in " + std::to_string(sy.latency_ms) + "ms.");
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
                        rt_.outbox.mark_retry(sent.txn_id, now_ms(), 5'000);
                      }
                      break;
                    }
                  }
                }
                rt_.refresh_banner();
              },
              [this](const runtime::ev_agent_delta &d) {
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

    // Built-in live slash commands (/login, /sync, /proxy, /provider, /harness, /search, /export, /vault).
    if (const auto reply =
            runtime::handle_slash_command(trimmed, msg.room, store_, rt_, worker_);
        reply.handled) {
      append_system_notice(msg.room, reply.message);
      return;
    }

    // Voyage-style built-in sed substitution `s/old/new/[gi]`.
    if (const auto sed = core::markdown::parse_sed(trimmed)) {
      auto it = store_.timelines.find(msg.room.value);
      if (it != store_.timelines.end() && !it->second.empty()) {
        for (auto rev = it->second.rbegin(); rev != it->second.rend(); ++rev) {
          if (rev->outgoing) {
            if (auto updated = core::markdown::apply_sed(rev->body, *sed)) {
              rev->edit_history.push_back({rev->id, rev->body, rev->origin_server_ts});
              rev->body = std::move(*updated);
              return;
            }
            break;
          }
        }
      }
    }

    const core::moment ts = now_ms();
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
    const auto mentions = core::markdown::extract_mentions(msg.text);
    ev.mentions_room = mentions.room_mention;
    for (const auto &uid : mentions.user_ids)
      ev.intentional_mentions.push_back(core::user_id{uid});
    store_.append_event(std::move(ev));

    const auto cmd = core::markdown::parse_slash_command(trimmed);
    const auto *room = store_.find_room(msg.room.value);

    // Send live over Matrix when connected and targeting a Matrix room.
    if (rt_.matrix.connected && room && room->protocol == core::protocol_kind::matrix) {
      (void)rt_.outbox.enqueue({txn_id, msg.room, msg.text, ts, 0, ts});
      rt_.refresh_banner();
      worker_.enqueue(
          runtime::cmd_matrix_send{msg.room, local_id, txn_id, msg.text, rt_.matrix, rt_.proxy});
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
        reply.body = "Streaming response...";
        reply.agent_meta = std::move(meta);
        store_.append_event(std::move(reply));
        std::vector<agent::wire::chat_turn> turns;
        turns.push_back({"user", msg.text});
        worker_.enqueue(runtime::cmd_agent_prompt{
            msg.room, reply_id, rt_.provider, rt_.agent_cfg, std::move(turns), rt_.proxy});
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
                  room->unread_count = 0;
                  room->highlight_count = 0;
                }
                drawer_open_ = false;
              },
              [&](const send_message &r) { handle_send(r); },
              [&](const toggle_drawer &) { drawer_open_ = !drawer_open_; },
              [&](const cycle_surface_mode &) {
                const auto next = (static_cast<std::uint8_t>(surface_mode_) + 1u) % 3u;
                surface_mode_ = static_cast<theme::surface_mode>(next);
                palette_ = theme::build_palette(surface_mode_, accent_preset_);
              },
              [&](const cycle_accent &) {
                const auto next = (static_cast<std::uint8_t>(accent_preset_) + 1u) %
                                  static_cast<std::uint8_t>(theme::voyage_accents.size());
                accent_preset_ = static_cast<theme::accent_preset>(next);
                palette_ = theme::build_palette(surface_mode_, accent_preset_);
              },
              [&](const cycle_harness &) {
                const auto next = (static_cast<std::uint8_t>(rt_.agent_cfg.profile) + 1u) % 6u;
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
                else
                  wm_.apply_chat_preset(active);
              },
          },
          req);
    }
  }

  void sync_scene() {
    scene_.root().sync(palette_, store_, wm_, rt_.status_banner, drawer_open_, width_, height_,
                       &requests_);
  }
};

}  // namespace pchat::app
