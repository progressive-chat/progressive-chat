// SPDX-License-Identifier: AGPL-3.0-only
// pchat.core.notifications -- Pure C++26 Matrix Spec 11.13 Push Rules &
// cross-protocol mention/highlight notification engine (override, content,
// room, sender, and underride tiers + DND + keyword matching + inbox log).
export module pchat.core.notifications;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;

export namespace pchat::core::notifications {

namespace json = pchat::core::json;

enum class push_rule_tier : std::uint8_t {
  override_tier = 0,
  content_tier = 1,
  room_tier = 2,
  sender_tier = 3,
  underride_tier = 4,
};

struct notification_decision {
  bool notify = false;
  bool highlight = false;
  bool play_sound = false;
  push_rule_tier tier = push_rule_tier::underride_tier;
  std::string matched_rule;
};

struct notification_item {
  std::uint64_t seq = 0;
  core::room_id room;
  core::event_id event;
  std::string sender;
  std::string preview;
  bool highlight = false;
  core::moment ts = 0;
  std::string rule_id;
};

class push_rules_engine {
 public:
  void set_self(std::string user_id, std::string display_name = {}) {
    self_user_id_ = std::move(user_id);
    self_display_name_ = std::move(display_name);
  }

  void set_dnd(bool enabled) noexcept { dnd_enabled_ = enabled; }
  [[nodiscard]] bool dnd() const noexcept { return dnd_enabled_; }

  void add_keyword(std::string kw) {
    if (kw.empty())
      return;
    const std::string norm = to_lower(kw);
    for (const auto &k : keywords_)
      if (to_lower(k) == norm)
        return;
    keywords_.push_back(std::move(kw));
  }

  bool remove_keyword(std::string_view kw) {
    const std::string norm = to_lower(kw);
    const auto n = std::erase_if(keywords_, [&](const std::string &k) { return to_lower(k) == norm; });
    return n > 0;
  }

  void set_room_level(std::string_view room_id, core::notification_level lvl) {
    if (!room_id.empty())
      room_levels_.insert_or_assign(std::string(room_id), lvl);
  }

  [[nodiscard]] core::notification_level room_level(const core::room_summary &room) const noexcept {
    if (auto it = room_levels_.find(room.id.value); it != room_levels_.end())
      return it->second;
    return room.notifications;
  }

  void mute_sender(std::string sender_id) {
    if (!sender_id.empty()) {
      vip_senders_.erase(sender_id);
      muted_senders_.insert(std::move(sender_id));
    }
  }

  void unmute_sender(std::string_view sender_id) { muted_senders_.erase(std::string(sender_id)); }

  void set_vip_sender(std::string sender_id) {
    if (!sender_id.empty()) {
      muted_senders_.erase(sender_id);
      vip_senders_.insert(std::move(sender_id));
    }
  }

  void clear_inbox() noexcept {
    inbox_.clear();
    unread_alerts_ = 0;
  }

  [[nodiscard]] std::size_t unread_alerts() const noexcept { return unread_alerts_; }
  [[nodiscard]] const std::vector<notification_item> &inbox() const noexcept { return inbox_; }
  [[nodiscard]] const std::vector<std::string> &keywords() const noexcept { return keywords_; }

  // Evaluate Matrix Spec 11.13 push rule tiers in strict priority order:
  // override > content > room > sender > underride.
  [[nodiscard]] notification_decision evaluate(const core::room_summary &room,
                                               const core::timeline_event &ev) const {
    notification_decision d;
    if (ev.outgoing || ev.kind == core::message_kind::redacted)
      return d;
    if (!self_user_id_.empty() && ev.sender.value == self_user_id_)
      return d;

    // 1. Override tier: master DND, muted sender, room-wide mute, or @room mention.
    if (dnd_enabled_) {
      d.tier = push_rule_tier::override_tier;
      d.matched_rule = ".m.rule.master";
      return d;
    }
    if (muted_senders_.contains(ev.sender.value)) {
      d.tier = push_rule_tier::override_tier;
      d.matched_rule = ".m.rule.suppress_sender";
      return d;
    }
    const core::notification_level rlvl = room_level(room);
    if (rlvl == core::notification_level::muted) {
      d.tier = push_rule_tier::room_tier;
      d.matched_rule = ".m.rule.room.muted";
      return d;
    }
    if (ev.mentions_room) {
      d.notify = true;
      d.highlight = true;
      d.play_sound = true;
      d.tier = push_rule_tier::override_tier;
      d.matched_rule = ".m.rule.roomnotif";
      return d;
    }

    // 2. Content tier: MSC3952 intentional user mention, displayname match, or keyword match.
    if (!self_user_id_.empty()) {
      for (const auto &u : ev.intentional_mentions) {
        if (u.value == self_user_id_) {
          d.notify = true;
          d.highlight = true;
          d.play_sound = true;
          d.tier = push_rule_tier::content_tier;
          d.matched_rule = ".m.rule.is_user_mention";
          return d;
        }
      }
    }
    const std::string body_low = to_lower(ev.body);
    if (!self_display_name_.empty() &&
        contains_word_ci(body_low, to_lower(self_display_name_))) {
      d.notify = true;
      d.highlight = true;
      d.play_sound = true;
      d.tier = push_rule_tier::content_tier;
      d.matched_rule = ".m.rule.contains_display_name";
      return d;
    }
    for (const auto &kw : keywords_) {
      if (contains_word_ci(body_low, to_lower(kw))) {
        d.notify = true;
        d.highlight = true;
        d.play_sound = true;
        d.tier = push_rule_tier::content_tier;
        d.matched_rule = ".m.rule.keyword." + kw;
        return d;
      }
    }

    // 3. Room tier: mentions_only suppresses non-mention room messages.
    if (rlvl == core::notification_level::mentions_only) {
      d.tier = push_rule_tier::room_tier;
      d.matched_rule = ".m.rule.room.mentions_only";
      return d;
    }

    // 4. Sender tier: VIP senders always highlight with sound.
    if (vip_senders_.contains(ev.sender.value)) {
      d.notify = true;
      d.highlight = true;
      d.play_sound = true;
      d.tier = push_rule_tier::sender_tier;
      d.matched_rule = ".m.rule.sender.vip";
      return d;
    }

    // 5. Underride tier: 1:1 DM or normal room message.
    if (room.kind == core::room_kind::direct || room.member_count == 2u) {
      d.notify = true;
      d.highlight = false;
      d.play_sound = true;
      d.tier = push_rule_tier::underride_tier;
      d.matched_rule = ".m.rule.room_one_to_one";
      return d;
    }
    if (ev.kind != core::message_kind::notice) {
      d.notify = true;
      d.highlight = false;
      d.play_sound = false;
      d.tier = push_rule_tier::underride_tier;
      d.matched_rule = ".m.rule.message";
    }
    return d;
  }

  notification_decision ingest_event(const core::room_summary &room,
                                     const core::timeline_event &ev) {
    const auto dec = evaluate(room, ev);
    if (!dec.notify)
      return dec;
    // Deduplicate already-alerted events.
    if (!ev.id.empty()) {
      for (const auto &it : inbox_) {
        if (it.event == ev.id)
          return dec;
      }
    }
    std::string prev = ev.body;
    if (prev.size() > 96u)
      prev = prev.substr(0, 93u) + "...";
    inbox_.push_back({next_seq_++, room.id, ev.id,
                      ev.sender_display_name.empty() ? ev.sender.value : ev.sender_display_name,
                      std::move(prev), dec.highlight, ev.origin_server_ts, dec.matched_rule});
    if (inbox_.size() > 128u)
      inbox_.erase(inbox_.begin());
    ++unread_alerts_;
    return dec;
  }

  [[nodiscard]] std::string summary() const {
    std::string out = "Notifications [";
    out += dnd_enabled_ ? "DND" : "LIVE";
    out += "] alerts=" + std::to_string(unread_alerts_) +
           " keywords=" + std::to_string(keywords_.size()) +
           " room_rules=" + std::to_string(room_levels_.size()) +
           " muted_senders=" + std::to_string(muted_senders_.size()) +
           " vip=" + std::to_string(vip_senders_.size());
    return out;
  }

  [[nodiscard]] std::string serialize_json() const {
    json::object root;
    root.insert_or_assign("dnd", json::value(dnd_enabled_));
    json::array kws;
    for (const auto &k : keywords_)
      kws.emplace_back(k);
    root.insert_or_assign("keywords", json::value(std::move(kws)));
    json::object rlvls;
    for (const auto &[rid, lvl] : room_levels_)
      rlvls.insert_or_assign(rid, json::value(static_cast<std::int64_t>(lvl)));
    root.insert_or_assign("room_levels", json::value(std::move(rlvls)));
    json::array ms;
    for (const auto &s : muted_senders_)
      ms.emplace_back(s);
    root.insert_or_assign("muted_senders", json::value(std::move(ms)));
    json::array vs;
    for (const auto &s : vip_senders_)
      vs.emplace_back(s);
    root.insert_or_assign("vip_senders", json::value(std::move(vs)));
    return json::dump_canonical(json::value(std::move(root)));
  }

  bool restore_json(std::string_view raw) {
    auto doc = json::parse(raw);
    if (!doc || !doc->is_object())
      return false;
    dnd_enabled_ = doc->bool_at("dnd", false);
    keywords_.clear();
    if (const auto *kws = doc->find("keywords"); kws && kws->is_array()) {
      for (const auto &v : *kws->as_array())
        if (v.is_string() && !v.as_string().empty())
          keywords_.emplace_back(v.as_string());
    }
    room_levels_.clear();
    if (const auto *rl = doc->find("room_levels"); rl && rl->is_object()) {
      for (const auto &[rid, val] : *rl->as_object()) {
        const auto raw_lvl = std::clamp<std::int64_t>(val.as_int(0), 0, 2);
        room_levels_.insert_or_assign(rid, static_cast<core::notification_level>(raw_lvl));
      }
    }
    muted_senders_.clear();
    if (const auto *ms = doc->find("muted_senders"); ms && ms->is_array()) {
      for (const auto &v : *ms->as_array())
        if (v.is_string() && !v.as_string().empty())
          muted_senders_.emplace(v.as_string());
    }
    vip_senders_.clear();
    if (const auto *vs = doc->find("vip_senders"); vs && vs->is_array()) {
      for (const auto &v : *vs->as_array())
        if (v.is_string() && !v.as_string().empty())
          vip_senders_.emplace(v.as_string());
    }
    return true;
  }

 private:
  static std::string to_lower(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
      const unsigned char u = static_cast<unsigned char>(c);
      out.push_back((u >= 'A' && u <= 'Z') ? static_cast<char>(u - 'A' + 'a') : c);
    }
    return out;
  }

  static bool is_word_char(char c) noexcept {
    const unsigned char u = static_cast<unsigned char>(c);
    return (u >= 'a' && u <= 'z') || (u >= '0' && u <= '9') || c == '_';
  }

  static bool contains_word_ci(std::string_view haystack_lower, std::string_view needle_lower) {
    if (needle_lower.empty() || haystack_lower.size() < needle_lower.size())
      return false;
    std::size_t pos = 0;
    while ((pos = haystack_lower.find(needle_lower, pos)) != std::string_view::npos) {
      const bool left_ok = (pos == 0 || !is_word_char(haystack_lower[pos - 1]));
      const std::size_t end = pos + needle_lower.size();
      const bool right_ok = (end == haystack_lower.size() || !is_word_char(haystack_lower[end]));
      if (left_ok && right_ok)
        return true;
      ++pos;
    }
    return false;
  }

  std::string self_user_id_;
  std::string self_display_name_;
  bool dnd_enabled_ = false;
  std::vector<std::string> keywords_;
  std::map<std::string, core::notification_level, std::less<>> room_levels_;
  std::set<std::string, std::less<>> muted_senders_;
  std::set<std::string, std::less<>> vip_senders_;
  std::vector<notification_item> inbox_;
  std::size_t unread_alerts_ = 0;
  std::uint64_t next_seq_ = 1;
};

}  // namespace pchat::core::notifications
