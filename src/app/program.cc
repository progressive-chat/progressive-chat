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
    drain_requests();
    sync_scene();
  }

 private:
  core::chat_store store_;
  wm::workspace_manager wm_;
  wm::applet_registry applets_;
  agent::agent_session_config agent_cfg_{};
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

    const core::moment now_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count();

    core::timeline_event ev;
    ev.id = core::event_id{"$local-" + std::to_string(next_event_seq_++)};
    ev.room = msg.room;
    ev.sender = core::user_id{"@anton:progressive.chat"};
    ev.sender_display_name = "Anton";
    ev.kind = core::message_kind::text;
    ev.body = msg.text;
    ev.origin_server_ts = now_ms;
    ev.outgoing = true;
    ev.delivery = core::delivery_state::local_echo;
    const auto mentions = core::markdown::extract_mentions(msg.text);
    ev.mentions_room = mentions.room_mention;
    for (const auto &uid : mentions.user_ids)
      ev.intentional_mentions.push_back(core::user_id{uid});
    store_.append_event(std::move(ev));

    // If user sent to an agent room or invoked /agent, append a local harness status reply.
    const auto cmd = core::markdown::parse_slash_command(trimmed);
    const auto *room = store_.find_room(msg.room.value);
    if ((room && room->protocol == core::protocol_kind::agent) ||
        (cmd && cmd->name == "agent")) {
      core::agent_turn_meta meta;
      meta.model_id = agent_cfg_.model_id;
      meta.harness_profile = std::string(agent::harness_name(agent_cfg_.profile));
      meta.thinking_ms = 320;
      meta.thinking_text = agent::build_harness_preamble(agent_cfg_);
      core::timeline_event reply;
      reply.id = core::event_id{"$agent-" + std::to_string(next_event_seq_++)};
      reply.room = msg.room;
      reply.sender = core::user_id{"agent:" + agent_cfg_.model_id};
      reply.sender_display_name = "Agent";
      reply.kind = core::message_kind::agent_response;
      reply.body = "Queued under " + meta.harness_profile +
                   " harness (offline preview mode; configure AgyRemote or API key to stream live).";
      reply.origin_server_ts = now_ms + 1;
      reply.agent_meta = std::move(meta);
      store_.append_event(std::move(reply));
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
                const auto next = (static_cast<std::uint8_t>(agent_cfg_.profile) + 1u) % 6u;
                agent_cfg_.profile = static_cast<agent::harness_profile>(next);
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
    scene_.root().sync(palette_, store_, wm_, drawer_open_, width_, height_, &requests_);
  }
};

}  // namespace pchat::app
