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

struct edit_event {
  core::event_id event_id;
  core::event_id target_event_id;
  core::user_id sender;
  std::string new_body;
  std::string new_formatted_html;
  core::moment origin_server_ts = 0;
};

struct poll_response_event {
  core::event_id event_id;
  core::event_id poll_event_id;
  core::user_id sender;
  std::vector<std::string> answers;
  core::moment origin_server_ts = 0;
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
    rich = content.find("org.matrix.msc3765.m.topic");
  if (!rich)
    rich = content.find("org.matrix.msc3765.topic");
  if (rich && rich->is_object()) {
    const json::value *mtxt = rich->find("m.text");
    if (!mtxt)
      mtxt = rich->find("org.matrix.msc1767.text");
    rich = mtxt;
  }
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

// Parse Matrix m.room.server_acl state event into core::room_summary.
inline void apply_room_server_acl(core::room_summary &room, const json::value &content) {
  room.acl_allow_ip_literals = content.bool_at("allow_ip_literals", true);
  room.acl_allow.clear();
  if (const auto *al = content.find("allow"); al && al->is_array()) {
    for (const auto &it : *al->as_array())
      if (it.is_string() && !it.as_string().empty())
        room.acl_allow.emplace_back(it.as_string());
  }
  room.acl_deny.clear();
  if (const auto *dn = content.find("deny"); dn && dn->is_array()) {
    for (const auto &it : *dn->as_array())
      if (it.is_string() && !it.as_string().empty())
        room.acl_deny.emplace_back(it.as_string());
  }
}

// Milestone 51: Matrix Spoilers (data-mx-spoiler HTML parsing & ||secret|| expansion).
struct parsed_spoiler {
  bool has_spoiler = false;
  std::string reason;
};

[[nodiscard]] inline std::string html_escape_minimal(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) {
    if (c == '&')
      out += "&amp;";
    else if (c == '<')
      out += "&lt;";
    else if (c == '>')
      out += "&gt;";
    else if (c == '"')
      out += "&quot;";
    else
      out.push_back(c);
  }
  return out;
}

[[nodiscard]] inline parsed_spoiler parse_matrix_spoiler_html(std::string_view html) {
  parsed_spoiler out;
  std::string lower;
  lower.reserve(html.size());
  for (char c : html) {
    const unsigned char u = static_cast<unsigned char>(c);
    lower.push_back((u >= 'A' && u <= 'Z') ? static_cast<char>(u - 'A' + 'a') : c);
  }
  constexpr std::string_view kAttr = "data-mx-spoiler";
  const std::size_t pos = lower.find(kAttr);
  if (pos == std::string::npos)
    return out;
  out.has_spoiler = true;
  std::size_t p = pos + kAttr.size();
  while (p < html.size() && (html[p] == ' ' || html[p] == '\t'))
    ++p;
  if (p < html.size() && html[p] == '=') {
    ++p;
    while (p < html.size() && (html[p] == ' ' || html[p] == '\t'))
      ++p;
    if (p < html.size() && (html[p] == '"' || html[p] == '\'')) {
      const char q = html[p++];
      const std::size_t end = html.find(q, p);
      if (end != std::string_view::npos)
        out.reason = std::string(html.substr(p, end - p));
    } else if (p < html.size()) {
      const std::size_t end = html.find_first_of(" \t/>", p);
      out.reason = std::string(html.substr(p, end == std::string_view::npos ? html.size() - p : end - p));
    }
  }
  return out;
}

[[nodiscard]] inline std::string build_spoiler_html(std::string_view secret,
                                                    std::string_view reason = {}) {
  if (reason.empty())
    return "<span data-mx-spoiler>" + html_escape_minimal(secret) + "</span>";
  return "<span data-mx-spoiler=\"" + html_escape_minimal(reason) + "\">" +
         html_escape_minimal(secret) + "</span>";
}

struct formatted_spoiler_message {
  bool has_spoiler = false;
  std::string plain_body;
  std::string formatted_html;
  std::string reason;
};

[[nodiscard]] inline formatted_spoiler_message expand_markdown_spoilers(std::string_view input) {
  formatted_spoiler_message out;
  std::size_t pos = 0;
  while (pos < input.size()) {
    const std::size_t open = input.find("||", pos);
    if (open == std::string_view::npos) {
      const std::string_view tail = input.substr(pos);
      out.plain_body += tail;
      out.formatted_html += html_escape_minimal(tail);
      break;
    }
    const std::size_t close = input.find("||", open + 2);
    if (close == std::string_view::npos) {
      const std::string_view tail = input.substr(pos);
      out.plain_body += tail;
      out.formatted_html += html_escape_minimal(tail);
      break;
    }
    const std::string_view prefix = input.substr(pos, open - pos);
    out.plain_body += prefix;
    out.formatted_html += html_escape_minimal(prefix);

    std::string_view inner = input.substr(open + 2, close - (open + 2));
    std::string_view reason;
    std::string_view secret = inner;
    if (const std::size_t bar = inner.find('|'); bar != std::string_view::npos) {
      reason = inner.substr(0, bar);
      secret = inner.substr(bar + 1);
      while (!reason.empty() && (reason.front() == ' ' || reason.front() == '\t'))
        reason.remove_prefix(1);
      while (!reason.empty() && (reason.back() == ' ' || reason.back() == '\t'))
        reason.remove_suffix(1);
      while (!secret.empty() && (secret.front() == ' ' || secret.front() == '\t'))
        secret.remove_prefix(1);
      while (!secret.empty() && (secret.back() == ' ' || secret.back() == '\t'))
        secret.remove_suffix(1);
    }
    if (!out.has_spoiler && !reason.empty())
      out.reason = std::string(reason);
    out.has_spoiler = true;
    out.formatted_html += build_spoiler_html(secret, reason);
    if (reason.empty())
      out.plain_body += "[Spoiler: " + std::string(secret) + "]";
    else
      out.plain_body += "[Spoiler (" + std::string(reason) + "): " + std::string(secret) + "]";
    pos = close + 2;
  }
  return out;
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
  const json::value *uns = ev.find("unsigned");
  const bool server_redacted = (uns && uns->is_object() && uns->find("redacted_because") != nullptr);
  if (!content || !content->is_object() || content->as_object()->empty() || server_redacted) {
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
  if (effective->string_at("format", "") == "org.matrix.custom.html") {
    out.formatted_html = std::string(effective->string_at("formatted_body", ""));
    if (const auto sp = parse_matrix_spoiler_html(out.formatted_html); sp.has_spoiler) {
      out.spoiler = true;
      out.spoiler_reason = sp.reason;
    }
  }

  // Media attachments (plain mxc:// url or E2EE Matrix Spec v2 EncryptedFile `file` object).
  if (out.kind == core::message_kind::media) {
    core::media_attachment att;
    att.filename = std::string(effective->string_at("filename", out.body));
    if (const json::value *file_obj = effective->find("file"); file_obj && file_obj->is_object()) {
      att.encrypted = true;
      att.mxc_url = std::string(file_obj->string_at("url", ""));
      att.encrypted_file_json = json::dump_canonical(*file_obj);
    } else {
      att.mxc_url = std::string(effective->string_at("url", ""));
    }
    if (const json::value *info = effective->find("info"); info && info->is_object()) {
      att.mimetype = std::string(info->string_at("mimetype", ""));
      att.width = static_cast<std::uint32_t>(std::max<std::int64_t>(0, info->int_at("w", 0)));
      att.height = static_cast<std::uint32_t>(std::max<std::int64_t>(0, info->int_at("h", 0)));
      att.size_bytes = static_cast<std::uint64_t>(std::max<std::int64_t>(0, info->int_at("size", 0)));
      att.duration_ms =
          static_cast<std::uint32_t>(std::max<std::int64_t>(0, info->int_at("duration", 0)));
      att.blurhash = std::string(info->string_at("xyz.amorgan.blurhash", ""));
    }
    const json::value *audio_ext = effective->find("org.matrix.msc1767.audio");
    if (!audio_ext)
      audio_ext = effective->find("m.audio");
    if (audio_ext && audio_ext->is_object()) {
      const std::int64_t dur = audio_ext->int_at("duration", 0);
      if (dur > 0)
        att.duration_ms = static_cast<std::uint32_t>(dur);
      if (const json::value *wf = audio_ext->find("waveform"); wf && wf->is_array()) {
        for (const auto &pt : *wf->as_array()) {
          att.waveform.push_back(static_cast<std::uint16_t>(
              std::clamp<std::int64_t>(pt.as_int(0), 0, 1024)));
        }
      }
    }
    if (!att.mxc_url.empty())
      out.attachment = std::move(att);
  }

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

// Parse Matrix m.replace edit event (MSC2676 / Matrix Spec 11.18).
[[nodiscard]] inline std::optional<edit_event> parse_edit_event(const json::value &ev) {
  if (ev.string_at("type", "") != "m.room.message")
    return std::nullopt;
  const json::value *content = ev.find("content");
  if (!content || !content->is_object())
    return std::nullopt;
  const json::value *rel = content->find("m.relates_to");
  if (!rel || !rel->is_object() || rel->string_at("rel_type", "") != "m.replace")
    return std::nullopt;
  const std::string_view target = rel->string_at("event_id", "");
  if (target.empty())
    return std::nullopt;
  const json::value *nc = content->find("m.new_content");
  if (!nc || !nc->is_object())
    nc = content;
  edit_event out;
  out.event_id = core::event_id{std::string(ev.string_at("event_id", ""))};
  out.target_event_id = core::event_id{std::string(target)};
  out.sender = core::user_id{std::string(ev.string_at("sender", ""))};
  out.origin_server_ts = ev.int_at("origin_server_ts", 0);
  out.new_body = std::string(nc->string_at("body", ""));
  if (nc->string_at("format", "") == "org.matrix.custom.html")
    out.new_formatted_html = std::string(nc->string_at("formatted_body", ""));
  return out;
}

// Parse MSC3381 poll vote response (m.poll.response / org.matrix.msc3381.poll.response).
[[nodiscard]] inline std::optional<poll_response_event> parse_poll_response(const json::value &ev) {
  const std::string_view type = ev.string_at("type", "");
  if (type != "m.poll.response" && type != "org.matrix.msc3381.poll.response")
    return std::nullopt;
  const json::value *content = ev.find("content");
  if (!content || !content->is_object())
    return std::nullopt;
  const json::value *rel = content->find("m.relates_to");
  if (!rel || !rel->is_object() || rel->string_at("rel_type", "") != "m.reference")
    return std::nullopt;
  const std::string_view target = rel->string_at("event_id", "");
  if (target.empty())
    return std::nullopt;
  const json::value *resp = content->find("m.poll.response");
  if (!resp)
    resp = content->find("org.matrix.msc3381.poll.response");
  if (!resp || !resp->is_object())
    return std::nullopt;
  poll_response_event out;
  out.event_id = core::event_id{std::string(ev.string_at("event_id", ""))};
  out.poll_event_id = core::event_id{std::string(target)};
  out.sender = core::user_id{std::string(ev.string_at("sender", ""))};
  out.origin_server_ts = ev.int_at("origin_server_ts", 0);
  if (const json::value *ans = resp->find("answers"); ans && ans->is_array()) {
    for (const auto &a : *ans->as_array())
      if (a.is_string() && !a.as_string().empty())
        out.answers.emplace_back(a.as_string());
  }
  return out;
}

// Parse MSC3381 poll end event target poll_event_id.
[[nodiscard]] inline std::optional<core::event_id> parse_poll_end_target(const json::value &ev) {
  const std::string_view type = ev.string_at("type", "");
  if (type != "m.poll.end" && type != "org.matrix.msc3381.poll.end")
    return std::nullopt;
  const json::value *content = ev.find("content");
  const json::value *rel = (content && content->is_object()) ? content->find("m.relates_to") : nullptr;
  if (!rel || !rel->is_object())
    return std::nullopt;
  const std::string_view target = rel->string_at("event_id", "");
  if (target.empty())
    return std::nullopt;
  return core::event_id{std::string(target)};
}

// Milestone 59 (MSC3952): Extract deduplicated @user:domain mentions and @room from text.
struct extracted_mentions {
  std::vector<std::string> user_ids;
  bool room = false;
};

[[nodiscard]] inline extracted_mentions extract_intentional_mentions(std::string_view text) {
  extracted_mentions out;
  std::set<std::string, std::less<>> seen;
  auto is_boundary = [](char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '(' || c == '[' ||
           c == '<' || c == '"' || c == '\'';
  };
  auto is_id_char = [](char c) {
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalnum(u) != 0 || c == '.' || c == '_' || c == '=' || c == '-' || c == '/' ||
           c == ':' || c == '+';
  };
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] != '@')
      continue;
    if (i > 0 && !is_boundary(text[i - 1]))
      continue;
    std::size_t j = i + 1;
    while (j < text.size() && is_id_char(text[j]))
      ++j;
    while (j > i + 1 && (text[j - 1] == '.' || text[j - 1] == ':' || text[j - 1] == '-'))
      --j;
    const std::string_view tok = text.substr(i, j - i);
    if (tok == "@room") {
      out.room = true;
    } else {
      const std::size_t colon = tok.find(':');
      if (colon != std::string_view::npos && colon > 1 && colon + 1 < tok.size()) {
        const std::string uid(tok);
        if (seen.insert(uid).second)
          out.user_ids.push_back(uid);
      }
    }
    i = j;
  }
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

// ---------------------------------------------------------------------------
// Milestone 5: MSC3381 Polls, MSC3488 Locations, and Draupnir Policy Rules
// ---------------------------------------------------------------------------

struct poll_answer {
  std::string id;
  std::string text;
};

struct poll_state {
  core::event_id poll_event_id;
  std::string question;
  std::uint32_t max_selections = 1;
  bool disclosed = true;
  bool closed = false;
  std::vector<poll_answer> answers;
  std::map<std::string, std::pair<core::moment, std::vector<std::string>>> votes_by_user;

  void record_vote(std::string_view sender, core::moment ts, std::vector<std::string> answer_ids) {
    if (closed)
      return;
    if (answer_ids.size() > max_selections)
      answer_ids.resize(max_selections);
    auto it = votes_by_user.find(std::string(sender));
    if (it == votes_by_user.end() || ts >= it->second.first)
      votes_by_user.insert_or_assign(std::string(sender), std::make_pair(ts, std::move(answer_ids)));
  }

  void retract_vote(std::string_view sender) { votes_by_user.erase(std::string(sender)); }

  [[nodiscard]] std::map<std::string, std::size_t> tally() const {
    std::map<std::string, std::size_t> counts;
    for (const auto &a : answers)
      counts[a.id] = 0;
    for (const auto &[user, vote] : votes_by_user) {
      for (const auto &aid : vote.second)
        if (counts.contains(aid))
          ++counts[aid];
    }
    return counts;
  }
};

[[nodiscard]] inline std::optional<poll_state> parse_poll_start(const json::value &ev) {
  const std::string_view type = ev.string_at("type", "");
  if (type != "m.poll.start" && type != "org.matrix.msc3381.poll.start")
    return std::nullopt;
  const json::value *content = ev.find("content");
  if (!content)
    return std::nullopt;
  const json::value *poll = content->find("m.poll");
  if (!poll)
    poll = content->find("org.matrix.msc3381.poll.start");
  if (!poll || !poll->is_object())
    return std::nullopt;

  poll_state out;
  out.poll_event_id = core::event_id{std::string(ev.string_at("event_id", ""))};
  out.max_selections = static_cast<std::uint32_t>(std::max<std::int64_t>(1, poll->int_at("max_selections", 1)));
  out.disclosed = poll->string_at("kind", "m.poll.disclosed") != "m.poll.undisclosed";
  if (const json::value *q = poll->find("question"); q && q->is_object())
    out.question = std::string(q->string_at("m.text", q->string_at("org.matrix.msc1767.text", q->string_at("body", ""))));
  if (const json::value *ans = poll->find("answers"); ans && ans->is_array()) {
    for (const auto &a : *ans->as_array()) {
      const std::string id(a.string_at("id", ""));
      const std::string txt(a.string_at("m.text", a.string_at("org.matrix.msc1767.text", "")));
      if (!id.empty())
        out.answers.push_back({id, txt});
    }
  }
  return out.question.empty() || out.answers.empty() ? std::nullopt : std::optional<poll_state>(std::move(out));
}

struct geo_location {
  double latitude = 0.0;
  double longitude = 0.0;
  double uncertainty_meters = 0.0;
  bool valid = false;
};

// Parse RFC 5870 / MSC3488 geo URI (`geo:52.5200,13.4050;u=12.5`).
[[nodiscard]] inline geo_location parse_geo_uri(std::string_view uri) {
  geo_location out;
  if (!uri.starts_with("geo:"))
    return out;
  uri.remove_prefix(4);
  const std::size_t semi = uri.find(';');
  const std::string_view coords = semi == std::string_view::npos ? uri : uri.substr(0, semi);
  const std::size_t comma = coords.find(',');
  if (comma == std::string_view::npos)
    return out;
  auto parse_num = [](std::string_view s, double &dst) -> bool {
    const std::string tmp(s);
    char *end = nullptr;
    dst = std::strtod(tmp.c_str(), &end);
    return end != tmp.c_str() && *end == '\0';
  };
  if (!parse_num(coords.substr(0, comma), out.latitude) ||
      !parse_num(coords.substr(comma + 1), out.longitude))
    return out;
  if (semi != std::string_view::npos) {
    const std::string_view params = uri.substr(semi + 1);
    if (const std::size_t u = params.find("u="); u != std::string_view::npos) {
      const std::size_t end = params.find(';', u + 2);
      const std::string_view uv =
          end == std::string_view::npos ? params.substr(u + 2) : params.substr(u + 2, end - (u + 2));
      (void)parse_num(uv, out.uncertainty_meters);
    }
  }
  out.valid = out.latitude >= -90.0 && out.latitude <= 90.0 &&
              out.longitude >= -180.0 && out.longitude <= 180.0;
  return out;
}

// Draupnir / Mjolnir policy glob matcher (`*` and `?` wildcards for m.policy.rule.*).
[[nodiscard]] inline bool policy_glob_match(std::string_view pattern,
                                            std::string_view entity) noexcept {
  std::size_t pi = 0, ei = 0;
  std::size_t star_p = std::string_view::npos, star_e = 0;
  while (ei < entity.size()) {
    if (pi < pattern.size() && (pattern[pi] == '?' || pattern[pi] == entity[ei])) {
      ++pi;
      ++ei;
    } else if (pi < pattern.size() && pattern[pi] == '*') {
      star_p = pi++;
      star_e = ei;
    } else if (star_p != std::string_view::npos) {
      pi = star_p + 1;
      ei = ++star_e;
    } else {
      return false;
    }
  }
  while (pi < pattern.size() && pattern[pi] == '*')
    ++pi;
  return pi == pattern.size();
}

}  // namespace pchat::proto::matrix
