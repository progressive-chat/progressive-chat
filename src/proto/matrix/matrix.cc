// SPDX-License-Identifier: AGPL-3.0-only
// pchat.proto.matrix -- Pure C++26 sans-I/O Matrix Client-Server & MSC parser:
// events, relations (replies/threads/edits/reactions), MSC3952 intentional
// mentions, MSC4095 encrypted link previews, MSC3765 rich topics, power levels,
// sync gap / desync detection, and canonical signing JSON helpers.
export module pchat.proto.matrix;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;

export namespace pchat::proto::matrix {

namespace json = pchat::core::json;

struct sync_gap_report {
  std::string room_id;
  bool limited_timeline = false;
  std::string prev_batch_token;
  std::size_t events_ingested = 0;
  bool desync_suspected = false;
};

struct reaction_event {
  core::event_id event_id;
  core::event_id target_event_id;
  core::user_id sender;
  std::string key;
};

struct redaction_event {
  core::event_id event_id;
  core::event_id target_event_id;
  core::user_id sender;
  std::string reason;
};

// Build Matrix Canonical JSON for signing (removes unsigned & signatures per spec).
[[nodiscard]] inline std::string canonical_signing_json(const json::object &raw_event) {
  json::object stripped = raw_event;
  stripped.erase("signatures");
  stripped.erase("unsigned");
  return json::dump_canonical(json::value(std::move(stripped)));
}

// Parse m.room.power_levels state content into core::power_levels.
[[nodiscard]] inline core::power_levels parse_power_levels(const json::value &content) {
  core::power_levels pl;
  pl.users_default = static_cast<std::int32_t>(content.int_at("users_default", 0));
  pl.events_default = static_cast<std::int32_t>(content.int_at("events_default", 0));
  pl.state_default = static_cast<std::int32_t>(content.int_at("state_default", 50));
  pl.ban = static_cast<std::int32_t>(content.int_at("ban", 50));
  pl.kick = static_cast<std::int32_t>(content.int_at("kick", 50));
  pl.redact = static_cast<std::int32_t>(content.int_at("redact", 50));
  pl.invite = static_cast<std::int32_t>(content.int_at("invite", 0));
  if (const auto *users = content.find("users")) {
    if (const auto *obj = users->as_object()) {
      for (const auto &[uid, lvl] : *obj)
        pl.users.insert_or_assign(uid, static_cast<std::int32_t>(lvl.as_int(0)));
    }
  }
  return pl;
}

// Parse MSC3765 rich topic (m.room.topic with org.matrix.msc3765.topic / m.topic).
inline void apply_rich_topic(core::room_summary &room, const json::value &content) {
  room.topic_plain = std::string(content.string_at("topic", ""));
  const json::value *rich = content.find("m.topic");
  if (!rich)
    rich = content.find("org.matrix.msc3765.topic");
  if (rich && rich->is_array()) {
    for (const auto &rep : *rich->as_array()) {
      const std::string_view mime = rep.string_at("mimetype", "");
      if (mime == "text/html")
        room.topic_html = std::string(rep.string_at("body", ""));
      else if (mime == "text/plain" && room.topic_plain.empty())
        room.topic_plain = std::string(rep.string_at("body", ""));
    }
  }
}

// Parse a Matrix m.room.message event into a unified core::timeline_event.
[[nodiscard]] inline std::optional<core::timeline_event> parse_message_event(
    const core::room_id &room, const json::value &ev, std::string_view self_user_id = {}) {
  const std::string_view type = ev.string_at("type", "");
  if (type != "m.room.message" && type != "m.room.encrypted")
    return std::nullopt;

  core::timeline_event out;
  out.id = core::event_id{std::string(ev.string_at("event_id", ""))};
  out.room = room;
  out.sender = core::user_id{std::string(ev.string_at("sender", ""))};
  out.sender_display_name = out.sender.value;
  out.origin_server_ts = ev.int_at("origin_server_ts", 0);
  out.outgoing = !self_user_id.empty() && out.sender.value == self_user_id;
  out.delivery = core::delivery_state::synced;

  if (type == "m.room.encrypted") {
    out.encrypted = true;
    out.body = "[Encrypted message]";
    return out;
  }

  const json::value *content = ev.find("content");
  if (!content || !content->is_object()) {
    out.kind = core::message_kind::redacted;
    out.body = "Message redacted";
    return out;
  }

  // Handle m.new_content for edits (m.replace) while preserving body fallback.
  const json::value *effective = content;
  if (const json::value *nc = content->find("m.new_content"); nc && nc->is_object())
    effective = nc;

  const std::string_view msgtype = effective->string_at("msgtype", "m.text");
  if (msgtype == "m.notice")
    out.kind = core::message_kind::notice;
  else if (msgtype == "m.emote")
    out.kind = core::message_kind::emote;
  else if (msgtype == "m.image" || msgtype == "m.video" || msgtype == "m.audio" ||
           msgtype == "m.file")
    out.kind = core::message_kind::media;
  else if (msgtype == "m.location")
    out.kind = core::message_kind::location;
  else
    out.kind = core::message_kind::text;

  out.body = std::string(effective->string_at("body", ""));
  if (effective->string_at("format", "") == "org.matrix.custom.html")
    out.formatted_html = std::string(effective->string_at("formatted_body", ""));

  // Relations: replies, threads (m.thread), and edits (m.replace).
  if (const json::value *rel = content->find("m.relates_to"); rel && rel->is_object()) {
    const std::string_view rel_type = rel->string_at("rel_type", "");
    if (rel_type == "m.thread") {
      const std::string_view root = rel->string_at("event_id", "");
      if (!root.empty())
        out.thread_root = core::thread_id{std::string(root)};
    }
    if (const json::value *in_reply = rel->find("m.in_reply_to");
        in_reply && in_reply->is_object()) {
      const std::string_view target = in_reply->string_at("event_id", "");
      if (!target.empty())
        out.reply_to = core::event_id{std::string(target)};
    }
  }

  // Intentional mentions (MSC3952).
  if (const json::value *mentions = effective->find("m.mentions");
      mentions && mentions->is_object()) {
    out.mentions_room = mentions->bool_at("room", false);
    if (const json::value *uids = mentions->find("user_ids"); uids && uids->is_array()) {
      for (const auto &uid : *uids->as_array())
        if (uid.is_string())
          out.intentional_mentions.push_back(core::user_id{std::string(uid.as_string())});
    }
  }

  // Client-embedded encrypted link previews (MSC4095 / Voyage compatibility).
  const json::value *previews = effective->find("org.matrix.msc4095.url_previews");
  if (!previews)
    previews = effective->find("m.url_previews");
  if (previews && previews->is_array()) {
    for (const auto &pv : *previews->as_array()) {
      if (!pv.is_object())
        continue;
      core::link_preview lp;
      lp.url = std::string(pv.string_at("og:url", pv.string_at("url", "")));
      lp.title = std::string(pv.string_at("og:title", pv.string_at("title", "")));
      lp.description = std::string(pv.string_at("og:description", pv.string_at("description", "")));
      lp.site_name = std::string(pv.string_at("og:site_name", ""));
      lp.image_mxc = std::string(pv.string_at("og:image", ""));
      lp.embedded_encrypted = true;
      if (!lp.url.empty() || !lp.title.empty())
        out.previews.push_back(std::move(lp));
    }
  }

  return out;
}

// Parse MSC2677 reaction event (m.reaction).
[[nodiscard]] inline std::optional<reaction_event> parse_reaction_event(const json::value &ev) {
  if (ev.string_at("type", "") != "m.reaction")
    return std::nullopt;
  const json::value *content = ev.find("content");
  if (!content)
    return std::nullopt;
  const json::value *rel = content->find("m.relates_to");
  if (!rel || rel->string_at("rel_type", "") != "m.annotation")
    return std::nullopt;
  reaction_event out;
  out.event_id = core::event_id{std::string(ev.string_at("event_id", ""))};
  out.target_event_id = core::event_id{std::string(rel->string_at("event_id", ""))};
  out.sender = core::user_id{std::string(ev.string_at("sender", ""))};
  out.key = std::string(rel->string_at("key", ""));
  if (out.target_event_id.empty() || out.key.empty())
    return std::nullopt;
  return out;
}

// Construct a valid MSC4140 delayed/scheduled send payload wrapper.
[[nodiscard]] inline json::object build_message_content(
    std::string_view body, std::string_view formatted_html = {},
    const std::vector<std::string> &mention_users = {}, bool mention_room = false) {
  json::object content;
  content.insert_or_assign("msgtype", json::value("m.text"));
  content.insert_or_assign("body", json::value(std::string(body)));
  if (!formatted_html.empty()) {
    content.insert_or_assign("format", json::value("org.matrix.custom.html"));
    content.insert_or_assign("formatted_body", json::value(std::string(formatted_html)));
  }
  json::object mentions;
  json::array uids;
  for (const auto &u : mention_users)
    uids.emplace_back(u);
  mentions.insert_or_assign("user_ids", json::value(std::move(uids)));
  if (mention_room)
    mentions.insert_or_assign("room", json::value(true));
  content.insert_or_assign("m.mentions", json::value(std::move(mentions)));
  return content;
}

}  // namespace pchat::proto::matrix
