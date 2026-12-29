// SPDX-License-Identifier: AGPL-3.0-only
// pchat.store.vault -- Pure C++26 encrypted local vault (PCV1 authenticated
// HKDF-SHA256 stream + HMAC-SHA256 MAC), offline-first backdated outbox queue,
// Voyage structured full-text search index, and HTML/JSON/TXT chat exporter.
export module pchat.store.vault;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.crypto.curve25519;
import pchat.theme.palette;

export namespace pchat::store {

// Authenticated local vault envelope (PCV1):
// [4B magic "PCV1"][16B salt][ciphertext][32B HMAC-SHA256 over magic+salt+ciphertext]
// Keystream generated via SHA-256 CTR mode with HKDF-derived encryption key (Encrypt-then-MAC).
[[nodiscard]] inline crypto::byte_vec seal_vault(std::span<const std::uint8_t> plaintext,
                                                 std::string_view passphrase,
                                                 const std::array<std::uint8_t, 16> &salt) {
  const std::span<const std::uint8_t> pass_bytes(
      reinterpret_cast<const std::uint8_t *>(passphrase.data()), passphrase.size());
  static constexpr std::array<std::uint8_t, 14> kInfo = {'P', 'C', 'H', 'A', 'T', '_', 'V',
                                                         'A', 'U', 'L', 'T', '_', 'V', '1'};
  const auto key_material = crypto::hkdf_sha256(salt, pass_bytes, kInfo, 64);
  const auto enc_key = std::span<const std::uint8_t>(key_material).subspan(0, 32);
  const auto mac_key = std::span<const std::uint8_t>(key_material).subspan(32, 32);

  crypto::byte_vec out;
  out.reserve(4 + 16 + plaintext.size() + 32);
  out.insert(out.end(), {'P', 'C', 'V', '1'});
  out.insert(out.end(), salt.begin(), salt.end());

  std::uint64_t counter = 0;
  for (std::size_t off = 0; off < plaintext.size(); off += 32, ++counter) {
    crypto::sha256_hasher h;
    h.update(enc_key);
    h.update(salt);
    std::array<std::uint8_t, 8> ctr{};
    for (int i = 0; i < 8; ++i)
      ctr[i] = static_cast<std::uint8_t>((counter >> (i * 8)) & 0xFFu);
    h.update(ctr);
    const auto ks = h.finish();
    const std::size_t n = std::min<std::size_t>(32, plaintext.size() - off);
    for (std::size_t i = 0; i < n; ++i)
      out.push_back(static_cast<std::uint8_t>(plaintext[off + i] ^ ks[i]));
  }

  const auto tag = crypto::hmac_sha256(mac_key, out);
  out.insert(out.end(), tag.begin(), tag.end());
  return out;
}

[[nodiscard]] inline std::optional<crypto::byte_vec> open_vault(
    std::span<const std::uint8_t> sealed, std::string_view passphrase) {
  if (sealed.size() < 4 + 16 + 32)
    return std::nullopt;
  if (sealed[0] != 'P' || sealed[1] != 'C' || sealed[2] != 'V' || sealed[3] != '1')
    return std::nullopt;

  const auto salt = sealed.subspan(4, 16);
  const auto payload = sealed.subspan(0, sealed.size() - 32);
  const auto given_tag = sealed.subspan(sealed.size() - 32, 32);
  const auto ciphertext = sealed.subspan(20, sealed.size() - 52);

  const std::span<const std::uint8_t> pass_bytes(
      reinterpret_cast<const std::uint8_t *>(passphrase.data()), passphrase.size());
  static constexpr std::array<std::uint8_t, 14> kInfo = {'P', 'C', 'H', 'A', 'T', '_', 'V',
                                                         'A', 'U', 'L', 'T', '_', 'V', '1'};
  const auto key_material = crypto::hkdf_sha256(salt, pass_bytes, kInfo, 64);
  const auto enc_key = std::span<const std::uint8_t>(key_material).subspan(0, 32);
  const auto mac_key = std::span<const std::uint8_t>(key_material).subspan(32, 32);

  const auto expected_tag = crypto::hmac_sha256(mac_key, payload);
  if (!crypto::constant_time_equal(expected_tag, given_tag))
    return std::nullopt;

  crypto::byte_vec plain;
  plain.reserve(ciphertext.size());
  std::uint64_t counter = 0;
  for (std::size_t off = 0; off < ciphertext.size(); off += 32, ++counter) {
    crypto::sha256_hasher h;
    h.update(enc_key);
    h.update(salt);
    std::array<std::uint8_t, 8> ctr{};
    for (int i = 0; i < 8; ++i)
      ctr[i] = static_cast<std::uint8_t>((counter >> (i * 8)) & 0xFFu);
    h.update(ctr);
    const auto ks = h.finish();
    const std::size_t n = std::min<std::size_t>(32, ciphertext.size() - off);
    for (std::size_t i = 0; i < n; ++i)
      plain.push_back(static_cast<std::uint8_t>(ciphertext[off + i] ^ ks[i]));
  }
  return plain;
}

// Offline-first backdated outbox queue (inspired by progressive-android).
struct queued_outbound {
  std::string txn_id;
  core::room_id room;
  std::string body;
  core::moment created_local_ts = 0;
  std::uint32_t attempts = 0;
  core::moment next_retry_ts = 0;
  core::protocol_kind protocol = core::protocol_kind::matrix;
  std::string local_event_id;
  std::optional<core::thread_id> thread_root;
};

class outbox_queue {
 public:
  bool enqueue(queued_outbound item) {
    for (const auto &existing : items_)
      if (existing.txn_id == item.txn_id)
        return false;  // Deduplicate by transaction ID.
    items_.push_back(std::move(item));
    return true;
  }

  [[nodiscard]] std::vector<const queued_outbound *> due_at(core::moment now_ms) const {
    std::vector<const queued_outbound *> out;
    for (const auto &it : items_)
      if (it.next_retry_ts <= now_ms)
        out.push_back(&it);
    return out;
  }

  void mark_retry(std::string_view txn_id, core::moment now_ms, std::int64_t backoff_ms) {
    for (auto &it : items_) {
      if (it.txn_id == txn_id) {
        ++it.attempts;
        it.next_retry_ts = now_ms + backoff_ms;
        return;
      }
    }
  }

  // Exponential backoff retry schedule: base * 2^(attempts-1), capped at max_backoff_ms.
  [[nodiscard]] std::int64_t mark_retry_exponential(std::string_view txn_id, core::moment now_ms,
                                                    std::int64_t base_backoff_ms = 2'000,
                                                    std::int64_t max_backoff_ms = 60'000) {
    for (auto &it : items_) {
      if (it.txn_id == txn_id) {
        ++it.attempts;
        const std::uint32_t shift = std::min<std::uint32_t>(it.attempts - 1u, 5u);
        const std::int64_t delay = std::min(max_backoff_ms, base_backoff_ms << shift);
        it.next_retry_ts = now_ms + delay;
        return delay;
      }
    }
    return 0;
  }

  bool acknowledge(std::string_view txn_id) {
    const auto old_size = items_.size();
    std::erase_if(items_, [&](const queued_outbound &it) { return it.txn_id == txn_id; });
    return items_.size() < old_size;
  }

  void clear() noexcept { items_.clear(); }

  [[nodiscard]] const std::vector<queued_outbound> &items() const noexcept { return items_; }
  [[nodiscard]] std::size_t size() const noexcept { return items_.size(); }

  [[nodiscard]] std::string serialize_json() const {
    core::json::array arr;
    for (const auto &it : items_) {
      core::json::object obj;
      obj.insert_or_assign("txn_id", core::json::value(it.txn_id));
      obj.insert_or_assign("room", core::json::value(it.room.value));
      obj.insert_or_assign("body", core::json::value(it.body));
      obj.insert_or_assign("created_local_ts", core::json::value(it.created_local_ts));
      obj.insert_or_assign("attempts", core::json::value(static_cast<std::int64_t>(it.attempts)));
      obj.insert_or_assign("next_retry_ts", core::json::value(it.next_retry_ts));
      obj.insert_or_assign("protocol", core::json::value(static_cast<std::int64_t>(it.protocol)));
      if (!it.local_event_id.empty())
        obj.insert_or_assign("local_event_id", core::json::value(it.local_event_id));
      if (it.thread_root && !it.thread_root->empty())
        obj.insert_or_assign("thread_root", core::json::value(it.thread_root->value));
      arr.emplace_back(std::move(obj));
    }
    return core::json::dump_canonical(core::json::value(std::move(arr)));
  }

  bool restore_json(std::string_view raw) {
    auto doc = core::json::parse(raw);
    if (!doc || !doc->is_array())
      return false;
    items_.clear();
    for (const auto &v : *doc->as_array()) {
      if (!v.is_object())
        continue;
      queued_outbound q;
      q.txn_id = std::string(v.string_at("txn_id", ""));
      q.room = core::room_id{std::string(v.string_at("room", ""))};
      q.body = std::string(v.string_at("body", ""));
      if (q.txn_id.empty() || q.room.empty())
        continue;
      q.created_local_ts = v.int_at("created_local_ts", 0);
      q.attempts = static_cast<std::uint32_t>(std::max<std::int64_t>(0, v.int_at("attempts", 0)));
      q.next_retry_ts = v.int_at("next_retry_ts", 0);
      q.protocol = static_cast<core::protocol_kind>(
          std::clamp<std::int64_t>(v.int_at("protocol", 0), 0, 3));
      q.local_event_id = std::string(v.string_at("local_event_id", ""));
      if (const std::string_view tr = v.string_at("thread_root", ""); !tr.empty())
        q.thread_root = core::thread_id{std::string(tr)};
      (void)enqueue(std::move(q));
    }
    return true;
  }

 private:
  std::vector<queued_outbound> items_;
};

// Voyage-style structured local search query (`from:`, `has:link|code`, `"phrase"`, free terms).
struct search_query {
  std::string from_filter;
  std::string has_filter;
  std::optional<core::moment> before_ts;
  std::optional<core::moment> after_ts;
  std::vector<std::string> terms;
};

[[nodiscard]] inline std::string lower_ascii(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) {
    const unsigned char u = static_cast<unsigned char>(c);
    out.push_back((u >= 'A' && u <= 'Z') ? static_cast<char>(u - 'A' + 'a') : c);
  }
  return out;
}

[[nodiscard]] inline search_query parse_search_query(std::string_view raw) {
  search_query q;
  std::size_t pos = 0;
  while (pos < raw.size()) {
    while (pos < raw.size() && (raw[pos] == ' ' || raw[pos] == '\t'))
      ++pos;
    if (pos >= raw.size())
      break;
    if (raw[pos] == '"') {
      ++pos;
      const std::size_t end = raw.find('"', pos);
      const std::string_view phrase =
          end == std::string_view::npos ? raw.substr(pos) : raw.substr(pos, end - pos);
      if (!phrase.empty())
        q.terms.push_back(lower_ascii(phrase));
      pos = end == std::string_view::npos ? raw.size() : end + 1;
      continue;
    }
    const std::size_t end = raw.find_first_of(" \t", pos);
    const std::string_view tok =
        end == std::string_view::npos ? raw.substr(pos) : raw.substr(pos, end - pos);
    pos = end == std::string_view::npos ? raw.size() : end;
    if (tok.starts_with("from:"))
      q.from_filter = lower_ascii(tok.substr(5));
    else if (tok.starts_with("has:"))
      q.has_filter = lower_ascii(tok.substr(4));
    else
      q.terms.push_back(lower_ascii(tok));
  }
  return q;
}

[[nodiscard]] inline std::vector<const core::timeline_event *> search_timeline(
    std::span<const core::timeline_event> events, const search_query &q) {
  std::vector<const core::timeline_event *> hits;
  for (const auto &ev : events) {
    if (ev.kind == core::message_kind::redacted)
      continue;
    if (!q.from_filter.empty()) {
      const std::string sender_l = lower_ascii(ev.sender.value);
      const std::string name_l = lower_ascii(ev.sender_display_name);
      if (sender_l.find(q.from_filter) == std::string::npos &&
          name_l.find(q.from_filter) == std::string::npos)
        continue;
    }
    if (!q.has_filter.empty()) {
      if (q.has_filter == "link" && ev.body.find("http://") == std::string::npos &&
          ev.body.find("https://") == std::string::npos && ev.previews.empty())
        continue;
      if (q.has_filter == "code" && ev.body.find("```") == std::string::npos &&
          ev.body.find('`') == std::string::npos)
        continue;
      if (q.has_filter == "media" && ev.kind != core::message_kind::media)
        continue;
    }
    if (q.before_ts && ev.origin_server_ts >= *q.before_ts)
      continue;
    if (q.after_ts && ev.origin_server_ts <= *q.after_ts)
      continue;

    const std::string body_l = lower_ascii(ev.body);
    bool all_match = true;
    for (const auto &term : q.terms) {
      if (body_l.find(term) == std::string::npos) {
        all_match = false;
        break;
      }
    }
    if (all_match)
      hits.push_back(&ev);
  }
  return hits;
}

// Native room exporter (JSON / Plain Text / HTML — inspired by progressive-android & Voyage).
[[nodiscard]] inline std::string export_room_json(const core::room_summary &room,
                                                  std::span<const core::timeline_event> events) {
  core::json::object root;
  root.insert_or_assign("room_id", core::json::value(room.id.value));
  root.insert_or_assign("name", core::json::value(room.name));
  root.insert_or_assign("protocol", core::json::value(core::protocol_name(room.protocol)));
  core::json::array arr;
  for (const auto &ev : events) {
    core::json::object obj;
    obj.insert_or_assign("event_id", core::json::value(ev.id.value));
    obj.insert_or_assign("sender", core::json::value(ev.sender.value));
    obj.insert_or_assign("ts", core::json::value(ev.origin_server_ts));
    obj.insert_or_assign("body", core::json::value(ev.kind == core::message_kind::redacted
                                                       ? "Message redacted"
                                                       : theme::sanitize_bidi_overrides(ev.body)));
    arr.emplace_back(std::move(obj));
  }
  root.insert_or_assign("events", core::json::value(std::move(arr)));
  return core::json::dump_canonical(core::json::value(std::move(root)));
}

// Milestone 101: Complete room backup JSON (metadata, members, pins, and sanitized timeline).
[[nodiscard]] inline std::string export_room_backup_json(
    const core::room_summary &room, std::span<const core::timeline_event> events) {
  core::json::object root;
  root.insert_or_assign("schema", core::json::value(static_cast<std::int64_t>(1)));
  root.insert_or_assign("room_id", core::json::value(room.id.value));
  root.insert_or_assign("name", core::json::value(theme::sanitize_bidi_overrides(room.name)));
  root.insert_or_assign("canonical_alias", core::json::value(room.canonical_alias));
  root.insert_or_assign("protocol", core::json::value(core::protocol_name(room.protocol)));
  root.insert_or_assign("encrypted",
                        core::json::value(room.encryption != core::encryption_state::none));
  root.insert_or_assign("join_rule", core::json::value(room.join_rule));
  root.insert_or_assign("history_visibility", core::json::value(room.history_visibility));
  root.insert_or_assign("guest_access", core::json::value(room.guest_access));
  core::json::object members_obj;
  for (const auto &[uid, dname] : room.members)
    members_obj.insert_or_assign(uid, core::json::value(theme::sanitize_bidi_overrides(dname)));
  root.insert_or_assign("member_count",
                        core::json::value(static_cast<std::int64_t>(room.members.size())));
  root.insert_or_assign("members", core::json::value(std::move(members_obj)));
  core::json::array pins_arr;
  for (const auto &pid : room.pinned_events)
    pins_arr.emplace_back(pid.value);
  root.insert_or_assign("pinned_events", core::json::value(std::move(pins_arr)));
  core::json::array ev_arr;
  for (const auto &ev : events) {
    core::json::object obj;
    obj.insert_or_assign("event_id", core::json::value(ev.id.value));
    obj.insert_or_assign("sender", core::json::value(ev.sender.value));
    obj.insert_or_assign("sender_name",
                         core::json::value(theme::sanitize_bidi_overrides(ev.sender_display_name)));
    obj.insert_or_assign("ts", core::json::value(ev.origin_server_ts));
    obj.insert_or_assign("encrypted", core::json::value(ev.encrypted));
    obj.insert_or_assign("body", core::json::value(ev.kind == core::message_kind::redacted
                                                       ? "Message redacted"
                                                       : theme::sanitize_bidi_overrides(ev.body)));
    ev_arr.emplace_back(std::move(obj));
  }
  root.insert_or_assign("timeline_count",
                        core::json::value(static_cast<std::int64_t>(ev_arr.size())));
  root.insert_or_assign("events", core::json::value(std::move(ev_arr)));
  return core::json::dump_canonical(core::json::value(std::move(root)));
}

// Milestone 103: Restore a room and deduplicated timeline events from M101 room backup JSON.
struct room_restore_result {
  bool ok = false;
  std::string room_id;
  std::string room_name;
  std::size_t events_restored = 0;
  std::size_t events_skipped = 0;
  std::string error;
};

[[nodiscard]] inline room_restore_result import_room_backup_json(core::chat_store &store,
                                                                 std::string_view raw_json) {
  room_restore_result out;
  const auto doc = core::json::parse(raw_json);
  if (!doc || !doc->is_object()) {
    out.error = "Invalid room backup JSON";
    return out;
  }
  const std::string_view rid_sv = doc->string_at("room_id", "");
  if (rid_sv.empty()) {
    out.error = "Backup JSON missing room_id";
    return out;
  }
  out.room_id = std::string(rid_sv);
  const std::string_view name_sv = doc->string_at("name", rid_sv);
  out.room_name = std::string(name_sv);

  auto parse_proto = [](std::string_view p) {
    if (p == "IRC" || p == "irc" || p == "IRCv3")
      return core::protocol_kind::irc;
    if (p == "XMPP" || p == "xmpp")
      return core::protocol_kind::xmpp;
    if (p == "Agent" || p == "agent")
      return core::protocol_kind::agent;
    return core::protocol_kind::matrix;
  };

  core::room_summary *rs = store.find_room(out.room_id);
  if (!rs) {
    core::room_summary fresh;
    fresh.id = core::room_id{out.room_id};
    fresh.name = out.room_name;
    fresh.canonical_alias = std::string(doc->string_at("canonical_alias", ""));
    fresh.protocol = parse_proto(doc->string_at("protocol", "Matrix"));
    fresh.encryption = doc->bool_at("encrypted", false) ? core::encryption_state::verified
                                                        : core::encryption_state::none;
    fresh.join_rule = std::string(doc->string_at("join_rule", "invite"));
    fresh.history_visibility = std::string(doc->string_at("history_visibility", "shared"));
    fresh.guest_access = std::string(doc->string_at("guest_access", "forbidden"));
    store.rooms.push_back(std::move(fresh));
    rs = store.find_room(out.room_id);
  }
  if (rs) {
    if (const auto *mems = doc->find("members"); mems && mems->is_object()) {
      for (const auto &[uid, dname] : *mems->as_object()) {
        if (dname.is_string() && !uid.empty())
          rs->members.insert_or_assign(uid, std::string(dname.as_string()));
      }
      rs->member_count = static_cast<std::uint32_t>(rs->members.size());
    }
    if (const auto *pins = doc->find("pinned_events"); pins && pins->is_array()) {
      for (const auto &p : *pins->as_array()) {
        if (!p.is_string() || p.as_string().empty())
          continue;
        const core::event_id eid{std::string(p.as_string())};
        if (std::ranges::find(rs->pinned_events, eid) == rs->pinned_events.end())
          rs->pinned_events.push_back(eid);
      }
    }
  }

  std::set<std::string, std::less<>> seen_ids;
  if (const auto *existing_tl = store.timeline_of(out.room_id)) {
    for (const auto &ev : *existing_tl)
      if (!ev.id.empty())
        seen_ids.insert(ev.id.value);
  }

  if (const auto *evs = doc->find("events"); evs && evs->is_array()) {
    for (const auto &e : *evs->as_array()) {
      if (!e.is_object())
        continue;
      const std::string eid = std::string(e.string_at("event_id", ""));
      if (!eid.empty() && seen_ids.contains(eid)) {
        ++out.events_skipped;
        continue;
      }
      core::timeline_event ev;
      ev.id = core::event_id{eid};
      ev.room = core::room_id{out.room_id};
      ev.sender = core::user_id{std::string(e.string_at("sender", ""))};
      const std::string_view sname = e.string_at("sender_name", "");
      ev.sender_display_name = sname.empty() ? ev.sender.value : std::string(sname);
      ev.origin_server_ts = e.int_at("ts", 0);
      ev.encrypted = e.bool_at("encrypted", false);
      ev.body = std::string(e.string_at("body", ""));
      if (!eid.empty())
        seen_ids.insert(eid);
      store.append_event(std::move(ev));
      ++out.events_restored;
    }
  }
  out.ok = true;
  return out;
}

[[nodiscard]] inline std::string export_room_text(const core::room_summary &room,
                                                  std::span<const core::timeline_event> events) {
  std::string out = "# " + theme::sanitize_bidi_overrides(room.name) + " (" + room.id.value + ")\n";
  for (const auto &ev : events) {
    out += "[" + std::to_string(ev.origin_server_ts) + "] " +
           theme::sanitize_bidi_overrides(ev.sender_display_name) + ": " +
           (ev.kind == core::message_kind::redacted ? "Message redacted"
                                                    : theme::sanitize_bidi_overrides(ev.body)) +
           "\n";
  }
  return out;
}

[[nodiscard]] inline std::string export_agent_transcript_markdown(
    const core::room_summary &room, std::span<const core::timeline_event> events,
    std::string_view usage_summary = {}) {
  std::string out = "# Agent Transcript: " + theme::sanitize_bidi_overrides(room.name) + " (" +
                    room.id.value + ")\n\n";
  if (!usage_summary.empty())
    out += "> " + std::string(usage_summary) + "\n\n";
  for (const auto &ev : events) {
    out += "### " + theme::sanitize_bidi_overrides(ev.sender_display_name);
    if (ev.agent_meta && !ev.agent_meta->model_id.empty())
      out += " (`" + ev.agent_meta->model_id + "`)";
    out += "\n\n";
    if (ev.agent_meta && !ev.agent_meta->thinking_text.empty()) {
      out += "<details><summary>Thinking (" + std::to_string(ev.agent_meta->thinking_ms) +
             " ms)</summary>\n\n" + theme::sanitize_bidi_overrides(ev.agent_meta->thinking_text) +
             "\n\n</details>\n\n";
    }
    if (ev.agent_meta && !ev.agent_meta->tool_calls.empty()) {
      out += "**Tool Calls:**\n";
      for (const auto &tc : ev.agent_meta->tool_calls) {
        out += "- `" + tc.tool_name + "` (" + (tc.succeeded ? "OK" : "ERR") + "): " +
               theme::sanitize_bidi_overrides(tc.result_summary) + "\n";
      }
      out += "\n";
    }
    out += (ev.kind == core::message_kind::redacted ? "_Message redacted_"
                                                    : theme::sanitize_bidi_overrides(ev.body)) +
           "\n\n";
  }
  return out;
}

// ---------------------------------------------------------------------------
// Milestone 12: Encrypted PCV1 Workspace State Snapshot & Atomic Disk Store
// ---------------------------------------------------------------------------

struct workspace_snapshot {
  std::string matrix_homeserver;
  std::string matrix_user;
  std::string matrix_device_id;
  std::string matrix_access_token;
  std::string matrix_refresh_token;
  std::string matrix_oidc_client_id;
  std::string matrix_oidc_token_endpoint;
  std::string matrix_since_token;
  std::string wm_layout_json;
  std::string active_harness = "antigravity";
  std::string proxy_mode = "direct";
  std::string proxy_host;
  std::uint16_t proxy_port = 0;
  int radio_volume_pct = 75;
  bool radio_muted = false;
  std::vector<std::string> radio_favorites;
  std::map<std::string, std::string, std::less<>> megolm_inbound_keys;
  std::vector<std::string> browser_bookmarks;
  std::string browser_last_url;
  std::string device_trust_json;
  std::string scheduler_json;
  std::string accounts_json;
  std::string swarm_json;
  std::string agent_workspace_root;
  std::string hermes_memory_json;
  std::string agent_log_jsonl;
  std::string matrix_key_backup_version;
  // Milestone 41 (Vault v4): Push Rules, account filter, active room, and session auto-save.
  std::string push_rules_json;
  std::string active_account_filter;
  std::string active_room_id;
  bool session_autosave = false;
  std::string session_vault_path;
  // Milestone 43 & 44 (Vault v4 extensions): persistent offline outbox & browser multi-tab history.
  std::string outbox_json;
  std::string browser_tabs_json;
  // Milestone 47 (Vault v4 extensions): Matrix ignored users & Voyage custom room folders/tags.
  std::string ignored_users_json;
  std::string folders_json;
  // Milestone 54 (Vault v4 extensions): AI provider config, named presets, and token usage ledger.
  std::string ai_provider_json;
  std::string ai_presets_json;
  std::string usage_ledger_json;
  std::string custom_system_prompt;
  std::string prompt_templates_json;
  std::string workflows_json;
  std::string wm_presets_json;
  std::string cordis_hooks_json;
  std::string snippets_json;
  std::string agent_mode = "build";
  std::string custom_emojis_json;
  bool strip_media_exif = true;
  std::string read_receipt_mode = "private";
  std::string model_routing_json;
  std::string agent_tasks_json;
  std::string compaction_policy_json;
  std::string relay_rules_json;
  std::string playbooks_json;
  std::string room_templates_json;
  std::string megolm_rotation_json;
  std::string agent_profiles_json;
  std::string mls_groups_json;
};

[[nodiscard]] inline std::string serialize_workspace_snapshot(const workspace_snapshot &s) {
  core::json::object root;
  root.insert_or_assign("schema", core::json::value(4));
  root.insert_or_assign("matrix_homeserver", core::json::value(s.matrix_homeserver));
  root.insert_or_assign("matrix_user", core::json::value(s.matrix_user));
  root.insert_or_assign("matrix_device_id", core::json::value(s.matrix_device_id));
  root.insert_or_assign("matrix_access_token", core::json::value(s.matrix_access_token));
  root.insert_or_assign("matrix_refresh_token", core::json::value(s.matrix_refresh_token));
  root.insert_or_assign("matrix_oidc_client_id", core::json::value(s.matrix_oidc_client_id));
  root.insert_or_assign("matrix_oidc_token_endpoint", core::json::value(s.matrix_oidc_token_endpoint));
  root.insert_or_assign("matrix_since_token", core::json::value(s.matrix_since_token));
  root.insert_or_assign("wm_layout_json", core::json::value(s.wm_layout_json));
  root.insert_or_assign("active_harness", core::json::value(s.active_harness));
  root.insert_or_assign("proxy_mode", core::json::value(s.proxy_mode));
  root.insert_or_assign("proxy_host", core::json::value(s.proxy_host));
  root.insert_or_assign("proxy_port", core::json::value(static_cast<std::int64_t>(s.proxy_port)));
  root.insert_or_assign("radio_volume_pct", core::json::value(s.radio_volume_pct));
  root.insert_or_assign("radio_muted", core::json::value(s.radio_muted));

  core::json::array favs;
  for (const auto &f : s.radio_favorites)
    favs.emplace_back(f);
  root.insert_or_assign("radio_favorites", core::json::value(std::move(favs)));

  core::json::object mkeys;
  for (const auto &[k, v] : s.megolm_inbound_keys)
    mkeys.insert_or_assign(k, core::json::value(v));
  root.insert_or_assign("megolm_inbound_keys", core::json::value(std::move(mkeys)));

  core::json::array bms;
  for (const auto &u : s.browser_bookmarks)
    bms.emplace_back(u);
  root.insert_or_assign("browser_bookmarks", core::json::value(std::move(bms)));
  root.insert_or_assign("browser_last_url", core::json::value(s.browser_last_url));
  root.insert_or_assign("device_trust_json", core::json::value(s.device_trust_json));
  root.insert_or_assign("scheduler_json", core::json::value(s.scheduler_json));
  root.insert_or_assign("accounts_json", core::json::value(s.accounts_json));
  root.insert_or_assign("swarm_json", core::json::value(s.swarm_json));
  root.insert_or_assign("agent_workspace_root", core::json::value(s.agent_workspace_root));
  root.insert_or_assign("hermes_memory_json", core::json::value(s.hermes_memory_json));
  root.insert_or_assign("agent_log_jsonl", core::json::value(s.agent_log_jsonl));
  root.insert_or_assign("matrix_key_backup_version",
                        core::json::value(s.matrix_key_backup_version));
  root.insert_or_assign("push_rules_json", core::json::value(s.push_rules_json));
  root.insert_or_assign("active_account_filter", core::json::value(s.active_account_filter));
  root.insert_or_assign("active_room_id", core::json::value(s.active_room_id));
  root.insert_or_assign("session_autosave", core::json::value(s.session_autosave));
  root.insert_or_assign("session_vault_path", core::json::value(s.session_vault_path));
  root.insert_or_assign("outbox_json", core::json::value(s.outbox_json));
  root.insert_or_assign("browser_tabs_json", core::json::value(s.browser_tabs_json));
  root.insert_or_assign("ignored_users_json", core::json::value(s.ignored_users_json));
  root.insert_or_assign("folders_json", core::json::value(s.folders_json));
  root.insert_or_assign("ai_provider_json", core::json::value(s.ai_provider_json));
  root.insert_or_assign("ai_presets_json", core::json::value(s.ai_presets_json));
  root.insert_or_assign("usage_ledger_json", core::json::value(s.usage_ledger_json));
  root.insert_or_assign("custom_system_prompt", core::json::value(s.custom_system_prompt));
  root.insert_or_assign("prompt_templates_json", core::json::value(s.prompt_templates_json));
  root.insert_or_assign("workflows_json", core::json::value(s.workflows_json));
  root.insert_or_assign("wm_presets_json", core::json::value(s.wm_presets_json));
  root.insert_or_assign("cordis_hooks_json", core::json::value(s.cordis_hooks_json));
  root.insert_or_assign("snippets_json", core::json::value(s.snippets_json));
  root.insert_or_assign("agent_mode", core::json::value(s.agent_mode));
  root.insert_or_assign("custom_emojis_json", core::json::value(s.custom_emojis_json));
  root.insert_or_assign("strip_media_exif", core::json::value(s.strip_media_exif));
  root.insert_or_assign("read_receipt_mode", core::json::value(s.read_receipt_mode));
  root.insert_or_assign("model_routing_json", core::json::value(s.model_routing_json));
  root.insert_or_assign("agent_tasks_json", core::json::value(s.agent_tasks_json));
  root.insert_or_assign("compaction_policy_json", core::json::value(s.compaction_policy_json));
  root.insert_or_assign("relay_rules_json", core::json::value(s.relay_rules_json));
  root.insert_or_assign("playbooks_json", core::json::value(s.playbooks_json));
  root.insert_or_assign("room_templates_json", core::json::value(s.room_templates_json));
  root.insert_or_assign("megolm_rotation_json", core::json::value(s.megolm_rotation_json));
  root.insert_or_assign("agent_profiles_json", core::json::value(s.agent_profiles_json));
  root.insert_or_assign("mls_groups_json", core::json::value(s.mls_groups_json));

  return core::json::dump_canonical(core::json::value(std::move(root)));
}

[[nodiscard]] inline std::optional<workspace_snapshot> parse_workspace_snapshot(
    std::string_view raw) {
  auto doc = core::json::parse(raw);
  if (!doc || !doc->is_object())
    return std::nullopt;
  workspace_snapshot s;
  s.matrix_homeserver = std::string(doc->string_at("matrix_homeserver", ""));
  s.matrix_user = std::string(doc->string_at("matrix_user", ""));
  s.matrix_device_id = std::string(doc->string_at("matrix_device_id", ""));
  s.matrix_access_token = std::string(doc->string_at("matrix_access_token", ""));
  s.matrix_refresh_token = std::string(doc->string_at("matrix_refresh_token", ""));
  s.matrix_oidc_client_id = std::string(doc->string_at("matrix_oidc_client_id", ""));
  s.matrix_oidc_token_endpoint = std::string(doc->string_at("matrix_oidc_token_endpoint", ""));
  s.matrix_since_token = std::string(doc->string_at("matrix_since_token", ""));
  s.wm_layout_json = std::string(doc->string_at("wm_layout_json", ""));
  s.active_harness = std::string(doc->string_at("active_harness", "antigravity"));
  s.proxy_mode = std::string(doc->string_at("proxy_mode", "direct"));
  s.proxy_host = std::string(doc->string_at("proxy_host", ""));
  s.proxy_port =
      static_cast<std::uint16_t>(std::clamp<std::int64_t>(doc->int_at("proxy_port", 0), 0, 65535));
  s.radio_volume_pct =
      static_cast<int>(std::clamp<std::int64_t>(doc->int_at("radio_volume_pct", 75), 0, 100));
  s.radio_muted = doc->bool_at("radio_muted", false);
  if (const auto *favs = doc->find("radio_favorites"); favs && favs->is_array()) {
    for (const auto &f : *favs->as_array())
      if (f.is_string())
        s.radio_favorites.emplace_back(f.as_string());
  }
  if (const auto *mk = doc->find("megolm_inbound_keys"); mk && mk->is_object()) {
    for (const auto &[k, v] : *mk->as_object())
      if (v.is_string())
        s.megolm_inbound_keys.insert_or_assign(k, std::string(v.as_string()));
  }
  if (const auto *bms = doc->find("browser_bookmarks"); bms && bms->is_array()) {
    for (const auto &b : *bms->as_array())
      if (b.is_string())
        s.browser_bookmarks.emplace_back(b.as_string());
  }
  s.browser_last_url = std::string(doc->string_at("browser_last_url", ""));
  s.device_trust_json = std::string(doc->string_at("device_trust_json", ""));
  s.scheduler_json = std::string(doc->string_at("scheduler_json", ""));
  s.accounts_json = std::string(doc->string_at("accounts_json", ""));
  s.swarm_json = std::string(doc->string_at("swarm_json", ""));
  s.agent_workspace_root = std::string(doc->string_at("agent_workspace_root", ""));
  s.hermes_memory_json = std::string(doc->string_at("hermes_memory_json", ""));
  s.agent_log_jsonl = std::string(doc->string_at("agent_log_jsonl", ""));
  s.matrix_key_backup_version = std::string(doc->string_at("matrix_key_backup_version", ""));
  s.push_rules_json = std::string(doc->string_at("push_rules_json", ""));
  s.active_account_filter = std::string(doc->string_at("active_account_filter", ""));
  s.active_room_id = std::string(doc->string_at("active_room_id", ""));
  s.session_autosave = doc->bool_at("session_autosave", false);
  s.session_vault_path = std::string(doc->string_at("session_vault_path", ""));
  s.outbox_json = std::string(doc->string_at("outbox_json", ""));
  s.browser_tabs_json = std::string(doc->string_at("browser_tabs_json", ""));
  s.ignored_users_json = std::string(doc->string_at("ignored_users_json", ""));
  s.folders_json = std::string(doc->string_at("folders_json", ""));
  s.ai_provider_json = std::string(doc->string_at("ai_provider_json", ""));
  s.ai_presets_json = std::string(doc->string_at("ai_presets_json", ""));
  s.usage_ledger_json = std::string(doc->string_at("usage_ledger_json", ""));
  s.custom_system_prompt = std::string(doc->string_at("custom_system_prompt", ""));
  s.prompt_templates_json = std::string(doc->string_at("prompt_templates_json", ""));
  s.workflows_json = std::string(doc->string_at("workflows_json", ""));
  s.wm_presets_json = std::string(doc->string_at("wm_presets_json", ""));
  s.cordis_hooks_json = std::string(doc->string_at("cordis_hooks_json", ""));
  s.snippets_json = std::string(doc->string_at("snippets_json", ""));
  s.agent_mode = std::string(doc->string_at("agent_mode", "build"));
  s.custom_emojis_json = std::string(doc->string_at("custom_emojis_json", ""));
  s.strip_media_exif = doc->bool_at("strip_media_exif", true);
  s.read_receipt_mode = std::string(doc->string_at("read_receipt_mode", "private"));
  s.model_routing_json = std::string(doc->string_at("model_routing_json", ""));
  s.agent_tasks_json = std::string(doc->string_at("agent_tasks_json", ""));
  s.compaction_policy_json = std::string(doc->string_at("compaction_policy_json", ""));
  s.relay_rules_json = std::string(doc->string_at("relay_rules_json", ""));
  s.playbooks_json = std::string(doc->string_at("playbooks_json", ""));
  s.room_templates_json = std::string(doc->string_at("room_templates_json", ""));
  s.megolm_rotation_json = std::string(doc->string_at("megolm_rotation_json", ""));
  s.agent_profiles_json = std::string(doc->string_at("agent_profiles_json", ""));
  s.mls_groups_json = std::string(doc->string_at("mls_groups_json", ""));
  return s;
}

// Atomically seal and persist encrypted PCV1 vault file (temp file + rename).
[[nodiscard]] inline bool save_encrypted_vault_file(const std::filesystem::path &path,
                                                    const workspace_snapshot &snap,
                                                    std::string_view passphrase) {
  const std::string plain = serialize_workspace_snapshot(snap);
  std::array<std::uint8_t, 16> salt{};
  crypto::random_bytes(salt);
  const std::span<const std::uint8_t> bytes(
      reinterpret_cast<const std::uint8_t *>(plain.data()), plain.size());
  const auto sealed = seal_vault(bytes, passphrase, salt);

  std::error_code ec;
  if (path.has_parent_path())
    std::filesystem::create_directories(path.parent_path(), ec);
  std::filesystem::path tmp = path;
  tmp += ".tmp";
  {
    std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
    if (!ofs)
      return false;
    ofs.write(reinterpret_cast<const char *>(sealed.data()),
              static_cast<std::streamsize>(sealed.size()));
    ofs.flush();
    if (!ofs.good())
      return false;
  }
  std::filesystem::rename(tmp, path, ec);
  if (ec) {
    // Fallback for platforms where rename over existing file fails.
    std::filesystem::remove(path, ec);
    ec.clear();
    std::filesystem::rename(tmp, path, ec);
  }
  return !ec;
}

[[nodiscard]] inline std::optional<workspace_snapshot> load_encrypted_vault_file(
    const std::filesystem::path &path, std::string_view passphrase) {
  std::ifstream ifs(path, std::ios::binary);
  if (!ifs)
    return std::nullopt;
  crypto::byte_vec sealed((std::istreambuf_iterator<char>(ifs)),
                          std::istreambuf_iterator<char>());
  if (sealed.empty())
    return std::nullopt;
  const auto plain = open_vault(sealed, passphrase);
  if (!plain)
    return std::nullopt;
  return parse_workspace_snapshot(
      std::string_view(reinterpret_cast<const char *>(plain->data()), plain->size()));
}

// ---------------------------------------------------------------------------
// Milestone 19: Cross-Signing Device Trust Registry (TOFU + Key-Change MITM
// Detection) & PCV1 Encrypted Timeline Message History Store
// ---------------------------------------------------------------------------

enum class device_trust_state : std::uint8_t {
  unverified = 0,
  tofu_trusted = 1,
  verified = 2,
  blacklisted = 3,
};

[[nodiscard]] constexpr std::string_view device_trust_name(device_trust_state st) noexcept {
  switch (st) {
    case device_trust_state::unverified: return "unverified";
    case device_trust_state::tofu_trusted: return "tofu";
    case device_trust_state::verified: return "verified";
    case device_trust_state::blacklisted: return "blacklisted";
  }
  return "unverified";
}

enum class observe_device_result : std::uint8_t {
  added_tofu = 0,
  unchanged = 1,
  key_mismatch_blocked = 2,
};

struct tracked_device {
  std::string user_id;
  std::string device_id;
  std::string ed25519_key;
  std::string curve25519_key;
  device_trust_state trust = device_trust_state::tofu_trusted;
  bool cross_signed = false;
  core::moment first_seen_ts = 0;
  core::moment verified_ts = 0;
};

class device_trust_store {
 public:
  [[nodiscard]] observe_device_result observe_device(std::string_view user_id,
                                                     std::string_view device_id,
                                                     std::string_view ed25519_key,
                                                     std::string_view curve25519_key,
                                                     core::moment now_ms = 0) {
    const std::string key = make_key(user_id, device_id);
    if (auto it = devices_.find(key); it != devices_.end()) {
      if (it->second.ed25519_key != ed25519_key ||
          (!curve25519_key.empty() && !it->second.curve25519_key.empty() &&
           it->second.curve25519_key != curve25519_key)) {
        // Key changed for an already-seen device ID: immediately block as MITM risk.
        it->second.trust = device_trust_state::blacklisted;
        it->second.cross_signed = false;
        return observe_device_result::key_mismatch_blocked;
      }
      return observe_device_result::unchanged;
    }
    tracked_device dev;
    dev.user_id = std::string(user_id);
    dev.device_id = std::string(device_id);
    dev.ed25519_key = std::string(ed25519_key);
    dev.curve25519_key = std::string(curve25519_key);
    dev.trust = device_trust_state::tofu_trusted;
    dev.first_seen_ts = now_ms;
    devices_.insert_or_assign(key, std::move(dev));
    return observe_device_result::added_tofu;
  }

  bool mark_verified(std::string_view user_id, std::string_view device_id, bool cross_signed = true,
                     core::moment now_ms = 0) {
    auto it = devices_.find(make_key(user_id, device_id));
    if (it == devices_.end())
      return false;
    it->second.trust = device_trust_state::verified;
    it->second.cross_signed = cross_signed;
    it->second.verified_ts = now_ms;
    return true;
  }

  bool mark_blacklisted(std::string_view user_id, std::string_view device_id) {
    auto it = devices_.find(make_key(user_id, device_id));
    if (it == devices_.end())
      return false;
    it->second.trust = device_trust_state::blacklisted;
    it->second.cross_signed = false;
    return true;
  }

  [[nodiscard]] bool should_encrypt_for(std::string_view user_id, std::string_view device_id,
                                        bool strict_verified_only = false) const noexcept {
    auto it = devices_.find(make_key(user_id, device_id));
    if (it == devices_.end())
      return !strict_verified_only;
    if (it->second.trust == device_trust_state::blacklisted)
      return false;
    if (strict_verified_only)
      return it->second.trust == device_trust_state::verified;
    return true;
  }

  [[nodiscard]] const tracked_device *find(std::string_view user_id,
                                           std::string_view device_id) const noexcept {
    auto it = devices_.find(make_key(user_id, device_id));
    return it == devices_.end() ? nullptr : &it->second;
  }

  [[nodiscard]] std::size_t size() const noexcept { return devices_.size(); }
  [[nodiscard]] const std::map<std::string, tracked_device, std::less<>> &all() const noexcept {
    return devices_;
  }

  [[nodiscard]] std::string to_json() const {
    core::json::array arr;
    for (const auto &[_, d] : devices_) {
      core::json::object obj;
      obj.insert_or_assign("user_id", core::json::value(d.user_id));
      obj.insert_or_assign("device_id", core::json::value(d.device_id));
      obj.insert_or_assign("ed25519_key", core::json::value(d.ed25519_key));
      obj.insert_or_assign("curve25519_key", core::json::value(d.curve25519_key));
      obj.insert_or_assign("trust", core::json::value(static_cast<std::int64_t>(d.trust)));
      obj.insert_or_assign("cross_signed", core::json::value(d.cross_signed));
      obj.insert_or_assign("first_seen_ts", core::json::value(d.first_seen_ts));
      obj.insert_or_assign("verified_ts", core::json::value(d.verified_ts));
      arr.emplace_back(std::move(obj));
    }
    return core::json::dump_canonical(core::json::value(std::move(arr)));
  }

  bool load_json(std::string_view raw) {
    auto doc = core::json::parse(raw);
    if (!doc || !doc->is_array())
      return false;
    devices_.clear();
    for (const auto &item : *doc->as_array()) {
      if (!item.is_object())
        continue;
      tracked_device d;
      d.user_id = std::string(item.string_at("user_id", ""));
      d.device_id = std::string(item.string_at("device_id", ""));
      d.ed25519_key = std::string(item.string_at("ed25519_key", ""));
      d.curve25519_key = std::string(item.string_at("curve25519_key", ""));
      d.trust = static_cast<device_trust_state>(
          std::clamp<std::int64_t>(item.int_at("trust", 0), 0, 3));
      d.cross_signed = item.bool_at("cross_signed", false);
      d.first_seen_ts = item.int_at("first_seen_ts", 0);
      d.verified_ts = item.int_at("verified_ts", 0);
      if (!d.user_id.empty() && !d.device_id.empty())
        devices_.insert_or_assign(make_key(d.user_id, d.device_id), std::move(d));
    }
    return true;
  }

 private:
  static std::string make_key(std::string_view u, std::string_view d) {
    return std::string(u) + "|" + std::string(d);
  }
  std::map<std::string, tracked_device, std::less<>> devices_;
};

// Persist entire chat_store timelines into an authenticated PCV1 encrypted file on disk.
[[nodiscard]] inline bool save_encrypted_timeline_cache(const std::filesystem::path &path,
                                                        const core::chat_store &store,
                                                        std::string_view passphrase) {
  core::json::object root;
  root.insert_or_assign("schema", core::json::value(2));
  core::json::array rooms_arr;
  for (const auto &r : store.rooms) {
    core::json::object ro;
    ro.insert_or_assign("id", core::json::value(r.id.value));
    ro.insert_or_assign("name", core::json::value(r.name));
    ro.insert_or_assign("protocol", core::json::value(static_cast<std::int64_t>(r.protocol)));
    ro.insert_or_assign("encryption", core::json::value(static_cast<std::int64_t>(r.encryption)));
    rooms_arr.emplace_back(std::move(ro));
  }
  root.insert_or_assign("rooms", core::json::value(std::move(rooms_arr)));

  core::json::object tls;
  for (const auto &[rid, evs] : store.timelines) {
    core::json::array earr;
    for (const auto &ev : evs) {
      core::json::object eo;
      eo.insert_or_assign("id", core::json::value(ev.id.value));
      eo.insert_or_assign("sender", core::json::value(ev.sender.value));
      eo.insert_or_assign("sender_name", core::json::value(ev.sender_display_name));
      eo.insert_or_assign("kind", core::json::value(static_cast<std::int64_t>(ev.kind)));
      eo.insert_or_assign("body", core::json::value(ev.body));
      eo.insert_or_assign("ts", core::json::value(ev.origin_server_ts));
      eo.insert_or_assign("local_ts", core::json::value(ev.local_backdate_ts));
      eo.insert_or_assign("delivery", core::json::value(static_cast<std::int64_t>(ev.delivery)));
      eo.insert_or_assign("outgoing", core::json::value(ev.outgoing));
      eo.insert_or_assign("encrypted", core::json::value(ev.encrypted));
      if (ev.reply_to && !ev.reply_to->empty())
        eo.insert_or_assign("reply_to", core::json::value(ev.reply_to->value));
      if (ev.thread_root && !ev.thread_root->empty())
        eo.insert_or_assign("thread_root", core::json::value(ev.thread_root->value));
      earr.emplace_back(std::move(eo));
    }
    tls.insert_or_assign(rid, core::json::value(std::move(earr)));
  }
  root.insert_or_assign("timelines", core::json::value(std::move(tls)));

  core::json::object drafts_obj;
  for (const auto &[rid, txt] : store.drafts)
    if (!txt.empty())
      drafts_obj.insert_or_assign(rid, core::json::value(txt));
  root.insert_or_assign("drafts", core::json::value(std::move(drafts_obj)));

  const std::string plain = core::json::dump_canonical(core::json::value(std::move(root)));
  std::array<std::uint8_t, 16> salt{};
  crypto::random_bytes(salt);
  const std::span<const std::uint8_t> bytes(
      reinterpret_cast<const std::uint8_t *>(plain.data()), plain.size());
  const auto sealed = seal_vault(bytes, passphrase, salt);

  std::error_code ec;
  if (path.has_parent_path())
    std::filesystem::create_directories(path.parent_path(), ec);
  std::filesystem::path tmp = path;
  tmp += ".tmp";
  {
    std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
    if (!ofs)
      return false;
    ofs.write(reinterpret_cast<const char *>(sealed.data()),
              static_cast<std::streamsize>(sealed.size()));
    ofs.flush();
    if (!ofs.good())
      return false;
  }
  std::filesystem::rename(tmp, path, ec);
  if (ec) {
    std::filesystem::remove(path, ec);
    ec.clear();
    std::filesystem::rename(tmp, path, ec);
  }
  return !ec;
}

[[nodiscard]] inline std::size_t load_encrypted_timeline_cache(const std::filesystem::path &path,
                                                               core::chat_store &store,
                                                               std::string_view passphrase) {
  std::ifstream ifs(path, std::ios::binary);
  if (!ifs)
    return 0;
  crypto::byte_vec sealed((std::istreambuf_iterator<char>(ifs)),
                          std::istreambuf_iterator<char>());
  const auto plain = open_vault(sealed, passphrase);
  if (!plain)
    return 0;
  const std::string_view text(reinterpret_cast<const char *>(plain->data()), plain->size());
  auto doc = core::json::parse(text);
  if (!doc || !doc->is_object())
    return 0;

  if (const auto *rooms = doc->find("rooms"); rooms && rooms->is_array()) {
    for (const auto &r : *rooms->as_array()) {
      if (!r.is_object())
        continue;
      const std::string rid(r.string_at("id", ""));
      if (rid.empty() || store.find_room(rid))
        continue;
      core::room_summary rs;
      rs.id = core::room_id{rid};
      rs.name = std::string(r.string_at("name", rid));
      rs.protocol = static_cast<core::protocol_kind>(
          std::clamp<std::int64_t>(r.int_at("protocol", 0), 0, 3));
      rs.encryption = static_cast<core::encryption_state>(
          std::clamp<std::int64_t>(r.int_at("encryption", 0), 0, 3));
      store.rooms.push_back(std::move(rs));
    }
  }

  std::size_t restored = 0;
  if (const auto *tls = doc->find("timelines"); tls && tls->is_object()) {
    for (const auto &[rid, arr] : *tls->as_object()) {
      if (!arr.is_array())
        continue;
      for (const auto &eo : *arr.as_array()) {
        if (!eo.is_object())
          continue;
        core::timeline_event ev;
        ev.id = core::event_id{std::string(eo.string_at("id", ""))};
        ev.room = core::room_id{rid};
        ev.sender = core::user_id{std::string(eo.string_at("sender", ""))};
        ev.sender_display_name = std::string(eo.string_at("sender_name", ev.sender.value));
        ev.kind = static_cast<core::message_kind>(
            std::clamp<std::int64_t>(eo.int_at("kind", 0), 0, 10));
        ev.body = std::string(eo.string_at("body", ""));
        ev.origin_server_ts = eo.int_at("ts", 0);
        ev.local_backdate_ts = eo.int_at("local_ts", 0);
        ev.delivery = static_cast<core::delivery_state>(
            std::clamp<std::int64_t>(eo.int_at("delivery", 0), 0, 4));
        ev.outgoing = eo.bool_at("outgoing", false);
        ev.encrypted = eo.bool_at("encrypted", false);
        if (const std::string_view rp = eo.string_at("reply_to", ""); !rp.empty())
          ev.reply_to = core::event_id{std::string(rp)};
        if (const std::string_view tr = eo.string_at("thread_root", ""); !tr.empty())
          ev.thread_root = core::thread_id{std::string(tr)};
        store.append_event(std::move(ev));
        ++restored;
      }
    }
  }
  if (const auto *dr = doc->find("drafts"); dr && dr->is_object()) {
    for (const auto &[rid, val] : *dr->as_object()) {
      if (val.is_string() && !val.as_string().empty())
        store.set_draft(rid, std::string(val.as_string()));
    }
  }
  return restored;
}

}  // namespace pchat::store

// ---------------------------------------------------------------------------
// Milestone 116: Pure C++26 Binary Append-Only WAL Storage + Trigram FTS Index
// Frame format ("PWF1"):
//   [4B magic "PWF1"][8B big-endian seq][1B type][4B payload_len][4B IEEE CRC32]
//   [payload_len B canonical JSON payload][32B HMAC-SHA256 over header+payload]
// ---------------------------------------------------------------------------
export namespace pchat::store::wal {

inline constexpr std::uint8_t kRecordEvent = 1;
inline constexpr std::uint8_t kRecordRoomMeta = 2;
inline constexpr std::uint8_t kRecordTombstone = 3;
inline constexpr std::uint8_t kRecordCheckpoint = 4;
inline constexpr std::size_t kFrameHeaderBytes = 21u;
inline constexpr std::size_t kFrameMacBytes = 32u;
inline constexpr std::uint32_t kMaxWalPayloadBytes = 4u * 1024u * 1024u;

[[nodiscard]] inline std::uint32_t crc32_ieee(std::span<const std::uint8_t> data) noexcept {
  std::uint32_t crc = 0xFFFFFFFFu;
  for (std::uint8_t b : data) {
    crc ^= static_cast<std::uint32_t>(b);
    for (int bit = 0; bit < 8; ++bit) {
      const std::uint32_t mask = -(crc & 1u);
      crc = (crc >> 1) ^ (0xEDB88320u & mask);
    }
  }
  return ~crc;
}

struct wal_record {
  std::uint64_t seq = 0;
  std::uint8_t type = kRecordEvent;
  std::string room_id;
  std::string event_id;
  std::string sender;
  std::string body;
  core::moment ts = 0;
};

struct wal_stats {
  std::uint64_t total_frames = 0;
  std::uint64_t live_records = 0;
  std::uint64_t tombstones = 0;
  std::uint64_t bytes_on_disk = 0;
  std::uint64_t last_seq = 0;
  std::uint64_t corrupted_frames = 0;
  std::size_t trigram_terms = 0;
  bool open = false;
  bool verified_ok = true;
};

struct wal_recovery_report {
  bool recovered = false;
  bool verified_ok = false;
  std::uint64_t valid_frames = 0;
  std::uint64_t live_records = 0;
  std::uint64_t truncated_bytes = 0;
};

class trigram_fts_index {
 public:
  void clear() { postings_.clear(); }

  void index_text(std::size_t doc_idx, std::string_view text) {
    const std::string low = lower_ascii(text);
    if (low.size() < 3u)
      return;
    for (std::size_t i = 0; i + 3u <= low.size(); ++i) {
      std::string tri(low.substr(i, 3u));
      auto &vec = postings_[tri];
      if (vec.empty() || vec.back() != doc_idx)
        vec.push_back(doc_idx);
    }
  }

  [[nodiscard]] std::vector<std::size_t> search(std::string_view query,
                                                const std::vector<wal_record> &docs,
                                                std::size_t limit = 16) const {
    const std::string qlow = lower_ascii(query);
    if (qlow.empty() || docs.empty())
      return {};
    std::vector<std::size_t> candidates;
    if (qlow.size() < 3u) {
      candidates.reserve(docs.size());
      for (std::size_t i = 0; i < docs.size(); ++i)
        candidates.push_back(i);
    } else {
      bool first = true;
      for (std::size_t i = 0; i + 3u <= qlow.size(); ++i) {
        const auto it = postings_.find(qlow.substr(i, 3u));
        if (it == postings_.end())
          return {};
        if (first) {
          candidates = it->second;
          first = false;
        } else {
          std::vector<std::size_t> next;
          std::set_intersection(candidates.begin(), candidates.end(), it->second.begin(),
                                it->second.end(), std::back_inserter(next));
          candidates = std::move(next);
          if (candidates.empty())
            return {};
        }
      }
    }
    std::vector<std::size_t> hits;
    for (std::size_t idx : candidates) {
      if (idx >= docs.size())
        continue;
      const auto &r = docs[idx];
      if (lower_ascii(r.body).find(qlow) != std::string::npos ||
          lower_ascii(r.sender).find(qlow) != std::string::npos ||
          lower_ascii(r.room_id).find(qlow) != std::string::npos) {
        hits.push_back(idx);
        if (hits.size() >= limit)
          break;
      }
    }
    return hits;
  }

  [[nodiscard]] std::size_t term_count() const noexcept { return postings_.size(); }

 private:
  [[nodiscard]] static std::string lower_ascii(std::string_view s) {
    std::string out(s);
    for (char &c : out)
      c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
  }

  std::map<std::string, std::vector<std::size_t>, std::less<>> postings_;
};

class timeline_wal {
 public:
  bool open(const std::filesystem::path &path, std::string_view passphrase) {
    path_ = path;
    mac_key_ = derive_mac_key(passphrase);
    open_ = true;
    live_records_.clear();
    live_index_.clear();
    fts_.clear();
    total_frames_ = 0;
    tombstones_ = 0;
    last_seq_ = 0;
    corrupted_frames_ = 0;
    verified_ok_ = true;

    std::error_code ec;
    if (path_.has_parent_path())
      std::filesystem::create_directories(path_.parent_path(), ec);
    if (!std::filesystem::exists(path_, ec)) {
      std::ofstream ofs(path_, std::ios::binary | std::ios::app);
      if (!ofs) {
        open_ = false;
        return false;
      }
      return true;
    }
    return scan_file(true);
  }

  bool append_event(const core::timeline_event &ev) {
    if (!open_)
      return false;
    wal_record rec;
    rec.seq = ++last_seq_;
    rec.type = kRecordEvent;
    rec.room_id = ev.room.value;
    rec.event_id = ev.id.value.empty() ? ("$wal-" + std::to_string(rec.seq)) : ev.id.value;
    rec.sender = ev.sender.value.empty() ? ev.sender_display_name : ev.sender.value;
    rec.body = ev.body;
    rec.ts = ev.origin_server_ts;
    if (!write_frame(rec))
      return false;
    ++total_frames_;
    apply_record_in_memory(rec);
    return true;
  }

  bool append_tombstone(std::string_view room_id, std::string_view event_id) {
    if (!open_ || event_id.empty())
      return false;
    wal_record rec;
    rec.seq = ++last_seq_;
    rec.type = kRecordTombstone;
    rec.room_id = std::string(room_id);
    rec.event_id = std::string(event_id);
    if (!write_frame(rec))
      return false;
    ++total_frames_;
    ++tombstones_;
    apply_record_in_memory(rec);
    return true;
  }

  bool verify_integrity() {
    if (!open_)
      return false;
    return scan_file(false);
  }

  // Milestone 131: Crash-safe recovery of truncated/corrupted trailing PWF1 WAL frames.
  // Preserves all prefix frames passing magic + CRC32 + HMAC-SHA256 + JSON verification,
  // truncates incomplete/corrupted trailing bytes atomically, and reloads in-memory state.
  wal_recovery_report recover_truncated_tail() {
    wal_recovery_report rep;
    if (!open_)
      return rep;
    std::ifstream ifs(path_, std::ios::binary);
    if (!ifs)
      return rep;
    crypto::byte_vec bytes((std::istreambuf_iterator<char>(ifs)),
                           std::istreambuf_iterator<char>());
    ifs.close();

    std::size_t off = 0;
    std::size_t valid_off = 0;
    while (off < bytes.size()) {
      if (bytes.size() - off < kFrameHeaderBytes + kFrameMacBytes)
        break;
      if (bytes[off] != 'P' || bytes[off + 1] != 'W' || bytes[off + 2] != 'F' ||
          bytes[off + 3] != '1') {
        break;
      }
      std::uint32_t plen = 0;
      for (int i = 0; i < 4; ++i)
        plen = (plen << 8) | bytes[off + 13u + static_cast<std::size_t>(i)];
      std::uint32_t stored_crc = 0;
      for (int i = 0; i < 4; ++i)
        stored_crc = (stored_crc << 8) | bytes[off + 17u + static_cast<std::size_t>(i)];
      if (plen > kMaxWalPayloadBytes ||
          bytes.size() - off < kFrameHeaderBytes + plen + kFrameMacBytes) {
        break;
      }
      const std::span<const std::uint8_t> payload_span(bytes.data() + off + kFrameHeaderBytes,
                                                       plen);
      if (crc32_ieee(payload_span) != stored_crc)
        break;
      const std::span<const std::uint8_t> signed_span(bytes.data() + off,
                                                      kFrameHeaderBytes + plen);
      const std::span<const std::uint8_t> stored_mac(
          bytes.data() + off + kFrameHeaderBytes + plen, kFrameMacBytes);
      const auto expected_mac = crypto::hmac_sha256(mac_key_, signed_span);
      if (!crypto::constant_time_equal(expected_mac, stored_mac))
        break;
      const std::string_view pstr(reinterpret_cast<const char *>(payload_span.data()), plen);
      auto doc = core::json::parse(pstr);
      if (!doc || !doc->is_object())
        break;
      off += kFrameHeaderBytes + plen + kFrameMacBytes;
      valid_off = off;
    }

    rep.truncated_bytes = static_cast<std::uint64_t>(bytes.size() - valid_off);
    if (valid_off < bytes.size()) {
      std::filesystem::path tmp = path_;
      tmp += ".recover.tmp";
      {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        if (!ofs)
          return rep;
        if (valid_off > 0) {
          ofs.write(reinterpret_cast<const char *>(bytes.data()),
                    static_cast<std::streamsize>(valid_off));
        }
        ofs.flush();
        if (!ofs.good())
          return rep;
      }
      std::error_code ec;
      std::filesystem::rename(tmp, path_, ec);
      if (ec) {
        std::filesystem::remove(path_, ec);
        ec.clear();
        std::filesystem::rename(tmp, path_, ec);
      }
      if (ec)
        return rep;
    }

    live_records_.clear();
    live_index_.clear();
    fts_.clear();
    total_frames_ = 0;
    tombstones_ = 0;
    last_seq_ = 0;
    corrupted_frames_ = 0;
    const bool ok = scan_file(true);
    rep.recovered = ok;
    rep.verified_ok = ok;
    rep.valid_frames = total_frames_;
    rep.live_records = live_records_.size();
    return rep;
  }

  bool compact() {
    if (!open_)
      return false;
    std::filesystem::path tmp = path_;
    tmp += ".compact.tmp";
    {
      std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
      if (!ofs)
        return false;
      std::uint64_t new_seq = 0;
      for (auto &rec : live_records_) {
        rec.seq = ++new_seq;
        const auto frame = encode_frame(rec, mac_key_);
        ofs.write(reinterpret_cast<const char *>(frame.data()),
                  static_cast<std::streamsize>(frame.size()));
      }
      ofs.flush();
      if (!ofs.good())
        return false;
      last_seq_ = new_seq;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path_, ec);
    if (ec) {
      std::filesystem::remove(path_, ec);
      ec.clear();
      std::filesystem::rename(tmp, path_, ec);
    }
    if (ec)
      return false;
    total_frames_ = live_records_.size();
    tombstones_ = 0;
    corrupted_frames_ = 0;
    verified_ok_ = true;
    rebuild_fts();
    return true;
  }

  [[nodiscard]] std::vector<wal_record> search_fts(std::string_view query,
                                                   std::size_t limit = 16) const {
    const auto idxs = fts_.search(query, live_records_, limit);
    std::vector<wal_record> out;
    out.reserve(idxs.size());
    for (std::size_t i : idxs)
      out.push_back(live_records_[i]);
    return out;
  }

  std::size_t replay_into_store(core::chat_store &store) const {
    std::size_t added = 0;
    for (const auto &r : live_records_) {
      if (r.type != kRecordEvent || r.room_id.empty())
        continue;
      bool exists = false;
      if (const auto *tl = store.timeline_of(r.room_id)) {
        for (const auto &e : *tl) {
          if (!r.event_id.empty() && e.id.value == r.event_id) {
            exists = true;
            break;
          }
        }
      }
      if (exists)
        continue;
      core::timeline_event ev;
      ev.id = core::event_id{r.event_id};
      ev.room = core::room_id{r.room_id};
      ev.sender = core::user_id{r.sender};
      ev.sender_display_name = r.sender;
      ev.body = r.body;
      ev.origin_server_ts = r.ts;
      store.append_event(std::move(ev));
      ++added;
    }
    return added;
  }

  [[nodiscard]] const std::vector<wal_record> &live_records() const noexcept {
    return live_records_;
  }

  [[nodiscard]] wal_stats stats() const {
    wal_stats st;
    st.open = open_;
    st.total_frames = total_frames_;
    st.live_records = live_records_.size();
    st.tombstones = tombstones_;
    st.last_seq = last_seq_;
    st.corrupted_frames = corrupted_frames_;
    st.trigram_terms = fts_.term_count();
    st.verified_ok = verified_ok_;
    std::error_code ec;
    if (open_ && std::filesystem::exists(path_, ec))
      st.bytes_on_disk = std::filesystem::file_size(path_, ec);
    return st;
  }

  [[nodiscard]] std::string serialize_stats_json() const {
    const auto st = stats();
    core::json::object root;
    root.insert_or_assign("open", core::json::value(st.open));
    root.insert_or_assign("path", core::json::value(path_.string()));
    root.insert_or_assign("total_frames",
                          core::json::value(static_cast<std::int64_t>(st.total_frames)));
    root.insert_or_assign("live_records",
                          core::json::value(static_cast<std::int64_t>(st.live_records)));
    root.insert_or_assign("tombstones",
                          core::json::value(static_cast<std::int64_t>(st.tombstones)));
    root.insert_or_assign("bytes_on_disk",
                          core::json::value(static_cast<std::int64_t>(st.bytes_on_disk)));
    root.insert_or_assign("last_seq", core::json::value(static_cast<std::int64_t>(st.last_seq)));
    root.insert_or_assign("corrupted_frames",
                          core::json::value(static_cast<std::int64_t>(st.corrupted_frames)));
    root.insert_or_assign("trigram_terms",
                          core::json::value(static_cast<std::int64_t>(st.trigram_terms)));
    root.insert_or_assign("verified_ok", core::json::value(st.verified_ok));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

  [[nodiscard]] const std::filesystem::path &path() const noexcept { return path_; }

 private:
  [[nodiscard]] static std::array<std::uint8_t, 32> derive_mac_key(std::string_view pass) {
    static constexpr std::array<std::uint8_t, 12> kSalt = {'P', 'C', 'H', 'A', 'T', '_',
                                                           'W', 'A', 'L', '_', 'V', '1'};
    static constexpr std::array<std::uint8_t, 8> kInfo = {'W', 'A', 'L', '_', 'H', 'M', 'A', 'C'};
    const std::span<const std::uint8_t> p(reinterpret_cast<const std::uint8_t *>(pass.data()),
                                          pass.size());
    const auto mat = crypto::hkdf_sha256(kSalt, p, kInfo, 32);
    std::array<std::uint8_t, 32> key{};
    std::copy_n(mat.begin(), 32, key.begin());
    return key;
  }

  [[nodiscard]] static std::string serialize_record_payload(const wal_record &rec) {
    core::json::object o;
    o.insert_or_assign("r", core::json::value(rec.room_id));
    o.insert_or_assign("e", core::json::value(rec.event_id));
    o.insert_or_assign("s", core::json::value(rec.sender));
    o.insert_or_assign("b", core::json::value(rec.body));
    o.insert_or_assign("t", core::json::value(rec.ts));
    return core::json::dump_canonical(core::json::value(std::move(o)));
  }

  [[nodiscard]] static crypto::byte_vec encode_frame(
      const wal_record &rec, const std::array<std::uint8_t, 32> &mac_key) {
    const std::string payload = serialize_record_payload(rec);
    const std::uint32_t plen = static_cast<std::uint32_t>(payload.size());
    const std::span<const std::uint8_t> pbytes(
        reinterpret_cast<const std::uint8_t *>(payload.data()), plen);
    const std::uint32_t crc = crc32_ieee(pbytes);

    crypto::byte_vec frame;
    frame.reserve(kFrameHeaderBytes + plen + kFrameMacBytes);
    frame.insert(frame.end(), {'P', 'W', 'F', '1'});
    for (int i = 7; i >= 0; --i)
      frame.push_back(static_cast<std::uint8_t>((rec.seq >> (i * 8)) & 0xFFu));
    frame.push_back(rec.type);
    for (int i = 3; i >= 0; --i)
      frame.push_back(static_cast<std::uint8_t>((plen >> (i * 8)) & 0xFFu));
    for (int i = 3; i >= 0; --i)
      frame.push_back(static_cast<std::uint8_t>((crc >> (i * 8)) & 0xFFu));
    frame.insert(frame.end(), pbytes.begin(), pbytes.end());
    const auto mac = crypto::hmac_sha256(mac_key, frame);
    frame.insert(frame.end(), mac.begin(), mac.end());
    return frame;
  }

  bool write_frame(const wal_record &rec) {
    const auto frame = encode_frame(rec, mac_key_);
    std::ofstream ofs(path_, std::ios::binary | std::ios::app);
    if (!ofs)
      return false;
    ofs.write(reinterpret_cast<const char *>(frame.data()),
              static_cast<std::streamsize>(frame.size()));
    ofs.flush();
    return ofs.good();
  }

  void apply_record_in_memory(const wal_record &rec) {
    const std::string key = rec.room_id + "\x1F" + rec.event_id;
    if (rec.type == kRecordTombstone) {
      if (const auto it = live_index_.find(key); it != live_index_.end()) {
        live_records_.erase(live_records_.begin() + static_cast<std::ptrdiff_t>(it->second));
        rebuild_fts();
      }
      return;
    }
    if (const auto it = live_index_.find(key); it != live_index_.end()) {
      live_records_[it->second] = rec;
      rebuild_fts();
      return;
    }
    const std::size_t idx = live_records_.size();
    live_records_.push_back(rec);
    live_index_.insert_or_assign(key, idx);
    fts_.index_text(idx, rec.body + " " + rec.sender + " " + rec.room_id);
  }

  void rebuild_fts() {
    live_index_.clear();
    fts_.clear();
    for (std::size_t i = 0; i < live_records_.size(); ++i) {
      const auto &r = live_records_[i];
      live_index_.insert_or_assign(r.room_id + "\x1F" + r.event_id, i);
      fts_.index_text(i, r.body + " " + r.sender + " " + r.room_id);
    }
  }

  bool scan_file(bool load_into_memory) {
    std::ifstream ifs(path_, std::ios::binary);
    if (!ifs)
      return false;
    crypto::byte_vec bytes((std::istreambuf_iterator<char>(ifs)),
                           std::istreambuf_iterator<char>());
    std::size_t off = 0;
    std::uint64_t frames = 0;
    std::uint64_t tombs = 0;
    std::uint64_t bad = 0;
    std::uint64_t max_seq = 0;

    while (off < bytes.size()) {
      if (bytes.size() - off < kFrameHeaderBytes + kFrameMacBytes) {
        ++bad;
        break;
      }
      if (bytes[off] != 'P' || bytes[off + 1] != 'W' || bytes[off + 2] != 'F' ||
          bytes[off + 3] != '1') {
        ++bad;
        break;
      }
      std::uint64_t seq = 0;
      for (int i = 0; i < 8; ++i)
        seq = (seq << 8) | bytes[off + 4u + static_cast<std::size_t>(i)];
      const std::uint8_t rtype = bytes[off + 12u];
      std::uint32_t plen = 0;
      for (int i = 0; i < 4; ++i)
        plen = (plen << 8) | bytes[off + 13u + static_cast<std::size_t>(i)];
      std::uint32_t stored_crc = 0;
      for (int i = 0; i < 4; ++i)
        stored_crc = (stored_crc << 8) | bytes[off + 17u + static_cast<std::size_t>(i)];
      if (plen > kMaxWalPayloadBytes ||
          bytes.size() - off < kFrameHeaderBytes + plen + kFrameMacBytes) {
        ++bad;
        break;
      }
      const std::span<const std::uint8_t> payload_span(bytes.data() + off + kFrameHeaderBytes,
                                                       plen);
      if (crc32_ieee(payload_span) != stored_crc) {
        ++bad;
        break;
      }
      const std::span<const std::uint8_t> signed_span(bytes.data() + off,
                                                      kFrameHeaderBytes + plen);
      const std::span<const std::uint8_t> stored_mac(
          bytes.data() + off + kFrameHeaderBytes + plen, kFrameMacBytes);
      const auto expected_mac = crypto::hmac_sha256(mac_key_, signed_span);
      if (!crypto::constant_time_equal(expected_mac, stored_mac)) {
        ++bad;
        break;
      }
      const std::string_view pstr(reinterpret_cast<const char *>(payload_span.data()), plen);
      auto doc = core::json::parse(pstr);
      if (!doc || !doc->is_object()) {
        ++bad;
        break;
      }
      ++frames;
      max_seq = std::max(max_seq, seq);
      if (rtype == kRecordTombstone)
        ++tombs;
      if (load_into_memory) {
        wal_record rec;
        rec.seq = seq;
        rec.type = rtype;
        rec.room_id = std::string(doc->string_at("r", ""));
        rec.event_id = std::string(doc->string_at("e", ""));
        rec.sender = std::string(doc->string_at("s", ""));
        rec.body = std::string(doc->string_at("b", ""));
        rec.ts = doc->int_at("t", 0);
        apply_record_in_memory(rec);
      }
      off += kFrameHeaderBytes + plen + kFrameMacBytes;
    }

    corrupted_frames_ = bad;
    verified_ok_ = (bad == 0);
    if (load_into_memory) {
      total_frames_ = frames;
      tombstones_ = tombs;
      last_seq_ = max_seq;
    }
    return verified_ok_;
  }

  std::filesystem::path path_;
  std::array<std::uint8_t, 32> mac_key_{};
  bool open_ = false;
  std::vector<wal_record> live_records_;
  std::map<std::string, std::size_t, std::less<>> live_index_;
  trigram_fts_index fts_;
  std::uint64_t total_frames_ = 0;
  std::uint64_t tombstones_ = 0;
  std::uint64_t last_seq_ = 0;
  std::uint64_t corrupted_frames_ = 0;
  bool verified_ok_ = true;
};

// ---------------------------------------------------------------------------
// Milestone 130 (Part A): WAL-Backed Persistent Offline Outbox over `PWF1`
//                         (Crash-safe binary queue with `txn_id` deduplication,
//                          durable ACK tombstones, and restart recovery)
// ---------------------------------------------------------------------------

struct persistent_outbox_item {
  std::string txn_id;
  std::string room_id;
  std::string body;
  core::moment queued_ts = 0;
};

class wal_persistent_outbox {
 public:
  bool open(const std::filesystem::path &wal_path, std::string_view passphrase) {
    if (!wal_.open(wal_path, passphrase))
      return false;
    rebuild_pending();
    return true;
  }

  bool enqueue(std::string_view txn_id, std::string_view room_id, std::string_view body,
               core::moment now_ms = 0) {
    if (!wal_.stats().open || txn_id.empty() || room_id.empty())
      return false;
    if (seen_txns_.contains(txn_id))
      return false;  // Deduplicate by txn_id
    core::timeline_event ev;
    ev.id = core::event_id{std::string(txn_id)};
    ev.room = core::room_id{std::string(room_id)};
    ev.sender = core::user_id{"outbox"};
    ev.body = std::string(body);
    ev.origin_server_ts = now_ms;
    if (!wal_.append_event(ev))
      return false;
    seen_txns_.insert(std::string(txn_id));
    pending_.push_back({std::string(txn_id), std::string(room_id), std::string(body), now_ms});
    ++enqueued_total_;
    return true;
  }

  bool mark_sent(std::string_view txn_id) {
    if (!wal_.stats().open || txn_id.empty())
      return false;
    std::string target_room;
    bool found = false;
    for (const auto &it : pending_) {
      if (it.txn_id == txn_id) {
        target_room = it.room_id;
        found = true;
        break;
      }
    }
    if (!found)
      return false;
    if (!wal_.append_tombstone(target_room, txn_id))
      return false;
    std::erase_if(pending_, [&](const persistent_outbox_item &it) { return it.txn_id == txn_id; });
    ++acked_total_;
    return true;
  }

  bool compact() {
    if (!wal_.compact())
      return false;
    rebuild_pending();
    return true;
  }

  wal_recovery_report recover_truncated_tail() {
    const auto rep = wal_.recover_truncated_tail();
    rebuild_pending();
    return rep;
  }

  [[nodiscard]] bool is_open() const noexcept { return wal_.stats().open; }
  [[nodiscard]] const std::vector<persistent_outbox_item> &pending() const noexcept {
    return pending_;
  }
  [[nodiscard]] std::size_t pending_count() const noexcept { return pending_.size(); }
  [[nodiscard]] std::uint64_t enqueued_total() const noexcept { return enqueued_total_; }
  [[nodiscard]] std::uint64_t acked_total() const noexcept { return acked_total_; }
  [[nodiscard]] wal_stats underlying_wal_stats() const noexcept { return wal_.stats(); }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("open", core::json::value(is_open()));
    root.insert_or_assign("pending",
                          core::json::value(static_cast<std::int64_t>(pending_.size())));
    root.insert_or_assign("enqueued_total",
                          core::json::value(static_cast<std::int64_t>(enqueued_total_)));
    root.insert_or_assign("acked_total",
                          core::json::value(static_cast<std::int64_t>(acked_total_)));
    root.insert_or_assign("wal_frames",
                          core::json::value(static_cast<std::int64_t>(wal_.stats().total_frames)));
    root.insert_or_assign("wal_verified", core::json::value(wal_.stats().verified_ok));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  void rebuild_pending() {
    pending_.clear();
    seen_txns_.clear();
    for (const auto &r : wal_.live_records()) {
      if (r.type != kRecordEvent || r.event_id.empty())
        continue;
      if (seen_txns_.insert(r.event_id).second)
        pending_.push_back({r.event_id, r.room_id, r.body, r.ts});
    }
  }

  timeline_wal wal_{};
  std::vector<persistent_outbox_item> pending_;
  std::set<std::string, std::less<>> seen_txns_;
  std::uint64_t enqueued_total_ = 0;
  std::uint64_t acked_total_ = 0;
};

// ---------------------------------------------------------------------------
// M243: Encrypted Disk-Backed Page-Indexed Room Store (`disk_room_index_store`)
//       (O(1) cold-start room summaries sealed in PCV1 + per-room lazy PWF1
//        WAL pages + persistent `/messages` `prev_batch` tokens + integrated
//        crash-safe `wal_persistent_outbox`)
// ---------------------------------------------------------------------------

struct indexed_room_meta {
  std::string room_id;
  std::string name;
  std::string prev_batch;
  bool reached_room_start = false;
  bool encrypted = false;
  std::uint32_t unread_count = 0;
  std::uint32_t highlight_count = 0;
  std::uint64_t event_count = 0;
  std::string last_preview;
  core::moment last_activity_ts = 0;
};

class disk_room_index_store {
 public:
  bool open(const std::filesystem::path &base_dir, std::string_view passphrase) {
    std::error_code ec;
    std::filesystem::create_directories(base_dir / "rooms", ec);
    if (ec)
      return false;
    base_dir_ = base_dir;
    passphrase_ = std::string(passphrase);
    rooms_.clear();
    hydrated_rooms_.clear();
    room_wals_.clear();
    sync_next_batch_.clear();
    sliding_sync_pos_.clear();

    if (!outbox_.open(base_dir_ / "outbox.pwf1", passphrase_))
      return false;

    const auto idx_path = base_dir_ / "room_index.pcv1";
    if (std::filesystem::exists(idx_path, ec)) {
      std::ifstream in(idx_path, std::ios::binary);
      if (in) {
        std::vector<std::uint8_t> raw((std::istreambuf_iterator<char>(in)),
                                      std::istreambuf_iterator<char>());
        if (auto plain = open_vault(raw, passphrase_)) {
          const std::string_view text(reinterpret_cast<const char *>(plain->data()), plain->size());
          (void)parse_index_json(text);
        }
      }
    }
    open_ = true;
    return true;
  }

  void set_sync_tokens(std::string next_batch, std::string sliding_pos) {
    if (!next_batch.empty())
      sync_next_batch_ = std::move(next_batch);
    if (!sliding_pos.empty())
      sliding_sync_pos_ = std::move(sliding_pos);
  }

  void upsert_room_meta(indexed_room_meta meta) {
    if (meta.room_id.empty())
      return;
    const std::string key = meta.room_id;
    rooms_.insert_or_assign(key, std::move(meta));
  }

  void set_room_prev_batch(std::string_view room_id, std::string prev_batch,
                           bool reached_start = false) {
    auto &m = rooms_[std::string(room_id)];
    m.room_id = std::string(room_id);
    m.prev_batch = std::move(prev_batch);
    m.reached_room_start = reached_start;
  }

  bool append_room_event(const core::timeline_event &ev) {
    if (!open_ || ev.room.empty())
      return false;
    auto *wal = ensure_room_wal(ev.room.value);
    if (!wal || !wal->append_event(ev))
      return false;
    auto &meta = rooms_[ev.room.value];
    meta.room_id = ev.room.value;
    if (meta.name.empty())
      meta.name = ev.room.value;
    ++meta.event_count;
    meta.last_preview = ev.body;
    meta.last_activity_ts = std::max(meta.last_activity_ts, ev.origin_server_ts);
    if (ev.encrypted)
      meta.encrypted = true;
    return true;
  }

  // O(1) cold-start: hydrates ONLY room summaries into `chat_store` without loading any room WAL!
  std::size_t hydrate_summaries_into_store(core::chat_store &store,
                                           const core::account_id &account = {"matrix"}) const {
    std::size_t added = 0;
    for (const auto &[rid, m] : rooms_) {
      if (auto *existing = store.find_room(rid)) {
        existing->name = m.name.empty() ? rid : m.name;
        existing->unread_count = m.unread_count;
        existing->highlight_count = m.highlight_count;
        existing->last_preview = m.last_preview;
        existing->last_activity_ts = m.last_activity_ts;
        continue;
      }
      core::room_summary rs;
      rs.id = core::room_id{rid};
      rs.account = account;
      rs.protocol = core::protocol_kind::matrix;
      rs.name = m.name.empty() ? rid : m.name;
      rs.unread_count = m.unread_count;
      rs.highlight_count = m.highlight_count;
      rs.last_preview = m.last_preview;
      rs.last_activity_ts = m.last_activity_ts;
      if (m.encrypted)
        rs.encryption = core::encryption_state::unverified;
      store.rooms.push_back(std::move(rs));
      ++added;
    }
    return added;
  }

  // Lazily open & load only the newest `max_latest` events for a single clicked room.
  [[nodiscard]] std::vector<core::timeline_event> load_room_page(std::string_view room_id,
                                                                 std::size_t max_latest = 50u) {
    std::vector<core::timeline_event> out;
    if (!open_ || room_id.empty())
      return out;
    auto *wal = ensure_room_wal(room_id);
    if (!wal)
      return out;
    hydrated_rooms_.insert(std::string(room_id));
    const auto &recs = wal->live_records();
    const std::size_t start = recs.size() > max_latest ? (recs.size() - max_latest) : 0u;
    for (std::size_t i = start; i < recs.size(); ++i) {
      const auto &r = recs[i];
      if (r.type != kRecordEvent)
        continue;
      core::timeline_event ev;
      ev.id = core::event_id{r.event_id};
      ev.room = core::room_id{r.room_id};
      ev.sender = core::user_id{r.sender};
      ev.sender_display_name = r.sender;
      ev.body = r.body;
      ev.origin_server_ts = r.ts;
      out.push_back(std::move(ev));
    }
    return out;
  }

  bool save_index() const {
    if (!open_)
      return false;
    core::json::object root;
    root.insert_or_assign("schema", core::json::value("pchat.disk_room_index.v1"));
    root.insert_or_assign("sync_next_batch", core::json::value(sync_next_batch_));
    root.insert_or_assign("sliding_sync_pos", core::json::value(sliding_sync_pos_));
    core::json::array rarr;
    for (const auto &[_, m] : rooms_) {
      core::json::object o;
      o.insert_or_assign("room_id", core::json::value(m.room_id));
      o.insert_or_assign("name", core::json::value(m.name));
      o.insert_or_assign("prev_batch", core::json::value(m.prev_batch));
      o.insert_or_assign("reached_room_start", core::json::value(m.reached_room_start));
      o.insert_or_assign("encrypted", core::json::value(m.encrypted));
      o.insert_or_assign("unread_count", core::json::value(static_cast<std::int64_t>(m.unread_count)));
      o.insert_or_assign("highlight_count",
                         core::json::value(static_cast<std::int64_t>(m.highlight_count)));
      o.insert_or_assign("event_count", core::json::value(static_cast<std::int64_t>(m.event_count)));
      o.insert_or_assign("last_preview", core::json::value(m.last_preview));
      o.insert_or_assign("last_activity_ts", core::json::value(m.last_activity_ts));
      rarr.emplace_back(std::move(o));
    }
    root.insert_or_assign("rooms", core::json::value(std::move(rarr)));
    const std::string plain = core::json::dump_canonical(core::json::value(std::move(root)));

    const auto salt_dig = crypto::sha256("pchat-room-index|" + sync_next_batch_ + "|" +
                                         std::to_string(rooms_.size()));
    std::array<std::uint8_t, 16> salt{};
    std::copy(salt_dig.begin(), salt_dig.begin() + 16, salt.begin());
    const auto sealed = seal_vault(
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(plain.data()),
                                      plain.size()),
        passphrase_, salt);

    const auto tmp_path = base_dir_ / "room_index.pcv1.tmp";
    const auto final_path = base_dir_ / "room_index.pcv1";
    {
      std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
      if (!out)
        return false;
      out.write(reinterpret_cast<const char *>(sealed.data()),
                static_cast<std::streamsize>(sealed.size()));
      if (!out.good())
        return false;
    }
    std::error_code ec;
    std::filesystem::rename(tmp_path, final_path, ec);
    return !ec;
  }

  [[nodiscard]] bool is_open() const noexcept { return open_; }
  [[nodiscard]] std::size_t room_count() const noexcept { return rooms_.size(); }
  [[nodiscard]] std::size_t hydrated_room_count() const noexcept { return hydrated_rooms_.size(); }
  [[nodiscard]] const std::string &sync_next_batch() const noexcept { return sync_next_batch_; }
  [[nodiscard]] const std::string &sliding_sync_pos() const noexcept { return sliding_sync_pos_; }
  [[nodiscard]] const indexed_room_meta *find_room_meta(std::string_view rid) const noexcept {
    const auto it = rooms_.find(rid);
    return it == rooms_.end() ? nullptr : &it->second;
  }
  [[nodiscard]] wal_persistent_outbox &outbox() noexcept { return outbox_; }
  [[nodiscard]] const wal_persistent_outbox &outbox() const noexcept { return outbox_; }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("open", core::json::value(open_));
    root.insert_or_assign("room_count", core::json::value(static_cast<std::int64_t>(rooms_.size())));
    root.insert_or_assign("hydrated_rooms",
                          core::json::value(static_cast<std::int64_t>(hydrated_rooms_.size())));
    root.insert_or_assign("outbox_pending",
                          core::json::value(static_cast<std::int64_t>(outbox_.pending_count())));
    root.insert_or_assign("sync_next_batch", core::json::value(sync_next_batch_));
    root.insert_or_assign("sliding_sync_pos", core::json::value(sliding_sync_pos_));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  [[nodiscard]] std::filesystem::path room_wal_path(std::string_view room_id) const {
    const auto dig = crypto::sha256(room_id);
    static constexpr char kHex[] = "0123456789abcdef";
    std::string fname;
    fname.reserve(32u);
    for (std::size_t i = 0; i < 12u; ++i) {
      fname.push_back(kHex[(dig[i] >> 4) & 0xFu]);
      fname.push_back(kHex[dig[i] & 0xFu]);
    }
    return base_dir_ / "rooms" / (fname + ".pwf1");
  }

  timeline_wal *ensure_room_wal(std::string_view room_id) {
    const std::string key(room_id);
    if (auto it = room_wals_.find(key); it != room_wals_.end())
      return &it->second;
    timeline_wal w;
    if (!w.open(room_wal_path(room_id), passphrase_))
      return nullptr;
    auto [it, _] = room_wals_.emplace(key, std::move(w));
    return &it->second;
  }

  bool parse_index_json(std::string_view raw) {
    auto doc = core::json::parse(raw);
    if (!doc || !doc->is_object())
      return false;
    sync_next_batch_ = std::string(doc->string_at("sync_next_batch", ""));
    sliding_sync_pos_ = std::string(doc->string_at("sliding_sync_pos", ""));
    if (const auto *arr = doc->find("rooms"); arr && arr->is_array()) {
      for (const auto &v : *arr->as_array()) {
        if (!v.is_object())
          continue;
        indexed_room_meta m;
        m.room_id = std::string(v.string_at("room_id", ""));
        m.name = std::string(v.string_at("name", ""));
        m.prev_batch = std::string(v.string_at("prev_batch", ""));
        m.reached_room_start = v.bool_at("reached_room_start", false);
        m.encrypted = v.bool_at("encrypted", false);
        m.unread_count = static_cast<std::uint32_t>(std::max<std::int64_t>(0, v.int_at("unread_count", 0)));
        m.highlight_count =
            static_cast<std::uint32_t>(std::max<std::int64_t>(0, v.int_at("highlight_count", 0)));
        m.event_count = static_cast<std::uint64_t>(std::max<std::int64_t>(0, v.int_at("event_count", 0)));
        m.last_preview = std::string(v.string_at("last_preview", ""));
        m.last_activity_ts = v.int_at("last_activity_ts", 0);
        if (!m.room_id.empty())
          rooms_.insert_or_assign(m.room_id, std::move(m));
      }
    }
    return true;
  }

  bool open_ = false;
  std::filesystem::path base_dir_;
  std::string passphrase_;
  std::string sync_next_batch_;
  std::string sliding_sync_pos_;
  std::map<std::string, indexed_room_meta, std::less<>> rooms_;
  std::set<std::string, std::less<>> hydrated_rooms_;
  std::map<std::string, timeline_wal, std::less<>> room_wals_;
  wal_persistent_outbox outbox_{};
};

}  // namespace pchat::store::wal

// ---------------------------------------------------------------------------
// Milestone 130 (Part B): Pure C++26 UnifiedPush / APNs / WebPush Payload
//                         Decryptor (X25519 + HKDF-SHA256 + CTR + 16B HMAC) +
//                         Quiet Hours / DND & Event Deduplication Policy Engine
// ---------------------------------------------------------------------------

export namespace pchat::store::push {

struct push_receiver_keys {
  crypto::x25519_keypair dh{};
  std::array<std::uint8_t, 16> auth_secret{};

  [[nodiscard]] static push_receiver_keys generate() {
    push_receiver_keys k;
    k.dh = crypto::generate_x25519_keypair();
    crypto::random_bytes(k.auth_secret);
    return k;
  }
};

struct decrypted_push_notification {
  std::string event_id;
  std::string room_id;
  std::string sender;
  std::string preview;
  std::uint32_t unread_count = 0;
  bool is_mention = false;
};

enum class push_delivery_decision : std::uint8_t {
  deliver = 0,
  suppressed_dnd = 1,
  suppressed_quiet_hours = 2,
  suppressed_duplicate = 3,
};

[[nodiscard]] constexpr std::string_view push_decision_name(push_delivery_decision d) noexcept {
  switch (d) {
    case push_delivery_decision::deliver: return "DELIVER";
    case push_delivery_decision::suppressed_dnd: return "SUPPRESSED_DND";
    case push_delivery_decision::suppressed_quiet_hours: return "SUPPRESSED_QUIET_HOURS";
    case push_delivery_decision::suppressed_duplicate: return "SUPPRESSED_DUPLICATE";
  }
  return "DELIVER";
}

namespace detail {

inline void push_xor_ctr(std::span<const std::uint8_t> cek, std::span<const std::uint8_t> salt,
                         std::span<std::uint8_t> buf) {
  std::uint32_t ctr = 0;
  for (std::size_t off = 0; off < buf.size(); off += 32u, ++ctr) {
    crypto::sha256_hasher h;
    h.update(cek);
    h.update(salt);
    std::array<std::uint8_t, 4> cb = {
        static_cast<std::uint8_t>((ctr >> 24) & 0xFFu),
        static_cast<std::uint8_t>((ctr >> 16) & 0xFFu),
        static_cast<std::uint8_t>((ctr >> 8) & 0xFFu),
        static_cast<std::uint8_t>(ctr & 0xFFu)};
    h.update(cb);
    const auto ks = h.finish();
    const std::size_t n = std::min<std::size_t>(32u, buf.size() - off);
    for (std::size_t i = 0; i < n; ++i)
      buf[off + i] ^= ks[i];
  }
}

[[nodiscard]] inline crypto::byte_vec derive_push_keys(
    const crypto::key32 &ecdh, std::span<const std::uint8_t, 16> auth_secret,
    const crypto::key32 &eph_pub, const crypto::key32 &recv_pub,
    std::span<const std::uint8_t, 16> salt) {
  crypto::byte_vec ikm;
  ikm.reserve(32u + 16u + 32u + 32u);
  ikm.insert(ikm.end(), ecdh.begin(), ecdh.end());
  ikm.insert(ikm.end(), auth_secret.begin(), auth_secret.end());
  ikm.insert(ikm.end(), eph_pub.begin(), eph_pub.end());
  ikm.insert(ikm.end(), recv_pub.begin(), recv_pub.end());
  static constexpr std::array<std::uint8_t, 15> kInfo = {'P', 'C', 'H', 'A', 'T', '_', 'P', 'U',
                                                         'S', 'H', '_', '8', '2', '9', '1'};
  return crypto::hkdf_sha256(salt, ikm, kInfo, 64);
}

}  // namespace detail

// Encrypt UnifiedPush / APNs NSE JSON notification into binary envelope:
// [4B "PPW1"][16B salt][32B eph_x25519_pub][ciphertext][16B HMAC-SHA256 tag]
[[nodiscard]] inline std::optional<crypto::byte_vec> encrypt_push_envelope(
    const crypto::key32 &receiver_pub, std::span<const std::uint8_t, 16> auth_secret,
    std::string_view plaintext_json) {
  const auto eph = crypto::generate_x25519_keypair();
  const auto shared = crypto::x25519_ecdh(eph.secret, receiver_pub);
  if (!shared)
    return std::nullopt;

  std::array<std::uint8_t, 16> salt{};
  crypto::random_bytes(salt);
  const auto km = detail::derive_push_keys(*shared, auth_secret, eph.public_key, receiver_pub, salt);
  const auto cek = std::span<const std::uint8_t>(km).subspan(0, 32);
  const auto mac_key = std::span<const std::uint8_t>(km).subspan(32, 32);

  crypto::byte_vec wire;
  wire.reserve(4u + 16u + 32u + plaintext_json.size() + 16u);
  wire.insert(wire.end(), {'P', 'P', 'W', '1'});
  wire.insert(wire.end(), salt.begin(), salt.end());
  wire.insert(wire.end(), eph.public_key.begin(), eph.public_key.end());
  const std::size_t ct_off = wire.size();
  wire.insert(wire.end(), reinterpret_cast<const std::uint8_t *>(plaintext_json.data()),
              reinterpret_cast<const std::uint8_t *>(plaintext_json.data() + plaintext_json.size()));
  detail::push_xor_ctr(cek, salt,
                       std::span<std::uint8_t>(wire.data() + ct_off, plaintext_json.size()));
  const auto full_mac = crypto::hmac_sha256(mac_key, wire);
  wire.insert(wire.end(), full_mac.begin(), full_mac.begin() + 16);
  return wire;
}

[[nodiscard]] inline std::optional<decrypted_push_notification> decrypt_push_envelope(
    const push_receiver_keys &receiver, std::span<const std::uint8_t> wire) {
  constexpr std::size_t kHdr = 4u + 16u + 32u;
  constexpr std::size_t kTag = 16u;
  if (wire.size() < kHdr + kTag)
    return std::nullopt;
  if (wire[0] != 'P' || wire[1] != 'P' || wire[2] != 'W' || wire[3] != '1')
    return std::nullopt;

  std::array<std::uint8_t, 16> salt{};
  std::copy_n(wire.begin() + 4, 16, salt.begin());
  crypto::key32 eph_pub{};
  std::copy_n(wire.begin() + 20, 32, eph_pub.begin());

  const auto shared = crypto::x25519_ecdh(receiver.dh.secret, eph_pub);
  if (!shared)
    return std::nullopt;

  const auto km = detail::derive_push_keys(*shared, receiver.auth_secret, eph_pub,
                                           receiver.dh.public_key, salt);
  const auto cek = std::span<const std::uint8_t>(km).subspan(0, 32);
  const auto mac_key = std::span<const std::uint8_t>(km).subspan(32, 32);

  const std::size_t auth_len = wire.size() - kTag;
  const auto expected_mac = crypto::hmac_sha256(mac_key, wire.subspan(0, auth_len));
  if (!crypto::constant_time_equal(std::span<const std::uint8_t>(expected_mac).subspan(0, kTag),
                                   wire.subspan(auth_len, kTag))) {
    return std::nullopt;
  }

  crypto::byte_vec plain(wire.begin() + static_cast<std::ptrdiff_t>(kHdr),
                         wire.begin() + static_cast<std::ptrdiff_t>(auth_len));
  detail::push_xor_ctr(cek, salt, plain);
  const std::string_view json_sv(reinterpret_cast<const char *>(plain.data()), plain.size());
  const auto doc = core::json::parse(json_sv);
  if (!doc || !doc->is_object())
    return std::nullopt;

  decrypted_push_notification out;
  out.event_id = std::string(doc->string_at("event_id", ""));
  out.room_id = std::string(doc->string_at("room_id", ""));
  out.sender = std::string(doc->string_at("sender", ""));
  out.preview = std::string(doc->string_at("preview", ""));
  out.unread_count = static_cast<std::uint32_t>(std::max<std::int64_t>(0, doc->int_at("unread", 0)));
  out.is_mention = doc->bool_at("is_mention", false);
  return out;
}

class push_policy_engine {
 public:
  void ensure_keys() {
    if (!keys_ready_) {
      keys_ = push_receiver_keys::generate();
      keys_ready_ = true;
    }
  }

  void set_quiet_hours(bool enabled, std::uint8_t start_hour, std::uint8_t end_hour,
                       bool allow_mentions = true) noexcept {
    quiet_enabled_ = enabled;
    quiet_start_hour_ = static_cast<std::uint8_t>(start_hour % 24u);
    quiet_end_hour_ = static_cast<std::uint8_t>(end_hour % 24u);
    allow_mentions_in_quiet_ = allow_mentions;
  }

  void set_dnd(bool on) noexcept { dnd_ = on; }

  // FOSS-first push transports. UnifiedPush is the only transport that works
  // without a proprietary vendor SDK (no Google FCM, no Apple APNs daemon, no
  // Microsoft WNS). Matrix Push Gateway is also self-hostable and therefore
  // treated as free software. Everything else is opt-in behind
  // allow_nonfree_push().
  [[nodiscard]] static constexpr bool is_nonfree_push_provider(std::string_view p) noexcept {
    return p == "apns" || p == "fcm" || p == "wns" || p == "gcm";
  }

  [[nodiscard]] static constexpr bool is_known_push_provider(std::string_view p) noexcept {
    return p == "unifiedpush" || p == "matrix-gateway" || is_nonfree_push_provider(p);
  }

  [[nodiscard]] static std::string normalize_push_provider(std::string_view p) {
    std::string s(p);
    for (char &c : s) {
      if (c >= 'A' && c <= 'Z')
        c = static_cast<char>(c - 'A' + 'a');
    }
    if (s == "up" || s == "unified-push" || s == "unified_push")
      return "unifiedpush";
    if (s == "matrix" || s == "gateway" || s == "matrixgateway" || s == "matrix_gateway")
      return "matrix-gateway";
    if (s == "firebase" || s == "google" || s == "gcm")
      return "fcm";
    if (s == "apple" || s == "apple-push")
      return "apns";
    if (s == "windows" || s == "microsoft")
      return "wns";
    return s;
  }

  // Returns false when a non-free transport is requested but the user has not
  // opted in to non-free push infrastructure.
  bool set_push_provider(std::string_view provider, bool allow_nonfree) noexcept {
    const std::string p = normalize_push_provider(provider);
    if (!is_known_push_provider(p))
      return false;
    if (is_nonfree_push_provider(p) && !allow_nonfree)
      return false;
    push_provider_ = p;
    allow_nonfree_push_ = allow_nonfree;
    return true;
  }

  bool set_push_provider(std::string_view provider) noexcept {
    return set_push_provider(provider, allow_nonfree_push_);
  }

  void set_allow_nonfree_push(bool allow) noexcept {
    allow_nonfree_push_ = allow;
    if (!allow && is_nonfree_push_provider(push_provider_))
      push_provider_ = "unifiedpush";
  }

  // UnifiedPush registration data (endpoint URL, VAPID public key, auth secret
  // and distributor instance). Kept in memory only; persisted by the caller.
  void set_unifiedpush_registration(std::string_view endpoint, std::string_view pubkey,
                                    std::string_view auth, std::string_view instance = {}) {
    unifiedpush_endpoint_ = std::string(endpoint);
    unifiedpush_pubkey_ = std::string(pubkey);
    unifiedpush_auth_ = std::string(auth);
    if (!instance.empty())
      unifiedpush_instance_ = std::string(instance);
  }

  void clear_unifiedpush_registration() {
    unifiedpush_endpoint_.clear();
    unifiedpush_pubkey_.clear();
    unifiedpush_auth_.clear();
  }

  void note_unifiedpush_delivery(bool ok) noexcept {
    if (ok)
      ++unifiedpush_delivered_;
    else
      ++unifiedpush_failed_;
  }

  [[nodiscard]] const std::string &push_provider() const noexcept { return push_provider_; }
  [[nodiscard]] bool allow_nonfree_push() const noexcept { return allow_nonfree_push_; }
  [[nodiscard]] bool unifiedpush_registered() const noexcept {
    return !unifiedpush_endpoint_.empty();
  }
  [[nodiscard]] const std::string &unifiedpush_endpoint() const noexcept {
    return unifiedpush_endpoint_;
  }
  [[nodiscard]] const std::string &unifiedpush_instance() const noexcept {
    return unifiedpush_instance_;
  }
  [[nodiscard]] std::uint64_t unifiedpush_delivered() const noexcept {
    return unifiedpush_delivered_;
  }
  [[nodiscard]] std::uint64_t unifiedpush_failed() const noexcept {
    return unifiedpush_failed_;
  }

  [[nodiscard]] std::string push_provider_label() const {
    if (push_provider_ == "unifiedpush")
      return "UnifiedPush (FOSS)";
    if (push_provider_ == "matrix-gateway")
      return "Matrix Push Gateway (self-hosted)";
    if (push_provider_ == "apns")
      return "Apple Push (non-free, opt-in)";
    if (push_provider_ == "fcm")
      return "Google FCM (non-free, opt-in)";
    if (push_provider_ == "wns")
      return "Microsoft WNS (non-free, opt-in)";
    return push_provider_;
  }

  // Zero-JSON human summary used by every shell (CLI, macOS, Win32, iOS).
  [[nodiscard]] std::string format_transport_summary() const {
    std::string out = "Push transport: " + push_provider_label();
    if (push_provider_ == "unifiedpush") {
      out += unifiedpush_registered()
                 ? " | endpoint registered (" + unifiedpush_instance_ + ")"
                 : " | endpoint not registered yet";
    }
    out += allow_nonfree_push_ ? " | non-free fallback allowed"
                               : " | non-free fallback disabled";
    return out;
  }

  [[nodiscard]] bool is_quiet_hour(std::uint8_t hour_24) const noexcept {
    if (!quiet_enabled_)
      return false;
    const std::uint8_t h = static_cast<std::uint8_t>(hour_24 % 24u);
    if (quiet_start_hour_ == quiet_end_hour_)
      return true;
    if (quiet_start_hour_ < quiet_end_hour_)
      return h >= quiet_start_hour_ && h < quiet_end_hour_;
    // Overnight window (e.g., 22:00 .. 07:00)
    return h >= quiet_start_hour_ || h < quiet_end_hour_;
  }

  push_delivery_decision evaluate(const decrypted_push_notification &n, std::uint8_t current_hour_24) {
    if (!n.event_id.empty()) {
      if (seen_events_.contains(n.event_id)) {
        ++suppressed_count_;
        return push_delivery_decision::suppressed_duplicate;
      }
      if (seen_order_.size() >= 256u) {
        seen_events_.erase(seen_order_.front());
        seen_order_.erase(seen_order_.begin());
      }
      seen_events_.insert(n.event_id);
      seen_order_.push_back(n.event_id);
    }
    if (dnd_) {
      ++suppressed_count_;
      return push_delivery_decision::suppressed_dnd;
    }
    if (is_quiet_hour(current_hour_24) && !(allow_mentions_in_quiet_ && n.is_mention)) {
      ++suppressed_count_;
      return push_delivery_decision::suppressed_quiet_hours;
    }
    ++delivered_count_;
    return push_delivery_decision::deliver;
  }

  [[nodiscard]] std::optional<decrypted_push_notification> decrypt_and_track(
      std::span<const std::uint8_t> wire) {
    ensure_keys();
    auto res = decrypt_push_envelope(keys_, wire);
    if (res)
      ++decrypted_count_;
    return res;
  }

  [[nodiscard]] const push_receiver_keys &keys() {
    ensure_keys();
    return keys_;
  }

  [[nodiscard]] bool quiet_enabled() const noexcept { return quiet_enabled_; }
  [[nodiscard]] std::uint8_t quiet_start_hour() const noexcept { return quiet_start_hour_; }
  [[nodiscard]] std::uint8_t quiet_end_hour() const noexcept { return quiet_end_hour_; }
  [[nodiscard]] bool dnd() const noexcept { return dnd_; }
  [[nodiscard]] std::uint64_t decrypted_count() const noexcept { return decrypted_count_; }
  [[nodiscard]] std::uint64_t delivered_count() const noexcept { return delivered_count_; }
  [[nodiscard]] std::uint64_t suppressed_count() const noexcept { return suppressed_count_; }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("quiet_enabled", core::json::value(quiet_enabled_));
    root.insert_or_assign("quiet_start_hour",
                          core::json::value(static_cast<std::int64_t>(quiet_start_hour_)));
    root.insert_or_assign("quiet_end_hour",
                          core::json::value(static_cast<std::int64_t>(quiet_end_hour_)));
    root.insert_or_assign("dnd", core::json::value(dnd_));
    root.insert_or_assign("decrypted", core::json::value(static_cast<std::int64_t>(decrypted_count_)));
    root.insert_or_assign("delivered", core::json::value(static_cast<std::int64_t>(delivered_count_)));
    root.insert_or_assign("suppressed",
                          core::json::value(static_cast<std::int64_t>(suppressed_count_)));
    root.insert_or_assign("dedup_cache",
                          core::json::value(static_cast<std::int64_t>(seen_events_.size())));
    root.insert_or_assign("push_provider", core::json::value(push_provider_));
    root.insert_or_assign("push_provider_label", core::json::value(push_provider_label()));
    root.insert_or_assign("allow_nonfree_push", core::json::value(allow_nonfree_push_));
    root.insert_or_assign("foss_push_transport", core::json::value(std::string("unifiedpush")));
    root.insert_or_assign("unifiedpush_registered",
                          core::json::value(unifiedpush_registered()));
    if (unifiedpush_registered())
      root.insert_or_assign("unifiedpush_instance",
                            core::json::value(unifiedpush_instance_));
    root.insert_or_assign("unifiedpush_delivered",
                          core::json::value(static_cast<std::int64_t>(unifiedpush_delivered_)));
    root.insert_or_assign("unifiedpush_failed",
                          core::json::value(static_cast<std::int64_t>(unifiedpush_failed_)));
    root.insert_or_assign("transport_summary", core::json::value(format_transport_summary()));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  bool keys_ready_ = false;
  push_receiver_keys keys_{};
  bool quiet_enabled_ = false;
  std::uint8_t quiet_start_hour_ = 22;
  std::uint8_t quiet_end_hour_ = 7;
  bool allow_mentions_in_quiet_ = true;
  bool dnd_ = false;
  std::uint64_t decrypted_count_ = 0;
  std::uint64_t delivered_count_ = 0;
  std::uint64_t suppressed_count_ = 0;
  std::set<std::string, std::less<>> seen_events_;
  std::vector<std::string> seen_order_;
  std::string push_provider_ = "unifiedpush";
  bool allow_nonfree_push_ = false;
  std::string unifiedpush_endpoint_;
  std::string unifiedpush_pubkey_;
  std::string unifiedpush_auth_;
  std::string unifiedpush_instance_ = "external";
  std::uint64_t unifiedpush_delivered_ = 0;
  std::uint64_t unifiedpush_failed_ = 0;
};

}  // namespace pchat::store::push

// ---------------------------------------------------------------------------
// Milestone 163: Pure C++26 Okapi BM25 Relevance Search & Rich Query DSL
// Milestone 164: Multi-Room Local Analytics & Storage Quota LRU Cache GC
// ---------------------------------------------------------------------------
export namespace pchat::store::search {

struct parsed_search_query {
  std::vector<std::string> terms;
  std::vector<std::string> excluded_terms;
  std::vector<std::string> exact_phrases;
  std::string from_filter;
  std::string in_filter;
  std::optional<core::moment> after_ts_ms;
  std::optional<core::moment> before_ts_ms;
  bool has_media = false;
  bool has_e2ee = false;
  bool has_code = false;
  bool has_link = false;
  bool has_voice = false;
};

[[nodiscard]] inline std::string ascii_lower(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (unsigned char c : s)
    out.push_back(static_cast<char>(c >= 'A' && c <= 'Z' ? (c - 'A' + 'a') : c));
  return out;
}

[[nodiscard]] inline std::vector<std::string> tokenize_lower(std::string_view text) {
  std::vector<std::string> toks;
  std::string cur;
  for (unsigned char c : text) {
    const bool is_word = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                         (c >= '0' && c <= '9') || c == '_' || c >= 0x80u;
    if (is_word) {
      cur.push_back(static_cast<char>(c >= 'A' && c <= 'Z' ? (c - 'A' + 'a') : c));
    } else if (!cur.empty()) {
      toks.push_back(std::move(cur));
      cur.clear();
    }
  }
  if (!cur.empty())
    toks.push_back(std::move(cur));
  return toks;
}

[[nodiscard]] inline parsed_search_query parse_search_dsl(std::string_view raw) {
  parsed_search_query q;
  std::size_t i = 0;
  while (i < raw.size()) {
    while (i < raw.size() && (raw[i] == ' ' || raw[i] == '\t'))
      ++i;
    if (i >= raw.size())
      break;
    if (raw[i] == '"') {
      ++i;
      const std::size_t end = raw.find('"', i);
      const std::string_view phr =
          end == std::string_view::npos ? raw.substr(i) : raw.substr(i, end - i);
      if (!phr.empty())
        q.exact_phrases.push_back(ascii_lower(phr));
      i = (end == std::string_view::npos) ? raw.size() : (end + 1u);
      continue;
    }
    const std::size_t end = raw.find_first_of(" \t", i);
    const std::string_view tok =
        end == std::string_view::npos ? raw.substr(i) : raw.substr(i, end - i);
    i = (end == std::string_view::npos) ? raw.size() : end;

    if (tok.starts_with("from:")) {
      q.from_filter = ascii_lower(tok.substr(5));
    } else if (tok.starts_with("in:")) {
      q.in_filter = ascii_lower(tok.substr(3));
    } else if (tok.starts_with("after:")) {
      core::moment ts = 0;
      const auto sv = tok.substr(6);
      auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), ts);
      if (ec == std::errc{})
        q.after_ts_ms = ts;
    } else if (tok.starts_with("before:")) {
      core::moment ts = 0;
      const auto sv = tok.substr(7);
      auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), ts);
      if (ec == std::errc{})
        q.before_ts_ms = ts;
    } else if (tok.starts_with("has:")) {
      const std::string v = ascii_lower(tok.substr(4));
      if (v == "media")
        q.has_media = true;
      else if (v == "e2ee")
        q.has_e2ee = true;
      else if (v == "code")
        q.has_code = true;
      else if (v == "link")
        q.has_link = true;
      else if (v == "voice")
        q.has_voice = true;
    } else if (tok.size() >= 2u && tok[0] == '-') {
      q.excluded_terms.push_back(ascii_lower(tok.substr(1)));
    } else {
      for (auto &t : tokenize_lower(tok))
        q.terms.push_back(std::move(t));
    }
  }
  return q;
}

struct bm25_hit {
  std::string room_id;
  std::string event_id;
  std::string sender;
  std::string snippet;
  core::moment ts_ms = 0;
  double score = 0.0;
};

[[nodiscard]] inline std::vector<bm25_hit> search_store_bm25(
    const core::chat_store &store, std::string_view raw_query, std::size_t limit = 20u,
    double k1 = 1.5, double b = 0.75) {
  const auto q = parse_search_dsl(raw_query);

  struct doc_entry {
    const core::timeline_event *ev = nullptr;
    std::string room_id;
    std::string body_low;
    std::vector<std::string> tokens;
  };

  std::vector<doc_entry> docs;
  std::map<std::string, std::size_t, std::less<>> df;
  std::size_t total_len = 0;

  for (const auto &[rid, events] : store.timelines) {
    const std::string rid_low = ascii_lower(rid);
    if (!q.in_filter.empty() && rid_low.find(q.in_filter) == std::string::npos)
      continue;
    for (const auto &ev : events) {
      if (ev.kind == core::message_kind::redacted)
        continue;
      if (!q.from_filter.empty()) {
        const std::string s_low = ascii_lower(ev.sender.value + " " + ev.sender_display_name);
        if (s_low.find(q.from_filter) == std::string::npos)
          continue;
      }
      if (q.after_ts_ms && ev.origin_server_ts < *q.after_ts_ms)
        continue;
      if (q.before_ts_ms && ev.origin_server_ts > *q.before_ts_ms)
        continue;
      if (q.has_e2ee && !ev.encrypted)
        continue;
      if (q.has_media && !ev.attachment.has_value())
        continue;
      if (q.has_voice && (!ev.attachment || ev.attachment->waveform.empty()))
        continue;
      if (q.has_code && ev.body.find("```") == std::string::npos &&
          ev.body.find('`') == std::string::npos) {
        continue;
      }
      if (q.has_link && ev.body.find("http://") == std::string::npos &&
          ev.body.find("https://") == std::string::npos) {
        continue;
      }

      const std::string body_low = ascii_lower(ev.body);
      bool excluded = false;
      for (const auto &ex : q.excluded_terms) {
        if (!ex.empty() && body_low.find(ex) != std::string::npos) {
          excluded = true;
          break;
        }
      }
      if (excluded)
        continue;
      bool phrases_ok = true;
      for (const auto &ph : q.exact_phrases) {
        if (body_low.find(ph) == std::string::npos) {
          phrases_ok = false;
          break;
        }
      }
      if (!phrases_ok)
        continue;

      auto toks = tokenize_lower(ev.body);
      total_len += toks.size();
      std::set<std::string, std::less<>> uniq(toks.begin(), toks.end());
      for (const auto &u : uniq)
        ++df[u];
      docs.push_back({&ev, rid, body_low, std::move(toks)});
    }
  }

  if (docs.empty())
    return {};

  const double n_docs = static_cast<double>(docs.size());
  const double avgdl = std::max(1.0, static_cast<double>(total_len) / n_docs);

  std::vector<bm25_hit> hits;
  for (const auto &d : docs) {
    double score = 0.0;
    if (q.terms.empty()) {
      score = 1.0;  // Filter-only or exact-phrase query matched
    } else {
      const double dl = static_cast<double>(d.tokens.size());
      for (const auto &term : q.terms) {
        std::size_t tf_cnt = 0;
        for (const auto &t : d.tokens) {
          if (t == term)
            ++tf_cnt;
        }
        if (tf_cnt == 0u)
          continue;
        const double tf = static_cast<double>(tf_cnt);
        const double df_val = static_cast<double>(df.contains(term) ? df.at(term) : 0u);
        const double idf = std::log(((n_docs - df_val + 0.5) / (df_val + 0.5)) + 1.0);
        score += idf * ((tf * (k1 + 1.0)) / (tf + k1 * (1.0 - b + b * (dl / avgdl))));
      }
    }
    if (score <= 0.0)
      continue;
    std::string snip = d.ev->body;
    if (snip.size() > 120u)
      snip = snip.substr(0, 117u) + "...";
    hits.push_back({d.room_id, d.ev->id.value, d.ev->sender.value, std::move(snip),
                    d.ev->origin_server_ts, score});
  }

  std::ranges::sort(hits, [](const bm25_hit &a, const bm25_hit &b_item) {
    if (std::abs(a.score - b_item.score) > 1e-9)
      return a.score > b_item.score;
    return a.ts_ms > b_item.ts_ms;
  });
  if (hits.size() > limit)
    hits.resize(limit);
  return hits;
}

// Milestone 164: Multi-Room Local Analytics & Storage Quota LRU Cache GC.
struct store_analytics {
  std::size_t rooms = 0;
  std::size_t events = 0;
  std::size_t encrypted_events = 0;
  std::size_t media_events = 0;
  std::size_t voice_events = 0;
  std::size_t unique_senders = 0;
  std::uint64_t total_body_bytes = 0;
};

[[nodiscard]] inline store_analytics compute_store_analytics(const core::chat_store &store) {
  store_analytics a;
  a.rooms = store.rooms.size();
  std::set<std::string, std::less<>> senders;
  for (const auto &[_, list] : store.timelines) {
    for (const auto &ev : list) {
      ++a.events;
      a.total_body_bytes += ev.body.size();
      if (ev.encrypted)
        ++a.encrypted_events;
      if (ev.attachment) {
        ++a.media_events;
        if (!ev.attachment->waveform.empty())
          ++a.voice_events;
      }
      if (!ev.sender.value.empty())
        senders.insert(ev.sender.value);
    }
  }
  a.unique_senders = senders.size();
  return a;
}

struct cached_blob_entry {
  std::string key;
  std::string category = "media";  // media, wal, thumb, preview
  std::uint64_t size_bytes = 0;
  core::moment last_access_ms = 0;
  bool pinned = false;
};

struct quota_eviction_report {
  std::size_t evicted_count = 0;
  std::uint64_t bytes_freed = 0;
  std::uint64_t remaining_bytes = 0;
  std::uint64_t quota_bytes = 0;
};

class storage_quota_manager {
 public:
  explicit storage_quota_manager(std::uint64_t quota_bytes = 512ULL * 1024ULL * 1024ULL) noexcept
      : quota_bytes_(quota_bytes) {}

  void set_quota_bytes(std::uint64_t quota_bytes) noexcept {
    quota_bytes_ = std::max<std::uint64_t>(1024u, quota_bytes);
  }

  void put(std::string key, std::string category, std::uint64_t size_bytes, core::moment now_ms,
           bool pinned = false) {
    if (auto it = entries_.find(key); it != entries_.end()) {
      total_bytes_ -= it->second.size_bytes;
      entries_.erase(it);
    }
    total_bytes_ += size_bytes;
    entries_.insert_or_assign(
        key, cached_blob_entry{key, std::move(category), size_bytes, now_ms, pinned});
  }

  bool touch(std::string_view key, core::moment now_ms) {
    auto it = entries_.find(key);
    if (it == entries_.end())
      return false;
    it->second.last_access_ms = now_ms;
    return true;
  }

  [[nodiscard]] quota_eviction_report evict_lru_to_quota() {
    quota_eviction_report rep;
    rep.quota_bytes = quota_bytes_;
    if (total_bytes_ <= quota_bytes_) {
      rep.remaining_bytes = total_bytes_;
      return rep;
    }
    std::vector<std::string> candidates;
    for (const auto &[k, e] : entries_) {
      if (!e.pinned)
        candidates.push_back(k);
    }
    std::ranges::sort(candidates, [&](const std::string &a, const std::string &b) {
      const auto &ea = entries_.at(a);
      const auto &eb = entries_.at(b);
      if (ea.last_access_ms != eb.last_access_ms)
        return ea.last_access_ms < eb.last_access_ms;
      return ea.size_bytes > eb.size_bytes;
    });
    for (const auto &k : candidates) {
      if (total_bytes_ <= quota_bytes_)
        break;
      const auto it = entries_.find(k);
      if (it == entries_.end())
        continue;
      const std::uint64_t sz = it->second.size_bytes;
      total_bytes_ -= sz;
      entries_.erase(it);
      ++rep.evicted_count;
      rep.bytes_freed += sz;
      ++total_evictions_;
    }
    rep.remaining_bytes = total_bytes_;
    return rep;
  }

  [[nodiscard]] std::uint64_t quota_bytes() const noexcept { return quota_bytes_; }
  [[nodiscard]] std::uint64_t total_bytes() const noexcept { return total_bytes_; }
  [[nodiscard]] std::size_t entry_count() const noexcept { return entries_.size(); }
  [[nodiscard]] std::uint64_t total_evictions() const noexcept { return total_evictions_; }

  [[nodiscard]] std::string serialize_json(const core::chat_store &store) const {
    const auto a = compute_store_analytics(store);
    core::json::object root;
    root.insert_or_assign("quota_bytes",
                          core::json::value(static_cast<std::int64_t>(quota_bytes_)));
    root.insert_or_assign("cached_bytes",
                          core::json::value(static_cast<std::int64_t>(total_bytes_)));
    root.insert_or_assign("cached_entries",
                          core::json::value(static_cast<std::int64_t>(entries_.size())));
    root.insert_or_assign("total_evictions",
                          core::json::value(static_cast<std::int64_t>(total_evictions_)));
    root.insert_or_assign("rooms", core::json::value(static_cast<std::int64_t>(a.rooms)));
    root.insert_or_assign("events", core::json::value(static_cast<std::int64_t>(a.events)));
    root.insert_or_assign("encrypted_events",
                          core::json::value(static_cast<std::int64_t>(a.encrypted_events)));
    root.insert_or_assign("media_events",
                          core::json::value(static_cast<std::int64_t>(a.media_events)));
    root.insert_or_assign("unique_senders",
                          core::json::value(static_cast<std::int64_t>(a.unique_senders)));
    root.insert_or_assign("total_body_bytes",
                          core::json::value(static_cast<std::int64_t>(a.total_body_bytes)));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  std::uint64_t quota_bytes_;
  std::uint64_t total_bytes_ = 0;
  std::uint64_t total_evictions_ = 0;
  std::map<std::string, cached_blob_entry, std::less<>> entries_;
};

}  // namespace pchat::store::search

// ============================================================================
// M173 + M174: Pure C++26 Offline-First CRDT Multi-Device State Sync Engine
//              (HLC + LWW-Element-Map + Observed-Remove Set) & Zero-Knowledge
//              NIST SP 800-38D AES-256-GCM Sealed Delta Snapshots
// ============================================================================
export namespace pchat::store::crdt {

struct hlc_timestamp {
  std::int64_t wall_ms = 0;
  std::uint32_t logical = 0;
  std::string node_id;

  auto operator<=>(const hlc_timestamp &) const = default;
};

class hlc_clock {
 public:
  explicit hlc_clock(std::string node_id = "local") : node_id_(std::move(node_id)) {}

  [[nodiscard]] hlc_timestamp tick(std::int64_t physical_ms) {
    if (physical_ms > last_wall_ms_) {
      last_wall_ms_ = physical_ms;
      logical_ = 0;
    } else {
      ++logical_;
    }
    return {last_wall_ms_, logical_, node_id_};
  }

  [[nodiscard]] hlc_timestamp receive(const hlc_timestamp &remote, std::int64_t physical_ms) {
    const std::int64_t max_w = std::max({last_wall_ms_, remote.wall_ms, physical_ms});
    if (max_w == last_wall_ms_ && max_w == remote.wall_ms) {
      logical_ = std::max(logical_, remote.logical) + 1u;
    } else if (max_w == last_wall_ms_) {
      ++logical_;
    } else if (max_w == remote.wall_ms) {
      logical_ = remote.logical + 1u;
    } else {
      logical_ = 0;
    }
    last_wall_ms_ = max_w;
    return {last_wall_ms_, logical_, node_id_};
  }

  [[nodiscard]] const std::string &node_id() const noexcept { return node_id_; }
  [[nodiscard]] std::int64_t wall_ms() const noexcept { return last_wall_ms_; }
  [[nodiscard]] std::uint32_t logical() const noexcept { return logical_; }

 private:
  std::string node_id_;
  std::int64_t last_wall_ms_ = 0;
  std::uint32_t logical_ = 0;
};

struct lww_entry {
  std::string value;
  hlc_timestamp ts;
  bool tombstone = false;
  bool operator==(const lww_entry &) const = default;
};

class crdt_lww_map {
 public:
  void set(std::string key, std::string value, hlc_timestamp ts) {
    apply_entry(std::move(key), {std::move(value), std::move(ts), false});
  }

  void remove(std::string key, hlc_timestamp ts) {
    apply_entry(std::move(key), {{}, std::move(ts), true});
  }

  void apply_entry(std::string key, lww_entry entry) {
    const auto it = entries_.find(key);
    if (it == entries_.end() || it->second.ts < entry.ts)
      entries_[std::move(key)] = std::move(entry);
  }

  void merge(const crdt_lww_map &other) {
    for (const auto &[k, e] : other.entries_)
      apply_entry(k, e);
  }

  [[nodiscard]] std::optional<std::string> get(std::string_view key) const {
    const auto it = entries_.find(key);
    if (it == entries_.end() || it->second.tombstone)
      return std::nullopt;
    return it->second.value;
  }

  [[nodiscard]] std::map<std::string, std::string, std::less<>> active_entries() const {
    std::map<std::string, std::string, std::less<>> out;
    for (const auto &[k, e] : entries_)
      if (!e.tombstone)
        out[k] = e.value;
    return out;
  }

  [[nodiscard]] const std::map<std::string, lww_entry, std::less<>> &raw() const noexcept {
    return entries_;
  }

  [[nodiscard]] std::size_t active_size() const noexcept {
    std::size_t c = 0;
    for (const auto &[_, e] : entries_)
      if (!e.tombstone)
        ++c;
    return c;
  }

  bool operator==(const crdt_lww_map &) const = default;

 private:
  std::map<std::string, lww_entry, std::less<>> entries_;
};

// Observed-Remove Set (OR-Set) CRDT with Add-Wins semantics.
class crdt_or_set {
 public:
  void add(std::string element, std::string unique_tag) {
    if (element.empty() || unique_tag.empty())
      return;
    adds_[std::move(element)].insert(std::move(unique_tag));
  }

  void remove(std::string_view element) {
    const auto it = adds_.find(element);
    if (it == adds_.end())
      return;
    for (const auto &tag : it->second)
      removes_.insert(tag);
  }

  void merge(const crdt_or_set &other) {
    for (const auto &[elem, tags] : other.adds_)
      for (const auto &t : tags)
        adds_[elem].insert(t);
    for (const auto &rt : other.removes_)
      removes_.insert(rt);
  }

  [[nodiscard]] bool contains(std::string_view element) const {
    const auto it = adds_.find(element);
    if (it == adds_.end())
      return false;
    for (const auto &t : it->second)
      if (!removes_.contains(t))
        return true;
    return false;
  }

  [[nodiscard]] std::vector<std::string> elements() const {
    std::vector<std::string> out;
    for (const auto &[elem, tags] : adds_) {
      for (const auto &t : tags) {
        if (!removes_.contains(t)) {
          out.push_back(elem);
          break;
        }
      }
    }
    return out;
  }

  [[nodiscard]] std::size_t size() const noexcept {
    std::size_t c = 0;
    for (const auto &[_, tags] : adds_) {
      for (const auto &t : tags) {
        if (!removes_.contains(t)) {
          ++c;
          break;
        }
      }
    }
    return c;
  }

  [[nodiscard]] const std::map<std::string, std::set<std::string, std::less<>>, std::less<>> &
  raw_adds() const noexcept {
    return adds_;
  }
  [[nodiscard]] const std::set<std::string, std::less<>> &raw_removes() const noexcept {
    return removes_;
  }

  void insert_raw_remove(std::string tag) { removes_.insert(std::move(tag)); }

  bool operator==(const crdt_or_set &other) const { return elements() == other.elements(); }

 private:
  std::map<std::string, std::set<std::string, std::less<>>, std::less<>> adds_;
  std::set<std::string, std::less<>> removes_;
};

class device_state_crdt {
 public:
  explicit device_state_crdt(std::string node_id = "node-local") : clock_(std::move(node_id)) {}

  void pin_room(std::string room_id, std::int64_t now_ms) {
    pinned_rooms_.add(std::move(room_id), next_tag(now_ms));
  }
  void unpin_room(std::string_view room_id) { pinned_rooms_.remove(room_id); }

  void mute_room(std::string room_id, std::int64_t now_ms) {
    muted_rooms_.add(std::move(room_id), next_tag(now_ms));
  }
  void unmute_room(std::string_view room_id) { muted_rooms_.remove(room_id); }

  void add_radio_favorite(std::string station, std::int64_t now_ms) {
    radio_favorites_.add(std::move(station), next_tag(now_ms));
  }
  void remove_radio_favorite(std::string_view station) { radio_favorites_.remove(station); }

  void add_browser_bookmark(std::string url, std::int64_t now_ms) {
    browser_bookmarks_.add(std::move(url), next_tag(now_ms));
  }
  void remove_browser_bookmark(std::string_view url) { browser_bookmarks_.remove(url); }

  void set_pref(std::string key, std::string value, std::int64_t now_ms) {
    preferences_.set(std::move(key), std::move(value), clock_.tick(now_ms));
  }
  void delete_pref(std::string key, std::int64_t now_ms) {
    preferences_.remove(std::move(key), clock_.tick(now_ms));
  }

  void merge(const device_state_crdt &other, std::int64_t now_ms = 0) {
    pinned_rooms_.merge(other.pinned_rooms_);
    muted_rooms_.merge(other.muted_rooms_);
    radio_favorites_.merge(other.radio_favorites_);
    browser_bookmarks_.merge(other.browser_bookmarks_);
    preferences_.merge(other.preferences_);
    (void)clock_.receive({other.clock_.wall_ms(), other.clock_.logical(), other.clock_.node_id()},
                         now_ms);
  }

  [[nodiscard]] const crdt_or_set &pinned_rooms() const noexcept { return pinned_rooms_; }
  [[nodiscard]] const crdt_or_set &muted_rooms() const noexcept { return muted_rooms_; }
  [[nodiscard]] const crdt_or_set &radio_favorites() const noexcept { return radio_favorites_; }
  [[nodiscard]] const crdt_or_set &browser_bookmarks() const noexcept { return browser_bookmarks_; }
  [[nodiscard]] const crdt_lww_map &preferences() const noexcept { return preferences_; }
  [[nodiscard]] const std::string &node_id() const noexcept { return clock_.node_id(); }

  [[nodiscard]] std::string serialize_state_json() const {
    auto dump_or_set = [](const crdt_or_set &s) {
      core::json::object o;
      core::json::object adds_obj;
      for (const auto &[elem, tags] : s.raw_adds()) {
        core::json::array tarr;
        for (const auto &t : tags)
          tarr.emplace_back(t);
        adds_obj.insert_or_assign(elem, core::json::value(std::move(tarr)));
      }
      core::json::array rem_arr;
      for (const auto &rt : s.raw_removes())
        rem_arr.emplace_back(rt);
      o.insert_or_assign("adds", core::json::value(std::move(adds_obj)));
      o.insert_or_assign("removes", core::json::value(std::move(rem_arr)));
      return core::json::value(std::move(o));
    };

    core::json::object prefs_obj;
    for (const auto &[k, e] : preferences_.raw()) {
      core::json::object eo;
      eo.insert_or_assign("v", core::json::value(e.value));
      eo.insert_or_assign("w", core::json::value(e.ts.wall_ms));
      eo.insert_or_assign("l", core::json::value(static_cast<std::int64_t>(e.ts.logical)));
      eo.insert_or_assign("n", core::json::value(e.ts.node_id));
      eo.insert_or_assign("t", core::json::value(e.tombstone));
      prefs_obj.insert_or_assign(k, core::json::value(std::move(eo)));
    }

    core::json::object root;
    root.insert_or_assign("node_id", core::json::value(clock_.node_id()));
    root.insert_or_assign("pinned_rooms", dump_or_set(pinned_rooms_));
    root.insert_or_assign("muted_rooms", dump_or_set(muted_rooms_));
    root.insert_or_assign("radio_favorites", dump_or_set(radio_favorites_));
    root.insert_or_assign("browser_bookmarks", dump_or_set(browser_bookmarks_));
    root.insert_or_assign("preferences", core::json::value(std::move(prefs_obj)));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

  [[nodiscard]] bool merge_from_json(std::string_view raw_json, std::int64_t now_ms = 0) {
    const auto doc = core::json::parse(raw_json);
    if (!doc || !doc->is_object())
      return false;
    device_state_crdt remote(std::string(doc->string_at("node_id", "remote")));

    auto load_or_set = [&](std::string_view field, crdt_or_set &dst) {
      const auto *obj = doc->find(field);
      if (!obj || !obj->is_object())
        return;
      if (const auto *adds = obj->find("adds"); adds && adds->is_object()) {
        for (const auto &[elem, tval] : *adds->as_object()) {
          if (!tval.is_array())
            continue;
          for (const auto &t : *tval.as_array())
            if (t.is_string())
              dst.add(elem, std::string(t.as_string()));
        }
      }
      if (const auto *rems = obj->find("removes"); rems && rems->is_array()) {
        for (const auto &r : *rems->as_array())
          if (r.is_string())
            dst.insert_raw_remove(std::string(r.as_string()));
      }
    };

    load_or_set("pinned_rooms", remote.pinned_rooms_);
    load_or_set("muted_rooms", remote.muted_rooms_);
    load_or_set("radio_favorites", remote.radio_favorites_);
    load_or_set("browser_bookmarks", remote.browser_bookmarks_);

    if (const auto *prefs = doc->find("preferences"); prefs && prefs->is_object()) {
      for (const auto &[k, ev] : *prefs->as_object()) {
        if (!ev.is_object())
          continue;
        lww_entry e;
        e.value = std::string(ev.string_at("v", ""));
        e.ts.wall_ms = ev.int_at("w", 0);
        e.ts.logical = static_cast<std::uint32_t>(std::max<std::int64_t>(0, ev.int_at("l", 0)));
        e.ts.node_id = std::string(ev.string_at("n", ""));
        e.tombstone = ev.bool_at("t", false);
        remote.preferences_.apply_entry(k, std::move(e));
      }
    }

    merge(remote, now_ms);
    return true;
  }

  [[nodiscard]] bool logically_equal(const device_state_crdt &other) const {
    return pinned_rooms_ == other.pinned_rooms_ && muted_rooms_ == other.muted_rooms_ &&
           radio_favorites_ == other.radio_favorites_ &&
           browser_bookmarks_ == other.browser_bookmarks_ &&
           preferences_.active_entries() == other.preferences_.active_entries();
  }

 private:
  [[nodiscard]] std::string next_tag(std::int64_t now_ms) {
    const auto ts = clock_.tick(now_ms);
    return ts.node_id + ":" + std::to_string(ts.wall_ms) + ":" + std::to_string(ts.logical) + ":" +
           std::to_string(++tag_seq_);
  }

  hlc_clock clock_;
  std::uint64_t tag_seq_ = 0;
  crdt_or_set pinned_rooms_;
  crdt_or_set muted_rooms_;
  crdt_or_set radio_favorites_;
  crdt_or_set browser_bookmarks_;
  crdt_lww_map preferences_;
};

// M174: Zero-Knowledge AES-256-GCM Sealed CRDT Snapshot Envelope.
[[nodiscard]] inline std::string seal_crdt_snapshot(const device_state_crdt &state,
                                                    std::string_view recovery_key,
                                                    std::span<const std::uint8_t, 16> salt,
                                                    std::span<const std::uint8_t, 12> iv) {
  static constexpr std::string_view kAad = "pchat-crdt-zk-v1";
  const std::string plain = state.serialize_state_json();
  const auto key_bytes = std::span<const std::uint8_t>(
      reinterpret_cast<const std::uint8_t *>(recovery_key.data()), recovery_key.size());
  const auto info_bytes = std::span<const std::uint8_t>(
      reinterpret_cast<const std::uint8_t *>(kAad.data()), kAad.size());
  const auto dk = crypto::hkdf_sha256(salt, key_bytes, info_bytes, 32u);
  std::array<std::uint8_t, 32> aes_key{};
  std::copy_n(dk.begin(), 32u, aes_key.begin());

  const auto plain_bytes = std::span<const std::uint8_t>(
      reinterpret_cast<const std::uint8_t *>(plain.data()), plain.size());
  const auto ct_tag = crypto::aes256_gcm_encrypt(aes_key, iv, info_bytes, plain_bytes);
  crypto::secure_zero(aes_key);

  core::json::object env;
  env.insert_or_assign("v", core::json::value(static_cast<std::int64_t>(1)));
  env.insert_or_assign("alg", core::json::value(std::string("AES-256-GCM")));
  env.insert_or_assign("aad", core::json::value(std::string(kAad)));
  env.insert_or_assign("node_id", core::json::value(state.node_id()));
  env.insert_or_assign("salt_b64", core::json::value(crypto::base64_encode(salt, false)));
  env.insert_or_assign("iv_b64", core::json::value(crypto::base64_encode(iv, false)));
  env.insert_or_assign("ct_b64", core::json::value(crypto::base64_encode(ct_tag, false)));
  return core::json::dump_canonical(core::json::value(std::move(env)));
}

[[nodiscard]] inline std::optional<device_state_crdt> open_crdt_snapshot(
    std::string_view envelope_json, std::string_view recovery_key) {
  const auto doc = core::json::parse(envelope_json);
  if (!doc || !doc->is_object())
    return std::nullopt;
  if (doc->int_at("v", 0) != 1 || doc->string_at("alg", "") != "AES-256-GCM")
    return std::nullopt;
  const std::string_view aad = doc->string_at("aad", "");
  if (aad != "pchat-crdt-zk-v1")
    return std::nullopt;
  const auto salt = crypto::base64_decode(doc->string_at("salt_b64", ""));
  const auto iv = crypto::base64_decode(doc->string_at("iv_b64", ""));
  const auto ct_tag = crypto::base64_decode(doc->string_at("ct_b64", ""));
  if (!salt || salt->size() != 16u || !iv || iv->size() != 12u || !ct_tag || ct_tag->size() < 16u)
    return std::nullopt;

  const auto key_bytes = std::span<const std::uint8_t>(
      reinterpret_cast<const std::uint8_t *>(recovery_key.data()), recovery_key.size());
  const auto info_bytes = std::span<const std::uint8_t>(
      reinterpret_cast<const std::uint8_t *>(aad.data()), aad.size());
  const auto dk = crypto::hkdf_sha256(*salt, key_bytes, info_bytes, 32u);
  std::array<std::uint8_t, 32> aes_key{};
  std::copy_n(dk.begin(), 32u, aes_key.begin());
  std::array<std::uint8_t, 12> iv_arr{};
  std::copy_n(iv->begin(), 12u, iv_arr.begin());

  const auto plain = crypto::aes256_gcm_decrypt(aes_key, iv_arr, info_bytes, *ct_tag);
  crypto::secure_zero(aes_key);
  if (!plain)
    return std::nullopt;

  const std::string_view plain_sv(reinterpret_cast<const char *>(plain->data()), plain->size());
  device_state_crdt out(std::string(doc->string_at("node_id", "restored")));
  if (!out.merge_from_json(plain_sv, 0))
    return std::nullopt;
  return out;
}

}  // namespace pchat::store::crdt

// ============================================================================
// M188: Multi-Platform Chat History Migration Importer
//       (Auto-detects Slack JSON, Discord JSON & Telegram JSON exports and
//        normalizes messages into native Voyage `core::timeline_event` records)
// ============================================================================
export namespace pchat::store::migrate {

struct external_import_result {
  std::string source_format = "unknown";
  std::size_t imported_count = 0;
  std::size_t skipped_count = 0;
  std::vector<core::timeline_event> events;
};

[[nodiscard]] inline external_import_result import_external_chat_json(
    std::string_view raw_json, std::string_view target_room_id) {
  external_import_result res;
  const auto doc = core::json::parse(raw_json);
  if (!doc)
    return res;

  // 1. Slack export format: JSON array of message objects with "type":"message", "user", "text", "ts".
  if (doc->is_array()) {
    res.source_format = "slack";
    std::size_t seq = 0;
    for (const auto &item : *doc->as_array()) {
      if (!item.is_object() || item.string_at("type", "") != "message") {
        ++res.skipped_count;
        continue;
      }
      const std::string_view text = item.string_at("text", "");
      if (text.empty()) {
        ++res.skipped_count;
        continue;
      }
      core::timeline_event ev;
      ev.id = core::event_id{"$slack_" + std::to_string(++seq)};
      ev.room = core::room_id{std::string(target_room_id)};
      const std::string user(item.string_at("user", "slack_user"));
      ev.sender = core::user_id{"@" + user + ":slack.import"};
      ev.sender_display_name = user;
      ev.body = std::string(text);
      const std::string_view ts_sv = item.string_at("ts", "0");
      std::int64_t secs = 0;
      (void)std::from_chars(ts_sv.data(), ts_sv.data() + ts_sv.size(), secs);
      ev.origin_server_ts = secs * 1000;
      res.events.push_back(std::move(ev));
      ++res.imported_count;
    }
    return res;
  }

  if (!doc->is_object())
    return res;

  const auto *msgs = doc->find("messages");
  if (!msgs || !msgs->is_array())
    return res;

  // Distinguish Discord ("author":{"name":...}, "content") vs Telegram ("from", "text").
  bool looks_discord = false;
  for (const auto &m : *msgs->as_array()) {
    if (m.is_object() && (m.find("author") != nullptr || m.find("content") != nullptr)) {
      looks_discord = true;
      break;
    }
  }

  if (looks_discord) {
    res.source_format = "discord";
    std::size_t seq = 0;
    for (const auto &m : *msgs->as_array()) {
      if (!m.is_object()) {
        ++res.skipped_count;
        continue;
      }
      const std::string_view content = m.string_at("content", "");
      if (content.empty()) {
        ++res.skipped_count;
        continue;
      }
      std::string author = "discord_user";
      if (const auto *a = m.find("author"); a && a->is_object()) {
        const auto nm = a->string_at("name", "");
        if (!nm.empty())
          author = std::string(nm);
      }
      core::timeline_event ev;
      const std::string mid(m.string_at("id", std::to_string(++seq)));
      ev.id = core::event_id{"$discord_" + mid};
      ev.room = core::room_id{std::string(target_room_id)};
      ev.sender = core::user_id{"@" + author + ":discord.import"};
      ev.sender_display_name = author;
      ev.body = std::string(content);
      ev.origin_server_ts = m.int_at("timestamp_ms", static_cast<std::int64_t>(seq) * 1000);
      res.events.push_back(std::move(ev));
      ++res.imported_count;
    }
    return res;
  }

  // Telegram Desktop JSON export ("messages":[{"id":1,"from":"Alice","text":"hi" | [...]}]).
  res.source_format = "telegram";
  std::size_t seq = 0;
  for (const auto &m : *msgs->as_array()) {
    if (!m.is_object()) {
      ++res.skipped_count;
      continue;
    }
    std::string body;
    if (const auto *tv = m.find("text"); tv != nullptr) {
      if (tv->is_string()) {
        body = std::string(tv->as_string());
      } else if (tv->is_array()) {
        for (const auto &part : *tv->as_array()) {
          if (part.is_string())
            body += std::string(part.as_string());
          else if (part.is_object())
            body += std::string(part.string_at("text", ""));
        }
      }
    }
    if (body.empty()) {
      ++res.skipped_count;
      continue;
    }
    const std::string from(m.string_at("from", "telegram_user"));
    core::timeline_event ev;
    const auto tid = m.int_at("id", static_cast<std::int64_t>(++seq));
    ev.id = core::event_id{"$tg_" + std::to_string(tid)};
    ev.room = core::room_id{std::string(target_room_id)};
    ev.sender = core::user_id{"@" + from + ":telegram.import"};
    ev.sender_display_name = from;
    ev.body = std::move(body);
    ev.origin_server_ts = m.int_at("date_unixtime", static_cast<std::int64_t>(seq)) * 1000;
    res.events.push_back(std::move(ev));
    ++res.imported_count;
  }
  return res;
}

}  // namespace pchat::store::migrate
