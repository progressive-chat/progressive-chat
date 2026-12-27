// SPDX-License-Identifier: AGPL-3.0-only
// pchat.ui:window -- Voyage-inspired multi-protocol + agentic UI hosted inside
// Progressive Chat's in-app Quasi-Multi-Window Tiling Manager.
export module pchat.ui:window;

import std;
import skia;
import skiff.scene;
import skiff.nodes;
import skiff.nodes.image;
import skiff.widgets.textarea;
import pchat.core.types;
import pchat.core.model;
import pchat.core.rich_text;
import pchat.core.i18n;
import pchat.core.autocomplete;
import pchat.theme.palette;
import pchat.wm.layout;
import pchat.app.requests;
import :icons;

export namespace pchat::ui {

namespace scene = skiff::scene;
namespace nodes = skiff::nodes;
namespace widgets = skiff::widgets;

inline constexpr std::size_t kMaxSpaces = 8;
inline constexpr std::size_t kMaxRooms = 24;
inline constexpr std::size_t kMaxMessages = 24;
inline constexpr std::size_t kMaxPanes = 6;
inline constexpr std::size_t kMaxDividers = 5;

struct action_plate : scene::Node {
  app::request_queue *sink = nullptr;
  app::request req{app::toggle_drawer{}};

  [[nodiscard]] bool acceptsInput() const { return true; }
  [[nodiscard]] bool hoverChangesAppearance() const { return true; }
  [[nodiscard]] bool onClick(float, float) {
    if (sink)
      sink->push(req);
    return true;
  }

  void bind(app::request_queue *q, app::request r, const scene::Spec &spec) {
    sink = q;
    req = std::move(r);
    this->apply(spec);
  }

  void forEachChild(auto &&) {}
};

struct icon_button : scene::Node {
  action_plate plate{};
  nodes::Icon glyph{icons::plus(), 0u};

  explicit icon_button(nodes::IconShape shape = icons::plus()) : glyph(std::move(shape), 0u) {
    glyph.apply({.anchor = scene::anchor::kCentre,
                 .origin = scene::anchor::kCentre,
                 .width = 16.0f,
                 .height = 16.0f});
  }

  [[nodiscard]] bool acceptsInput() const { return true; }
  [[nodiscard]] bool onClick(float x, float y) { return plate.onClick(x, y); }

  void sync(app::request_queue *q, app::request req, const scene::Spec &where, scene::Colour bg,
            scene::Colour fg) {
    this->apply(where);
    plate.bind(q, std::move(req), {.fill = true, .cornerRadius = 6.0f, .background = bg});
    glyph.setColour(fg);
    this->setVisible(true);
  }

  void forEachChild(auto &&f) {
    f(plate);
    f(glyph);
  }
};

struct label_button : scene::Node {
  action_plate plate{};
  nodes::Text label{"", 12.0f, 0u, true};

  label_button() {
    label.apply({.anchor = scene::anchor::kCentre, .origin = scene::anchor::kCentre});
  }

  [[nodiscard]] bool acceptsInput() const { return true; }
  [[nodiscard]] bool onClick(float x, float y) { return plate.onClick(x, y); }

  void sync(app::request_queue *q, app::request req, const scene::Spec &where,
            std::string_view text, scene::Colour bg, scene::Colour fg, float radius = 6.0f) {
    this->apply(where);
    plate.bind(q, std::move(req), {.fill = true, .cornerRadius = radius, .background = bg});
    label.setText(std::string(text));
    label.setColour(fg);
    this->setVisible(true);
  }

  void forEachChild(auto &&f) {
    f(plate);
    f(label);
  }
};

struct room_row_node : scene::Node {
  action_plate hit{};
  nodes::Box<> avatar_circle{0u};
  nodes::Text avatar_glyph{"?", 14.0f, 0u, true};
  nodes::Text title{"", 14.0f, 0u, true};
  nodes::Text preview{"", 12.0f, 0u, false};
  nodes::Box<> badge_pill{0u};
  nodes::Text badge_text{"", 10.0f, 0u, true};
  nodes::Box<> unread_pill{0u};
  nodes::Text unread_text{"", 11.0f, 0u, true};

  room_row_node() {
    avatar_circle.apply({.anchor = scene::anchor::kCentreLeft,
                         .origin = scene::anchor::kCentreLeft,
                         .x = 12.0f,
                         .width = 38.0f,
                         .height = 38.0f,
                         .cornerRadius = 19.0f});
    avatar_glyph.apply({.anchor = scene::anchor::kCentreLeft,
                        .origin = scene::anchor::kCentreLeft,
                        .x = 26.0f});
    title.apply({.anchor = scene::anchor::kTopLeft, .x = 60.0f, .y = 12.0f});
    preview.apply({.anchor = scene::anchor::kTopLeft, .x = 60.0f, .y = 34.0f});
    badge_pill.apply({.anchor = scene::anchor::kTopRight,
                      .origin = scene::anchor::kTopRight,
                      .x = -12.0f,
                      .y = 11.0f,
                      .width = 36.0f,
                      .height = 17.0f,
                      .cornerRadius = 4.0f});
    badge_text.apply({.anchor = scene::anchor::kTopRight,
                      .origin = scene::anchor::kTopRight,
                      .x = -18.0f,
                      .y = 13.0f});
    unread_pill.apply({.anchor = scene::anchor::kBottomRight,
                       .origin = scene::anchor::kBottomRight,
                       .x = -12.0f,
                       .y = -11.0f,
                       .width = 22.0f,
                       .height = 18.0f,
                       .cornerRadius = 9.0f});
    unread_text.apply({.anchor = scene::anchor::kBottomRight,
                       .origin = scene::anchor::kBottomRight,
                       .x = -19.0f,
                       .y = -13.0f});
  }

  [[nodiscard]] bool acceptsInput() const { return true; }
  [[nodiscard]] bool onClick(float x, float y) { return hit.onClick(x, y); }

  void sync(const theme::palette &pal, const core::room_summary &room, bool selected, float x,
            float y, float w, app::request_queue *q) {
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = w,
                 .height = 62.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    hit.bind(q, app::select_room{room.id},
             {.fill = true, .background = selected ? pal.surface_raised : 0u});

    const theme::argb av_col = theme::mxid_color_for(room.id.value);
    avatar_circle.setColour(av_col);
    const std::string clean_name = theme::sanitize_bidi_overrides(room.name);
    const char first =
        clean_name.empty() ? '?' : static_cast<char>(std::toupper(static_cast<unsigned char>(clean_name[0])));
    avatar_glyph.setText(std::string(1, first));
    avatar_glyph.setColour(0xFFFFFFFFu);

    std::string short_title = clean_name;
    if (short_title.size() > 24)
      short_title = short_title.substr(0, 23) + "...";
    title.setText(short_title);
    title.setColour(pal.text_primary);

    std::string sub = room.last_preview.empty() ? room.topic_plain : room.last_preview;
    if (room.has_draft)
      sub = "Draft: " + sub;
    sub = theme::sanitize_bidi_overrides(sub);
    if (sub.size() > 30)
      sub = sub.substr(0, 29) + "...";
    preview.setText(sub);
    preview.setColour(pal.text_secondary);

    theme::argb proto_col = pal.badge_matrix;
    if (room.protocol == core::protocol_kind::irc)
      proto_col = pal.badge_irc;
    else if (room.protocol == core::protocol_kind::xmpp)
      proto_col = pal.badge_xmpp;
    else if (room.protocol == core::protocol_kind::agent)
      proto_col = pal.badge_agent;

    badge_pill.setColour(proto_col);
    badge_text.setText(std::string(core::protocol_badge(room.protocol)));
    badge_text.setColour(0xFF000000u);

    const bool has_unread = room.unread_count > 0;
    unread_pill.setVisible(has_unread);
    unread_text.setVisible(has_unread);
    if (has_unread) {
      unread_pill.setColour(room.highlight_count > 0 ? pal.highlight_bg : pal.unread_bg);
      unread_text.setText(room.unread_count > 99 ? "99+" : std::to_string(room.unread_count));
      unread_text.setColour(room.highlight_count > 0 ? 0xFFFFFFFFu : pal.unread_fg);
    }
  }

  void hide() { this->setVisible(false); }

  void forEachChild(auto &&f) {
    f(hit);
    f(avatar_circle);
    f(avatar_glyph);
    f(title);
    f(preview);
    f(badge_pill);
    f(badge_text);
    f(unread_pill);
    f(unread_text);
  }
};

struct decoded_media_source {
  const std::map<std::string, skia::Sp<skia::SkImage>, std::less<>> *images = nullptr;
  std::string key;

  [[nodiscard]] const skia::Sp<skia::SkImage> *operator()() const {
    if (!images || key.empty())
      return nullptr;
    auto it = images->find(key);
    return (it != images->end() && it->second) ? &it->second : nullptr;
  }
};

struct canvas_overlay_view {
  core::rich_text::syntax_palette_id syntax_palette =
      core::rich_text::syntax_palette_id::tokyo_night;
  std::string context_strip;
  bool pending_hitl = false;
  std::string pending_tool;
  std::string pending_risk;
  std::string keymap_label = "DEFAULT";
  bool voice_recording = false;
  std::string composer_ctx_banner;
  bool composer_ctx_is_edit = false;
  std::size_t timeline_scroll_offset = 0;
  std::size_t timeline_unread_below = 0;
  bool timeline_scrolled_up = false;
  std::string playing_voice_event_id;
  float voice_playhead = 0.0f;
  bool attach_tray_open = false;
  bool attach_e2ee = true;
  std::string staged_attach_summary;
  bool agent_run_active = false;
  std::string agent_run_hud;
  std::set<std::string, std::less<>> verified_senders;
  std::set<std::string, std::less<>> mismatched_senders;
  wm::rich_canvas::ui_experience_mode ui_mode = wm::rich_canvas::ui_experience_mode::pro;
  std::map<std::string, std::string, std::less<>> diff_card_status;
  // M354: Live sidebar quick filter (empty = all rooms).
  std::string sidebar_filter;
  // M369: draft text of the active room (restored by the Skia composer).
  std::string composer_draft;
};

struct quick_switcher_hit_view {
  std::string kind;
  std::string id;
  std::string title;
  std::string detail;
};

struct quick_switcher_view {
  bool visible = false;
  std::string query;
  std::string summary;
  std::vector<quick_switcher_hit_view> hits;
};

struct message_row_node : scene::Node {
  nodes::Box<> bubble{0u};
  nodes::Box<> quote_bar{0u};
  nodes::Box<> code_card{0u};
  nodes::Box<> media_card{0u};
  nodes::Box<> media_swatch{0u};
  nodes::Image<decoded_media_source> media_thumb{decoded_media_source{}, nodes::fit::cover{}};
  nodes::Text sender_line{"", 12.0f, 0u, true};
  nodes::Text trace_line{"", 11.5f, 0u, false};
  nodes::Text trace_detail{"", 11.0f, 0u, false};
  nodes::Text body_line{"", 14.0f, 0u, false};
  nodes::Text code_line{"", 11.5f, 0u, false};
  nodes::Text media_title{"", 12.0f, 0u, true};
  nodes::Text media_meta{"", 11.0f, 0u, false};
  nodes::Text meta_footer{"", 11.0f, 0u, false};
  label_button trace_toggle_btn{};
  label_button hitl_approve_btn{};
  label_button hitl_always_btn{};
  label_button hitl_deny_btn{};
  label_button code_copy_btn{};
  label_button code_pal_btn{};
  label_button media_btn{};
  label_button media_view_btn{};
  label_button react_btn{};
  label_button reply_btn{};
  label_button edit_btn{};
  label_button thread_btn{};
  label_button pin_btn{};
  label_button del_btn{};
  label_button spoiler_btn{};
  std::array<nodes::Box<>, 3> poll_bars = {nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u}};
  std::array<label_button, 3> poll_btns{};
  // M205-M206: Live Math, Markdown Table & MSC3246 12-Bar Voice Waveform Card.
  nodes::Box<> rich_card{0u};
  nodes::Box<> rich_accent{0u};
  nodes::Text rich_hdr{"", 11.0f, 0u, true};
  std::array<nodes::Text, 2> rich_lines = {
      nodes::Text{"", 11.5f, 0u, false},
      nodes::Text{"", 11.0f, 0u, false},
  };
  std::array<nodes::Box<>, 12> voice_bars = {
      nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u},
      nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u},
      nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u},
  };
  label_button voice_play_btn{};
  label_button link_open_btn{};
  // M350: Interactive Color-Coded Agent Diff Card directly inside Skia message_row_node.
  nodes::Box<> diff_card{0u};
  nodes::Box<> diff_accent{0u};
  nodes::Text diff_hdr{"", 11.0f, 0u, true};
  nodes::Text diff_line_0{"", 11.0f, 0u, false};
  nodes::Text diff_line_1{"", 11.0f, 0u, false};
  label_button diff_apply_btn{};
  label_button diff_rollback_btn{};

  message_row_node() {
    media_thumb.keepBox(true);
    sender_line.apply({.anchor = scene::anchor::kTopLeft, .x = 12.0f, .y = 6.0f});
    trace_line.apply({.anchor = scene::anchor::kTopLeft, .x = 12.0f, .y = 22.0f});
    trace_detail.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 38.0f});
    body_line.apply({.anchor = scene::anchor::kTopLeft, .x = 12.0f, .y = 24.0f});
    code_line.apply({.anchor = scene::anchor::kTopLeft, .x = 18.0f, .y = 48.0f});
    media_title.apply({.anchor = scene::anchor::kTopLeft, .x = 58.0f, .y = 50.0f});
    media_meta.apply({.anchor = scene::anchor::kTopLeft, .x = 58.0f, .y = 67.0f});
    meta_footer.apply({.anchor = scene::anchor::kTopLeft, .x = 12.0f, .y = 44.0f});
  }

  void sync(const theme::palette &pal, const core::timeline_event &ev,
            const canvas_overlay_view &canvas, bool show_inline_hitl,
            const std::map<std::string, std::string, std::less<>> &media_badges,
            const std::map<std::string, skia::Sp<skia::SkImage>, std::less<>> &decoded_images,
            float y, float width, app::request_queue *q, bool compact_continuation = false,
            std::string_view date_divider = {}, bool unread_divider_before = false) {
    const bool is_agent = (ev.kind == core::message_kind::agent_response);
    const bool has_trace = ev.agent_meta.has_value();
    const bool trace_expanded = has_trace && ev.agent_meta->thinking_expanded;
    const bool inline_hitl = has_trace && show_inline_hitl && canvas.pending_hitl;
    const bool has_footer = ev.reply_to.has_value() || !ev.reactions.empty();
    const bool is_quote = ev.body.starts_with("> ");
    const std::size_t fence = ev.body.find("```");
    const bool has_code = (fence != std::string::npos);
    const bool has_media = ev.attachment.has_value();
    const bool has_poll = ev.poll.has_value() && !ev.poll->choices.empty();
    const auto rich_vm = wm::rich_canvas::build_inline_rich_card(
        ev, canvas.playing_voice_event_id, canvas.voice_playhead);
    const auto link_vm = (rich_vm.kind == wm::rich_canvas::rich_inline_card_kind::none)
                             ? wm::rich_canvas::build_link_preview_card(ev)
                             : wm::rich_canvas::link_preview_card_view{};
    const bool has_rich =
        (rich_vm.kind != wm::rich_canvas::rich_inline_card_kind::none) || link_vm.valid;
    wm::rich_canvas::native_bubble_cell diff_probe;
    if (ev.kind != core::message_kind::redacted)
      wm::rich_canvas::extract_agent_diff_summary(ev.body, diff_probe);
    const bool has_diff = diff_probe.has_diff_card;
    const float poll_extra = has_poll ? 76.0f : 0.0f;
    const float rich_extra = has_rich ? 56.0f : 0.0f;
    const float diff_extra = has_diff ? 62.0f : 0.0f;
    const float trace_extra = (trace_expanded ? 18.0f : 0.0f) + (inline_hitl ? 26.0f : 0.0f);
    const float row_h = (has_trace ? 76.0f : 56.0f) + trace_extra + (has_code ? 26.0f : 0.0f) +
                        (has_media ? 48.0f : 0.0f) + poll_extra + rich_extra + diff_extra +
                        (has_footer ? 16.0f : 0.0f);
    const float margin = 12.0f;
    const float box_w = std::max(width - 2.0f * margin, 120.0f);

    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = margin,
                 .y = y,
                 .width = box_w,
                 .height = row_h,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});

    if (is_agent) {
      bubble.apply({.fill = true, .cornerRadius = 4.0f, .background = pal.canvas});
    } else {
      bubble.apply({.fill = true,
                    .cornerRadius = 10.0f,
                    .background = ev.outgoing ? pal.bubble_out : pal.bubble_in});
    }

    quote_bar.apply({.anchor = scene::anchor::kTopLeft,
                     .x = 6.0f,
                     .y = 24.0f,
                     .width = 3.0f,
                     .height = std::max(row_h - 30.0f, 18.0f),
                     .relativeSize = scene::axes::kNone,
                     .cornerRadius = 1.5f,
                     .background = pal.accent,
                     .visible = is_quote});

    const auto shield = wm::rich_canvas::classify_event_trust_shield(
        ev, canvas.verified_senders, canvas.mismatched_senders);
    const std::string_view shield_lbl = wm::rich_canvas::trust_shield_badge(shield);
    std::string header;
    if (!date_divider.empty())
      header += "[" + std::string(date_divider) + "] ";
    if (unread_divider_before)
      header += "[NEW] ";
    header += compact_continuation
                  ? ("  " + std::string(shield_lbl))
                  : (theme::sanitize_bidi_overrides(ev.sender_display_name) + " " +
                     std::string(shield_lbl));
    if (const std::string hhmm = wm::rich_canvas::format_hhmm_local(ev.origin_server_ts);
        !hhmm.empty()) {
      header += " " + hhmm;
    }
    if (!ev.edit_history.empty())
      header += " (edited)";
    if (ev.thread_root && !ev.thread_root->empty())
      header += " [THREAD]";
    if (const auto badge = wm::rich_canvas::format_delivery_badge(ev.delivery, ev.outgoing);
        !badge.empty()) {
      header += " " + std::string(badge);
    }
    sender_line.setText(header);
    const scene::Colour sender_col =
        (shield == wm::rich_canvas::message_trust_shield::key_mismatch)
            ? pal.highlight_bg
            : (ev.outgoing ? pal.accent : theme::mxid_color_for(ev.sender.value));
    sender_line.setColour(sender_col);

    const bool show_power_btns =
        (canvas.ui_mode != wm::rich_canvas::ui_experience_mode::clean);
    if (box_w >= 200.0f && !ev.id.empty()) {
      react_btn.sync(q, app::toggle_reaction{ev.room, ev.id, "+1"},
                     {.anchor = scene::anchor::kTopRight,
                      .origin = scene::anchor::kTopRight,
                      .x = -8.0f,
                      .y = 4.0f,
                      .width = 30.0f,
                      .height = 18.0f},
                     "+1", pal.surface_raised, pal.text_tertiary, 4.0f);
      if (box_w >= 290.0f && ev.kind != core::message_kind::redacted) {
        reply_btn.sync(q,
                       app::begin_reply_req{ev.room, ev.id, ev.sender_display_name, ev.body},
                       {.anchor = scene::anchor::kTopRight,
                        .origin = scene::anchor::kTopRight,
                        .x = -42.0f,
                        .y = 4.0f,
                        .width = 40.0f,
                        .height = 18.0f},
                       "Reply", pal.surface_raised, pal.accent, 4.0f);
      } else {
        reply_btn.setVisible(false);
      }
      if (show_power_btns && box_w >= 340.0f && ev.kind != core::message_kind::redacted) {
        thread_btn.sync(q, app::open_thread_req{ev.room, ev.id},
                        {.anchor = scene::anchor::kTopRight,
                         .origin = scene::anchor::kTopRight,
                         .x = -86.0f,
                         .y = 4.0f,
                         .width = 34.0f,
                         .height = 18.0f},
                        "Thr", pal.surface_raised, pal.text_secondary, 4.0f);
      } else {
        thread_btn.setVisible(false);
      }
      if (show_power_btns && box_w >= 390.0f && ev.kind != core::message_kind::redacted) {
        pin_btn.sync(q, app::toggle_pin_event_req{ev.room, ev.id},
                     {.anchor = scene::anchor::kTopRight,
                      .origin = scene::anchor::kTopRight,
                      .x = -124.0f,
                      .y = 4.0f,
                      .width = 30.0f,
                      .height = 18.0f},
                     "Pin", pal.surface_raised, pal.text_tertiary, 4.0f);
      } else {
        pin_btn.setVisible(false);
      }
      if (show_power_btns && box_w >= 435.0f && ev.outgoing && ev.kind != core::message_kind::redacted) {
        edit_btn.sync(q, app::begin_edit_req{ev.room, ev.id, ev.body},
                      {.anchor = scene::anchor::kTopRight,
                       .origin = scene::anchor::kTopRight,
                       .x = -158.0f,
                       .y = 4.0f,
                       .width = 34.0f,
                       .height = 18.0f},
                      "Edit", pal.surface_raised, pal.thought_green, 4.0f);
        if (box_w >= 490.0f) {
          del_btn.sync(q, app::redact_event_req{ev.room, ev.id},
                       {.anchor = scene::anchor::kTopRight,
                        .origin = scene::anchor::kTopRight,
                        .x = -196.0f,
                        .y = 4.0f,
                        .width = 30.0f,
                        .height = 18.0f},
                       "Del", pal.surface_raised, pal.highlight_bg, 4.0f);
        } else {
          del_btn.setVisible(false);
        }
      } else {
        edit_btn.setVisible(false);
        del_btn.setVisible(false);
      }
      if (ev.spoiler) {
        spoiler_btn.sync(q, app::toggle_spoiler_reveal{ev.room, ev.id},
                         {.anchor = scene::anchor::kTopRight,
                          .origin = scene::anchor::kTopRight,
                          .x = -196.0f,
                          .y = 4.0f,
                          .width = 52.0f,
                          .height = 18.0f},
                         ev.spoiler_revealed ? "Hide" : "Reveal", pal.surface_raised, pal.accent,
                         4.0f);
      } else {
        spoiler_btn.setVisible(false);
      }
    } else {
      react_btn.setVisible(false);
      reply_btn.setVisible(false);
      edit_btn.setVisible(false);
      thread_btn.setVisible(false);
      pin_btn.setVisible(false);
      del_btn.setVisible(false);
      spoiler_btn.setVisible(false);
    }

    const float body_x = is_quote ? 16.0f : 12.0f;
    if (has_trace) {
      const auto tcard = wm::rich_canvas::build_thinking_card(
          ev, !trace_expanded, inline_hitl, canvas.pending_tool, canvas.pending_risk,
          {0.0f, 0.0f, box_w, row_h});
      trace_line.setText(tcard.header_summary);
      trace_line.setColour(pal.thought_green);
      trace_line.setVisible(true);
      if (box_w >= 240.0f && !ev.id.empty()) {
        trace_toggle_btn.sync(q, app::toggle_trace_collapse{ev.room, ev.id},
                              {.anchor = scene::anchor::kTopRight,
                               .origin = scene::anchor::kTopRight,
                               .x = -42.0f,
                               .y = 20.0f,
                               .width = 50.0f,
                               .height = 18.0f},
                              trace_expanded ? "Fold" : "Trace", pal.surface_raised,
                              pal.thought_green, 4.0f);
      } else {
        trace_toggle_btn.setVisible(false);
      }
      if (trace_expanded) {
        std::string det = tcard.thinking_excerpt;
        if (!tcard.tool_lines.empty()) {
          if (!det.empty())
            det += " | ";
          det += tcard.tool_lines.front();
        }
        if (det.size() > 86u)
          det = det.substr(0, 83u) + "...";
        trace_detail.setText(det.empty() ? "No hidden reasoning excerpt." : det);
        trace_detail.setColour(pal.text_secondary);
        trace_detail.setVisible(true);
      } else {
        trace_detail.setVisible(false);
      }
      if (inline_hitl && box_w >= 240.0f) {
        const float hy = trace_expanded ? 56.0f : 38.0f;
        hitl_approve_btn.sync(q, app::approve_pending_tool{false},
                              {.anchor = scene::anchor::kTopLeft, .x = 12.0f, .y = hy, .width = 62.0f, .height = 20.0f},
                              "Approve", pal.thought_green, 0xFF000000u, 4.0f);
        hitl_always_btn.sync(q, app::approve_pending_tool{true},
                             {.anchor = scene::anchor::kTopLeft, .x = 80.0f, .y = hy, .width = 58.0f, .height = 20.0f},
                             "Always", pal.accent_fill, pal.on_accent, 4.0f);
        hitl_deny_btn.sync(q, app::deny_pending_tool{},
                           {.anchor = scene::anchor::kTopLeft, .x = 144.0f, .y = hy, .width = 52.0f, .height = 20.0f},
                           "Deny", pal.highlight_bg, 0xFFFFFFFFu, 4.0f);
      } else {
        hitl_approve_btn.setVisible(false);
        hitl_always_btn.setVisible(false);
        hitl_deny_btn.setVisible(false);
      }
      body_line.apply({.anchor = scene::anchor::kTopLeft, .x = body_x, .y = 40.0f + trace_extra});
    } else {
      trace_line.setVisible(false);
      trace_detail.setVisible(false);
      trace_toggle_btn.setVisible(false);
      hitl_approve_btn.setVisible(false);
      hitl_always_btn.setVisible(false);
      hitl_deny_btn.setVisible(false);
      body_line.apply({.anchor = scene::anchor::kTopLeft, .x = body_x, .y = 26.0f});
    }

    std::string text;
    if (ev.kind == core::message_kind::redacted) {
      text = "Message redacted";
    } else if (ev.spoiler && !ev.spoiler_revealed) {
      text = "[Spoiler" +
             (ev.spoiler_reason.empty()
                  ? std::string{}
                  : (" (" + theme::sanitize_bidi_overrides(ev.spoiler_reason) + ")")) +
             " - click Reveal]";
    } else {
      text = theme::sanitize_bidi_overrides(ev.body);
    }
    std::string code_snippet;
    if (has_code && ev.kind != core::message_kind::redacted) {
      const std::size_t nl = text.find('\n', fence);
      const std::size_t end_f = nl == std::string::npos ? std::string::npos : text.find("```", nl + 1);
      if (nl != std::string::npos) {
        code_snippet = text.substr(nl + 1, end_f == std::string::npos ? 80u : (end_f - nl - 1));
        for (char &ch : code_snippet)
          if (ch == '\n' || ch == '\r')
            ch = ' ';
        if (code_snippet.size() > 74)
          code_snippet = code_snippet.substr(0, 71) + "...";
      }
      text = fence > 0 ? text.substr(0, fence) : std::string("[Code Block]");
    }
    if (text.size() > 110)
      text = text.substr(0, 109) + "...";
    body_line.setText(text);
    body_line.setColour(ev.kind == core::message_kind::redacted ? pal.text_tertiary
                                                                : pal.text_primary);

    const float code_y = (has_trace ? 58.0f : 44.0f) + trace_extra;
    const auto code_model =
        (has_code && ev.kind != core::message_kind::redacted)
            ? wm::rich_canvas::build_code_block_card(ev.body, canvas.syntax_palette, box_w)
            : std::nullopt;
    if (code_model) {
      code_card.apply({.anchor = scene::anchor::kTopLeft,
                       .x = 12.0f,
                       .y = code_y,
                       .width = std::max(box_w - 24.0f, 80.0f),
                       .height = 22.0f,
                       .relativeSize = scene::axes::kNone,
                       .cornerRadius = 4.0f,
                       .background = code_model->bg_argb,
                       .visible = true});
      std::string preview = "[" + code_model->language + " | " + code_model->palette_name + "] " +
                            code_model->format_numbered_preview(2);
      if (preview.size() > 68u)
        preview = preview.substr(0, 65u) + "...";
      code_line.apply({.anchor = scene::anchor::kTopLeft, .x = 18.0f, .y = code_y + 4.0f});
      code_line.setText(preview);
      const std::uint32_t tok_col =
          (!code_model->lines.empty() && !code_model->lines.front().spans.empty())
              ? code_model->lines.front().spans.front().color_argb
              : pal.thought_green;
      code_line.setColour(tok_col);
      code_line.setVisible(true);
      if (box_w >= 260.0f) {
        code_copy_btn.sync(q, app::copy_code_block{code_model->raw_code},
                           {.anchor = scene::anchor::kTopRight,
                            .origin = scene::anchor::kTopRight,
                            .x = -16.0f,
                            .y = code_y + 2.0f,
                            .width = 42.0f,
                            .height = 18.0f},
                           "Copy", pal.surface_raised, pal.text_primary, 3.0f);
        code_pal_btn.sync(q, app::cycle_syntax_palette{},
                          {.anchor = scene::anchor::kTopRight,
                           .origin = scene::anchor::kTopRight,
                           .x = -62.0f,
                           .y = code_y + 2.0f,
                           .width = 34.0f,
                           .height = 18.0f},
                          "Pal", pal.surface_raised, pal.accent, 3.0f);
      } else {
        code_copy_btn.setVisible(false);
        code_pal_btn.setVisible(false);
      }
    } else if (has_code && !code_snippet.empty()) {
      code_card.apply({.anchor = scene::anchor::kTopLeft,
                       .x = 12.0f,
                       .y = code_y,
                       .width = std::max(box_w - 24.0f, 80.0f),
                       .height = 22.0f,
                       .relativeSize = scene::axes::kNone,
                       .cornerRadius = 4.0f,
                       .background = pal.toolbar,
                       .visible = true});
      code_line.apply({.anchor = scene::anchor::kTopLeft, .x = 18.0f, .y = code_y + 4.0f});
      code_line.setText(code_snippet);
      code_line.setColour(pal.thought_green);
      code_line.setVisible(true);
      code_copy_btn.setVisible(false);
      code_pal_btn.setVisible(false);
    } else {
      code_card.setVisible(false);
      code_line.setVisible(false);
      code_copy_btn.setVisible(false);
      code_pal_btn.setVisible(false);
    }

    const float media_y = code_y + (has_code ? 26.0f : 0.0f);
    if (has_media) {
      const auto &att = *ev.attachment;
      const auto bit = media_badges.find(att.mxc_url);
      const bool is_cached = (bit != media_badges.end());
      media_card.apply({.anchor = scene::anchor::kTopLeft,
                        .x = 12.0f,
                        .y = media_y,
                        .width = std::max(box_w - 24.0f, 110.0f),
                        .height = 42.0f,
                        .relativeSize = scene::axes::kNone,
                        .cornerRadius = 6.0f,
                        .background = pal.toolbar,
                        .visible = true});
      media_swatch.apply({.anchor = scene::anchor::kTopLeft,
                          .x = 18.0f,
                          .y = media_y + 6.0f,
                          .width = 30.0f,
                          .height = 30.0f,
                          .relativeSize = scene::axes::kNone,
                          .cornerRadius = 5.0f,
                          .background = att.encrypted ? pal.thought_green : pal.accent,
                          .visible = true});
      const bool has_raster = decoded_images.contains(att.mxc_url);
      if (has_raster) {
        if (media_thumb.source().key != att.mxc_url ||
            media_thumb.source().images != &decoded_images) {
          media_thumb.setSource(decoded_media_source{&decoded_images, att.mxc_url});
        }
        media_thumb.apply({.anchor = scene::anchor::kTopLeft,
                           .x = 18.0f,
                           .y = media_y + 6.0f,
                           .width = 30.0f,
                           .height = 30.0f,
                           .relativeSize = scene::axes::kNone,
                           .cornerRadius = 5.0f,
                           .visible = true});
      } else {
        media_thumb.setVisible(false);
      }
      std::string fname = att.filename.empty() ? att.mxc_url : att.filename;
      if (fname.size() > 38)
        fname = fname.substr(0, 35) + "...";
      media_title.apply({.anchor = scene::anchor::kTopLeft, .x = 56.0f, .y = media_y + 6.0f});
      media_title.setText(fname + (att.encrypted ? " [E2EE]" : ""));
      media_title.setColour(pal.text_primary);
      media_title.setVisible(true);

      std::string meta = is_cached ? bit->second
                                   : (att.mimetype.empty() ? std::string("Matrix media") : att.mimetype);
      if (!is_cached && att.width > 0 && att.height > 0)
        meta += " " + std::to_string(att.width) + "x" + std::to_string(att.height);
      if (meta.size() > 46)
        meta = meta.substr(0, 43) + "...";
      media_meta.apply({.anchor = scene::anchor::kTopLeft, .x = 56.0f, .y = media_y + 23.0f});
      media_meta.setText(meta);
      media_meta.setColour(is_cached ? pal.thought_green : pal.text_secondary);
      media_meta.setVisible(true);

      if (box_w >= 220.0f) {
        media_btn.sync(q,
                       app::fetch_media_attachment{ev.room, ev.id.value, att.mxc_url, att.filename,
                                                   att.mimetype, att.encrypted_file_json},
                       {.anchor = scene::anchor::kTopRight,
                        .origin = scene::anchor::kTopRight,
                        .x = -18.0f,
                        .y = media_y + 9.0f,
                        .width = 62.0f,
                        .height = 24.0f},
                       is_cached ? "Cached" : (att.encrypted ? "Decrypt" : "Fetch"),
                       is_cached ? pal.surface_raised : pal.accent_fill,
                       is_cached ? pal.thought_green : pal.on_accent, 4.0f);
        if (box_w >= 280.0f) {
          media_view_btn.sync(q, app::open_media_lightbox_req{ev.id.value},
                              {.anchor = scene::anchor::kTopRight,
                               .origin = scene::anchor::kTopRight,
                               .x = -86.0f,
                               .y = media_y + 9.0f,
                               .width = 48.0f,
                               .height = 24.0f},
                              "View", pal.toolbar, pal.accent, 4.0f);
        } else {
          media_view_btn.setVisible(false);
        }
      } else {
        media_btn.setVisible(false);
        media_view_btn.setVisible(false);
      }
    } else {
      media_card.setVisible(false);
      media_swatch.setVisible(false);
      media_thumb.setVisible(false);
      media_title.setVisible(false);
      media_meta.setVisible(false);
      media_btn.setVisible(false);
      media_view_btn.setVisible(false);
    }

    // M199: Interactive MSC3381 Poll Option Bars & One-Click Vote Buttons.
    const float poll_y = media_y + (has_media ? 48.0f : 0.0f);
    if (has_poll) {
      const auto counts = ev.poll->tally();
      const std::size_t total_votes = ev.poll->votes.size();
      const float max_bar_w = std::max(box_w - 28.0f, 80.0f);
      for (std::size_t pi = 0; pi < 3u; ++pi) {
        if (pi < ev.poll->choices.size()) {
          const auto &[aid, alabel] = ev.poll->choices[pi];
          const auto cit = counts.find(aid);
          const std::size_t vc = (cit != counts.end()) ? cit->second : 0u;
          const int pct =
              total_votes > 0u ? static_cast<int>((vc * 100u) / total_votes) : 0;
          const float py = poll_y + static_cast<float>(pi) * 24.0f;
          const float fill_w =
              std::max(6.0f, max_bar_w * (static_cast<float>(pct) / 100.0f));
          poll_bars[pi].apply({.anchor = scene::anchor::kTopLeft,
                               .x = 12.0f,
                               .y = py,
                               .width = fill_w,
                               .height = 20.0f,
                               .relativeSize = scene::axes::kNone,
                               .cornerRadius = 4.0f,
                               .background = pal.surface_raised,
                               .visible = true});
          std::string lbl = alabel;
          if (lbl.size() > 34u)
            lbl = lbl.substr(0, 31u) + "...";
          lbl += " (" + std::to_string(vc) + " / " + std::to_string(pct) + "%)";
          poll_btns[pi].sync(q, app::vote_poll_req{ev.room, ev.id, aid},
                             {.anchor = scene::anchor::kTopLeft,
                              .x = 12.0f,
                              .y = py,
                              .width = max_bar_w,
                              .height = 20.0f},
                             lbl, 0x00000000u,
                             ev.poll->closed ? pal.text_tertiary : pal.accent, 4.0f);
        } else {
          poll_bars[pi].setVisible(false);
          poll_btns[pi].setVisible(false);
        }
      }
    } else {
      for (auto &pb : poll_bars)
        pb.setVisible(false);
      for (auto &pb : poll_btns)
        pb.setVisible(false);
    }

    // M205-M206 & M230: Inline MSC2191 Math, Markdown Table, MSC3246 Voice Waveform, or MSC4095 Link Card.
    const float rich_y = poll_y + poll_extra;
    if (has_rich) {
      const bool is_link_card =
          (rich_vm.kind == wm::rich_canvas::rich_inline_card_kind::none) && link_vm.valid;
      rich_card.apply({.anchor = scene::anchor::kTopLeft,
                       .x = 12.0f,
                       .y = rich_y,
                       .width = std::max(box_w - 24.0f, 110.0f),
                       .height = 50.0f,
                       .relativeSize = scene::axes::kNone,
                       .cornerRadius = 6.0f,
                       .background = pal.toolbar,
                       .visible = true});
      rich_accent.apply({.anchor = scene::anchor::kTopLeft,
                         .x = 12.0f,
                         .y = rich_y + 4.0f,
                         .width = 3.0f,
                         .height = 42.0f,
                         .relativeSize = scene::axes::kNone,
                         .cornerRadius = 1.5f,
                         .background =
                             (rich_vm.kind == wm::rich_canvas::rich_inline_card_kind::voice_waveform ||
                              (is_link_card && link_vm.embedded_encrypted))
                                 ? pal.thought_green
                                 : pal.accent,
                         .visible = true});
      rich_hdr.apply({.anchor = scene::anchor::kTopLeft, .x = 22.0f, .y = rich_y + 4.0f, .visible = true});
      rich_hdr.setText(is_link_card ? (link_vm.badge + " " + link_vm.site_name) : rich_vm.header);
      rich_hdr.setColour(is_link_card && link_vm.embedded_encrypted ? pal.thought_green : pal.accent);
      if (is_link_card) {
        voice_play_btn.setVisible(false);
        for (auto &vb : voice_bars)
          vb.setVisible(false);
        rich_lines[0].apply({.anchor = scene::anchor::kTopLeft, .x = 22.0f, .y = rich_y + 19.0f, .visible = true});
        rich_lines[0].setText(link_vm.title);
        rich_lines[0].setColour(pal.text_primary);
        rich_lines[1].apply({.anchor = scene::anchor::kTopLeft, .x = 22.0f, .y = rich_y + 34.0f, .visible = true});
        rich_lines[1].setText(link_vm.description);
        rich_lines[1].setColour(pal.text_secondary);
        if (box_w >= 240.0f && !link_vm.url.empty()) {
          link_open_btn.sync(q, app::browser_open_url{link_vm.url},
                             {.anchor = scene::anchor::kTopRight,
                              .origin = scene::anchor::kTopRight,
                              .x = -18.0f,
                              .y = rich_y + 14.0f,
                              .width = 52.0f,
                              .height = 22.0f},
                             "Open", pal.accent_fill, pal.on_accent, 4.0f);
        } else {
          link_open_btn.setVisible(false);
        }
      } else if (rich_vm.kind == wm::rich_canvas::rich_inline_card_kind::voice_waveform) {
        link_open_btn.setVisible(false);
        rich_lines[0].setVisible(false);
        rich_lines[1].setVisible(false);
        voice_play_btn.sync(q, app::toggle_voice_play_req{ev.id},
                            {.anchor = scene::anchor::kTopLeft,
                             .x = 22.0f,
                             .y = rich_y + 22.0f,
                             .width = 48.0f,
                             .height = 22.0f},
                            rich_vm.playing ? "Stop" : "Play",
                            rich_vm.playing ? pal.accent_fill : pal.surface_raised,
                            rich_vm.playing ? pal.on_accent : pal.thought_green, 4.0f);
        for (std::size_t vi = 0; vi < 12u; ++vi) {
          const float bh = std::clamp(rich_vm.waveform_12[vi] * 22.0f, 4.0f, 22.0f);
          const float pos_ratio = static_cast<float>(vi) / 12.0f;
          const bool past = rich_vm.playing && pos_ratio <= rich_vm.playhead;
          voice_bars[vi].apply({.anchor = scene::anchor::kTopLeft,
                                .x = 78.0f + static_cast<float>(vi) * 10.0f,
                                .y = rich_y + 44.0f - bh,
                                .width = 6.0f,
                                .height = bh,
                                .relativeSize = scene::axes::kNone,
                                .cornerRadius = 2.0f,
                                .background = past ? pal.accent : pal.thought_green,
                                .visible = true});
        }
      } else {
        link_open_btn.setVisible(false);
        voice_play_btn.setVisible(false);
        for (auto &vb : voice_bars)
          vb.setVisible(false);
        for (std::size_t li = 0; li < 2u; ++li) {
          if (li < rich_vm.lines.size()) {
            std::string ln = rich_vm.lines[li];
            if (ln.size() > 70u)
              ln = ln.substr(0, 67u) + "...";
            rich_lines[li].apply({.anchor = scene::anchor::kTopLeft,
                                  .x = 22.0f,
                                  .y = rich_y + 19.0f + static_cast<float>(li) * 15.0f,
                                  .visible = true});
            rich_lines[li].setText(ln);
            rich_lines[li].setColour(li == 0u ? pal.text_primary : pal.text_secondary);
          } else {
            rich_lines[li].setVisible(false);
          }
        }
      }
    } else {
      rich_card.setVisible(false);
      rich_accent.setVisible(false);
      rich_hdr.setVisible(false);
      rich_lines[0].setVisible(false);
      rich_lines[1].setVisible(false);
      voice_play_btn.setVisible(false);
      link_open_btn.setVisible(false);
      for (auto &vb : voice_bars)
        vb.setVisible(false);
    }

    // M350: Interactive Color-Coded Unified Diff Card inside Skia Bubble (Apply / Rollback).
    const float diff_y = rich_y + rich_extra;
    if (has_diff) {
      std::string dst = "pending";
      if (auto dit = canvas.diff_card_status.find(ev.id.value); dit != canvas.diff_card_status.end())
        dst = dit->second;
      const bool blocked = (dst == "blocked");
      diff_card.apply({.anchor = scene::anchor::kTopLeft,
                       .x = 12.0f,
                       .y = diff_y,
                       .width = std::max(box_w - 24.0f, 130.0f),
                       .height = 56.0f,
                       .relativeSize = scene::axes::kNone,
                       .cornerRadius = 6.0f,
                       .background = pal.toolbar,
                       .visible = true});
      diff_accent.apply({.anchor = scene::anchor::kTopLeft,
                         .x = 12.0f,
                         .y = diff_y + 4.0f,
                         .width = 3.0f,
                         .height = 48.0f,
                         .relativeSize = scene::axes::kNone,
                         .cornerRadius = 1.5f,
                         .background = blocked ? pal.highlight_bg : pal.thought_green,
                         .visible = true});
      diff_hdr.apply({.anchor = scene::anchor::kTopLeft, .x = 22.0f, .y = diff_y + 4.0f, .visible = true});
      diff_hdr.setText("Patch " + diff_probe.diff_file_path + " +" +
                       std::to_string(diff_probe.diff_added_lines) + "/-" +
                       std::to_string(diff_probe.diff_removed_lines) + " [" + dst + "]");
      diff_hdr.setColour(blocked ? pal.highlight_bg : pal.thought_green);

      if (!diff_probe.diff_lines.empty()) {
        std::string l0 = diff_probe.diff_lines[0];
        if (l0.size() > 64u) l0 = l0.substr(0, 61u) + "...";
        diff_line_0.apply({.anchor = scene::anchor::kTopLeft, .x = 22.0f, .y = diff_y + 20.0f, .visible = true});
        diff_line_0.setText(l0);
        diff_line_0.setColour((!l0.empty() && l0[0] == '+') ? pal.thought_green
                              : ((!l0.empty() && l0[0] == '-') ? pal.highlight_bg : pal.text_secondary));
      } else {
        diff_line_0.setVisible(false);
      }
      if (diff_probe.diff_lines.size() > 1u) {
        std::string l1 = diff_probe.diff_lines[1];
        if (l1.size() > 64u) l1 = l1.substr(0, 61u) + "...";
        diff_line_1.apply({.anchor = scene::anchor::kTopLeft, .x = 22.0f, .y = diff_y + 36.0f, .visible = true});
        diff_line_1.setText(l1);
        diff_line_1.setColour((!l1.empty() && l1[0] == '+') ? pal.thought_green
                              : ((!l1.empty() && l1[0] == '-') ? pal.highlight_bg : pal.text_secondary));
      } else {
        diff_line_1.setVisible(false);
      }
      if (box_w >= 260.0f) {
        diff_apply_btn.sync(q, app::bubble_apply_diff_req{ev.id, ev.body, false},
                            {.anchor = scene::anchor::kTopRight,
                             .origin = scene::anchor::kTopRight,
                             .x = -80.0f,
                             .y = diff_y + 4.0f,
                             .width = 52.0f,
                             .height = 18.0f},
                            "Apply", pal.accent_fill, pal.on_accent, 4.0f);
        diff_rollback_btn.sync(q, app::bubble_apply_diff_req{ev.id, ev.body, true},
                               {.anchor = scene::anchor::kTopRight,
                                .origin = scene::anchor::kTopRight,
                                .x = -18.0f,
                                .y = diff_y + 4.0f,
                                .width = 56.0f,
                                .height = 18.0f},
                               "Revert", pal.surface_raised, pal.text_secondary, 4.0f);
      } else {
        diff_apply_btn.setVisible(false);
        diff_rollback_btn.setVisible(false);
      }
    } else {
      diff_card.setVisible(false);
      diff_accent.setVisible(false);
      diff_hdr.setVisible(false);
      diff_line_0.setVisible(false);
      diff_line_1.setVisible(false);
      diff_apply_btn.setVisible(false);
      diff_rollback_btn.setVisible(false);
    }

    if (has_footer) {
      std::string foot;
      if (ev.reply_to)
        foot += "Reply to " + ev.reply_to->value;
      for (const auto &rx : ev.reactions) {
        if (!foot.empty())
          foot += "  ";
        foot += "[" + rx.key + " x" + std::to_string(rx.senders.size()) + "]";
      }
      meta_footer.apply({.anchor = scene::anchor::kTopLeft,
                         .x = 12.0f,
                         .y = (has_trace ? 60.0f : 46.0f) + trace_extra + (has_code ? 26.0f : 0.0f) +
                              (has_media ? 48.0f : 0.0f) + poll_extra + rich_extra + diff_extra});
      meta_footer.setText(foot);
      meta_footer.setColour(pal.accent);
      meta_footer.setVisible(true);
    } else {
      meta_footer.setVisible(false);
    }
  }

  void hide() { this->setVisible(false); }

  void forEachChild(auto &&f) {
    f(bubble);
    f(quote_bar);
    f(code_card);
    f(media_card);
    f(media_swatch);
    f(media_thumb);
    f(sender_line);
    f(trace_line);
    f(trace_detail);
    f(body_line);
    f(code_line);
    f(media_title);
    f(media_meta);
    f(meta_footer);
    f(trace_toggle_btn);
    f(hitl_approve_btn);
    f(hitl_always_btn);
    f(hitl_deny_btn);
    f(code_copy_btn);
    f(code_pal_btn);
    f(media_btn);
    f(media_view_btn);
    f(react_btn);
    f(reply_btn);
    f(edit_btn);
    f(thread_btn);
    f(pin_btn);
    f(del_btn);
    f(spoiler_btn);
    for (auto &pb : poll_bars)
      f(pb);
    for (auto &pb : poll_btns)
      f(pb);
    f(rich_card);
    f(rich_accent);
    f(rich_hdr);
    for (auto &rl : rich_lines)
      f(rl);
    for (auto &vb : voice_bars)
      f(vb);
    f(voice_play_btn);
    f(link_open_btn);
    f(diff_card);
    f(diff_accent);
    f(diff_hdr);
    f(diff_line_0);
    f(diff_line_1);
    f(diff_apply_btn);
    f(diff_rollback_btn);
  }
};

struct composer_sink {
  app::request_queue *queue = nullptr;
  core::room_id room;
  bool submitted = false;
  std::optional<std::string> pending_text;
};

struct autocomplete_pill : scene::Node {
  nodes::Box<> pill{0u};
  nodes::Text label{"", 11.5f, 0u, true};
  std::shared_ptr<composer_sink> sink;
  std::string completed_text;

  autocomplete_pill() {
    pill.apply({.fill = true, .cornerRadius = 6.0f});
    label.apply({.anchor = scene::anchor::kCentreLeft,
                 .origin = scene::anchor::kCentreLeft,
                 .x = 8.0f});
  }

  [[nodiscard]] bool acceptsInput() const { return true; }
  [[nodiscard]] bool hoverChangesAppearance() const { return true; }
  [[nodiscard]] bool onClick(float, float) {
    if (sink && !completed_text.empty())
      sink->pending_text = completed_text;
    return true;
  }

  void sync(std::shared_ptr<composer_sink> s, std::string text, std::string full_completed,
            const scene::Spec &where, scene::Colour bg, scene::Colour fg) {
    sink = std::move(s);
    completed_text = std::move(full_completed);
    this->apply(where);
    pill.setColour(bg);
    label.setText(std::move(text));
    label.setColour(fg);
    this->setVisible(true);
  }

  void forEachChild(auto &&f) {
    f(pill);
    f(label);
  }
};

struct composer_submit {
  std::shared_ptr<composer_sink> sink;
  void operator()(std::string_view text) const {
    if (!sink || !sink->queue || sink->room.empty())
      return;
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos)
      return;
    sink->queue->push(app::send_message{sink->room, std::string(text)});
    sink->submitted = true;
  }
};

struct composer_send_button : scene::Node {
  nodes::Icon glyph{icons::send(), 0u};
  std::shared_ptr<composer_sink> sink;
  std::string draft_text;

  composer_send_button() {
    glyph.apply({.anchor = scene::anchor::kCentre,
                 .origin = scene::anchor::kCentre,
                 .width = 16.0f,
                 .height = 16.0f});
  }

  [[nodiscard]] bool acceptsInput() const { return true; }
  [[nodiscard]] bool onClick(float, float) {
    if (!sink || !sink->queue || sink->room.empty())
      return true;
    const auto first = draft_text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos)
      return true;
    sink->queue->push(app::send_message{sink->room, draft_text});
    sink->submitted = true;
    return true;
  }

  void sync(std::shared_ptr<composer_sink> s, std::string text, const scene::Spec &where,
            scene::Colour fg) {
    sink = std::move(s);
    draft_text = std::move(text);
    this->apply(where);
    glyph.setColour(fg);
    this->setVisible(true);
  }

  void forEachChild(auto &&f) { f(glyph); }
};

// Voyage Classic Flat Composer (divider above, bare '+', flat text input, plain send plane).
struct classic_composer : scene::Node {
  nodes::Box<> bg{0u};
  nodes::Box<> top_divider{0u};
  icon_button attach_btn{icons::plus()};
  std::shared_ptr<composer_sink> sink = std::make_shared<composer_sink>();
  widgets::TextArea<composer_submit> input{widgets::Theme{}, "Message or /help...",
                                           composer_submit{sink}};
  nodes::Icon meter_ring{icons::context_ring(0.0f, 0u, 0u), 0u};
  nodes::Text context_strip{"", 10.5f, 0u, false};
  label_button emoji_btn{};
  // M372: MSC2545 sticker picker button (sends a starter sticker on click in Skia).
  label_button sticker_btn{};
  composer_send_button send_btn{};
  std::array<autocomplete_pill, 4> ac_pills{};
  core::room_id draft_room{};
  std::string last_draft_pushed;
  // M198: Voyage Compact Reply / Edit Context Strip above composer.
  nodes::Box<> ctx_bg{0u};
  nodes::Box<> ctx_bar{0u};
  nodes::Text ctx_label{"", 11.5f, 0u, false};
  label_button ctx_cancel_btn{};
  label_button ctx_send_files_btn{};
  // M209-M210: Live Attachment Staging Popover & Live Draft Preview Strip.
  nodes::Box<> attach_bg{0u};
  label_button attach_img_btn{};
  label_button attach_voice_btn{};
  label_button attach_e2ee_btn{};
  label_button attach_clear_btn{};
  nodes::Text draft_preview_lbl{"", 10.5f, 0u, false};

  classic_composer() {
    bg.apply({.fill = true});
    top_divider.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 1.0f});
    input.setSingleLine(true);
    meter_ring.apply({.anchor = scene::anchor::kCentreRight,
                      .origin = scene::anchor::kCentreRight,
                      .x = -50.0f,
                      .width = 18.0f,
                      .height = 18.0f});
    context_strip.apply({.anchor = scene::anchor::kTopRight,
                         .origin = scene::anchor::kTopRight,
                         .x = -74.0f,
                         .y = 4.0f});
  }

  void sync(const theme::palette &pal, const core::chat_store &store,
            const core::room_summary *room, const canvas_overlay_view &canvas,
            const std::map<std::string, std::string, std::less<>> &custom_emoji, float x, float y,
            float w, app::request_queue *q) {
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = w,
                 .height = 50.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    bg.setColour(pal.composer_bg);
    top_divider.setColour(pal.divider);

    sink->queue = q;
    sink->room = room ? room->id : core::room_id{};
    if (sink->submitted) {
      sink->submitted = false;
      input.setText("");
    }
    if (sink->pending_text) {
      input.setText(*sink->pending_text);
      sink->pending_text.reset();
    }
    if (room && !(sink->room == draft_room)) {
      input.setText(canvas.composer_draft);
      draft_room = sink->room;
      last_draft_pushed = canvas.composer_draft;
    }

    attach_btn.sync(q, app::toggle_attach_tray{},
                    {.anchor = scene::anchor::kCentreLeft,
                     .origin = scene::anchor::kCentreLeft,
                     .x = 8.0f,
                     .width = 32.0f,
                     .height = 32.0f},
                    0u, canvas.attach_tray_open ? pal.thought_green : pal.accent);

    widgets::Theme wt{};
    wt.fSurface = pal.composer_bg;
    wt.fText = pal.text_primary;
    wt.fTextDim = pal.text_tertiary;
    wt.fAccent = pal.accent;
    input.setTheme(wt);
    input.apply({.anchor = scene::anchor::kCentreLeft,
                 .origin = scene::anchor::kCentreLeft,
                 .x = 46.0f,
                 .width = std::max(w - 186.0f, 60.0f),
                 .height = 36.0f});

    const bool is_agent = room && room->protocol == core::protocol_kind::agent;
    meter_ring.setVisible(is_agent);
    if (is_agent && room->context_limit_tokens > 0) {
      const float ratio = static_cast<float>(room->context_used_tokens) /
                          static_cast<float>(room->context_limit_tokens);
      meter_ring.setShape(icons::context_ring(ratio, pal.divider, pal.accent));
      meter_ring.setColour(pal.accent);
    }
    if (is_agent && !canvas.context_strip.empty() && w >= 420.0f) {
      context_strip.setText(canvas.context_strip);
      context_strip.setColour(pal.text_tertiary);
      context_strip.setVisible(true);
    } else {
      context_strip.setVisible(false);
    }

    const std::string cur_txt(input.plainText());
    if (room && q && cur_txt != last_draft_pushed) {
      q->push(app::store_composer_draft{sink->room, cur_txt});
      last_draft_pushed = cur_txt;
    }
    emoji_btn.sync(q, app::toggle_emoji_picker{},
                   {.anchor = scene::anchor::kCentreRight,
                    .origin = scene::anchor::kCentreRight,
                    .x = -46.0f,
                    .width = 28.0f,
                    .height = 28.0f},
                   ":)", pal.surface_raised, pal.accent, 6.0f);
    sticker_btn.sync(q, app::toggle_sticker_picker{},
                     {.anchor = scene::anchor::kCentreRight,
                      .origin = scene::anchor::kCentreRight,
                      .x = -78.0f,
                      .width = 30.0f,
                      .height = 28.0f},
                     "Stk", pal.surface_raised, pal.thought_green, 6.0f);
    send_btn.sync(sink, cur_txt,
                  {.anchor = scene::anchor::kCentreRight,
                   .origin = scene::anchor::kCentreRight,
                   .x = -8.0f,
                   .width = 34.0f,
                   .height = 34.0f},
                  pal.accent);

    const core::room_id *active_rid = room ? &room->id : nullptr;
    const auto ac =
        core::autocomplete::complete_composer_input(cur_txt, store, active_rid, custom_emoji, 4);
    const bool has_ctx = !canvas.composer_ctx_banner.empty() || !canvas.staged_attach_summary.empty();
    const bool showing_att_summary =
        canvas.composer_ctx_banner.empty() && !canvas.staged_attach_summary.empty();
    if (has_ctx) {
      ctx_bg.apply({.anchor = scene::anchor::kTopLeft,
                    .x = 0.0f,
                    .y = -28.0f,
                    .width = w,
                    .height = 28.0f,
                    .relativeSize = scene::axes::kNone,
                    .background = pal.surface_raised,
                    .visible = true});
      ctx_bar.apply({.anchor = scene::anchor::kTopLeft,
                     .x = 8.0f,
                     .y = -24.0f,
                     .width = 3.0f,
                     .height = 20.0f,
                     .relativeSize = scene::axes::kNone,
                     .cornerRadius = 1.5f,
                     .background = (canvas.composer_ctx_is_edit || showing_att_summary)
                                       ? pal.thought_green
                                       : pal.accent,
                     .visible = true});
      ctx_label.apply({.anchor = scene::anchor::kTopLeft, .x = 18.0f, .y = -21.0f, .visible = true});
      ctx_label.setText(showing_att_summary ? canvas.staged_attach_summary
                                            : canvas.composer_ctx_banner);
      ctx_label.setColour((canvas.composer_ctx_is_edit || showing_att_summary) ? pal.thought_green
                                                                               : pal.accent);
      if (showing_att_summary) {
        ctx_send_files_btn.sync(q, app::send_staged_attachments_req{},
                                {.anchor = scene::anchor::kTopRight,
                                 .origin = scene::anchor::kTopRight,
                                 .x = -70.0f,
                                 .y = -25.0f,
                                 .width = 76.0f,
                                 .height = 22.0f},
                                "Send Files", pal.thought_green, 0xFF000000u, 4.0f);
        ctx_cancel_btn.sync(q, app::clear_attachments_req{},
                            {.anchor = scene::anchor::kTopRight,
                             .origin = scene::anchor::kTopRight,
                             .x = -8.0f,
                             .y = -25.0f,
                             .width = 56.0f,
                             .height = 22.0f},
                            "Clear", pal.toolbar, pal.text_secondary, 4.0f);
      } else {
        ctx_send_files_btn.setVisible(false);
        ctx_cancel_btn.sync(q, app::cancel_composer_context{},
                            {.anchor = scene::anchor::kTopRight,
                             .origin = scene::anchor::kTopRight,
                             .x = -8.0f,
                             .y = -25.0f,
                             .width = 56.0f,
                             .height = 22.0f},
                            "Cancel", pal.toolbar, pal.text_secondary, 4.0f);
      }
    } else {
      ctx_bg.setVisible(false);
      ctx_bar.setVisible(false);
      ctx_label.setVisible(false);
      ctx_cancel_btn.setVisible(false);
      ctx_send_files_btn.setVisible(false);
    }

    // M209-M210: Interactive `+` Attachment Tray Popover & Real-Time Markdown Draft Badge.
    if (canvas.attach_tray_open) {
      const float ty = has_ctx ? -64.0f : -36.0f;
      attach_bg.apply({.anchor = scene::anchor::kTopLeft,
                       .x = 8.0f,
                       .y = ty,
                       .width = std::min(340.0f, std::max(240.0f, w - 16.0f)),
                       .height = 30.0f,
                       .relativeSize = scene::axes::kNone,
                       .cornerRadius = 6.0f,
                       .background = pal.surface_raised,
                       .visible = true});
      attach_img_btn.sync(q, app::stage_attachment_req{"photo_blurhash.png", 48200u},
                          {.anchor = scene::anchor::kTopLeft, .x = 14.0f, .y = ty + 4.0f, .width = 72.0f, .height = 22.0f},
                          "+ Image", pal.toolbar, pal.accent, 4.0f);
      attach_voice_btn.sync(q, app::stage_attachment_req{"voice_note.ogg", 16400u},
                            {.anchor = scene::anchor::kTopLeft, .x = 92.0f, .y = ty + 4.0f, .width = 72.0f, .height = 22.0f},
                            "+ Voice", pal.toolbar, pal.thought_green, 4.0f);
      attach_e2ee_btn.sync(q, app::toggle_attachment_e2ee{},
                           {.anchor = scene::anchor::kTopLeft, .x = 170.0f, .y = ty + 4.0f, .width = 78.0f, .height = 22.0f},
                           canvas.attach_e2ee ? "E2EE:ON" : "E2EE:OFF",
                           canvas.attach_e2ee ? pal.thought_green : pal.toolbar,
                           canvas.attach_e2ee ? 0xFF000000u : pal.text_secondary, 4.0f);
      attach_clear_btn.sync(q, app::cycle_harness{},
                            {.anchor = scene::anchor::kTopLeft, .x = 254.0f, .y = ty + 4.0f, .width = 76.0f, .height = 22.0f},
                            "Harness", pal.toolbar, pal.text_primary, 4.0f);
    } else {
      attach_bg.setVisible(false);
      attach_img_btn.setVisible(false);
      attach_voice_btn.setVisible(false);
      attach_e2ee_btn.setVisible(false);
      attach_clear_btn.setVisible(false);
    }

    const auto md_prev = wm::rich_canvas::analyze_markdown_draft(cur_txt);
    if (!cur_txt.empty() && !md_prev.badge_strip.empty() && w >= 320.0f) {
      draft_preview_lbl.apply({.anchor = scene::anchor::kBottomRight,
                               .origin = scene::anchor::kBottomRight,
                               .x = -80.0f,
                               .y = -3.0f,
                               .visible = true});
      draft_preview_lbl.setText(md_prev.badge_strip);
      draft_preview_lbl.setColour(md_prev.has_secret_warning ? pal.highlight_bg : pal.text_tertiary);
    } else {
      draft_preview_lbl.setVisible(false);
    }
    const float ac_y = has_ctx ? -58.0f : -30.0f;
    if (is_agent && cur_txt.empty()) {
      // M358: one-tap coding prompt pills for an empty Agent draft.
      struct agent_prompt {
        std::string_view label;
        std::string_view text;
      };
      static constexpr agent_prompt kAgentPrompts[4] = {
          {"Fix", "Find and fix the bug in this workspace. Explain the root cause first, then apply "
                  "the minimal patch as a unified diff."},
          {"Tests", "Write focused unit tests for the module I describe next, then run them and "
                    "report the result."},
          {"Review", "Review my changes like a senior reviewer: correctness, edge cases, security, "
                     "and style."},
          {"Explain", "Explain this diff line by line: what changed, why it matters, and what "
                      "could break."},
      };
      float ppx = 46.0f;
      for (std::size_t i = 0; i < ac_pills.size(); ++i) {
        if (i < 4u && ppx + 90.0f < w) {
          const float pw =
              std::clamp(static_cast<float>(kAgentPrompts[i].label.size()) * 8.0f + 20.0f, 54.0f,
                         110.0f);
          ac_pills[i].sync(sink, std::string(kAgentPrompts[i].label),
                           std::string(kAgentPrompts[i].text),
                           {.anchor = scene::anchor::kTopLeft,
                            .x = ppx,
                            .y = ac_y,
                            .width = pw,
                            .height = 24.0f},
                           pal.surface_raised, pal.accent);
          ppx += pw + 6.0f;
        } else {
          ac_pills[i].setVisible(false);
        }
      }
    } else {
    float px = 46.0f;
    for (std::size_t i = 0; i < ac_pills.size(); ++i) {
      if (i < ac.items.size() && px + 110.0f < w) {
        std::string lbl = ac.items[i].insert_text;
        if (lbl.size() > 16u)
          lbl = lbl.substr(0, 14u) + "..";
        const float pw = std::clamp(static_cast<float>(lbl.size()) * 7.5f + 18.0f, 54.0f, 148.0f);
        ac_pills[i].sync(sink, std::move(lbl),
                         core::autocomplete::apply_completion(cur_txt, ac, i),
                         {.anchor = scene::anchor::kTopLeft,
                          .x = px,
                          .y = ac_y,
                          .width = pw,
                          .height = 24.0f},
                         pal.surface_raised, pal.accent);
        px += pw + 6.0f;
      } else {
        ac_pills[i].setVisible(false);
      }
    }
    }
  }

  void forEachChild(auto &&f) {
    f(bg);
    f(top_divider);
    f(attach_btn);
    f(input);
    f(meter_ring);
    f(context_strip);
    f(emoji_btn);
    f(sticker_btn);
    f(send_btn);
    for (auto &p : ac_pills)
      f(p);
    f(ctx_bg);
    f(ctx_bar);
    f(ctx_label);
    f(ctx_cancel_btn);
    f(ctx_send_files_btn);
    f(attach_bg);
    f(attach_img_btn);
    f(attach_voice_btn);
    f(attach_e2ee_btn);
    f(attach_clear_btn);
    f(draft_preview_lbl);
  }
};

// Snapshot passed from controller to render the compiled-in Progressive Radio applet.
struct radio_view {
  std::string station_name;
  std::string stream_meta;
  std::string state_label;
  std::string now_playing;
  int volume_pct = 75;
  bool playing = false;
  bool favorite = false;
  bool muted = false;
  std::string eq_preset = "flat";
  std::array<double, 5> eq_gains_db{0.0, 0.0, 0.0, 0.0, 0.0};
  std::array<float, 16> spectrum_16{};
};

// Snapshot passed from controller to render the compiled-in Progressive Browser slot.
struct browser_view {
  std::string url;
  std::string title;
  std::string line1;
  std::string line2;
  std::string meta_line;
  bool is_https = false;
  bool loading = false;
  bool bookmarked = false;
  bool adblock_enabled = true;
  std::uint64_t adblock_blocked = 0;
  std::size_t adblock_rules = 0;
  bool reader_mode = false;
  std::vector<std::string> reader_lines;
};

// Snapshot for active MatrixRTC / Element Call bar & floating PiP overlay (M128).
struct call_view {
  bool active = false;
  bool pip_active = false;
  std::string summary;
  std::string phase_label;
  std::size_t participants = 0;
  std::uint32_t e2ee_epoch = 0;
  bool stun_ok = false;
  std::uint32_t rtt_ms = 0;
  bool muted = false;
  bool video_on = false;
  std::string simulcast_layer = "h";
  std::string active_speaker;
  bool grid_open = false;
  std::vector<wm::rich_canvas::call_grid_tile> tiles;
};

// Snapshots for Quasi-WM Terminal PTY (M118/M121/M128) and Code Diff viewer applets.
struct terminal_view {
  std::string session_name;
  std::string backend_label;
  std::size_t cols = 80;
  std::size_t rows = 24;
  std::vector<std::string> lines;
};

struct diff_view {
  std::string path;
  std::string worktree_name;
  std::vector<std::string> lines;
  bool has_shadow_hunks = false;
  std::uint32_t first_pending_hunk_id = 0;
  std::size_t pending_hunk_count = 0;
  std::string preview_file_path;
  std::vector<std::pair<std::string, std::string>> quick_files;  // (rel_path, badge)
  bool side_by_side = false;
  wm::rich_canvas::side_by_side_diff_view sbs_view;
};

struct directory_room_item {
  std::string room_id;
  std::string name;
  std::string topic;
  std::int64_t members = 0;
};

struct rooms_panel_view {
  bool visible = false;
  bool online = false;
  std::string status_line;
  std::vector<directory_room_item> rooms;
};

struct account_item_view {
  std::string alias;
  std::string badge;
  std::string username;
  std::string proxy_label;
  bool active = false;
  std::size_t room_count = 0;
  std::uint32_t unread_count = 0;
};

struct accounts_panel_view {
  bool visible = false;
  bool filter_active = false;
  std::string active_summary;
  std::vector<account_item_view> accounts;
};

struct search_panel_view {
  bool visible = false;
  std::string active_query;
  std::string summary_line;
  std::vector<std::string> hit_lines;
  std::vector<std::string> hit_event_ids;
  std::string export_status;
};

inline constexpr std::size_t kMaxCodeLines = 6;

// One tiled Quasi-WM leaf pane (header with tabs + Web + Split H/V/Max/Close + content).
struct wm_pane_node : scene::Node {
  nodes::Box<> bg{0u};
  nodes::Box<> header{0u};
  nodes::Box<> focus_bar{0u};
  nodes::Text header_title{"", 12.5f, 0u, true};
  // M359: in-pane room header avatar (Room Identity at a glance, all modes).
  nodes::Box<> room_avatar{0u};
  nodes::Text room_avatar_lbl{"", 9.5f, 0u, true};
  label_button btn_tab_cycle{};
  label_button btn_add_term{};
  label_button btn_add_diff{};
  label_button btn_add_web{};
  label_button btn_members{};
  // M362: Clean-mode pane header keeps Older + Info reachable without the tool rail.
  label_button hdr_older_btn{};
  label_button hdr_info_btn{};
  label_button hdr_search_btn{};
  icon_button btn_split_h{icons::split_h()};
  icon_button btn_split_v{icons::split_v()};
  icon_button btn_max{icons::maximize()};
  icon_button btn_close{icons::close()};
  nodes::Text applet_subtitle{"", 13.0f, 0u, true};
  nodes::Text applet_detail{"", 12.0f, 0u, false};
  nodes::Text radio_meta_line{"", 11.5f, 0u, false};
  nodes::Text browser_p2_line{"", 11.5f, 0u, false};
  nodes::Text typing_line{"", 11.0f, 0u, false};
  nodes::Box<> ctx_banner_bg{0u};
  nodes::Text ctx_banner_text{"", 11.5f, 0u, true};
  label_button ctx_banner_btn{};
  std::array<nodes::Text, kMaxCodeLines> code_lines{
      nodes::Text{"", 11.5f, 0u, false}, nodes::Text{"", 11.5f, 0u, false},
      nodes::Text{"", 11.5f, 0u, false}, nodes::Text{"", 11.5f, 0u, false},
      nodes::Text{"", 11.5f, 0u, false}, nodes::Text{"", 11.5f, 0u, false},
  };
  std::array<nodes::Text, kMaxCodeLines> code_lines_right{
      nodes::Text{"", 11.5f, 0u, false}, nodes::Text{"", 11.5f, 0u, false},
      nodes::Text{"", 11.5f, 0u, false}, nodes::Text{"", 11.5f, 0u, false},
      nodes::Text{"", 11.5f, 0u, false}, nodes::Text{"", 11.5f, 0u, false},
  };
  label_button diff_mode_btn{};
  label_button term_demo_btn{};
  label_button term_env_btn{};
  label_button term_kill_btn{};
  label_button term_clear_btn{};
  label_button diff_apply_btn{};
  label_button diff_discard_btn{};
  label_button diff_hunk_accept_btn{};
  label_button diff_hunk_reject_btn{};
  label_button diff_hunk_commit_btn{};
  std::array<label_button, 4> file_quick_btns{};
  label_button radio_prev_btn{};
  label_button radio_play_btn{};
  label_button radio_next_btn{};
  label_button radio_vol_down_btn{};
  label_button radio_vol_up_btn{};
  label_button radio_fav_btn{};
  label_button radio_mute_btn{};
  nodes::Text radio_eq_label{"", 11.0f, 0u, true};
  std::array<label_button, 5> radio_eq_btns{};
  std::array<nodes::Box<>, 16> spectrum_bars = {
      nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u},
      nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u},
      nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u},
      nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u},
  };
  label_button browser_back_btn{};
  label_button browser_fwd_btn{};
  label_button browser_reload_btn{};
  label_button browser_bkmk_btn{};
  label_button browser_home_btn{};
  label_button browser_shield_btn{};
  label_button browser_reader_btn{};
  label_button tl_up_btn{};
  label_button tl_down_btn{};
  label_button tl_latest_btn{};
  std::array<message_row_node, kMaxMessages> messages{};

  wm_pane_node() {
    bg.apply({.fill = true});
    header.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 34.0f});
    focus_bar.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 2.0f});
    header_title.apply({.anchor = scene::anchor::kTopLeft, .x = 12.0f, .y = 9.0f});
    room_avatar_lbl.apply({.anchor = scene::anchor::kTopLeft,
                           .origin = scene::anchor::kTopLeft,
                           .x = 13.0f,
                           .y = 11.0f});
    applet_subtitle.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 48.0f});
    applet_detail.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 70.0f});
    radio_meta_line.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 92.0f});
    browser_p2_line.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 112.0f});
    for (std::size_t i = 0; i < kMaxCodeLines; ++i) {
      code_lines[i].apply(
          {.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 72.0f + static_cast<float>(i) * 18.0f});
    }
  }

  void hide_applet_controls() {
    radio_meta_line.setVisible(false);
    browser_p2_line.setVisible(false);
    typing_line.setVisible(false);
    ctx_banner_bg.setVisible(false);
    ctx_banner_text.setVisible(false);
    ctx_banner_btn.setVisible(false);
    for (std::size_t i = 0; i < kMaxCodeLines; ++i) {
      code_lines[i].apply(
          {.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 72.0f + static_cast<float>(i) * 18.0f, .visible = false});
      code_lines_right[i].setVisible(false);
    }
    diff_mode_btn.setVisible(false);
    term_demo_btn.setVisible(false);
    term_env_btn.setVisible(false);
    term_kill_btn.setVisible(false);
    term_clear_btn.setVisible(false);
    diff_apply_btn.setVisible(false);
    diff_discard_btn.setVisible(false);
    diff_hunk_accept_btn.setVisible(false);
    diff_hunk_reject_btn.setVisible(false);
    diff_hunk_commit_btn.setVisible(false);
    for (auto &fb : file_quick_btns)
      fb.setVisible(false);
    radio_prev_btn.setVisible(false);
    radio_play_btn.setVisible(false);
    radio_next_btn.setVisible(false);
    radio_vol_down_btn.setVisible(false);
    radio_vol_up_btn.setVisible(false);
    radio_fav_btn.setVisible(false);
    radio_mute_btn.setVisible(false);
    radio_eq_label.setVisible(false);
    for (auto &eb : radio_eq_btns)
      eb.setVisible(false);
    for (auto &sb : spectrum_bars)
      sb.setVisible(false);
    browser_back_btn.setVisible(false);
    browser_fwd_btn.setVisible(false);
    browser_reload_btn.setVisible(false);
    browser_bkmk_btn.setVisible(false);
    browser_home_btn.setVisible(false);
    browser_shield_btn.setVisible(false);
    browser_reader_btn.setVisible(false);
    tl_up_btn.setVisible(false);
    tl_down_btn.setVisible(false);
    tl_latest_btn.setVisible(false);
  }

  void sync(const theme::palette &pal, const wm::computed_pane_rect &pane,
            const core::chat_store &store, const core::room_summary *active_room,
            const canvas_overlay_view &canvas,
            const std::map<std::string, std::string, std::less<>> &media_badges,
            const std::map<std::string, skia::Sp<skia::SkImage>, std::less<>> &decoded_images,
            const radio_view &radio, const browser_view &browser, const terminal_view &term,
            const diff_view &diff, const core::i18n::catalog &i18n, bool show_composer_reserve,
            app::request_queue *q) {
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = pane.bounds.x,
                 .y = pane.bounds.y,
                 .width = pane.bounds.w,
                 .height = pane.bounds.h,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    bg.setColour(pal.canvas);
    header.setColour(pal.toolbar);
    focus_bar.setColour(pane.focused ? pal.wm_focus_ring : pal.divider);

    const wm::pane_tab *tab = pane.leaf ? pane.leaf->current_tab() : nullptr;
    const wm::applet_kind kind = tab ? tab->kind : wm::applet_kind::chat_timeline;

    std::string title = tab ? tab->title : "Pane";
    if ((kind == wm::applet_kind::chat_timeline || kind == wm::applet_kind::agent_session) &&
        active_room) {
      title = theme::sanitize_bidi_overrides(active_room->name);
      if (active_room->encryption == core::encryption_state::verified)
        title += " [Verified]";
      else if (active_room->encryption != core::encryption_state::none)
        title += " [E2EE]";
      if (active_room->protocol == core::protocol_kind::matrix) {
        if (!active_room->join_rule.empty() && active_room->join_rule != "invite")
          title += " [" + active_room->join_rule + "]";
        if (!active_room->pending_knocks.empty())
          title += " [" + std::to_string(active_room->pending_knocks.size()) + " knock(s)]";
      }
    }
    header_title.setText(title);
    header_title.setColour(pal.text_primary);
    const bool is_chat_pane = (kind == wm::applet_kind::chat_timeline ||
                               kind == wm::applet_kind::agent_session) &&
                              active_room != nullptr;
    if (is_chat_pane) {
      std::string initials;
      for (char ch : active_room->name) {
        if (ch == ' ' || ch == '@' || ch == '#' || ch == ':')
          continue;
        if (ch >= 'a' && ch <= 'z')
          ch = static_cast<char>(ch - 32);
        initials.push_back(ch);
        if (initials.size() >= 2u)
          break;
      }
      if (initials.empty())
        initials = "PC";
      room_avatar.apply({.anchor = scene::anchor::kTopLeft,
                         .x = 10.0f,
                         .y = 7.0f,
                         .width = 20.0f,
                         .height = 20.0f,
                         .relativeSize = scene::axes::kNone,
                         .cornerRadius = 10.0f,
                         .background = pal.accent_fill,
                         .visible = true});
      room_avatar_lbl.setText(initials);
      room_avatar_lbl.setColour(pal.on_accent);
      room_avatar_lbl.setVisible(true);
      header_title.apply({.anchor = scene::anchor::kTopLeft, .x = 38.0f, .y = 9.0f});
    } else {
      room_avatar.setVisible(false);
      room_avatar_lbl.setVisible(false);
    }

    // M354: Clean mode keeps only the calm room header; tiling tools stay in Pro/Agent.
    const auto pane_pol = wm::rich_canvas::chrome_policy_for(canvas.ui_mode);
    const bool show_adv = pane_pol.show_advanced_chrome;
    const bool show_members = show_adv && pane.bounds.w >= 310.0f &&
                              (kind == wm::applet_kind::chat_timeline ||
                               kind == wm::applet_kind::agent_session);

    if (pane.leaf && pane.leaf->tabs.size() > 1 && pane.bounds.w >= 300.0f) {
      const std::string tab_lbl = std::to_string(pane.leaf->active_tab + 1u) + "/" +
                                  std::to_string(pane.leaf->tabs.size());
      btn_tab_cycle.sync(q, app::wm_cycle_tab{pane.pane_id},
                         {.anchor = scene::anchor::kTopRight,
                          .origin = scene::anchor::kTopRight,
                          .x = show_members ? -212.0f : -168.0f,
                          .y = 6.0f,
                          .width = 36.0f,
                          .height = 22.0f},
                         tab_lbl, pal.surface_raised, pal.accent);
    } else {
      btn_tab_cycle.setVisible(false);
    }

    if (show_adv && pane.bounds.w >= 390.0f) {
      btn_add_term.sync(q, app::wm_add_terminal_tab{pane.pane_id},
                        {.anchor = scene::anchor::kTopRight,
                         .origin = scene::anchor::kTopRight,
                         .x = -252.0f,
                         .y = 6.0f,
                         .width = 40.0f,
                         .height = 22.0f},
                        "Term", pal.surface_raised, pal.thought_green);
      btn_add_diff.sync(q, app::wm_add_diff_tab{pane.pane_id},
                        {.anchor = scene::anchor::kTopRight,
                         .origin = scene::anchor::kTopRight,
                         .x = -208.0f,
                         .y = 6.0f,
                         .width = 36.0f,
                         .height = 22.0f},
                        "Diff", pal.surface_raised, pal.accent);
    } else {
      btn_add_term.setVisible(false);
      btn_add_diff.setVisible(false);
    }

    if (show_adv && pane.bounds.w >= 260.0f) {
      btn_add_web.sync(q, app::wm_add_browser_tab{pane.pane_id},
                       {.anchor = scene::anchor::kTopRight,
                        .origin = scene::anchor::kTopRight,
                        .x = -126.0f,
                        .y = 6.0f,
                        .width = 38.0f,
                        .height = 22.0f},
                       i18n.tr("btn.web", "Web"), pal.surface_raised, pal.text_secondary);
    } else {
      btn_add_web.setVisible(false);
    }
    if (show_members) {
      btn_members.sync(q, app::toggle_members_panel{},
                       {.anchor = scene::anchor::kTopRight,
                        .origin = scene::anchor::kTopRight,
                        .x = -168.0f,
                        .y = 6.0f,
                        .width = 38.0f,
                        .height = 22.0f},
                       "Mbr", pal.surface_raised, pal.accent);
    } else {
      btn_members.setVisible(false);
    }

    if (is_chat_pane && !show_adv && pane.bounds.w >= 340.0f) {
      hdr_search_btn.sync(q, app::toggle_search_panel{},
                          {.anchor = scene::anchor::kTopRight,
                           .origin = scene::anchor::kTopRight,
                           .x = -186.0f,
                           .y = 6.0f,
                           .width = 58.0f,
                           .height = 22.0f},
                          "Search", pal.surface_raised, pal.text_primary);
    } else {
      hdr_search_btn.setVisible(false);
    }
    if (is_chat_pane && !show_adv && pane.bounds.w >= 260.0f) {
      hdr_older_btn.sync(q, app::timeline_scroll_req{60},
                         {.anchor = scene::anchor::kTopRight,
                          .origin = scene::anchor::kTopRight,
                          .x = -124.0f,
                          .y = 6.0f,
                          .width = 58.0f,
                          .height = 22.0f},
                         "Older", pal.surface_raised, pal.text_secondary);
      hdr_info_btn.sync(q, app::toggle_room_settings{},
                        {.anchor = scene::anchor::kTopRight,
                         .origin = scene::anchor::kTopRight,
                         .x = -70.0f,
                         .y = 6.0f,
                         .width = 48.0f,
                         .height = 22.0f},
                        "Info", pal.surface_raised, pal.accent);
    } else {
      hdr_older_btn.setVisible(false);
      hdr_info_btn.setVisible(false);
    }

    if (show_adv) {
      btn_split_h.sync(q, app::wm_split{pane.pane_id, wm::split_axis::horizontal,
                                        wm::applet_kind::agent_session},
                       {.anchor = scene::anchor::kTopRight,
                        .origin = scene::anchor::kTopRight,
                        .x = -96.0f,
                        .y = 5.0f,
                        .width = 24.0f,
                        .height = 24.0f},
                       0u, pal.text_secondary);
      btn_split_v.sync(q, app::wm_split{pane.pane_id, wm::split_axis::vertical,
                                        wm::applet_kind::progressive_radio},
                       {.anchor = scene::anchor::kTopRight,
                        .origin = scene::anchor::kTopRight,
                        .x = -68.0f,
                        .y = 5.0f,
                        .width = 24.0f,
                        .height = 24.0f},
                       0u, pal.text_secondary);
    } else {
      btn_split_h.setVisible(false);
      btn_split_v.setVisible(false);
    }
    btn_max.sync(q, app::wm_toggle_maximize{pane.pane_id},
                 {.anchor = scene::anchor::kTopRight,
                  .origin = scene::anchor::kTopRight,
                  .x = -40.0f,
                  .y = 5.0f,
                  .width = 24.0f,
                  .height = 24.0f},
                 0u, pane.maximized ? pal.accent : pal.text_secondary);
    btn_close.sync(q, app::wm_close_pane{pane.pane_id},
                   {.anchor = scene::anchor::kTopRight,
                    .origin = scene::anchor::kTopRight,
                    .x = -10.0f,
                    .y = 5.0f,
                    .width = 24.0f,
                    .height = 24.0f},
                   0u, pal.text_secondary);

    for (auto &m : messages)
      m.hide();
    hide_applet_controls();

    const bool is_timeline =
        (kind == wm::applet_kind::chat_timeline || kind == wm::applet_kind::agent_session);
    if (is_timeline) {
      const core::room_summary *shown_room = active_room;
      if (kind == wm::applet_kind::agent_session &&
          (!shown_room || shown_room->protocol != core::protocol_kind::agent)) {
        shown_room = store.find_room("agent:pchat-core");
      }
      if (shown_room) {
        applet_subtitle.setVisible(false);
        applet_detail.setVisible(false);

        // Milestone 48 & 66: Context banner for tombstone, thread, pinned events, or unread marker.
        float banner_h = 0.0f;
        const bool show_tombstone = shown_room->historical && shown_room->replacement_room.has_value();
        const bool show_thread = !show_tombstone && store.active_thread.has_value();
        const bool show_pinned = !show_tombstone && !show_thread && !shown_room->pinned_events.empty();
        const std::size_t unread_after_marker =
            (!show_tombstone && !show_thread && !show_pinned)
                ? store.unread_count_after_read_marker(shown_room->id.value)
                : 0u;
        const bool show_unread_marker = unread_after_marker > 0u;
        if (show_tombstone || show_thread || show_pinned || show_unread_marker) {
          banner_h = 30.0f;
          ctx_banner_bg.apply({.anchor = scene::anchor::kTopLeft,
                               .x = 0.0f,
                               .y = 34.0f,
                               .width = pane.bounds.w,
                               .height = 28.0f,
                               .relativeSize = scene::axes::kNone,
                               .background = pal.surface_raised,
                               .visible = true});
          ctx_banner_text.apply({.anchor = scene::anchor::kTopLeft, .x = 12.0f, .y = 41.0f});
          ctx_banner_text.setVisible(true);
          if (show_tombstone) {
            ctx_banner_text.setText("Room upgraded: " + shown_room->tombstone_reason);
            ctx_banner_text.setColour(pal.highlight_bg);
            ctx_banner_btn.sync(q, app::jump_to_room_req{*shown_room->replacement_room},
                                {.anchor = scene::anchor::kTopRight,
                                 .origin = scene::anchor::kTopRight,
                                 .x = -10.0f,
                                 .y = 37.0f,
                                 .width = 58.0f,
                                 .height = 22.0f},
                                "Jump", pal.accent_fill, pal.on_accent);
          } else if (show_thread) {
            const auto th_evs =
                store.thread_events(shown_room->id.value, store.active_thread->value);
            ctx_banner_text.setText("Thread " + store.active_thread->value + " (" +
                                    std::to_string(th_evs.size()) + ")");
            ctx_banner_text.setColour(pal.accent);
            ctx_banner_btn.sync(q, app::clear_thread_filter{},
                                {.anchor = scene::anchor::kTopRight,
                                 .origin = scene::anchor::kTopRight,
                                 .x = -10.0f,
                                 .y = 37.0f,
                                 .width = 52.0f,
                                 .height = 22.0f},
                                "All", pal.toolbar, pal.text_primary);
          } else if (show_pinned) {
            std::string pv = shown_room->pinned_events.back().value;
            if (const auto *tl_p = store.timeline_of(shown_room->id.value)) {
              for (const auto &ev : *tl_p) {
                if (ev.id == shown_room->pinned_events.back()) {
                  pv = ev.body.size() > 54u ? (ev.body.substr(0, 51u) + "...") : ev.body;
                  break;
                }
              }
            }
            ctx_banner_text.setText("Pinned (" + std::to_string(shown_room->pinned_events.size()) +
                                    "): " + pv);
            ctx_banner_text.setColour(pal.text_secondary);
            ctx_banner_btn.setVisible(false);
          } else {
            ctx_banner_text.setText("--- " + std::to_string(unread_after_marker) +
                                    " New Message(s) since read marker ---");
            ctx_banner_text.setColour(pal.accent);
            ctx_banner_btn.setVisible(false);
          }
        }

        std::vector<const core::timeline_event *> visible_evs;
        if (show_thread) {
          visible_evs = store.thread_events(shown_room->id.value, store.active_thread->value);
        } else if (const auto *tl = store.timeline_of(shown_room->id.value)) {
          visible_evs.reserve(tl->size());
          for (const auto &ev : *tl)
            visible_evs.push_back(&ev);
        }
        if (!visible_evs.empty()) {
          const float typing_reserve = shown_room->typing_users.empty() ? 0.0f : 18.0f;
          const float top_y = 42.0f + banner_h;
          const float usable_h =
              pane.bounds.h - top_y - (show_composer_reserve ? 54.0f : 0.0f) - typing_reserve;
          float y = top_y;
          const std::size_t total_n = visible_evs.size();
          const std::size_t eff_off =
              std::min(canvas.timeline_scroll_offset, total_n > 1u ? total_n - 1u : 0u);
          const std::size_t end_idx = total_n - eff_off;
          const std::size_t start = (end_idx > kMaxMessages) ? (end_idx - kMaxMessages) : 0u;
          const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::system_clock::now().time_since_epoch())
                                  .count();
          std::int64_t prev_day = -1;
          bool mark_next_unread = false;
          const std::string fully_read_id =
              shown_room->fully_read_event_id ? shown_room->fully_read_event_id->value : std::string{};
          std::size_t slot = 0;
          for (std::size_t i = start; i < end_idx && slot < kMaxMessages; ++i, ++slot) {
            const auto &ev = *visible_evs[i];
            std::string date_div;
            if (ev.origin_server_ts > 0) {
              const std::int64_t ev_day = ev.origin_server_ts / 86'400'000;
              if (ev_day != prev_day) {
                date_div = wm::rich_canvas::format_date_divider_local(ev.origin_server_ts, now_ms);
                prev_day = ev_day;
              }
            }
            const bool unread_div = mark_next_unread;
            mark_next_unread = false;
            if (!fully_read_id.empty() && ev.id.value == fully_read_id)
              mark_next_unread = true;
            const bool is_last_ev = (i + 1u == visible_evs.size());
            const bool trace_exp = ev.agent_meta && ev.agent_meta->thinking_expanded;
            const bool inline_hitl = ev.agent_meta && is_last_ev && canvas.pending_hitl;
            const bool has_foot = ev.reply_to.has_value() || !ev.reactions.empty();
            const bool has_code = ev.body.find("```") != std::string::npos;
            const bool has_media = ev.attachment.has_value();
            const bool has_poll = ev.poll.has_value() && !ev.poll->choices.empty();
            const bool has_rich =
                (wm::rich_canvas::build_inline_rich_card(ev).kind !=
                 wm::rich_canvas::rich_inline_card_kind::none) ||
                wm::rich_canvas::build_link_preview_card(ev).valid;
            wm::rich_canvas::native_bubble_cell diff_probe;
            if (ev.kind != core::message_kind::redacted)
              wm::rich_canvas::extract_agent_diff_summary(ev.body, diff_probe);
            const bool has_diff = diff_probe.has_diff_card;
            const float step = (ev.agent_meta ? 82.0f : 62.0f) + (trace_exp ? 18.0f : 0.0f) +
                               (inline_hitl ? 26.0f : 0.0f) + (has_code ? 26.0f : 0.0f) +
                               (has_media ? 48.0f : 0.0f) + (has_poll ? 76.0f : 0.0f) +
                               (has_rich ? 56.0f : 0.0f) + (has_diff ? 62.0f : 0.0f) +
                               (has_foot ? 16.0f : 0.0f);
            if (y + step > top_y + usable_h)
              break;
            bool compact_cont = false;
            if (i > start) {
              const auto &prev = *visible_evs[i - 1u];
              const bool same_s =
                  (prev.sender.value == ev.sender.value) && (prev.outgoing == ev.outgoing);
              const bool normal_k = (ev.kind != core::message_kind::redacted &&
                                     ev.kind != core::message_kind::state &&
                                     prev.kind != core::message_kind::redacted &&
                                     prev.kind != core::message_kind::state);
              const core::moment dt = (ev.origin_server_ts >= prev.origin_server_ts)
                                          ? (ev.origin_server_ts - prev.origin_server_ts)
                                          : 300'001;
              compact_cont = same_s && normal_k && dt <= 300'000;
            }
            messages[slot].sync(pal, ev, canvas, is_last_ev, media_badges, decoded_images, y,
                                pane.bounds.w, q, compact_cont, date_div, unread_div);
            y += step;
          }
          // M197: Floating Timeline Scroll & Jump-to-Latest controls.
          const float scroll_y = show_composer_reserve ? -58.0f : -10.0f;
          if (total_n > 4u && pane.bounds.w >= 260.0f) {
            tl_up_btn.sync(q, app::timeline_scroll_req{3},
                           {.anchor = scene::anchor::kBottomRight,
                            .origin = scene::anchor::kBottomRight,
                            .x = -12.0f,
                            .y = scroll_y - 28.0f,
                            .width = 34.0f,
                            .height = 22.0f},
                           "Up", pal.surface_raised, pal.text_secondary, 4.0f);
            if (canvas.timeline_scrolled_up) {
              tl_down_btn.sync(q, app::timeline_scroll_req{-3},
                               {.anchor = scene::anchor::kBottomRight,
                                .origin = scene::anchor::kBottomRight,
                                .x = -12.0f,
                                .y = scroll_y,
                                .width = 34.0f,
                                .height = 22.0f},
                               "Dn", pal.surface_raised, pal.text_secondary, 4.0f);
              const std::string jlbl =
                  canvas.timeline_unread_below > 0u
                      ? ("Latest (" + std::to_string(canvas.timeline_unread_below) + ")")
                      : "Latest";
              tl_latest_btn.sync(q, app::timeline_jump_latest{},
                                 {.anchor = scene::anchor::kBottomRight,
                                  .origin = scene::anchor::kBottomRight,
                                  .x = -52.0f,
                                  .y = scroll_y,
                                  .width = 78.0f,
                                  .height = 22.0f},
                                 jlbl, pal.accent_fill, pal.on_accent, 11.0f);
            }
          }
        }
        if (!shown_room->typing_users.empty()) {
          typing_line.apply({.anchor = scene::anchor::kBottomLeft,
                             .origin = scene::anchor::kBottomLeft,
                             .x = 14.0f,
                             .y = show_composer_reserve ? -54.0f : -6.0f});
          typing_line.setText(shown_room->typing_users.front() + " " +
                              std::string(i18n.tr("status.typing", "is typing...")));
          typing_line.setColour(pal.text_tertiary);
          typing_line.setVisible(true);
        }
        return;
      }
    }

    // Ecosystem / auxiliary applet panes (Progressive Radio, Terminal, Browser, Diff).
    applet_subtitle.setVisible(true);
    applet_detail.setVisible(true);
    applet_subtitle.setColour(pal.accent);
    applet_detail.setColour(pal.text_secondary);
    if (kind == wm::applet_kind::progressive_radio) {
      std::string st_line = radio.station_name + " [" + radio.state_label + "]";
      if (radio.favorite)
        st_line += " *";
      applet_subtitle.setText(st_line);
      applet_detail.setText("Now: " + radio.now_playing);
      radio_meta_line.setVisible(true);
      radio_meta_line.setText(radio.stream_meta + " | Vol " + std::to_string(radio.volume_pct) + "%");
      radio_meta_line.setColour(pal.text_tertiary);
      if (pane.bounds.h >= 152.0f) {
        const float by = 118.0f;
        radio_prev_btn.sync(q, app::radio_prev{},
                            {.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = by, .width = 48.0f, .height = 28.0f},
                            i18n.tr("radio.prev", "Prev"), pal.surface_raised, pal.text_primary);
        radio_play_btn.sync(q, app::radio_toggle_play{},
                            {.anchor = scene::anchor::kTopLeft, .x = 70.0f, .y = by, .width = 58.0f, .height = 28.0f},
                            radio.playing ? i18n.tr("radio.stop", "Stop")
                                          : i18n.tr("radio.play", "Play"),
                            radio.playing ? pal.accent_fill : pal.surface_raised,
                            radio.playing ? pal.on_accent : pal.accent);
        radio_next_btn.sync(q, app::radio_next{},
                            {.anchor = scene::anchor::kTopLeft, .x = 134.0f, .y = by, .width = 48.0f, .height = 28.0f},
                            i18n.tr("radio.next", "Next"), pal.surface_raised, pal.text_primary);
        if (pane.bounds.w >= 340.0f) {
          radio_vol_down_btn.sync(q, app::radio_vol_delta{-10},
                                  {.anchor = scene::anchor::kTopLeft, .x = 190.0f, .y = by, .width = 42.0f, .height = 28.0f},
                                  "V-", pal.toolbar, pal.text_secondary);
          radio_vol_up_btn.sync(q, app::radio_vol_delta{10},
                                {.anchor = scene::anchor::kTopLeft, .x = 236.0f, .y = by, .width = 42.0f, .height = 28.0f},
                                "V+", pal.toolbar, pal.text_secondary);
          radio_fav_btn.sync(q, app::radio_toggle_fav{},
                             {.anchor = scene::anchor::kTopLeft, .x = 284.0f, .y = by, .width = 44.0f, .height = 28.0f},
                             radio.favorite ? "*Fav" : "Fav", pal.toolbar,
                             radio.favorite ? pal.accent : pal.text_secondary);
        }
        if (pane.bounds.w >= 390.0f) {
          radio_mute_btn.sync(q, app::radio_toggle_mute{},
                              {.anchor = scene::anchor::kTopLeft, .x = 334.0f, .y = by, .width = 52.0f, .height = 28.0f},
                              radio.muted ? "Unmt" : "Mute", pal.toolbar, pal.text_secondary);
        }
      }
      // M189: Interactive 5-Band Biquad EQ Preset Selector + 16-Bar Live FFT Spectrum Visualizer.
      if (pane.bounds.h >= 216.0f) {
        radio_eq_label.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 154.0f, .visible = true});
        radio_eq_label.setText("5-Band Biquad EQ [" + radio.eq_preset + "]  60Hz:" +
                               std::to_string(static_cast<int>(radio.eq_gains_db[0])) + "dB  3.6kHz:" +
                               std::to_string(static_cast<int>(radio.eq_gains_db[3])) + "dB");
        radio_eq_label.setColour(pal.accent);
        static constexpr std::array<std::pair<const char *, const char *>, 5> kEqPresets = {{
            {"flat", "Flat"},
            {"voice_clarity", "Voice"},
            {"bass_boost", "Bass"},
            {"radio_warm", "Warm"},
            {"podcast", "Pod"},
        }};
        for (std::size_t i = 0; i < 5u; ++i) {
          const float bx = 16.0f + static_cast<float>(i) * 58.0f;
          if (bx + 52.0f <= pane.bounds.w - 10.0f) {
            const bool active_p = (radio.eq_preset == kEqPresets[i].first);
            radio_eq_btns[i].sync(
                q, app::radio_set_eq_preset{kEqPresets[i].first},
                {.anchor = scene::anchor::kTopLeft, .x = bx, .y = 174.0f, .width = 52.0f, .height = 24.0f},
                kEqPresets[i].second, active_p ? pal.accent_fill : pal.surface_raised,
                active_p ? pal.on_accent : pal.text_secondary);
          }
        }
      }
      if (pane.bounds.h >= 272.0f) {
        const float spec_base_y = 258.0f;
        const float max_bar_h = 48.0f;
        const float avail_w = std::max(128.0f, std::min(360.0f, pane.bounds.w - 32.0f));
        const float bar_step = avail_w / 16.0f;
        const float bar_w = std::max(4.0f, bar_step - 3.0f);
        for (std::size_t i = 0; i < 16u; ++i) {
          const float level = std::clamp(radio.spectrum_16[i], 0.06f, 1.0f);
          const float bh = std::max(4.0f, level * max_bar_h);
          const std::uint32_t col = (level > 0.72f) ? pal.highlight_bg
                                    : (level > 0.42f ? pal.accent : pal.thought_green);
          spectrum_bars[i].apply({.anchor = scene::anchor::kTopLeft,
                                  .x = 16.0f + static_cast<float>(i) * bar_step,
                                  .y = spec_base_y - bh,
                                  .width = bar_w,
                                  .height = bh,
                                  .relativeSize = scene::axes::kNone,
                                  .cornerRadius = 2.0f,
                                  .background = col,
                                  .visible = true});
        }
      }
    } else if (kind == wm::applet_kind::progressive_browser) {
      const std::string badge = browser.loading ? "[LOADING] "
                                                : (browser.is_https ? "[HTTPS] " : "[READER] ");
      applet_subtitle.setText(badge + browser.title);
      applet_detail.setText(browser.url + "  |  " + browser.meta_line + " | AdBlock:" +
                            (browser.adblock_enabled ? "ON(" : "OFF(") +
                            std::to_string(browser.adblock_blocked) + " blk)");
      radio_meta_line.setVisible(true);
      radio_meta_line.setText(browser.line1);
      radio_meta_line.setColour(pal.text_primary);
      browser_p2_line.setVisible(!browser.line2.empty());
      browser_p2_line.setText(browser.line2);
      browser_p2_line.setColour(pal.text_secondary);
      if (pane.bounds.h >= 170.0f) {
        const float by = 138.0f;
        browser_back_btn.sync(q, app::browser_back{},
                              {.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = by, .width = 48.0f, .height = 26.0f},
                              "Back", pal.surface_raised, pal.text_primary);
        browser_fwd_btn.sync(q, app::browser_forward{},
                             {.anchor = scene::anchor::kTopLeft, .x = 70.0f, .y = by, .width = 44.0f, .height = 26.0f},
                             "Fwd", pal.surface_raised, pal.text_primary);
        browser_reload_btn.sync(q, app::browser_reload{},
                                {.anchor = scene::anchor::kTopLeft, .x = 120.0f, .y = by, .width = 56.0f, .height = 26.0f},
                                "Reload", pal.surface_raised, pal.accent);
        if (pane.bounds.w >= 310.0f) {
          browser_bkmk_btn.sync(q, app::browser_toggle_bookmark{},
                                {.anchor = scene::anchor::kTopLeft, .x = 182.0f, .y = by, .width = 52.0f, .height = 26.0f},
                                browser.bookmarked ? "*Bkmk" : "Bkmk", pal.toolbar,
                                browser.bookmarked ? pal.accent : pal.text_secondary);
        }
        if (pane.bounds.w >= 400.0f) {
          browser_home_btn.sync(q, app::browser_open_url{"https://progressive.chat"},
                                {.anchor = scene::anchor::kTopLeft, .x = 240.0f, .y = by, .width = 112.0f, .height = 26.0f},
                                "progressive.chat", pal.accent_fill, pal.on_accent);
        }
        if (pane.bounds.h >= 210.0f) {
          browser_shield_btn.sync(
              q, app::browser_toggle_adblock{},
              {.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 172.0f, .width = 126.0f, .height = 24.0f},
              browser.adblock_enabled
                  ? ("Shield ON (" + std::to_string(browser.adblock_blocked) + ")")
                  : "Shield OFF",
              browser.adblock_enabled ? pal.thought_green : pal.toolbar,
              browser.adblock_enabled ? 0xFF000000u : pal.text_secondary);
          browser_reader_btn.sync(
              q, app::browser_toggle_reader{},
              {.anchor = scene::anchor::kTopLeft, .x = 148.0f, .y = 172.0f, .width = 96.0f, .height = 24.0f},
              browser.reader_mode ? "Reader: ON" : "Reader: OFF",
              browser.reader_mode ? pal.accent_fill : pal.surface_raised,
              browser.reader_mode ? pal.on_accent : pal.text_primary);
        }
        if (browser.reader_mode && pane.bounds.h >= 270.0f) {
          for (std::size_t i = 0; i < kMaxCodeLines && i < browser.reader_lines.size(); ++i) {
            std::string ln = browser.reader_lines[i];
            if (ln.size() > 80u)
              ln = ln.substr(0, 77u) + "...";
            code_lines[i].apply(
                {.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 204.0f + static_cast<float>(i) * 17.0f, .visible = true});
            code_lines[i].setText(ln);
            code_lines[i].setColour(ln.starts_with("|") ? pal.accent : pal.text_primary);
          }
        }
      }
    } else if (kind == wm::applet_kind::terminal_pty) {
      const auto vt_vm = wm::rich_canvas::build_vt100_pane_view(
          term.session_name, term.backend_label, term.cols, term.rows, term.lines, kMaxCodeLines);
      applet_subtitle.setText(vt_vm.status_strip + " | Cordis Sandbox");
      applet_detail.setVisible(false);
      for (std::size_t i = 0; i < kMaxCodeLines && i < vt_vm.visible_lines.size(); ++i) {
        std::string ln = vt_vm.visible_lines[i];
        if (ln.size() > 84)
          ln = ln.substr(0, 81) + "...";
        code_lines[i].setText(ln);
        code_lines[i].setColour(vt_vm.line_colors[i]);
        code_lines[i].setVisible(true);
      }
      if (pane.bounds.h >= 210.0f) {
        term_demo_btn.sync(q, app::term_run_demo{},
                           {.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 184.0f, .width = 64.0f, .height = 24.0f},
                           "Demo", pal.surface_raised, pal.accent);
        term_env_btn.sync(q, app::term_run_toolchain_check{},
                          {.anchor = scene::anchor::kTopLeft, .x = 86.0f, .y = 184.0f, .width = 76.0f, .height = 24.0f},
                          "Toolchain", pal.surface_raised, pal.thought_green);
        term_kill_btn.sync(q, app::term_kill_run{},
                           {.anchor = scene::anchor::kTopLeft, .x = 168.0f, .y = 184.0f, .width = 48.0f, .height = 24.0f},
                           "Kill", pal.highlight_bg, 0xFFFFFFFFu);
        term_clear_btn.sync(q, app::term_clear{},
                            {.anchor = scene::anchor::kTopLeft, .x = 222.0f, .y = 184.0f, .width = 56.0f, .height = 24.0f},
                            "Clear", pal.toolbar, pal.text_secondary);
      }
    } else if (kind == wm::applet_kind::code_diff) {
      std::string heading = diff.worktree_name.empty()
                                ? (diff.path.empty() ? "Code Diff Viewer (apply_patch / worktree)"
                                                     : ("Diff: " + diff.path))
                                : ("Worktree Diff Review: " + diff.worktree_name);
      applet_subtitle.setText(heading);
      applet_detail.setVisible(diff.lines.empty());
      if (diff.lines.empty()) {
        applet_detail.setText("Run /worktree review <worker> or apply_patch to inspect unified diffs.");
      } else {
        if (pane.bounds.w >= 260.0f) {
          diff_mode_btn.sync(
              q, app::toggle_diff_split_mode{},
              {.anchor = scene::anchor::kTopRight,
               .origin = scene::anchor::kTopRight,
               .x = -14.0f,
               .y = 44.0f,
               .width = 64.0f,
               .height = 20.0f},
              diff.side_by_side ? "Split" : "Unified",
              diff.side_by_side ? pal.accent_fill : pal.surface_raised,
              diff.side_by_side ? pal.on_accent : pal.accent, 4.0f);
        }
        if (diff.side_by_side && !diff.sbs_view.rows.empty() && pane.bounds.w >= 400.0f) {
          const float half_x = pane.bounds.w * 0.5f + 6.0f;
          for (std::size_t i = 0; i < kMaxCodeLines && i < diff.sbs_view.rows.size(); ++i) {
            const auto &r = diff.sbs_view.rows[i];
            std::string ltxt = (r.left_line > 0u ? (std::to_string(r.left_line) + " ") : "") + r.left_text;
            std::string rtxt = (r.right_line > 0u ? (std::to_string(r.right_line) + " ") : "") + r.right_text;
            if (ltxt.size() > 38u) ltxt = ltxt.substr(0, 35u) + "...";
            if (rtxt.size() > 38u) rtxt = rtxt.substr(0, 35u) + "...";
            const bool is_hunk = (r.kind == wm::rich_canvas::diff_row_kind::hunk);
            const bool is_rem = (r.kind == wm::rich_canvas::diff_row_kind::removed ||
                                 r.kind == wm::rich_canvas::diff_row_kind::modified);
            const bool is_add = (r.kind == wm::rich_canvas::diff_row_kind::added ||
                                 r.kind == wm::rich_canvas::diff_row_kind::modified);
            code_lines[i].setText(ltxt);
            code_lines[i].setColour(is_hunk ? pal.accent : (is_rem ? pal.highlight_bg : pal.text_secondary));
            code_lines[i].setVisible(!ltxt.empty());
            code_lines_right[i].apply(
                {.anchor = scene::anchor::kTopLeft, .x = half_x, .y = 72.0f + static_cast<float>(i) * 18.0f, .visible = !rtxt.empty()});
            code_lines_right[i].setText(rtxt);
            code_lines_right[i].setColour(is_hunk ? pal.accent : (is_add ? pal.thought_green : pal.text_secondary));
          }
        } else {
          for (std::size_t i = 0; i < kMaxCodeLines && i < diff.lines.size(); ++i) {
            std::string ln = diff.lines[i];
            if (ln.size() > 84)
              ln = ln.substr(0, 81) + "...";
            code_lines[i].setText(ln);
            if (ln.starts_with("+"))
              code_lines[i].setColour(pal.thought_green);
            else if (ln.starts_with("-"))
              code_lines[i].setColour(pal.highlight_bg);
            else if (ln.starts_with("@@"))
              code_lines[i].setColour(pal.accent);
            else
              code_lines[i].setColour(pal.text_secondary);
            code_lines[i].setVisible(true);
          }
        }
      }
      if (diff.has_shadow_hunks && pane.bounds.h >= 210.0f) {
        diff_hunk_accept_btn.sync(
            q, app::shadow_hunk_decision{diff.first_pending_hunk_id, true},
            {.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 184.0f, .width = 96.0f, .height = 24.0f},
            "Accept #" + std::to_string(diff.first_pending_hunk_id), pal.thought_green, 0xFF000000u);
        diff_hunk_reject_btn.sync(
            q, app::shadow_hunk_decision{diff.first_pending_hunk_id, false},
            {.anchor = scene::anchor::kTopLeft, .x = 118.0f, .y = 184.0f, .width = 88.0f, .height = 24.0f},
            "Reject #" + std::to_string(diff.first_pending_hunk_id), pal.highlight_bg, 0xFFFFFFFFu);
        diff_hunk_commit_btn.sync(
            q, app::shadow_hunk_commit{},
            {.anchor = scene::anchor::kTopLeft, .x = 212.0f, .y = 184.0f, .width = 104.0f, .height = 24.0f},
            "Commit (" + std::to_string(diff.pending_hunk_count) + ")", pal.accent_fill,
            pal.on_accent);
      } else if (!diff.worktree_name.empty() && pane.bounds.h >= 210.0f) {
        diff_apply_btn.sync(q, app::worktree_apply{diff.worktree_name},
                            {.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 184.0f, .width = 112.0f, .height = 24.0f},
                            "Apply to repo/", pal.thought_green, 0xFF000000u);
        diff_discard_btn.sync(q, app::worktree_discard{diff.worktree_name},
                              {.anchor = scene::anchor::kTopLeft, .x = 136.0f, .y = 184.0f, .width = 72.0f, .height = 24.0f},
                              "Discard", pal.highlight_bg, 0xFFFFFFFFu);
      }
      // M212: Clickable Workspace File Strip inside Code/Diff pane.
      if (!diff.quick_files.empty() && pane.bounds.h >= 244.0f) {
        for (std::size_t fi = 0; fi < 4u && fi < diff.quick_files.size(); ++fi) {
          const float fx = 16.0f + static_cast<float>(fi) * 102.0f;
          if (fx + 96.0f <= pane.bounds.w - 10.0f) {
            const auto &[rp, bdg] = diff.quick_files[fi];
            const auto slash = rp.find_last_of('/');
            std::string nm = (slash == std::string::npos) ? rp : rp.substr(slash + 1u);
            if (nm.size() > 10u)
              nm = nm.substr(0, 8u) + "..";
            const bool active_f = (diff.preview_file_path == rp);
            file_quick_btns[fi].sync(
                q, app::open_workspace_file_req{rp},
                {.anchor = scene::anchor::kTopLeft, .x = fx, .y = 214.0f, .width = 96.0f, .height = 22.0f},
                "[" + bdg + "] " + nm, active_f ? pal.accent_fill : pal.surface_raised,
                active_f ? pal.on_accent : pal.text_primary, 4.0f);
          }
        }
      }
    } else if (kind == wm::applet_kind::file_tree) {
      applet_subtitle.setText("Workspace File Explorer (" +
                              std::to_string(diff.quick_files.size()) + " files)");
      applet_detail.setText(diff.preview_file_path.empty()
                                ? "Click any file below to open in Code Viewer"
                                : ("Previewing: " + diff.preview_file_path));
      for (std::size_t fi = 0; fi < 4u && fi < diff.quick_files.size(); ++fi) {
        const auto &[rp, bdg] = diff.quick_files[fi];
        std::string lbl = "[" + bdg + "] " + rp;
        if (lbl.size() > 44u)
          lbl = lbl.substr(0, 41u) + "...";
        file_quick_btns[fi].sync(
            q, app::open_workspace_file_req{rp},
            {.anchor = scene::anchor::kTopLeft,
             .x = 16.0f,
             .y = 92.0f + static_cast<float>(fi) * 28.0f,
             .width = std::max(pane.bounds.w - 32.0f, 120.0f),
             .height = 24.0f},
            lbl, (diff.preview_file_path == rp) ? pal.accent_fill : pal.surface_raised,
            (diff.preview_file_path == rp) ? pal.on_accent : pal.text_primary, 4.0f);
      }
    } else {
      applet_subtitle.setText(std::string(wm::applet_kind_name(kind)));
      applet_detail.setText("Use the pane header buttons to split, maximize, or close.");
    }
  }

  void hide() { this->setVisible(false); }

  void forEachChild(auto &&f) {
    f(bg);
    f(header);
    f(focus_bar);
    f(header_title);
    f(room_avatar);
    f(room_avatar_lbl);
    f(btn_tab_cycle);
    f(btn_add_term);
    f(btn_add_diff);
    f(btn_add_web);
    f(btn_members);
    f(hdr_older_btn);
    f(hdr_info_btn);
    f(hdr_search_btn);
    f(btn_split_h);
    f(btn_split_v);
    f(btn_max);
    f(btn_close);
    f(applet_subtitle);
    f(applet_detail);
    f(radio_meta_line);
    f(browser_p2_line);
    f(typing_line);
    f(ctx_banner_bg);
    f(ctx_banner_text);
    f(ctx_banner_btn);
    for (auto &cl : code_lines)
      f(cl);
    for (auto &cr : code_lines_right)
      f(cr);
    f(diff_mode_btn);
    f(term_demo_btn);
    f(term_env_btn);
    f(term_kill_btn);
    f(term_clear_btn);
    f(diff_apply_btn);
    f(diff_discard_btn);
    f(diff_hunk_accept_btn);
    f(diff_hunk_reject_btn);
    f(diff_hunk_commit_btn);
    for (auto &fb : file_quick_btns)
      f(fb);
    f(radio_prev_btn);
    f(radio_play_btn);
    f(radio_next_btn);
    f(radio_vol_down_btn);
    f(radio_vol_up_btn);
    f(radio_fav_btn);
    f(radio_mute_btn);
    f(radio_eq_label);
    for (auto &eb : radio_eq_btns)
      f(eb);
    for (auto &sb : spectrum_bars)
      f(sb);
    f(browser_back_btn);
    f(browser_fwd_btn);
    f(browser_reload_btn);
    f(browser_bkmk_btn);
    f(browser_home_btn);
    f(browser_shield_btn);
    f(browser_reader_btn);
    f(tl_up_btn);
    f(tl_down_btn);
    f(tl_latest_btn);
    for (auto &m : messages)
      f(m);
  }
};

// Active MatrixRTC / Element Call bar pinned cleanly under top chrome when in a call.
struct sticker_picker_view {
  bool visible = false;
  std::vector<wm::rich_canvas::emoji_picker_item> items;
};

// M373: Interactive Voyage MSC2545 Sticker Grid Popover.
struct sticker_picker_overlay : scene::Node {
  nodes::Box<> card{0u};
  nodes::Box<> border_top{0u};
  nodes::Text heading{"MSC2545 Stickers", 13.0f, 0u, true};
  std::array<label_button, 8> item_btns{};
  label_button close_btn{};

  sticker_picker_overlay() {
    card.apply({.fill = true, .cornerRadius = 10.0f});
    border_top.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 3.0f});
    heading.apply({.anchor = scene::anchor::kTopLeft, .x = 14.0f, .y = 10.0f});
  }

  void sync(const theme::palette &pal, const sticker_picker_view &info, float win_w,
            app::request_queue *q) {
    if (!info.visible) {
      this->setVisible(false);
      return;
    }
    const float pw = std::min(340.0f, std::max(280.0f, win_w - 32.0f));
    const float ph = 168.0f;
    this->apply({.anchor = scene::anchor::kBottomRight,
                 .origin = scene::anchor::kBottomRight,
                 .x = -16.0f,
                 .y = -62.0f,
                 .width = pw,
                 .height = ph,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    card.setColour(pal.surface_raised);
    border_top.setColour(pal.thought_green);
    heading.setColour(pal.text_primary);
    close_btn.sync(q, app::toggle_sticker_picker{},
                   {.anchor = scene::anchor::kTopRight,
                    .origin = scene::anchor::kTopRight,
                    .x = -10.0f,
                    .y = 8.0f,
                    .width = 48.0f,
                    .height = 20.0f},
                   "Close", pal.toolbar, pal.text_secondary, 4.0f);

    for (std::size_t i = 0; i < 8u; ++i) {
      if (i < info.items.size()) {
        const float col = static_cast<float>(i % 4u);
        const float row = static_cast<float>(i / 4u);
        const std::string lbl = info.items[i].label;
        item_btns[i].sync(q, app::send_sticker_req{info.items[i].shortcode, lbl},
                          {.anchor = scene::anchor::kTopLeft,
                           .x = 10.0f + col * 80.0f,
                           .y = 40.0f + row * 56.0f,
                           .width = 74.0f,
                           .height = 50.0f},
                          lbl, pal.toolbar, pal.thought_green, 6.0f);
      } else {
        item_btns[i].setVisible(false);
      }
    }
  }

  void forEachChild(auto &&f) {
    f(card);
    f(border_top);
    f(heading);
    for (auto &b : item_btns)
      f(b);
    f(close_btn);
  }
};

struct call_status_bar : scene::Node {
  nodes::Box<> bg{0u};
  nodes::Text summary{"", 12.0f, 0u, true};
  label_button mute_btn{};
  label_button cam_btn{};
  label_button sim_q_btn{};
  label_button sim_h_btn{};
  label_button sim_f_btn{};
  label_button grid_btn{};
  label_button ratchet_btn{};
  label_button leave_btn{};

  call_status_bar() {
    bg.apply({.fill = true});
    summary.apply({.anchor = scene::anchor::kCentreLeft,
                   .origin = scene::anchor::kCentreLeft,
                   .x = 14.0f});
  }

  void sync(const theme::palette &pal, const call_view &call, float x, float y, float w,
            app::request_queue *q) {
    if (!call.active) {
      this->setVisible(false);
      return;
    }
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = w,
                 .height = 34.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    bg.setColour(pal.surface_raised);
    summary.setText(call.summary);
    summary.setColour(pal.thought_green);
    if (w >= 540.0f) {
      sim_q_btn.sync(q, app::call_set_simulcast_req{"q"},
                     {.anchor = scene::anchor::kCentreRight,
                      .origin = scene::anchor::kCentreRight,
                      .x = -256.0f,
                      .width = 24.0f,
                      .height = 24.0f},
                     "Q", call.simulcast_layer == "q" ? pal.accent_fill : pal.toolbar,
                     call.simulcast_layer == "q" ? pal.on_accent : pal.text_secondary, 4.0f);
      sim_h_btn.sync(q, app::call_set_simulcast_req{"h"},
                     {.anchor = scene::anchor::kCentreRight,
                      .origin = scene::anchor::kCentreRight,
                      .x = -228.0f,
                      .width = 24.0f,
                      .height = 24.0f},
                     "H", call.simulcast_layer == "h" ? pal.accent_fill : pal.toolbar,
                     call.simulcast_layer == "h" ? pal.on_accent : pal.text_secondary, 4.0f);
      sim_f_btn.sync(q, app::call_set_simulcast_req{"f"},
                     {.anchor = scene::anchor::kCentreRight,
                      .origin = scene::anchor::kCentreRight,
                      .x = -200.0f,
                      .width = 24.0f,
                      .height = 24.0f},
                     "F", call.simulcast_layer == "f" ? pal.accent_fill : pal.toolbar,
                     call.simulcast_layer == "f" ? pal.on_accent : pal.text_secondary, 4.0f);
      grid_btn.sync(q, app::toggle_call_grid_req{},
                    {.anchor = scene::anchor::kCentreRight,
                     .origin = scene::anchor::kCentreRight,
                     .x = -286.0f,
                     .width = 44.0f,
                     .height = 24.0f},
                    "Grid", call.grid_open ? pal.accent_fill : pal.toolbar,
                    call.grid_open ? pal.on_accent : pal.thought_green, 4.0f);
      if (w >= 640.0f) {
        ratchet_btn.sync(q, app::call_ratchet_sframe{},
                         {.anchor = scene::anchor::kCentreRight,
                          .origin = scene::anchor::kCentreRight,
                          .x = -336.0f,
                          .width = 74.0f,
                          .height = 24.0f},
                         "Rekey #" + std::to_string(call.e2ee_epoch), pal.toolbar, pal.accent,
                         4.0f);
      } else {
        ratchet_btn.setVisible(false);
      }
    } else {
      sim_q_btn.setVisible(false);
      sim_h_btn.setVisible(false);
      sim_f_btn.setVisible(false);
      grid_btn.setVisible(false);
      ratchet_btn.setVisible(false);
    }
    mute_btn.sync(q, app::call_toggle_mute{},
                  {.anchor = scene::anchor::kCentreRight,
                   .origin = scene::anchor::kCentreRight,
                   .x = -134.0f,
                   .width = 52.0f,
                   .height = 24.0f},
                  call.muted ? "Unmt" : "Mute", call.muted ? pal.accent_fill : pal.toolbar,
                  call.muted ? pal.on_accent : pal.text_primary);
    cam_btn.sync(q, app::call_toggle_video{},
                 {.anchor = scene::anchor::kCentreRight,
                  .origin = scene::anchor::kCentreRight,
                  .x = -76.0f,
                  .width = 50.0f,
                  .height = 24.0f},
                 call.video_on ? "Cam*" : "Cam", call.video_on ? pal.accent_fill : pal.toolbar,
                 call.video_on ? pal.on_accent : pal.text_primary);
    leave_btn.sync(q, app::call_toggle_join{},
                   {.anchor = scene::anchor::kCentreRight,
                    .origin = scene::anchor::kCentreRight,
                    .x = -10.0f,
                    .width = 58.0f,
                    .height = 24.0f},
                   "Leave", pal.highlight_bg, 0xFFFFFFFFu);
  }

  void forEachChild(auto &&f) {
    f(bg);
    f(summary);
    f(sim_q_btn);
    f(sim_h_btn);
    f(sim_f_btn);
    f(grid_btn);
    f(ratchet_btn);
    f(mute_btn);
    f(cam_btn);
    f(leave_btn);
  }
};

// Milestone 48: Pending Matrix room invitations strip with Accept/Reject buttons.
struct invites_banner_bar : scene::Node {
  nodes::Box<> bg{0u};
  nodes::Text summary{"", 12.0f, 0u, true};
  label_button accept_btn{};
  label_button reject_btn{};

  invites_banner_bar() {
    bg.apply({.fill = true});
    summary.apply({.anchor = scene::anchor::kCentreLeft,
                   .origin = scene::anchor::kCentreLeft,
                   .x = 14.0f});
  }

  void sync(const theme::palette &pal, const core::chat_store &store, float x, float y, float w,
            app::request_queue *q) {
    if (store.pending_invites.empty()) {
      this->setVisible(false);
      return;
    }
    const auto &inv = store.pending_invites.front();
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = w,
                 .height = 34.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    bg.setColour(pal.surface_raised);
    std::string txt = "Invite: " + inv.room_name;
    if (!inv.inviter.empty())
      txt += " from " + inv.inviter;
    if (store.pending_invites.size() > 1u)
      txt += " (+" + std::to_string(store.pending_invites.size() - 1u) + ")";
    summary.setText(std::move(txt));
    summary.setColour(pal.accent);
    accept_btn.sync(q, app::accept_invite_req{inv.id.value},
                    {.anchor = scene::anchor::kCentreRight,
                     .origin = scene::anchor::kCentreRight,
                     .x = -76.0f,
                     .width = 60.0f,
                     .height = 24.0f},
                    "Accept", pal.accent_fill, pal.on_accent);
    reject_btn.sync(q, app::reject_invite_req{inv.id.value},
                    {.anchor = scene::anchor::kCentreRight,
                     .origin = scene::anchor::kCentreRight,
                     .x = -10.0f,
                     .width = 58.0f,
                     .height = 24.0f},
                    "Reject", pal.toolbar, pal.text_primary);
  }

  void forEachChild(auto &&f) {
    f(bg);
    f(summary);
    f(accept_btn);
    f(reject_btn);
  }
};

// M228: Live Agentic Run Stepper HUD Bar (Phase, Tokens, Cost, IDE Diff jump & Stop button).
struct agent_run_stepper_bar : scene::Node {
  nodes::Box<> bg{0u};
  nodes::Text hud_lbl{"", 12.0f, 0u, true};
  label_button ide_btn{};
  label_button stop_btn{};

  agent_run_stepper_bar() {
    bg.apply({.fill = true});
    hud_lbl.apply({.anchor = scene::anchor::kCentreLeft,
                   .origin = scene::anchor::kCentreLeft,
                   .x = 14.0f});
  }

  void sync(const theme::palette &pal, const canvas_overlay_view &cnv, float x, float y, float w,
            app::request_queue *q) {
    if (!cnv.agent_run_active) {
      this->setVisible(false);
      return;
    }
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x,
                 .y = y,
                 .width = w,
                 .height = 32.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    bg.setColour(pal.surface_raised);
    hud_lbl.setText(cnv.agent_run_hud);
    hud_lbl.setColour(pal.accent);
    ide_btn.sync(q, app::wm_apply_preset{2},
                 {.anchor = scene::anchor::kCentreRight,
                  .origin = scene::anchor::kCentreRight,
                  .x = -74.0f,
                  .width = 62.0f,
                  .height = 22.0f},
                 "IDE Diff", pal.toolbar, pal.thought_green, 4.0f);
    stop_btn.sync(q, app::agent_run_cancel_req{},
                  {.anchor = scene::anchor::kCentreRight,
                   .origin = scene::anchor::kCentreRight,
                   .x = -10.0f,
                   .width = 56.0f,
                   .height = 22.0f},
                  "Stop", pal.highlight_bg, 0xFFFFFFFFu, 4.0f);
  }

  void forEachChild(auto &&f) {
    f(bg);
    f(hud_lbl);
    f(ide_btn);
    f(stop_btn);
  }
};

// Floating Quasi-WM PiP overlay card (e.g. Progressive Radio PiP in bottom-right).
struct floating_pip_card : scene::Node {
  nodes::Box<> card{0u};
  nodes::Box<> accent_bar{0u};
  nodes::Text heading{"", 12.5f, 0u, true};
  nodes::Text subline{"", 11.5f, 0u, false};
  label_button play_btn{};
  label_button next_btn{};
  label_button close_btn{};

  floating_pip_card() {
    card.apply({.fill = true, .cornerRadius = 10.0f});
    accent_bar.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 3.0f});
    heading.apply({.anchor = scene::anchor::kTopLeft, .x = 12.0f, .y = 10.0f});
    subline.apply({.anchor = scene::anchor::kTopLeft, .x = 12.0f, .y = 30.0f});
  }

  void sync(const theme::palette &pal, const wm::workspace_manager &wm_mgr,
            const radio_view &radio, app::request_queue *q) {
    const wm::floating_pane *active = nullptr;
    for (const auto &fp : wm_mgr.floating_panes()) {
      if (fp.visible) {
        active = &fp;
        break;
      }
    }
    if (!active) {
      this->setVisible(false);
      return;
    }
    this->apply({.anchor = scene::anchor::kBottomRight,
                 .origin = scene::anchor::kBottomRight,
                 .x = -16.0f,
                 .y = -62.0f,
                 .width = 290.0f,
                 .height = 88.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    card.setColour(pal.surface_raised);
    accent_bar.setColour(pal.accent);
    heading.setText("PiP: " + radio.station_name);
    heading.setColour(pal.text_primary);
    std::string sub = radio.now_playing;
    if (sub.size() > 36)
      sub = sub.substr(0, 33) + "...";
    subline.setText(sub);
    subline.setColour(pal.text_secondary);

    play_btn.sync(q, app::radio_toggle_play{},
                  {.anchor = scene::anchor::kBottomLeft,
                   .origin = scene::anchor::kBottomLeft,
                   .x = 12.0f,
                   .y = -10.0f,
                   .width = 64.0f,
                   .height = 26.0f},
                  radio.playing ? "Stop" : "Play", pal.accent_fill, pal.on_accent);
    next_btn.sync(q, app::radio_next{},
                  {.anchor = scene::anchor::kBottomLeft,
                   .origin = scene::anchor::kBottomLeft,
                   .x = 84.0f,
                   .y = -10.0f,
                   .width = 56.0f,
                   .height = 26.0f},
                  "Next", pal.toolbar, pal.text_primary);
    close_btn.sync(q, app::wm_toggle_radio_pip{},
                   {.anchor = scene::anchor::kBottomRight,
                    .origin = scene::anchor::kBottomRight,
                    .x = -12.0f,
                    .y = -10.0f,
                    .width = 52.0f,
                    .height = 26.0f},
                   "Hide", pal.toolbar, pal.text_secondary);
  }

  void forEachChild(auto &&f) {
    f(card);
    f(accent_bar);
    f(heading);
    f(subline);
    f(play_btn);
    f(next_btn);
    f(close_btn);
  }
};

// Milestone 128: Floating MatrixRTC / Jingle Call PiP Card rendered via wm::rich_canvas model.
struct call_pip_card : scene::Node {
  nodes::Box<> card{0u};
  nodes::Box<> accent_bar{0u};
  nodes::Text heading{"", 12.5f, 0u, true};
  nodes::Text metrics{"", 11.0f, 0u, false};
  label_button mute_btn{};
  label_button video_btn{};
  label_button end_btn{};

  call_pip_card() {
    card.apply({.fill = true, .cornerRadius = 10.0f});
    accent_bar.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 3.0f});
    heading.apply({.anchor = scene::anchor::kTopLeft, .x = 12.0f, .y = 10.0f});
    metrics.apply({.anchor = scene::anchor::kTopLeft, .x = 12.0f, .y = 30.0f});
  }

  void sync(const theme::palette &pal, const call_view &call, float win_w, float win_h,
            app::request_queue *q) {
    const auto vm = wm::rich_canvas::build_call_pip_view(
        {0.0f, 0.0f, win_w, win_h}, call.active && call.pip_active,
        call.phase_label.empty() ? "Connected" : call.phase_label, call.participants,
        call.e2ee_epoch, call.stun_ok, call.rtt_ms, call.muted, call.video_on);
    if (!vm.visible) {
      this->setVisible(false);
      return;
    }
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = vm.bounds.x,
                 .y = vm.bounds.y,
                 .width = vm.bounds.w,
                 .height = vm.bounds.h,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    card.setColour(pal.surface_raised);
    accent_bar.setColour(call.stun_ok ? pal.thought_green : pal.accent);
    heading.setText(vm.title);
    heading.setColour(pal.text_primary);
    metrics.setText(vm.metrics_line);
    metrics.setColour(pal.text_secondary);

    mute_btn.sync(q, app::call_toggle_mute{},
                  {.anchor = scene::anchor::kTopLeft,
                   .x = vm.mute_hit.x - vm.bounds.x,
                   .y = vm.mute_hit.y - vm.bounds.y,
                   .width = vm.mute_hit.w,
                   .height = vm.mute_hit.h},
                  call.muted ? "Unmute" : "Mute", pal.toolbar, pal.text_primary);
    video_btn.sync(q, app::call_toggle_video{},
                   {.anchor = scene::anchor::kTopLeft,
                    .x = vm.video_hit.x - vm.bounds.x,
                    .y = vm.video_hit.y - vm.bounds.y,
                    .width = vm.video_hit.w,
                    .height = vm.video_hit.h},
                   call.video_on ? "Cam Off" : "Cam On", pal.toolbar, pal.accent);
    end_btn.sync(q, app::call_toggle_join{},
                 {.anchor = scene::anchor::kTopLeft,
                  .x = vm.end_hit.x - vm.bounds.x,
                  .y = vm.end_hit.y - vm.bounds.y,
                  .width = vm.end_hit.w,
                  .height = vm.end_hit.h},
                 "Leave", pal.highlight_bg, 0xFFFFFFFFu);
  }

  void forEachChild(auto &&f) {
    f(card);
    f(accent_bar);
    f(heading);
    f(metrics);
    f(mute_btn);
    f(video_btn);
    f(end_btn);
  }
};

struct divider_bar : nodes::Box<> {
  app::request_queue *sink = nullptr;
  std::uint32_t split_id = 0;
  wm::split_axis axis = wm::split_axis::horizontal;
  bool active_drag = false;

  divider_bar() : nodes::Box<>(0u) {}

  [[nodiscard]] bool acceptsInput() const { return true; }
  [[nodiscard]] bool hoverChangesAppearance() const { return true; }
  [[nodiscard]] bool onClick(float, float) {
    if (sink && split_id != 0)
      sink->push(app::wm_nudge_split{split_id, 0.05f});
    return true;
  }

  void bind_split(app::request_queue *q, std::uint32_t id,
                  wm::split_axis ax = wm::split_axis::horizontal, bool drag = false) noexcept {
    sink = q;
    split_id = id;
    axis = ax;
    active_drag = drag;
  }
};

// Snapshot passed from controller to render the Voyage E2EE & Transport Inspector overlay.
struct e2ee_panel_view {
  bool visible = false;
  std::string curve25519_short;
  std::string ed25519_short;
  std::string cross_signing_short;
  std::string recovery_key_short;
  std::string recovery_key_full;
  std::string sas_preview;
  bool sas_active = false;
  std::string sas_status;
  std::string proxy_label;
  std::string tls_label;
  std::string test_status;
  std::string pq_summary;
};

struct e2ee_inspector_overlay : scene::Node {
  nodes::Box<> card{0u};
  nodes::Box<> border_top{0u};
  nodes::Text heading{"E2EE & Post-Quantum Security (0% Rust)", 14.0f, 0u, true};
  nodes::Text line_keys{"", 12.0f, 0u, false};
  nodes::Text line_xsign{"", 12.0f, 0u, false};
  nodes::Text line_ssss{"", 12.0f, 0u, false};
  nodes::Text line_sas{"", 12.0f, 0u, false};
  nodes::Text line_net{"", 12.0f, 0u, false};
  nodes::Text line_pq{"", 11.5f, 0u, true};
  nodes::Text line_test{"", 12.0f, 0u, true};
  label_button btn_rotate{};
  label_button btn_proxy{};
  label_button btn_sas_primary{};
  label_button btn_sas_cancel{};
  label_button btn_backup{};
  label_button btn_xsign{};
  label_button btn_ssss{};
  label_button btn_pq_test{};
  label_button btn_pq_rekey{};
  label_button btn_test{};
  label_button btn_close{};

  e2ee_inspector_overlay() {
    card.apply({.fill = true, .cornerRadius = 10.0f});
    border_top.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 3.0f});
    heading.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 14.0f});
    line_keys.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 40.0f});
    line_xsign.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 60.0f});
    line_ssss.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 80.0f});
    line_sas.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 100.0f});
    line_net.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 120.0f});
    line_pq.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 142.0f});
    line_test.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 164.0f});
  }

  void sync(const theme::palette &pal, const e2ee_panel_view &info, float win_w,
            app::request_queue *q) {
    if (!info.visible) {
      this->setVisible(false);
      return;
    }
    const float panel_w = std::min(520.0f, std::max(340.0f, win_w - 32.0f));
    const float panel_h = 304.0f;
    this->apply({.anchor = scene::anchor::kTopRight,
                 .origin = scene::anchor::kTopRight,
                 .x = -16.0f,
                 .y = 54.0f,
                 .width = panel_w,
                 .height = panel_h,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    card.setColour(pal.surface_raised);
    border_top.setColour(pal.accent);
    heading.setColour(pal.text_primary);
    line_keys.setText("Curve25519: " + info.curve25519_short + "  |  Ed25519: " + info.ed25519_short);
    line_keys.setColour(pal.text_secondary);
    line_xsign.setText("Cross-Signing MSK: " + info.cross_signing_short);
    line_xsign.setColour(pal.text_secondary);
    line_ssss.setText("SSSS Recovery Key: " + info.recovery_key_short);
    line_ssss.setColour(pal.text_secondary);
    std::string sas = "SAS v1: " + info.sas_preview;
    if (sas.size() > 62)
      sas = sas.substr(0, 59) + "...";
    line_sas.setText(sas);
    line_sas.setColour(pal.accent);
    line_net.setText("Transport: " + info.proxy_label + "  |  TLS: " + info.tls_label);
    line_net.setColour(pal.text_secondary);
    line_pq.setText(info.pq_summary.empty()
                        ? "PQ Stack: ML-KEM-768 + XMSS-SHAKE-128 + PQ Double Ratchet"
                        : info.pq_summary);
    line_pq.setColour(pal.accent);
    line_test.setText("Self-Test: " + info.test_status);
    line_test.setColour(pal.thought_green);

    btn_pq_test.sync(q, app::e2ee_run_pq_test{},
                     {.anchor = scene::anchor::kBottomLeft,
                      .origin = scene::anchor::kBottomLeft,
                      .x = 16.0f,
                      .y = -84.0f,
                      .width = 132.0f,
                      .height = 26.0f},
                     "PQ KEM+Sig Test", pal.toolbar, pal.accent);
    btn_pq_rekey.sync(q, app::e2ee_pq_ratchet_rekey{},
                      {.anchor = scene::anchor::kBottomLeft,
                       .origin = scene::anchor::kBottomLeft,
                       .x = 156.0f,
                       .y = -84.0f,
                       .width = 138.0f,
                       .height = 26.0f},
                      "PQ Ratchet Rekey", pal.toolbar, pal.thought_green);

    btn_rotate.sync(q, app::e2ee_rotate_keys{},
                    {.anchor = scene::anchor::kBottomLeft,
                     .origin = scene::anchor::kBottomLeft,
                     .x = 16.0f,
                     .y = -14.0f,
                     .width = 98.0f,
                     .height = 30.0f},
                    "Rotate Keys", pal.toolbar, pal.text_primary);
    btn_proxy.sync(q, app::cycle_proxy_mode{},
                   {.anchor = scene::anchor::kBottomLeft,
                    .origin = scene::anchor::kBottomLeft,
                    .x = 122.0f,
                    .y = -14.0f,
                    .width = 96.0f,
                    .height = 30.0f},
                   "Cycle Proxy", pal.toolbar, pal.text_primary);
    btn_test.sync(q, app::e2ee_run_self_test{},
                  {.anchor = scene::anchor::kBottomLeft,
                   .origin = scene::anchor::kBottomLeft,
                   .x = 226.0f,
                   .y = -14.0f,
                   .width = 96.0f,
                   .height = 30.0f},
                  "Verify E2EE", pal.accent_fill, pal.on_accent);
    if (info.sas_active) {
      btn_sas_primary.sync(q, app::e2ee_confirm_sas{true},
                           {.anchor = scene::anchor::kBottomLeft,
                            .origin = scene::anchor::kBottomLeft,
                            .x = 16.0f,
                            .y = -50.0f,
                            .width = 112.0f,
                            .height = 28.0f},
                           "They Match!", pal.thought_green, 0xFF000000u);
      btn_sas_cancel.sync(q, app::e2ee_confirm_sas{false},
                          {.anchor = scene::anchor::kBottomLeft,
                           .origin = scene::anchor::kBottomLeft,
                           .x = 136.0f,
                           .y = -50.0f,
                           .width = 96.0f,
                           .height = 28.0f},
                          "Mismatch", pal.highlight_bg, 0xFFFFFFFFu);
      btn_backup.setVisible(false);
      btn_xsign.setVisible(false);
      btn_ssss.setVisible(false);
    } else {
      btn_sas_primary.sync(q, app::e2ee_start_sas{},
                           {.anchor = scene::anchor::kBottomLeft,
                            .origin = scene::anchor::kBottomLeft,
                            .x = 16.0f,
                            .y = -50.0f,
                            .width = 112.0f,
                            .height = 28.0f},
                           "Start SAS", pal.toolbar, pal.accent);
      btn_sas_cancel.setVisible(false);
      btn_backup.sync(q, app::e2ee_backup_upload{},
                      {.anchor = scene::anchor::kBottomLeft,
                       .origin = scene::anchor::kBottomLeft,
                       .x = 136.0f,
                       .y = -50.0f,
                       .width = 92.0f,
                       .height = 28.0f},
                      "Key Backup", pal.toolbar, pal.thought_green);
      btn_xsign.sync(q, app::e2ee_xsign_upload{},
                     {.anchor = scene::anchor::kBottomLeft,
                      .origin = scene::anchor::kBottomLeft,
                      .x = 236.0f,
                      .y = -50.0f,
                      .width = 94.0f,
                      .height = 28.0f},
                     "Cross-Sign", pal.toolbar, pal.text_primary);
      btn_ssss.sync(q, app::e2ee_ssss_upload{},
                    {.anchor = scene::anchor::kBottomLeft,
                     .origin = scene::anchor::kBottomLeft,
                     .x = 338.0f,
                     .y = -50.0f,
                     .width = 76.0f,
                     .height = 28.0f},
                    "SSSS Up", pal.toolbar, pal.accent);
    }
    btn_close.sync(q, app::toggle_e2ee_panel{},
                   {.anchor = scene::anchor::kBottomRight,
                    .origin = scene::anchor::kBottomRight,
                    .x = -14.0f,
                    .y = -14.0f,
                    .width = 64.0f,
                    .height = 30.0f},
                   "Close", pal.toolbar, pal.text_secondary);
  }

  void forEachChild(auto &&f) {
    f(card);
    f(border_top);
    f(heading);
    f(line_keys);
    f(line_xsign);
    f(line_ssss);
    f(line_sas);
    f(line_net);
    f(line_pq);
    f(line_test);
    f(btn_rotate);
    f(btn_proxy);
    f(btn_sas_primary);
    f(btn_sas_cancel);
    f(btn_backup);
    f(btn_xsign);
    f(btn_ssss);
    f(btn_pq_test);
    f(btn_pq_rekey);
    f(btn_test);
    f(btn_close);
  }
};

// Milestone 154: Dedicated Interactive SAS 7-Emoji Verification Modal Overlay
// rendered over Voyage Skia via wm::rich_canvas::build_sas_modal_view.
struct sas_modal_overlay : scene::Node {
  nodes::Box<> card{0u};
  nodes::Box<> accent_bar{0u};
  nodes::Text heading{"Verify Device (SAS v1)", 14.0f, 0u, true};
  nodes::Text subtitle{"", 11.5f, 0u, false};
  nodes::Text status_line{"", 11.0f, 0u, false};
  std::array<nodes::Box<>, 7> tile_bgs = {
      nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u},
      nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u},
  };
  std::array<nodes::Text, 7> tile_labels = {
      nodes::Text{"", 11.5f, 0u, true}, nodes::Text{"", 11.5f, 0u, true},
      nodes::Text{"", 11.5f, 0u, true}, nodes::Text{"", 11.5f, 0u, true},
      nodes::Text{"", 11.5f, 0u, true}, nodes::Text{"", 11.5f, 0u, true},
      nodes::Text{"", 11.5f, 0u, true},
  };
  label_button btn_match{};
  label_button btn_mismatch{};
  label_button btn_apply_4s{};
  label_button btn_close{};

  sas_modal_overlay() {
    card.apply({.fill = true, .cornerRadius = 12.0f});
    accent_bar.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 3.0f});
    heading.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 14.0f});
    subtitle.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 38.0f});
    status_line.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 56.0f});
  }

  void sync(const theme::palette &pal, const e2ee_panel_view &info, float win_w, float win_h,
            app::request_queue *q) {
    const auto tokens = wm::rich_canvas::split_sas_emoji_tokens(info.sas_preview);
    const auto vm = wm::rich_canvas::build_sas_modal_view(
        {0.0f, 0.0f, win_w, win_h}, info.sas_active && !tokens.empty(), "@peer:matrix",
        info.sas_status.empty() ? "PEER" : info.sas_status, tokens, info.sas_status);
    if (!vm.visible) {
      this->setVisible(false);
      return;
    }
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = vm.panel_bounds.x,
                 .y = vm.panel_bounds.y,
                 .width = vm.panel_bounds.w,
                 .height = vm.panel_bounds.h,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    card.setColour(pal.surface_raised);
    accent_bar.setColour(pal.accent);
    heading.setText(vm.title);
    heading.setColour(pal.text_primary);
    subtitle.setText(vm.peer_subtitle);
    subtitle.setColour(pal.text_secondary);
    status_line.setText(vm.status_text);
    status_line.setColour(pal.accent);

    for (std::size_t i = 0; i < tile_bgs.size(); ++i) {
      if (i < vm.tiles.size()) {
        const auto &t = vm.tiles[i];
        tile_bgs[i].apply({.anchor = scene::anchor::kTopLeft,
                           .x = t.bounds.x - vm.panel_bounds.x,
                           .y = t.bounds.y - vm.panel_bounds.y,
                           .width = t.bounds.w,
                           .height = t.bounds.h,
                           .relativeSize = scene::axes::kNone,
                           .cornerRadius = 8.0f,
                           .background = pal.toolbar,
                           .visible = true});
        tile_labels[i].apply({.anchor = scene::anchor::kTopLeft,
                              .x = t.bounds.x - vm.panel_bounds.x + 8.0f,
                              .y = t.bounds.y - vm.panel_bounds.y + 14.0f,
                              .visible = true});
        tile_labels[i].setText(t.label);
        tile_labels[i].setColour(pal.text_primary);
      } else {
        tile_bgs[i].setVisible(false);
        tile_labels[i].setVisible(false);
      }
    }

    btn_match.sync(q, app::e2ee_confirm_sas{true},
                   {.anchor = scene::anchor::kTopLeft,
                    .x = vm.match_btn.x - vm.panel_bounds.x,
                    .y = vm.match_btn.y - vm.panel_bounds.y,
                    .width = vm.match_btn.w,
                    .height = vm.match_btn.h},
                   "They Match!", pal.thought_green, 0xFF000000u);
    btn_mismatch.sync(q, app::e2ee_confirm_sas{false},
                      {.anchor = scene::anchor::kTopLeft,
                       .x = vm.mismatch_btn.x - vm.panel_bounds.x,
                       .y = vm.mismatch_btn.y - vm.panel_bounds.y,
                       .width = vm.mismatch_btn.w,
                       .height = vm.mismatch_btn.h},
                      "Mismatch", pal.highlight_bg, 0xFFFFFFFFu);
    if (!info.recovery_key_full.empty()) {
      btn_apply_4s.sync(q, app::sas_apply_recovery_key_req{info.recovery_key_full},
                        {.anchor = scene::anchor::kTopRight,
                         .origin = scene::anchor::kTopRight,
                         .x = -16.0f,
                         .y = 14.0f,
                         .width = 104.0f,
                         .height = 24.0f},
                        "Apply 4S Key", pal.toolbar, pal.accent, 4.0f);
    } else {
      btn_apply_4s.setVisible(false);
    }
    btn_close.sync(q, app::toggle_e2ee_panel{},
                   {.anchor = scene::anchor::kTopLeft,
                    .x = vm.cancel_btn.x - vm.panel_bounds.x,
                    .y = vm.cancel_btn.y - vm.panel_bounds.y,
                    .width = vm.cancel_btn.w,
                    .height = vm.cancel_btn.h},
                   "Close", pal.toolbar, pal.text_secondary);
  }

  void forEachChild(auto &&f) {
    f(card);
    f(accent_bar);
    f(heading);
    f(subtitle);
    f(status_line);
    for (auto &b : tile_bgs)
      f(b);
    for (auto &l : tile_labels)
      f(l);
    f(btn_match);
    f(btn_mismatch);
    f(btn_apply_4s);
    f(btn_close);
  }
};

// Snapshot for Human-in-the-Loop (HITL) agent tool approval card.
struct tool_approval_view {
  bool visible = false;
  std::string tool_name;
  std::string risk_label;
  std::string preview_detail;
};

struct tool_approval_overlay : scene::Node {
  nodes::Box<> card{0u};
  nodes::Box<> warn_bar{0u};
  nodes::Text heading{"Agent Tool Approval Required (Cordis Guard)", 13.5f, 0u, true};
  nodes::Text line_tool{"", 12.5f, 0u, true};
  nodes::Text line_detail{"", 11.5f, 0u, false};
  label_button btn_approve{};
  label_button btn_always{};
  label_button btn_deny{};

  tool_approval_overlay() {
    card.apply({.fill = true, .cornerRadius = 10.0f});
    warn_bar.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 4.0f});
    heading.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 14.0f});
    line_tool.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 40.0f});
    line_detail.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 62.0f});
  }

  void sync(const theme::palette &pal, const tool_approval_view &info, float win_w,
            app::request_queue *q) {
    if (!info.visible) {
      this->setVisible(false);
      return;
    }
    const float card_w = std::min(460.0f, std::max(300.0f, win_w - 32.0f));
    this->apply({.anchor = scene::anchor::kBottomRight,
                 .origin = scene::anchor::kBottomRight,
                 .x = -16.0f,
                 .y = -158.0f,
                 .width = card_w,
                 .height = 134.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    card.setColour(pal.surface_raised);
    warn_bar.setColour(pal.highlight_bg);
    heading.setColour(pal.text_primary);
    line_tool.setText(info.tool_name + "  [" + info.risk_label + "]");
    line_tool.setColour(pal.accent);
    std::string det = info.preview_detail;
    if (det.size() > 64)
      det = det.substr(0, 61) + "...";
    line_detail.setText(det);
    line_detail.setColour(pal.text_secondary);

    btn_approve.sync(q, app::approve_pending_tool{false},
                     {.anchor = scene::anchor::kBottomLeft,
                      .origin = scene::anchor::kBottomLeft,
                      .x = 16.0f,
                      .y = -14.0f,
                      .width = 106.0f,
                      .height = 30.0f},
                     "Approve Once", pal.thought_green, 0xFF000000u);
    btn_always.sync(q, app::approve_pending_tool{true},
                    {.anchor = scene::anchor::kBottomLeft,
                     .origin = scene::anchor::kBottomLeft,
                     .x = 130.0f,
                     .y = -14.0f,
                     .width = 104.0f,
                     .height = 30.0f},
                    "Always Allow", pal.accent_fill, pal.on_accent);
    btn_deny.sync(q, app::deny_pending_tool{},
                  {.anchor = scene::anchor::kBottomRight,
                   .origin = scene::anchor::kBottomRight,
                   .x = -16.0f,
                   .y = -14.0f,
                   .width = 72.0f,
                   .height = 30.0f},
                  "Deny", pal.highlight_bg, 0xFFFFFFFFu);
  }

  void forEachChild(auto &&f) {
    f(card);
    f(warn_bar);
    f(heading);
    f(line_tool);
    f(line_detail);
    f(btn_approve);
    f(btn_always);
    f(btn_deny);
  }
};

// Snapshot for interactive Swarm Board & Ecosystem Applets overlay panel.
struct swarm_panel_view {
  bool visible = false;
  std::string swarm_summary;
  std::string ecosystem_summary;
  std::string mcp_summary;
  std::string mission_summary;
  std::string active_agent_mode = "build";
  std::vector<std::string> board_lines;
};

struct swarm_ecosystem_overlay : scene::Node {
  nodes::Box<> card{0u};
  nodes::Box<> border_top{0u};
  nodes::Text heading{"Agent Mission Control & Swarm Board (M202)", 13.5f, 0u, true};
  nodes::Text line_swarm{"", 11.5f, 0u, false};
  nodes::Text line_eco{"", 11.5f, 0u, false};
  nodes::Text line_mcp{"", 11.5f, 0u, false};
  nodes::Text line_mission{"", 11.0f, 0u, true};
  std::array<nodes::Text, 3> board_rows = {
      nodes::Text{"", 11.0f, 0u, false},
      nodes::Text{"", 11.0f, 0u, false},
      nodes::Text{"", 11.0f, 0u, false},
  };
  std::array<label_button, 3> mode_btns{};
  label_button btn_snapshot{};
  label_button btn_rescan{};
  label_button btn_ide_preset{};
  label_button btn_spawn{};
  label_button btn_ping_browser{};
  label_button btn_ping_radio{};
  label_button btn_close{};

  swarm_ecosystem_overlay() {
    card.apply({.fill = true, .cornerRadius = 10.0f});
    border_top.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 3.0f});
    heading.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 14.0f});
    line_swarm.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 40.0f});
    line_eco.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 60.0f});
    line_mcp.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 80.0f});
    line_mission.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 102.0f});
    for (std::size_t i = 0; i < board_rows.size(); ++i) {
      board_rows[i].apply(
          {.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 126.0f + static_cast<float>(i) * 20.0f});
    }
  }

  void sync(const theme::palette &pal, const swarm_panel_view &info, float win_w,
            app::request_queue *q) {
    if (!info.visible) {
      this->setVisible(false);
      return;
    }
    const float panel_w = std::min(520.0f, std::max(340.0f, win_w - 32.0f));
    this->apply({.anchor = scene::anchor::kTopRight,
                 .origin = scene::anchor::kTopRight,
                 .x = -16.0f,
                 .y = 54.0f,
                 .width = panel_w,
                 .height = 286.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    card.setColour(pal.surface_raised);
    border_top.setColour(pal.badge_agent);
    heading.setColour(pal.text_primary);

    auto clip = [](std::string s, std::size_t n) {
      if (s.size() > n)
        s = s.substr(0, n - 3) + "...";
      return s;
    };
    line_swarm.setText(clip(info.swarm_summary, 68));
    line_swarm.setColour(pal.accent);
    line_eco.setText(clip(info.ecosystem_summary, 68));
    line_eco.setColour(pal.text_secondary);
    line_mcp.setText(clip(info.mcp_summary, 68));
    line_mcp.setColour(pal.thought_green);
    line_mission.setText(clip(info.mission_summary, 68));
    line_mission.setColour(pal.accent);

    for (std::size_t i = 0; i < board_rows.size(); ++i) {
      if (i < info.board_lines.size()) {
        board_rows[i].setText(clip(info.board_lines[i], 68));
        board_rows[i].setColour(pal.text_primary);
        board_rows[i].setVisible(true);
      } else {
        board_rows[i].setVisible(false);
      }
    }

    static constexpr std::array<std::pair<const char *, const char *>, 3> kModes = {{
        {"build", "Build"},
        {"plan", "Plan"},
        {"explore", "Explore"},
    }};
    for (std::size_t mi = 0; mi < 3u; ++mi) {
      const bool active = (info.active_agent_mode == kModes[mi].first);
      mode_btns[mi].sync(q, app::set_agent_mode_req{kModes[mi].first},
                         {.anchor = scene::anchor::kBottomLeft,
                          .origin = scene::anchor::kBottomLeft,
                          .x = 16.0f + static_cast<float>(mi) * 76.0f,
                          .y = -52.0f,
                          .width = 70.0f,
                          .height = 26.0f},
                         kModes[mi].second, active ? pal.badge_agent : pal.toolbar,
                         active ? 0xFFFFFFFFu : pal.text_primary);
    }
    btn_snapshot.sync(q, app::create_snapshot_req{"ui-mission"},
                      {.anchor = scene::anchor::kBottomLeft,
                       .origin = scene::anchor::kBottomLeft,
                       .x = 248.0f,
                       .y = -52.0f,
                       .width = 96.0f,
                       .height = 26.0f},
                      "+ Snapshot", pal.toolbar, pal.thought_green);
    btn_rescan.sync(q, app::workspace_rescan_files{},
                    {.anchor = scene::anchor::kBottomLeft,
                     .origin = scene::anchor::kBottomLeft,
                     .x = 350.0f,
                     .y = -52.0f,
                     .width = 74.0f,
                     .height = 26.0f},
                    "Rescan", pal.toolbar, pal.accent);
    btn_ide_preset.sync(q, app::wm_apply_preset{2},
                        {.anchor = scene::anchor::kBottomLeft,
                         .origin = scene::anchor::kBottomLeft,
                         .x = 430.0f,
                         .y = -52.0f,
                         .width = 74.0f,
                         .height = 26.0f},
                        "IDE Split", pal.accent_fill, pal.on_accent);

    btn_spawn.sync(q, app::swarm_spawn_demo{},
                   {.anchor = scene::anchor::kBottomLeft,
                    .origin = scene::anchor::kBottomLeft,
                    .x = 16.0f,
                    .y = -14.0f,
                    .width = 112.0f,
                    .height = 30.0f},
                   "+ Spawn Worker", pal.accent_fill, pal.on_accent);
    btn_ping_browser.sync(q, app::ecosystem_ping_applet{"progressive.browser"},
                          {.anchor = scene::anchor::kBottomLeft,
                           .origin = scene::anchor::kBottomLeft,
                           .x = 136.0f,
                           .y = -14.0f,
                           .width = 100.0f,
                           .height = 30.0f},
                          "Ping Browser", pal.toolbar, pal.text_primary);
    btn_ping_radio.sync(q, app::ecosystem_ping_applet{"progressive.radio"},
                        {.anchor = scene::anchor::kBottomLeft,
                         .origin = scene::anchor::kBottomLeft,
                         .x = 244.0f,
                         .y = -14.0f,
                         .width = 92.0f,
                         .height = 30.0f},
                        "Ping Radio", pal.toolbar, pal.text_primary);
    btn_close.sync(q, app::toggle_swarm_panel{},
                   {.anchor = scene::anchor::kBottomRight,
                    .origin = scene::anchor::kBottomRight,
                    .x = -14.0f,
                    .y = -14.0f,
                    .width = 64.0f,
                    .height = 30.0f},
                   "Close", pal.toolbar, pal.text_secondary);
  }

  void forEachChild(auto &&f) {
    f(card);
    f(border_top);
    f(heading);
    f(line_swarm);
    f(line_eco);
    f(line_mcp);
    f(line_mission);
    for (auto &r : board_rows)
      f(r);
    for (auto &m : mode_btns)
      f(m);
    f(btn_snapshot);
    f(btn_rescan);
    f(btn_ide_preset);
    f(btn_spawn);
    f(btn_ping_browser);
    f(btn_ping_radio);
    f(btn_close);
  }
};

// Unobtrusive Issue #51 agentic coding onboarding strip (AGENTS.md non-invasive envelope).
struct agents_hint_bar : scene::Node {
  nodes::Box<> bg{0u};
  nodes::Text text{"", 11.5f, 0u, false};
  label_button btn_setup{};
  label_button btn_dismiss{};

  agents_hint_bar() {
    bg.apply({.fill = true, .cornerRadius = 6.0f});
    text.apply({.anchor = scene::anchor::kCentreLeft, .origin = scene::anchor::kCentreLeft, .x = 12.0f});
  }

  void sync(const theme::palette &pal, std::string_view hint, float x, float y, float w,
            app::request_queue *q) {
    if (hint.empty()) {
      this->setVisible(false);
      return;
    }
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = x + 8.0f,
                 .y = y + 2.0f,
                 .width = std::max(w - 16.0f, 180.0f),
                 .height = 30.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    bg.setColour(pal.surface_raised);
    std::string clipped(hint);
    if (clipped.size() > 74)
      clipped = clipped.substr(0, 71) + "...";
    text.setText(clipped);
    text.setColour(pal.text_secondary);
    btn_setup.sync(q, app::init_noninvasive_workspace{},
                   {.anchor = scene::anchor::kCentreRight,
                    .origin = scene::anchor::kCentreRight,
                    .x = -34.0f,
                    .width = 112.0f,
                    .height = 22.0f},
                   "Setup AGENTS.md", pal.accent_fill, pal.on_accent);
    btn_dismiss.sync(q, app::dismiss_agents_md_hint{},
                     {.anchor = scene::anchor::kCentreRight,
                      .origin = scene::anchor::kCentreRight,
                      .x = -6.0f,
                      .width = 22.0f,
                      .height = 22.0f},
                     "x", pal.toolbar, pal.text_secondary);
  }

  void forEachChild(auto &&f) {
    f(bg);
    f(text);
    f(btn_setup);
    f(btn_dismiss);
  }
};

// Milestone 30: Interactive Matrix Public Room Directory & Create/Join overlay.
struct room_directory_overlay : scene::Node {
  nodes::Box<> card{0u};
  nodes::Box<> border_top{0u};
  nodes::Text heading{"Matrix Room Directory & Create", 13.5f, 0u, true};
  nodes::Text status_line{"", 11.5f, 0u, false};
  std::array<nodes::Text, 4> room_labels = {
      nodes::Text{"", 11.5f, 0u, false},
      nodes::Text{"", 11.5f, 0u, false},
      nodes::Text{"", 11.5f, 0u, false},
      nodes::Text{"", 11.5f, 0u, false},
  };
  std::array<label_button, 4> join_btns{};
  label_button btn_refresh{};
  label_button btn_create{};
  label_button btn_close{};

  room_directory_overlay() {
    card.apply({.fill = true, .cornerRadius = 10.0f});
    border_top.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 3.0f});
    heading.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 14.0f});
    status_line.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 38.0f});
    for (std::size_t i = 0; i < room_labels.size(); ++i) {
      room_labels[i].apply(
          {.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 66.0f + static_cast<float>(i) * 28.0f});
    }
  }

  void sync(const theme::palette &pal, const rooms_panel_view &info, float win_w,
            app::request_queue *q) {
    if (!info.visible) {
      this->setVisible(false);
      return;
    }
    const float panel_w = std::min(500.0f, std::max(320.0f, win_w - 32.0f));
    this->apply({.anchor = scene::anchor::kTopRight,
                 .origin = scene::anchor::kTopRight,
                 .x = -16.0f,
                 .y = 54.0f,
                 .width = panel_w,
                 .height = 232.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    card.setColour(pal.surface_raised);
    border_top.setColour(pal.badge_matrix);
    heading.setColour(pal.text_primary);
    status_line.setText(info.status_line);
    status_line.setColour(info.online ? pal.thought_green : pal.text_secondary);

    for (std::size_t i = 0; i < room_labels.size(); ++i) {
      if (i < info.rooms.size()) {
        const auto &r = info.rooms[i];
        std::string lbl = r.name + " (" + std::to_string(r.members) + ")";
        if (lbl.size() > 48)
          lbl = lbl.substr(0, 45) + "...";
        room_labels[i].setText(lbl);
        room_labels[i].setColour(pal.text_primary);
        room_labels[i].setVisible(true);
        join_btns[i].sync(q, app::directory_join_room{r.room_id, r.name},
                          {.anchor = scene::anchor::kTopRight,
                           .origin = scene::anchor::kTopRight,
                           .x = -14.0f,
                           .y = 62.0f + static_cast<float>(i) * 28.0f,
                           .width = 56.0f,
                           .height = 22.0f},
                          "Join", pal.accent_fill, pal.on_accent, 4.0f);
      } else {
        room_labels[i].setVisible(false);
        join_btns[i].setVisible(false);
      }
    }

    btn_refresh.sync(q, app::directory_refresh{},
                     {.anchor = scene::anchor::kBottomLeft,
                      .origin = scene::anchor::kBottomLeft,
                      .x = 16.0f,
                      .y = -14.0f,
                      .width = 114.0f,
                      .height = 30.0f},
                     "Refresh List", pal.toolbar, pal.text_primary);
    btn_create.sync(q, app::directory_create_e2ee_room{"New E2EE Room"},
                    {.anchor = scene::anchor::kBottomLeft,
                     .origin = scene::anchor::kBottomLeft,
                     .x = 138.0f,
                     .y = -14.0f,
                     .width = 128.0f,
                     .height = 30.0f},
                    "+ New E2EE Room", pal.thought_green, 0xFF000000u);
    btn_close.sync(q, app::toggle_rooms_panel{},
                   {.anchor = scene::anchor::kBottomRight,
                    .origin = scene::anchor::kBottomRight,
                    .x = -14.0f,
                    .y = -14.0f,
                    .width = 64.0f,
                    .height = 30.0f},
                   "Close", pal.toolbar, pal.text_secondary);
  }

  void forEachChild(auto &&f) {
    f(card);
    f(border_top);
    f(heading);
    f(status_line);
    for (auto &rl : room_labels)
      f(rl);
    for (auto &jb : join_btns)
      f(jb);
    f(btn_refresh);
    f(btn_create);
    f(btn_close);
  }
};

// Milestone 34: Interactive Multi-Account Switcher overlay (1-click Matrix/IRC/XMPP + Proxy switch).
struct accounts_switcher_overlay : scene::Node {
  nodes::Box<> card{0u};
  nodes::Box<> border_top{0u};
  nodes::Text heading{"Multi-Account Switcher (Per-Account Proxy)", 13.5f, 0u, true};
  nodes::Text summary_line{"", 11.5f, 0u, false};
  std::array<nodes::Text, 4> acct_labels = {
      nodes::Text{"", 11.5f, 0u, false},
      nodes::Text{"", 11.5f, 0u, false},
      nodes::Text{"", 11.5f, 0u, false},
      nodes::Text{"", 11.5f, 0u, false},
  };
  std::array<label_button, 4> switch_btns{};
  label_button btn_add_tor{};
  label_button btn_add_irc{};
  label_button btn_filter_rooms{};
  label_button btn_close{};

  accounts_switcher_overlay() {
    card.apply({.fill = true, .cornerRadius = 10.0f});
    border_top.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 3.0f});
    heading.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 14.0f});
    summary_line.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 38.0f});
    for (std::size_t i = 0; i < acct_labels.size(); ++i) {
      acct_labels[i].apply(
          {.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 66.0f + static_cast<float>(i) * 28.0f});
    }
  }

  void sync(const theme::palette &pal, const accounts_panel_view &info, float win_w,
            app::request_queue *q) {
    if (!info.visible) {
      this->setVisible(false);
      return;
    }
    const float panel_w = std::min(500.0f, std::max(320.0f, win_w - 32.0f));
    this->apply({.anchor = scene::anchor::kTopRight,
                 .origin = scene::anchor::kTopRight,
                 .x = -16.0f,
                 .y = 54.0f,
                 .width = panel_w,
                 .height = 232.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    card.setColour(pal.surface_raised);
    border_top.setColour(pal.accent);
    heading.setColour(pal.text_primary);
    summary_line.setText(info.active_summary);
    summary_line.setColour(pal.thought_green);

    for (std::size_t i = 0; i < acct_labels.size(); ++i) {
      if (i < info.accounts.size()) {
        const auto &a = info.accounts[i];
        std::string lbl = "[" + a.badge + "] " + a.alias + " (" + a.username + ") | " +
                          a.proxy_label + " [" + std::to_string(a.room_count) + "r";
        if (a.unread_count > 0)
          lbl += "," + std::to_string(a.unread_count) + "u";
        lbl += "]";
        if (lbl.size() > 54)
          lbl = lbl.substr(0, 51) + "...";
        acct_labels[i].setText(lbl);
        acct_labels[i].setColour(a.active ? pal.accent : pal.text_primary);
        acct_labels[i].setVisible(true);
        switch_btns[i].sync(q, app::switch_account_profile{a.alias},
                            {.anchor = scene::anchor::kTopRight,
                             .origin = scene::anchor::kTopRight,
                             .x = -14.0f,
                             .y = 62.0f + static_cast<float>(i) * 28.0f,
                             .width = 64.0f,
                             .height = 22.0f},
                            a.active ? "Active" : "Switch",
                            a.active ? pal.thought_green : pal.accent_fill,
                            a.active ? 0xFF000000u : pal.on_accent, 4.0f);
      } else {
        acct_labels[i].setVisible(false);
        switch_btns[i].setVisible(false);
      }
    }

    btn_add_tor.sync(q, app::add_quick_account_profile{core::protocol_kind::matrix, true},
                     {.anchor = scene::anchor::kBottomLeft,
                      .origin = scene::anchor::kBottomLeft,
                      .x = 16.0f,
                      .y = -14.0f,
                      .width = 112.0f,
                      .height = 30.0f},
                     "+ Tor Matrix", pal.toolbar, pal.accent);
    btn_add_irc.sync(q, app::add_quick_account_profile{core::protocol_kind::irc, false},
                     {.anchor = scene::anchor::kBottomLeft,
                      .origin = scene::anchor::kBottomLeft,
                      .x = 136.0f,
                      .y = -14.0f,
                      .width = 86.0f,
                      .height = 30.0f},
                     "+ IRCv3", pal.toolbar, pal.text_primary);
    btn_filter_rooms.sync(q, app::toggle_account_room_filter{},
                          {.anchor = scene::anchor::kBottomLeft,
                           .origin = scene::anchor::kBottomLeft,
                           .x = 230.0f,
                           .y = -14.0f,
                           .width = 116.0f,
                           .height = 30.0f},
                          info.filter_active ? "Filter: Active" : "Filter: All",
                          info.filter_active ? pal.accent_fill : pal.toolbar,
                          info.filter_active ? pal.on_accent : pal.text_primary);
    btn_close.sync(q, app::toggle_accounts_panel{},
                   {.anchor = scene::anchor::kBottomRight,
                    .origin = scene::anchor::kBottomRight,
                    .x = -14.0f,
                    .y = -14.0f,
                    .width = 64.0f,
                    .height = 30.0f},
                   "Close", pal.toolbar, pal.text_secondary);
  }

  void forEachChild(auto &&f) {
    f(card);
    f(border_top);
    f(heading);
    f(summary_line);
    for (auto &al : acct_labels)
      f(al);
    for (auto &sb : switch_btns)
      f(sb);
    f(btn_add_tor);
    f(btn_add_irc);
    f(btn_filter_rooms);
    f(btn_close);
  }
};

// Milestone 37: Structured Timeline Search (from:, has:link|code|media) & Room Exporter overlay.
struct search_export_overlay : scene::Node {
  nodes::Box<> card{0u};
  nodes::Box<> border_top{0u};
  nodes::Text heading{"Timeline Search & Room Export", 13.5f, 0u, true};
  nodes::Text summary_line{"", 11.5f, 0u, false};
  label_button chip_all{};
  label_button chip_link{};
  label_button chip_code{};
  label_button chip_media{};
  std::array<nodes::Text, 4> hit_rows = {
      nodes::Text{"", 11.0f, 0u, false},
      nodes::Text{"", 11.0f, 0u, false},
      nodes::Text{"", 11.0f, 0u, false},
      nodes::Text{"", 11.0f, 0u, false},
  };
  std::array<label_button, 4> hit_jump_btns{};
  nodes::Text export_line{"", 11.0f, 0u, false};
  label_button btn_export_json{};
  label_button btn_export_txt{};
  label_button btn_close{};

  search_export_overlay() {
    card.apply({.fill = true, .cornerRadius = 10.0f});
    border_top.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 3.0f});
    heading.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 14.0f});
    summary_line.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 38.0f});
    for (std::size_t i = 0; i < hit_rows.size(); ++i) {
      hit_rows[i].apply(
          {.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 92.0f + static_cast<float>(i) * 20.0f});
    }
    export_line.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 176.0f});
  }

  void sync(const theme::palette &pal, const search_panel_view &info, float win_w,
            app::request_queue *q) {
    if (!info.visible) {
      this->setVisible(false);
      return;
    }
    const float panel_w = std::min(500.0f, std::max(320.0f, win_w - 32.0f));
    this->apply({.anchor = scene::anchor::kTopRight,
                 .origin = scene::anchor::kTopRight,
                 .x = -16.0f,
                 .y = 54.0f,
                 .width = panel_w,
                 .height = 248.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    card.setColour(pal.surface_raised);
    border_top.setColour(pal.accent);
    heading.setColour(pal.text_primary);
    summary_line.setText(info.summary_line);
    summary_line.setColour(pal.accent);

    auto chip_bg = [&](std::string_view key) {
      return info.active_query == key ? pal.accent_fill : pal.toolbar;
    };
    auto chip_fg = [&](std::string_view key) {
      return info.active_query == key ? pal.on_accent : pal.text_primary;
    };
    chip_all.sync(q, app::search_set_query{""},
                  {.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 60.0f, .width = 48.0f, .height = 22.0f},
                  "All", chip_bg(""), chip_fg(""), 4.0f);
    chip_link.sync(q, app::search_set_query{"has:link"},
                   {.anchor = scene::anchor::kTopLeft, .x = 70.0f, .y = 60.0f, .width = 74.0f, .height = 22.0f},
                   "has:link", chip_bg("has:link"), chip_fg("has:link"), 4.0f);
    chip_code.sync(q, app::search_set_query{"has:code"},
                   {.anchor = scene::anchor::kTopLeft, .x = 150.0f, .y = 60.0f, .width = 78.0f, .height = 22.0f},
                   "has:code", chip_bg("has:code"), chip_fg("has:code"), 4.0f);
    chip_media.sync(q, app::search_set_query{"has:media"},
                    {.anchor = scene::anchor::kTopLeft, .x = 234.0f, .y = 60.0f, .width = 86.0f, .height = 22.0f},
                    "has:media", chip_bg("has:media"), chip_fg("has:media"), 4.0f);

    for (std::size_t i = 0; i < hit_rows.size(); ++i) {
      if (i < info.hit_lines.size()) {
        std::string ln = info.hit_lines[i];
        if (ln.size() > 54)
          ln = ln.substr(0, 51) + "...";
        hit_rows[i].setText(ln);
        hit_rows[i].setColour(pal.text_primary);
        hit_rows[i].setVisible(true);
        if (i < info.hit_event_ids.size() && !info.hit_event_ids[i].empty()) {
          hit_jump_btns[i].sync(q, app::jump_to_event_req{info.hit_event_ids[i]},
                                {.anchor = scene::anchor::kTopRight,
                                 .origin = scene::anchor::kTopRight,
                                 .x = -14.0f,
                                 .y = 88.0f + static_cast<float>(i) * 20.0f,
                                 .width = 48.0f,
                                 .height = 18.0f},
                                "Jump", pal.toolbar, pal.accent, 4.0f);
        } else {
          hit_jump_btns[i].setVisible(false);
        }
      } else {
        hit_rows[i].setVisible(false);
        hit_jump_btns[i].setVisible(false);
      }
    }
    export_line.setText(info.export_status);
    export_line.setColour(pal.thought_green);
    export_line.setVisible(!info.export_status.empty());

    btn_export_json.sync(q, app::export_active_room{false},
                         {.anchor = scene::anchor::kBottomLeft,
                          .origin = scene::anchor::kBottomLeft,
                          .x = 16.0f,
                          .y = -14.0f,
                          .width = 104.0f,
                          .height = 30.0f},
                         "Export JSON", pal.accent_fill, pal.on_accent);
    btn_export_txt.sync(q, app::export_active_room{true},
                        {.anchor = scene::anchor::kBottomLeft,
                         .origin = scene::anchor::kBottomLeft,
                         .x = 128.0f,
                         .y = -14.0f,
                         .width = 96.0f,
                         .height = 30.0f},
                        "Export TXT", pal.toolbar, pal.text_primary);
    btn_close.sync(q, app::toggle_search_panel{},
                   {.anchor = scene::anchor::kBottomRight,
                    .origin = scene::anchor::kBottomRight,
                    .x = -14.0f,
                    .y = -14.0f,
                    .width = 64.0f,
                    .height = 30.0f},
                   "Close", pal.toolbar, pal.text_secondary);
  }

  void forEachChild(auto &&f) {
    f(card);
    f(border_top);
    f(heading);
    f(summary_line);
    f(chip_all);
    f(chip_link);
    f(chip_code);
    f(chip_media);
    for (auto &hr : hit_rows)
      f(hr);
    for (auto &jb : hit_jump_btns)
      f(jb);
    f(export_line);
    f(btn_export_json);
    f(btn_export_txt);
    f(btn_close);
  }
};

// Milestone 112: Unified Cmd/Ctrl+K Quick-Switcher Overlay (Rooms, Commands, Code Symbols, Browser Tabs).
struct quick_switcher_overlay : scene::Node {
  nodes::Box<> card{0u};
  nodes::Box<> border_top{0u};
  nodes::Text heading{"Quick Switcher (Cmd/Ctrl+K - 4 Indexes)", 13.5f, 0u, true};
  nodes::Text summary_line{"", 11.5f, 0u, false};
  label_button chip_all{};
  label_button chip_rooms{};
  label_button chip_cmds{};
  label_button chip_code{};
  label_button chip_web{};
  std::array<label_button, 5> hit_btns{};
  label_button btn_close{};

  quick_switcher_overlay() {
    card.apply({.fill = true, .cornerRadius = 10.0f});
    border_top.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 3.0f});
    heading.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 14.0f});
    summary_line.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 38.0f});
  }

  void sync(const theme::palette &pal, const quick_switcher_view &info, float win_w,
            app::request_queue *q) {
    if (!info.visible) {
      this->setVisible(false);
      return;
    }
    const float panel_w = std::min(520.0f, std::max(340.0f, win_w - 32.0f));
    this->apply({.anchor = scene::anchor::kTopRight,
                 .origin = scene::anchor::kTopRight,
                 .x = -16.0f,
                 .y = 54.0f,
                 .width = panel_w,
                 .height = 286.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    card.setColour(pal.surface_raised);
    border_top.setColour(pal.accent);
    heading.setColour(pal.text_primary);
    summary_line.setText(info.summary);
    summary_line.setColour(pal.accent);

    auto cbg = [&](std::string_view k) { return info.query == k ? pal.accent_fill : pal.toolbar; };
    auto cfg = [&](std::string_view k) { return info.query == k ? pal.on_accent : pal.text_primary; };
    chip_all.sync(q, app::quick_switch_query{""},
                  {.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 60.0f, .width = 48.0f, .height = 22.0f},
                  "All", cbg(""), cfg(""), 4.0f);
    chip_rooms.sync(q, app::quick_switch_query{"prog"},
                    {.anchor = scene::anchor::kTopLeft, .x = 70.0f, .y = 60.0f, .width = 62.0f, .height = 22.0f},
                    "Rooms", cbg("prog"), cfg("prog"), 4.0f);
    chip_cmds.sync(q, app::quick_switch_query{"/mls"},
                   {.anchor = scene::anchor::kTopLeft, .x = 138.0f, .y = 60.0f, .width = 58.0f, .height = 22.0f},
                   "Cmds", cbg("/mls"), cfg("/mls"), 4.0f);
    chip_code.sync(q, app::quick_switch_query{"vault"},
                   {.anchor = scene::anchor::kTopLeft, .x = 202.0f, .y = 60.0f, .width = 58.0f, .height = 22.0f},
                   "Code", cbg("vault"), cfg("vault"), 4.0f);
    chip_web.sync(q, app::quick_switch_query{"about"},
                  {.anchor = scene::anchor::kTopLeft, .x = 266.0f, .y = 60.0f, .width = 56.0f, .height = 22.0f},
                  "Web", cbg("about"), cfg("about"), 4.0f);

    for (std::size_t i = 0; i < hit_btns.size(); ++i) {
      if (i < info.hits.size()) {
        const auto &h = info.hits[i];
        std::string lbl = "[" + h.kind + "] " + h.title + " - " + h.detail;
        if (lbl.size() > 62u)
          lbl = lbl.substr(0, 59u) + "...";
        hit_btns[i].sync(q, app::quick_switch_select{h.kind, h.id},
                         {.anchor = scene::anchor::kTopLeft,
                          .x = 16.0f,
                          .y = 90.0f + static_cast<float>(i) * 28.0f,
                          .width = panel_w - 32.0f,
                          .height = 24.0f},
                         lbl, pal.toolbar, pal.text_primary, 4.0f);
      } else {
        hit_btns[i].setVisible(false);
      }
    }
    btn_close.sync(q, app::toggle_quick_switcher{},
                   {.anchor = scene::anchor::kBottomRight,
                    .origin = scene::anchor::kBottomRight,
                    .x = -14.0f,
                    .y = -12.0f,
                    .width = 64.0f,
                    .height = 28.0f},
                   "Close", pal.toolbar, pal.text_secondary);
  }

  void forEachChild(auto &&f) {
    f(card);
    f(border_top);
    f(heading);
    f(summary_line);
    f(chip_all);
    f(chip_rooms);
    f(chip_cmds);
    f(chip_code);
    f(chip_web);
    for (auto &hb : hit_btns)
      f(hb);
    f(btn_close);
  }
};

// Complete Voyage + Quasi-WM application window.
struct theme_studio_view {
  bool visible = false;
  std::uint8_t surface_mode = 0;
  std::uint8_t accent_preset = 0;
  std::string accent_name = "Cyan";
  std::string syntax_palette = "voyage-dark";
  std::string keymap_label = "KEYS";
};

// M195: Interactive Voyage Skia Theme Studio Overlay (3 surfaces, 10 direct accent swatches,
// syntax palette cycler, modal keymap cycler & full 30-accent cycle).
struct theme_studio_overlay : scene::Node {
  nodes::Box<> card{0u};
  nodes::Box<> border_top{0u};
  nodes::Text heading{"Voyage Theme Studio (Live UI v3)", 14.0f, 0u, true};
  nodes::Text subtitle{"", 11.5f, 0u, false};
  nodes::Text lbl_surface{"Surface Mode", 11.5f, 0u, true};
  std::array<label_button, 3> surface_btns{};
  nodes::Text lbl_accents{"Voyage Accents (30 presets)", 11.5f, 0u, true};
  std::array<label_button, 10> swatch_btns{};
  label_button btn_next_accent{};
  label_button btn_syntax{};
  label_button btn_keymap{};
  label_button btn_close{};

  theme_studio_overlay() {
    card.apply({.fill = true, .cornerRadius = 10.0f});
    border_top.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 3.0f});
    heading.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 14.0f});
    subtitle.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 36.0f});
    lbl_surface.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 60.0f});
    lbl_accents.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 116.0f});
  }

  void sync(const theme::palette &pal, const theme_studio_view &info, float win_w,
            app::request_queue *q) {
    if (!info.visible) {
      this->setVisible(false);
      return;
    }
    const float panel_w = std::min(380.0f, std::max(300.0f, win_w - 32.0f));
    const float panel_h = 286.0f;
    this->apply({.anchor = scene::anchor::kTopRight,
                 .origin = scene::anchor::kTopRight,
                 .x = -16.0f,
                 .y = 52.0f,
                 .width = panel_w,
                 .height = panel_h,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    card.setColour(pal.surface_raised);
    border_top.setColour(pal.accent);
    heading.setColour(pal.text_primary);
    subtitle.setText("Accent: " + info.accent_name + " | Syntax: " + info.syntax_palette +
                     " | Keys: " + info.keymap_label);
    subtitle.setColour(pal.text_secondary);
    lbl_surface.setColour(pal.accent);
    lbl_accents.setColour(pal.accent);

    static constexpr std::array<const char *, 3> kSurfaces = {"Dark", "OLED Black", "Light"};
    for (std::size_t i = 0; i < 3u; ++i) {
      const bool active = (info.surface_mode == static_cast<std::uint8_t>(i));
      surface_btns[i].sync(
          q, app::set_surface_mode_req{static_cast<std::uint8_t>(i)},
          {.anchor = scene::anchor::kTopLeft,
           .x = 16.0f + static_cast<float>(i) * 114.0f,
           .y = 80.0f,
           .width = 106.0f,
           .height = 26.0f},
          kSurfaces[i], active ? pal.accent_fill : pal.toolbar,
          active ? pal.on_accent : pal.text_primary);
    }

    static constexpr std::array<std::uint8_t, 10> kSwatchIdx = {0, 1, 4, 9, 12, 16, 19, 22, 25, 28};
    for (std::size_t i = 0; i < 10u; ++i) {
      const std::uint8_t pid = kSwatchIdx[i];
      const auto &entry = theme::voyage_accents[pid];
      const float col = static_cast<float>(i % 5u);
      const float row = static_cast<float>(i / 5u);
      const bool sel = (info.accent_preset == pid);
      const std::uint32_t fg = (pid == 22u || pid == 28u) ? 0xFF000000u : 0xFFFFFFFFu;
      swatch_btns[i].sync(
          q, app::set_accent_preset_req{pid},
          {.anchor = scene::anchor::kTopLeft,
           .x = 16.0f + col * 69.0f,
           .y = 136.0f + row * 32.0f,
           .width = 63.0f,
           .height = 26.0f},
          sel ? ("*" + std::string(entry.name.substr(0, 6)))
              : std::string(entry.name.substr(0, 7)),
          entry.color, fg);
    }

    btn_next_accent.sync(q, app::cycle_accent{},
                         {.anchor = scene::anchor::kBottomLeft,
                          .origin = scene::anchor::kBottomLeft,
                          .x = 16.0f,
                          .y = -48.0f,
                          .width = 110.0f,
                          .height = 26.0f},
                         "Next Accent", pal.toolbar, pal.accent);
    btn_syntax.sync(q, app::cycle_syntax_palette{},
                    {.anchor = scene::anchor::kBottomLeft,
                     .origin = scene::anchor::kBottomLeft,
                     .x = 132.0f,
                     .y = -48.0f,
                     .width = 112.0f,
                     .height = 26.0f},
                    "Syntax Palette", pal.toolbar, pal.text_primary);
    btn_keymap.sync(q, app::cycle_keymap_profile{},
                    {.anchor = scene::anchor::kBottomLeft,
                     .origin = scene::anchor::kBottomLeft,
                     .x = 250.0f,
                     .y = -48.0f,
                     .width = 104.0f,
                     .height = 26.0f},
                    "Keys: " + info.keymap_label, pal.toolbar, pal.thought_green);
    btn_close.sync(q, app::toggle_theme_studio{},
                   {.anchor = scene::anchor::kBottomRight,
                    .origin = scene::anchor::kBottomRight,
                    .x = -16.0f,
                    .y = -14.0f,
                    .width = 80.0f,
                    .height = 26.0f},
                   "Close", pal.accent_fill, pal.on_accent);
  }

  void forEachChild(auto &&f) {
    f(card);
    f(border_top);
    f(heading);
    f(subtitle);
    f(lbl_surface);
    for (auto &b : surface_btns)
      f(b);
    f(lbl_accents);
    for (auto &s : swatch_btns)
      f(s);
    f(btn_next_accent);
    f(btn_syntax);
    f(btn_keymap);
    f(btn_close);
  }
};

struct emoji_picker_view {
  bool visible = false;
  std::string active_category = "Reactions";
  std::vector<wm::rich_canvas::emoji_picker_item> items;
};

// M199: Interactive Voyage Emoji & MSC2545 Custom Emote Picker Popover.
struct emoji_picker_overlay : scene::Node {
  nodes::Box<> card{0u};
  nodes::Box<> border_top{0u};
  nodes::Text heading{"Voyage Emoji & Emotes", 13.0f, 0u, true};
  std::array<label_button, 4> cat_btns{};
  std::array<label_button, 12> item_btns{};
  label_button close_btn{};

  emoji_picker_overlay() {
    card.apply({.fill = true, .cornerRadius = 10.0f});
    border_top.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 3.0f});
    heading.apply({.anchor = scene::anchor::kTopLeft, .x = 14.0f, .y = 10.0f});
  }

  void sync(const theme::palette &pal, const emoji_picker_view &info, float win_w,
            app::request_queue *q) {
    if (!info.visible) {
      this->setVisible(false);
      return;
    }
    const float pw = std::min(340.0f, std::max(280.0f, win_w - 32.0f));
    const float ph = 210.0f;
    this->apply({.anchor = scene::anchor::kBottomRight,
                 .origin = scene::anchor::kBottomRight,
                 .x = -16.0f,
                 .y = -62.0f,
                 .width = pw,
                 .height = ph,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    card.setColour(pal.surface_raised);
    border_top.setColour(pal.accent);
    heading.setColour(pal.text_primary);
    close_btn.sync(q, app::toggle_emoji_picker{},
                   {.anchor = scene::anchor::kTopRight,
                    .origin = scene::anchor::kTopRight,
                    .x = -10.0f,
                    .y = 8.0f,
                    .width = 48.0f,
                    .height = 20.0f},
                   "Close", pal.toolbar, pal.text_secondary, 4.0f);

    static constexpr std::array<const char *, 4> kCats = {"Recent", "Reactions", "Dev/AI", "Status"};
    for (std::size_t i = 0; i < 4u; ++i) {
      const bool active = (info.active_category == kCats[i]);
      cat_btns[i].sync(q, app::select_emoji_category{kCats[i]},
                       {.anchor = scene::anchor::kTopLeft,
                        .x = 12.0f + static_cast<float>(i) * 78.0f,
                        .y = 36.0f,
                        .width = 72.0f,
                        .height = 22.0f},
                       kCats[i], active ? pal.accent_fill : pal.toolbar,
                       active ? pal.on_accent : pal.text_secondary, 4.0f);
    }

    for (std::size_t i = 0; i < 12u; ++i) {
      if (i < info.items.size()) {
        const float col = static_cast<float>(i % 3u);
        const float row = static_cast<float>(i / 3u);
        item_btns[i].sync(q, app::pick_emoji_req{info.items[i].shortcode},
                          {.anchor = scene::anchor::kTopLeft,
                           .x = 12.0f + col * 104.0f,
                           .y = 68.0f + row * 32.0f,
                           .width = 98.0f,
                           .height = 26.0f},
                          info.items[i].label + " " + info.items[i].shortcode.substr(0, 6),
                          pal.toolbar, pal.text_primary, 5.0f);
      } else {
        item_btns[i].setVisible(false);
      }
    }
  }

  void forEachChild(auto &&f) {
    f(card);
    f(border_top);
    f(heading);
    f(close_btn);
    for (auto &c : cat_btns)
      f(c);
    for (auto &b : item_btns)
      f(b);
  }
};

struct members_roster_view {
  bool visible = false;
  core::room_id room_id;
  std::string room_name;
  std::vector<wm::rich_canvas::room_roster_entry> members;
  std::vector<std::pair<core::event_id, std::string>> pinned_items;
};

// M207: Interactive Room Members Roster (Creator/Admin/Mod/User Power Levels) & Pins Overlay.
struct members_roster_overlay : scene::Node {
  nodes::Box<> card{0u};
  nodes::Box<> border_top{0u};
  nodes::Text heading{"Room Members & Pins", 13.5f, 0u, true};
  nodes::Text subtitle{"", 11.0f, 0u, false};
  std::array<label_button, 6> member_btns{};
  nodes::Text pins_hdr{"Pinned Events", 11.5f, 0u, true};
  std::array<label_button, 2> unpin_btns{};
  label_button close_btn{};

  members_roster_overlay() {
    card.apply({.fill = true, .cornerRadius = 10.0f});
    border_top.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 3.0f});
    heading.apply({.anchor = scene::anchor::kTopLeft, .x = 14.0f, .y = 12.0f});
    subtitle.apply({.anchor = scene::anchor::kTopLeft, .x = 14.0f, .y = 32.0f});
    pins_hdr.apply({.anchor = scene::anchor::kTopLeft, .x = 14.0f, .y = 228.0f});
  }

  void sync(const theme::palette &pal, const members_roster_view &info, float win_w,
            app::request_queue *q) {
    if (!info.visible) {
      this->setVisible(false);
      return;
    }
    const float pw = std::min(380.0f, std::max(300.0f, win_w - 32.0f));
    const float ph = 312.0f;
    this->apply({.anchor = scene::anchor::kTopRight,
                 .origin = scene::anchor::kTopRight,
                 .x = -16.0f,
                 .y = 54.0f,
                 .width = pw,
                 .height = ph,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    card.setColour(pal.surface_raised);
    border_top.setColour(pal.accent);
    heading.setColour(pal.text_primary);
    subtitle.setText(info.room_name + " | " + std::to_string(info.members.size()) +
                     " member(s) | " + std::to_string(info.pinned_items.size()) + " pin(s)");
    subtitle.setColour(pal.text_secondary);
    pins_hdr.setColour(pal.accent);

    close_btn.sync(q, app::toggle_members_panel{},
                   {.anchor = scene::anchor::kTopRight,
                    .origin = scene::anchor::kTopRight,
                    .x = -10.0f,
                    .y = 10.0f,
                    .width = 50.0f,
                    .height = 22.0f},
                   "Close", pal.toolbar, pal.text_secondary, 4.0f);

    for (std::size_t i = 0; i < 6u; ++i) {
      if (i < info.members.size()) {
        const auto &m = info.members[i];
        std::string lbl = "[" + m.role_badge + "] " + m.display_name + " (" + m.presence_badge + ")";
        if (lbl.size() > 42u)
          lbl = lbl.substr(0, 39u) + "...";
        const std::uint32_t fg = m.is_creator ? pal.highlight_bg
                                              : (m.power_level >= 50 ? pal.accent : pal.text_primary);
        member_btns[i].sync(q, app::insert_mention_req{m.user_id},
                            {.anchor = scene::anchor::kTopLeft,
                             .x = 14.0f,
                             .y = 54.0f + static_cast<float>(i) * 28.0f,
                             .width = pw - 28.0f,
                             .height = 24.0f},
                            lbl, pal.toolbar, fg, 4.0f);
      } else {
        member_btns[i].setVisible(false);
      }
    }

    for (std::size_t i = 0; i < 2u; ++i) {
      if (i < info.pinned_items.size()) {
        std::string pv = info.pinned_items[i].second;
        if (pv.size() > 34u)
          pv = pv.substr(0, 31u) + "...";
        unpin_btns[i].sync(q, app::toggle_pin_event_req{info.room_id, info.pinned_items[i].first},
                           {.anchor = scene::anchor::kTopLeft,
                            .x = 14.0f,
                            .y = 248.0f + static_cast<float>(i) * 28.0f,
                            .width = pw - 28.0f,
                            .height = 24.0f},
                           "Unpin: " + pv, pal.toolbar, pal.thought_green, 4.0f);
      } else {
        unpin_btns[i].setVisible(false);
      }
    }
  }

  void forEachChild(auto &&f) {
    f(card);
    f(border_top);
    f(heading);
    f(subtitle);
    f(close_btn);
    for (auto &mb : member_btns)
      f(mb);
    f(pins_hdr);
    for (auto &ub : unpin_btns)
      f(ub);
  }
};

// M219: Interactive Rich Media Lightbox Overlay (Gallery Prev/Next, Zoom +/-, Rotate 90, E2EE/EXIF).
struct media_lightbox_view {
  bool visible = false;
  std::string filename;
  std::string mxc_url;
  std::string meta_line;
  std::string badge_line;
  int zoom_pct = 100;
  int rotation_deg = 0;
  std::size_t index = 0;
  std::size_t total = 0;
};

struct media_lightbox_overlay : scene::Node {
  nodes::Box<> backdrop{0xCC000000u};
  nodes::Box<> card{0u};
  nodes::Box<> border_top{0u};
  nodes::Text heading{"", 14.0f, 0u, true};
  nodes::Text meta_lbl{"", 11.5f, 0u, false};
  nodes::Box<> stage_box{0u};
  nodes::Image<decoded_media_source> preview_img{decoded_media_source{}, nodes::fit::cover{}};
  nodes::Text stage_hint{"", 12.0f, 0u, false};
  label_button prev_btn{};
  label_button next_btn{};
  label_button zoom_out_btn{};
  label_button zoom_in_btn{};
  label_button rot_btn{};
  label_button close_btn{};

  media_lightbox_overlay() {
    backdrop.apply({.fill = true});
    card.apply({.fill = true, .cornerRadius = 10.0f});
    border_top.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 3.0f});
    heading.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 14.0f});
    meta_lbl.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 36.0f});
    preview_img.keepBox(true);
    stage_hint.apply({.anchor = scene::anchor::kCentre, .origin = scene::anchor::kCentre});
  }

  void sync(const theme::palette &pal, const media_lightbox_view &v,
            const std::map<std::string, skia::Sp<skia::SkImage>, std::less<>> &decoded_images,
            float win_w, float win_h, app::request_queue *q) {
    if (!v.visible) {
      this->setVisible(false);
      return;
    }
    const float cw = std::clamp(win_w - 80.0f, 360.0f, 640.0f);
    const float ch = std::clamp(win_h - 100.0f, 260.0f, 440.0f);
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = (win_w - cw) * 0.5f,
                 .y = (win_h - ch) * 0.5f,
                 .width = cw,
                 .height = ch,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    backdrop.setVisible(false);
    card.setColour(pal.surface_raised);
    border_top.setColour(pal.accent);
    heading.setText("Media Lightbox [" + std::to_string(v.index + 1u) + "/" +
                    std::to_string(std::max<std::size_t>(v.total, 1u)) + "] " + v.filename);
    heading.setColour(pal.text_primary);
    meta_lbl.setText(v.meta_line + " | " + v.badge_line);
    meta_lbl.setColour(pal.thought_green);

    const float st_h = std::max(ch - 116.0f, 100.0f);
    stage_box.apply({.anchor = scene::anchor::kTopLeft,
                     .x = 16.0f,
                     .y = 60.0f,
                     .width = cw - 32.0f,
                     .height = st_h,
                     .relativeSize = scene::axes::kNone,
                     .cornerRadius = 6.0f,
                     .background = pal.canvas,
                     .visible = true});
    if (const auto it = decoded_images.find(v.mxc_url); it != decoded_images.end() && it->second) {
      const float scale = std::clamp(static_cast<float>(v.zoom_pct) / 100.0f, 0.5f, 1.8f);
      const float iw = std::min(cw - 48.0f, 180.0f * scale);
      const float ih = std::min(st_h - 16.0f, 140.0f * scale);
      if (preview_img.source().key != v.mxc_url ||
          preview_img.source().images != &decoded_images) {
        preview_img.setSource(decoded_media_source{&decoded_images, v.mxc_url});
      }
      preview_img.apply({.anchor = scene::anchor::kTopLeft,
                         .x = (cw - iw) * 0.5f,
                         .y = 60.0f + (st_h - ih) * 0.5f,
                         .width = iw,
                         .height = ih,
                         .relativeSize = scene::axes::kNone,
                         .visible = true});
      stage_hint.setVisible(false);
    } else {
      preview_img.setVisible(false);
      stage_hint.setText("Zoom " + std::to_string(v.zoom_pct) + "% | Rot " +
                         std::to_string(v.rotation_deg) + " deg | " + v.mxc_url);
      stage_hint.setColour(pal.text_secondary);
      stage_hint.setVisible(true);
    }

    const float by = ch - 40.0f;
    prev_btn.sync(q, app::lightbox_step_req{-1},
                  {.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = by, .width = 52.0f, .height = 26.0f},
                  "Prev", pal.toolbar, pal.text_primary);
    next_btn.sync(q, app::lightbox_step_req{1},
                  {.anchor = scene::anchor::kTopLeft, .x = 74.0f, .y = by, .width = 52.0f, .height = 26.0f},
                  "Next", pal.toolbar, pal.text_primary);
    zoom_out_btn.sync(q, app::lightbox_zoom_req{-0.25f},
                      {.anchor = scene::anchor::kTopLeft, .x = 136.0f, .y = by, .width = 36.0f, .height = 26.0f},
                      "Z-", pal.toolbar, pal.accent);
    zoom_in_btn.sync(q, app::lightbox_zoom_req{0.25f},
                     {.anchor = scene::anchor::kTopLeft, .x = 178.0f, .y = by, .width = 36.0f, .height = 26.0f},
                     "Z+", pal.toolbar, pal.accent);
    rot_btn.sync(q, app::lightbox_rotate_req{},
                 {.anchor = scene::anchor::kTopLeft, .x = 220.0f, .y = by, .width = 64.0f, .height = 26.0f},
                 "Rot 90", pal.toolbar, pal.text_primary);
    close_btn.sync(q, app::close_media_lightbox_req{},
                   {.anchor = scene::anchor::kTopRight,
                    .origin = scene::anchor::kTopRight,
                    .x = -16.0f,
                    .y = by,
                    .width = 64.0f,
                    .height = 26.0f},
                   "Close", pal.accent_fill, pal.on_accent);
  }

  void forEachChild(auto &&f) {
    f(backdrop);
    f(card);
    f(border_top);
    f(heading);
    f(meta_lbl);
    f(stage_box);
    f(preview_img);
    f(stage_hint);
    f(prev_btn);
    f(next_btn);
    f(zoom_out_btn);
    f(zoom_in_btn);
    f(rot_btn);
    f(close_btn);
  }
};

// M221: Interactive MatrixRTC Live Call Video-Grid Overlay (VAD Active-Speaker Ring + Simulcast).
struct call_grid_overlay : scene::Node {
  nodes::Box<> card{0u};
  nodes::Box<> border_top{0u};
  nodes::Text heading{"MatrixRTC Live Call Grid", 14.0f, 0u, true};
  std::array<nodes::Box<>, 4> tile_rings = {
      nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u}};
  std::array<nodes::Box<>, 4> tile_bgs = {
      nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u}};
  std::array<nodes::Text, 4> tile_names = {
      nodes::Text{"", 12.0f, 0u, true},
      nodes::Text{"", 12.0f, 0u, true},
      nodes::Text{"", 12.0f, 0u, true},
      nodes::Text{"", 12.0f, 0u, true},
  };
  std::array<nodes::Text, 4> tile_badges = {
      nodes::Text{"", 10.5f, 0u, false},
      nodes::Text{"", 10.5f, 0u, false},
      nodes::Text{"", 10.5f, 0u, false},
      nodes::Text{"", 10.5f, 0u, false},
  };
  label_button sim_q_btn{};
  label_button sim_h_btn{};
  label_button sim_f_btn{};
  label_button close_btn{};

  call_grid_overlay() {
    card.apply({.fill = true, .cornerRadius = 10.0f});
    border_top.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 3.0f});
    heading.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 14.0f});
  }

  void sync(const theme::palette &pal, const call_view &call, float win_w, float win_h,
            app::request_queue *q) {
    if (!call.active || !call.grid_open) {
      this->setVisible(false);
      return;
    }
    const float cw = std::clamp(win_w - 80.0f, 380.0f, 640.0f);
    const float ch = std::clamp(win_h - 100.0f, 260.0f, 400.0f);
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = (win_w - cw) * 0.5f,
                 .y = (win_h - ch) * 0.5f,
                 .width = cw,
                 .height = ch,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    card.setColour(pal.surface_raised);
    border_top.setColour(pal.thought_green);
    heading.setText("MatrixRTC Call Grid (" + std::to_string(call.tiles.size()) + " peer(s) | Sim:" +
                    call.simulcast_layer + ")");
    heading.setColour(pal.text_primary);

    for (std::size_t i = 0; i < 4u; ++i) {
      if (i < call.tiles.size()) {
        const auto &t = call.tiles[i];
        tile_rings[i].apply({.anchor = scene::anchor::kTopLeft,
                             .x = t.bounds.x,
                             .y = t.bounds.y,
                             .width = t.bounds.w,
                             .height = t.bounds.h,
                             .relativeSize = scene::axes::kNone,
                             .cornerRadius = 8.0f,
                             .background = t.active_speaker ? pal.thought_green : pal.divider,
                             .visible = true});
        tile_bgs[i].apply({.anchor = scene::anchor::kTopLeft,
                           .x = t.bounds.x + 2.0f,
                           .y = t.bounds.y + 2.0f,
                           .width = std::max(1.0f, t.bounds.w - 4.0f),
                           .height = std::max(1.0f, t.bounds.h - 4.0f),
                           .relativeSize = scene::axes::kNone,
                           .cornerRadius = 6.0f,
                           .background = pal.canvas,
                           .visible = true});
        tile_names[i].apply({.anchor = scene::anchor::kTopLeft,
                             .x = t.bounds.x + 10.0f,
                             .y = t.bounds.y + 10.0f,
                             .visible = true});
        tile_names[i].setText(t.display_name);
        tile_names[i].setColour(t.active_speaker ? pal.thought_green : pal.text_primary);
        std::string b = t.active_speaker ? "[SPEAKING]" : "[IDLE]";
        if (t.muted) b += " [MUTE]";
        if (t.video_on) b += " [CAM]";
        if (t.screen_sharing) b += " [SCR]";
        tile_badges[i].apply({.anchor = scene::anchor::kTopLeft,
                              .x = t.bounds.x + 10.0f,
                              .y = t.bounds.y + 30.0f,
                              .visible = true});
        tile_badges[i].setText(b);
        tile_badges[i].setColour(pal.text_secondary);
      } else {
        tile_rings[i].setVisible(false);
        tile_bgs[i].setVisible(false);
        tile_names[i].setVisible(false);
        tile_badges[i].setVisible(false);
      }
    }

    const float by = ch - 38.0f;
    sim_q_btn.sync(q, app::call_set_simulcast_req{"q"},
                   {.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = by, .width = 62.0f, .height = 24.0f},
                   "Q 180p", call.simulcast_layer == "q" ? pal.accent_fill : pal.toolbar,
                   call.simulcast_layer == "q" ? pal.on_accent : pal.text_primary);
    sim_h_btn.sync(q, app::call_set_simulcast_req{"h"},
                   {.anchor = scene::anchor::kTopLeft, .x = 84.0f, .y = by, .width = 62.0f, .height = 24.0f},
                   "H 360p", call.simulcast_layer == "h" ? pal.accent_fill : pal.toolbar,
                   call.simulcast_layer == "h" ? pal.on_accent : pal.text_primary);
    sim_f_btn.sync(q, app::call_set_simulcast_req{"f"},
                   {.anchor = scene::anchor::kTopLeft, .x = 152.0f, .y = by, .width = 62.0f, .height = 24.0f},
                   "F 720p", call.simulcast_layer == "f" ? pal.accent_fill : pal.toolbar,
                   call.simulcast_layer == "f" ? pal.on_accent : pal.text_primary);
    close_btn.sync(q, app::toggle_call_grid_req{},
                   {.anchor = scene::anchor::kTopRight,
                    .origin = scene::anchor::kTopRight,
                    .x = -16.0f,
                    .y = by,
                    .width = 64.0f,
                    .height = 24.0f},
                   "Close", pal.accent_fill, pal.on_accent);
  }

  void forEachChild(auto &&f) {
    f(card);
    f(border_top);
    f(heading);
    for (auto &r : tile_rings) f(r);
    for (auto &b : tile_bgs) f(b);
    for (auto &n : tile_names) f(n);
    for (auto &b : tile_badges) f(b);
    f(sim_q_btn);
    f(sim_h_btn);
    f(sim_f_btn);
    f(close_btn);
  }
};

// M226: Interactive Multi-Protocol & AI Connect Wizard Overlay (Matrix/IRCv3/XMPP/AI/Proxy).
struct connect_wizard_view {
  bool visible = false;
  std::uint8_t active_tab = 0;
  std::string status_line;
  std::vector<wm::rich_canvas::connect_wizard_preset> presets;
};

struct connect_wizard_overlay : scene::Node {
  nodes::Box<> card{0u};
  nodes::Box<> border_top{0u};
  nodes::Text heading{"Connect Wizard (Matrix | IRCv3 | XMPP | AI | Proxy)", 14.0f, 0u, true};
  nodes::Text status_lbl{"", 11.5f, 0u, false};
  std::array<label_button, 5> tab_btns{};
  std::array<label_button, 3> preset_btns{};
  std::array<nodes::Text, 3> preset_notes = {
      nodes::Text{"", 10.5f, 0u, false},
      nodes::Text{"", 10.5f, 0u, false},
      nodes::Text{"", 10.5f, 0u, false},
  };
  label_button close_btn{};

  connect_wizard_overlay() {
    card.apply({.fill = true, .cornerRadius = 10.0f});
    border_top.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 3.0f});
    heading.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 14.0f});
  }

  void sync(const theme::palette &pal, const connect_wizard_view &v, float win_w, float win_h,
            app::request_queue *q) {
    if (!v.visible) {
      this->setVisible(false);
      return;
    }
    const float cw = std::clamp(win_w - 64.0f, 400.0f, 580.0f);
    const float ch = 318.0f;
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = (win_w - cw) * 0.5f,
                 .y = std::max(54.0f, (win_h - ch) * 0.5f),
                 .width = cw,
                 .height = ch,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    card.setColour(pal.surface_raised);
    border_top.setColour(pal.accent);
    heading.setColour(pal.text_primary);

    static constexpr std::array<const char *, 5> kTabLbls = {
        "Matrix", "IRCv3", "XMPP", "AI", "Proxy"};
    const float tw = (cw - 56.0f) / 5.0f;
    for (std::size_t ti = 0; ti < 5u; ++ti) {
      const bool sel = (v.active_tab == static_cast<std::uint8_t>(ti));
      tab_btns[ti].sync(
          q, app::connect_wizard_select_tab{static_cast<std::uint8_t>(ti)},
          {.anchor = scene::anchor::kTopLeft,
           .x = 16.0f + static_cast<float>(ti) * (tw + 6.0f),
           .y = 42.0f,
           .width = tw,
           .height = 26.0f},
          kTabLbls[ti], sel ? pal.accent_fill : pal.toolbar,
          sel ? pal.on_accent : pal.text_primary, 4.0f);
    }

    for (std::size_t pi = 0; pi < 3u; ++pi) {
      if (pi < v.presets.size()) {
        const auto &p = v.presets[pi];
        const float py = 82.0f + static_cast<float>(pi) * 58.0f;
        preset_btns[pi].sync(
            q, app::connect_wizard_apply_preset{p.id},
            {.anchor = scene::anchor::kTopLeft,
             .x = 16.0f,
             .y = py,
             .width = cw - 32.0f,
             .height = 30.0f},
            p.label + "  [" + p.endpoint + "]", pal.toolbar, pal.accent, 6.0f);
        preset_notes[pi].apply({.anchor = scene::anchor::kTopLeft,
                                .x = 22.0f,
                                .y = py + 34.0f,
                                .visible = true});
        preset_notes[pi].setText(p.security_note + " | " + p.slash_command);
        preset_notes[pi].setColour(pal.text_secondary);
      } else {
        preset_btns[pi].setVisible(false);
        preset_notes[pi].setVisible(false);
      }
    }

    std::string st = v.status_line;
    if (st.size() > 74u)
      st = st.substr(0, 71u) + "...";
    status_lbl.apply({.anchor = scene::anchor::kBottomLeft,
                      .origin = scene::anchor::kBottomLeft,
                      .x = 16.0f,
                      .y = -44.0f,
                      .visible = true});
    status_lbl.setText(st);
    status_lbl.setColour(pal.thought_green);

    close_btn.sync(q, app::toggle_connect_wizard{},
                   {.anchor = scene::anchor::kBottomRight,
                    .origin = scene::anchor::kBottomRight,
                    .x = -16.0f,
                    .y = -12.0f,
                    .width = 72.0f,
                    .height = 26.0f},
                   "Close", pal.accent_fill, pal.on_accent);
  }

  void forEachChild(auto &&f) {
    f(card);
    f(border_top);
    f(heading);
    f(status_lbl);
    for (auto &tb : tab_btns) f(tb);
    for (auto &pb : preset_btns) f(pb);
    for (auto &pn : preset_notes) f(pn);
    f(close_btn);
  }
};

// M275: Live Interactive Room Settings & E2EE Device Shield Drawer Overlay.
struct room_settings_view {
  bool visible = false;
  std::string room_id;
  std::string room_name;
  std::string rich_topic;
  bool e2ee_enabled = true;
  bool encrypted_state = false;
  std::string join_rule = "invite";
  std::string history_vis = "shared";
  std::uint32_t retention_days = 0u;
  std::size_t verified_devices = 0u;
  std::size_t unverified_devices = 0u;
  std::size_t blacklisted_devices = 0u;
  std::string first_unverified_device_id;
};

struct room_settings_overlay : scene::Node {
  nodes::Box<> card{0u};
  nodes::Box<> accent_bar{0u};
  nodes::Text heading{"Room Settings & E2EE Shield", 14.0f, 0u, true};
  nodes::Text line_room{"", 12.0f, 0u, false};
  nodes::Text line_topic{"", 11.5f, 0u, false};
  nodes::Text line_policy{"", 11.5f, 0u, false};
  nodes::Text line_shield{"", 11.5f, 0u, true};
  label_button btn_enc_state{};
  label_button btn_join_rule{};
  label_button btn_history{};
  label_button btn_retention{};
  label_button btn_verify_dev{};
  label_button btn_block_dev{};
  label_button btn_close{};

  room_settings_overlay() {
    card.apply({.fill = true, .cornerRadius = 10.0f});
    accent_bar.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 3.0f});
    heading.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 14.0f});
    line_room.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 40.0f});
    line_topic.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 60.0f});
    line_policy.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 82.0f});
    line_shield.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 104.0f});
  }

  void sync(const theme::palette &pal, const room_settings_view &v, float win_w,
            app::request_queue *q) {
    if (!v.visible) {
      this->setVisible(false);
      return;
    }
    const float pw = std::min(460.0f, std::max(320.0f, win_w - 32.0f));
    this->apply({.anchor = scene::anchor::kTopRight,
                 .origin = scene::anchor::kTopRight,
                 .x = -16.0f,
                 .y = 54.0f,
                 .width = pw,
                 .height = 236.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    card.setColour(pal.surface_raised);
    accent_bar.setColour(v.blacklisted_devices > 0u ? pal.highlight_bg : pal.thought_green);
    heading.setColour(pal.text_primary);
    line_room.setText(v.room_name + " (" + v.room_id + ")");
    line_room.setColour(pal.text_primary);
    std::string tp = v.rich_topic.empty() ? "No topic" : v.rich_topic;
    if (tp.size() > 54u)
      tp = tp.substr(0, 51u) + "...";
    line_topic.setText("Topic: " + tp);
    line_topic.setColour(pal.text_secondary);
    line_policy.setText("Join: " + v.join_rule + " | History: " + v.history_vis +
                        " | Ret: " + std::to_string(v.retention_days) + "d | EncState: " +
                        (v.encrypted_state ? "ON" : "OFF"));
    line_policy.setColour(pal.accent);
    line_shield.setText("Devices: " + std::to_string(v.verified_devices) + " verified, " +
                        std::to_string(v.unverified_devices) + " unverified, " +
                        std::to_string(v.blacklisted_devices) + " blocked");
    line_shield.setColour(v.unverified_devices == 0u && v.blacklisted_devices == 0u
                              ? pal.thought_green
                              : pal.highlight_bg);

    btn_enc_state.sync(q, app::room_settings_action_req{"toggle_enc_state", ""},
                       {.anchor = scene::anchor::kBottomLeft,
                        .origin = scene::anchor::kBottomLeft,
                        .x = 16.0f,
                        .y = -52.0f,
                        .width = 96.0f,
                        .height = 26.0f},
                       v.encrypted_state ? "EncState:ON" : "EncState:OFF",
                       v.encrypted_state ? pal.thought_green : pal.toolbar,
                       v.encrypted_state ? 0xFF000000u : pal.text_primary, 4.0f);
    btn_join_rule.sync(q, app::room_settings_action_req{"cycle_join_rule", ""},
                       {.anchor = scene::anchor::kBottomLeft,
                        .origin = scene::anchor::kBottomLeft,
                        .x = 118.0f,
                        .y = -52.0f,
                        .width = 88.0f,
                        .height = 26.0f},
                       "Join Rule", pal.toolbar, pal.accent, 4.0f);
    btn_history.sync(q, app::room_settings_action_req{"cycle_history_vis", ""},
                     {.anchor = scene::anchor::kBottomLeft,
                      .origin = scene::anchor::kBottomLeft,
                      .x = 212.0f,
                      .y = -52.0f,
                      .width = 76.0f,
                      .height = 26.0f},
                     "History", pal.toolbar, pal.text_primary, 4.0f);
    btn_retention.sync(
        q, app::room_settings_action_req{"set_retention_days", v.retention_days == 30u ? "0" : "30"},
        {.anchor = scene::anchor::kBottomLeft,
         .origin = scene::anchor::kBottomLeft,
         .x = 294.0f,
         .y = -52.0f,
         .width = 74.0f,
         .height = 26.0f},
        v.retention_days == 30u ? "Ret:0d" : "Ret:30d", pal.toolbar, pal.text_secondary, 4.0f);

    if (!v.first_unverified_device_id.empty()) {
      btn_verify_dev.sync(q, app::room_settings_action_req{"verify_device", v.first_unverified_device_id},
                          {.anchor = scene::anchor::kBottomLeft,
                           .origin = scene::anchor::kBottomLeft,
                           .x = 16.0f,
                           .y = -14.0f,
                           .width = 110.0f,
                           .height = 28.0f},
                          "Verify Dev", pal.thought_green, 0xFF000000u, 4.0f);
      btn_block_dev.sync(q, app::room_settings_action_req{"blacklist_device", v.first_unverified_device_id},
                         {.anchor = scene::anchor::kBottomLeft,
                          .origin = scene::anchor::kBottomLeft,
                          .x = 132.0f,
                          .y = -14.0f,
                          .width = 104.0f,
                          .height = 28.0f},
                         "Block Dev", pal.highlight_bg, 0xFFFFFFFFu, 4.0f);
    } else {
      btn_verify_dev.setVisible(false);
      btn_block_dev.setVisible(false);
    }
    btn_close.sync(q, app::toggle_room_settings{},
                   {.anchor = scene::anchor::kBottomRight,
                    .origin = scene::anchor::kBottomRight,
                    .x = -14.0f,
                    .y = -14.0f,
                    .width = 68.0f,
                    .height = 28.0f},
                   "Close", pal.accent_fill, pal.on_accent, 4.0f);
  }

  void forEachChild(auto &&f) {
    f(card);
    f(accent_bar);
    f(heading);
    f(line_room);
    f(line_topic);
    f(line_policy);
    f(line_shield);
    f(btn_enc_state);
    f(btn_join_rule);
    f(btn_history);
    f(btn_retention);
    f(btn_verify_dev);
    f(btn_block_dev);
    f(btn_close);
  }
};

// M275: Right-Docked Live MSC3440 Thread Drawer Overlay.
struct thread_drawer_view {
  bool visible = false;
  std::string room_id;
  std::string root_event_id;
  std::string root_sender;
  std::string root_body;
  std::size_t reply_count = 0u;
  std::vector<std::string> reply_lines;
};

struct thread_drawer_overlay : scene::Node {
  nodes::Box<> card{0u};
  nodes::Box<> accent_bar{0u};
  nodes::Text heading{"Thread", 13.5f, 0u, true};
  nodes::Text root_line{"", 12.0f, 0u, true};
  std::array<nodes::Text, 5> replies = {
      nodes::Text{"", 11.5f, 0u, false}, nodes::Text{"", 11.5f, 0u, false},
      nodes::Text{"", 11.5f, 0u, false}, nodes::Text{"", 11.5f, 0u, false},
      nodes::Text{"", 11.5f, 0u, false},
  };
  label_button btn_close{};

  thread_drawer_overlay() {
    card.apply({.fill = true, .cornerRadius = 10.0f});
    accent_bar.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 3.0f});
    heading.apply({.anchor = scene::anchor::kTopLeft, .x = 14.0f, .y = 12.0f});
    root_line.apply({.anchor = scene::anchor::kTopLeft, .x = 14.0f, .y = 36.0f});
  }

  void sync(const theme::palette &pal, const thread_drawer_view &v, float win_w, float win_h,
            app::request_queue *q) {
    if (!v.visible) {
      this->setVisible(false);
      return;
    }
    const float dw = std::min(340.0f, std::max(240.0f, win_w * 0.32f));
    const float dh = std::min(320.0f, std::max(180.0f, win_h - 120.0f));
    this->apply({.anchor = scene::anchor::kBottomRight,
                 .origin = scene::anchor::kBottomRight,
                 .x = -14.0f,
                 .y = -60.0f,
                 .width = dw,
                 .height = dh,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    card.setColour(pal.surface_raised);
    accent_bar.setColour(pal.accent);
    heading.setText("Thread (" + std::to_string(v.reply_count) + " replies)");
    heading.setColour(pal.text_primary);
    std::string rb = v.root_sender + ": " + v.root_body;
    if (rb.size() > 44u)
      rb = rb.substr(0, 41u) + "...";
    root_line.setText(rb);
    root_line.setColour(pal.accent);
    for (std::size_t i = 0; i < replies.size(); ++i) {
      if (i < v.reply_lines.size()) {
        std::string ln = v.reply_lines[i];
        if (ln.size() > 44u)
          ln = ln.substr(0, 41u) + "...";
        replies[i].apply({.anchor = scene::anchor::kTopLeft,
                          .x = 14.0f,
                          .y = 62.0f + static_cast<float>(i) * 24.0f,
                          .visible = true});
        replies[i].setText(ln);
        replies[i].setColour(pal.text_primary);
      } else {
        replies[i].setVisible(false);
      }
    }
    btn_close.sync(q, app::clear_thread_filter{},
                   {.anchor = scene::anchor::kTopRight,
                    .origin = scene::anchor::kTopRight,
                    .x = -12.0f,
                    .y = 10.0f,
                    .width = 56.0f,
                    .height = 22.0f},
                   "Close", pal.toolbar, pal.text_secondary, 4.0f);
  }

  void forEachChild(auto &&f) {
    f(card);
    f(accent_bar);
    f(heading);
    f(root_line);
    for (auto &r : replies)
      f(r);
    f(btn_close);
  }
};

// M286: Live Interactive Matrix Login Modal Overlay (Password & MSC3861 OIDC PKCE).
struct matrix_login_view {
  bool visible = false;
  bool oidc_mode = false;
  std::string phase;
  std::string homeserver_url;
  std::string username;
  std::string resolved_user_id;
  bool sync_driver_running = false;
  std::string status_text;
};

struct matrix_login_overlay : scene::Node {
  nodes::Box<> card{0u};
  nodes::Box<> accent_bar{0u};
  nodes::Text heading{"Matrix Live Login (Password | OIDC PKCE)", 14.0f, 0u, true};
  nodes::Text line_hs{"", 12.0f, 0u, false};
  nodes::Text line_user{"", 12.0f, 0u, false};
  nodes::Text line_status{"", 11.5f, 0u, true};
  label_button btn_mode_pw{};
  label_button btn_mode_oidc{};
  label_button btn_preset_hs{};
  label_button btn_preset_local{};
  label_button btn_launch_oidc{};
  label_button btn_close{};

  matrix_login_overlay() {
    card.apply({.fill = true, .cornerRadius = 10.0f});
    accent_bar.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 3.0f});
    heading.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 14.0f});
    line_hs.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 74.0f});
    line_user.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 96.0f});
    line_status.apply({.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 120.0f});
  }

  void sync(const theme::palette &pal, const matrix_login_view &v, float win_w, float win_h,
            app::request_queue *q) {
    if (!v.visible) {
      this->setVisible(false);
      return;
    }
    const float pw = std::clamp(win_w - 64.0f, 360.0f, 480.0f);
    const float ph = 224.0f;
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = (win_w - pw) * 0.5f,
                 .y = std::max(54.0f, (win_h - ph) * 0.5f),
                 .width = pw,
                 .height = ph,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    card.setColour(pal.surface_raised);
    accent_bar.setColour(v.sync_driver_running ? pal.thought_green : pal.accent);
    heading.setColour(pal.text_primary);
    btn_mode_pw.sync(q, app::login_modal_action_req{"mode_password", ""},
                     {.anchor = scene::anchor::kTopLeft, .x = 16.0f, .y = 40.0f, .width = 110.0f, .height = 24.0f},
                     "Password", !v.oidc_mode ? pal.accent_fill : pal.toolbar,
                     !v.oidc_mode ? pal.on_accent : pal.text_primary, 4.0f);
    btn_mode_oidc.sync(q, app::login_modal_action_req{"mode_oidc", ""},
                       {.anchor = scene::anchor::kTopLeft, .x = 132.0f, .y = 40.0f, .width = 118.0f, .height = 24.0f},
                       "OIDC PKCE", v.oidc_mode ? pal.accent_fill : pal.toolbar,
                       v.oidc_mode ? pal.on_accent : pal.text_primary, 4.0f);
    line_hs.setText("Homeserver: " + (v.homeserver_url.empty() ? "https://matrix.org" : v.homeserver_url));
    line_hs.setColour(pal.text_primary);
    line_user.setText("User: " + (v.resolved_user_id.empty()
                                      ? (v.username.empty() ? "(use /login <hs> <user> <pass> or OIDC)" : v.username)
                                      : v.resolved_user_id));
    line_user.setColour(pal.text_secondary);
    std::string st = "[" + v.phase + "] " + v.status_text;
    if (st.size() > 64u)
      st = st.substr(0, 61u) + "...";
    line_status.setText(st);
    line_status.setColour(v.sync_driver_running ? pal.thought_green : pal.accent);

    btn_preset_hs.sync(q, app::login_modal_action_req{"set_homeserver", "https://matrix.org"},
                       {.anchor = scene::anchor::kBottomLeft, .origin = scene::anchor::kBottomLeft,
                        .x = 16.0f, .y = -48.0f, .width = 104.0f, .height = 24.0f},
                       "matrix.org", pal.toolbar, pal.text_primary, 4.0f);
    btn_preset_local.sync(q, app::login_modal_action_req{"set_homeserver", "http://127.0.0.1:8008"},
                          {.anchor = scene::anchor::kBottomLeft, .origin = scene::anchor::kBottomLeft,
                           .x = 126.0f, .y = -48.0f, .width = 118.0f, .height = 24.0f},
                          "Tuwunel Local", pal.toolbar, pal.text_secondary, 4.0f);
    btn_launch_oidc.sync(q, app::connect_wizard_apply_preset{"matrix_oidc"},
                         {.anchor = scene::anchor::kBottomLeft, .origin = scene::anchor::kBottomLeft,
                          .x = 16.0f, .y = -14.0f, .width = 136.0f, .height = 26.0f},
                         "Launch OIDC Flow", pal.thought_green, 0xFF000000u, 4.0f);
    btn_close.sync(q, app::toggle_login_modal{},
                   {.anchor = scene::anchor::kBottomRight, .origin = scene::anchor::kBottomRight,
                    .x = -14.0f, .y = -14.0f, .width = 68.0f, .height = 26.0f},
                   "Close", pal.accent_fill, pal.on_accent, 4.0f);
  }

  void forEachChild(auto &&f) {
    f(card);
    f(accent_bar);
    f(heading);
    f(line_hs);
    f(line_user);
    f(line_status);
    f(btn_mode_pw);
    f(btn_mode_oidc);
    f(btn_preset_hs);
    f(btn_preset_local);
    f(btn_launch_oidc);
    f(btn_close);
  }
};

// M286: Live MSC1772 Space Hierarchy Drawer Overlay.
struct space_hierarchy_row_view {
  std::string room_id;
  std::string label;
  bool is_space = false;
  bool restricted = false;
  std::uint32_t unread_count = 0u;
};

struct space_hierarchy_view {
  bool visible = false;
  std::vector<space_hierarchy_row_view> rows;
};

struct space_hierarchy_overlay : scene::Node {
  nodes::Box<> card{0u};
  nodes::Box<> accent_bar{0u};
  nodes::Text heading{"MSC1772 Spaces Hierarchy", 13.5f, 0u, true};
  std::array<label_button, 5> row_btns{};
  label_button btn_close{};

  space_hierarchy_overlay() {
    card.apply({.fill = true, .cornerRadius = 10.0f});
    accent_bar.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 3.0f});
    heading.apply({.anchor = scene::anchor::kTopLeft, .x = 14.0f, .y = 12.0f});
  }

  void sync(const theme::palette &pal, const space_hierarchy_view &v, float win_w,
            app::request_queue *q) {
    if (!v.visible) {
      this->setVisible(false);
      return;
    }
    const float pw = std::min(360.0f, std::max(260.0f, win_w - 32.0f));
    this->apply({.anchor = scene::anchor::kTopLeft,
                 .x = 64.0f,
                 .y = 54.0f,
                 .width = pw,
                 .height = 224.0f,
                 .relativeSize = scene::axes::kNone,
                 .visible = true});
    card.setColour(pal.surface_raised);
    accent_bar.setColour(pal.accent);
    heading.setColour(pal.text_primary);
    for (std::size_t i = 0; i < row_btns.size(); ++i) {
      if (i < v.rows.size()) {
        const auto &r = v.rows[i];
        std::string txt = (r.is_space ? "[SPACE] " : "  # ") + r.label;
        if (r.restricted)
          txt += " [Restr]";
        if (r.unread_count > 0u)
          txt += " (" + std::to_string(r.unread_count) + ")";
        if (txt.size() > 38u)
          txt = txt.substr(0, 35u) + "...";
        row_btns[i].sync(
            q, app::select_room{core::room_id{r.room_id}},
            {.anchor = scene::anchor::kTopLeft, .x = 14.0f,
             .y = 40.0f + static_cast<float>(i) * 32.0f, .width = pw - 28.0f, .height = 26.0f},
            txt, pal.toolbar, r.is_space ? pal.accent : pal.text_primary, 4.0f);
      } else {
        row_btns[i].setVisible(false);
      }
    }
    btn_close.sync(q, app::toggle_space_hierarchy{},
                   {.anchor = scene::anchor::kTopRight, .origin = scene::anchor::kTopRight,
                    .x = -12.0f, .y = 10.0f, .width = 56.0f, .height = 22.0f},
                   "Close", pal.toolbar, pal.text_secondary, 4.0f);
  }

  void forEachChild(auto &&f) {
    f(card);
    f(accent_bar);
    f(heading);
    for (auto &b : row_btns)
      f(b);
    f(btn_close);
  }
};

struct voyage_window : scene::Node {
  nodes::Box<> backdrop{0u};
  nodes::Box<> top_chrome{0u};
  icon_button menu_btn{icons::menu()};
  nodes::Text brand_title{"Progressive Chat", 15.0f, 0u, true};
  label_button ui_mode_btn{};
  nodes::Text status_pill{"", 11.5f, 0u, false};
  label_button qs_btn{};
  label_button keymap_btn{};
  label_button voice_btn{};
  label_button search_btn{};
  label_button accounts_btn{};
  label_button rooms_btn{};
  label_button room_settings_btn{};
  label_button login_btn{};
  label_button spaces_btn{};
  label_button swarm_btn{};
  label_button e2ee_btn{};
  label_button call_btn{};
  label_button pip_btn{};
  label_button eq_btn{};
  label_button preset_chat_btn{};
  label_button preset_tri_btn{};
  icon_button theme_btn{icons::theme_toggle()};
  label_button more_tools_btn{};
  nodes::Box<> more_tools_tray{0u};
  label_button accent_btn{};

  nodes::Box<> spaces_rail{0u};
  std::array<label_button, kMaxSpaces> space_buttons{};
  std::array<nodes::Box<>, kMaxSpaces> space_badges = {
      nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u},
      nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u}, nodes::Box<>{0u}};

  nodes::Box<> sidebar_bg{0u};
  nodes::Box<> sidebar_divider{0u};
  nodes::Text sidebar_heading{"ALL CHATS", 11.5f, 0u, true};
  label_button connect_wizard_btn{};
  std::array<label_button, 4> folder_chips{};
  // M354: Live sidebar quick-filter chips (All / Unread / E2EE / Agents).
  std::array<label_button, 4> quick_filter_chips{};
  std::array<room_row_node, kMaxRooms> room_rows{};

  std::array<wm_pane_node, kMaxPanes> panes{};
  std::array<divider_bar, kMaxDividers> dividers{};
  classic_composer composer{};
  call_status_bar call_bar{};
  agents_hint_bar agents_hint{};
  invites_banner_bar invites_bar{};
  agent_run_stepper_bar agent_stepper_bar{};
  floating_pip_card pip_card{};
  call_pip_card call_pip{};
  tool_approval_overlay approval_overlay{};
  quick_switcher_overlay qs_overlay{};
  search_export_overlay search_overlay{};
  accounts_switcher_overlay accounts_overlay{};
  room_directory_overlay rooms_overlay{};
  swarm_ecosystem_overlay swarm_overlay{};
  e2ee_inspector_overlay e2ee_overlay{};
  theme_studio_overlay theme_overlay{};
  emoji_picker_overlay emoji_overlay{};
  sticker_picker_overlay sticker_overlay{};
  members_roster_overlay members_overlay{};
  media_lightbox_overlay lightbox_overlay{};
  call_grid_overlay call_grid_view{};
  connect_wizard_overlay connect_overlay{};
  sas_modal_overlay sas_overlay{};
  room_settings_overlay room_settings_ov{};
  thread_drawer_overlay thread_drawer_ov{};
  matrix_login_overlay login_ov{};
  space_hierarchy_overlay space_hier_ov{};

  voyage_window() {
    this->apply({.fill = true});
    backdrop.apply({.fill = true});
    top_chrome.apply({.anchor = scene::anchor::kTopLeft, .fillX = true, .height = 44.0f});
    brand_title.apply({.anchor = scene::anchor::kTopLeft, .x = 46.0f, .y = 13.0f});
    status_pill.apply({.anchor = scene::anchor::kTopLeft, .x = 190.0f, .y = 15.0f});
    sidebar_heading.apply({.anchor = scene::anchor::kTopLeft, .x = 68.0f, .y = 56.0f});
  }

  void sync(const theme::palette &pal, const core::chat_store &store,
            const wm::workspace_manager &wm_mgr, std::string_view status_banner,
            const e2ee_panel_view &e2ee_info, const radio_view &radio_info,
            const browser_view &browser_info, const call_view &call_info,
            const terminal_view &term_info, const diff_view &diff_info,
            const tool_approval_view &approval_info, const swarm_panel_view &swarm_info,
            const rooms_panel_view &rooms_info, const accounts_panel_view &accounts_info,
            const search_panel_view &search_info, const canvas_overlay_view &canvas_info,
            const quick_switcher_view &qs_info, const theme_studio_view &theme_info,
            const emoji_picker_view &emoji_info, const members_roster_view &members_info,
            const media_lightbox_view &lightbox_info, const connect_wizard_view &connect_info,
            const std::map<std::string, std::string, std::less<>> &media_badges,
            const std::map<std::string, skia::Sp<skia::SkImage>, std::less<>> &decoded_images,
            const std::map<std::string, std::string, std::less<>> &custom_emoji,
            std::string_view agents_hint_text, const core::i18n::catalog &i18n, bool drawer_open,
            float width, float height, app::request_queue *q,
            const room_settings_view &room_settings_info = {},
            const thread_drawer_view &thread_info = {},
            const matrix_login_view &login_info = {},
            const space_hierarchy_view &space_hier_info = {},
            bool more_tools_open = false,
            const sticker_picker_view &sticker_info = {}) {
    const float w = std::max(width, 320.0f);
    const float h = std::max(height, 320.0f);
    const float top_h = 44.0f;
    const float call_h = call_info.active ? 34.0f : 0.0f;
    const auto chrome_pol = wm::rich_canvas::chrome_policy_for(canvas_info.ui_mode);
    const bool wide = w >= 860.0f;
    const bool show_nav = wide || drawer_open;
    const float rail_w = (show_nav && chrome_pol.show_spaces_rail) ? 56.0f : 0.0f;
    const float list_w = show_nav ? std::min(280.0f, w * 0.34f) : 0.0f;
    const float wm_x = wide ? (rail_w + list_w) : 0.0f;
    const float wm_w = std::max(w - wm_x, 120.0f);

    backdrop.setColour(pal.canvas);
    top_chrome.setColour(pal.toolbar);
    brand_title.setText(std::string(i18n.tr("app.title", "Progressive Chat")));
    brand_title.setColour(pal.text_primary);
    const std::string mode_lbl =
        std::string(wm::rich_canvas::ui_experience_mode_label(canvas_info.ui_mode));
    ui_mode_btn.sync(q, app::cycle_ui_experience_mode{},
                     {.anchor = scene::anchor::kTopLeft,
                      .x = 186.0f,
                      .y = 8.0f,
                      .width = 62.0f,
                      .height = 28.0f},
                     mode_lbl,
                     canvas_info.ui_mode == wm::rich_canvas::ui_experience_mode::clean
                         ? pal.surface_raised
                         : pal.accent_fill,
                     canvas_info.ui_mode == wm::rich_canvas::ui_experience_mode::clean
                         ? pal.accent
                         : pal.on_accent);
    sidebar_heading.apply({.anchor = scene::anchor::kTopLeft, .x = rail_w + 12.0f, .y = 56.0f});
    sidebar_heading.setText(std::string(i18n.tr("nav.all_chats", "ALL CHATS")));
    status_pill.apply({.anchor = scene::anchor::kTopLeft, .x = 258.0f, .y = 15.0f});
    status_pill.setVisible(w >= 1040.0f);
    std::string banner_text(status_banner);
    if (banner_text.size() > 34)
      banner_text = banner_text.substr(0, 31) + "...";
    status_pill.setText(banner_text);
    status_pill.setColour(pal.text_secondary);

    menu_btn.sync(q, app::toggle_drawer{},
                  {.anchor = scene::anchor::kTopLeft, .x = 6.0f, .y = 6.0f, .width = 32.0f, .height = 32.0f},
                  0u, pal.accent);

    // M317/M350: Mode-aware Voyage Top-Bar Diet (max 4 buttons in Clean mode, 6 in Pro/Agent).
    const auto diet =
        wm::rich_canvas::compute_top_bar_diet_for_mode(w, more_tools_open, canvas_info.ui_mode);
    if (diet.show_cmd_k) {
      qs_btn.sync(q, app::toggle_quick_switcher{},
                  {.anchor = scene::anchor::kTopRight,
                   .origin = scene::anchor::kTopRight,
                   .x = -286.0f,
                   .y = 8.0f,
                   .width = 56.0f,
                   .height = 28.0f},
                  "Cmd+K",
                  qs_info.visible ? pal.accent_fill : pal.surface_raised,
                  qs_info.visible ? pal.on_accent : pal.accent);
    } else {
      qs_btn.setVisible(false);
    }
    if (diet.show_find) {
      search_btn.sync(q, app::toggle_search_panel{},
                      {.anchor = scene::anchor::kTopRight,
                       .origin = scene::anchor::kTopRight,
                       .x = -232.0f,
                       .y = 8.0f,
                       .width = 48.0f,
                       .height = 28.0f},
                      "Find",
                      search_info.visible ? pal.accent_fill : pal.surface_raised,
                      search_info.visible ? pal.on_accent : pal.text_primary);
    } else {
      search_btn.setVisible(false);
    }
    if (diet.show_call) {
      call_btn.sync(q, app::call_toggle_join{},
                    {.anchor = scene::anchor::kTopRight,
                     .origin = scene::anchor::kTopRight,
                     .x = -182.0f,
                     .y = 8.0f,
                     .width = 44.0f,
                     .height = 28.0f},
                    i18n.tr("btn.call", "Call"),
                    call_info.active ? pal.thought_green : pal.surface_raised,
                    call_info.active ? 0xFF000000u : pal.text_primary);
    } else {
      call_btn.setVisible(false);
    }
    if (diet.show_e2ee) {
      e2ee_btn.sync(q, app::toggle_e2ee_panel{},
                    {.anchor = scene::anchor::kTopRight,
                     .origin = scene::anchor::kTopRight,
                     .x = -126.0f,
                     .y = 8.0f,
                     .width = 50.0f,
                     .height = 28.0f},
                    i18n.tr("btn.e2ee", "E2EE"),
                    e2ee_info.visible ? pal.accent_fill : pal.surface_raised,
                    e2ee_info.visible ? pal.on_accent : pal.thought_green);
    } else {
      e2ee_btn.setVisible(false);
    }
    more_tools_btn.sync(q, app::toggle_more_tools{},
                        {.anchor = scene::anchor::kTopRight,
                         .origin = scene::anchor::kTopRight,
                         .x = -48.0f,
                         .y = 8.0f,
                         .width = 72.0f,
                         .height = 28.0f},
                        more_tools_open ? "Tools v" : "Tools...",
                        more_tools_open ? pal.accent_fill : pal.surface_raised,
                        more_tools_open ? pal.on_accent : pal.text_primary);
    theme_btn.sync(q, app::cycle_surface_mode{},
                   {.anchor = scene::anchor::kTopRight,
                    .origin = scene::anchor::kTopRight,
                    .x = -10.0f,
                    .y = 6.0f,
                    .width = 32.0f,
                    .height = 32.0f},
                   0u, pal.text_primary);

    more_tools_tray.apply({.anchor = scene::anchor::kTopLeft,
                           .x = diet.tray_x,
                           .y = diet.tray_y,
                           .width = diet.tray_w,
                           .height = diet.tray_h,
                           .relativeSize = scene::axes::kNone,
                           .cornerRadius = 10.0f,
                           .background = pal.surface_raised,
                           .visible = diet.tray_visible});
    if (diet.tray_visible) {
      const float tx = diet.tray_x + 10.0f;
      const float r1y = diet.tray_y + 8.0f;
      const float r2y = diet.tray_y + 40.0f;
      room_settings_btn.sync(q, app::toggle_room_settings{},
                             {.anchor = scene::anchor::kTopLeft, .x = tx, .y = r1y, .width = 54.0f, .height = 26.0f},
                             "Room",
                             room_settings_info.visible ? pal.accent_fill : pal.toolbar,
                             room_settings_info.visible ? pal.on_accent : pal.thought_green);
      login_btn.sync(q, app::toggle_login_modal{},
                     {.anchor = scene::anchor::kTopLeft, .x = tx + 60.0f, .y = r1y, .width = 54.0f, .height = 26.0f},
                     "Login",
                     login_info.visible ? pal.accent_fill : pal.toolbar,
                     login_info.visible ? pal.on_accent : pal.accent);
      spaces_btn.sync(q, app::toggle_space_hierarchy{},
                      {.anchor = scene::anchor::kTopLeft, .x = tx + 120.0f, .y = r1y, .width = 62.0f, .height = 26.0f},
                      "Spaces",
                      space_hier_info.visible ? pal.accent_fill : pal.toolbar,
                      space_hier_info.visible ? pal.on_accent : pal.text_primary);
      accounts_btn.sync(q, app::toggle_accounts_panel{},
                        {.anchor = scene::anchor::kTopLeft, .x = tx + 188.0f, .y = r1y, .width = 56.0f, .height = 26.0f},
                        "Accts",
                        accounts_info.visible ? pal.accent_fill : pal.toolbar,
                        accounts_info.visible ? pal.on_accent : pal.text_primary);
      rooms_btn.sync(q, app::toggle_rooms_panel{},
                     {.anchor = scene::anchor::kTopLeft, .x = tx + 250.0f, .y = r1y, .width = 56.0f, .height = 26.0f},
                     "Rooms",
                     rooms_info.visible ? pal.badge_matrix : pal.toolbar,
                     rooms_info.visible ? 0xFF000000u : pal.text_primary);
      swarm_btn.sync(q, app::toggle_swarm_panel{},
                     {.anchor = scene::anchor::kTopLeft, .x = tx + 312.0f, .y = r1y, .width = 58.0f, .height = 26.0f},
                     "Swarm",
                     swarm_info.visible ? pal.badge_agent : pal.toolbar,
                     swarm_info.visible ? 0xFFFFFFFFu : pal.text_primary);
      accent_btn.sync(q, app::toggle_theme_studio{},
                      {.anchor = scene::anchor::kTopLeft, .x = tx + 376.0f, .y = r1y, .width = 64.0f, .height = 26.0f},
                      i18n.tr("btn.accent", "Studio"), pal.accent_fill, pal.on_accent);
      voice_btn.sync(q, app::voice_toggle_record{},
                     {.anchor = scene::anchor::kTopLeft, .x = tx + 446.0f, .y = r1y, .width = 52.0f, .height = 26.0f},
                     canvas_info.voice_recording ? "REC" : "Mic",
                     canvas_info.voice_recording ? pal.highlight_bg : pal.toolbar,
                     canvas_info.voice_recording ? 0xFFFFFFFFu : pal.text_primary);

      keymap_btn.sync(q, app::cycle_keymap_profile{},
                      {.anchor = scene::anchor::kTopLeft, .x = tx, .y = r2y, .width = 72.0f, .height = 26.0f},
                      canvas_info.keymap_label, pal.toolbar, pal.thought_green);
      pip_btn.sync(q, app::wm_toggle_radio_pip{},
                   {.anchor = scene::anchor::kTopLeft, .x = tx + 78.0f, .y = r2y, .width = 44.0f, .height = 26.0f},
                   i18n.tr("btn.pip", "PiP"), pal.toolbar, pal.accent);
      eq_btn.sync(q, app::wm_equalize{},
                  {.anchor = scene::anchor::kTopLeft, .x = tx + 128.0f, .y = r2y, .width = 40.0f, .height = 26.0f},
                  i18n.tr("btn.eq", "Eq"), pal.toolbar, pal.text_secondary);
      preset_chat_btn.sync(q, app::wm_apply_preset{0},
                           {.anchor = scene::anchor::kTopLeft, .x = tx + 174.0f, .y = r2y, .width = 68.0f, .height = 26.0f},
                           i18n.tr("btn.voyage", "Voyage"), pal.toolbar, pal.text_primary);
      preset_tri_btn.sync(q, app::wm_apply_preset{1},
                          {.anchor = scene::anchor::kTopLeft, .x = tx + 248.0f, .y = r2y, .width = 108.0f, .height = 26.0f},
                          i18n.tr("btn.tri_preset", "Chat+AI+Radio"), pal.toolbar, pal.accent);
    } else {
      keymap_btn.setVisible(false);
      voice_btn.setVisible(false);
      room_settings_btn.setVisible(false);
      login_btn.setVisible(false);
      spaces_btn.setVisible(false);
      accounts_btn.setVisible(false);
      rooms_btn.setVisible(false);
      swarm_btn.setVisible(false);
      pip_btn.setVisible(false);
      eq_btn.setVisible(false);
      preset_chat_btn.setVisible(false);
      preset_tri_btn.setVisible(false);
      accent_btn.setVisible(false);
    }

    // Spaces rail + Room list
    spaces_rail.apply({.anchor = scene::anchor::kTopLeft,
                       .x = 0.0f,
                       .y = top_h,
                       .width = rail_w,
                       .height = h - top_h,
                       .relativeSize = scene::axes::kNone,
                       .background = pal.rail,
                       .visible = show_nav && chrome_pol.show_spaces_rail});
    sidebar_bg.apply({.anchor = scene::anchor::kTopLeft,
                      .x = rail_w,
                      .y = top_h,
                      .width = list_w,
                      .height = h - top_h,
                      .relativeSize = scene::axes::kNone,
                      .background = pal.sidebar,
                      .visible = show_nav});
    sidebar_divider.apply({.anchor = scene::anchor::kTopLeft,
                           .x = rail_w + list_w - 1.0f,
                           .y = top_h,
                           .width = 1.0f,
                           .height = h - top_h,
                           .relativeSize = scene::axes::kNone,
                           .background = pal.divider,
                           .visible = show_nav});
    sidebar_heading.setVisible(show_nav);
    sidebar_heading.setColour(pal.text_tertiary);
    if (show_nav && list_w >= 160.0f) {
      connect_wizard_btn.sync(
          q, app::toggle_connect_wizard{},
          {.anchor = scene::anchor::kTopLeft,
           .x = rail_w + list_w - 72.0f,
           .y = top_h + 6.0f,
           .width = 64.0f,
           .height = 20.0f},
          "+ Connect", connect_info.visible ? pal.accent_fill : pal.surface_raised,
          connect_info.visible ? pal.on_accent : pal.accent, 4.0f);
    } else {
      connect_wizard_btn.setVisible(false);
    }

    wm::rich_canvas::space_tree_model st_tree;
    st_tree.rebuild(store);
    const auto &st_items = st_tree.visible_items();
    for (std::size_t i = 0; i < kMaxSpaces; ++i) {
      if (show_nav && chrome_pol.show_spaces_rail && i < st_items.size()) {
        const auto &sp = st_items[i];
        const bool active = (i == 0 && !store.active_space) ||
                            (store.active_space && store.active_space->value == sp.id);
        const float sx = sp.depth > 0u ? 12.0f : 8.0f;
        const float sw = sp.depth > 0u ? 36.0f : 40.0f;
        const float sy = top_h + 10.0f + static_cast<float>(i) * 48.0f;
        space_buttons[i].sync(
            q, app::select_space{i == 0 ? std::nullopt : std::optional<core::space_id>{core::space_id{sp.id}}},
            {.anchor = scene::anchor::kTopLeft, .x = sx, .y = sy, .width = sw, .height = 40.0f},
            sp.icon_label, active ? pal.accent_fill : pal.surface_raised,
            active ? pal.on_accent : pal.text_primary, 10.0f);
        const bool has_u = (sp.total_unread > 0u || sp.total_highlights > 0u);
        space_badges[i].apply({.anchor = scene::anchor::kTopLeft,
                               .x = sx + sw - 9.0f,
                               .y = sy - 2.0f,
                               .width = 10.0f,
                               .height = 10.0f,
                               .relativeSize = scene::axes::kNone,
                               .cornerRadius = 5.0f,
                               .background = sp.total_highlights > 0u ? pal.highlight_bg : pal.accent,
                               .visible = has_u});
      } else {
        space_buttons[i].setVisible(false);
        space_badges[i].setVisible(false);
      }
    }

    for (auto &fc : folder_chips)
      fc.setVisible(false);
    if (show_nav && chrome_pol.show_folder_chips) {
      std::vector<std::pair<std::string, std::optional<std::string>>> fopts;
      fopts.push_back({"All", std::nullopt});
      fopts.push_back({"Fav", std::string("favourite")});
      for (const auto &cf : store.custom_folders) {
        if (fopts.size() >= folder_chips.size())
          break;
        fopts.push_back({cf.size() > 7u ? cf.substr(0, 7u) : cf, cf});
      }
      float fx = rail_w + 8.0f;
      for (std::size_t i = 0; i < fopts.size() && i < folder_chips.size(); ++i) {
        const bool is_sel = (fopts[i].second == store.active_folder);
        const float fw = std::clamp(static_cast<float>(fopts[i].first.size()) * 7.5f + 16.0f, 38.0f,
                                    72.0f);
        if (fx + fw < rail_w + list_w - 4.0f) {
          folder_chips[i].sync(q, app::select_folder_req{fopts[i].second},
                               {.anchor = scene::anchor::kTopLeft,
                                .x = fx,
                                .y = top_h + 28.0f,
                                .width = fw,
                                .height = 22.0f},
                               fopts[i].first, is_sel ? pal.accent_fill : pal.surface_raised,
                               is_sel ? pal.on_accent : pal.text_secondary);
          fx += fw + 4.0f;
        }
      }
    }

    for (auto &row : room_rows)
      row.hide();
    // M354: Live sidebar quick filters (All / Unread / E2EE / Agents) -- one tap, no dialogs.
    for (auto &qf : quick_filter_chips)
      qf.setVisible(false);
    const bool show_qf = show_nav && list_w >= 170.0f;
    const float qf_y = top_h + (chrome_pol.show_folder_chips ? 56.0f : 28.0f);
    if (show_qf) {
      static constexpr std::array<const char *, 4> kQfIds = {"", "unread", "e2ee", "agent"};
      static constexpr std::array<const char *, 4> kQfLabels = {"All", "Unread", "E2EE",
                                                                "Agents"};
      static constexpr std::array<float, 4> kQfWidths = {40.0f, 62.0f, 50.0f, 62.0f};
      float qx = rail_w + 8.0f;
      for (std::size_t qi = 0; qi < kQfIds.size(); ++qi) {
        if (qx + kQfWidths[qi] > rail_w + list_w - 4.0f)
          break;
        const bool sel = (canvas_info.sidebar_filter == kQfIds[qi]);
        quick_filter_chips[qi].sync(
            q, app::select_sidebar_filter_req{std::string(kQfIds[qi])},
            {.anchor = scene::anchor::kTopLeft,
             .x = qx,
             .y = qf_y,
             .width = kQfWidths[qi],
             .height = 22.0f},
            kQfLabels[qi], sel ? pal.accent_fill : pal.surface_raised,
            sel ? pal.on_accent : pal.text_secondary, 11.0f);
        qx += kQfWidths[qi] + 4.0f;
      }
    }
    if (show_nav) {
      const float rooms_top_y = qf_y + (show_qf ? 26.0f : 4.0f);
      std::size_t slot = 0;
      for (const auto &room : store.rooms) {
        if (slot >= kMaxRooms)
          break;
        if (!store.room_visible_for_filter(room))
          continue;
        if (!canvas_info.sidebar_filter.empty() &&
            !wm::rich_canvas::room_matches_sidebar_query(room, canvas_info.sidebar_filter))
          continue;
        const bool selected = store.active_room && *store.active_room == room.id;
        room_rows[slot].sync(pal, room, selected, rail_w,
                             rooms_top_y + static_cast<float>(slot) * 62.0f, list_w - 1.0f, q);
        ++slot;
      }
    }

    // Quasi-WM tiled workspace area
    call_bar.sync(pal, call_info, wm_x, top_h, wm_w, q);
    const float hint_h = agents_hint_text.empty() ? 0.0f : 34.0f;
    agents_hint.sync(pal, agents_hint_text, wm_x, top_h + call_h, wm_w, q);
    const float inv_h = store.pending_invites.empty() ? 0.0f : 34.0f;
    invites_bar.sync(pal, store, wm_x, top_h + call_h + hint_h, wm_w, q);
    const float run_h = canvas_info.agent_run_active ? 32.0f : 0.0f;
    agent_stepper_bar.sync(pal, canvas_info, wm_x, top_h + call_h + hint_h + inv_h, wm_w, q);
    const wm::rect wm_viewport{wm_x, top_h + call_h + hint_h + inv_h + run_h, wm_w,
                               std::max(h - top_h - call_h - hint_h - inv_h - run_h, 80.0f)};
    const wm::computed_layout layout = wm_mgr.compute(wm_viewport, 3.0f, 520.0f);
    const core::room_summary *active_room =
        store.active_room ? store.find_room(store.active_room->value) : nullptr;

    for (auto &p : panes)
      p.hide();
    for (auto &d : dividers)
      d.setVisible(false);

    wm::rect composer_rect{wm_x, h - 50.0f, wm_w, 50.0f};
    bool has_composer_pane = false;
    for (std::size_t i = 0; i < layout.panes.size() && i < kMaxPanes; ++i) {
      const auto &p = layout.panes[i];
      const bool is_focused_chat = p.focused || (!has_composer_pane && i == 0);
      panes[i].sync(pal, p, store, active_room, canvas_info, media_badges, decoded_images,
                    radio_info, browser_info, term_info, diff_info, i18n, is_focused_chat, q);
      if (is_focused_chat) {
        composer_rect = {p.bounds.x, p.bounds.y + p.bounds.h - 50.0f, p.bounds.w, 50.0f};
        has_composer_pane = true;
      }
    }
    for (std::size_t i = 0; i < layout.dividers.size() && i < kMaxDividers; ++i) {
      const auto &div = layout.dividers[i];
      dividers[i].bind_split(q, div.split_node_id, div.axis, false);
      dividers[i].apply({.anchor = scene::anchor::kTopLeft,
                         .x = div.bounds.x,
                         .y = div.bounds.y,
                         .width = div.bounds.w,
                         .height = div.bounds.h,
                         .relativeSize = scene::axes::kNone,
                         .background = dividers[i].active_drag ? pal.accent : pal.wm_divider,
                         .visible = true});
    }

    composer.sync(pal, store, active_room, canvas_info, custom_emoji, composer_rect.x,
                  composer_rect.y, composer_rect.w, q);
    pip_card.sync(pal, wm_mgr, radio_info, q);
    call_pip.sync(pal, call_info, w, h, q);
    approval_overlay.sync(pal, approval_info, w, q);
    qs_overlay.sync(pal, qs_info, w, q);
    search_overlay.sync(pal, search_info, w, q);
    accounts_overlay.sync(pal, accounts_info, w, q);
    rooms_overlay.sync(pal, rooms_info, w, q);
    swarm_overlay.sync(pal, swarm_info, w, q);
    e2ee_overlay.sync(pal, e2ee_info, w, q);
    theme_overlay.sync(pal, theme_info, w, q);
    emoji_overlay.sync(pal, emoji_info, w, q);
    sticker_overlay.sync(pal, sticker_info, w, q);
    members_overlay.sync(pal, members_info, w, q);
    lightbox_overlay.sync(pal, lightbox_info, decoded_images, w, h, q);
    call_grid_view.sync(pal, call_info, w, h, q);
    connect_overlay.sync(pal, connect_info, w, h, q);
    sas_overlay.sync(pal, e2ee_info, w, h, q);
    room_settings_ov.sync(pal, room_settings_info, w, q);
    thread_drawer_ov.sync(pal, thread_info, w, h, q);
    login_ov.sync(pal, login_info, w, h, q);
    space_hier_ov.sync(pal, space_hier_info, w, q);
  }

  void forEachChild(auto &&f) {
    f(backdrop);
    for (auto &p : panes)
      f(p);
    for (auto &d : dividers)
      f(d);
    f(composer);
    f(call_bar);
    f(agents_hint);
    f(invites_bar);
    f(agent_stepper_bar);
    f(spaces_rail);
    for (auto &sb : space_buttons)
      f(sb);
    for (auto &sd : space_badges)
      f(sd);
    f(sidebar_bg);
    f(sidebar_divider);
    f(sidebar_heading);
    f(connect_wizard_btn);
    for (auto &fc : folder_chips)
      f(fc);
    for (auto &qf : quick_filter_chips)
      f(qf);
    for (auto &rr : room_rows)
      f(rr);
    f(top_chrome);
    f(menu_btn);
    f(brand_title);
    f(ui_mode_btn);
    f(status_pill);
    f(qs_btn);
    f(search_btn);
    f(call_btn);
    f(e2ee_btn);
    f(more_tools_btn);
    f(theme_btn);
    f(more_tools_tray);
    f(keymap_btn);
    f(voice_btn);
    f(accounts_btn);
    f(rooms_btn);
    f(room_settings_btn);
    f(login_btn);
    f(spaces_btn);
    f(swarm_btn);
    f(pip_btn);
    f(eq_btn);
    f(preset_chat_btn);
    f(preset_tri_btn);
    f(accent_btn);
    f(pip_card);
    f(call_pip);
    f(approval_overlay);
    f(qs_overlay);
    f(search_overlay);
    f(accounts_overlay);
    f(rooms_overlay);
    f(swarm_overlay);
    f(e2ee_overlay);
    f(theme_overlay);
    f(emoji_overlay);
    f(sticker_overlay);
    f(members_overlay);
    f(lightbox_overlay);
    f(call_grid_view);
    f(connect_overlay);
    f(sas_overlay);
    f(room_settings_ov);
    f(thread_drawer_ov);
    f(login_ov);
    f(space_hier_ov);
  }
};

}  // namespace pchat::ui
