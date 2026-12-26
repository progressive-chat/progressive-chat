// SPDX-License-Identifier: AGPL-3.0-only
// pchat.core.model -- Unified multi-protocol and agentic domain model.
export module pchat.core.model;

import std;
import pchat.core.types;

export namespace pchat::core {

struct reaction_group {
  std::string key;  // Emoji or custom MSC2545 mxc:// shortcode.
  std::vector<user_id> senders;
  bool self_reacted = false;
};

struct edit_revision {
  event_id revision_event_id;
  std::string body;
  moment edited_at = 0;
};

struct link_preview {
  std::string url;
  std::string title;
  std::string description;
  std::string site_name;
  std::string image_mxc;
  bool embedded_encrypted = false;  // MSC4095 client-side preview.
};

struct media_attachment {
  std::string mxc_url;
  std::string filename;
  std::string mimetype;
  std::string blurhash;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint64_t size_bytes = 0;
  std::uint32_t duration_ms = 0;         // MSC1767 / MSC3246 audio/video duration
  std::vector<std::uint16_t> waveform;   // MSC3246 normalized amplitudes [0..1024]
  bool encrypted = false;
  std::string encrypted_file_json;  // Raw Matrix Spec v2 EncryptedFile JSON
};

struct poll_snapshot {
  std::string question;
  std::vector<std::pair<std::string, std::string>> choices;  // (answer_id, label)
  std::map<std::string, std::string, std::less<>> votes;     // sender_user_id -> answer_id
  bool closed = false;

  [[nodiscard]] std::map<std::string, std::size_t, std::less<>> tally() const {
    std::map<std::string, std::size_t, std::less<>> counts;
    for (const auto &[aid, _] : choices)
      counts[aid] = 0;
    for (const auto &[_, aid] : votes) {
      if (auto it = counts.find(aid); it != counts.end())
        ++it->second;
    }
    return counts;
  }

  [[nodiscard]] std::string format_summary() const {
    const auto counts = tally();
    std::string out = (closed ? "[Poll Closed] " : "[Poll] ") + question;
    for (const auto &[aid, label] : choices) {
      const std::size_t n = counts.contains(aid) ? counts.at(aid) : 0u;
      out += " | [" + aid + "] " + label + " (" + std::to_string(n) + ")";
    }
    return out;
  }
};

struct agent_tool_trace {
  std::string call_id;
  std::string tool_name;
  std::string arguments_summary;
  std::string result_summary;
  std::int64_t duration_ms = 0;
  bool succeeded = true;
};

struct agent_turn_meta {
  std::string model_id;
  std::string harness_profile;
  std::string thinking_text;
  std::int64_t thinking_ms = 0;
  std::uint32_t input_tokens = 0;
  std::uint32_t output_tokens = 0;
  std::vector<agent_tool_trace> tool_calls;
  bool thinking_expanded = false;
};

enum class message_kind : std::uint8_t {
  text = 0,
  notice = 1,
  emote = 2,
  media = 3,
  poll = 4,
  location = 5,
  state = 6,
  agent_response = 7,
  agent_diff = 8,
  agent_terminal = 9,
  redacted = 10,
};

struct timeline_event {
  event_id id;
  room_id room;
  user_id sender;
  std::string sender_display_name;
  message_kind kind = message_kind::text;
  std::string body;
  std::string formatted_html;
  moment origin_server_ts = 0;
  moment local_backdate_ts = 0;  // Preserved when queued offline.
  delivery_state delivery = delivery_state::synced;
  bool outgoing = false;
  bool encrypted = false;
  bool spoiler = false;
  std::string spoiler_reason;
  bool spoiler_revealed = false;
  std::optional<event_id> reply_to;
  std::optional<thread_id> thread_root;
  std::vector<user_id> intentional_mentions;  // MSC3952
  bool mentions_room = false;
  std::vector<reaction_group> reactions;
  std::vector<edit_revision> edit_history;  // AyuGram / mux style edit history
  std::vector<link_preview> previews;
  std::optional<media_attachment> attachment;
  std::optional<poll_snapshot> poll;
  std::optional<agent_turn_meta> agent_meta;
};

struct power_levels {
  static constexpr std::int32_t kCreatorInfinitePower = 2'147'483'647;

  std::int32_t users_default = 0;
  std::int32_t events_default = 0;
  std::int32_t state_default = 50;
  std::int32_t ban = 50;
  std::int32_t kick = 50;
  std::int32_t redact = 50;
  std::int32_t invite = 0;
  std::int32_t tombstone = 150;  // Room v12 / MSC4289 default for m.room.tombstone
  std::map<std::string, std::int32_t, std::less<>> users;
  // MSC4289 (Matrix v1.16 / Room v12): room creator + additional_creators hold infinite power
  // and cannot be demoted, kicked, banned, or overridden via m.room.power_levels.
  std::set<std::string, std::less<>> privileged_creators;

  [[nodiscard]] bool is_privileged_creator(std::string_view uid) const noexcept {
    return privileged_creators.contains(uid);
  }

  [[nodiscard]] std::int32_t level_of(std::string_view uid) const noexcept {
    if (privileged_creators.contains(uid))
      return kCreatorInfinitePower;
    auto it = users.find(uid);
    return it == users.end() ? users_default : it->second;
  }

  [[nodiscard]] bool can_send(std::string_view uid) const noexcept {
    return level_of(uid) >= events_default;
  }

  [[nodiscard]] bool can_redact(std::string_view uid) const noexcept {
    return level_of(uid) >= redact;
  }

  [[nodiscard]] bool can_kick(std::string_view uid) const noexcept {
    return level_of(uid) >= kick;
  }

  [[nodiscard]] bool can_ban(std::string_view uid) const noexcept {
    return level_of(uid) >= ban;
  }

  [[nodiscard]] bool can_tombstone(std::string_view uid) const noexcept {
    return is_privileged_creator(uid) || level_of(uid) >= tombstone;
  }

  // MSC4289: enforce that no finite-power admin can alter, demote, kick, or ban a creator.
  [[nodiscard]] bool can_modify_user_power(std::string_view actor, std::string_view target,
                                           std::int32_t new_level) const noexcept {
    if (is_privileged_creator(target))
      return false;  // Privileged creators are immutable in m.room.power_levels
    const std::int32_t actor_pl = level_of(actor);
    const std::int32_t target_pl = level_of(target);
    if (actor_pl < state_default)
      return false;
    if (actor != target && actor_pl <= target_pl)
      return false;
    return new_level <= actor_pl;
  }
};

struct bot_command_info {
  std::string command;
  std::string description;
};

struct room_summary {
  room_id id;
  account_id account;
  protocol_kind protocol = protocol_kind::matrix;
  room_kind kind = room_kind::group;
  std::string name;
  std::string canonical_alias;
  std::string avatar_mxc;
  std::string topic_plain;
  std::string topic_html;  // MSC3765 rich topic
  std::string last_preview;
  moment last_activity_ts = 0;
  std::uint32_t unread_count = 0;
  std::uint32_t highlight_count = 0;
  std::uint32_t thread_unread_count = 0;
  std::uint32_t member_count = 0;
  bool pinned = false;
  bool favourite = false;
  bool low_priority = false;
  bool marked_unread = false;       // MSC2867 m.marked_unread room account data
  bool has_draft = false;
  bool watching_read_only = false;  // Voyage /watch peeked room without joining
  bool historical = false;          // Retained read-only room after kick/ban/leave/tombstone
  std::string tombstone_reason;     // Matrix m.room.tombstone body
  std::optional<room_id> replacement_room;  // Matrix m.room.tombstone replacement_room
  std::string room_version = "11";          // Matrix m.room.create room_version ("12" = Hydra)
  std::optional<room_id> predecessor_room;  // m.room.create / MSC3946 m.room.predecessor
  std::optional<event_id> predecessor_event;
  bool dynamic_predecessor = false;         // true when set via MSC3946 m.room.predecessor
  std::string join_rule = "invite";           // Matrix m.room.join_rules
  std::string history_visibility = "shared";  // Matrix m.room.history_visibility
  std::string guest_access = "forbidden";     // Matrix m.room.guest_access
  bool acl_allow_ip_literals = true;          // Matrix m.room.server_acl
  std::vector<std::string> acl_allow = {"*"};
  std::vector<std::string> acl_deny;
  encryption_state encryption = encryption_state::none;
  notification_level notifications = notification_level::all_messages;
  std::vector<space_id> parent_spaces;
  std::vector<std::string> tags;  // Matrix m.tag keys (m.favourite, m.lowpriority, u.<folder>)
  std::vector<event_id> pinned_events;
  std::optional<event_id> fully_read_event_id;  // Matrix m.fully_read read marker
  std::vector<std::string> typing_users;
  std::map<std::string, std::string, std::less<>> members;         // user_id -> display_name
  std::map<std::string, std::string, std::less<>> pending_knocks;  // MSC2403 user_id -> reason
  std::map<std::string, std::string, std::less<>> banned_users;    // user_id -> ban reason
  std::vector<bot_command_info> bot_commands;                      // MSC4391 room bot commands
  power_levels powers;
  // Agentic room metadata when protocol == protocol_kind::agent.
  std::string active_model;
  std::string harness_profile;
  std::uint32_t context_used_tokens = 0;
  std::uint32_t context_limit_tokens = 200'000;

  [[nodiscard]] bool has_tag(std::string_view tag) const noexcept {
    return std::ranges::find(tags, tag) != tags.end();
  }
};

struct account_profile {
  account_id id;
  protocol_kind protocol = protocol_kind::matrix;
  user_id self_user;
  std::string display_name;
  std::string homeserver_or_endpoint;
  std::string device_id;
  bool enabled = true;
  bool connected = false;
  transport_proxy_kind proxy_kind = transport_proxy_kind::direct;
  std::string proxy_uri;
  notification_level notifications = notification_level::all_messages;
};

struct space_node {
  space_id id;
  std::string name;
  std::string icon_label;
  std::optional<space_id> parent;
  std::vector<room_id> child_rooms;
  std::uint32_t unread_count = 0;
  std::uint32_t highlight_count = 0;
};

struct pending_invite {
  room_id id;
  account_id account;
  std::string room_name;
  std::string inviter;
  std::string topic;
  std::string avatar_mxc;
  bool is_direct = false;
};

struct thread_summary {
  thread_id root_event_id;
  std::string root_preview;
  std::string root_sender;
  std::string latest_reply_preview;
  std::string latest_reply_sender;
  moment latest_ts = 0;
  std::size_t reply_count = 0;
  std::set<std::string, std::less<>> participants;
};

struct user_presence {
  presence_kind status = presence_kind::offline;
  std::string status_msg;
  std::int64_t last_active_ago_ms = 0;
  bool currently_active = false;
};

struct policy_rule_entry {
  std::string kind;            // "user", "server", "room"
  std::string entity_glob;     // Draupnir / Mjolnir glob pattern
  std::string recommendation;  // e.g. "m.ban"
  std::string reason;
};

struct chat_store {
  std::vector<account_profile> accounts;
  std::vector<space_node> spaces;
  std::vector<room_summary> rooms;
  std::vector<pending_invite> pending_invites;
  std::set<std::string, std::less<>> ignored_users;   // Matrix m.ignored_user_list
  std::set<std::string, std::less<>> custom_folders;  // Voyage custom folders (u.<name>)
  std::map<std::string, user_presence, std::less<>> presences;  // Matrix m.presence
  std::vector<policy_rule_entry> policy_rules;                  // Matrix m.policy.rule.* (Draupnir)
  std::map<std::string, std::vector<room_id>, std::less<>> direct_chats;  // Matrix m.direct
  std::map<std::string, std::vector<timeline_event>, std::less<>> timelines;
  std::map<std::string, std::string, std::less<>> drafts;
  std::vector<timeline_event> offline_outbox;
  std::optional<room_id> active_room;
  std::optional<thread_id> active_thread;
  std::optional<space_id> active_space;
  std::optional<std::string> active_folder;
  std::optional<account_id> active_account_filter;
  moment last_list_refresh_ts = 0;

  [[nodiscard]] bool room_visible_for_account(const room_summary &r) const noexcept {
    if (!active_account_filter || active_account_filter->empty())
      return true;
    return r.account == *active_account_filter;
  }

  [[nodiscard]] bool room_visible_for_folder(const room_summary &r) const noexcept {
    if (!active_folder || active_folder->empty())
      return true;
    if (*active_folder == "favourite" || *active_folder == "fav")
      return r.favourite || r.has_tag("m.favourite");
    if (*active_folder == "direct" || *active_folder == "dm")
      return r.kind == room_kind::direct;
    if (*active_folder == "lowpriority")
      return r.low_priority || r.has_tag("m.lowpriority");
    const std::string utag =
        active_folder->starts_with("u.") ? *active_folder : ("u." + *active_folder);
    return r.has_tag(utag);
  }

  [[nodiscard]] bool room_visible_for_filter(const room_summary &r) const noexcept {
    if (!room_visible_for_account(r))
      return false;
    if (!room_visible_for_folder(r))
      return false;
    if (active_space) {
      bool in_space = false;
      for (const auto &ps : r.parent_spaces)
        if (ps == *active_space)
          in_space = true;
      if (!in_space)
        return false;
    }
    return true;
  }

  [[nodiscard]] std::vector<const room_summary *> filtered_rooms() const {
    std::vector<const room_summary *> out;
    for (const auto &r : rooms) {
      if (room_visible_for_filter(r))
        out.push_back(&r);
    }
    return out;
  }

  void set_room_tag(std::string_view rid, std::string_view tag, bool present) {
    auto *r = find_room(rid);
    if (!r || tag.empty())
      return;
    if (present) {
      if (!r->has_tag(tag))
        r->tags.emplace_back(tag);
      if (tag == "m.favourite")
        r->favourite = true;
      else if (tag == "m.lowpriority")
        r->low_priority = true;
      else if (tag.starts_with("u.") && tag.size() > 2)
        custom_folders.emplace(tag.substr(2));
    } else {
      std::erase_if(r->tags, [&](const std::string &t) { return t == tag; });
      if (tag == "m.favourite")
        r->favourite = false;
      else if (tag == "m.lowpriority")
        r->low_priority = false;
    }
  }

  void ignore_user(std::string uid) {
    if (!uid.empty())
      ignored_users.insert(std::move(uid));
  }

  bool unignore_user(std::string_view uid) { return ignored_users.erase(std::string(uid)) > 0; }

  [[nodiscard]] bool is_ignored(std::string_view uid) const noexcept {
    return ignored_users.contains(uid);
  }

  void set_presence(std::string user_id, user_presence p) {
    if (!user_id.empty())
      presences.insert_or_assign(std::move(user_id), std::move(p));
  }

  [[nodiscard]] const user_presence *presence_of(std::string_view user_id) const noexcept {
    if (auto it = presences.find(user_id); it != presences.end())
      return &it->second;
    return nullptr;
  }

  [[nodiscard]] std::vector<std::string> shared_rooms_with(std::string_view user_id) const {
    std::vector<std::string> out;
    for (const auto &r : rooms) {
      if (r.members.contains(user_id))
        out.push_back(r.name.empty() ? r.id.value : r.name);
    }
    return out;
  }

  [[nodiscard]] std::uint32_t unread_for_account(std::string_view acct_id) const noexcept {
    std::uint32_t sum = 0;
    for (const auto &r : rooms) {
      if (acct_id.empty() || r.account.value == acct_id)
        sum += r.unread_count;
    }
    return sum;
  }

  [[nodiscard]] std::size_t room_count_for_account(std::string_view acct_id) const noexcept {
    std::size_t count = 0;
    for (const auto &r : rooms) {
      if (acct_id.empty() || r.account.value == acct_id)
        ++count;
    }
    return count;
  }

  void upsert_invite(pending_invite inv) {
    for (auto &existing : pending_invites) {
      if (existing.id == inv.id) {
        existing = std::move(inv);
        return;
      }
    }
    pending_invites.push_back(std::move(inv));
  }

  bool remove_invite(std::string_view rid) {
    return std::erase_if(pending_invites,
                         [&](const pending_invite &i) { return i.id.value == rid; }) > 0;
  }

  [[nodiscard]] const room_summary *find_room(std::string_view rid) const noexcept {
    for (const auto &r : rooms)
      if (r.id.value == rid)
        return &r;
    return nullptr;
  }

  [[nodiscard]] room_summary *find_room(std::string_view rid) noexcept {
    for (auto &r : rooms)
      if (r.id.value == rid)
        return &r;
    return nullptr;
  }

  [[nodiscard]] const std::vector<timeline_event> *timeline_of(
      std::string_view rid) const noexcept {
    auto it = timelines.find(rid);
    return it == timelines.end() ? nullptr : &it->second;
  }

  bool toggle_spoiler_reveal(std::string_view rid, std::string_view eid,
                             std::optional<bool> force_revealed = std::nullopt) {
    auto it = timelines.find(rid);
    if (it == timelines.end())
      return false;
    for (auto &ev : it->second) {
      if (ev.id.value == eid && ev.spoiler) {
        ev.spoiler_revealed = force_revealed ? *force_revealed : !ev.spoiler_revealed;
        return true;
      }
    }
    return false;
  }

  void set_draft(std::string_view rid, std::string text) {
    if (rid.empty())
      return;
    if (text.empty())
      drafts.erase(std::string(rid));
    else
      drafts.insert_or_assign(std::string(rid), std::move(text));
    if (auto *r = find_room(rid))
      r->has_draft = drafts.contains(rid);
  }

  [[nodiscard]] std::string_view draft_of(std::string_view rid) const noexcept {
    if (auto it = drafts.find(rid); it != drafts.end())
      return it->second;
    return {};
  }

  // Index all MSC3440 threads in a room sorted by most recent activity.
  [[nodiscard]] std::vector<thread_summary> list_threads(std::string_view rid) const {
    const auto *tl = timeline_of(rid);
    if (!tl)
      return {};
    std::map<std::string, const timeline_event *, std::less<>> by_id;
    for (const auto &ev : *tl)
      if (!ev.id.empty())
        by_id.insert_or_assign(ev.id.value, &ev);

    std::map<std::string, thread_summary, std::less<>> index;
    for (const auto &ev : *tl) {
      if (!ev.thread_root || ev.thread_root->empty())
        continue;
      const std::string &root_id = ev.thread_root->value;
      auto &sum = index[root_id];
      if (sum.root_event_id.empty()) {
        sum.root_event_id = *ev.thread_root;
        if (auto rit = by_id.find(root_id); rit != by_id.end()) {
          sum.root_preview = rit->second->body;
          sum.root_sender = rit->second->sender_display_name.empty()
                                ? rit->second->sender.value
                                : rit->second->sender_display_name;
          sum.latest_ts = rit->second->origin_server_ts;
          if (!rit->second->sender.empty())
            sum.participants.insert(rit->second->sender.value);
        }
      }
      ++sum.reply_count;
      if (!ev.sender.empty())
        sum.participants.insert(ev.sender.value);
      if (ev.origin_server_ts >= sum.latest_ts) {
        sum.latest_ts = ev.origin_server_ts;
        sum.latest_reply_preview = ev.kind == message_kind::redacted ? "Message redacted" : ev.body;
        sum.latest_reply_sender =
            ev.sender_display_name.empty() ? ev.sender.value : ev.sender_display_name;
      }
    }
    std::vector<thread_summary> out;
    out.reserve(index.size());
    for (auto &[_, ts] : index)
      out.push_back(std::move(ts));
    std::ranges::sort(out, [](const thread_summary &a, const thread_summary &b) {
      if (a.latest_ts != b.latest_ts)
        return a.latest_ts > b.latest_ts;
      return a.root_event_id.value < b.root_event_id.value;
    });
    return out;
  }

  // Return root event (if present) + all replies belonging to an MSC3440 thread.
  [[nodiscard]] std::vector<const timeline_event *> thread_events(
      std::string_view rid, std::string_view root_event_id) const {
    const auto *tl = timeline_of(rid);
    if (!tl || root_event_id.empty())
      return {};
    std::vector<const timeline_event *> out;
    for (const auto &ev : *tl) {
      if (ev.id.value == root_event_id ||
          (ev.thread_root && ev.thread_root->value == root_event_id)) {
        out.push_back(&ev);
      }
    }
    return out;
  }

  void append_event(timeline_event ev) {
    if (!ev.outgoing && !ev.sender.empty() && ignored_users.contains(ev.sender.value))
      return;  // Suppress messages from users in Matrix m.ignored_user_list.
    const std::string key = ev.room.value;
    auto &tl = timelines[key];
    if (!ev.id.empty()) {
      for (const auto &existing : tl) {
        if (existing.id == ev.id)
          return;  // Deduplicate repeated /sync or backfill events by event_id.
      }
    }
    if (auto *room = find_room(key)) {
      room->last_preview = ev.kind == message_kind::redacted ? "Message redacted" : ev.body;
      room->last_activity_ts = std::max(room->last_activity_ts, ev.origin_server_ts);
    }
    if (ev.delivery == delivery_state::offline_queued)
      offline_outbox.push_back(ev);
    tl.push_back(std::move(ev));
  }

  // Prepend historical backfill events chronologically while deduplicating by event_id.
  std::size_t prepend_events_dedup(const room_id &room, std::vector<timeline_event> batch) {
    auto &tl = timelines[room.value];
    std::set<std::string, std::less<>> seen;
    for (const auto &existing : tl)
      if (!existing.id.empty())
        seen.insert(existing.id.value);
    std::vector<timeline_event> unique;
    unique.reserve(batch.size());
    for (auto &ev : batch) {
      if (!ev.id.empty() && !seen.insert(ev.id.value).second)
        continue;
      unique.push_back(std::move(ev));
    }
    const std::size_t added = unique.size();
    if (added > 0) {
      tl.insert(tl.begin(), std::make_move_iterator(unique.begin()),
                std::make_move_iterator(unique.end()));
    }
    return added;
  }

  void upsert_direct_chat(std::string_view peer_user_id, const room_id &rid) {
    if (peer_user_id.empty() || rid.empty())
      return;
    auto &vec = direct_chats[std::string(peer_user_id)];
    if (std::ranges::find(vec, rid) == vec.end())
      vec.push_back(rid);
    if (auto *r = find_room(rid.value))
      r->kind = room_kind::direct;
  }

  [[nodiscard]] std::size_t unread_count_after_read_marker(std::string_view rid) const noexcept {
    const auto *rs = find_room(rid);
    const auto *tl = timeline_of(rid);
    if (!rs || !tl || tl->empty() || !rs->fully_read_event_id || rs->fully_read_event_id->empty())
      return 0;
    for (std::size_t i = tl->size(); i > 0; --i) {
      if ((*tl)[i - 1].id == *rs->fully_read_event_id)
        return tl->size() - i;
    }
    return 0;
  }

  // Deterministic Voyage / Progressive-Android inspired room comparator:
  // pinned > favourite > unread highlight > unread > recent activity > name.
  void sort_rooms() {
    std::ranges::sort(rooms, [](const room_summary &a, const room_summary &b) {
      if (a.pinned != b.pinned)
        return a.pinned > b.pinned;
      if (a.favourite != b.favourite)
        return a.favourite > b.favourite;
      if (a.low_priority != b.low_priority)
        return a.low_priority < b.low_priority;
      if (a.last_activity_ts != b.last_activity_ts)
        return a.last_activity_ts > b.last_activity_ts;
      return a.name < b.name;
    });
  }
};

}  // namespace pchat::core
