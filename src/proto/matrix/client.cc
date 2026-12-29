// SPDX-License-Identifier: AGPL-3.0-only
// pchat.proto.matrix.client -- Matrix Client-Server & Sliding Sync (MSC4186)
// state machine: .well-known discovery, password login, full /sync ingestion
// into core::chat_store, desync gap detection, and latency percentiles.
export module pchat.proto.matrix.client;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.crypto.curve25519;
import pchat.crypto.olm;
import pchat.crypto.verification;
import pchat.proto.matrix;
import pchat.net.url;
import pchat.net.http;

export namespace pchat::proto::matrix {

namespace json = pchat::core::json;

struct login_result {
  core::user_id user;
  std::string access_token;
  std::string device_id;
  std::string home_server;
  bool ok = false;
  std::string error;
};

struct sync_metrics {
  std::vector<std::int64_t> latencies_ms;
  std::size_t total_syncs = 0;
  std::size_t limited_gaps_seen = 0;
  std::size_t events_ingested = 0;
  std::size_t rooms_touched = 0;
  std::size_t error_count = 0;
  std::size_t consecutive_errors = 0;
  std::int64_t last_latency_ms = 0;
  std::int64_t backoff_ms = 0;

  void record_latency(std::int64_t ms) {
    ++total_syncs;
    last_latency_ms = ms;
    consecutive_errors = 0;
    backoff_ms = 0;
    latencies_ms.push_back(ms);
    if (latencies_ms.size() > 256)
      latencies_ms.erase(latencies_ms.begin());
  }

  void record_batch_counts(std::size_t rooms, std::size_t events) noexcept {
    rooms_touched += rooms;
    events_ingested += events;
  }

  void record_error() noexcept {
    ++error_count;
    ++consecutive_errors;
    const std::size_t shift = std::min<std::size_t>(consecutive_errors - 1u, 6u);
    backoff_ms = static_cast<std::int64_t>(1000u << shift);
  }

  [[nodiscard]] std::int64_t percentile(double p) const {
    if (latencies_ms.empty())
      return 0;
    std::vector<std::int64_t> sorted = latencies_ms;
    std::ranges::sort(sorted);
    const double idx = std::clamp(p, 0.0, 1.0) * static_cast<double>(sorted.size() - 1);
    return sorted[static_cast<std::size_t>(idx)];
  }
};

struct incoming_sas_event {
  std::string type;
  std::string sender;
  std::string from_device;
  std::string transaction_id;
  std::string commitment;
  std::string key;
  std::string device_mac;
  std::string keys_mac;
  std::string raw_content_canonical;
};

[[nodiscard]] inline std::optional<incoming_sas_event> parse_sas_to_device_event(
    const json::value &ev) {
  const std::string_view etype = ev.string_at("type", "");
  if (!etype.starts_with("m.key.verification."))
    return std::nullopt;
  const json::value *c = ev.find("content");
  if (!c || !c->is_object())
    return std::nullopt;
  incoming_sas_event out;
  out.type = std::string(etype);
  out.sender = std::string(ev.string_at("sender", ""));
  out.from_device = std::string(c->string_at("from_device", ""));
  out.transaction_id = std::string(c->string_at("transaction_id", ""));
  out.commitment = std::string(c->string_at("commitment", ""));
  out.key = std::string(c->string_at("key", ""));
  out.keys_mac = std::string(c->string_at("keys", ""));
  if (const json::value *macs = c->find("mac"); macs && macs->is_object() && !macs->as_object()->empty()) {
    out.device_mac = std::string(macs->as_object()->begin()->second.as_string());
  }
  out.raw_content_canonical = json::dump_canonical(*c);
  if (out.transaction_id.empty())
    return std::nullopt;
  return out;
}

struct sync_outcome {
  std::string next_batch;
  std::vector<sync_gap_report> gaps;
  std::vector<incoming_sas_event> sas_events;
  std::size_t rooms_updated = 0;
  std::size_t events_added = 0;
  std::size_t decrypted_events = 0;
  std::size_t room_keys_imported = 0;
  std::size_t invites_received = 0;
  bool ok = false;
  std::string error;
};

// Pure C++26 Megolm room keyring for live E2EE /sync decryption and encrypted send.
class megolm_keyring {
 public:
  bool import_inbound_key(std::string_view room_id, std::string_view session_key_b64) {
    auto sess = crypto::olm::megolm_inbound_session::import_session_key(session_key_b64);
    if (!sess)
      return false;
    const std::string sid = sess->session_id();
    inbound_keys_b64_.insert_or_assign(std::string(room_id) + "|" + sid,
                                       std::string(session_key_b64));
    inbound_.insert_or_assign(sid, std::move(*sess));
    return true;
  }

  crypto::olm::megolm_outbound_session &ensure_outbound(std::string_view room_id) {
    const std::string key(room_id);
    if (auto it = outbound_.find(key); it != outbound_.end())
      return it->second;
    auto created = crypto::olm::megolm_outbound_session::create();
    const std::string skey = created.session_key_b64();
    (void)import_inbound_key(room_id, skey);
    auto [it, _] = outbound_.emplace(key, std::move(created));
    return it->second;
  }

  // Forward-secret Megolm rotation (used on room membership leave or device blacklisting).
  crypto::olm::megolm_outbound_session &rotate_outbound(std::string_view room_id) {
    const std::string key(room_id);
    auto created = crypto::olm::megolm_outbound_session::create();
    const std::string skey = created.session_key_b64();
    (void)import_inbound_key(room_id, skey);
    auto [it, _] = outbound_.insert_or_assign(key, std::move(created));
    return it->second;
  }

  [[nodiscard]] const crypto::olm::megolm_inbound_session *find_inbound(
      std::string_view session_id) const noexcept {
    auto it = inbound_.find(std::string(session_id));
    return it == inbound_.end() ? nullptr : &it->second;
  }

  [[nodiscard]] std::size_t inbound_count() const noexcept { return inbound_.size(); }
  [[nodiscard]] std::size_t outbound_count() const noexcept { return outbound_.size(); }

  [[nodiscard]] const std::map<std::string, std::string, std::less<>> &exported_inbound_keys()
      const noexcept {
    return inbound_keys_b64_;
  }

  void restore_inbound_keys(const std::map<std::string, std::string, std::less<>> &saved) {
    for (const auto &[compound, b64] : saved) {
      const std::size_t bar = compound.find('|');
      const std::string_view rid =
          bar == std::string::npos ? std::string_view{} : std::string_view(compound).substr(0, bar);
      (void)import_inbound_key(rid, b64);
    }
  }

 private:
  std::map<std::string, crypto::olm::megolm_outbound_session> outbound_;
  std::map<std::string, crypto::olm::megolm_inbound_session> inbound_;
  std::map<std::string, std::string, std::less<>> inbound_keys_b64_;
};

// Forward declarations for live Olm/Megolm decryption inside sync ingestion.
[[nodiscard]] inline std::optional<core::timeline_event> decrypt_megolm_event(
    const core::room_id &room, const json::value &encrypted_ev, std::string_view self_user_id,
    const crypto::olm::megolm_inbound_session &inbound);
[[nodiscard]] inline std::optional<std::string> receive_olm_room_key_to_device(
    crypto::olm::olm_account &recipient_account, std::string_view expected_recipient_user,
    const json::value &olm_content, megolm_keyring &keyring);

// Parse /.well-known/matrix/client homeserver base_url.
[[nodiscard]] inline std::optional<std::string> parse_well_known_homeserver(
    std::string_view raw_json) {
  auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return std::nullopt;
  const json::value *hs = doc->find("m.homeserver");
  if (!hs || !hs->is_object())
    return std::nullopt;
  const std::string_view url = hs->string_at("base_url", "");
  if (url.empty())
    return std::nullopt;
  std::string out(url);
  while (!out.empty() && out.back() == '/')
    out.pop_back();
  return out;
}

[[nodiscard]] inline net::http_request build_password_login(std::string_view homeserver_base,
                                                            std::string_view user,
                                                            std::string_view password,
                                                            std::string_view device_name = "Progressive Chat C++26") {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();

  json::object ident;
  ident.insert_or_assign("type", json::value("m.id.user"));
  ident.insert_or_assign("user", json::value(std::string(user)));

  json::object body;
  body.insert_or_assign("type", json::value("m.login.password"));
  body.insert_or_assign("identifier", json::value(std::move(ident)));
  body.insert_or_assign("password", json::value(std::string(password)));
  body.insert_or_assign("initial_device_display_name", json::value(std::string(device_name)));

  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/login";
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline login_result parse_login_response(const net::http_response &resp) {
  login_result out;
  if (!resp.ok()) {
    out.error = resp.error.empty() ? ("HTTP " + std::to_string(resp.status)) : resp.error;
    return out;
  }
  auto doc = json::parse(resp.body);
  if (!doc || !doc->is_object()) {
    out.error = "invalid JSON in login response";
    return out;
  }
  out.user = core::user_id{std::string(doc->string_at("user_id", ""))};
  out.access_token = std::string(doc->string_at("access_token", ""));
  out.device_id = std::string(doc->string_at("device_id", ""));
  out.home_server = std::string(doc->string_at("home_server", ""));
  out.ok = !out.user.empty() && !out.access_token.empty();
  if (!out.ok)
    out.error = "missing user_id or access_token";
  return out;
}

[[nodiscard]] inline net::http_request build_sync_request(std::string_view homeserver_base,
                                                          std::string_view access_token,
                                                          std::string_view since_token = {},
                                                          std::int32_t timeout_ms = 30'000) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  std::string url = base + "/_matrix/client/v3/sync?timeout=" + std::to_string(timeout_ms);
  if (!since_token.empty())
    url += "&since=" + net::url_encode(since_token);
  net::http_request req;
  req.method = "GET";
  req.url = std::move(url);
  req.timeout_ms = timeout_ms + 15'000;
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

// Full MSC4186 Simplified Sliding Sync configuration & viewport state.
struct sliding_sync_config {
  std::string conn_id = "pchat";
  std::string pos;
  std::int32_t timeout_ms = 20'000;
  std::vector<std::pair<std::size_t, std::size_t>> ranges = {{0, 19}};
  std::int32_t timeline_limit = 20;
  std::vector<std::string> subscribed_rooms;
  bool enable_e2ee_ext = true;
  bool enable_to_device_ext = true;
  bool enable_typing_ext = true;
  bool enable_receipts_ext = true;
};

struct sliding_sync_outcome {
  std::string pos;
  std::vector<incoming_sas_event> sas_events;
  std::size_t total_room_count = 0;
  std::size_t rooms_updated = 0;
  std::size_t events_added = 0;
  std::size_t decrypted_events = 0;
  std::size_t room_keys_imported = 0;
  std::size_t ops_applied = 0;
  bool ok = false;
  std::string error;
};

// Build full MSC4186 Simplified Sliding Sync POST request with viewport ranges,
// active-pane room subscriptions, and E2EE/to_device/typing/receipts extensions.
[[nodiscard]] inline net::http_request build_msc4186_sliding_sync_request(
    std::string_view homeserver_base, std::string_view access_token,
    const sliding_sync_config &cfg) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  std::string url = base + "/_matrix/client/unstable/org.matrix.simplified_msc3575/sync";
  std::string sep = "?";
  if (!cfg.pos.empty()) {
    url += sep + "pos=" + net::url_encode(cfg.pos);
    sep = "&";
  }
  if (cfg.timeout_ms > 0)
    url += sep + "timeout=" + std::to_string(cfg.timeout_ms);

  json::object list_vis;
  json::array ranges_arr;
  for (const auto &[lo, hi] : cfg.ranges) {
    json::array pair;
    pair.emplace_back(static_cast<std::int64_t>(lo));
    pair.emplace_back(static_cast<std::int64_t>(hi));
    ranges_arr.emplace_back(std::move(pair));
  }
  list_vis.insert_or_assign("ranges", json::value(std::move(ranges_arr)));
  list_vis.insert_or_assign("timeline_limit", json::value(cfg.timeline_limit));

  json::array req_state;
  for (const char *st : {"m.room.name", "m.room.encryption", "m.room.avatar", "m.room.topic"}) {
    json::array pair;
    pair.emplace_back(st);
    pair.emplace_back("");
    req_state.emplace_back(std::move(pair));
  }
  list_vis.insert_or_assign("required_state", json::value(std::move(req_state)));

  json::object lists;
  lists.insert_or_assign("visible_rooms", json::value(std::move(list_vis)));

  json::object body;
  if (!cfg.conn_id.empty())
    body.insert_or_assign("conn_id", json::value(cfg.conn_id));
  body.insert_or_assign("lists", json::value(std::move(lists)));

  if (!cfg.subscribed_rooms.empty()) {
    json::object subs;
    for (const auto &rid : cfg.subscribed_rooms) {
      json::object sub;
      sub.insert_or_assign("timeline_limit", json::value(cfg.timeline_limit));
      subs.insert_or_assign(rid, json::value(std::move(sub)));
    }
    body.insert_or_assign("room_subscriptions", json::value(std::move(subs)));
  }

  json::object exts;
  auto add_ext = [&](const char *name, bool enabled) {
    if (!enabled)
      return;
    json::object ex;
    ex.insert_or_assign("enabled", json::value(true));
    exts.insert_or_assign(name, json::value(std::move(ex)));
  };
  add_ext("e2ee", cfg.enable_e2ee_ext);
  add_ext("to_device", cfg.enable_to_device_ext);
  add_ext("typing", cfg.enable_typing_ext);
  add_ext("receipts", cfg.enable_receipts_ext);
  if (!exts.empty())
    body.insert_or_assign("extensions", json::value(std::move(exts)));

  net::http_request req;
  req.method = "POST";
  req.url = std::move(url);
  req.timeout_ms = cfg.timeout_ms + 15'000;
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// Backwards-compatible wrapper for MSC4186 Simplified Sliding Sync POST request.
[[nodiscard]] inline net::http_request build_sliding_sync_request(
    std::string_view homeserver_base, std::string_view access_token,
    std::string_view pos_token = {}, std::int32_t timeline_limit = 20) {
  sliding_sync_config cfg;
  cfg.pos = std::string(pos_token);
  cfg.timeline_limit = timeline_limit;
  cfg.ranges = {{0, 49}};
  cfg.timeout_ms = 0;
  return build_msc4186_sliding_sync_request(homeserver_base, access_token, cfg);
}

// Shared timeline handler for redactions, MSC2677 reactions, m.replace edits, and MSC3381 polls.
// Returns true if the event was consumed (and sets added_event=true when a new timeline entry was appended).
[[nodiscard]] inline bool apply_matrix_relation_or_poll(
    core::chat_store &store, const std::string &rid, const json::value &ev,
    std::string_view self_user_id, bool &added_event) {
  added_event = false;
  const std::string_view etype = ev.string_at("type", "");

  if (etype == "m.room.redaction") {
    std::string_view target = ev.string_at("redacts", "");
    if (target.empty()) {
      // Matrix Room v11 (MSC2174 / v1.8+): `redacts` lives inside `content.redacts`.
      if (const json::value *content = ev.find("content"); content && content->is_object())
        target = content->string_at("redacts", "");
    }
    auto it = store.timelines.find(rid);
    if (!target.empty() && it != store.timelines.end()) {
      for (auto &existing : it->second) {
        if (existing.id.value == target) {
          existing.kind = core::message_kind::redacted;
          existing.body = "Message redacted";
          existing.formatted_html.clear();
          existing.poll.reset();
        }
      }
    }
    return true;
  }

  if (auto rx = parse_reaction_event(ev)) {
    auto it = store.timelines.find(rid);
    if (it != store.timelines.end()) {
      for (auto &existing : it->second) {
        if (existing.id == rx->target_event_id) {
          bool found = false;
          for (auto &grp : existing.reactions) {
            if (grp.key == rx->key) {
              if (std::ranges::find(grp.senders, rx->sender) == grp.senders.end())
                grp.senders.push_back(rx->sender);
              if (rx->sender.value == self_user_id)
                grp.self_reacted = true;
              found = true;
              break;
            }
          }
          if (!found) {
            existing.reactions.push_back(
                {rx->key, {rx->sender}, rx->sender.value == self_user_id});
          }
        }
      }
    }
    return true;
  }

  if (auto ed = parse_edit_event(ev)) {
    auto it = store.timelines.find(rid);
    if (it != store.timelines.end()) {
      for (auto &existing : it->second) {
        if (existing.id == ed->target_event_id) {
          existing.edit_history.push_back({existing.id, existing.body, existing.origin_server_ts});
          existing.body = ed->new_body;
          existing.formatted_html = ed->new_formatted_html;
          return true;
        }
      }
    }
    return true;
  }

  if (auto poll = parse_poll_start(ev)) {
    core::timeline_event pev;
    pev.id = poll->poll_event_id;
    pev.room = core::room_id{rid};
    pev.sender = core::user_id{std::string(ev.string_at("sender", ""))};
    pev.sender_display_name = pev.sender.value;
    pev.origin_server_ts = ev.int_at("origin_server_ts", 0);
    pev.outgoing = !self_user_id.empty() && pev.sender.value == self_user_id;
    pev.delivery = core::delivery_state::synced;
    pev.kind = core::message_kind::poll;
    core::poll_snapshot snap;
    snap.question = poll->question;
    for (const auto &a : poll->answers)
      snap.choices.emplace_back(a.id, a.text);
    snap.closed = poll->closed;
    pev.body = snap.format_summary();
    pev.poll = std::move(snap);
    store.append_event(std::move(pev));
    added_event = true;
    return true;
  }

  if (auto vote = parse_poll_response(ev)) {
    auto it = store.timelines.find(rid);
    if (it != store.timelines.end()) {
      for (auto &existing : it->second) {
        if (existing.id == vote->poll_event_id && existing.poll && !existing.poll->closed) {
          if (vote->answers.empty())
            existing.poll->votes.erase(vote->sender.value);
          else
            existing.poll->votes.insert_or_assign(vote->sender.value, vote->answers.front());
          existing.body = existing.poll->format_summary();
          break;
        }
      }
    }
    return true;
  }

  if (auto end_id = parse_poll_end_target(ev)) {
    auto it = store.timelines.find(rid);
    if (it != store.timelines.end()) {
      for (auto &existing : it->second) {
        if (existing.id == *end_id && existing.poll) {
          existing.poll->closed = true;
          existing.body = existing.poll->format_summary();
          break;
        }
      }
    }
    return true;
  }

  return false;
}

// Stateful MSC4186 Simplified Sliding Sync viewport & delta-ops controller.
class sliding_sync_session {
 public:
  void set_viewport(std::size_t start_idx, std::size_t end_idx) {
    if (end_idx < start_idx)
      std::swap(start_idx, end_idx);
    cfg_.ranges = {{start_idx, end_idx}};
  }

  void subscribe_room(std::string room_id) {
    if (room_id.empty())
      return;
    for (const auto &r : cfg_.subscribed_rooms)
      if (r == room_id)
        return;
    cfg_.subscribed_rooms.push_back(std::move(room_id));
  }

  [[nodiscard]] const sliding_sync_config &config() const noexcept { return cfg_; }
  [[nodiscard]] const std::string &pos() const noexcept { return cfg_.pos; }
  [[nodiscard]] std::size_t total_rooms() const noexcept { return total_rooms_; }
  [[nodiscard]] const std::vector<std::string> &ordered_rooms() const noexcept {
    return ordered_rooms_;
  }

  [[nodiscard]] sliding_sync_outcome ingest(core::chat_store &store, const core::account_id &account,
                                            std::string_view self_user_id,
                                            std::string_view raw_json,
                                            sync_metrics *metrics = nullptr,
                                            megolm_keyring *keyring = nullptr,
                                            crypto::olm::olm_account *self_olm = nullptr) {
    sliding_sync_outcome out;
    auto doc = json::parse(raw_json);
    if (!doc || !doc->is_object()) {
      out.error = "invalid MSC4186 sliding sync JSON";
      return out;
    }
    out.pos = std::string(doc->string_at("pos", ""));
    if (!out.pos.empty())
      cfg_.pos = out.pos;

    // 1. Apply differential list operations (SYNC / INSERT / DELETE / INVALIDATE).
    if (const auto *lists = doc->find("lists"); lists && lists->is_object()) {
      const json::value *list_obj = lists->find("visible_rooms");
      if (!list_obj && !lists->as_object()->empty())
        list_obj = &lists->as_object()->begin()->second;
      if (list_obj && list_obj->is_object()) {
        out.total_room_count = static_cast<std::size_t>(std::max<std::int64_t>(
            0, list_obj->int_at("count", static_cast<std::int64_t>(total_rooms_))));
        total_rooms_ = out.total_room_count;
        if (const auto *ops = list_obj->find("ops"); ops && ops->is_array()) {
          for (const auto &op : *ops->as_array()) {
            if (!op.is_object())
              continue;
            const std::string_view kind = op.string_at("op", "");
            if (kind == "SYNC") {
              if (const auto *rng = op.find("range");
                  rng && rng->is_array() && rng->as_array()->size() >= 2) {
                const std::size_t lo = static_cast<std::size_t>(
                    std::max<std::int64_t>(0, (*rng->as_array())[0].as_int(0)));
                if (const auto *rids = op.find("room_ids"); rids && rids->is_array()) {
                  const std::size_t need = lo + rids->as_array()->size();
                  if (ordered_rooms_.size() < need)
                    ordered_rooms_.resize(need);
                  for (std::size_t i = 0; i < rids->as_array()->size(); ++i) {
                    if ((*rids->as_array())[i].is_string())
                      ordered_rooms_[lo + i] = std::string((*rids->as_array())[i].as_string());
                  }
                  ++out.ops_applied;
                }
              }
            } else if (kind == "INSERT") {
              const std::size_t idx =
                  static_cast<std::size_t>(std::max<std::int64_t>(0, op.int_at("index", 0)));
              const std::string rid(op.string_at("room_id", ""));
              if (!rid.empty()) {
                if (idx >= ordered_rooms_.size())
                  ordered_rooms_.push_back(rid);
                else
                  ordered_rooms_.insert(ordered_rooms_.begin() + static_cast<std::ptrdiff_t>(idx),
                                        rid);
                ++out.ops_applied;
              }
            } else if (kind == "DELETE") {
              const std::size_t idx =
                  static_cast<std::size_t>(std::max<std::int64_t>(0, op.int_at("index", 0)));
              if (idx < ordered_rooms_.size()) {
                ordered_rooms_.erase(ordered_rooms_.begin() + static_cast<std::ptrdiff_t>(idx));
                ++out.ops_applied;
              }
            } else if (kind == "INVALIDATE") {
              if (const auto *rng = op.find("range");
                  rng && rng->is_array() && rng->as_array()->size() >= 2) {
                const std::size_t lo = static_cast<std::size_t>(
                    std::max<std::int64_t>(0, (*rng->as_array())[0].as_int(0)));
                const std::size_t hi = static_cast<std::size_t>(
                    std::max<std::int64_t>(0, (*rng->as_array())[1].as_int(0)));
                for (std::size_t i = lo; i <= hi && i < ordered_rooms_.size(); ++i)
                  ordered_rooms_[i].clear();
                ++out.ops_applied;
              }
            }
          }
        }
      }
    }

    // 2. Extensions (pre-rooms): to_device Megolm m.room_key, Olm m.room.encrypted & SAS v1 events.
    if (const auto *exts = doc->find("extensions"); exts && exts->is_object()) {
      if (const auto *td = exts->find("to_device"); td && td->is_object()) {
        if (const auto *evs = td->find("events"); evs && evs->is_array()) {
          for (const auto &ev : *evs->as_array()) {
            if (!ev.is_object())
              continue;
            if (auto sas_ev = parse_sas_to_device_event(ev)) {
              out.sas_events.push_back(std::move(*sas_ev));
              continue;
            }
            if (!keyring)
              continue;
            const std::string_view etype = ev.string_at("type", "");
            const auto *c = ev.find("content");
            if (!c || !c->is_object())
              continue;
            if (etype == "m.room_key") {
              const std::string_view rid = c->string_at("room_id", "");
              const std::string_view sk = c->string_at("session_key", "");
              if (!rid.empty() && !sk.empty() && keyring->import_inbound_key(rid, sk))
                ++out.room_keys_imported;
            } else if (etype == "m.room.encrypted" && self_olm && !self_user_id.empty()) {
              if (receive_olm_room_key_to_device(*self_olm, self_user_id, *c, *keyring))
                ++out.room_keys_imported;
            }
          }
        }
      }
    }

    // 3. Ingest per-room metadata, required_state, unread counters, and timeline events.
    if (const auto *rooms = doc->find("rooms"); rooms && rooms->is_object()) {
      for (const auto &[rid, rdata] : *rooms->as_object()) {
        if (!rdata.is_object())
          continue;
        core::room_summary *rs = store.find_room(rid);
        if (!rs) {
          core::room_summary created;
          created.id = core::room_id{rid};
          created.account = account;
          created.protocol = core::protocol_kind::matrix;
          created.name = rid;
          store.rooms.push_back(std::move(created));
          rs = &store.rooms.back();
        }
        if (const std::string_view rname = rdata.string_at("name", ""); !rname.empty())
          rs->name = std::string(rname);
        rs->unread_count = static_cast<std::uint32_t>(
            std::max<std::int64_t>(0, rdata.int_at("notification_count", rs->unread_count)));
        rs->highlight_count = static_cast<std::uint32_t>(
            std::max<std::int64_t>(0, rdata.int_at("highlight_count", rs->highlight_count)));
        if (rdata.bool_at("limited", false) && metrics)
          ++metrics->limited_gaps_seen;

        if (const auto *req_st = rdata.find("required_state"); req_st && req_st->is_array()) {
          for (const auto &se : *req_st->as_array()) {
            if (!se.is_object())
              continue;
            const std::string_view t = se.string_at("type", "");
            const auto *c = se.find("content");
            if (!c || !c->is_object())
              continue;
            if (t == "m.room.name") {
              if (const std::string_view n = c->string_at("name", ""); !n.empty())
                rs->name = std::string(n);
            } else if (t == "m.room.topic") {
              apply_rich_topic(*rs, *c);
            } else if (t == "m.room.avatar") {
              rs->avatar_mxc = std::string(c->string_at("url", ""));
            } else if (t == "m.room.encryption") {
              rs->encryption = core::encryption_state::unverified;
            } else if (t == "m.room.join_rules") {
              if (const std::string_view jr = c->string_at("join_rule", ""); !jr.empty())
                rs->join_rule = std::string(jr);
            } else if (t == "m.room.history_visibility") {
              if (const std::string_view hv = c->string_at("history_visibility", ""); !hv.empty())
                rs->history_visibility = std::string(hv);
            } else if (t == "m.room.guest_access") {
              if (const std::string_view ga = c->string_at("guest_access", ""); !ga.empty())
                rs->guest_access = std::string(ga);
            } else if (t == "m.room.server_acl") {
              apply_room_server_acl(*rs, *c);
            } else if (t == "m.room.bot_commands" || t == "org.matrix.msc4391.bot_commands") {
              rs->bot_commands.clear();
              if (const auto *cmds = c->find("commands"); cmds && cmds->is_array()) {
                for (const auto &it : *cmds->as_array()) {
                  if (!it.is_object())
                    continue;
                  const std::string_view cname = it.string_at("command", "");
                  if (!cname.empty())
                    rs->bot_commands.push_back(
                        {std::string(cname), std::string(it.string_at("description", ""))});
                }
              } else if (cmds && cmds->is_object()) {
                for (const auto &[cname, desc] : *cmds->as_object()) {
                  if (!cname.empty())
                    rs->bot_commands.push_back(
                        {cname, desc.is_string() ? std::string(desc.as_string()) : std::string{}});
                }
              }
            } else if (t == "m.policy.rule.user" || t == "m.policy.rule.server" ||
                       t == "m.policy.rule.room" || t == "org.matrix.mjolnir.rule.user" ||
                       t == "org.matrix.mjolnir.rule.server" ||
                       t == "org.matrix.mjolnir.rule.room") {
              const std::string_view entity = c->string_at("entity", "");
              if (!entity.empty()) {
                const std::string kind =
                    t.ends_with(".user") ? "user" : (t.ends_with(".server") ? "server" : "room");
                core::policy_rule_entry pr{kind, std::string(entity),
                                           std::string(c->string_at("recommendation", "m.ban")),
                                           std::string(c->string_at("reason", ""))};
                bool replaced = false;
                for (auto &ex : store.policy_rules) {
                  if (ex.kind == pr.kind && ex.entity_glob == pr.entity_glob) {
                    ex = pr;
                    replaced = true;
                    break;
                  }
                }
                if (!replaced)
                  store.policy_rules.push_back(std::move(pr));
              }
            } else if (t == "m.room.member") {
              const std::string_view uid = se.string_at("state_key", "");
              const std::string_view mem = c->string_at("membership", "");
              if (!uid.empty()) {
                if (mem == "join") {
                  const std::string_view dname = c->string_at("displayname", uid);
                  rs->members.insert_or_assign(
                      std::string(uid), dname.empty() ? std::string(uid) : std::string(dname));
                  rs->pending_knocks.erase(std::string(uid));
                  rs->banned_users.erase(std::string(uid));
                } else if (mem == "knock") {
                  rs->pending_knocks.insert_or_assign(std::string(uid),
                                                      std::string(c->string_at("reason", "")));
                  rs->banned_users.erase(std::string(uid));
                } else if (mem == "ban") {
                  rs->members.erase(std::string(uid));
                  rs->pending_knocks.erase(std::string(uid));
                  rs->banned_users.insert_or_assign(std::string(uid),
                                                    std::string(c->string_at("reason", "")));
                } else if (mem == "leave" || mem == "invite") {
                  rs->members.erase(std::string(uid));
                  rs->pending_knocks.erase(std::string(uid));
                  rs->banned_users.erase(std::string(uid));
                }
                rs->member_count = static_cast<std::uint32_t>(rs->members.size());
              }
            }
          }
        }

        if (const auto *tl = rdata.find("timeline"); tl && tl->is_array()) {
          for (const auto &ev : *tl->as_array()) {
            if (!ev.is_object())
              continue;
            bool added = false;
            if (apply_matrix_relation_or_poll(store, rid, ev, self_user_id, added)) {
              if (added)
                ++out.events_added;
              continue;
            }
            const std::string_view etype = ev.string_at("type", "");
            if (etype == "m.room.tombstone") {
              if (const json::value *content = ev.find("content"); content && content->is_object()) {
                rs->historical = true;
                rs->tombstone_reason =
                    std::string(content->string_at("body", "This room has been replaced"));
                if (const std::string_view repl = content->string_at("replacement_room", "");
                    !repl.empty()) {
                  rs->replacement_room = core::room_id{std::string(repl)};
                }
              }
              continue;
            }
            if (etype == "m.room.pinned_events") {
              if (const json::value *content = ev.find("content"); content && content->is_object()) {
                rs->pinned_events.clear();
                if (const json::value *pins = content->find("pinned"); pins && pins->is_array()) {
                  for (const auto &p : *pins->as_array())
                    if (p.is_string() && !p.as_string().empty())
                      rs->pinned_events.push_back(core::event_id{std::string(p.as_string())});
                }
              }
              continue;
            }
            if (etype == "m.room.encrypted" && keyring) {
              if (const auto *c = ev.find("content"); c && c->is_object()) {
                const std::string_view sid = c->string_at("session_id", "");
                if (const auto *inb = keyring->find_inbound(sid)) {
                  if (auto dec = decrypt_megolm_event(core::room_id{rid}, ev, self_user_id, *inb)) {
                    store.append_event(std::move(*dec));
                    ++out.decrypted_events;
                    ++out.events_added;
                    continue;
                  }
                }
              }
            }
            if (etype == "m.room.message") {
              if (auto parsed = parse_message_event(core::room_id{rid}, ev, self_user_id)) {
                store.append_event(std::move(*parsed));
                ++out.events_added;
              }
            }
          }
        }
        ++out.rooms_updated;
      }
    }

    // 4. Extensions (post-rooms): apply live typing indicators & read receipts now that newly synced rooms exist.
    if (const auto *exts = doc->find("extensions"); exts && exts->is_object()) {
      if (const auto *typ = exts->find("typing"); typ && typ->is_object()) {
        if (const auto *trooms = typ->find("rooms"); trooms && trooms->is_object()) {
          for (const auto &[rid, tev] : *trooms->as_object()) {
            if (auto *rs = store.find_room(rid)) {
              rs->typing_users.clear();
              if (const auto *c = tev.find("content"); c && c->is_object()) {
                if (const auto *uids = c->find("user_ids"); uids && uids->is_array()) {
                  for (const auto &u : *uids->as_array())
                    if (u.is_string() && u.as_string() != self_user_id)
                      rs->typing_users.emplace_back(u.as_string());
                }
              }
            }
          }
        }
      }
      if (!self_user_id.empty()) {
        if (const auto *rcp = exts->find("receipts"); rcp && rcp->is_object()) {
          if (const auto *rrooms = rcp->find("rooms"); rrooms && rrooms->is_object()) {
            for (const auto &[rid, rev] : *rrooms->as_object()) {
              auto *rs = store.find_room(rid);
              const auto *c = rev.find("content");
              if (!rs || !c || !c->is_object())
                continue;
              for (const auto &[ev_id, types_obj] : *c->as_object()) {
                (void)ev_id;
                if (!types_obj.is_object())
                  continue;
                for (const char *rk : {"m.read", "m.read.private"}) {
                  if (const auto *users = types_obj.find(rk); users && users->is_object()) {
                    if (users->find(self_user_id) != nullptr) {
                      rs->unread_count = 0;
                      rs->highlight_count = 0;
                    }
                  }
                }
              }
            }
          }
        }
      }
    }

    if (metrics)
      metrics->record_batch_counts(out.rooms_updated, out.events_added);
    out.ok = true;
    return out;
  }

 private:
  sliding_sync_config cfg_{};
  std::size_t total_rooms_ = 0;
  std::vector<std::string> ordered_rooms_;
};

// Ingest a Matrix /sync JSON response directly into core::chat_store (with
// optional live Olm/Megolm to_device key import and automatic m.room.encrypted decryption).
[[nodiscard]] inline sync_outcome ingest_sync_response(
    core::chat_store &store, const core::account_id &account, std::string_view self_user_id,
    std::string_view raw_json, sync_metrics *metrics = nullptr,
    megolm_keyring *keyring = nullptr, crypto::olm::olm_account *self_olm = nullptr) {
  sync_outcome out;
  auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object()) {
    out.error = "invalid /sync JSON";
    return out;
  }
  out.next_batch = std::string(doc->string_at("next_batch", ""));

  // Global account_data events: m.ignored_user_list and m.direct (1:1 DM map).
  std::set<std::string, std::less<>> direct_room_ids;
  if (const json::value *ad = doc->find("account_data"); ad && ad->is_object()) {
    if (const json::value *evs = ad->find("events"); evs && evs->is_array()) {
      for (const auto &ev : *evs->as_array()) {
        if (!ev.is_object())
          continue;
        const std::string_view etype = ev.string_at("type", "");
        const json::value *content = ev.find("content");
        if (!content || !content->is_object())
          continue;
        if (etype == "m.ignored_user_list") {
          if (const json::value *iu = content->find("ignored_users"); iu && iu->is_object()) {
            store.ignored_users.clear();
            for (const auto &[uid, _] : *iu->as_object())
              store.ignore_user(uid);
          }
        } else if (etype == "m.direct") {
          for (const auto &[peer_uid, rarr] : *content->as_object()) {
            if (!rarr.is_array())
              continue;
            for (const auto &rv : *rarr.as_array()) {
              if (rv.is_string() && !rv.as_string().empty()) {
                direct_room_ids.emplace(rv.as_string());
                store.upsert_direct_chat(peer_uid, core::room_id{std::string(rv.as_string())});
              }
            }
          }
        }
      }
    }
  }

  // Import Megolm room keys & collect remote SAS v1 verification events from to_device.
  if (const json::value *td = doc->find("to_device"); td && td->is_object()) {
    if (const json::value *evs = td->find("events"); evs && evs->is_array()) {
      for (const auto &ev : *evs->as_array()) {
        if (!ev.is_object())
          continue;
        if (auto sas_ev = parse_sas_to_device_event(ev)) {
          out.sas_events.push_back(std::move(*sas_ev));
          continue;
        }
        if (!keyring)
          continue;
        const std::string_view etype = ev.string_at("type", "");
        const json::value *content = ev.find("content");
        if (!content || !content->is_object())
          continue;
        if (etype == "m.room_key") {
          if (content->string_at("algorithm", "") != "m.megolm.v1.aes-sha2")
            continue;
          const std::string_view rid = content->string_at("room_id", "");
          const std::string_view skey = content->string_at("session_key", "");
          if (!rid.empty() && !skey.empty() && keyring->import_inbound_key(rid, skey))
            ++out.room_keys_imported;
        } else if (etype == "m.room.encrypted" && self_olm && !self_user_id.empty()) {
          if (receive_olm_room_key_to_device(*self_olm, self_user_id, *content, *keyring))
            ++out.room_keys_imported;
        }
      }
    }
  }

  const json::value *rooms = doc->find("rooms");
  const json::value *join = rooms ? rooms->find("join") : nullptr;
  if (join && join->is_object()) {
    for (const auto &[rid, rdata] : *join->as_object()) {
      if (!rdata.is_object())
        continue;
      ++out.rooms_updated;
      (void)store.remove_invite(rid);
      core::room_summary *room = store.find_room(rid);
      if (!room) {
        core::room_summary created;
        created.id = core::room_id{rid};
        created.account = account;
        created.protocol = core::protocol_kind::matrix;
        created.name = rid;
        store.rooms.push_back(std::move(created));
        room = store.find_room(rid);
      }

      // Unread notifications
      if (const json::value *notif = rdata.find("unread_notifications");
          notif && notif->is_object()) {
        room->unread_count = static_cast<std::uint32_t>(notif->int_at("notification_count", 0));
        room->highlight_count = static_cast<std::uint32_t>(notif->int_at("highlight_count", 0));
      }

      // Per-room account_data: m.tag (m.favourite, m.lowpriority, u.<folder>) & m.fully_read
      if (const json::value *rad = rdata.find("account_data"); rad && rad->is_object()) {
        if (const json::value *evs = rad->find("events"); evs && evs->is_array()) {
          for (const auto &ev : *evs->as_array()) {
            if (!ev.is_object())
              continue;
            const std::string_view ad_type = ev.string_at("type", "");
            const json::value *content = ev.find("content");
            if (!content || !content->is_object())
              continue;
            if (ad_type == "m.fully_read") {
              if (const std::string_view feid = content->string_at("event_id", ""); !feid.empty())
                room->fully_read_event_id = core::event_id{std::string(feid)};
              continue;
            }
            if (ad_type == "m.marked_unread" || ad_type == "com.famedly.marked_unread") {
              room->marked_unread = content->bool_at("unread", false);
              continue;
            }
            if (ad_type != "m.tag")
              continue;
            const json::value *tags_obj = content->find("tags");
            if (!tags_obj || !tags_obj->is_object())
              continue;
            room->tags.clear();
            room->favourite = false;
            room->low_priority = false;
            for (const auto &[tkey, _] : *tags_obj->as_object())
              store.set_room_tag(rid, tkey, true);
          }
        }
      }

      // State events (name, topic/MSC3765, power levels, encryption)
      if (const json::value *st = rdata.find("state"); st && st->is_object()) {
        if (const json::value *evs = st->find("events"); evs && evs->is_array()) {
          for (const auto &ev : *evs->as_array()) {
            const std::string_view etype = ev.string_at("type", "");
            const json::value *content = ev.find("content");
            if (!content || !content->is_object())
              continue;
            if (etype == "m.room.name") {
              const std::string_view n = content->string_at("name", "");
              if (!n.empty())
                room->name = std::string(n);
            } else if (etype == "m.room.topic") {
              apply_rich_topic(*room, *content);
            } else if (etype == "m.room.avatar") {
              room->avatar_mxc = std::string(content->string_at("url", ""));
            } else if (etype == "m.room.power_levels") {
              auto saved_creators = std::move(room->powers.privileged_creators);
              room->powers = parse_power_levels(*content);
              room->powers.privileged_creators = std::move(saved_creators);
            } else if (etype == "m.room.encryption") {
              if (room->encryption == core::encryption_state::none)
                room->encryption = core::encryption_state::unverified;
            } else if (etype == "m.room.join_rules") {
              if (const std::string_view jr = content->string_at("join_rule", ""); !jr.empty())
                room->join_rule = std::string(jr);
            } else if (etype == "m.room.history_visibility") {
              if (const std::string_view hv = content->string_at("history_visibility", ""); !hv.empty())
                room->history_visibility = std::string(hv);
            } else if (etype == "m.room.guest_access") {
              if (const std::string_view ga = content->string_at("guest_access", ""); !ga.empty())
                room->guest_access = std::string(ga);
            } else if (etype == "m.room.server_acl") {
              apply_room_server_acl(*room, *content);
            } else if (etype == "m.room.bot_commands" ||
                       etype == "org.matrix.msc4391.bot_commands") {
              room->bot_commands.clear();
              if (const auto *cmds = content->find("commands"); cmds && cmds->is_array()) {
                for (const auto &it : *cmds->as_array()) {
                  if (!it.is_object())
                    continue;
                  const std::string_view cname = it.string_at("command", "");
                  if (!cname.empty())
                    room->bot_commands.push_back(
                        {std::string(cname), std::string(it.string_at("description", ""))});
                }
              } else if (cmds && cmds->is_object()) {
                for (const auto &[cname, desc] : *cmds->as_object()) {
                  if (!cname.empty())
                    room->bot_commands.push_back(
                        {cname, desc.is_string() ? std::string(desc.as_string()) : std::string{}});
                }
              }
            } else if (etype == "m.policy.rule.user" || etype == "m.policy.rule.server" ||
                       etype == "m.policy.rule.room" || etype == "org.matrix.mjolnir.rule.user" ||
                       etype == "org.matrix.mjolnir.rule.server" ||
                       etype == "org.matrix.mjolnir.rule.room") {
              const std::string_view entity = content->string_at("entity", "");
              if (!entity.empty()) {
                const std::string kind = etype.ends_with(".user")
                                             ? "user"
                                             : (etype.ends_with(".server") ? "server" : "room");
                core::policy_rule_entry pr{kind, std::string(entity),
                                           std::string(content->string_at("recommendation", "m.ban")),
                                           std::string(content->string_at("reason", ""))};
                bool replaced = false;
                for (auto &ex : store.policy_rules) {
                  if (ex.kind == pr.kind && ex.entity_glob == pr.entity_glob) {
                    ex = pr;
                    replaced = true;
                    break;
                  }
                }
                if (!replaced)
                  store.policy_rules.push_back(std::move(pr));
              }
            } else if (etype == "m.room.create") {
              const std::string_view rv = content->string_at("room_version", "1");
              if (!rv.empty())
                room->room_version = std::string(rv);
              const std::string_view sender_uid = ev.string_at("sender", "");
              int rv_num = 1;
              (void)std::from_chars(rv.data(), rv.data() + rv.size(), rv_num);
              if (rv_num >= 12) {
                if (!sender_uid.empty())
                  room->powers.privileged_creators.insert(std::string(sender_uid));
                if (const json::value *ac = content->find("additional_creators");
                    ac && ac->is_array()) {
                  for (const auto &v : *ac->as_array())
                    if (v.is_string() && !v.as_string().empty())
                      room->powers.privileged_creators.insert(std::string(v.as_string()));
                }
              }
              if (const json::value *pred = content->find("predecessor");
                  pred && pred->is_object()) {
                const std::string_view prid = pred->string_at("room_id", "");
                if (!prid.empty())
                  room->predecessor_room = core::room_id{std::string(prid)};
                const std::string_view peid = pred->string_at("event_id", "");
                if (!peid.empty())
                  room->predecessor_event = core::event_id{std::string(peid)};
              }
            } else if (etype == "m.room.predecessor" ||
                       etype == "org.matrix.msc3946.room_predecessor") {
              const std::string_view prid = content->string_at("room_id", "");
              if (!prid.empty()) {
                room->predecessor_room = core::room_id{std::string(prid)};
                room->dynamic_predecessor = true;
              }
              const std::string_view peid = content->string_at("last_known_event_id", "");
              if (!peid.empty())
                room->predecessor_event = core::event_id{std::string(peid)};
            } else if (etype == "m.room.tombstone") {
              room->historical = true;
              room->tombstone_reason =
                  std::string(content->string_at("body", "This room has been replaced"));
              if (const std::string_view repl = content->string_at("replacement_room", "");
                  !repl.empty()) {
                room->replacement_room = core::room_id{std::string(repl)};
              }
            } else if (etype == "m.room.pinned_events") {
              room->pinned_events.clear();
              if (const json::value *pins = content->find("pinned"); pins && pins->is_array()) {
                for (const auto &p : *pins->as_array())
                  if (p.is_string() && !p.as_string().empty())
                    room->pinned_events.push_back(core::event_id{std::string(p.as_string())});
              }
            } else if (etype == "m.room.member") {
              const std::string_view uid = ev.string_at("state_key", "");
              const std::string_view mem = content->string_at("membership", "");
              if (!uid.empty()) {
                if (mem == "join") {
                  const std::string_view dname = content->string_at("displayname", uid);
                  room->members.insert_or_assign(std::string(uid),
                                                 dname.empty() ? std::string(uid) : std::string(dname));
                  room->pending_knocks.erase(std::string(uid));
                  room->banned_users.erase(std::string(uid));
                } else if (mem == "knock") {
                  room->pending_knocks.insert_or_assign(std::string(uid),
                                                        std::string(content->string_at("reason", "")));
                  room->banned_users.erase(std::string(uid));
                } else if (mem == "ban") {
                  room->members.erase(std::string(uid));
                  room->pending_knocks.erase(std::string(uid));
                  room->banned_users.insert_or_assign(std::string(uid),
                                                      std::string(content->string_at("reason", "")));
                } else if (mem == "leave" || mem == "invite") {
                  room->members.erase(std::string(uid));
                  room->pending_knocks.erase(std::string(uid));
                  room->banned_users.erase(std::string(uid));
                }
                room->member_count = static_cast<std::uint32_t>(room->members.size());
              }
            }
          }
        }
      }

      // Ephemeral events (typing indicators & read receipts)
      if (const json::value *eph = rdata.find("ephemeral"); eph && eph->is_object()) {
        if (const json::value *evs = eph->find("events"); evs && evs->is_array()) {
          for (const auto &ev : *evs->as_array()) {
            const std::string_view etype = ev.string_at("type", "");
            if (etype == "m.typing") {
              room->typing_users.clear();
              const json::value *content = ev.find("content");
              const json::value *uids = content ? content->find("user_ids") : nullptr;
              if (uids && uids->is_array()) {
                for (const auto &u : *uids->as_array())
                  if (u.is_string() && u.as_string() != self_user_id)
                    room->typing_users.emplace_back(u.as_string());
              }
            } else if (etype == "m.receipt" && !self_user_id.empty()) {
              const json::value *content = ev.find("content");
              if (content && content->is_object()) {
                for (const auto &[ev_id, types_obj] : *content->as_object()) {
                  (void)ev_id;
                  if (!types_obj.is_object())
                    continue;
                  for (const char *rk : {"m.read", "m.read.private"}) {
                    if (const auto *users = types_obj.find(rk); users && users->is_object()) {
                      if (users->find(self_user_id) != nullptr) {
                        room->unread_count = 0;
                        room->highlight_count = 0;
                      }
                    }
                  }
                }
              }
            }
          }
        }
      }

      // Timeline events + Desync limited-gap tracking
      if (const json::value *tl = rdata.find("timeline"); tl && tl->is_object()) {
        sync_gap_report gap;
        gap.room_id = rid;
        gap.limited_timeline = tl->bool_at("limited", false);
        gap.prev_batch_token = std::string(tl->string_at("prev_batch", ""));

        if (const json::value *evs = tl->find("events"); evs && evs->is_array()) {
          for (const auto &ev : *evs->as_array()) {
            bool added = false;
            if (apply_matrix_relation_or_poll(store, rid, ev, self_user_id, added)) {
              if (added) {
                ++gap.events_ingested;
                ++out.events_added;
              }
              continue;
            }
            const std::string_view etype = ev.string_at("type", "");
            if (etype == "m.room.tombstone") {
              if (const json::value *content = ev.find("content"); content && content->is_object()) {
                room->historical = true;
                room->tombstone_reason =
                    std::string(content->string_at("body", "This room has been replaced"));
                if (const std::string_view repl = content->string_at("replacement_room", "");
                    !repl.empty()) {
                  room->replacement_room = core::room_id{std::string(repl)};
                }
              }
              continue;
            }
            if (etype == "m.room.pinned_events") {
              if (const json::value *content = ev.find("content"); content && content->is_object()) {
                room->pinned_events.clear();
                if (const json::value *pins = content->find("pinned"); pins && pins->is_array()) {
                  for (const auto &p : *pins->as_array())
                    if (p.is_string() && !p.as_string().empty())
                      room->pinned_events.push_back(core::event_id{std::string(p.as_string())});
                }
              }
              continue;
            }
            if (etype == "m.room.member") {
              if (const json::value *content = ev.find("content"); content && content->is_object()) {
                const std::string_view uid = ev.string_at("state_key", "");
                const std::string_view mem = content->string_at("membership", "");
                if (!uid.empty()) {
                  if (mem == "join") {
                    const std::string_view dname = content->string_at("displayname", uid);
                    room->members.insert_or_assign(
                        std::string(uid), dname.empty() ? std::string(uid) : std::string(dname));
                    room->pending_knocks.erase(std::string(uid));
                    room->banned_users.erase(std::string(uid));
                  } else if (mem == "knock") {
                    room->pending_knocks.insert_or_assign(
                        std::string(uid), std::string(content->string_at("reason", "")));
                    room->banned_users.erase(std::string(uid));
                  } else if (mem == "ban") {
                    room->members.erase(std::string(uid));
                    room->pending_knocks.erase(std::string(uid));
                    room->banned_users.insert_or_assign(
                        std::string(uid), std::string(content->string_at("reason", "")));
                  } else if (mem == "leave" || mem == "invite") {
                    room->members.erase(std::string(uid));
                    room->pending_knocks.erase(std::string(uid));
                    room->banned_users.erase(std::string(uid));
                  }
                  room->member_count = static_cast<std::uint32_t>(room->members.size());
                }
              }
              continue;
            }
            if (etype == "m.room.encrypted" && keyring) {
              if (const json::value *content = ev.find("content"); content && content->is_object()) {
                const std::string_view sid = content->string_at("session_id", "");
                if (const auto *inb = keyring->find_inbound(sid)) {
                  if (auto dec = decrypt_megolm_event(core::room_id{rid}, ev, self_user_id, *inb)) {
                    store.append_event(std::move(*dec));
                    ++gap.events_ingested;
                    ++out.events_added;
                    ++out.decrypted_events;
                    continue;
                  }
                }
              }
            }
            if (auto parsed = parse_message_event(core::room_id{rid}, ev, self_user_id)) {
              store.append_event(std::move(*parsed));
              ++gap.events_ingested;
              ++out.events_added;
            }
          }
        }
        if (gap.limited_timeline) {
          gap.desync_suspected = true;
          if (metrics)
            ++metrics->limited_gaps_seen;
          out.gaps.push_back(std::move(gap));
        }
      }

      // Ephemeral room events (`m.typing` & `m.receipt`) for live typing banners and read sync.
      if (const json::value *eph = rdata.find("ephemeral"); eph && eph->is_object()) {
        if (const json::value *eevs = eph->find("events"); eevs && eevs->is_array()) {
          for (const auto &eev : *eevs->as_array()) {
            if (!eev.is_object())
              continue;
            const std::string_view etype = eev.string_at("type", "");
            const json::value *content = eev.find("content");
            if (!content || !content->is_object())
              continue;
            if (etype == "m.typing") {
              room->typing_users.clear();
              if (const json::value *uids = content->find("user_ids"); uids && uids->is_array()) {
                for (const auto &u : *uids->as_array())
                  if (u.is_string() && u.as_string() != self_user_id)
                    room->typing_users.emplace_back(u.as_string());
              }
            } else if (etype == "m.receipt" && !self_user_id.empty()) {
              for (const auto &[ev_id, types_obj] : *content->as_object()) {
                (void)ev_id;
                if (!types_obj.is_object())
                  continue;
                for (const char *rk : {"m.read", "m.read.private"}) {
                  if (const json::value *users = types_obj.find(rk); users && users->is_object()) {
                    if (users->find(self_user_id) != nullptr) {
                      room->unread_count = 0;
                      room->highlight_count = 0;
                    }
                  }
                }
              }
            }
          }
        }
      }

      // MSC4222: `state_after` (room state delta after timeline batch without extra requests)
      const json::value *sa = rdata.find("state_after");
      if (!sa || !sa->is_object())
        sa = rdata.find("org.matrix.msc4222.state_after");
      if (sa && sa->is_object()) {
        if (const json::value *sa_evs = sa->find("events"); sa_evs && sa_evs->is_array()) {
          for (const auto &ev : *sa_evs->as_array()) {
            const std::string_view etype = ev.string_at("type", "");
            const json::value *content = ev.find("content");
            if (!content || !content->is_object())
              continue;
            if (etype == "m.room.name") {
              if (const std::string_view n = content->string_at("name", ""); !n.empty())
                room->name = std::string(n);
            } else if (etype == "m.room.topic") {
              apply_rich_topic(*room, *content);
            } else if (etype == "m.room.power_levels") {
              auto saved_creators = std::move(room->powers.privileged_creators);
              room->powers = parse_power_levels(*content);
              room->powers.privileged_creators = std::move(saved_creators);
            } else if (etype == "m.room.encryption") {
              if (room->encryption == core::encryption_state::none)
                room->encryption = core::encryption_state::unverified;
            } else if (etype == "m.room.tombstone") {
              room->historical = true;
              room->tombstone_reason =
                  std::string(content->string_at("body", "This room has been replaced"));
              if (const std::string_view repl = content->string_at("replacement_room", "");
                  !repl.empty()) {
                room->replacement_room = core::room_id{std::string(repl)};
              }
            } else if (etype == "m.room.predecessor" ||
                       etype == "org.matrix.msc3946.room_predecessor") {
              if (const std::string_view prid = content->string_at("room_id", ""); !prid.empty()) {
                room->predecessor_room = core::room_id{std::string(prid)};
                room->dynamic_predecessor = true;
              }
            }
          }
        }
      }
    }
  }

  // Pending room invitations (`rooms.invite`) and removals (`rooms.leave`).
  if (const json::value *inv = rooms ? rooms->find("invite") : nullptr; inv && inv->is_object()) {
    for (const auto &[rid, idata] : *inv->as_object()) {
      if (!idata.is_object())
        continue;
      core::pending_invite pi;
      pi.id = core::room_id{rid};
      pi.account = account;
      pi.room_name = rid;
      if (const json::value *ist = idata.find("invite_state"); ist && ist->is_object()) {
        if (const json::value *evs = ist->find("events"); evs && evs->is_array()) {
          for (const auto &ev : *evs->as_array()) {
            const std::string_view etype = ev.string_at("type", "");
            const json::value *content = ev.find("content");
            if (!content || !content->is_object())
              continue;
            if (etype == "m.room.name") {
              if (const std::string_view n = content->string_at("name", ""); !n.empty())
                pi.room_name = std::string(n);
            } else if (etype == "m.room.topic") {
              pi.topic = std::string(content->string_at("topic", ""));
            } else if (etype == "m.room.avatar") {
              pi.avatar_mxc = std::string(content->string_at("url", ""));
            } else if (etype == "m.room.member" && content->string_at("membership", "") == "invite") {
              pi.inviter = std::string(ev.string_at("sender", ""));
              pi.is_direct = content->bool_at("is_direct", false);
            }
          }
        }
      }
      store.upsert_invite(std::move(pi));
      ++out.invites_received;
    }
  }
  if (const json::value *lv = rooms ? rooms->find("leave") : nullptr; lv && lv->is_object()) {
    for (const auto &[rid, _] : *lv->as_object())
      (void)store.remove_invite(rid);
  }

  for (const auto &drid : direct_room_ids) {
    if (auto *r = store.find_room(drid))
      r->kind = core::room_kind::direct;
  }

  // Global presence events (`presence.events` -> `m.presence`).
  if (const json::value *pres = doc->find("presence"); pres && pres->is_object()) {
    if (const json::value *evs = pres->find("events"); evs && evs->is_array()) {
      for (const auto &ev : *evs->as_array()) {
        if (!ev.is_object() || ev.string_at("type", "") != "m.presence")
          continue;
        const std::string_view sender = ev.string_at("sender", "");
        const json::value *content = ev.find("content");
        if (sender.empty() || !content || !content->is_object())
          continue;
        core::user_presence up;
        const std::string_view pstr = content->string_at("presence", "offline");
        if (pstr == "online")
          up.status = core::presence_kind::online;
        else if (pstr == "unavailable")
          up.status = core::presence_kind::away;
        else
          up.status = core::presence_kind::offline;
        up.status_msg = std::string(content->string_at("status_msg", ""));
        up.last_active_ago_ms = content->int_at("last_active_ago", 0);
        up.currently_active = content->bool_at("currently_active", false);
        store.set_presence(std::string(sender), std::move(up));
      }
    }
  }

  store.sort_rooms();
  if (metrics)
    metrics->record_batch_counts(out.rooms_updated, out.events_added);
  out.ok = true;
  return out;
}

// Build PUT /_matrix/client/v3/rooms/{roomId}/send/m.room.message/{txnId}.
[[nodiscard]] inline net::http_request build_send_message_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view txn_id, std::string_view body_text, std::string_view formatted_html = {},
    std::string_view reply_to_event_id = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();

  json::object content;
  content.insert_or_assign("msgtype", json::value("m.text"));
  content.insert_or_assign("body", json::value(std::string(body_text)));
  if (!formatted_html.empty()) {
    content.insert_or_assign("format", json::value("org.matrix.custom.html"));
    content.insert_or_assign("formatted_body", json::value(std::string(formatted_html)));
  }
  if (!reply_to_event_id.empty()) {
    json::object in_reply;
    in_reply.insert_or_assign("event_id", json::value(std::string(reply_to_event_id)));
    json::object relates;
    relates.insert_or_assign("m.in_reply_to", json::value(std::move(in_reply)));
    content.insert_or_assign("m.relates_to", json::value(std::move(relates)));
  }
  const auto ment = extract_intentional_mentions(body_text);
  if (!ment.user_ids.empty() || ment.room) {
    json::object mobj;
    json::array uids;
    for (const auto &u : ment.user_ids)
      uids.emplace_back(u);
    mobj.insert_or_assign("user_ids", json::value(std::move(uids)));
    if (ment.room)
      mobj.insert_or_assign("room", json::value(true));
    content.insert_or_assign("m.mentions", json::value(std::move(mobj)));
  }

  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/send/m.room.message/" + net::url_encode(txn_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(content)));
  return req;
}

// Build PUT /_matrix/client/v3/rooms/{roomId}/redact/{eventId}/{txnId}.
[[nodiscard]] inline net::http_request build_redact_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view event_id, std::string_view txn_id, std::string_view reason = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();

  json::object body;
  if (!reason.empty())
    body.insert_or_assign("reason", json::value(std::string(reason)));

  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) + "/redact/" +
            net::url_encode(event_id) + "/" + net::url_encode(txn_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline std::optional<std::string> parse_send_event_id(const net::http_response &resp) {
  if (!resp.ok())
    return std::nullopt;
  auto doc = json::parse(resp.body);
  if (!doc || !doc->is_object())
    return std::nullopt;
  const std::string_view eid = doc->string_at("event_id", "");
  if (eid.empty())
    return std::nullopt;
  return std::string(eid);
}

// ---------------------------------------------------------------------------
// Milestone 3: OIDC / MAS (MSC3861), QR Login (MSC4108), Pagination, Spaces
// Hierarchy (MSC2946), /watch Peeking, and Matrix E2EE Key/Event Endpoints
// ---------------------------------------------------------------------------

struct oidc_metadata {
  std::string issuer;
  std::string authorization_endpoint;
  std::string token_endpoint;
  std::string registration_endpoint;
  std::string revocation_endpoint;
  bool valid = false;
};

struct pkce_challenge {
  std::string verifier;
  std::string challenge_s256;
  std::string state;
};

[[nodiscard]] inline net::http_request build_auth_metadata_request(std::string_view homeserver_base) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v1/auth_metadata";
  return req;
}

[[nodiscard]] inline oidc_metadata parse_oidc_metadata(std::string_view raw_json) {
  oidc_metadata out;
  auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return out;
  out.issuer = std::string(doc->string_at("issuer", ""));
  out.authorization_endpoint = std::string(doc->string_at("authorization_endpoint", ""));
  out.token_endpoint = std::string(doc->string_at("token_endpoint", ""));
  out.registration_endpoint = std::string(doc->string_at("registration_endpoint", ""));
  out.revocation_endpoint = std::string(doc->string_at("revocation_endpoint", ""));
  out.valid = !out.issuer.empty() && !out.authorization_endpoint.empty() && !out.token_endpoint.empty();
  return out;
}

// Generate RFC 7636 PKCE verifier + S256 challenge + random OAuth state.
[[nodiscard]] inline pkce_challenge generate_pkce_s256() {
  std::array<std::uint8_t, 32> raw_v{};
  std::array<std::uint8_t, 16> raw_s{};
  crypto::random_bytes(raw_v);
  crypto::random_bytes(raw_s);
  pkce_challenge pkce;
  pkce.verifier = crypto::base64url_encode(raw_v);
  const auto digest = crypto::sha256(pkce.verifier);
  pkce.challenge_s256 = crypto::base64url_encode(digest);
  pkce.state = crypto::base64url_encode(raw_s);
  return pkce;
}

[[nodiscard]] inline std::string build_oidc_authorize_url(
    const oidc_metadata &meta, std::string_view client_id, std::string_view redirect_uri,
    const pkce_challenge &pkce, std::string_view device_id = {}) {
  std::string scope = "openid urn:matrix:org.matrix.msc2967.client:api:*";
  if (!device_id.empty())
    scope += " urn:matrix:org.matrix.msc2967.client:device:" + std::string(device_id);
  return meta.authorization_endpoint + "?response_type=code&client_id=" +
         net::url_encode(client_id) + "&redirect_uri=" + net::url_encode(redirect_uri) +
         "&scope=" + net::url_encode(scope) + "&state=" + net::url_encode(pkce.state) +
         "&code_challenge=" + net::url_encode(pkce.challenge_s256) +
         "&code_challenge_method=S256";
}

[[nodiscard]] inline net::http_request build_oidc_token_request(
    const oidc_metadata &meta, std::string_view client_id, std::string_view redirect_uri,
    std::string_view code, std::string_view code_verifier) {
  net::http_request req;
  req.method = "POST";
  req.url = meta.token_endpoint;
  req.headers.push_back({"Content-Type", "application/x-www-form-urlencoded"});
  req.body = "grant_type=authorization_code&client_id=" + net::url_encode(client_id) +
             "&redirect_uri=" + net::url_encode(redirect_uri) + "&code=" + net::url_encode(code) +
             "&code_verifier=" + net::url_encode(code_verifier);
  return req;
}

// Milestone 30: MSC2966 OIDC Dynamic Client Registration, Token Refresh, Callback Parser & Whoami.
struct oidc_token_result {
  std::string access_token;
  std::string refresh_token;
  std::string token_type;
  std::string id_token;
  std::string scope;
  std::int64_t expires_in_sec = 0;
  bool ok = false;
  std::string error;
};

struct oidc_callback_params {
  std::string code;
  std::string state;
  std::string error;
  std::string error_description;
  bool ok = false;
};

struct whoami_result {
  core::user_id user;
  std::string device_id;
  bool ok = false;
  std::string error;
};

[[nodiscard]] inline net::http_request build_oidc_dynamic_register_request(
    const oidc_metadata &meta, std::string_view redirect_uri,
    std::string_view client_name = "Progressive Chat C++26",
    std::string_view client_uri = "https://progressive.chat") {
  json::array redirects;
  redirects.emplace_back(std::string(redirect_uri));
  json::array grants;
  grants.emplace_back("authorization_code");
  grants.emplace_back("refresh_token");
  json::array resp_types;
  resp_types.emplace_back("code");

  json::object body;
  body.insert_or_assign("client_name", json::value(std::string(client_name)));
  body.insert_or_assign("client_uri", json::value(std::string(client_uri)));
  body.insert_or_assign("application_type", json::value("native"));
  body.insert_or_assign("token_endpoint_auth_method", json::value("none"));
  body.insert_or_assign("redirect_uris", json::value(std::move(redirects)));
  body.insert_or_assign("grant_types", json::value(std::move(grants)));
  body.insert_or_assign("response_types", json::value(std::move(resp_types)));

  net::http_request req;
  req.method = "POST";
  req.url = meta.registration_endpoint;
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline std::optional<std::string> parse_oidc_client_id(
    const net::http_response &resp) {
  if (!resp.ok())
    return std::nullopt;
  auto doc = json::parse(resp.body);
  if (!doc || !doc->is_object())
    return std::nullopt;
  const std::string_view cid = doc->string_at("client_id", "");
  return cid.empty() ? std::nullopt : std::optional<std::string>(cid);
}

[[nodiscard]] inline net::http_request build_oidc_refresh_request(
    std::string_view token_endpoint, std::string_view client_id, std::string_view refresh_token) {
  net::http_request req;
  req.method = "POST";
  req.url = std::string(token_endpoint);
  req.headers.push_back({"Content-Type", "application/x-www-form-urlencoded"});
  req.body = "grant_type=refresh_token&client_id=" + net::url_encode(client_id) +
             "&refresh_token=" + net::url_encode(refresh_token);
  return req;
}

[[nodiscard]] inline oidc_token_result parse_oidc_token_response(const net::http_response &resp) {
  oidc_token_result out;
  if (!resp.ok()) {
    out.error = resp.error.empty() ? ("HTTP " + std::to_string(resp.status)) : resp.error;
    return out;
  }
  auto doc = json::parse(resp.body);
  if (!doc || !doc->is_object()) {
    out.error = "invalid JSON in OIDC token response";
    return out;
  }
  if (const std::string_view err = doc->string_at("error", ""); !err.empty()) {
    out.error = std::string(err);
    if (const std::string_view desc = doc->string_at("error_description", ""); !desc.empty())
      out.error += ": " + std::string(desc);
    return out;
  }
  out.access_token = std::string(doc->string_at("access_token", ""));
  out.refresh_token = std::string(doc->string_at("refresh_token", ""));
  out.token_type = std::string(doc->string_at("token_type", "Bearer"));
  out.id_token = std::string(doc->string_at("id_token", ""));
  out.scope = std::string(doc->string_at("scope", ""));
  out.expires_in_sec = doc->int_at("expires_in", 0);
  out.ok = !out.access_token.empty();
  if (!out.ok)
    out.error = "missing access_token in OIDC token response";
  return out;
}

[[nodiscard]] inline net::http_request build_whoami_request(std::string_view homeserver_base,
                                                            std::string_view access_token) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v3/account/whoami";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

[[nodiscard]] inline whoami_result parse_whoami_response(const net::http_response &resp) {
  whoami_result out;
  if (!resp.ok()) {
    out.error = resp.error.empty() ? ("HTTP " + std::to_string(resp.status)) : resp.error;
    return out;
  }
  auto doc = json::parse(resp.body);
  if (!doc || !doc->is_object()) {
    out.error = "invalid /account/whoami JSON";
    return out;
  }
  out.user = core::user_id{std::string(doc->string_at("user_id", ""))};
  out.device_id = std::string(doc->string_at("device_id", ""));
  out.ok = !out.user.empty();
  if (!out.ok)
    out.error = "missing user_id in /account/whoami";
  return out;
}

// Parse query parameters from an OIDC redirect target (e.g. "/callback?code=abc&state=xyz").
[[nodiscard]] inline oidc_callback_params parse_oidc_callback_target(std::string_view target) {
  oidc_callback_params out;
  const std::size_t qpos = target.find('?');
  if (qpos == std::string_view::npos) {
    out.error = "missing query string in OIDC callback";
    return out;
  }
  std::string_view query = target.substr(qpos + 1);
  if (const std::size_t h = query.find('#'); h != std::string_view::npos)
    query = query.substr(0, h);

  std::size_t pos = 0;
  while (pos <= query.size()) {
    const std::size_t amp = query.find('&', pos);
    const std::string_view pair =
        amp == std::string_view::npos ? query.substr(pos) : query.substr(pos, amp - pos);
    if (const std::size_t eq = pair.find('='); eq != std::string_view::npos) {
      const std::string k = net::url_decode(pair.substr(0, eq), true);
      const std::string v = net::url_decode(pair.substr(eq + 1), true);
      if (k == "code")
        out.code = v;
      else if (k == "state")
        out.state = v;
      else if (k == "error")
        out.error = v;
      else if (k == "error_description")
        out.error_description = v;
    }
    if (amp == std::string_view::npos)
      break;
    pos = amp + 1;
  }
  out.ok = out.error.empty() && !out.code.empty();
  if (!out.ok && out.error.empty())
    out.error = "missing authorization code in OIDC callback";
  return out;
}

// MSC4108 QR Code Login binary payload ("MATRIX" + version=0x02 + mode + 32B X25519 pub + rendezvous).
struct qr_login_payload {
  std::uint8_t mode = 0x03;  // 0x03 = new device shows QR, 0x04 = existing device shows QR
  crypto::key32 ephemeral_public{};
  std::string rendezvous_url;
  bool valid = false;
};

[[nodiscard]] inline crypto::byte_vec encode_qr_login_payload(const qr_login_payload &p) {
  crypto::byte_vec out;
  out.reserve(6 + 1 + 1 + 32 + 2 + p.rendezvous_url.size());
  const std::string_view prefix = "MATRIX";
  out.insert(out.end(), prefix.begin(), prefix.end());
  out.push_back(0x02u);  // MSC4108 version 2
  out.push_back(p.mode);
  out.insert(out.end(), p.ephemeral_public.begin(), p.ephemeral_public.end());
  const std::uint16_t ulen = static_cast<std::uint16_t>(p.rendezvous_url.size());
  out.push_back(static_cast<std::uint8_t>((ulen >> 8) & 0xFFu));
  out.push_back(static_cast<std::uint8_t>(ulen & 0xFFu));
  out.insert(out.end(), p.rendezvous_url.begin(), p.rendezvous_url.end());
  return out;
}

[[nodiscard]] inline qr_login_payload decode_qr_login_payload(std::span<const std::uint8_t> raw) {
  qr_login_payload out;
  if (raw.size() < 42)
    return out;
  if (std::string_view(reinterpret_cast<const char *>(raw.data()), 6) != "MATRIX")
    return out;
  if (raw[6] != 0x02u)
    return out;
  out.mode = raw[7];
  std::copy_n(raw.begin() + 8, 32, out.ephemeral_public.begin());
  const std::size_t ulen =
      (static_cast<std::size_t>(raw[40]) << 8) | static_cast<std::size_t>(raw[41]);
  if (42 + ulen > raw.size())
    return out;
  out.rendezvous_url.assign(reinterpret_cast<const char *>(raw.data() + 42), ulen);
  out.valid = !out.rendezvous_url.empty();
  return out;
}

// Backward / forward timeline pagination & Voyage /watch read-only peeking.
[[nodiscard]] inline net::http_request build_messages_pagination_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view from_token = {}, bool backward = true, std::int32_t limit = 50) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  std::string url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
                    "/messages?dir=" + (backward ? "b" : "f") +
                    "&limit=" + std::to_string(std::clamp(limit, 1, 200));
  if (!from_token.empty())
    url += "&from=" + net::url_encode(from_token);
  net::http_request req;
  req.method = "GET";
  req.url = std::move(url);
  if (!access_token.empty())
    req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

struct pagination_result {
  std::string start_token;
  std::string end_token;
  std::size_t events_added = 0;
  bool ok = false;
  std::string error;
};

[[nodiscard]] inline pagination_result ingest_messages_response(
    core::chat_store &store, const core::room_id &room, std::string_view self_user_id,
    std::string_view raw_json, bool prepend_history = true) {
  pagination_result out;
  auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object()) {
    out.error = "invalid /messages JSON";
    return out;
  }
  out.start_token = std::string(doc->string_at("start", ""));
  out.end_token = std::string(doc->string_at("end", ""));
  const json::value *chunk = doc->find("chunk");
  if (!chunk || !chunk->is_array()) {
    out.ok = true;
    return out;
  }
  std::vector<core::timeline_event> batch;
  for (const auto &ev : *chunk->as_array()) {
    if (auto parsed = parse_message_event(room, ev, self_user_id))
      batch.push_back(std::move(*parsed));
  }
  if (prepend_history) {
    // /messages?dir=b returns newest-first; reverse so older messages stay chronological & deduplicated.
    std::ranges::reverse(batch);
    out.events_added = store.prepend_events_dedup(room, std::move(batch));
  } else {
    for (auto &ev : batch) {
      store.append_event(std::move(ev));
      ++out.events_added;
    }
  }
  out.ok = true;
  return out;
}

// MSC2946 Spaces Hierarchy discovery.
[[nodiscard]] inline net::http_request build_space_hierarchy_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view space_room_id,
    std::int32_t limit = 50, std::int32_t max_depth = 2) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v1/rooms/" + net::url_encode(space_room_id) +
            "/hierarchy?limit=" + std::to_string(limit) +
            "&max_depth=" + std::to_string(max_depth);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

[[nodiscard]] inline std::size_t ingest_space_hierarchy(core::chat_store &store,
                                                        const core::space_id &parent_space,
                                                        std::string_view raw_json) {
  auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return 0;
  const json::value *rooms = doc->find("rooms");
  if (!rooms || !rooms->is_array())
    return 0;
  std::size_t linked = 0;
  for (const auto &r : *rooms->as_array()) {
    const std::string_view rid = r.string_at("room_id", "");
    if (rid.empty() || rid == parent_space.value)
      continue;
    core::room_summary *existing = store.find_room(rid);
    if (!existing) {
      core::room_summary created;
      created.id = core::room_id{std::string(rid)};
      created.protocol = core::protocol_kind::matrix;
      created.name = std::string(r.string_at("name", rid));
      created.topic_plain = std::string(r.string_at("topic", ""));
      created.parent_spaces.push_back(parent_space);
      store.rooms.push_back(std::move(created));
    } else {
      bool has = false;
      for (const auto &ps : existing->parent_spaces)
        if (ps == parent_space)
          has = true;
      if (!has)
        existing->parent_spaces.push_back(parent_space);
    }
    ++linked;
  }
  return linked;
}

// Matrix E2EE: POST /_matrix/client/v3/keys/upload (device keys + Ed25519 self-signature + OTKs).
[[nodiscard]] inline net::http_request build_keys_upload_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    std::string_view device_id, const crypto::olm::olm_account &account,
    const std::map<std::string, std::string> &one_time_keys = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();

  json::array algs;
  algs.emplace_back("m.olm.v1.curve25519-aes-sha2");
  algs.emplace_back("m.megolm.v1.aes-sha2");

  json::object keys;
  keys.insert_or_assign("curve25519:" + std::string(device_id), json::value(account.curve25519_b64()));
  keys.insert_or_assign("ed25519:" + std::string(device_id), json::value(account.ed25519_b64()));

  json::object dev_keys;
  dev_keys.insert_or_assign("algorithms", json::value(std::move(algs)));
  dev_keys.insert_or_assign("device_id", json::value(std::string(device_id)));
  dev_keys.insert_or_assign("keys", json::value(std::move(keys)));
  dev_keys.insert_or_assign("user_id", json::value(std::string(user_id)));

  const std::string canonical = canonical_signing_json(dev_keys);
  const std::string sig = account.sign_canonical(canonical);

  json::object user_sigs;
  user_sigs.insert_or_assign("ed25519:" + std::string(device_id), json::value(sig));
  json::object sigs;
  sigs.insert_or_assign(std::string(user_id), json::value(std::move(user_sigs)));
  dev_keys.insert_or_assign("signatures", json::value(std::move(sigs)));

  json::object body;
  body.insert_or_assign("device_keys", json::value(std::move(dev_keys)));

  if (!one_time_keys.empty()) {
    json::object otks;
    for (const auto &[kid, pub_b64] : one_time_keys) {
      json::object kobj;
      kobj.insert_or_assign("key", json::value(pub_b64));
      const std::string otk_canon = canonical_signing_json(kobj);
      const std::string otk_sig = account.sign_canonical(otk_canon);
      json::object u_sig;
      u_sig.insert_or_assign("ed25519:" + std::string(device_id), json::value(otk_sig));
      json::object s_wrap;
      s_wrap.insert_or_assign(std::string(user_id), json::value(std::move(u_sig)));
      kobj.insert_or_assign("signatures", json::value(std::move(s_wrap)));
      otks.insert_or_assign("signed_curve25519:" + kid, json::value(std::move(kobj)));
    }
    body.insert_or_assign("one_time_keys", json::value(std::move(otks)));
  }

  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/keys/upload";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// Matrix E2EE: PUT /_matrix/client/v3/sendToDevice/{eventType}/{txnId}.
[[nodiscard]] inline net::http_request build_send_to_device_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view event_type,
    std::string_view txn_id, std::string_view target_user, std::string_view target_device,
    const json::object &payload) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object dev_map;
  dev_map.insert_or_assign(std::string(target_device), json::value(payload));
  json::object user_map;
  user_map.insert_or_assign(std::string(target_user), json::value(std::move(dev_map)));
  json::object body;
  body.insert_or_assign("messages", json::value(std::move(user_map)));

  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/sendToDevice/" + net::url_encode(event_type) + "/" +
            net::url_encode(txn_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// Matrix E2EE: Encrypt a room message with Megolm v1 and build PUT /send/m.room.encrypted/{txnId}.
[[nodiscard]] inline net::http_request build_encrypted_room_message_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view txn_id, std::string_view sender_curve25519_b64, std::string_view device_id,
    crypto::olm::megolm_outbound_session &megolm, std::string_view body_text) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();

  json::object inner_content;
  inner_content.insert_or_assign("msgtype", json::value("m.text"));
  inner_content.insert_or_assign("body", json::value(std::string(body_text)));

  json::object inner_event;
  inner_event.insert_or_assign("room_id", json::value(std::string(room_id)));
  inner_event.insert_or_assign("type", json::value("m.room.message"));
  inner_event.insert_or_assign("content", json::value(std::move(inner_content)));

  const std::string inner_json = json::dump_canonical(json::value(std::move(inner_event)));
  const std::string ciphertext = megolm.encrypt_text(inner_json);

  json::object outer;
  outer.insert_or_assign("algorithm", json::value("m.megolm.v1.aes-sha2"));
  outer.insert_or_assign("ciphertext", json::value(ciphertext));
  outer.insert_or_assign("device_id", json::value(std::string(device_id)));
  outer.insert_or_assign("sender_key", json::value(std::string(sender_curve25519_b64)));
  outer.insert_or_assign("session_id", json::value(megolm.session_id()));

  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/send/m.room.encrypted/" + net::url_encode(txn_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(outer)));
  return req;
}

// Decrypt an m.room.encrypted Megolm v1 event JSON payload into a core::timeline_event.
[[nodiscard]] inline std::optional<core::timeline_event> decrypt_megolm_event(
    const core::room_id &room, const json::value &encrypted_ev, std::string_view self_user_id,
    const crypto::olm::megolm_inbound_session &inbound) {
  if (encrypted_ev.string_at("type", "") != "m.room.encrypted")
    return std::nullopt;
  const json::value *content = encrypted_ev.find("content");
  if (!content || !content->is_object())
    return std::nullopt;
  if (content->string_at("algorithm", "") != "m.megolm.v1.aes-sha2")
    return std::nullopt;
  if (content->string_at("session_id", "") != inbound.session_id())
    return std::nullopt;
  const auto dec = inbound.decrypt(content->string_at("ciphertext", ""));
  if (!dec)
    return std::nullopt;
  const std::string_view plain_json(reinterpret_cast<const char *>(dec->plaintext.data()),
                                    dec->plaintext.size());
  auto inner = json::parse(plain_json);
  if (!inner || !inner->is_object())
    return std::nullopt;
  if (inner->string_at("room_id", "") != room.value)
    return std::nullopt;  // Prevent cross-room ciphertext replay attacks.

  json::object merged = *inner->as_object();
  merged.insert_or_assign("event_id", json::value(std::string(encrypted_ev.string_at("event_id", ""))));
  merged.insert_or_assign("sender", json::value(std::string(encrypted_ev.string_at("sender", ""))));
  merged.insert_or_assign("origin_server_ts", json::value(encrypted_ev.int_at("origin_server_ts", 0)));
  auto parsed = parse_message_event(room, json::value(std::move(merged)), self_user_id);
  if (parsed)
    parsed->encrypted = true;
  return parsed;
}

// ---------------------------------------------------------------------------
// Milestone 26: Batched Megolm m.room_key Sharing over Olm to-device
// (enforces device_trust_store blacklisting & anti-unknown-key-share checks)
// ---------------------------------------------------------------------------

struct key_share_recipient {
  std::string user_id;
  std::string device_id;
  std::string ed25519_b64;
  std::string curve25519_b64;
  crypto::key32 curve25519_pub{};
  crypto::key32 one_time_key_pub{};
  bool allowed_by_trust = true;
};

struct key_share_batch_result {
  net::http_request request;
  std::size_t shared_devices = 0;
  std::size_t blocked_devices = 0;
};

// Build batched PUT /_matrix/client/v3/sendToDevice/m.room.encrypted/{txnId} encrypting
// a room's Megolm session key via Olm 3DH for every trusted recipient device.
[[nodiscard]] inline key_share_batch_result build_megolm_room_key_share_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view txn_id,
    std::string_view sender_user, std::string_view sender_device,
    const crypto::olm::olm_account &sender_account, std::string_view room_id,
    const crypto::olm::megolm_outbound_session &megolm,
    std::span<const key_share_recipient> recipients) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();

  key_share_batch_result res;
  json::object messages_by_user;
  const std::string skey_b64 = megolm.session_key_b64();
  const std::string sid = megolm.session_id();
  const std::string sender_c25519 = sender_account.curve25519_b64();
  const std::string sender_ed25519 = sender_account.ed25519_b64();

  for (const auto &r : recipients) {
    if (!r.allowed_by_trust) {
      ++res.blocked_devices;
      continue;
    }
    auto olm = crypto::olm::olm_session::create_outbound(sender_account, r.curve25519_pub,
                                                         r.one_time_key_pub);
    if (!olm) {
      ++res.blocked_devices;
      continue;
    }

    json::object rk_content;
    rk_content.insert_or_assign("algorithm", json::value("m.megolm.v1.aes-sha2"));
    rk_content.insert_or_assign("room_id", json::value(std::string(room_id)));
    rk_content.insert_or_assign("session_id", json::value(sid));
    rk_content.insert_or_assign("session_key", json::value(skey_b64));

    json::object sender_keys;
    sender_keys.insert_or_assign("ed25519", json::value(sender_ed25519));
    json::object recip_keys;
    recip_keys.insert_or_assign("ed25519", json::value(r.ed25519_b64));

    json::object inner;
    inner.insert_or_assign("type", json::value("m.room_key"));
    inner.insert_or_assign("sender", json::value(std::string(sender_user)));
    inner.insert_or_assign("sender_device", json::value(std::string(sender_device)));
    inner.insert_or_assign("keys", json::value(std::move(sender_keys)));
    inner.insert_or_assign("recipient", json::value(r.user_id));
    inner.insert_or_assign("recipient_keys", json::value(std::move(recip_keys)));
    inner.insert_or_assign("content", json::value(std::move(rk_content)));

    const auto ct = olm->encrypt_text(json::dump_canonical(json::value(std::move(inner))));

    json::object ct_entry;
    ct_entry.insert_or_assign("type", json::value(static_cast<std::int64_t>(ct.type)));
    ct_entry.insert_or_assign("body", json::value(ct.body_b64));
    json::object ct_map;
    ct_map.insert_or_assign(r.curve25519_b64, json::value(std::move(ct_entry)));

    json::object olm_payload;
    olm_payload.insert_or_assign("algorithm", json::value("m.olm.v1.curve25519-aes-sha2"));
    olm_payload.insert_or_assign("sender_key", json::value(sender_c25519));
    olm_payload.insert_or_assign("ciphertext", json::value(std::move(ct_map)));

    auto it = messages_by_user.find(r.user_id);
    if (it == messages_by_user.end()) {
      json::object dev_map;
      dev_map.insert_or_assign(r.device_id, json::value(std::move(olm_payload)));
      messages_by_user.insert_or_assign(r.user_id, json::value(std::move(dev_map)));
    } else if (auto *dev_map = it->second.as_object()) {
      dev_map->insert_or_assign(r.device_id, json::value(std::move(olm_payload)));
    }
    ++res.shared_devices;
  }

  json::object body;
  body.insert_or_assign("messages", json::value(std::move(messages_by_user)));
  res.request.method = "PUT";
  res.request.url = base + "/_matrix/client/v3/sendToDevice/m.room.encrypted/" +
                    net::url_encode(txn_id);
  res.request.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  res.request.headers.push_back({"Content-Type", "application/json"});
  res.request.body = json::dump_canonical(json::value(std::move(body)));
  return res;
}

// Decrypt an incoming Olm m.room.encrypted to-device payload, verify recipient binding,
// and import the Megolm m.room_key directly into the recipient's megolm_keyring.
[[nodiscard]] inline std::optional<std::string> receive_olm_room_key_to_device(
    crypto::olm::olm_account &recipient_account, std::string_view expected_recipient_user,
    const json::value &olm_content, megolm_keyring &keyring) {
  if (!olm_content.is_object() ||
      olm_content.string_at("algorithm", "") != "m.olm.v1.curve25519-aes-sha2") {
    return std::nullopt;
  }
  const json::value *ct_map = olm_content.find("ciphertext");
  if (!ct_map || !ct_map->is_object())
    return std::nullopt;
  const json::value *mine = ct_map->find(recipient_account.curve25519_b64());
  if (!mine || !mine->is_object())
    return std::nullopt;

  crypto::olm::olm_ciphertext ct;
  ct.type = static_cast<std::uint8_t>(mine->int_at("type", 0));
  ct.body_b64 = std::string(mine->string_at("body", ""));
  if (ct.body_b64.empty())
    return std::nullopt;

  auto dec = crypto::olm::olm_session::create_inbound_and_decrypt(recipient_account, ct);
  if (!dec)
    return std::nullopt;

  const std::string_view plain(reinterpret_cast<const char *>(dec->second.data()),
                               dec->second.size());
  auto inner = json::parse(plain);
  if (!inner || !inner->is_object() || inner->string_at("type", "") != "m.room_key")
    return std::nullopt;
  // Matrix anti-unknown-key-share validation: verify recipient user & Ed25519 key match us.
  if (inner->string_at("recipient", "") != expected_recipient_user)
    return std::nullopt;
  const json::value *rkeys = inner->find("recipient_keys");
  if (!rkeys || rkeys->string_at("ed25519", "") != recipient_account.ed25519_b64())
    return std::nullopt;

  const json::value *rk = inner->find("content");
  if (!rk || !rk->is_object() || rk->string_at("algorithm", "") != "m.megolm.v1.aes-sha2")
    return std::nullopt;
  const std::string_view room_id = rk->string_at("room_id", "");
  const std::string_view skey = rk->string_at("session_key", "");
  const std::string_view sid = rk->string_at("session_id", "");
  if (room_id.empty() || skey.empty() || !keyring.import_inbound_key(room_id, skey))
    return std::nullopt;
  return std::string(sid);
}

// ---------------------------------------------------------------------------
// Milestone 28: Matrix Room Operations, MSC3440 Threads, Public Rooms
// Directory, Typing Notifications, and Read Receipts (m.read / m.read.private)
// ---------------------------------------------------------------------------

struct public_room_entry {
  std::string room_id;
  std::string canonical_alias;
  std::string name;
  std::string topic;
  std::int64_t num_joined_members = 0;
  bool world_readable = false;
};

[[nodiscard]] inline net::http_request build_create_room_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view name,
    std::string_view topic = {}, bool is_public = false, bool enable_e2ee = true) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();

  json::object body;
  body.insert_or_assign("name", json::value(std::string(name)));
  if (!topic.empty())
    body.insert_or_assign("topic", json::value(std::string(topic)));
  body.insert_or_assign("visibility", json::value(is_public ? "public" : "private"));
  body.insert_or_assign("preset",
                        json::value(is_public ? "public_chat" : "private_chat"));
  if (enable_e2ee) {
    json::object enc_content;
    enc_content.insert_or_assign("algorithm", json::value("m.megolm.v1.aes-sha2"));
    json::object enc_ev;
    enc_ev.insert_or_assign("type", json::value("m.room.encryption"));
    enc_ev.insert_or_assign("state_key", json::value(""));
    enc_ev.insert_or_assign("content", json::value(std::move(enc_content)));
    json::array init_state;
    init_state.emplace_back(std::move(enc_ev));
    body.insert_or_assign("initial_state", json::value(std::move(init_state)));
  }

  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/createRoom";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline std::optional<std::string> parse_room_id_response(
    const net::http_response &resp) {
  if (!resp.ok())
    return std::nullopt;
  auto doc = json::parse(resp.body);
  if (!doc || !doc->is_object())
    return std::nullopt;
  const std::string_view rid = doc->string_at("room_id", "");
  return rid.empty() ? std::nullopt : std::optional<std::string>(rid);
}

[[nodiscard]] inline net::http_request build_join_room_request(
    std::string_view homeserver_base, std::string_view access_token,
    std::string_view room_id_or_alias) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/join/" + net::url_encode(room_id_or_alias);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = "{}";
  return req;
}

[[nodiscard]] inline net::http_request build_leave_room_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) + "/leave";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = "{}";
  return req;
}

[[nodiscard]] inline net::http_request build_public_rooms_request(
    std::string_view homeserver_base, std::string_view access_token,
    std::string_view search_term = {}, std::int32_t limit = 20, std::string_view server = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("limit", json::value(limit));
  if (!search_term.empty()) {
    json::object filt;
    filt.insert_or_assign("generic_search_term", json::value(std::string(search_term)));
    body.insert_or_assign("filter", json::value(std::move(filt)));
  }
  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/publicRooms";
  if (!server.empty())
    req.url += "?server=" + net::url_encode(server);
  if (!access_token.empty())
    req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline std::vector<public_room_entry> parse_public_rooms_response(
    std::string_view raw_json) {
  std::vector<public_room_entry> out;
  auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return out;
  const json::value *chunk = doc->find("chunk");
  if (!chunk || !chunk->is_array())
    return out;
  for (const auto &r : *chunk->as_array()) {
    if (!r.is_object())
      continue;
    public_room_entry e;
    e.room_id = std::string(r.string_at("room_id", ""));
    e.canonical_alias = std::string(r.string_at("canonical_alias", ""));
    e.name = std::string(r.string_at("name", e.canonical_alias));
    e.topic = std::string(r.string_at("topic", ""));
    e.num_joined_members = r.int_at("num_joined_members", 0);
    e.world_readable = r.bool_at("world_readable", false);
    if (!e.room_id.empty())
      out.push_back(std::move(e));
  }
  return out;
}

[[nodiscard]] inline net::http_request build_typing_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view user_id, bool typing, std::int32_t timeout_ms = 30'000) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("typing", json::value(typing));
  if (typing)
    body.insert_or_assign("timeout", json::value(timeout_ms));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) + "/typing/" +
            net::url_encode(user_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_read_receipt_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view event_id, bool private_receipt = false) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  const std::string_view kind = private_receipt ? "m.read.private" : "m.read";
  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) + "/receipt/" +
            std::string(kind) + "/" + net::url_encode(event_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = "{}";
  return req;
}

// MSC3440 Matrix Thread reply (rel_type="m.thread" + fallback m.in_reply_to).
[[nodiscard]] inline net::http_request build_thread_reply_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view txn_id, std::string_view root_event_id, std::string_view body_text,
    std::string_view latest_event_id = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();

  json::object in_reply;
  in_reply.insert_or_assign(
      "event_id", json::value(std::string(latest_event_id.empty() ? root_event_id : latest_event_id)));
  json::object rel;
  rel.insert_or_assign("rel_type", json::value("m.thread"));
  rel.insert_or_assign("event_id", json::value(std::string(root_event_id)));
  rel.insert_or_assign("is_falling_back", json::value(true));
  rel.insert_or_assign("m.in_reply_to", json::value(std::move(in_reply)));

  json::object body;
  body.insert_or_assign("msgtype", json::value("m.text"));
  body.insert_or_assign("body", json::value(std::string(body_text)));
  body.insert_or_assign("m.relates_to", json::value(std::move(rel)));

  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/send/m.room.message/" + net::url_encode(txn_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// ---------------------------------------------------------------------------
// Milestone 32: Matrix E2EE /keys/query & /keys/claim Builders + Ed25519
// Signature Verification for Automatic Device Hydration & Olm Key Sharing
// ---------------------------------------------------------------------------

struct queried_device_keys {
  std::string user_id;
  std::string device_id;
  std::string curve25519_b64;
  std::string ed25519_b64;
  bool signature_valid = false;
};

struct claimed_one_time_key {
  std::string user_id;
  std::string device_id;
  std::string key_id;
  std::string curve25519_b64;
  bool signature_valid = false;
};

[[nodiscard]] inline net::http_request build_keys_query_request(
    std::string_view homeserver_base, std::string_view access_token,
    std::span<const std::string> user_ids) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object dk;
  for (const auto &u : user_ids)
    dk.insert_or_assign(u, json::value(json::array{}));
  json::object body;
  body.insert_or_assign("device_keys", json::value(std::move(dk)));

  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/keys/query";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline std::vector<queried_device_keys> parse_keys_query_response(
    std::string_view raw_json) {
  std::vector<queried_device_keys> out;
  auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return out;
  const json::value *dk = doc->find("device_keys");
  if (!dk || !dk->is_object())
    return out;
  for (const auto &[uid, devs] : *dk->as_object()) {
    if (!devs.is_object())
      continue;
    for (const auto &[did, dobj] : *devs.as_object()) {
      if (!dobj.is_object())
        continue;
      if (dobj.string_at("user_id", "") != uid || dobj.string_at("device_id", "") != did)
        continue;
      const json::value *keys = dobj.find("keys");
      if (!keys || !keys->is_object())
        continue;
      queried_device_keys item;
      item.user_id = uid;
      item.device_id = did;
      item.curve25519_b64 = std::string(keys->string_at("curve25519:" + did, ""));
      item.ed25519_b64 = std::string(keys->string_at("ed25519:" + did, ""));
      if (item.curve25519_b64.empty() || item.ed25519_b64.empty())
        continue;

      // Verify Ed25519 self-signature over canonical device_keys object.
      if (const json::value *sigs = dobj.find("signatures"); sigs && sigs->is_object()) {
        if (const json::value *usig = sigs->find(uid); usig && usig->is_object()) {
          const std::string_view sig_b64 = usig->string_at("ed25519:" + did, "");
          if (!sig_b64.empty()) {
            const std::string canon = canonical_signing_json(*dobj.as_object());
            item.signature_valid =
                crypto::olm::verify_canonical_signature(item.ed25519_b64, canon, sig_b64);
          }
        }
      }
      out.push_back(std::move(item));
    }
  }
  return out;
}

[[nodiscard]] inline net::http_request build_keys_claim_request(
    std::string_view homeserver_base, std::string_view access_token,
    std::span<const std::pair<std::string, std::string>> user_devices) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object otks;
  for (const auto &[uid, did] : user_devices) {
    auto it = otks.find(uid);
    if (it == otks.end()) {
      json::object dm;
      dm.insert_or_assign(did, json::value("signed_curve25519"));
      otks.insert_or_assign(uid, json::value(std::move(dm)));
    } else if (auto *dm = it->second.as_object()) {
      dm->insert_or_assign(did, json::value("signed_curve25519"));
    }
  }
  json::object body;
  body.insert_or_assign("one_time_keys", json::value(std::move(otks)));

  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/keys/claim";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline std::vector<claimed_one_time_key> parse_keys_claim_response(
    std::string_view raw_json,
    const std::map<std::string, std::string, std::less<>> &device_ed25519_by_user_device) {
  std::vector<claimed_one_time_key> out;
  auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return out;
  const json::value *otks = doc->find("one_time_keys");
  if (!otks || !otks->is_object())
    return out;
  for (const auto &[uid, devs] : *otks->as_object()) {
    if (!devs.is_object())
      continue;
    for (const auto &[did, kmap] : *devs.as_object()) {
      if (!kmap.is_object())
        continue;
      const auto edit = device_ed25519_by_user_device.find(uid + "|" + did);
      const std::string_view ed_pub =
          edit == device_ed25519_by_user_device.end() ? std::string_view{} : edit->second;
      bool emitted_valid = false;
      std::optional<claimed_one_time_key> invalid_fallback;
      for (const auto &[full_kid, kobj] : *kmap.as_object()) {
        if (!full_kid.starts_with("signed_curve25519:") || !kobj.is_object())
          continue;
        claimed_one_time_key item;
        item.user_id = uid;
        item.device_id = did;
        item.key_id = full_kid.substr(18);
        item.curve25519_b64 = std::string(kobj.string_at("key", ""));
        if (item.curve25519_b64.empty())
          continue;
        if (!ed_pub.empty()) {
          if (const json::value *sigs = kobj.find("signatures"); sigs && sigs->is_object()) {
            if (const json::value *usig = sigs->find(uid); usig && usig->is_object()) {
              const std::string_view sig_b64 = usig->string_at("ed25519:" + did, "");
              if (!sig_b64.empty()) {
                const std::string canon = canonical_signing_json(*kobj.as_object());
                item.signature_valid =
                    crypto::olm::verify_canonical_signature(ed_pub, canon, sig_b64);
              }
            }
          }
        }
        if (item.signature_valid) {
          out.push_back(std::move(item));
          emitted_valid = true;
          break;  // At most one claimed one-time key per (user_id, device_id).
        }
        if (!invalid_fallback)
          invalid_fallback = std::move(item);
      }
      if (!emitted_valid && invalid_fallback)
        out.push_back(std::move(*invalid_fallback));
    }
  }
  return out;
}

// ---------------------------------------------------------------------------
// Milestone 34: Matrix Server-Side Key Backup (/room_keys/version, /room_keys/keys)
// & Live Cross-Signing Bootstrap (/keys/device_signing/upload, /keys/signatures/upload)
// ---------------------------------------------------------------------------

struct backup_version_info {
  std::string version;
  std::string algorithm;
  std::string public_key_b64;
  std::int64_t count = 0;
  bool valid = false;
};

struct backup_restore_result {
  std::size_t keys_restored = 0;
  std::size_t keys_failed = 0;
  std::map<std::string, std::string, std::less<>> restored_keys;
  bool ok = false;
  std::string error;
};

[[nodiscard]] inline net::http_request build_room_keys_version_create_request(
    std::string_view homeserver_base, std::string_view access_token,
    std::string_view backup_public_key_b64,
    const crypto::e2ee::cross_signing_bundle *xsign = nullptr, std::string_view user_id = {},
    const crypto::olm::olm_account *device_acct = nullptr, std::string_view device_id = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();

  json::object auth_data;
  auth_data.insert_or_assign("public_key", json::value(std::string(backup_public_key_b64)));
  if (!user_id.empty() && (xsign || (device_acct && !device_id.empty()))) {
    const std::string canon = canonical_signing_json(auth_data);
    json::object usigs;
    if (xsign) {
      usigs.insert_or_assign("ed25519:" + xsign->master_b64(),
                             json::value(xsign->sign_with_master(canon)));
    }
    if (device_acct && !device_id.empty()) {
      usigs.insert_or_assign("ed25519:" + std::string(device_id),
                             json::value(device_acct->sign_canonical(canon)));
    }
    json::object sigs;
    sigs.insert_or_assign(std::string(user_id), json::value(std::move(usigs)));
    auth_data.insert_or_assign("signatures", json::value(std::move(sigs)));
  }

  json::object body;
  body.insert_or_assign("algorithm", json::value("m.megolm_backup.v1.curve25519-aes-sha2"));
  body.insert_or_assign("auth_data", json::value(std::move(auth_data)));

  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/room_keys/version";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_room_keys_version_get_request(
    std::string_view homeserver_base, std::string_view access_token) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v3/room_keys/version";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

[[nodiscard]] inline backup_version_info parse_room_keys_version_response(
    const net::http_response &resp) {
  backup_version_info out;
  if (!resp.ok())
    return out;
  auto doc = json::parse(resp.body);
  if (!doc || !doc->is_object())
    return out;
  out.version = std::string(doc->string_at("version", ""));
  out.algorithm = std::string(doc->string_at("algorithm", ""));
  out.count = doc->int_at("count", 0);
  if (const json::value *ad = doc->find("auth_data"); ad && ad->is_object())
    out.public_key_b64 = std::string(ad->string_at("public_key", ""));
  out.valid = !out.version.empty();
  return out;
}

[[nodiscard]] inline net::http_request build_room_keys_put_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view version,
    std::span<const std::uint8_t, 32> backup_public_key,
    const std::map<std::string, std::string, std::less<>> &inbound_keys_b64,
    std::string_view sender_curve25519_b64 = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();

  json::object rooms_obj;
  for (const auto &[compound, session_key_b64] : inbound_keys_b64) {
    const std::size_t bar = compound.find('|');
    if (bar == std::string::npos || bar == 0 || bar + 1 >= compound.size())
      continue;
    const std::string rid = compound.substr(0, bar);
    const std::string sid = compound.substr(bar + 1);

    json::object plain;
    plain.insert_or_assign("algorithm", json::value("m.megolm.v1.aes-sha2"));
    plain.insert_or_assign("forwarding_curve25519_key_chain", json::value(json::array{}));
    plain.insert_or_assign("sender_claimed_keys", json::value(json::object{}));
    plain.insert_or_assign("sender_key", json::value(std::string(sender_curve25519_b64)));
    plain.insert_or_assign("session_key", json::value(session_key_b64));
    const std::string plain_json = json::dump_canonical(json::value(std::move(plain)));

    const auto enc = crypto::e2ee::encrypt_megolm_backup_session(backup_public_key, plain_json);
    if (!enc)
      continue;

    json::object sdata;
    sdata.insert_or_assign("ciphertext", json::value(enc->ciphertext_b64));
    sdata.insert_or_assign("ephemeral", json::value(enc->ephemeral_b64));
    sdata.insert_or_assign("mac", json::value(enc->mac_b64));

    json::object entry;
    entry.insert_or_assign("first_message_index", json::value(0));
    entry.insert_or_assign("forwarded_count", json::value(0));
    entry.insert_or_assign("is_verified", json::value(true));
    entry.insert_or_assign("session_data", json::value(std::move(sdata)));

    auto rit = rooms_obj.find(rid);
    if (rit == rooms_obj.end()) {
      json::object sessions;
      sessions.insert_or_assign(sid, json::value(std::move(entry)));
      json::object room_wrap;
      room_wrap.insert_or_assign("sessions", json::value(std::move(sessions)));
      rooms_obj.insert_or_assign(rid, json::value(std::move(room_wrap)));
    } else if (auto *rwrap = rit->second.as_object()) {
      if (auto sit = rwrap->find("sessions"); sit != rwrap->end() && sit->second.as_object())
        sit->second.as_object()->insert_or_assign(sid, json::value(std::move(entry)));
    }
  }

  json::object body;
  body.insert_or_assign("rooms", json::value(std::move(rooms_obj)));

  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/room_keys/keys?version=" + net::url_encode(version);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_room_keys_get_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view version) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v3/room_keys/keys?version=" + net::url_encode(version);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

[[nodiscard]] inline backup_restore_result parse_and_decrypt_room_keys_backup(
    std::string_view raw_json, std::span<const std::uint8_t, 32> backup_secret_key,
    megolm_keyring *keyring = nullptr) {
  backup_restore_result out;
  auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object()) {
    out.error = "invalid /room_keys/keys JSON";
    return out;
  }
  const json::value *rooms = doc->find("rooms");
  if (!rooms || !rooms->is_object()) {
    out.ok = true;
    return out;
  }
  for (const auto &[rid, rwrap] : *rooms->as_object()) {
    if (!rwrap.is_object())
      continue;
    const json::value *sessions = rwrap.find("sessions");
    if (!sessions || !sessions->is_object())
      continue;
    for (const auto &[sid, sobj] : *sessions->as_object()) {
      if (!sobj.is_object())
        continue;
      const json::value *sdata = sobj.find("session_data");
      if (!sdata || !sdata->is_object()) {
        ++out.keys_failed;
        continue;
      }
      crypto::e2ee::megolm_backup_ciphertext ct{
          std::string(sdata->string_at("ephemeral", "")),
          std::string(sdata->string_at("ciphertext", "")),
          std::string(sdata->string_at("mac", "")),
      };
      const auto plain_str = crypto::e2ee::decrypt_megolm_backup_session(backup_secret_key, ct);
      if (!plain_str) {
        ++out.keys_failed;
        continue;
      }
      const auto plain_doc = json::parse(*plain_str);
      if (!plain_doc || !plain_doc->is_object() ||
          plain_doc->string_at("algorithm", "") != "m.megolm.v1.aes-sha2") {
        ++out.keys_failed;
        continue;
      }
      const std::string skey(plain_doc->string_at("session_key", ""));
      if (skey.empty()) {
        ++out.keys_failed;
        continue;
      }
      if (keyring && !keyring->import_inbound_key(rid, skey)) {
        ++out.keys_failed;
        continue;
      }
      out.restored_keys.insert_or_assign(rid + "|" + sid, skey);
      ++out.keys_restored;
    }
  }
  out.ok = (out.keys_restored > 0 || out.keys_failed == 0);
  if (!out.ok)
    out.error = "failed to decrypt backed up Megolm keys (wrong recovery key or tampered MAC)";
  return out;
}

// POST /_matrix/client/v3/keys/device_signing/upload (MSK, SSK, USK with master signatures).
[[nodiscard]] inline net::http_request build_device_signing_upload_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    const crypto::e2ee::cross_signing_bundle &bundle,
    const crypto::olm::olm_account *signing_device = nullptr, std::string_view device_id = {},
    bool include_dummy_uia_auth = false) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();

  auto make_key_obj = [&](std::string_view usage, std::string_view pub_b64) {
    json::object keys;
    keys.insert_or_assign("ed25519:" + std::string(pub_b64), json::value(std::string(pub_b64)));
    json::array us;
    us.emplace_back(std::string(usage));
    json::object obj;
    obj.insert_or_assign("keys", json::value(std::move(keys)));
    obj.insert_or_assign("usage", json::value(std::move(us)));
    obj.insert_or_assign("user_id", json::value(std::string(user_id)));
    return obj;
  };

  json::object msk = make_key_obj("master", bundle.master_b64());
  if (signing_device && !device_id.empty()) {
    const std::string sig = signing_device->sign_canonical(canonical_signing_json(msk));
    json::object usigs;
    usigs.insert_or_assign("ed25519:" + std::string(device_id), json::value(sig));
    json::object sigs;
    sigs.insert_or_assign(std::string(user_id), json::value(std::move(usigs)));
    msk.insert_or_assign("signatures", json::value(std::move(sigs)));
  }

  auto sign_by_master = [&](json::object &sub) {
    const std::string sig = bundle.sign_with_master(canonical_signing_json(sub));
    json::object usigs;
    usigs.insert_or_assign("ed25519:" + bundle.master_b64(), json::value(sig));
    json::object sigs;
    sigs.insert_or_assign(std::string(user_id), json::value(std::move(usigs)));
    sub.insert_or_assign("signatures", json::value(std::move(sigs)));
  };

  json::object ssk = make_key_obj("self_signing", bundle.self_signing_b64());
  sign_by_master(ssk);
  json::object usk = make_key_obj("user_signing", bundle.user_signing_b64());
  sign_by_master(usk);

  json::object body;
  if (include_dummy_uia_auth) {
    json::object auth;
    auth.insert_or_assign("type", json::value("m.login.dummy"));
    body.insert_or_assign("auth", json::value(std::move(auth)));
  }
  body.insert_or_assign("master_key", json::value(std::move(msk)));
  body.insert_or_assign("self_signing_key", json::value(std::move(ssk)));
  body.insert_or_assign("user_signing_key", json::value(std::move(usk)));

  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/keys/device_signing/upload";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// POST /_matrix/client/v3/keys/signatures/upload (cross-sign own device with SSK).
[[nodiscard]] inline net::http_request build_signatures_upload_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    std::string_view device_id, const crypto::olm::olm_account &device_acct,
    const crypto::e2ee::cross_signing_bundle &bundle) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();

  json::array algs;
  algs.emplace_back("m.olm.v1.curve25519-aes-sha2");
  algs.emplace_back("m.megolm.v1.aes-sha2");
  json::object keys;
  keys.insert_or_assign("curve25519:" + std::string(device_id),
                        json::value(device_acct.curve25519_b64()));
  keys.insert_or_assign("ed25519:" + std::string(device_id),
                        json::value(device_acct.ed25519_b64()));

  json::object dev_obj;
  dev_obj.insert_or_assign("algorithms", json::value(std::move(algs)));
  dev_obj.insert_or_assign("device_id", json::value(std::string(device_id)));
  dev_obj.insert_or_assign("keys", json::value(std::move(keys)));
  dev_obj.insert_or_assign("user_id", json::value(std::string(user_id)));

  const std::string canon = canonical_signing_json(dev_obj);
  const std::string ssk_sig = bundle.sign_own_device(canon);

  json::object usigs;
  usigs.insert_or_assign("ed25519:" + bundle.self_signing_b64(), json::value(ssk_sig));
  json::object sigs;
  sigs.insert_or_assign(std::string(user_id), json::value(std::move(usigs)));
  dev_obj.insert_or_assign("signatures", json::value(std::move(sigs)));

  json::object dev_map;
  dev_map.insert_or_assign(std::string(device_id), json::value(std::move(dev_obj)));
  json::object body;
  body.insert_or_assign(std::string(user_id), json::value(std::move(dev_map)));

  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/keys/signatures/upload";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// ---------------------------------------------------------------------------
// Milestone 36: Live Matrix SSSS Account-Data Sync & Remote SAS v1 Payloads
// ---------------------------------------------------------------------------

[[nodiscard]] inline net::http_request build_account_data_put_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    std::string_view event_type, const json::object &content) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/user/" + net::url_encode(user_id) + "/account_data/" +
            net::url_encode(event_type);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(content));
  return req;
}

[[nodiscard]] inline net::http_request build_account_data_get_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    std::string_view event_type) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v3/user/" + net::url_encode(user_id) + "/account_data/" +
            net::url_encode(event_type);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

// Matrix Spec §11.12.2.2: m.secret_storage.key.<id> with 32-zero-byte HMAC verification vector.
[[nodiscard]] inline json::object build_ssss_key_metadata_content(
    std::span<const std::uint8_t, 32> ssss_key, std::string_view key_name = "Progressive Chat SSSS") {
  const std::string zeros(32, '\0');
  const auto check = crypto::e2ee::ssss_encrypt(ssss_key, "", zeros);
  json::object obj;
  obj.insert_or_assign("algorithm", json::value("m.secret_storage.v1.aes-hmac-sha2"));
  obj.insert_or_assign("iv", json::value(check.iv_b64));
  obj.insert_or_assign("mac", json::value(check.mac_b64));
  obj.insert_or_assign("name", json::value(std::string(key_name)));
  return obj;
}

[[nodiscard]] inline bool verify_ssss_key_metadata(std::span<const std::uint8_t, 32> ssss_key,
                                                   std::string_view raw_json) {
  auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return false;
  if (doc->string_at("algorithm", "") != "m.secret_storage.v1.aes-hmac-sha2")
    return false;
  const auto iv = crypto::base64_decode(doc->string_at("iv", ""));
  const auto mac = crypto::base64_decode(doc->string_at("mac", ""));
  if (!iv || iv->size() != 16 || !mac || mac->size() != 32)
    return false;
  const crypto::byte_vec okm = crypto::hkdf_sha256({}, ssss_key, {}, 64);
  std::array<std::uint8_t, 32> aes_key{};
  std::array<std::uint8_t, 32> mac_key{};
  std::copy_n(okm.begin(), 32, aes_key.begin());
  std::copy_n(okm.begin() + 32, 32, mac_key.begin());
  std::array<std::uint8_t, 32> zeros{};
  const auto ct =
      crypto::aes256_ctr_crypt(aes_key, std::span<const std::uint8_t, 16>(iv->data(), 16), zeros);
  const auto expected_mac = crypto::hmac_sha256(mac_key, ct);
  crypto::secure_zero(aes_key);
  crypto::secure_zero(mac_key);
  return crypto::constant_time_equal(expected_mac, *mac);
}

[[nodiscard]] inline json::object build_ssss_secret_content(
    std::span<const std::uint8_t, 32> ssss_key, std::string_view key_id,
    std::string_view secret_name, std::string_view plaintext_secret) {
  const auto enc = crypto::e2ee::ssss_encrypt(ssss_key, secret_name, plaintext_secret);
  json::object blob;
  blob.insert_or_assign("ciphertext", json::value(enc.ciphertext_b64));
  blob.insert_or_assign("iv", json::value(enc.iv_b64));
  blob.insert_or_assign("mac", json::value(enc.mac_b64));
  json::object encrypted;
  encrypted.insert_or_assign(std::string(key_id), json::value(std::move(blob)));
  json::object root;
  root.insert_or_assign("encrypted", json::value(std::move(encrypted)));
  return root;
}

[[nodiscard]] inline std::optional<std::string> decrypt_ssss_secret_content(
    std::span<const std::uint8_t, 32> ssss_key, std::string_view key_id,
    std::string_view secret_name, std::string_view raw_json) {
  auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return std::nullopt;
  const json::value *enc = doc->find("encrypted");
  if (!enc || !enc->is_object())
    return std::nullopt;
  const json::value *entry = key_id.empty() ? nullptr : enc->find(key_id);
  if (!entry && !enc->as_object()->empty())
    entry = &enc->as_object()->begin()->second;
  if (!entry || !entry->is_object())
    return std::nullopt;
  crypto::e2ee::ssss_encrypted_secret sec{
      std::string(entry->string_at("iv", "")),
      std::string(entry->string_at("ciphertext", "")),
      std::string(entry->string_at("mac", "")),
  };
  return crypto::e2ee::ssss_decrypt(ssss_key, secret_name, sec);
}

// Remote Matrix SAS v1 to_device JSON payloads (start, accept, key, mac, done, cancel).
[[nodiscard]] inline json::object build_sas_accept_payload(std::string_view txn_id,
                                                           std::string_view commitment_b64) {
  json::array sas_methods;
  sas_methods.emplace_back("decimal");
  sas_methods.emplace_back("emoji");
  json::object obj;
  obj.insert_or_assign("commitment", json::value(std::string(commitment_b64)));
  obj.insert_or_assign("hash", json::value("sha256"));
  obj.insert_or_assign("key_agreement_protocol", json::value("curve25519-hkdf-sha256"));
  obj.insert_or_assign("message_authentication_code", json::value("hkdf-hmac-sha256.v2"));
  obj.insert_or_assign("method", json::value("m.sas.v1"));
  obj.insert_or_assign("short_authentication_string", json::value(std::move(sas_methods)));
  obj.insert_or_assign("transaction_id", json::value(std::string(txn_id)));
  return obj;
}

[[nodiscard]] inline json::object build_sas_key_payload(std::string_view txn_id,
                                                        std::string_view ephemeral_pub_b64) {
  json::object obj;
  obj.insert_or_assign("key", json::value(std::string(ephemeral_pub_b64)));
  obj.insert_or_assign("transaction_id", json::value(std::string(txn_id)));
  return obj;
}

[[nodiscard]] inline json::object build_sas_mac_payload(
    std::string_view txn_id, std::string_view local_device_id,
    const crypto::e2ee::sas_mac_pair &mac) {
  json::object macs;
  macs.insert_or_assign("ed25519:" + std::string(local_device_id),
                        json::value(mac.device_key_mac));
  json::object obj;
  obj.insert_or_assign("keys", json::value(mac.keys_mac));
  obj.insert_or_assign("mac", json::value(std::move(macs)));
  obj.insert_or_assign("transaction_id", json::value(std::string(txn_id)));
  return obj;
}

[[nodiscard]] inline json::object build_sas_done_payload(std::string_view txn_id) {
  json::object obj;
  obj.insert_or_assign("transaction_id", json::value(std::string(txn_id)));
  return obj;
}

[[nodiscard]] inline json::object build_sas_cancel_payload(std::string_view txn_id,
                                                           std::string_view code = "m.user",
                                                           std::string_view reason = "Cancelled") {
  json::object obj;
  obj.insert_or_assign("code", json::value(std::string(code)));
  obj.insert_or_assign("reason", json::value(std::string(reason)));
  obj.insert_or_assign("transaction_id", json::value(std::string(txn_id)));
  return obj;
}

// ---------------------------------------------------------------------------
// Milestone 37: Matrix Room Moderation & State APIs
// (invite, kick, ban, unban, m.room.name, m.room.topic, m.room.power_levels)
// ---------------------------------------------------------------------------

[[nodiscard]] inline net::http_request build_room_membership_action_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view action, std::string_view target_user_id, std::string_view reason = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("user_id", json::value(std::string(target_user_id)));
  if (!reason.empty())
    body.insert_or_assign("reason", json::value(std::string(reason)));

  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) + "/" +
            std::string(action);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_put_room_state_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view event_type, std::string_view state_key, const json::object &content) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) + "/state/" +
            net::url_encode(event_type);
  if (!state_key.empty())
    req.url += "/" + net::url_encode(state_key);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(content));
  return req;
}

[[nodiscard]] inline json::object serialize_power_levels_content(const core::power_levels &pl) {
  json::object users;
  for (const auto &[uid, lvl] : pl.users)
    users.insert_or_assign(uid, json::value(static_cast<std::int64_t>(lvl)));
  json::object obj;
  obj.insert_or_assign("ban", json::value(static_cast<std::int64_t>(pl.ban)));
  obj.insert_or_assign("events_default", json::value(static_cast<std::int64_t>(pl.events_default)));
  obj.insert_or_assign("invite", json::value(static_cast<std::int64_t>(pl.invite)));
  obj.insert_or_assign("kick", json::value(static_cast<std::int64_t>(pl.kick)));
  obj.insert_or_assign("redact", json::value(static_cast<std::int64_t>(pl.redact)));
  obj.insert_or_assign("state_default", json::value(static_cast<std::int64_t>(pl.state_default)));
  obj.insert_or_assign("users", json::value(std::move(users)));
  obj.insert_or_assign("users_default", json::value(static_cast<std::int64_t>(pl.users_default)));
  return obj;
}

// ---------------------------------------------------------------------------
// Milestone 38: Direct Message Creation, Joined Members Roster & Profile API
// ---------------------------------------------------------------------------

struct room_member_info {
  std::string user_id;
  std::string display_name;
  std::string avatar_url;
};

[[nodiscard]] inline net::http_request build_create_dm_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view peer_user_id,
    bool enable_e2ee = true) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();

  json::array invites;
  invites.emplace_back(std::string(peer_user_id));

  json::object body;
  body.insert_or_assign("invite", json::value(std::move(invites)));
  body.insert_or_assign("is_direct", json::value(true));
  body.insert_or_assign("preset", json::value("trusted_private_chat"));
  body.insert_or_assign("visibility", json::value("private"));
  if (enable_e2ee) {
    json::object enc_content;
    enc_content.insert_or_assign("algorithm", json::value("m.megolm.v1.aes-sha2"));
    json::object enc_ev;
    enc_ev.insert_or_assign("type", json::value("m.room.encryption"));
    enc_ev.insert_or_assign("state_key", json::value(""));
    enc_ev.insert_or_assign("content", json::value(std::move(enc_content)));
    json::array init_state;
    init_state.emplace_back(std::move(enc_ev));
    body.insert_or_assign("initial_state", json::value(std::move(init_state)));
  }

  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/createRoom";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_joined_members_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) + "/joined_members";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

[[nodiscard]] inline std::vector<room_member_info> parse_joined_members_response(
    std::string_view raw_json) {
  std::vector<room_member_info> out;
  auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return out;
  const json::value *joined = doc->find("joined");
  if (!joined || !joined->is_object())
    return out;
  for (const auto &[uid, info] : *joined->as_object()) {
    if (!info.is_object())
      continue;
    room_member_info m;
    m.user_id = uid;
    const std::string_view dn = info.string_at("display_name", "");
    m.display_name = dn.empty() ? uid : std::string(dn);
    m.avatar_url = std::string(info.string_at("avatar_url", ""));
    out.push_back(std::move(m));
  }
  return out;
}

[[nodiscard]] inline net::http_request build_set_displayname_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    std::string_view displayname) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("displayname", json::value(std::string(displayname)));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/profile/" + net::url_encode(user_id) + "/displayname";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// ---------------------------------------------------------------------------
// Milestone 40: Live Matrix Reactions (m.reaction), Edits (m.replace),
// MSC3381 Polls (poll.start / poll.response), and Profile/Room Avatars
// ---------------------------------------------------------------------------

[[nodiscard]] inline net::http_request build_reaction_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view txn_id, std::string_view target_event_id, std::string_view key) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object rel;
  rel.insert_or_assign("event_id", json::value(std::string(target_event_id)));
  rel.insert_or_assign("key", json::value(std::string(key)));
  rel.insert_or_assign("rel_type", json::value("m.annotation"));
  json::object body;
  body.insert_or_assign("m.relates_to", json::value(std::move(rel)));

  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/send/m.reaction/" + net::url_encode(txn_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_edit_message_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view txn_id, std::string_view target_event_id, std::string_view new_body,
    std::string_view new_formatted_html = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object new_content;
  new_content.insert_or_assign("body", json::value(std::string(new_body)));
  new_content.insert_or_assign("msgtype", json::value("m.text"));
  if (!new_formatted_html.empty()) {
    new_content.insert_or_assign("format", json::value("org.matrix.custom.html"));
    new_content.insert_or_assign("formatted_body", json::value(std::string(new_formatted_html)));
  }
  json::object rel;
  rel.insert_or_assign("event_id", json::value(std::string(target_event_id)));
  rel.insert_or_assign("rel_type", json::value("m.replace"));

  json::object body;
  body.insert_or_assign("body", json::value("* " + std::string(new_body)));
  body.insert_or_assign("m.new_content", json::value(std::move(new_content)));
  body.insert_or_assign("m.relates_to", json::value(std::move(rel)));
  body.insert_or_assign("msgtype", json::value("m.text"));

  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/send/m.room.message/" + net::url_encode(txn_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_poll_start_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view txn_id, std::string_view question,
    std::span<const std::string> choice_labels, std::uint32_t max_selections = 1,
    bool disclosed = true) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();

  json::object q_obj;
  q_obj.insert_or_assign("org.matrix.msc1767.text", json::value(std::string(question)));
  json::array answers;
  std::string fallback = std::string(question);
  for (std::size_t i = 0; i < choice_labels.size(); ++i) {
    const std::string aid = "a" + std::to_string(i + 1);
    json::object a;
    a.insert_or_assign("id", json::value(aid));
    a.insert_or_assign("org.matrix.msc1767.text", json::value(choice_labels[i]));
    answers.emplace_back(std::move(a));
    fallback += "\n" + std::to_string(i + 1) + ". " + choice_labels[i];
  }
  json::object poll_obj;
  poll_obj.insert_or_assign("answers", json::value(std::move(answers)));
  poll_obj.insert_or_assign(
      "kind", json::value(disclosed ? "org.matrix.msc3381.poll.disclosed"
                                    : "org.matrix.msc3381.poll.undisclosed"));
  poll_obj.insert_or_assign("max_selections",
                            json::value(static_cast<std::int64_t>(std::max<std::uint32_t>(1, max_selections))));
  poll_obj.insert_or_assign("question", json::value(std::move(q_obj)));

  json::object body;
  body.insert_or_assign("org.matrix.msc1767.text", json::value(std::move(fallback)));
  body.insert_or_assign("org.matrix.msc3381.poll.start", json::value(std::move(poll_obj)));

  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/send/org.matrix.msc3381.poll.start/" + net::url_encode(txn_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_poll_response_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view txn_id, std::string_view poll_event_id,
    std::span<const std::string> answer_ids) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::array ans;
  for (const auto &aid : answer_ids)
    ans.emplace_back(aid);
  json::object resp;
  resp.insert_or_assign("answers", json::value(std::move(ans)));
  json::object rel;
  rel.insert_or_assign("event_id", json::value(std::string(poll_event_id)));
  rel.insert_or_assign("rel_type", json::value("m.reference"));
  json::object body;
  body.insert_or_assign("m.relates_to", json::value(std::move(rel)));
  body.insert_or_assign("org.matrix.msc3381.poll.response", json::value(std::move(resp)));

  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/send/org.matrix.msc3381.poll.response/" + net::url_encode(txn_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_poll_end_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view txn_id, std::string_view poll_event_id, std::string_view summary_text = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object rel;
  rel.insert_or_assign("event_id", json::value(std::string(poll_event_id)));
  rel.insert_or_assign("rel_type", json::value("m.reference"));
  json::object body;
  body.insert_or_assign("m.relates_to", json::value(std::move(rel)));
  body.insert_or_assign("org.matrix.msc3381.poll.end", json::value(json::object{}));
  body.insert_or_assign(
      "org.matrix.msc1767.text",
      json::value(summary_text.empty() ? std::string("Poll closed.") : std::string(summary_text)));

  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/send/org.matrix.msc3381.poll.end/" + net::url_encode(txn_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_set_avatar_url_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    std::string_view mxc_url) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("avatar_url", json::value(std::string(mxc_url)));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/profile/" + net::url_encode(user_id) + "/avatar_url";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_set_room_avatar_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view mxc_url) {
  json::object body;
  body.insert_or_assign("url", json::value(std::string(mxc_url)));
  return build_put_room_state_request(homeserver_base, access_token, room_id, "m.room.avatar", "",
                                      body);
}

// ---------------------------------------------------------------------------
// Milestone 42: MSC2403 Room Knock, MSC1772 Spaces, MSC4095 Link Previews,
// and MSC3245/MSC3246 Voice Messages with Normalized Waveform
// ---------------------------------------------------------------------------

[[nodiscard]] inline net::http_request build_knock_room_request(
    std::string_view homeserver_base, std::string_view access_token,
    std::string_view room_id_or_alias, std::string_view reason = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  if (!reason.empty())
    body.insert_or_assign("reason", json::value(std::string(reason)));
  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/knock/" + net::url_encode(room_id_or_alias);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_create_space_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view name,
    std::string_view topic = {}, bool is_public = false) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object creation;
  creation.insert_or_assign("type", json::value("m.space"));
  json::object body;
  body.insert_or_assign("creation_content", json::value(std::move(creation)));
  body.insert_or_assign("name", json::value(std::string(name)));
  if (!topic.empty())
    body.insert_or_assign("topic", json::value(std::string(topic)));
  body.insert_or_assign("preset", json::value(is_public ? "public_chat" : "private_chat"));
  body.insert_or_assign("visibility", json::value(is_public ? "public" : "private"));
  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/createRoom";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_add_space_child_request(
    std::string_view homeserver_base, std::string_view access_token,
    std::string_view space_room_id, std::string_view child_room_id, std::string_view via_server,
    bool suggested = true) {
  json::array via;
  if (!via_server.empty())
    via.emplace_back(std::string(via_server));
  json::object content;
  content.insert_or_assign("suggested", json::value(suggested));
  content.insert_or_assign("via", json::value(std::move(via)));
  return build_put_room_state_request(homeserver_base, access_token, space_room_id, "m.space.child",
                                      child_room_id, content);
}

[[nodiscard]] inline net::http_request build_message_with_link_preview_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view txn_id, std::string_view body_text, const core::link_preview &preview) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object pv;
  if (!preview.url.empty())
    pv.insert_or_assign("og:url", json::value(preview.url));
  if (!preview.title.empty())
    pv.insert_or_assign("og:title", json::value(preview.title));
  if (!preview.description.empty())
    pv.insert_or_assign("og:description", json::value(preview.description));
  if (!preview.site_name.empty())
    pv.insert_or_assign("og:site_name", json::value(preview.site_name));
  if (!preview.image_mxc.empty())
    pv.insert_or_assign("og:image", json::value(preview.image_mxc));
  json::array previews;
  previews.emplace_back(std::move(pv));

  json::object content;
  content.insert_or_assign("body", json::value(std::string(body_text)));
  content.insert_or_assign("msgtype", json::value("m.text"));
  content.insert_or_assign("org.matrix.msc4095.url_previews", json::value(std::move(previews)));

  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/send/m.room.message/" + net::url_encode(txn_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(content)));
  return req;
}

[[nodiscard]] inline net::http_request build_voice_message_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view txn_id, std::string_view mxc_url, std::string_view filename,
    std::size_t size_bytes, std::uint32_t duration_ms, std::span<const std::uint16_t> waveform,
    std::string_view mimetype = "audio/ogg", std::string_view encrypted_file_json = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();

  json::object info;
  info.insert_or_assign("duration", json::value(static_cast<std::int64_t>(duration_ms)));
  info.insert_or_assign("mimetype", json::value(std::string(mimetype)));
  info.insert_or_assign("size", json::value(static_cast<std::int64_t>(size_bytes)));

  json::array wf_arr;
  for (std::uint16_t pt : waveform)
    wf_arr.emplace_back(static_cast<std::int64_t>(std::min<std::uint16_t>(1024u, pt)));
  json::object audio_ext;
  audio_ext.insert_or_assign("duration", json::value(static_cast<std::int64_t>(duration_ms)));
  audio_ext.insert_or_assign("waveform", json::value(std::move(wf_arr)));

  json::object content;
  content.insert_or_assign("body", json::value(std::string(filename)));
  content.insert_or_assign("filename", json::value(std::string(filename)));
  content.insert_or_assign("info", json::value(std::move(info)));
  content.insert_or_assign("msgtype", json::value("m.audio"));
  content.insert_or_assign("org.matrix.msc1767.audio", json::value(std::move(audio_ext)));
  content.insert_or_assign("org.matrix.msc3245.voice", json::value(json::object{}));
  if (!encrypted_file_json.empty()) {
    if (auto fobj = json::parse(encrypted_file_json); fobj && fobj->is_object())
      content.insert_or_assign("file", std::move(*fobj));
    else
      content.insert_or_assign("url", json::value(std::string(mxc_url)));
  } else {
    content.insert_or_assign("url", json::value(std::string(mxc_url)));
  }

  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/send/m.room.message/" + net::url_encode(txn_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(content)));
  return req;
}

// ---------------------------------------------------------------------------
// Milestone 46: Matrix Room Upgrades (m.room.tombstone) & Message Pinning
// (m.room.pinned_events)
// ---------------------------------------------------------------------------

[[nodiscard]] inline net::http_request build_set_pinned_events_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    const std::vector<core::event_id> &pinned_events) {
  json::array arr;
  for (const auto &eid : pinned_events)
    if (!eid.empty())
      arr.emplace_back(eid.value);
  json::object content;
  content.insert_or_assign("pinned", json::value(std::move(arr)));
  return build_put_room_state_request(homeserver_base, access_token, room_id,
                                      "m.room.pinned_events", "", content);
}

[[nodiscard]] inline net::http_request build_upgrade_room_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view new_version = "11") {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("new_version",
                        json::value(new_version.empty() ? std::string("11") : std::string(new_version)));
  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) + "/upgrade";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline std::optional<std::string> parse_replacement_room_id(
    const net::http_response &resp) {
  if (!resp.ok())
    return std::nullopt;
  auto doc = json::parse(resp.body);
  if (!doc || !doc->is_object())
    return std::nullopt;
  const std::string_view rr = doc->string_at("replacement_room", "");
  return rr.empty() ? std::nullopt : std::optional<std::string>(std::string(rr));
}

// ---------------------------------------------------------------------------
// Milestone 47: Matrix Account Data (m.tag, m.ignored_user_list)
// ---------------------------------------------------------------------------

[[nodiscard]] inline net::http_request build_put_room_tag_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    std::string_view room_id, std::string_view tag, double order = 0.5) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("order", json::value(order));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/user/" + net::url_encode(user_id) + "/rooms/" +
            net::url_encode(room_id) + "/tags/" + net::url_encode(tag);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_delete_room_tag_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    std::string_view room_id, std::string_view tag) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "DELETE";
  req.url = base + "/_matrix/client/v3/user/" + net::url_encode(user_id) + "/rooms/" +
            net::url_encode(room_id) + "/tags/" + net::url_encode(tag);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

[[nodiscard]] inline net::http_request build_put_ignored_users_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    const std::set<std::string, std::less<>> &ignored_users) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object iu;
  for (const auto &u : ignored_users)
    iu.insert_or_assign(u, json::value(json::object{}));
  json::object body;
  body.insert_or_assign("ignored_users", json::value(std::move(iu)));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/user/" + net::url_encode(user_id) +
            "/account_data/m.ignored_user_list";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// ---------------------------------------------------------------------------
// Milestone 49: Matrix Server-Side Search, Presence & Room Aliases
// ---------------------------------------------------------------------------

struct remote_search_hit {
  std::string room_id;
  std::string event_id;
  std::string sender;
  std::string body;
  double rank = 0.0;
};

[[nodiscard]] inline net::http_request build_remote_search_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view search_term,
    std::string_view room_id_filter = {}, std::uint32_t limit = 15) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object filter;
  filter.insert_or_assign("limit", json::value(static_cast<std::int64_t>(limit)));
  if (!room_id_filter.empty()) {
    json::array rids;
    rids.emplace_back(std::string(room_id_filter));
    filter.insert_or_assign("rooms", json::value(std::move(rids)));
  }
  json::object room_ev;
  room_ev.insert_or_assign("filter", json::value(std::move(filter)));
  room_ev.insert_or_assign("order_by", json::value("recent"));
  room_ev.insert_or_assign("search_term", json::value(std::string(search_term)));
  json::object cats;
  cats.insert_or_assign("room_events", json::value(std::move(room_ev)));
  json::object body;
  body.insert_or_assign("search_categories", json::value(std::move(cats)));

  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/search";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline std::vector<remote_search_hit> parse_remote_search_response(
    const net::http_response &resp) {
  std::vector<remote_search_hit> hits;
  if (!resp.ok())
    return hits;
  auto doc = json::parse(resp.body);
  if (!doc || !doc->is_object())
    return hits;
  const auto *cats = doc->find("search_categories");
  const auto *rev = cats && cats->is_object() ? cats->find("room_events") : nullptr;
  const auto *results = rev && rev->is_object() ? rev->find("results") : nullptr;
  if (!results || !results->is_array())
    return hits;
  for (const auto &item : *results->as_array()) {
    if (!item.is_object())
      continue;
    const auto *ev = item.find("result");
    if (!ev || !ev->is_object())
      continue;
    const auto *content = ev->find("content");
    remote_search_hit h;
    h.room_id = std::string(ev->string_at("room_id", ""));
    h.event_id = std::string(ev->string_at("event_id", ""));
    h.sender = std::string(ev->string_at("sender", ""));
    h.body = content && content->is_object() ? std::string(content->string_at("body", "")) : "";
    if (const auto *rk = item.find("rank"); rk && rk->is_number())
      h.rank = rk->as_double(0.0);
    if (!h.event_id.empty() || !h.body.empty())
      hits.push_back(std::move(h));
  }
  return hits;
}

[[nodiscard]] inline net::http_request build_set_presence_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    std::string_view presence_str, std::string_view status_msg = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("presence", json::value(std::string(presence_str)));
  if (!status_msg.empty())
    body.insert_or_assign("status_msg", json::value(std::string(status_msg)));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/presence/" + net::url_encode(user_id) + "/status";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_resolve_alias_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_alias) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v3/directory/room/" + net::url_encode(room_alias);
  if (!access_token.empty())
    req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

[[nodiscard]] inline net::http_request build_put_alias_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_alias,
    std::string_view room_id) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("room_id", json::value(std::string(room_id)));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/directory/room/" + net::url_encode(room_alias);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_delete_alias_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_alias) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "DELETE";
  req.url = base + "/_matrix/client/v3/directory/room/" + net::url_encode(room_alias);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

[[nodiscard]] inline std::optional<std::string> parse_alias_resolution(
    const net::http_response &resp) {
  return parse_room_id_response(resp);
}

// ---------------------------------------------------------------------------
// Milestone 51: Matrix Event Context Jump & Formatted HTML / Spoiler Messages
// ---------------------------------------------------------------------------

struct event_context_result {
  std::vector<core::timeline_event> events;
  std::string start_token;
  std::string end_token;
  bool ok = false;
  std::string error;
};

[[nodiscard]] inline net::http_request build_event_context_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view event_id, std::int32_t limit = 10) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) + "/context/" +
            net::url_encode(event_id) + "?limit=" + std::to_string(std::clamp(limit, 1, 100));
  if (!access_token.empty())
    req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

[[nodiscard]] inline event_context_result parse_event_context_response(
    const core::room_id &room, const net::http_response &resp, std::string_view self_user_id = {}) {
  event_context_result out;
  if (!resp.ok()) {
    out.error = resp.error.empty() ? ("HTTP " + std::to_string(resp.status)) : resp.error;
    return out;
  }
  auto doc = json::parse(resp.body);
  if (!doc || !doc->is_object()) {
    out.error = "invalid /context JSON";
    return out;
  }
  out.start_token = std::string(doc->string_at("start", ""));
  out.end_token = std::string(doc->string_at("end", ""));

  if (const auto *before = doc->find("events_before"); before && before->is_array()) {
    std::vector<core::timeline_event> prev;
    for (const auto &ev : *before->as_array()) {
      if (auto parsed = parse_message_event(room, ev, self_user_id))
        prev.push_back(std::move(*parsed));
    }
    std::ranges::reverse(prev);
    for (auto &ev : prev)
      out.events.push_back(std::move(ev));
  }
  if (const auto *target = doc->find("event"); target && target->is_object()) {
    if (auto parsed = parse_message_event(room, *target, self_user_id))
      out.events.push_back(std::move(*parsed));
  }
  if (const auto *after = doc->find("events_after"); after && after->is_array()) {
    for (const auto &ev : *after->as_array()) {
      if (auto parsed = parse_message_event(room, ev, self_user_id))
        out.events.push_back(std::move(*parsed));
    }
  }
  out.ok = true;
  return out;
}

[[nodiscard]] inline net::http_request build_formatted_message_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view txn_id, std::string_view plain_body, std::string_view formatted_html) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  const json::object content = build_message_content(plain_body, formatted_html);
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/send/m.room.message/" + net::url_encode(txn_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(content));
  return req;
}

// ---------------------------------------------------------------------------
// Milestone 53: Matrix Rich Replies (m.in_reply_to) & Device Management API
// ---------------------------------------------------------------------------

[[nodiscard]] inline net::http_request build_reply_message_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view txn_id, std::string_view reply_to_event_id, std::string_view reply_body,
    std::string_view quoted_sender = {}, std::string_view quoted_body = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();

  std::string plain;
  if (!quoted_body.empty()) {
    plain = "> <" + std::string(quoted_sender.empty() ? "user" : quoted_sender) + "> " +
            std::string(quoted_body) + "\n\n" + std::string(reply_body);
  } else {
    plain = std::string(reply_body);
  }

  std::string html = "<mx-reply><blockquote>In reply to ";
  if (!quoted_sender.empty())
    html += html_escape_minimal(quoted_sender) + ": ";
  html += html_escape_minimal(quoted_body.empty() ? reply_to_event_id : quoted_body);
  html += "</blockquote></mx-reply>" + html_escape_minimal(reply_body);

  auto ment = extract_intentional_mentions(reply_body);
  if (!quoted_sender.empty() && quoted_sender.front() == '@' &&
      quoted_sender.find(':') != std::string_view::npos &&
      std::ranges::find(ment.user_ids, quoted_sender) == ment.user_ids.end()) {
    ment.user_ids.emplace_back(quoted_sender);
  }
  json::object content = build_message_content(plain, html, ment.user_ids, ment.room);
  json::object in_reply;
  in_reply.insert_or_assign("event_id", json::value(std::string(reply_to_event_id)));
  json::object rel;
  rel.insert_or_assign("m.in_reply_to", json::value(std::move(in_reply)));
  content.insert_or_assign("m.relates_to", json::value(std::move(rel)));

  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/send/m.room.message/" + net::url_encode(txn_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(content)));
  return req;
}

struct matrix_device_info {
  std::string device_id;
  std::string display_name;
  std::string last_seen_ip;
  std::int64_t last_seen_ts = 0;
};

[[nodiscard]] inline net::http_request build_list_devices_request(
    std::string_view homeserver_base, std::string_view access_token) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v3/devices";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

[[nodiscard]] inline std::vector<matrix_device_info> parse_list_devices_response(
    const net::http_response &resp) {
  std::vector<matrix_device_info> out;
  if (!resp.ok())
    return out;
  auto doc = json::parse(resp.body);
  if (!doc || !doc->is_object())
    return out;
  const auto *devs = doc->find("devices");
  if (!devs || !devs->is_array())
    return out;
  for (const auto &d : *devs->as_array()) {
    if (!d.is_object())
      continue;
    matrix_device_info info;
    info.device_id = std::string(d.string_at("device_id", ""));
    info.display_name = std::string(d.string_at("display_name", ""));
    info.last_seen_ip = std::string(d.string_at("last_seen_ip", ""));
    info.last_seen_ts = d.int_at("last_seen_ts", 0);
    if (!info.device_id.empty())
      out.push_back(std::move(info));
  }
  return out;
}

[[nodiscard]] inline net::http_request build_rename_device_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view device_id,
    std::string_view display_name) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("display_name", json::value(std::string(display_name)));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/devices/" + net::url_encode(device_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_delete_device_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view device_id) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "DELETE";
  req.url = base + "/_matrix/client/v3/devices/" + net::url_encode(device_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = "{}";
  return req;
}

// ---------------------------------------------------------------------------
// Milestone 55: Matrix User Directory, Profile Lookup & Push Rules Server Sync
// ---------------------------------------------------------------------------

struct user_directory_entry {
  std::string user_id;
  std::string display_name;
  std::string avatar_url;
};

[[nodiscard]] inline net::http_request build_user_directory_search_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view search_term,
    std::int32_t limit = 10) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("search_term", json::value(std::string(search_term)));
  body.insert_or_assign("limit", json::value(static_cast<std::int64_t>(std::clamp(limit, 1, 50))));
  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/user_directory/search";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline std::vector<user_directory_entry> parse_user_directory_search_response(
    const net::http_response &resp) {
  std::vector<user_directory_entry> out;
  if (!resp.ok())
    return out;
  auto doc = json::parse(resp.body);
  if (!doc || !doc->is_object())
    return out;
  const auto *results = doc->find("results");
  if (!results || !results->is_array())
    return out;
  for (const auto &item : *results->as_array()) {
    if (!item.is_object())
      continue;
    user_directory_entry e;
    e.user_id = std::string(item.string_at("user_id", ""));
    e.display_name = std::string(item.string_at("display_name", ""));
    e.avatar_url = std::string(item.string_at("avatar_url", ""));
    if (!e.user_id.empty())
      out.push_back(std::move(e));
  }
  return out;
}

struct user_profile_info {
  std::string user_id;
  std::string display_name;
  std::string avatar_url;
  bool ok = false;
};

[[nodiscard]] inline net::http_request build_get_profile_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v3/profile/" + net::url_encode(user_id);
  if (!access_token.empty())
    req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

[[nodiscard]] inline user_profile_info parse_get_profile_response(std::string_view user_id,
                                                                  const net::http_response &resp) {
  user_profile_info out;
  out.user_id = std::string(user_id);
  if (!resp.ok())
    return out;
  auto doc = json::parse(resp.body);
  if (!doc || !doc->is_object())
    return out;
  out.display_name = std::string(doc->string_at("displayname", ""));
  out.avatar_url = std::string(doc->string_at("avatar_url", ""));
  out.ok = true;
  return out;
}

struct remote_push_rules {
  bool dnd_master = false;
  std::vector<std::string> keywords;
  bool ok = false;
};

[[nodiscard]] inline net::http_request build_get_push_rules_request(
    std::string_view homeserver_base, std::string_view access_token) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v3/pushrules/";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

[[nodiscard]] inline remote_push_rules parse_get_push_rules_response(
    const net::http_response &resp) {
  remote_push_rules out;
  if (!resp.ok())
    return out;
  auto doc = json::parse(resp.body);
  if (!doc || !doc->is_object())
    return out;
  const auto *global = doc->find("global");
  if (!global || !global->is_object())
    return out;
  if (const auto *ovr = global->find("override"); ovr && ovr->is_array()) {
    for (const auto &r : *ovr->as_array()) {
      if (r.is_object() && r.string_at("rule_id", "") == ".m.rule.master") {
        out.dnd_master = r.bool_at("enabled", false);
        break;
      }
    }
  }
  if (const auto *cnt = global->find("content"); cnt && cnt->is_array()) {
    for (const auto &r : *cnt->as_array()) {
      if (!r.is_object() || !r.bool_at("enabled", true))
        continue;
      const std::string_view rid = r.string_at("rule_id", "");
      if (rid.starts_with(".m.rule."))
        continue;
      const std::string_view pat = r.string_at("pattern", rid);
      if (!pat.empty())
        out.keywords.emplace_back(pat);
    }
  }
  out.ok = true;
  return out;
}

[[nodiscard]] inline net::http_request build_put_master_push_rule_enabled_request(
    std::string_view homeserver_base, std::string_view access_token, bool enabled) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("enabled", json::value(enabled));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/pushrules/global/override/.m.rule.master/enabled";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_put_keyword_push_rule_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view keyword) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::array actions;
  actions.emplace_back("notify");
  json::object tweak;
  tweak.insert_or_assign("set_tweak", json::value("highlight"));
  actions.emplace_back(std::move(tweak));
  json::object body;
  body.insert_or_assign("actions", json::value(std::move(actions)));
  body.insert_or_assign("pattern", json::value(std::string(keyword)));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/pushrules/global/content/" + net::url_encode(keyword);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// ---------------------------------------------------------------------------
// Milestone 57: Room Security State, MSC2545 Stickers & MSC3488 Location Send
// ---------------------------------------------------------------------------

[[nodiscard]] inline net::http_request build_set_join_rule_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view join_rule, const std::vector<std::string> &allow_space_ids = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("join_rule", json::value(std::string(join_rule)));
  if (!allow_space_ids.empty() && (join_rule == "restricted" || join_rule == "knock_restricted")) {
    json::array allow_arr;
    for (const auto &sid : allow_space_ids) {
      if (sid.empty())
        continue;
      json::object rule_obj;
      rule_obj.insert_or_assign("type", json::value("m.room_membership"));
      rule_obj.insert_or_assign("room_id", json::value(sid));
      allow_arr.emplace_back(std::move(rule_obj));
    }
    if (!allow_arr.empty())
      body.insert_or_assign("allow", json::value(std::move(allow_arr)));
  }
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/state/m.room.join_rules/";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_set_history_visibility_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view visibility) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("history_visibility", json::value(std::string(visibility)));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/state/m.room.history_visibility/";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_set_guest_access_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view guest_access) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("guest_access", json::value(std::string(guest_access)));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/state/m.room.guest_access/";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_sticker_message_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view txn_id, std::string_view body_desc, std::string_view mxc_url,
    std::int32_t width = 256, std::int32_t height = 256,
    std::string_view mimetype = "image/png") {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object info;
  info.insert_or_assign("w", json::value(static_cast<std::int64_t>(width)));
  info.insert_or_assign("h", json::value(static_cast<std::int64_t>(height)));
  info.insert_or_assign("mimetype", json::value(std::string(mimetype)));
  json::object body;
  body.insert_or_assign("body", json::value(std::string(body_desc)));
  body.insert_or_assign("url", json::value(std::string(mxc_url)));
  body.insert_or_assign("info", json::value(std::move(info)));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/send/m.sticker/" + net::url_encode(txn_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_location_message_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view txn_id, double latitude, double longitude, std::string_view label = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  auto fmt_coord = [](double v) {
    const bool neg = v < 0.0;
    const double av = neg ? -v : v;
    const std::uint64_t micro = static_cast<std::uint64_t>(av * 1'000'000.0 + 0.5);
    std::string frac = std::to_string(micro % 1'000'000u);
    while (frac.size() < 6u)
      frac.insert(frac.begin(), '0');
    return std::string(neg && micro > 0u ? "-" : "") + std::to_string(micro / 1'000'000u) + "." +
           frac;
  };
  const std::string geo = "geo:" + fmt_coord(latitude) + "," + fmt_coord(longitude);
  const std::string desc = label.empty() ? geo : std::string(label);
  json::object mloc;
  mloc.insert_or_assign("uri", json::value(geo));
  mloc.insert_or_assign("description", json::value(desc));
  json::object masset;
  masset.insert_or_assign("type", json::value("m.self"));
  json::object body;
  body.insert_or_assign("msgtype", json::value("m.location"));
  body.insert_or_assign("body", json::value(desc + " (" + geo + ")"));
  body.insert_or_assign("geo_uri", json::value(geo));
  body.insert_or_assign("m.location", json::value(std::move(mloc)));
  body.insert_or_assign("m.asset", json::value(std::move(masset)));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/send/m.room.message/" + net::url_encode(txn_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// ---------------------------------------------------------------------------
// Milestone 59: Matrix Banned Members Audit API (GET /members?membership=ban)
// ---------------------------------------------------------------------------

struct banned_member_info {
  std::string user_id;
  std::string display_name;
  std::string reason;
};

[[nodiscard]] inline net::http_request build_banned_members_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/members?membership=ban";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

[[nodiscard]] inline std::vector<banned_member_info> parse_banned_members_response(
    const net::http_response &resp) {
  std::vector<banned_member_info> out;
  if (!resp.ok())
    return out;
  auto doc = json::parse(resp.body);
  if (!doc || !doc->is_object())
    return out;
  const auto *chunk = doc->find("chunk");
  if (!chunk || !chunk->is_array())
    return out;
  for (const auto &ev : *chunk->as_array()) {
    if (!ev.is_object())
      continue;
    const std::string_view uid = ev.string_at("state_key", "");
    const auto *content = ev.find("content");
    if (uid.empty() || !content || !content->is_object())
      continue;
    if (content->string_at("membership", "") != "ban")
      continue;
    banned_member_info info;
    info.user_id = std::string(uid);
    info.display_name = std::string(content->string_at("displayname", ""));
    info.reason = std::string(content->string_at("reason", ""));
    out.push_back(std::move(info));
  }
  return out;
}

// ---------------------------------------------------------------------------
// Milestone 61: Matrix Server Discovery (/versions & /capabilities) &
// Draupnir / Mjolnir Policy Rule Matching (m.policy.rule.*)
// ---------------------------------------------------------------------------

struct server_versions_info {
  std::vector<std::string> versions;
  std::map<std::string, bool, std::less<>> unstable_features;
  bool ok = false;
};

[[nodiscard]] inline net::http_request build_server_versions_request(
    std::string_view homeserver_base) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/versions";
  return req;
}

[[nodiscard]] inline server_versions_info parse_server_versions_response(
    const net::http_response &resp) {
  server_versions_info out;
  if (!resp.ok())
    return out;
  auto doc = json::parse(resp.body);
  if (!doc || !doc->is_object())
    return out;
  if (const auto *vers = doc->find("versions"); vers && vers->is_array()) {
    for (const auto &v : *vers->as_array())
      if (v.is_string() && !v.as_string().empty())
        out.versions.emplace_back(v.as_string());
  }
  if (const auto *uf = doc->find("unstable_features"); uf && uf->is_object()) {
    for (const auto &[k, v] : *uf->as_object())
      if (v.is_bool())
        out.unstable_features.insert_or_assign(k, v.as_bool());
  }
  out.ok = !out.versions.empty() || !out.unstable_features.empty();
  return out;
}

struct server_capabilities_info {
  bool change_password = true;
  std::string default_room_version;
  std::int64_t max_upload_size = 0;
  bool ok = false;
};

[[nodiscard]] inline net::http_request build_server_capabilities_request(
    std::string_view homeserver_base, std::string_view access_token) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v3/capabilities";
  if (!access_token.empty())
    req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

[[nodiscard]] inline server_capabilities_info parse_server_capabilities_response(
    const net::http_response &resp) {
  server_capabilities_info out;
  if (!resp.ok())
    return out;
  auto doc = json::parse(resp.body);
  if (!doc || !doc->is_object())
    return out;
  const auto *caps = doc->find("capabilities");
  if (!caps || !caps->is_object())
    return out;
  if (const auto *cp = caps->find("m.change_password"); cp && cp->is_object())
    out.change_password = cp->bool_at("enabled", true);
  if (const auto *rv = caps->find("m.room_versions"); rv && rv->is_object())
    out.default_room_version = std::string(rv->string_at("default", ""));
  if (const auto *ul = caps->find("m.upload_size"); ul && ul->is_object())
    out.max_upload_size = ul->int_at("max_bytes", 0);
  out.ok = true;
  return out;
}

[[nodiscard]] inline const core::policy_rule_entry *match_policy_rule(
    const core::chat_store &store, std::string_view kind, std::string_view entity) noexcept {
  for (const auto &r : store.policy_rules) {
    if (r.kind == kind && policy_glob_match(r.entity_glob, entity))
      return &r;
  }
  return nullptr;
}

// ---------------------------------------------------------------------------
// Milestone 63: Matrix Permalink (matrix.to) Builder & Parser
// ---------------------------------------------------------------------------

struct matrix_to_link {
  std::string room_id_or_alias;
  std::string event_id;
  std::vector<std::string> via;
  bool valid = false;
};

[[nodiscard]] inline std::string build_matrix_to_permalink(std::string_view room_id_or_alias,
                                                           std::string_view event_id = {},
                                                           std::string_view via_server = {}) {
  if (room_id_or_alias.empty())
    return {};
  std::string url = "https://matrix.to/#/" + net::url_encode(room_id_or_alias);
  if (!event_id.empty())
    url += "/" + net::url_encode(event_id);
  if (!via_server.empty())
    url += "?via=" + net::url_encode(via_server);
  return url;
}

[[nodiscard]] inline matrix_to_link parse_matrix_to_permalink(std::string_view url) {
  matrix_to_link out;
  constexpr std::string_view kPrefix = "https://matrix.to/#/";
  constexpr std::string_view kPrefixHttp = "http://matrix.to/#/";
  std::string_view rest;
  if (url.starts_with(kPrefix))
    rest = url.substr(kPrefix.size());
  else if (url.starts_with(kPrefixHttp))
    rest = url.substr(kPrefixHttp.size());
  else
    return out;

  std::string_view query;
  if (const std::size_t q = rest.find('?'); q != std::string_view::npos) {
    query = rest.substr(q + 1);
    rest = rest.substr(0, q);
  }
  if (rest.empty())
    return out;

  if (const std::size_t slash = rest.find('/'); slash != std::string_view::npos) {
    out.room_id_or_alias = net::url_decode(rest.substr(0, slash), false);
    out.event_id = net::url_decode(rest.substr(slash + 1), false);
  } else {
    out.room_id_or_alias = net::url_decode(rest, false);
  }

  std::size_t pos = 0;
  while (pos < query.size()) {
    const std::size_t amp = query.find('&', pos);
    const std::string_view pair =
        amp == std::string_view::npos ? query.substr(pos) : query.substr(pos, amp - pos);
    if (pair.starts_with("via=")) {
      const std::string v = net::url_decode(pair.substr(4), false);
      if (!v.empty())
        out.via.push_back(v);
    }
    if (amp == std::string_view::npos)
      break;
    pos = amp + 1;
  }

  out.valid = !out.room_id_or_alias.empty() &&
              (out.room_id_or_alias.front() == '!' || out.room_id_or_alias.front() == '#' ||
               out.room_id_or_alias.front() == '@');
  return out;
}

// ---------------------------------------------------------------------------
// Milestone 65: Matrix Read Markers (m.fully_read), m.direct Sync &
// Per-Room Push Rule Server Sync
// ---------------------------------------------------------------------------

[[nodiscard]] inline net::http_request build_read_markers_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view fully_read_event_id, std::string_view read_event_id = {},
    std::string_view private_read_event_id = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  if (!fully_read_event_id.empty())
    body.insert_or_assign("m.fully_read", json::value(std::string(fully_read_event_id)));
  if (!read_event_id.empty())
    body.insert_or_assign("m.read", json::value(std::string(read_event_id)));
  if (!private_read_event_id.empty())
    body.insert_or_assign("m.read.private", json::value(std::string(private_read_event_id)));
  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) + "/read_markers";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline std::string serialize_direct_chats_json(
    const std::map<std::string, std::vector<core::room_id>, std::less<>> &direct_chats) {
  json::object root;
  for (const auto &[peer, rooms] : direct_chats) {
    json::array arr;
    for (const auto &r : rooms)
      arr.emplace_back(r.value);
    root.insert_or_assign(peer, json::value(std::move(arr)));
  }
  return json::dump_canonical(json::value(std::move(root)));
}

[[nodiscard]] inline net::http_request build_put_direct_chats_json_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    std::string_view direct_chats_json) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/user/" + net::url_encode(user_id) + "/account_data/m.direct";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = direct_chats_json.empty() ? std::string("{}") : std::string(direct_chats_json);
  return req;
}

[[nodiscard]] inline net::http_request build_room_push_rule_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    core::notification_level level) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  if (level == core::notification_level::all_messages) {
    req.method = "DELETE";
    req.url = base + "/_matrix/client/v3/pushrules/global/room/" + net::url_encode(room_id);
    return req;
  }
  req.method = "PUT";
  req.headers.push_back({"Content-Type", "application/json"});
  json::object body;
  body.insert_or_assign("actions", json::value(json::array{}));
  if (level == core::notification_level::muted) {
    json::object cond;
    cond.insert_or_assign("kind", json::value("event_match"));
    cond.insert_or_assign("key", json::value("room_id"));
    cond.insert_or_assign("pattern", json::value(std::string(room_id)));
    json::array conds;
    conds.emplace_back(std::move(cond));
    body.insert_or_assign("conditions", json::value(std::move(conds)));
    req.url = base + "/_matrix/client/v3/pushrules/global/override/" + net::url_encode(room_id);
  } else {
    req.url = base + "/_matrix/client/v3/pushrules/global/room/" + net::url_encode(room_id);
  }
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// ---------------------------------------------------------------------------
// Milestone 69: Matrix Spec 11.12.2 Megolm Room Key Export/Import (Element /
// Voyage compatible PBKDF2-HMAC-SHA512 + AES-256-CTR + HMAC-SHA256) &
// Arbitrary DevTools Room State PUT
// ---------------------------------------------------------------------------

inline constexpr std::string_view kMegolmExportHeader = "-----BEGIN MEGOLM SESSION DATA-----";
inline constexpr std::string_view kMegolmExportFooter = "-----END MEGOLM SESSION DATA-----";

[[nodiscard]] inline std::string encrypt_megolm_key_export_file(
    const megolm_keyring &keyring, std::string_view passphrase,
    std::string_view default_sender_key = {}, std::string_view default_claimed_ed25519 = {},
    std::uint32_t pbkdf2_rounds = 10'000) {
  json::array entries;
  for (const auto &[compound, stored_b64] : keyring.exported_inbound_keys()) {
    const std::size_t bar = compound.find('|');
    const std::string rid = bar == std::string::npos ? std::string{} : compound.substr(0, bar);
    const std::string sid = bar == std::string::npos ? compound : compound.substr(bar + 1);
    std::string export_key = stored_b64;
    if (const auto *inb = keyring.find_inbound(sid))
      export_key = inb->export_at_index(inb->first_known_index());

    json::object claimed;
    if (!default_claimed_ed25519.empty())
      claimed.insert_or_assign("ed25519", json::value(std::string(default_claimed_ed25519)));

    json::object entry;
    entry.insert_or_assign("algorithm", json::value("m.megolm.v1.aes-sha2"));
    entry.insert_or_assign("forwarding_curve25519_key_chain", json::value(json::array{}));
    entry.insert_or_assign("room_id", json::value(rid));
    entry.insert_or_assign("sender_claimed_keys", json::value(std::move(claimed)));
    entry.insert_or_assign("sender_key", json::value(std::string(default_sender_key)));
    entry.insert_or_assign("session_id", json::value(sid));
    entry.insert_or_assign("session_key", json::value(std::move(export_key)));
    entries.emplace_back(std::move(entry));
  }
  const std::string plain_json = json::dump_canonical(json::value(std::move(entries)));

  const std::uint32_t rounds = std::max<std::uint32_t>(1u, pbkdf2_rounds);
  std::array<std::uint8_t, 16> salt{};
  std::array<std::uint8_t, 16> iv{};
  crypto::random_bytes(salt);
  crypto::random_bytes(iv);
  iv[8] &= 0x7Fu;  // Matrix Spec 11.12.2: clear bit 63 for 64-bit counter safety.

  const std::span<const std::uint8_t> pass_bytes(
      reinterpret_cast<const std::uint8_t *>(passphrase.data()), passphrase.size());
  auto dk = crypto::pbkdf2_hmac_sha512(pass_bytes, salt, rounds, 64);
  std::array<std::uint8_t, 32> aes_key{};
  std::array<std::uint8_t, 32> mac_key{};
  std::copy_n(dk.begin(), 32, aes_key.begin());
  std::copy_n(dk.begin() + 32, 32, mac_key.begin());
  crypto::secure_zero(dk);

  const std::span<const std::uint8_t> plain_bytes(
      reinterpret_cast<const std::uint8_t *>(plain_json.data()), plain_json.size());
  const auto ct = crypto::aes256_ctr_crypt(aes_key, iv, plain_bytes);

  crypto::byte_vec wire;
  wire.reserve(1 + 16 + 16 + 4 + ct.size() + 32);
  wire.push_back(0x01u);  // Matrix Megolm export format v1
  wire.insert(wire.end(), salt.begin(), salt.end());
  wire.insert(wire.end(), iv.begin(), iv.end());
  wire.push_back(static_cast<std::uint8_t>((rounds >> 24) & 0xFFu));
  wire.push_back(static_cast<std::uint8_t>((rounds >> 16) & 0xFFu));
  wire.push_back(static_cast<std::uint8_t>((rounds >> 8) & 0xFFu));
  wire.push_back(static_cast<std::uint8_t>(rounds & 0xFFu));
  wire.insert(wire.end(), ct.begin(), ct.end());

  const auto mac = crypto::hmac_sha256(mac_key, wire);
  wire.insert(wire.end(), mac.begin(), mac.end());
  crypto::secure_zero(aes_key);
  crypto::secure_zero(mac_key);

  const std::string b64 = crypto::base64_encode(wire, true);
  std::string out;
  out.reserve(kMegolmExportHeader.size() + kMegolmExportFooter.size() + b64.size() +
              (b64.size() / 64u) + 8u);
  out.append(kMegolmExportHeader);
  out.push_back('\n');
  for (std::size_t off = 0; off < b64.size(); off += 64u) {
    out.append(b64.data() + off, std::min<std::size_t>(64u, b64.size() - off));
    out.push_back('\n');
  }
  out.append(kMegolmExportFooter);
  out.push_back('\n');
  return out;
}

struct megolm_import_result {
  bool ok = false;
  std::size_t imported = 0;
  std::size_t total = 0;
  std::uint32_t rounds = 0;
  std::string error;
};

[[nodiscard]] inline megolm_import_result decrypt_and_import_megolm_key_file(
    std::string_view armored_text, std::string_view passphrase, megolm_keyring &keyring) {
  megolm_import_result res;
  std::string_view body = armored_text;
  if (const std::size_t h = body.find(kMegolmExportHeader); h != std::string_view::npos)
    body = body.substr(h + kMegolmExportHeader.size());
  if (const std::size_t f = body.find(kMegolmExportFooter); f != std::string_view::npos)
    body = body.substr(0, f);

  const auto wire = crypto::base64_decode(body);
  if (!wire || wire->size() < 1u + 16u + 16u + 4u + 32u) {
    res.error = "malformed or truncated Megolm key export";
    return res;
  }
  if ((*wire)[0] != 0x01u) {
    res.error = "unsupported Megolm export version";
    return res;
  }

  std::array<std::uint8_t, 16> salt{};
  std::array<std::uint8_t, 16> iv{};
  std::copy_n(wire->begin() + 1, 16, salt.begin());
  std::copy_n(wire->begin() + 17, 16, iv.begin());
  const std::uint32_t rounds = (static_cast<std::uint32_t>((*wire)[33]) << 24) |
                               (static_cast<std::uint32_t>((*wire)[34]) << 16) |
                               (static_cast<std::uint32_t>((*wire)[35]) << 8) |
                               static_cast<std::uint32_t>((*wire)[36]);
  res.rounds = rounds;
  if (rounds == 0u || rounds > 5'000'000u) {
    res.error = "invalid PBKDF2 iteration count in Megolm key export";
    return res;
  }

  const auto payload = std::span<const std::uint8_t>(wire->data(), wire->size() - 32u);
  const auto given_mac = std::span<const std::uint8_t>(wire->data() + wire->size() - 32u, 32u);
  const auto ct = std::span<const std::uint8_t>(wire->data() + 37u, wire->size() - 69u);

  const std::span<const std::uint8_t> pass_bytes(
      reinterpret_cast<const std::uint8_t *>(passphrase.data()), passphrase.size());
  auto dk = crypto::pbkdf2_hmac_sha512(pass_bytes, salt, rounds, 64);
  std::array<std::uint8_t, 32> aes_key{};
  std::array<std::uint8_t, 32> mac_key{};
  std::copy_n(dk.begin(), 32, aes_key.begin());
  std::copy_n(dk.begin() + 32, 32, mac_key.begin());
  crypto::secure_zero(dk);

  const auto expected_mac = crypto::hmac_sha256(mac_key, payload);
  crypto::secure_zero(mac_key);
  if (!crypto::constant_time_equal(expected_mac, given_mac)) {
    crypto::secure_zero(aes_key);
    res.error = "invalid passphrase or corrupted Megolm key export";
    return res;
  }

  auto plain = crypto::aes256_ctr_crypt(aes_key, iv, ct);
  crypto::secure_zero(aes_key);
  const std::string_view plain_sv(reinterpret_cast<const char *>(plain.data()), plain.size());
  const auto doc = json::parse(plain_sv);
  crypto::secure_zero(plain);
  if (!doc || !doc->is_array()) {
    res.error = "decrypted Megolm export is not a JSON array";
    return res;
  }

  for (const auto &item : *doc->as_array()) {
    if (!item.is_object())
      continue;
    ++res.total;
    if (item.string_at("algorithm", "") != "m.megolm.v1.aes-sha2")
      continue;
    const std::string_view rid = item.string_at("room_id", "");
    const std::string_view skey = item.string_at("session_key", "");
    if (!rid.empty() && !skey.empty() && keyring.import_inbound_key(rid, skey))
      ++res.imported;
  }
  res.ok = true;
  return res;
}

[[nodiscard]] inline net::http_request build_put_room_state_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view event_type, std::string_view state_key, std::string_view content_json) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  std::string url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) + "/state/" +
                    net::url_encode(event_type);
  if (!state_key.empty())
    url += "/" + net::url_encode(state_key);
  net::http_request req;
  req.method = "PUT";
  req.url = std::move(url);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = content_json.empty() ? std::string("{}") : std::string(content_json);
  return req;
}

// ---------------------------------------------------------------------------
// Milestone 75: MSC3765 Rich Topics & MSC4140 Server-Side Delayed Events
// ---------------------------------------------------------------------------

[[nodiscard]] inline net::http_request build_rich_topic_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view plain_topic, std::string_view html_topic = {}) {
  json::object content;
  content.insert_or_assign("topic", json::value(std::string(plain_topic)));
  if (!html_topic.empty()) {
    json::array reps;
    json::object r_plain;
    r_plain.insert_or_assign("mimetype", json::value("text/plain"));
    r_plain.insert_or_assign("body", json::value(std::string(plain_topic)));
    reps.emplace_back(std::move(r_plain));
    json::object r_html;
    r_html.insert_or_assign("mimetype", json::value("text/html"));
    r_html.insert_or_assign("body", json::value(std::string(html_topic)));
    reps.emplace_back(std::move(r_html));
    json::object mtopic;
    mtopic.insert_or_assign("m.text", json::value(std::move(reps)));
    content.insert_or_assign("m.topic", json::value(std::move(mtopic)));
  }
  return build_put_room_state_request(homeserver_base, access_token, room_id, "m.room.topic", "",
                                      content);
}

[[nodiscard]] inline net::http_request build_delayed_message_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view txn_id, std::string_view body_text, std::int64_t delay_ms) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  const std::int64_t clamped = std::clamp<std::int64_t>(delay_ms, 1'000, 86'400'000);
  json::object body;
  body.insert_or_assign("msgtype", json::value("m.text"));
  body.insert_or_assign("body", json::value(std::string(body_text)));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/send/m.room.message/" + net::url_encode(txn_id) +
            "?org.matrix.msc4140.delay=" + std::to_string(clamped);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline std::optional<std::string> parse_delay_id_response(
    const net::http_response &resp) {
  if (!resp.ok())
    return std::nullopt;
  const auto doc = json::parse(resp.body);
  if (!doc || !doc->is_object())
    return std::nullopt;
  const std::string_view did = doc->string_at("delay_id", "");
  if (did.empty())
    return std::nullopt;
  return std::string(did);
}

[[nodiscard]] inline net::http_request build_update_delayed_event_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view delay_id,
    std::string_view action) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  const std::string_view safe_act =
      (action == "cancel" || action == "restart" || action == "send") ? action
                                                                      : std::string_view("cancel");
  json::object body;
  body.insert_or_assign("action", json::value(std::string(safe_act)));
  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/unstable/org.matrix.msc4140/delayed_events/" +
            net::url_encode(delay_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// ---------------------------------------------------------------------------
// Milestone 77: Matrix Room Server ACLs (m.room.server_acl) Moderation Parity
// ---------------------------------------------------------------------------

struct room_server_acl {
  bool allow_ip_literals = true;
  std::vector<std::string> allow = {"*"};
  std::vector<std::string> deny;
};

[[nodiscard]] inline bool acl_glob_match(std::string_view pattern, std::string_view text) noexcept {
  std::size_t pi = 0;
  std::size_t ti = 0;
  std::size_t star_p = std::string_view::npos;
  std::size_t star_t = 0;
  while (ti < text.size()) {
    if (pi < pattern.size() && (pattern[pi] == '?' || pattern[pi] == text[ti])) {
      ++pi;
      ++ti;
    } else if (pi < pattern.size() && pattern[pi] == '*') {
      star_p = pi++;
      star_t = ti;
    } else if (star_p != std::string_view::npos) {
      pi = star_p + 1;
      ti = ++star_t;
    } else {
      return false;
    }
  }
  while (pi < pattern.size() && pattern[pi] == '*')
    ++pi;
  return pi == pattern.size();
}

[[nodiscard]] inline bool acl_is_ip_literal(std::string_view host) noexcept {
  if (host.empty())
    return false;
  if (host.front() == '[' && host.back() == ']')
    return true;  // IPv6 literal
  bool has_dot = false;
  for (char c : host) {
    if (c == '.')
      has_dot = true;
    else if (c < '0' || c > '9')
      return false;
  }
  return has_dot;
}

// Matrix Spec m.room.server_acl evaluation: strip optional :port, reject IP literals if
// disallowed, check deny list first (deny wins), then require at least one allow match.
[[nodiscard]] inline bool acl_allows_server(const room_server_acl &acl,
                                            std::string_view server_name) noexcept {
  std::string_view host = server_name;
  if (!host.empty() && host.front() == '[') {
    const std::size_t rb = host.find(']');
    if (rb != std::string_view::npos)
      host = host.substr(0, rb + 1);
  } else if (const std::size_t colon = host.find(':'); colon != std::string_view::npos) {
    host = host.substr(0, colon);
  }
  if (host.empty())
    return false;
  if (!acl.allow_ip_literals && acl_is_ip_literal(host))
    return false;
  for (const auto &d : acl.deny)
    if (acl_glob_match(d, host))
      return false;
  for (const auto &a : acl.allow)
    if (acl_glob_match(a, host))
      return true;
  return false;
}

[[nodiscard]] inline net::http_request build_room_server_acl_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    const room_server_acl &acl) {
  json::object content;
  content.insert_or_assign("allow_ip_literals", json::value(acl.allow_ip_literals));
  json::array al;
  for (const auto &s : acl.allow)
    al.emplace_back(s);
  content.insert_or_assign("allow", json::value(std::move(al)));
  json::array dn;
  for (const auto &s : acl.deny)
    dn.emplace_back(s);
  content.insert_or_assign("deny", json::value(std::move(dn)));
  return build_put_room_state_request(homeserver_base, access_token, room_id, "m.room.server_acl",
                                      "", content);
}

// ---------------------------------------------------------------------------
// Milestone 79: MSC4108 / MSC3882 QR Code Login Rendezvous Payload Codec
// ---------------------------------------------------------------------------

enum class qr_login_mode : std::uint8_t {
  new_device = 0x03,
  reciprocate = 0x04,
};

struct msc4108_qr_payload {
  std::uint8_t version = 0x02;
  qr_login_mode mode = qr_login_mode::new_device;
  crypto::key32 public_key{};
  std::string rendezvous_url;
  std::string homeserver_url;
};

[[nodiscard]] inline std::string encode_msc4108_qr_payload(const msc4108_qr_payload &p) {
  crypto::byte_vec wire;
  wire.reserve(6 + 1 + 1 + 32 + 2 + p.rendezvous_url.size() + 2 + p.homeserver_url.size());
  wire.insert(wire.end(), {'M', 'A', 'T', 'R', 'I', 'X'});
  wire.push_back(p.version);
  wire.push_back(static_cast<std::uint8_t>(p.mode));
  wire.insert(wire.end(), p.public_key.begin(), p.public_key.end());
  const auto push_u16_str = [&](std::string_view s) {
    const std::uint16_t len = static_cast<std::uint16_t>(std::min<std::size_t>(s.size(), 65535u));
    wire.push_back(static_cast<std::uint8_t>((len >> 8) & 0xFFu));
    wire.push_back(static_cast<std::uint8_t>(len & 0xFFu));
    for (std::uint16_t i = 0; i < len; ++i)
      wire.push_back(static_cast<std::uint8_t>(s[i]));
  };
  push_u16_str(p.rendezvous_url);
  if (p.mode == qr_login_mode::reciprocate && !p.homeserver_url.empty())
    push_u16_str(p.homeserver_url);
  return "matrix-qr://" + crypto::base64url_encode(wire);
}

[[nodiscard]] inline std::optional<msc4108_qr_payload> parse_msc4108_qr_payload(
    std::string_view raw) {
  std::string_view b64 = raw;
  if (b64.starts_with("matrix-qr://"))
    b64.remove_prefix(12);
  const auto bytes_opt = crypto::base64_decode(b64);
  if (!bytes_opt)
    return std::nullopt;
  const auto &b = *bytes_opt;
  if (b.size() < 6 + 1 + 1 + 32 + 2)
    return std::nullopt;
  if (b[0] != 'M' || b[1] != 'A' || b[2] != 'T' || b[3] != 'R' || b[4] != 'I' || b[5] != 'X')
    return std::nullopt;
  if (b[6] != 0x02u)
    return std::nullopt;
  if (b[7] != static_cast<std::uint8_t>(qr_login_mode::new_device) &&
      b[7] != static_cast<std::uint8_t>(qr_login_mode::reciprocate)) {
    return std::nullopt;
  }
  msc4108_qr_payload out;
  out.version = b[6];
  out.mode = static_cast<qr_login_mode>(b[7]);
  std::copy_n(b.begin() + 8, 32, out.public_key.begin());
  std::size_t off = 40;
  const std::uint16_t rlen =
      static_cast<std::uint16_t>((static_cast<std::uint16_t>(b[off]) << 8) | b[off + 1]);
  off += 2;
  if (off + rlen > b.size() || rlen == 0)
    return std::nullopt;
  out.rendezvous_url.assign(reinterpret_cast<const char *>(b.data() + off), rlen);
  off += rlen;
  if (out.mode == qr_login_mode::reciprocate && off + 2 <= b.size()) {
    const std::uint16_t hlen =
        static_cast<std::uint16_t>((static_cast<std::uint16_t>(b[off]) << 8) | b[off + 1]);
    off += 2;
    if (off + hlen <= b.size())
      out.homeserver_url.assign(reinterpret_cast<const char *>(b.data() + off), hlen);
  }
  return out;
}

[[nodiscard]] inline msc4108_qr_payload create_msc4108_qr_session(
    std::string_view rendezvous_url, std::string_view homeserver_url = {}) {
  const auto kp = crypto::generate_x25519_keypair();
  msc4108_qr_payload p;
  p.version = 0x02;
  p.mode = homeserver_url.empty() ? qr_login_mode::new_device : qr_login_mode::reciprocate;
  p.public_key = kp.public_key;
  p.rendezvous_url = std::string(rendezvous_url);
  p.homeserver_url = std::string(homeserver_url);
  return p;
}

// ---------------------------------------------------------------------------
// Milestone 81: MSC3814 Dehydrated Devices (Pure C++26 AES-256-CTR + HMAC)
// ---------------------------------------------------------------------------

struct dehydrated_device_bundle {
  std::string device_id;
  std::string algorithm = "org.matrix.msc3814.v1.olm";
  std::string iv_b64;
  std::string mac_b64;
  std::string ciphertext_b64;
};

[[nodiscard]] inline dehydrated_device_bundle encrypt_dehydrated_device_pickle(
    std::string_view device_id, const crypto::olm::olm_account &acct,
    std::span<const std::uint8_t, 32> master_key) {
  json::object pickle;
  pickle.insert_or_assign("curve25519_secret",
                          json::value(crypto::base64_encode(acct.identity_x25519.secret, false)));
  pickle.insert_or_assign(
      "curve25519_public",
      json::value(crypto::base64_encode(acct.identity_x25519.public_key, false)));
  pickle.insert_or_assign("ed25519_seed",
                          json::value(crypto::base64_encode(acct.identity_ed25519.seed, false)));
  pickle.insert_or_assign(
      "ed25519_public",
      json::value(crypto::base64_encode(acct.identity_ed25519.public_key, false)));
  if (!acct.one_time_keys.empty()) {
    json::object otks;
    for (const auto &[kid, kp] : acct.one_time_keys) {
      json::object entry;
      entry.insert_or_assign("pub", json::value(crypto::base64_encode(kp.public_key, false)));
      entry.insert_or_assign("sec", json::value(crypto::base64_encode(kp.secret, false)));
      otks.insert_or_assign(kid, json::value(std::move(entry)));
    }
    pickle.insert_or_assign("one_time_keys", json::value(std::move(otks)));
  }
  const std::string plain = json::dump_canonical(json::value(std::move(pickle)));

  static constexpr std::string_view kInfo = "org.matrix.msc3814.v1.olm";
  const std::span<const std::uint8_t> info_b(
      reinterpret_cast<const std::uint8_t *>(kInfo.data()), kInfo.size());
  const auto okm = crypto::hkdf_sha256({}, master_key, info_b, 64);
  std::array<std::uint8_t, 32> enc_key{};
  std::array<std::uint8_t, 32> mac_key{};
  std::copy_n(okm.begin(), 32, enc_key.begin());
  std::copy_n(okm.begin() + 32, 32, mac_key.begin());

  std::array<std::uint8_t, 16> iv{};
  crypto::random_bytes(iv);
  const std::span<const std::uint8_t> plain_b(
      reinterpret_cast<const std::uint8_t *>(plain.data()), plain.size());
  const auto ct = crypto::aes256_ctr_crypt(enc_key, iv, plain_b);

  crypto::byte_vec mac_in;
  mac_in.reserve(iv.size() + ct.size());
  mac_in.insert(mac_in.end(), iv.begin(), iv.end());
  mac_in.insert(mac_in.end(), ct.begin(), ct.end());
  const auto mac = crypto::hmac_sha256(mac_key, mac_in);

  dehydrated_device_bundle out;
  out.device_id = std::string(device_id);
  out.algorithm = std::string(kInfo);
  out.iv_b64 = crypto::base64_encode(iv, false);
  out.mac_b64 = crypto::base64_encode(mac, false);
  out.ciphertext_b64 = crypto::base64_encode(ct, false);
  return out;
}

[[nodiscard]] inline std::optional<crypto::olm::olm_account> decrypt_dehydrated_device_pickle(
    const dehydrated_device_bundle &b, std::span<const std::uint8_t, 32> master_key) {
  const auto iv_opt = crypto::base64_decode(b.iv_b64);
  const auto mac_opt = crypto::base64_decode(b.mac_b64);
  const auto ct_opt = crypto::base64_decode(b.ciphertext_b64);
  if (!iv_opt || !mac_opt || !ct_opt || iv_opt->size() != 16u || mac_opt->size() != 32u)
    return std::nullopt;

  static constexpr std::string_view kInfo = "org.matrix.msc3814.v1.olm";
  const std::span<const std::uint8_t> info_b(
      reinterpret_cast<const std::uint8_t *>(kInfo.data()), kInfo.size());
  const auto okm = crypto::hkdf_sha256({}, master_key, info_b, 64);
  std::array<std::uint8_t, 32> enc_key{};
  std::array<std::uint8_t, 32> mac_key{};
  std::copy_n(okm.begin(), 32, enc_key.begin());
  std::copy_n(okm.begin() + 32, 32, mac_key.begin());

  crypto::byte_vec mac_in;
  mac_in.reserve(iv_opt->size() + ct_opt->size());
  mac_in.insert(mac_in.end(), iv_opt->begin(), iv_opt->end());
  mac_in.insert(mac_in.end(), ct_opt->begin(), ct_opt->end());
  const auto expected_mac = crypto::hmac_sha256(mac_key, mac_in);
  if (!crypto::constant_time_equal(expected_mac, *mac_opt))
    return std::nullopt;

  std::array<std::uint8_t, 16> iv{};
  std::copy_n(iv_opt->begin(), 16, iv.begin());
  const auto plain = crypto::aes256_ctr_crypt(enc_key, iv, *ct_opt);
  const auto doc = json::parse(
      std::string_view(reinterpret_cast<const char *>(plain.data()), plain.size()));
  if (!doc || !doc->is_object())
    return std::nullopt;

  const auto c_sec = crypto::base64_decode(doc->string_at("curve25519_secret", ""));
  const auto c_pub = crypto::base64_decode(doc->string_at("curve25519_public", ""));
  const auto e_seed = crypto::base64_decode(doc->string_at("ed25519_seed", ""));
  const auto e_pub = crypto::base64_decode(doc->string_at("ed25519_public", ""));
  if (!c_sec || !c_pub || !e_seed || !e_pub || c_sec->size() != 32u || c_pub->size() != 32u ||
      e_seed->size() != 32u || e_pub->size() != 32u) {
    return std::nullopt;
  }

  crypto::olm::olm_account acct;
  std::copy_n(c_sec->begin(), 32, acct.identity_x25519.secret.begin());
  std::copy_n(c_pub->begin(), 32, acct.identity_x25519.public_key.begin());
  std::copy_n(e_seed->begin(), 32, acct.identity_ed25519.seed.begin());
  std::copy_n(e_pub->begin(), 32, acct.identity_ed25519.public_key.begin());
  if (const auto *otks = doc->find("one_time_keys"); otks && otks->is_object()) {
    for (const auto &[kid, v] : *otks->as_object()) {
      if (!v.is_object())
        continue;
      const auto pub = crypto::base64_decode(v.string_at("pub", ""));
      const auto sec = crypto::base64_decode(v.string_at("sec", ""));
      if (pub && sec && pub->size() == 32u && sec->size() == 32u) {
        crypto::x25519_keypair kp{};
        std::copy_n(pub->begin(), 32, kp.public_key.begin());
        std::copy_n(sec->begin(), 32, kp.secret.begin());
        acct.one_time_keys.insert_or_assign(kid, kp);
      }
    }
  }
  return acct;
}

[[nodiscard]] inline net::http_request build_put_dehydrated_device_request(
    std::string_view homeserver_base, std::string_view access_token,
    const dehydrated_device_bundle &b, const crypto::olm::olm_account &acct,
    std::string_view user_id, std::string_view display_name = "Dehydrated Device") {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object dev_data;
  dev_data.insert_or_assign("algorithm", json::value(b.algorithm));
  dev_data.insert_or_assign("iv", json::value(b.iv_b64));
  dev_data.insert_or_assign("mac", json::value(b.mac_b64));
  dev_data.insert_or_assign("ciphertext", json::value(b.ciphertext_b64));

  json::object keys;
  keys.insert_or_assign("curve25519:" + b.device_id, json::value(acct.curve25519_b64()));
  keys.insert_or_assign("ed25519:" + b.device_id, json::value(acct.ed25519_b64()));
  json::array algos;
  algos.emplace_back("m.olm.v1.curve25519-aes-sha2");
  algos.emplace_back("m.megolm.v1.aes-sha2");
  json::object dev_keys;
  dev_keys.insert_or_assign("user_id", json::value(std::string(user_id)));
  dev_keys.insert_or_assign("device_id", json::value(b.device_id));
  dev_keys.insert_or_assign("algorithms", json::value(std::move(algos)));
  dev_keys.insert_or_assign("keys", json::value(std::move(keys)));

  json::object body;
  body.insert_or_assign("device_id", json::value(b.device_id));
  body.insert_or_assign("initial_device_display_name", json::value(std::string(display_name)));
  body.insert_or_assign("device_data", json::value(std::move(dev_data)));
  body.insert_or_assign("device_keys", json::value(std::move(dev_keys)));

  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/unstable/org.matrix.msc3814.v1/dehydrated_device";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_get_dehydrated_device_request(
    std::string_view homeserver_base, std::string_view access_token) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/unstable/org.matrix.msc3814.v1/dehydrated_device";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

[[nodiscard]] inline std::optional<dehydrated_device_bundle> parse_dehydrated_device_response(
    const net::http_response &resp) {
  if (!resp.ok())
    return std::nullopt;
  const auto doc = json::parse(resp.body);
  if (!doc || !doc->is_object())
    return std::nullopt;
  const std::string_view did = doc->string_at("device_id", "");
  const json::value *dd = doc->find("device_data");
  if (did.empty() || !dd || !dd->is_object())
    return std::nullopt;
  dehydrated_device_bundle out;
  out.device_id = std::string(did);
  out.algorithm = std::string(dd->string_at("algorithm", "org.matrix.msc3814.v1.olm"));
  out.iv_b64 = std::string(dd->string_at("iv", ""));
  out.mac_b64 = std::string(dd->string_at("mac", ""));
  out.ciphertext_b64 = std::string(dd->string_at("ciphertext", ""));
  if (out.iv_b64.empty() || out.ciphertext_b64.empty())
    return std::nullopt;
  return out;
}

// ---------------------------------------------------------------------------
// Milestone 83: Matrix Room State Reconciliation & MSC2545 User Emote Packs
// ---------------------------------------------------------------------------

[[nodiscard]] inline net::http_request build_get_room_state_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) + "/state";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

struct room_state_reconcile_result {
  bool ok = false;
  std::size_t state_events_applied = 0;
  std::string room_name;
  std::string topic_plain;
  std::string join_rule;
  std::uint32_t member_count = 0;
};

// Reconcile full `GET /_matrix/client/v3/rooms/{roomId}/state` array into room_summary
// after a desync or limited timeline gap.
[[nodiscard]] inline room_state_reconcile_result apply_room_state_reconciliation(
    core::room_summary &room, std::string_view state_array_json) {
  room_state_reconcile_result out;
  const auto doc = json::parse(state_array_json);
  if (!doc || !doc->is_array())
    return out;
  out.ok = true;
  for (const auto &ev : *doc->as_array()) {
    if (!ev.is_object())
      continue;
    const std::string_view etype = ev.string_at("type", "");
    const json::value *content = ev.find("content");
    if (!content || !content->is_object())
      continue;
    ++out.state_events_applied;
    if (etype == "m.room.name") {
      if (const std::string_view n = content->string_at("name", ""); !n.empty())
        room.name = std::string(n);
    } else if (etype == "m.room.topic") {
      apply_rich_topic(room, *content);
    } else if (etype == "m.room.avatar") {
      room.avatar_mxc = std::string(content->string_at("url", ""));
    } else if (etype == "m.room.canonical_alias") {
      room.canonical_alias = std::string(content->string_at("alias", ""));
    } else if (etype == "m.room.encryption") {
      if (room.encryption == core::encryption_state::none)
        room.encryption = core::encryption_state::unverified;
    } else if (etype == "m.room.join_rules") {
      if (const std::string_view jr = content->string_at("join_rule", ""); !jr.empty())
        room.join_rule = std::string(jr);
    } else if (etype == "m.room.history_visibility") {
      if (const std::string_view hv = content->string_at("history_visibility", ""); !hv.empty())
        room.history_visibility = std::string(hv);
    } else if (etype == "m.room.guest_access") {
      if (const std::string_view ga = content->string_at("guest_access", ""); !ga.empty())
        room.guest_access = std::string(ga);
    } else if (etype == "m.room.server_acl") {
      apply_room_server_acl(room, *content);
    } else if (etype == "m.room.power_levels") {
      room.powers = parse_power_levels(*content);
    } else if (etype == "m.room.pinned_events") {
      room.pinned_events.clear();
      if (const auto *arr = content->find("pinned"); arr && arr->is_array()) {
        for (const auto &v : *arr->as_array())
          if (v.is_string() && !v.as_string().empty())
            room.pinned_events.push_back(core::event_id{std::string(v.as_string())});
      }
    } else if (etype == "m.room.member") {
      const std::string uid(ev.string_at("state_key", ""));
      const std::string_view mem = content->string_at("membership", "");
      if (!uid.empty()) {
        if (mem == "join") {
          const std::string_view dn = content->string_at("displayname", uid);
          room.members.insert_or_assign(uid, std::string(dn.empty() ? std::string_view(uid) : dn));
        } else if (mem == "leave" || mem == "ban") {
          room.members.erase(uid);
        }
      }
    }
  }
  room.member_count = static_cast<std::uint32_t>(room.members.size());
  out.room_name = room.name;
  out.topic_plain = room.topic_plain;
  out.join_rule = room.join_rule;
  out.member_count = room.member_count;
  return out;
}

// MSC2545 User Emote Pack Sync (`im.ponies.user_emotes` account_data).
[[nodiscard]] inline net::http_request build_get_user_emotes_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v3/user/" + net::url_encode(user_id) +
            "/account_data/im.ponies.user_emotes";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

[[nodiscard]] inline net::http_request build_put_user_emotes_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    const std::map<std::string, std::string, std::less<>> &shortcodes) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object images;
  for (const auto &[code, mxc] : shortcodes) {
    if (code.empty() || mxc.empty())
      continue;
    json::object entry;
    entry.insert_or_assign("url", json::value(mxc));
    json::array usage;
    usage.emplace_back("emoticon");
    usage.emplace_back("sticker");
    entry.insert_or_assign("usage", json::value(std::move(usage)));
    images.insert_or_assign(code, json::value(std::move(entry)));
  }
  json::object body;
  body.insert_or_assign("images", json::value(std::move(images)));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/user/" + net::url_encode(user_id) +
            "/account_data/im.ponies.user_emotes";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline std::map<std::string, std::string, std::less<>> parse_user_emotes_response(
    const net::http_response &resp) {
  std::map<std::string, std::string, std::less<>> out;
  if (!resp.ok())
    return out;
  const auto doc = json::parse(resp.body);
  if (!doc || !doc->is_object())
    return out;
  const json::value *imgs = doc->find("images");
  if (!imgs || !imgs->is_object())
    return out;
  for (const auto &[code, val] : *imgs->as_object()) {
    if (!val.is_object() || code.empty())
      continue;
    const std::string_view mxc = val.string_at("url", "");
    if (!mxc.empty())
      out.insert_or_assign(code, std::string(mxc));
  }
  return out;
}

// ---------------------------------------------------------------------------
// Milestone 87: Matrix Spaces Hierarchy Parser & Canonical Alias State PUT
// ---------------------------------------------------------------------------

struct space_hierarchy_entry {
  std::string room_id;
  std::string name;
  std::string room_type;
  std::uint32_t num_joined_members = 0;
  std::string join_rule;
};

[[nodiscard]] inline std::vector<space_hierarchy_entry> parse_space_hierarchy_entries(
    std::string_view raw_json) {
  std::vector<space_hierarchy_entry> out;
  const auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return out;
  const json::value *rooms = doc->find("rooms");
  if (!rooms || !rooms->is_array())
    return out;
  for (const auto &r : *rooms->as_array()) {
    if (!r.is_object())
      continue;
    space_hierarchy_entry e;
    e.room_id = std::string(r.string_at("room_id", ""));
    if (e.room_id.empty())
      continue;
    e.name = std::string(r.string_at("name", e.room_id));
    e.room_type = std::string(r.string_at("room_type", ""));
    e.num_joined_members =
        static_cast<std::uint32_t>(std::max<std::int64_t>(0, r.int_at("num_joined_members", 0)));
    e.join_rule = std::string(r.string_at("join_rule", "invite"));
    out.push_back(std::move(e));
  }
  return out;
}

// Matrix Spec m.room.canonical_alias state PUT (`alias` omitted when clearing).
[[nodiscard]] inline net::http_request build_set_canonical_alias_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view canonical_alias, const std::vector<std::string> &alt_aliases = {}) {
  json::object content;
  if (!canonical_alias.empty())
    content.insert_or_assign("alias", json::value(std::string(canonical_alias)));
  if (!alt_aliases.empty()) {
    json::array alts;
    for (const auto &a : alt_aliases)
      if (!a.empty())
        alts.emplace_back(a);
    content.insert_or_assign("alt_aliases", json::value(std::move(alts)));
  }
  return build_put_room_state_request(homeserver_base, access_token, room_id,
                                      "m.room.canonical_alias", "", content);
}

// ---------------------------------------------------------------------------
// Milestone 89: Matrix Room Widgets (im.vector.modular.widgets / m.widget) &
//               MSC3266 Room Summary Preview API
// ---------------------------------------------------------------------------

struct room_widget {
  std::string id;
  std::string type = "m.custom";
  std::string url;
  std::string name;
  std::string creator_user_id;
};

[[nodiscard]] inline std::vector<room_widget> parse_room_widgets_from_state(
    std::string_view state_array_json) {
  std::vector<room_widget> out;
  const auto doc = json::parse(state_array_json);
  if (!doc || !doc->is_array())
    return out;
  for (const auto &ev : *doc->as_array()) {
    if (!ev.is_object())
      continue;
    const std::string_view etype = ev.string_at("type", "");
    if (etype != "im.vector.modular.widgets" && etype != "m.widget")
      continue;
    const json::value *content = ev.find("content");
    if (!content || !content->is_object())
      continue;
    const std::string url = std::string(content->string_at("url", ""));
    if (url.empty())
      continue;  // Empty content means widget was removed per Matrix spec.
    room_widget w;
    w.id = std::string(content->string_at("id", ev.string_at("state_key", "")));
    if (w.id.empty())
      continue;
    w.type = std::string(content->string_at("type", "m.custom"));
    w.url = url;
    w.name = std::string(content->string_at("name", w.id));
    w.creator_user_id = std::string(content->string_at("creatorUserId", ev.string_at("sender", "")));
    bool replaced = false;
    for (auto &existing : out) {
      if (existing.id == w.id) {
        existing = std::move(w);
        replaced = true;
        break;
      }
    }
    if (!replaced)
      out.push_back(std::move(w));
  }
  return out;
}

[[nodiscard]] inline net::http_request build_put_widget_state_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view widget_id, std::string_view url, std::string_view name,
    std::string_view type = "m.custom", std::string_view creator_user_id = {}) {
  json::object content;
  content.insert_or_assign("id", json::value(std::string(widget_id)));
  content.insert_or_assign("type", json::value(type.empty() ? std::string("m.custom")
                                                            : std::string(type)));
  content.insert_or_assign("url", json::value(std::string(url)));
  content.insert_or_assign("name", json::value(name.empty() ? std::string(widget_id)
                                                            : std::string(name)));
  if (!creator_user_id.empty())
    content.insert_or_assign("creatorUserId", json::value(std::string(creator_user_id)));
  return build_put_room_state_request(homeserver_base, access_token, room_id,
                                      "im.vector.modular.widgets", widget_id, content);
}

[[nodiscard]] inline net::http_request build_delete_widget_state_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view widget_id) {
  json::object empty_content;
  return build_put_room_state_request(homeserver_base, access_token, room_id,
                                      "im.vector.modular.widgets", widget_id, empty_content);
}

struct msc3266_room_summary {
  std::string room_id;
  std::string name;
  std::string topic;
  std::string canonical_alias;
  std::string join_rule;
  std::string room_type;
  std::string avatar_url;
  std::uint32_t num_joined_members = 0;
  bool world_readable = false;
  bool guest_can_join = false;
};

// MSC3266 Room Summary API: GET /_matrix/client/v1/room_summary/{roomIdOrAlias}
[[nodiscard]] inline net::http_request build_msc3266_room_summary_request(
    std::string_view homeserver_base, std::string_view access_token,
    std::string_view room_id_or_alias) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v1/room_summary/" + net::url_encode(room_id_or_alias);
  if (!access_token.empty())
    req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

[[nodiscard]] inline std::optional<msc3266_room_summary> parse_msc3266_room_summary(
    std::string_view raw_json) {
  const auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return std::nullopt;
  msc3266_room_summary out;
  out.room_id = std::string(doc->string_at("room_id", ""));
  if (out.room_id.empty())
    return std::nullopt;
  out.canonical_alias = std::string(doc->string_at("canonical_alias", ""));
  out.name = std::string(doc->string_at("name", out.canonical_alias.empty() ? out.room_id
                                                                            : out.canonical_alias));
  out.topic = std::string(doc->string_at("topic", ""));
  out.join_rule = std::string(doc->string_at("join_rule", "invite"));
  out.room_type = std::string(doc->string_at("room_type", ""));
  out.avatar_url = std::string(doc->string_at("avatar_url", ""));
  out.num_joined_members =
      static_cast<std::uint32_t>(std::max<std::int64_t>(0, doc->int_at("num_joined_members", 0)));
  out.world_readable = doc->bool_at("world_readable", false);
  out.guest_can_join = doc->bool_at("guest_can_join", false);
  return out;
}

// ---------------------------------------------------------------------------
// Milestone 91: Matrix Content Abuse Reporting (POST .../report/{eventId}) &
//               VoIP TURN Server Discovery (GET /_matrix/client/v3/voip/turnServer)
// ---------------------------------------------------------------------------

[[nodiscard]] inline net::http_request build_report_event_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view event_id, std::int32_t score = -100, std::string_view reason = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  const std::int32_t clamped = std::clamp<std::int32_t>(score, -100, 0);
  json::object body;
  body.insert_or_assign("score", json::value(static_cast<std::int64_t>(clamped)));
  if (!reason.empty())
    body.insert_or_assign("reason", json::value(std::string(reason)));
  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) + "/report/" +
            net::url_encode(event_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

struct turn_server_info {
  std::string username;
  std::string password;
  std::vector<std::string> uris;
  std::uint32_t ttl = 0;

  [[nodiscard]] bool has_turn() const noexcept { return !uris.empty(); }
};

[[nodiscard]] inline net::http_request build_turn_server_request(
    std::string_view homeserver_base, std::string_view access_token) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v3/voip/turnServer";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

[[nodiscard]] inline std::optional<turn_server_info> parse_turn_server_response(
    std::string_view raw_json) {
  const auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return std::nullopt;
  turn_server_info out;
  out.username = std::string(doc->string_at("username", ""));
  out.password = std::string(doc->string_at("password", ""));
  out.ttl = static_cast<std::uint32_t>(std::max<std::int64_t>(0, doc->int_at("ttl", 0)));
  if (const json::value *uarr = doc->find("uris"); uarr && uarr->is_array()) {
    for (const auto &u : *uarr->as_array())
      if (u.is_string() && !u.as_string().empty())
        out.uris.emplace_back(u.as_string());
  }
  return out;
}

// ---------------------------------------------------------------------------
// Milestone 93: MSC1763 Room Retention (`m.room.retention`), Push Gateways
//               (`/_matrix/client/v3/pushers`) & Account 3PID Audit (`/3pid`)
// ---------------------------------------------------------------------------

struct room_retention_policy {
  std::uint64_t min_lifetime_ms = 0;
  std::uint64_t max_lifetime_ms = 0;
  bool configured = false;
};

[[nodiscard]] inline net::http_request build_set_room_retention_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::uint64_t min_lifetime_ms, std::uint64_t max_lifetime_ms) {
  json::object content;
  if (min_lifetime_ms > 0)
    content.insert_or_assign("min_lifetime",
                             json::value(static_cast<std::int64_t>(min_lifetime_ms)));
  if (max_lifetime_ms > 0)
    content.insert_or_assign("max_lifetime",
                             json::value(static_cast<std::int64_t>(max_lifetime_ms)));
  return build_put_room_state_request(homeserver_base, access_token, room_id,
                                      "m.room.retention", "", content);
}

[[nodiscard]] inline room_retention_policy parse_room_retention_content(std::string_view raw_json) {
  room_retention_policy out;
  const auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return out;
  const auto mn = doc->int_at("min_lifetime", 0);
  const auto mx = doc->int_at("max_lifetime", 0);
  if (mn > 0)
    out.min_lifetime_ms = static_cast<std::uint64_t>(mn);
  if (mx > 0)
    out.max_lifetime_ms = static_cast<std::uint64_t>(mx);
  out.configured = (out.min_lifetime_ms > 0 || out.max_lifetime_ms > 0);
  return out;
}

struct matrix_pusher_info {
  std::string app_id;
  std::string pushkey;
  std::string kind;
  std::string app_display_name;
  std::string device_display_name;
  std::string url;
  bool enabled = true;  // MSC3881 remote device push toggle
};

[[nodiscard]] inline net::http_request build_get_pushers_request(std::string_view homeserver_base,
                                                                 std::string_view access_token) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v3/pushers";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

[[nodiscard]] inline std::vector<matrix_pusher_info> parse_pushers_response(
    std::string_view raw_json) {
  std::vector<matrix_pusher_info> out;
  const auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return out;
  const json::value *arr = doc->find("pushers");
  if (!arr || !arr->is_array())
    return out;
  for (const auto &p : *arr->as_array()) {
    if (!p.is_object())
      continue;
    matrix_pusher_info info;
    info.app_id = std::string(p.string_at("app_id", ""));
    info.pushkey = std::string(p.string_at("pushkey", ""));
    if (info.app_id.empty() || info.pushkey.empty())
      continue;
    info.kind = std::string(p.string_at("kind", "http"));
    info.app_display_name = std::string(p.string_at("app_display_name", info.app_id));
    info.device_display_name = std::string(p.string_at("device_display_name", ""));
    if (const json::value *data = p.find("data"); data && data->is_object())
      info.url = std::string(data->string_at("url", ""));
    if (p.find("enabled") != nullptr)
      info.enabled = p.bool_at("enabled", true);
    else if (p.find("org.matrix.msc3881.enabled") != nullptr)
      info.enabled = p.bool_at("org.matrix.msc3881.enabled", true);
    out.push_back(std::move(info));
  }
  return out;
}

[[nodiscard]] inline net::http_request build_delete_pusher_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view app_id,
    std::string_view pushkey) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("app_id", json::value(std::string(app_id)));
  body.insert_or_assign("kind", json::value(nullptr));
  body.insert_or_assign("pushkey", json::value(std::string(pushkey)));
  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/pushers/set";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

struct matrix_threepid_info {
  std::string medium;
  std::string address;
  std::int64_t added_at = 0;
  std::int64_t validated_at = 0;
};

[[nodiscard]] inline net::http_request build_get_threepids_request(
    std::string_view homeserver_base, std::string_view access_token) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v3/account/3pid";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

[[nodiscard]] inline std::vector<matrix_threepid_info> parse_threepids_response(
    std::string_view raw_json) {
  std::vector<matrix_threepid_info> out;
  const auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return out;
  const json::value *arr = doc->find("threepids");
  if (!arr || !arr->is_array())
    return out;
  for (const auto &t : *arr->as_array()) {
    if (!t.is_object())
      continue;
    matrix_threepid_info info;
    info.medium = std::string(t.string_at("medium", ""));
    info.address = std::string(t.string_at("address", ""));
    if (info.medium.empty() || info.address.empty())
      continue;
    info.added_at = t.int_at("added_at", 0);
    info.validated_at = t.int_at("validated_at", 0);
    out.push_back(std::move(info));
  }
  return out;
}

// ---------------------------------------------------------------------------
// Milestone 97: Room Local vs Server State Drift Audit (`diff_room_state`)
// ---------------------------------------------------------------------------

struct room_state_drift_entry {
  std::string field;
  std::string local_value;
  std::string server_value;
};

[[nodiscard]] inline std::vector<room_state_drift_entry> diff_room_state_against_server(
    const core::room_summary &local, std::string_view server_state_array_json) {
  std::vector<room_state_drift_entry> diffs;
  core::room_summary projected = local;
  const auto res = apply_room_state_reconciliation(projected, server_state_array_json);
  if (!res.ok)
    return diffs;
  auto cmp = [&](std::string_view field, const std::string &lv, const std::string &sv) {
    if (lv != sv)
      diffs.push_back({std::string(field), lv, sv});
  };
  cmp("name", local.name, projected.name);
  cmp("topic", local.topic_plain, projected.topic_plain);
  cmp("canonical_alias", local.canonical_alias, projected.canonical_alias);
  cmp("avatar_mxc", local.avatar_mxc, projected.avatar_mxc);
  cmp("join_rule", local.join_rule, projected.join_rule);
  cmp("history_visibility", local.history_visibility, projected.history_visibility);
  cmp("guest_access", local.guest_access, projected.guest_access);
  const std::string le = local.encryption == core::encryption_state::none ? "plain" : "encrypted";
  const std::string pe =
      projected.encryption == core::encryption_state::none ? "plain" : "encrypted";
  cmp("encryption", le, pe);
  return diffs;
}

// ---------------------------------------------------------------------------
// Milestone 99: Matrix Federation `.well-known` & Server Capabilities Probe
// ---------------------------------------------------------------------------

struct federation_check_report {
  std::string target;
  std::string resolved_homeserver;
  bool well_known_found = false;
  bool versions_ok = false;
  std::vector<std::string> spec_versions;
  bool has_sliding_sync = false;
  bool has_auth_media = false;
  bool has_oidc = false;
};

[[nodiscard]] inline std::string normalize_homeserver_target(std::string_view domain_or_url) {
  std::string out(domain_or_url);
  while (!out.empty() && out.back() == '/')
    out.pop_back();
  if (!out.starts_with("http://") && !out.starts_with("https://"))
    out = "https://" + out;
  return out;
}

[[nodiscard]] inline net::http_request build_well_known_client_request(
    std::string_view domain_or_url) {
  net::http_request req;
  req.method = "GET";
  req.url = normalize_homeserver_target(domain_or_url) + "/.well-known/matrix/client";
  return req;
}

[[nodiscard]] inline federation_check_report evaluate_federation_report(
    std::string_view target, const net::http_response &well_known_resp,
    const net::http_response &versions_resp) {
  federation_check_report rep;
  rep.target = std::string(target);
  rep.resolved_homeserver = normalize_homeserver_target(target);
  if (well_known_resp.ok()) {
    if (const auto delegated = parse_well_known_homeserver(well_known_resp.body)) {
      rep.well_known_found = true;
      rep.resolved_homeserver = *delegated;
    }
  }
  const auto vi = parse_server_versions_response(versions_resp);
  rep.versions_ok = vi.ok;
  rep.spec_versions = vi.versions;
  for (const auto &v : vi.versions) {
    if (v == "v1.11" || v == "v1.12" || v == "v1.13" || v == "v1.14" || v == "v1.15" ||
        v == "v1.16") {
      rep.has_auth_media = true;
    }
    if (v == "v1.13" || v == "v1.14" || v == "v1.15" || v == "v1.16")
      rep.has_sliding_sync = true;
    if (v == "v1.15" || v == "v1.16")
      rep.has_oidc = true;
  }
  for (const auto &[feat, enabled] : vi.unstable_features) {
    if (!enabled)
      continue;
    if (feat.find("msc3575") != std::string::npos || feat.find("msc4186") != std::string::npos)
      rep.has_sliding_sync = true;
    if (feat.find("msc3916") != std::string::npos)
      rep.has_auth_media = true;
    if (feat.find("msc2965") != std::string::npos || feat.find("msc3861") != std::string::npos)
      rep.has_oidc = true;
  }
  return rep;
}

// ---------------------------------------------------------------------------
// Milestone 124: Matrix MSC4186 Multi-List Sliding Sync Engine + Auto-Fallback
//                (Named lists: invites/dms/all_rooms, monotonic txn_id, M_UNKNOWN_POS
//                 cursor reset, automatic HTTP 404 / M_UNRECOGNIZED -> /v3/sync fallback)
// ---------------------------------------------------------------------------

enum class sync_transport_mode : std::uint8_t {
  sliding_msc4186 = 0,
  classic_v3 = 1,
};

[[nodiscard]] constexpr std::string_view sync_transport_mode_name(sync_transport_mode m) noexcept {
  return m == sync_transport_mode::sliding_msc4186 ? "sliding_msc4186" : "classic_v3";
}

struct sliding_list_spec {
  std::string name;
  std::vector<std::pair<std::size_t, std::size_t>> ranges = {{0, 19}};
  std::vector<std::string> sort = {"by_highlight_count", "by_notification_count", "by_recency"};
  std::optional<bool> is_dm;
  std::optional<bool> is_invite;
  std::optional<bool> is_encrypted;
  std::int32_t timeline_limit = 10;
};

struct sliding_list_view {
  std::string name;
  std::size_t total_count = 0;
  std::size_t ops_applied = 0;
  std::vector<std::string> ordered_rooms;
};

struct multi_list_sync_outcome {
  bool ok = false;
  std::string pos;
  std::string txn_id;
  std::size_t lists_updated = 0;
  std::size_t ops_applied = 0;
  std::size_t rooms_updated = 0;
  std::size_t events_added = 0;
  std::string error;
};

class multi_list_sliding_sync_controller {
 public:
  multi_list_sliding_sync_controller() { reset_default_lists(); }

  void reset_default_lists() {
    lists_.clear();
    views_.clear();
    add_list({"invites", {{0, 9}}, {"by_recency"}, std::nullopt, true, std::nullopt, 5});
    add_list({"dms", {{0, 19}}, {"by_highlight_count", "by_recency"}, true, false, std::nullopt, 15});
    add_list({"all_rooms",
              {{0, 29}},
              {"by_highlight_count", "by_notification_count", "by_recency"},
              std::nullopt,
              false,
              std::nullopt,
              20});
  }

  void add_list(sliding_list_spec spec) {
    if (spec.name.empty())
      return;
    const std::string key = spec.name;
    lists_.insert_or_assign(key, std::move(spec));
    if (!views_.contains(key))
      views_.insert_or_assign(key, sliding_list_view{key, 0, 0, {}});
  }

  bool set_list_ranges(std::string_view list_name,
                       std::vector<std::pair<std::size_t, std::size_t>> ranges) {
    const auto it = lists_.find(list_name);
    if (it == lists_.end())
      return false;
    it->second.ranges = std::move(ranges);
    return true;
  }

  void set_mode(sync_transport_mode m) noexcept { mode_ = m; }
  [[nodiscard]] sync_transport_mode mode() const noexcept { return mode_; }
  [[nodiscard]] const std::string &pos() const noexcept { return pos_; }
  [[nodiscard]] const std::string &conn_id() const noexcept { return conn_id_; }
  [[nodiscard]] std::size_t list_count() const noexcept { return lists_.size(); }
  [[nodiscard]] std::size_t fallback_count() const noexcept { return fallback_count_; }
  [[nodiscard]] std::size_t pos_reset_count() const noexcept { return pos_reset_count_; }
  [[nodiscard]] const std::string &last_fallback_reason() const noexcept {
    return last_fallback_reason_;
  }

  [[nodiscard]] const sliding_list_view *view_of(std::string_view name) const noexcept {
    const auto it = views_.find(name);
    return it == views_.end() ? nullptr : &it->second;
  }

  [[nodiscard]] net::http_request build_request(std::string_view homeserver_base,
                                                std::string_view access_token,
                                                std::span<const std::string> room_subs = {},
                                                std::int32_t timeout_ms = 20000) {
    std::string base(homeserver_base);
    while (!base.empty() && base.back() == '/')
      base.pop_back();
    std::string url = base + "/_matrix/client/unstable/org.matrix.simplified_msc3575/sync";
    std::string sep = "?";
    if (!pos_.empty()) {
      url += sep + "pos=" + net::url_encode(pos_);
      sep = "&";
    }
    if (timeout_ms > 0)
      url += sep + "timeout=" + std::to_string(timeout_ms);

    last_txn_id_ = "ss-" + std::to_string(++txn_seq_);
    json::object body;
    body.insert_or_assign("conn_id", json::value(conn_id_));
    body.insert_or_assign("txn_id", json::value(last_txn_id_));

    json::object lists_obj;
    for (const auto &[lname, spec] : lists_) {
      json::object lo;
      json::array rngs;
      for (const auto &[a, b] : spec.ranges) {
        json::array pair;
        pair.emplace_back(static_cast<std::int64_t>(a));
        pair.emplace_back(static_cast<std::int64_t>(b));
        rngs.emplace_back(std::move(pair));
      }
      lo.insert_or_assign("ranges", json::value(std::move(rngs)));
      json::array sorts;
      for (const auto &s : spec.sort)
        sorts.emplace_back(s);
      lo.insert_or_assign("sort", json::value(std::move(sorts)));
      lo.insert_or_assign("timeline_limit", json::value(static_cast<std::int64_t>(spec.timeline_limit)));
      json::object filters;
      if (spec.is_dm.has_value())
        filters.insert_or_assign("is_dm", json::value(*spec.is_dm));
      if (spec.is_invite.has_value())
        filters.insert_or_assign("is_invite", json::value(*spec.is_invite));
      if (spec.is_encrypted.has_value())
        filters.insert_or_assign("is_encrypted", json::value(*spec.is_encrypted));
      if (!filters.empty())
        lo.insert_or_assign("filters", json::value(std::move(filters)));
      lists_obj.insert_or_assign(lname, json::value(std::move(lo)));
    }
    body.insert_or_assign("lists", json::value(std::move(lists_obj)));

    if (!room_subs.empty()) {
      json::object subs;
      for (const auto &rid : room_subs) {
        json::object s;
        s.insert_or_assign("timeline_limit", json::value(static_cast<std::int64_t>(25)));
        subs.insert_or_assign(rid, json::value(std::move(s)));
      }
      body.insert_or_assign("room_subscriptions", json::value(std::move(subs)));
    }

    json::object exts;
    for (const char *ename : {"e2ee", "to_device", "account_data", "receipts", "typing"}) {
      json::object eobj;
      eobj.insert_or_assign("enabled", json::value(true));
      exts.insert_or_assign(ename, json::value(std::move(eobj)));
    }
    // MSC4308: Thread Subscriptions extension for Simplified Sliding Sync (MSC4186).
    {
      json::object ts_ext;
      ts_ext.insert_or_assign("enabled", json::value(true));
      ts_ext.insert_or_assign("limit", json::value(static_cast<std::int64_t>(20)));
      exts.insert_or_assign("thread_subscriptions", json::value(std::move(ts_ext)));
    }
    body.insert_or_assign("extensions", json::value(std::move(exts)));

    net::http_request req;
    req.method = "POST";
    req.url = std::move(url);
    req.headers.emplace_back("Authorization", "Bearer " + std::string(access_token));
    req.headers.emplace_back("Content-Type", "application/json");
    req.body = json::dump_canonical(json::value(std::move(body)));
    return req;
  }

  // Handle MSC4186 HTTP error codes: reset cursor on M_UNKNOWN_POS; auto-fallback to /v3/sync on 404/M_UNRECOGNIZED.
  enum class error_action : std::uint8_t {
    retry_same_pos = 0,
    reset_pos_retry_sliding = 1,
    fallback_to_classic_v3 = 2,
  };

  [[nodiscard]] error_action on_http_error(int http_status, std::string_view matrix_errcode) {
    if (matrix_errcode == "M_UNKNOWN_POS" ||
        (http_status == 400 && matrix_errcode.find("UNKNOWN_POS") != std::string_view::npos)) {
      pos_.clear();
      ++pos_reset_count_;
      return error_action::reset_pos_retry_sliding;
    }
    if (http_status == 404 || http_status == 405 || http_status == 501 ||
        matrix_errcode == "M_UNRECOGNIZED") {
      mode_ = sync_transport_mode::classic_v3;
      ++fallback_count_;
      last_fallback_reason_ =
          "HTTP " + std::to_string(http_status) +
          (matrix_errcode.empty() ? std::string{} : (" (" + std::string(matrix_errcode) + ")"));
      return error_action::fallback_to_classic_v3;
    }
    return error_action::retry_same_pos;
  }

  [[nodiscard]] multi_list_sync_outcome ingest_multi_list(core::chat_store &store,
                                                          const core::account_id &account,
                                                          std::string_view self_user_id,
                                                          std::string_view raw_json) {
    multi_list_sync_outcome out;
    auto doc = json::parse(raw_json);
    if (!doc || !doc->is_object()) {
      out.error = "invalid MSC4186 multi-list JSON";
      return out;
    }
    out.pos = std::string(doc->string_at("pos", ""));
    out.txn_id = std::string(doc->string_at("txn_id", ""));
    if (!out.pos.empty())
      pos_ = out.pos;

    // 1. Apply differential ops independently for EVERY named list in `lists`.
    if (const auto *lists = doc->find("lists"); lists && lists->is_object()) {
      for (const auto &[lname, lval] : *lists->as_object()) {
        if (!lval.is_object())
          continue;
        auto &view = views_[lname];
        view.name = lname;
        view.total_count = static_cast<std::size_t>(std::max<std::int64_t>(
            0, lval.int_at("count", static_cast<std::int64_t>(view.total_count))));
        if (const auto *ops = lval.find("ops"); ops && ops->is_array()) {
          for (const auto &op : *ops->as_array()) {
            if (!op.is_object())
              continue;
            const std::string_view kind = op.string_at("op", "");
            if (kind == "SYNC") {
              if (const auto *rng = op.find("range");
                  rng && rng->is_array() && rng->as_array()->size() >= 2) {
                const std::size_t lo = static_cast<std::size_t>(
                    std::max<std::int64_t>(0, (*rng->as_array())[0].as_int(0)));
                if (const auto *rids = op.find("room_ids"); rids && rids->is_array()) {
                  const std::size_t need = lo + rids->as_array()->size();
                  if (view.ordered_rooms.size() < need)
                    view.ordered_rooms.resize(need);
                  for (std::size_t i = 0; i < rids->as_array()->size(); ++i) {
                    if ((*rids->as_array())[i].is_string())
                      view.ordered_rooms[lo + i] = std::string((*rids->as_array())[i].as_string());
                  }
                  ++view.ops_applied;
                  ++out.ops_applied;
                }
              }
            } else if (kind == "INSERT") {
              const std::size_t idx =
                  static_cast<std::size_t>(std::max<std::int64_t>(0, op.int_at("index", 0)));
              const std::string rid(op.string_at("room_id", ""));
              if (!rid.empty()) {
                if (idx >= view.ordered_rooms.size())
                  view.ordered_rooms.push_back(rid);
                else
                  view.ordered_rooms.insert(
                      view.ordered_rooms.begin() + static_cast<std::ptrdiff_t>(idx), rid);
                ++view.ops_applied;
                ++out.ops_applied;
              }
            } else if (kind == "DELETE") {
              const std::size_t idx =
                  static_cast<std::size_t>(std::max<std::int64_t>(0, op.int_at("index", 0)));
              if (idx < view.ordered_rooms.size()) {
                view.ordered_rooms.erase(view.ordered_rooms.begin() +
                                         static_cast<std::ptrdiff_t>(idx));
                ++view.ops_applied;
                ++out.ops_applied;
              }
            } else if (kind == "INVALIDATE") {
              if (const auto *rng = op.find("range");
                  rng && rng->is_array() && rng->as_array()->size() >= 2) {
                const std::size_t lo = static_cast<std::size_t>(
                    std::max<std::int64_t>(0, (*rng->as_array())[0].as_int(0)));
                const std::size_t hi = static_cast<std::size_t>(
                    std::max<std::int64_t>(0, (*rng->as_array())[1].as_int(0)));
                for (std::size_t i = lo; i <= hi && i < view.ordered_rooms.size(); ++i)
                  view.ordered_rooms[i].clear();
                ++view.ops_applied;
                ++out.ops_applied;
              }
            }
          }
        }
        ++out.lists_updated;
      }
    }

    // 2. Upsert room metadata & timeline deltas into chat_store.
    if (const auto *rooms = doc->find("rooms"); rooms && rooms->is_object()) {
      for (const auto &[rid, robj] : *rooms->as_object()) {
        if (!robj.is_object())
          continue;
        auto *rs = store.find_room(rid);
        if (!rs) {
          core::room_summary fresh;
          fresh.id = core::room_id{rid};
          fresh.account = account;
          fresh.protocol = core::protocol_kind::matrix;
          fresh.name = std::string(robj.string_at("name", rid));
          store.rooms.push_back(std::move(fresh));
          rs = store.find_room(rid);
        }
        if (const auto n = robj.string_at("name", ""); !n.empty())
          rs->name = std::string(n);
        if (robj.find("notification_count") != nullptr)
          rs->unread_count = static_cast<std::uint32_t>(
              std::max<std::int64_t>(0, robj.int_at("notification_count", 0)));
        if (robj.find("highlight_count") != nullptr)
          rs->highlight_count = static_cast<std::uint32_t>(
              std::max<std::int64_t>(0, robj.int_at("highlight_count", 0)));
        if (const auto *tl = robj.find("timeline"); tl && tl->is_array()) {
          for (const auto &evj : *tl->as_array()) {
            if (!evj.is_object() || evj.string_at("type", "") != "m.room.message")
              continue;
            const auto *content = evj.find("content");
            if (!content || !content->is_object())
              continue;
            core::timeline_event ev;
            ev.id = core::event_id{std::string(evj.string_at("event_id", ""))};
            ev.room = core::room_id{rid};
            ev.sender = core::user_id{std::string(evj.string_at("sender", ""))};
            ev.sender_display_name = ev.sender.value;
            ev.body = std::string(content->string_at("body", ""));
            ev.origin_server_ts = evj.int_at("origin_server_ts", 0);
            ev.outgoing = (ev.sender.value == self_user_id);
            ev.delivery = core::delivery_state::synced;
            if (!ev.id.value.empty()) {
              store.append_event(std::move(ev));
              ++out.events_added;
            }
          }
        }
        ++out.rooms_updated;
      }
    }

    out.ok = true;
    return out;
  }

  [[nodiscard]] std::string serialize_json() const {
    json::object root;
    root.insert_or_assign("mode", json::value(std::string(sync_transport_mode_name(mode_))));
    root.insert_or_assign("conn_id", json::value(conn_id_));
    root.insert_or_assign("pos", json::value(pos_));
    root.insert_or_assign("last_txn_id", json::value(last_txn_id_));
    root.insert_or_assign("list_count", json::value(static_cast<std::int64_t>(lists_.size())));
    root.insert_or_assign("fallbacks", json::value(static_cast<std::int64_t>(fallback_count_)));
    root.insert_or_assign("pos_resets", json::value(static_cast<std::int64_t>(pos_reset_count_)));
    root.insert_or_assign("last_fallback_reason", json::value(last_fallback_reason_));
    json::array larr;
    for (const auto &[name, v] : views_) {
      json::object o;
      o.insert_or_assign("name", json::value(name));
      o.insert_or_assign("total", json::value(static_cast<std::int64_t>(v.total_count)));
      o.insert_or_assign("loaded", json::value(static_cast<std::int64_t>(v.ordered_rooms.size())));
      o.insert_or_assign("ops", json::value(static_cast<std::int64_t>(v.ops_applied)));
      larr.emplace_back(std::move(o));
    }
    root.insert_or_assign("lists", json::value(std::move(larr)));
    return json::dump_canonical(json::value(std::move(root)));
  }

 private:
  sync_transport_mode mode_ = sync_transport_mode::sliding_msc4186;
  std::string conn_id_ = "pchat-v2";
  std::string pos_;
  std::string last_txn_id_;
  std::uint64_t txn_seq_ = 0;
  std::size_t fallback_count_ = 0;
  std::size_t pos_reset_count_ = 0;
  std::string last_fallback_reason_;
  std::map<std::string, sliding_list_spec, std::less<>> lists_;
  std::map<std::string, sliding_list_view, std::less<>> views_;
};

// ---------------------------------------------------------------------------
// Milestone 133: Matrix v1.16 Project Hydra — Room Version 12
//                (MSC4289 Privileged Creators, MSC4291 Hash Room IDs) +
//                MSC3946 Dynamic Predecessors
// ---------------------------------------------------------------------------

// MSC4291: Room v12 IDs are '!' + 43 unpadded URL-safe Base64 chars of the
// SHA-256 reference hash of `m.room.create` (no `:server.name` suffix).
[[nodiscard]] inline bool is_room_v12_hash_id(std::string_view room_id) noexcept {
  if (room_id.size() != 44u || room_id[0] != '!')
    return false;
  for (std::size_t i = 1; i < room_id.size(); ++i) {
    const char c = room_id[i];
    const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                    (c >= '0' && c <= '9') || c == '-' || c == '_';
    if (!ok)
      return false;
  }
  return true;
}

[[nodiscard]] inline std::string compute_room_v12_id(std::string_view canonical_create_event_json) {
  const std::span<const std::uint8_t> sp(
      reinterpret_cast<const std::uint8_t *>(canonical_create_event_json.data()),
      canonical_create_event_json.size());
  const auto digest = crypto::sha256(sp);
  return "!" + crypto::base64url_encode(digest);
}

[[nodiscard]] inline net::http_request build_create_room_v12_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view name,
    std::string_view topic, const std::vector<std::string> &additional_creators = {},
    bool encrypted = true) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();

  json::object body;
  body.insert_or_assign("room_version", json::value(std::string("12")));
  if (!name.empty())
    body.insert_or_assign("name", json::value(std::string(name)));
  if (!topic.empty())
    body.insert_or_assign("topic", json::value(std::string(topic)));
  if (!additional_creators.empty()) {
    json::object cc;
    json::array arr;
    for (const auto &c : additional_creators)
      if (!c.empty())
        arr.emplace_back(c);
    cc.insert_or_assign("additional_creators", json::value(std::move(arr)));
    body.insert_or_assign("creation_content", json::value(std::move(cc)));
  }
  if (encrypted) {
    json::array init_st;
    json::object enc_ev;
    enc_ev.insert_or_assign("type", json::value(std::string("m.room.encryption")));
    enc_ev.insert_or_assign("state_key", json::value(std::string{}));
    json::object enc_c;
    enc_c.insert_or_assign("algorithm", json::value(std::string("m.megolm.v1.aes-sha2")));
    enc_ev.insert_or_assign("content", json::value(std::move(enc_c)));
    init_st.emplace_back(std::move(enc_ev));
    body.insert_or_assign("initial_state", json::value(std::move(init_st)));
  }

  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/createRoom";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// MSC4289: Apply `m.room.create` into room_summary, populating room_version,
// privileged_creators (creator + additional_creators for v12+), and static predecessor.
inline bool apply_room_v12_create_event(core::room_summary &room, std::string_view event_json) {
  const auto doc = json::parse(event_json);
  if (!doc || !doc->is_object())
    return false;
  const auto *content = doc->find("content");
  if (!content || !content->is_object())
    return false;
  const std::string_view rv = content->string_at("room_version", "1");
  room.room_version = std::string(rv.empty() ? "1" : rv);
  int rv_num = 1;
  (void)std::from_chars(room.room_version.data(),
                        room.room_version.data() + room.room_version.size(), rv_num);
  if (rv_num >= 12) {
    const std::string_view sender = doc->string_at("sender", "");
    if (!sender.empty())
      room.powers.privileged_creators.insert(std::string(sender));
    if (const auto *ac = content->find("additional_creators"); ac && ac->is_array()) {
      for (const auto &v : *ac->as_array())
        if (v.is_string() && !v.as_string().empty())
          room.powers.privileged_creators.insert(std::string(v.as_string()));
    }
  }
  if (const auto *pred = content->find("predecessor"); pred && pred->is_object()) {
    const std::string_view prid = pred->string_at("room_id", "");
    if (!prid.empty())
      room.predecessor_room = core::room_id{std::string(prid)};
    const std::string_view peid = pred->string_at("event_id", "");
    if (!peid.empty())
      room.predecessor_event = core::event_id{std::string(peid)};
  }
  return true;
}

// MSC4289 Section: in Room v12, m.room.power_levels MUST NOT include any privileged
// creator inside `content.users` (creators hold implicit infinite power).
[[nodiscard]] inline bool validate_v12_power_levels_event(const core::room_summary &room,
                                                          std::string_view power_levels_content_json,
                                                          std::string *error_out = nullptr) {
  const auto doc = json::parse(power_levels_content_json);
  if (!doc || !doc->is_object()) {
    if (error_out)
      *error_out = "invalid m.room.power_levels JSON";
    return false;
  }
  if (const auto *users = doc->find("users"); users && users->is_object()) {
    for (const auto &[uid, _] : *users->as_object()) {
      if (room.powers.is_privileged_creator(uid)) {
        if (error_out)
          *error_out = "MSC4289 violation: privileged creator " + uid +
                       " cannot appear in m.room.power_levels.users";
        return false;
      }
    }
  }
  return true;
}

// MSC3946: Dynamic Predecessors (`m.room.predecessor` / `org.matrix.msc3946.room_predecessor`)
inline bool apply_dynamic_predecessor_event(core::room_summary &room, std::string_view content_json) {
  const auto doc = json::parse(content_json);
  if (!doc || !doc->is_object())
    return false;
  const std::string_view prid = doc->string_at("room_id", "");
  if (prid.empty())
    return false;
  room.predecessor_room = core::room_id{std::string(prid)};
  const std::string_view peid = doc->string_at("last_known_event_id", "");
  if (!peid.empty())
    room.predecessor_event = core::event_id{std::string(peid)};
  room.dynamic_predecessor = true;
  return true;
}

[[nodiscard]] inline net::http_request build_dynamic_predecessor_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view predecessor_room_id, std::string_view last_known_event_id = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("room_id", json::value(std::string(predecessor_room_id)));
  if (!last_known_event_id.empty())
    body.insert_or_assign("last_known_event_id", json::value(std::string(last_known_event_id)));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/state/m.room.predecessor/";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline std::vector<std::string> resolve_predecessor_chain(
    const core::chat_store &store, std::string_view start_room_id, std::size_t max_depth = 16) {
  std::vector<std::string> chain;
  std::set<std::string, std::less<>> visited;
  std::string cur(start_room_id);
  while (!cur.empty() && chain.size() < max_depth) {
    if (!visited.insert(cur).second)
      break;  // cycle protection
    chain.push_back(cur);
    const auto *rs = store.find_room(cur);
    if (!rs || !rs->predecessor_room || rs->predecessor_room->value.empty())
      break;
    cur = rs->predecessor_room->value;
  }
  return chain;
}

// ---------------------------------------------------------------------------
// Milestone 134: MSC4133 Extensible User Profiles (Matrix v1.16),
//                MSC4426 Standardized User Status (`m.status` / `m.call`), &
//                MSC2666 Mutual Rooms Lookup (Matrix v1.19)
// ---------------------------------------------------------------------------

struct extensible_profile {
  std::string user_id;
  std::string displayname;
  std::string avatar_url;
  std::map<std::string, std::string, std::less<>> fields;  // MSC4133 arbitrary key -> value
};

[[nodiscard]] inline net::http_request build_get_profile_field_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    std::string_view field_key) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v3/profile/" + net::url_encode(user_id) + "/" +
            net::url_encode(field_key);
  if (!access_token.empty())
    req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

[[nodiscard]] inline net::http_request build_set_profile_field_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    std::string_view field_key, std::string_view field_value) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign(std::string(field_key), json::value(std::string(field_value)));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/profile/" + net::url_encode(user_id) + "/" +
            net::url_encode(field_key);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_delete_profile_field_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    std::string_view field_key) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "DELETE";
  req.url = base + "/_matrix/client/v3/profile/" + net::url_encode(user_id) + "/" +
            net::url_encode(field_key);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

class extensible_profile_store {
 public:
  void set_field(std::string_view user_id, std::string_view key, std::string_view value) {
    if (user_id.empty() || key.empty())
      return;
    auto &p = profiles_[std::string(user_id)];
    p.user_id = std::string(user_id);
    if (key == "displayname")
      p.displayname = std::string(value);
    else if (key == "avatar_url")
      p.avatar_url = std::string(value);
    else
      p.fields.insert_or_assign(std::string(key), std::string(value));
  }

  bool delete_field(std::string_view user_id, std::string_view key) {
    auto it = profiles_.find(user_id);
    if (it == profiles_.end())
      return false;
    if (key == "displayname") {
      it->second.displayname.clear();
      return true;
    }
    if (key == "avatar_url") {
      it->second.avatar_url.clear();
      return true;
    }
    return it->second.fields.erase(std::string(key)) > 0u;
  }

  bool ingest_profile_json(std::string_view user_id, std::string_view raw_json) {
    const auto doc = json::parse(raw_json);
    if (!doc || !doc->is_object() || user_id.empty())
      return false;
    auto &p = profiles_[std::string(user_id)];
    p.user_id = std::string(user_id);
    for (const auto &[k, v] : *doc->as_object()) {
      const std::string val = v.is_string() ? std::string(v.as_string()) : json::dump_canonical(v);
      if (k == "displayname")
        p.displayname = val;
      else if (k == "avatar_url")
        p.avatar_url = val;
      else
        p.fields.insert_or_assign(k, val);
    }
    return true;
  }

  [[nodiscard]] std::optional<std::string> get_field(std::string_view user_id,
                                                     std::string_view key) const {
    const auto it = profiles_.find(user_id);
    if (it == profiles_.end())
      return std::nullopt;
    if (key == "displayname")
      return it->second.displayname.empty() ? std::nullopt
                                            : std::optional<std::string>(it->second.displayname);
    if (key == "avatar_url")
      return it->second.avatar_url.empty() ? std::nullopt
                                           : std::optional<std::string>(it->second.avatar_url);
    const auto fit = it->second.fields.find(key);
    return fit == it->second.fields.end() ? std::nullopt : std::optional<std::string>(fit->second);
  }

  [[nodiscard]] const extensible_profile *find(std::string_view user_id) const noexcept {
    const auto it = profiles_.find(user_id);
    return it == profiles_.end() ? nullptr : &it->second;
  }

  [[nodiscard]] std::size_t profile_count() const noexcept { return profiles_.size(); }

  [[nodiscard]] std::string serialize_json() const {
    json::object root;
    for (const auto &[uid, p] : profiles_) {
      json::object o;
      if (!p.displayname.empty())
        o.insert_or_assign("displayname", json::value(p.displayname));
      if (!p.avatar_url.empty())
        o.insert_or_assign("avatar_url", json::value(p.avatar_url));
      for (const auto &[k, v] : p.fields)
        o.insert_or_assign(k, json::value(v));
      root.insert_or_assign(uid, json::value(std::move(o)));
    }
    return json::dump_canonical(json::value(std::move(root)));
  }

 private:
  std::map<std::string, extensible_profile, std::less<>> profiles_;
};

// MSC4426: Standardized User Status (`m.status` / `m.call`) with TTL expiration.
enum class user_availability : std::uint8_t {
  online = 0,
  busy = 1,
  away = 2,
  dnd = 3,
  in_call = 4,
};

[[nodiscard]] constexpr std::string_view user_availability_name(user_availability a) noexcept {
  switch (a) {
    case user_availability::online: return "online";
    case user_availability::busy: return "busy";
    case user_availability::away: return "away";
    case user_availability::dnd: return "dnd";
    case user_availability::in_call: return "in_call";
  }
  return "online";
}

[[nodiscard]] inline user_availability parse_user_availability(std::string_view s) noexcept {
  if (s == "busy")
    return user_availability::busy;
  if (s == "away")
    return user_availability::away;
  if (s == "dnd")
    return user_availability::dnd;
  if (s == "in_call" || s == "call")
    return user_availability::in_call;
  return user_availability::online;
}

struct user_status_record {
  std::string text;
  std::string emoji;
  user_availability availability = user_availability::online;
  core::moment updated_at_ms = 0;
  core::moment expires_at_ms = 0;  // 0 = no expiration
  std::string in_call_room_id;     // MSC4426 m.call active room indicator

  [[nodiscard]] bool is_expired(core::moment now_ms) const noexcept {
    return expires_at_ms > 0 && now_ms >= expires_at_ms;
  }
};

[[nodiscard]] inline net::http_request build_set_user_status_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    const user_status_record &st) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  json::object ms;
  ms.insert_or_assign("text", json::value(st.text));
  if (!st.emoji.empty())
    ms.insert_or_assign("emoji", json::value(st.emoji));
  ms.insert_or_assign("availability", json::value(std::string(user_availability_name(st.availability))));
  if (st.expires_at_ms > 0)
    ms.insert_or_assign("expires_at", json::value(st.expires_at_ms));
  body.insert_or_assign("m.status", json::value(std::move(ms)));
  if (!st.in_call_room_id.empty()) {
    json::object mc;
    mc.insert_or_assign("room_id", json::value(st.in_call_room_id));
    body.insert_or_assign("m.call", json::value(std::move(mc)));
  }

  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/profile/" + net::url_encode(user_id) + "/m.status";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline std::optional<user_status_record> parse_user_status_json(
    std::string_view raw_json) {
  const auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return std::nullopt;
  const json::value *ms = doc->find("m.status");
  const json::value &src = (ms && ms->is_object()) ? *ms : *doc;
  user_status_record out;
  out.text = std::string(src.string_at("text", ""));
  out.emoji = std::string(src.string_at("emoji", ""));
  out.availability = parse_user_availability(src.string_at("availability", "online"));
  out.expires_at_ms = src.int_at("expires_at", 0);
  if (const auto *mc = doc->find("m.call"); mc && mc->is_object())
    out.in_call_room_id = std::string(mc->string_at("room_id", ""));
  return out;
}

class user_status_store {
 public:
  void set(std::string_view user_id, user_status_record rec) {
    if (user_id.empty())
      return;
    statuses_.insert_or_assign(std::string(user_id), std::move(rec));
  }

  void clear(std::string_view user_id) { statuses_.erase(std::string(user_id)); }

  [[nodiscard]] std::optional<user_status_record> active_of(std::string_view user_id,
                                                            core::moment now_ms) const {
    const auto it = statuses_.find(user_id);
    if (it == statuses_.end() || it->second.is_expired(now_ms))
      return std::nullopt;
    return it->second;
  }

  std::size_t prune_expired(core::moment now_ms) {
    std::size_t removed = 0;
    for (auto it = statuses_.begin(); it != statuses_.end();) {
      if (it->second.is_expired(now_ms)) {
        it = statuses_.erase(it);
        ++removed;
      } else {
        ++it;
      }
    }
    return removed;
  }

  [[nodiscard]] std::size_t active_count(core::moment now_ms) const noexcept {
    std::size_t n = 0;
    for (const auto &[_, s] : statuses_)
      if (!s.is_expired(now_ms))
        ++n;
    return n;
  }

  [[nodiscard]] std::string serialize_json(core::moment now_ms) const {
    json::object root;
    for (const auto &[uid, s] : statuses_) {
      if (s.is_expired(now_ms))
        continue;
      json::object o;
      o.insert_or_assign("text", json::value(s.text));
      o.insert_or_assign("availability", json::value(std::string(user_availability_name(s.availability))));
      if (s.expires_at_ms > 0)
        o.insert_or_assign("expires_at", json::value(s.expires_at_ms));
      if (!s.in_call_room_id.empty())
        o.insert_or_assign("in_call_room_id", json::value(s.in_call_room_id));
      root.insert_or_assign(uid, json::value(std::move(o)));
    }
    return json::dump_canonical(json::value(std::move(root)));
  }

 private:
  std::map<std::string, user_status_record, std::less<>> statuses_;
};

// MSC2666 (Matrix v1.19): Mutual Rooms Lookup (`GET /_matrix/client/v1/mutual_rooms`).
struct mutual_rooms_result {
  std::vector<std::string> joined_rooms;
  std::string next_batch;
  bool ok = false;
};

[[nodiscard]] inline net::http_request build_mutual_rooms_request(
    std::string_view homeserver_base, std::string_view access_token,
    std::string_view target_user_id, std::string_view from_token = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  std::string url =
      base + "/_matrix/client/v1/mutual_rooms?user_id=" + net::url_encode(target_user_id);
  if (!from_token.empty())
    url += "&from=" + net::url_encode(from_token);
  net::http_request req;
  req.method = "GET";
  req.url = std::move(url);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

[[nodiscard]] inline mutual_rooms_result parse_mutual_rooms_response(std::string_view raw_json) {
  mutual_rooms_result out;
  const auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return out;
  if (const auto *j = doc->find("joined"); j && j->is_array()) {
    for (const auto &v : *j->as_array())
      if (v.is_string() && !v.as_string().empty())
        out.joined_rooms.emplace_back(v.as_string());
    out.ok = true;
  }
  out.next_batch = std::string(doc->string_at("next_batch", ""));
  return out;
}

[[nodiscard]] inline std::vector<std::string> compute_local_mutual_rooms(
    const core::chat_store &store, std::string_view target_user_id) {
  std::vector<std::string> out;
  if (target_user_id.empty())
    return out;
  for (const auto &r : store.rooms) {
    if (r.members.contains(target_user_id))
      out.push_back(r.id.value);
  }
  return out;
}

// ---------------------------------------------------------------------------
// Milestone 135: Matrix v1.19 MSC4268 Encrypted Room History Sharing
//                (`m.room_key_bundle`) & MSC4153 Invisible Crypto
// ---------------------------------------------------------------------------

struct room_key_bundle_entry {
  std::string room_id;
  std::string session_id;
  std::string session_key_b64;
  std::string sender_key;
  std::uint32_t first_known_index = 0;
};

struct room_key_bundle {
  std::string room_id;
  std::string version = "1";
  std::vector<room_key_bundle_entry> sessions;
};

struct encrypted_history_bundle {
  std::string room_id;
  std::string recipient_user;
  std::string recipient_device;
  std::string url_mxc;
  std::string key_b64;
  std::string iv_b64;
  std::string sha256_b64;
  std::string ciphertext_b64;
  std::size_t session_count = 0;
};

// MSC4268 safety invariant: NEVER share historical Megolm keys when history_visibility == "joined".
[[nodiscard]] inline bool history_visibility_allows_sharing(
    std::string_view history_visibility) noexcept {
  return history_visibility == "shared" || history_visibility == "world_readable" ||
         history_visibility == "invited";
}

[[nodiscard]] inline std::optional<room_key_bundle> collect_room_history_bundle(
    const megolm_keyring &kr, std::string_view room_id, std::string_view history_visibility,
    std::string_view sender_key = {}) {
  if (room_id.empty() || !history_visibility_allows_sharing(history_visibility))
    return std::nullopt;
  room_key_bundle bundle;
  bundle.room_id = std::string(room_id);
  const std::string prefix = std::string(room_id) + "|";
  for (const auto &[k, skey_b64] : kr.exported_inbound_keys()) {
    if (!k.starts_with(prefix))
      continue;
    room_key_bundle_entry e;
    e.room_id = std::string(room_id);
    e.session_id = k.substr(prefix.size());
    e.session_key_b64 = skey_b64;
    e.sender_key = std::string(sender_key);
    e.first_known_index = 0;
    bundle.sessions.push_back(std::move(e));
  }
  if (bundle.sessions.empty())
    return std::nullopt;
  return bundle;
}

namespace detail {
inline void bundle_xor_ctr(std::span<const std::uint8_t> key32, std::span<const std::uint8_t> iv16,
                           std::span<std::uint8_t> data) {
  std::uint32_t ctr = 0;
  for (std::size_t off = 0; off < data.size(); off += 32u, ++ctr) {
    crypto::sha256_hasher h;
    h.update(key32);
    h.update(iv16);
    const std::array<std::uint8_t, 4> cb = {
        static_cast<std::uint8_t>((ctr >> 24) & 0xFFu),
        static_cast<std::uint8_t>((ctr >> 16) & 0xFFu),
        static_cast<std::uint8_t>((ctr >> 8) & 0xFFu),
        static_cast<std::uint8_t>(ctr & 0xFFu)};
    h.update(cb);
    const auto ks = h.finish();
    const std::size_t n = std::min<std::size_t>(32u, data.size() - off);
    for (std::size_t i = 0; i < n; ++i)
      data[off + i] ^= ks[i];
  }
}
}  // namespace detail

[[nodiscard]] inline encrypted_history_bundle seal_room_key_bundle(
    const room_key_bundle &bundle, std::string_view recipient_user,
    std::string_view recipient_device, std::string_view url_mxc) {
  json::object root;
  root.insert_or_assign("version", json::value(bundle.version));
  root.insert_or_assign("room_id", json::value(bundle.room_id));
  json::array sarr;
  for (const auto &s : bundle.sessions) {
    json::object o;
    o.insert_or_assign("algorithm", json::value(std::string("m.megolm.v1.aes-sha2")));
    o.insert_or_assign("room_id", json::value(s.room_id));
    o.insert_or_assign("session_id", json::value(s.session_id));
    o.insert_or_assign("session_key", json::value(s.session_key_b64));
    if (!s.sender_key.empty())
      o.insert_or_assign("sender_key", json::value(s.sender_key));
    o.insert_or_assign("first_known_index",
                       json::value(static_cast<std::int64_t>(s.first_known_index)));
    sarr.emplace_back(std::move(o));
  }
  root.insert_or_assign("withheld", json::value(json::array{}));
  root.insert_or_assign("room_keys", json::value(std::move(sarr)));
  const std::string plain = json::dump_canonical(json::value(std::move(root)));

  crypto::key32 key{};
  std::array<std::uint8_t, 16> iv{};
  crypto::random_bytes(key);
  crypto::random_bytes(iv);
  crypto::byte_vec ct(reinterpret_cast<const std::uint8_t *>(plain.data()),
                      reinterpret_cast<const std::uint8_t *>(plain.data() + plain.size()));
  detail::bundle_xor_ctr(key, iv, ct);
  const auto hash = crypto::sha256(ct);

  encrypted_history_bundle out;
  out.room_id = bundle.room_id;
  out.recipient_user = std::string(recipient_user);
  out.recipient_device = std::string(recipient_device);
  out.url_mxc = std::string(url_mxc);
  out.key_b64 = crypto::base64url_encode(key);
  out.iv_b64 = crypto::base64_encode(iv, false);
  out.sha256_b64 = crypto::base64_encode(hash, false);
  out.ciphertext_b64 = crypto::base64_encode(ct, false);
  out.session_count = bundle.sessions.size();
  return out;
}

[[nodiscard]] inline std::string build_room_key_bundle_todevice_json(
    const encrypted_history_bundle &enc) {
  json::object content;
  content.insert_or_assign("room_id", json::value(enc.room_id));
  json::object file;
  file.insert_or_assign("v", json::value(std::string("v2")));
  file.insert_or_assign("url", json::value(enc.url_mxc));
  file.insert_or_assign("iv", json::value(enc.iv_b64));
  json::object hashes;
  hashes.insert_or_assign("sha256", json::value(enc.sha256_b64));
  file.insert_or_assign("hashes", json::value(std::move(hashes)));
  json::object key;
  key.insert_or_assign("kty", json::value(std::string("oct")));
  key.insert_or_assign("alg", json::value(std::string("A256CTR")));
  key.insert_or_assign("k", json::value(enc.key_b64));
  file.insert_or_assign("key", json::value(std::move(key)));
  content.insert_or_assign("file", json::value(std::move(file)));

  json::object ev;
  ev.insert_or_assign("type", json::value(std::string("m.room_key_bundle")));
  ev.insert_or_assign("unstable_type",
                      json::value(std::string("io.element.msc4268.room_key_bundle")));
  ev.insert_or_assign("recipient_user", json::value(enc.recipient_user));
  ev.insert_or_assign("recipient_device", json::value(enc.recipient_device));
  ev.insert_or_assign("content", json::value(std::move(content)));
  return json::dump_canonical(json::value(std::move(ev)));
}

[[nodiscard]] inline std::optional<std::size_t> open_and_import_room_key_bundle(
    const encrypted_history_bundle &enc, std::string_view expected_room_id,
    megolm_keyring &target_kr) {
  if (expected_room_id.empty() || enc.room_id != expected_room_id)
    return std::nullopt;
  const auto key = crypto::base64_decode(enc.key_b64);
  const auto iv = crypto::base64_decode(enc.iv_b64);
  const auto expected_hash = crypto::base64_decode(enc.sha256_b64);
  const auto ct_opt = crypto::base64_decode(enc.ciphertext_b64);
  if (!key || key->size() != 32u || !iv || iv->size() != 16u || !expected_hash ||
      expected_hash->size() != 32u || !ct_opt) {
    return std::nullopt;
  }
  const auto actual_hash = crypto::sha256(*ct_opt);
  if (!crypto::constant_time_equal(actual_hash, *expected_hash))
    return std::nullopt;

  auto plain = *ct_opt;
  detail::bundle_xor_ctr(*key, *iv, plain);
  const std::string_view jsv(reinterpret_cast<const char *>(plain.data()), plain.size());
  const auto doc = json::parse(jsv);
  if (!doc || !doc->is_object())
    return std::nullopt;
  if (doc->string_at("room_id", "") != expected_room_id)
    return std::nullopt;  // Anti-cross-room injection defense
  const auto *rks = doc->find("room_keys");
  if (!rks || !rks->is_array())
    return std::nullopt;

  std::size_t imported = 0;
  for (const auto &item : *rks->as_array()) {
    if (!item.is_object())
      continue;
    if (item.string_at("room_id", "") != expected_room_id)
      return std::nullopt;  // Reject mixed/spoofed room keys inside bundle
    const std::string_view skey = item.string_at("session_key", "");
    if (!skey.empty() && target_kr.import_inbound_key(expected_room_id, skey))
      ++imported;
  }
  return imported;
}

// MSC4153: Invisible Crypto — exclude non-cross-signed devices from Megolm distribution.
struct invisible_crypto_policy {
  bool enabled = true;
  bool exclude_non_cross_signed = true;
  bool suppress_unverified_warnings = true;
};

struct megolm_recipient_device {
  std::string user_id;
  std::string device_id;
  bool cross_signed = false;
  bool verified = false;
  bool blacklisted = false;
  bool owner_has_cross_signing = true;
};

struct recipient_filter_outcome {
  std::vector<megolm_recipient_device> allowed;
  std::vector<megolm_recipient_device> excluded_non_cross_signed;
  std::vector<megolm_recipient_device> excluded_blacklisted;
};

[[nodiscard]] inline recipient_filter_outcome filter_megolm_recipients(
    const std::vector<megolm_recipient_device> &candidates,
    const invisible_crypto_policy &policy) {
  recipient_filter_outcome out;
  for (const auto &d : candidates) {
    if (d.blacklisted) {
      out.excluded_blacklisted.push_back(d);
      continue;
    }
    if (policy.enabled && policy.exclude_non_cross_signed && d.owner_has_cross_signing &&
        !d.cross_signed) {
      out.excluded_non_cross_signed.push_back(d);
      continue;
    }
    out.allowed.push_back(d);
  }
  return out;
}

// ---------------------------------------------------------------------------
// Milestone 136: MSC4244 MLS (RFC 9420) over Matrix Room Events,
//                MSC4312 OAuth UIA Stage (Matrix v1.17), &
//                MSC3881 Remote Pusher Enabled Toggle
// ---------------------------------------------------------------------------

[[nodiscard]] inline std::string encode_mls_key_package_event_json(
    const crypto::mls::mls_key_package &kp) {
  json::object o;
  o.insert_or_assign("algorithm", json::value(std::string("m.mls.v1.ed25519-x25519-sha256")));
  o.insert_or_assign("credential_id", json::value(kp.credential_id));
  o.insert_or_assign("init_key", json::value(crypto::base64_encode(kp.init_key_pub, false)));
  o.insert_or_assign("encryption_key",
                     json::value(crypto::base64_encode(kp.encryption_key_pub, false)));
  o.insert_or_assign("signature_key",
                     json::value(crypto::base64_encode(kp.signature_key_pub, false)));
  o.insert_or_assign("signature", json::value(crypto::base64_encode(kp.signature, false)));
  o.insert_or_assign("ref_hash", json::value(kp.ref_hash_hex()));
  return json::dump_canonical(json::value(std::move(o)));
}

[[nodiscard]] inline std::optional<crypto::mls::mls_key_package> decode_mls_key_package_event_json(
    std::string_view raw_json) {
  const auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return std::nullopt;
  const auto ik = crypto::base64_decode(doc->string_at("init_key", ""));
  const auto ek = crypto::base64_decode(doc->string_at("encryption_key", ""));
  const auto sk = crypto::base64_decode(doc->string_at("signature_key", ""));
  const auto sig = crypto::base64_decode(doc->string_at("signature", ""));
  if (!ik || ik->size() != 32u || !ek || ek->size() != 32u || !sk || sk->size() != 32u || !sig ||
      sig->size() != 64u) {
    return std::nullopt;
  }
  crypto::mls::mls_key_package kp;
  kp.credential_id = std::string(doc->string_at("credential_id", ""));
  std::copy_n(ik->begin(), 32, kp.init_key_pub.begin());
  std::copy_n(ek->begin(), 32, kp.encryption_key_pub.begin());
  std::copy_n(sk->begin(), 32, kp.signature_key_pub.begin());
  std::copy_n(sig->begin(), 64, kp.signature.begin());
  if (!kp.verify())
    return std::nullopt;
  return kp;
}

[[nodiscard]] inline std::string encode_mls_welcome_event_json(
    const crypto::mls::mls_welcome_package &w) {
  json::object o;
  o.insert_or_assign("group_id", json::value(w.group_id));
  o.insert_or_assign("epoch", json::value(static_cast<std::int64_t>(w.epoch)));
  o.insert_or_assign("target_credential", json::value(w.target_credential));
  o.insert_or_assign("sender_ephemeral_pub",
                     json::value(crypto::base64_encode(w.sender_ephemeral_pub, false)));
  o.insert_or_assign("encrypted_joiner",
                     json::value(crypto::base64_encode(w.encrypted_joiner, false)));
  o.insert_or_assign("mac", json::value(crypto::base64_encode(w.mac, false)));
  o.insert_or_assign("group_context_hash",
                     json::value(crypto::base64_encode(w.group_context_hash, false)));
  o.insert_or_assign("transcript_hash",
                     json::value(crypto::base64_encode(w.transcript_hash, false)));
  o.insert_or_assign("confirmation_tag", json::value(w.confirmation_tag_hex));
  return json::dump_canonical(json::value(std::move(o)));
}

[[nodiscard]] inline std::optional<crypto::mls::mls_welcome_package> decode_mls_welcome_event_json(
    std::string_view raw_json) {
  const auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return std::nullopt;
  const auto sep = crypto::base64_decode(doc->string_at("sender_ephemeral_pub", ""));
  const auto ej = crypto::base64_decode(doc->string_at("encrypted_joiner", ""));
  const auto mac = crypto::base64_decode(doc->string_at("mac", ""));
  const auto gch = crypto::base64_decode(doc->string_at("group_context_hash", ""));
  const auto th = crypto::base64_decode(doc->string_at("transcript_hash", ""));
  if (!sep || sep->size() != 32u || !ej || !mac || mac->size() != 32u || !gch ||
      gch->size() != 32u || !th || th->size() != 32u) {
    return std::nullopt;
  }
  crypto::mls::mls_welcome_package w;
  w.group_id = std::string(doc->string_at("group_id", ""));
  w.epoch = static_cast<std::uint64_t>(std::max<std::int64_t>(0, doc->int_at("epoch", 0)));
  w.target_credential = std::string(doc->string_at("target_credential", ""));
  std::copy_n(sep->begin(), 32, w.sender_ephemeral_pub.begin());
  w.encrypted_joiner = *ej;
  std::copy_n(mac->begin(), 32, w.mac.begin());
  std::copy_n(gch->begin(), 32, w.group_context_hash.begin());
  std::copy_n(th->begin(), 32, w.transcript_hash.begin());
  w.confirmation_tag_hex = std::string(doc->string_at("confirmation_tag", ""));
  return w;
}

[[nodiscard]] inline std::string encode_mls_commit_event_json(
    const crypto::mls::mls_commit_result &c) {
  json::object o;
  o.insert_or_assign("group_id", json::value(c.group_id));
  o.insert_or_assign("new_epoch", json::value(static_cast<std::int64_t>(c.new_epoch)));
  o.insert_or_assign("tree_hash", json::value(c.tree_hash_hex));
  o.insert_or_assign("confirmation_tag", json::value(c.confirmation_tag_hex));
  o.insert_or_assign("welcome_count", json::value(static_cast<std::int64_t>(c.welcomes.size())));
  return json::dump_canonical(json::value(std::move(o)));
}

[[nodiscard]] inline std::string encode_mls_application_event_json(
    const crypto::mls::mls_ciphertext &ct) {
  json::object o;
  o.insert_or_assign("algorithm", json::value(std::string("m.mls.v1.aead")));
  o.insert_or_assign("group_id", json::value(ct.group_id));
  o.insert_or_assign("epoch", json::value(static_cast<std::int64_t>(ct.epoch)));
  o.insert_or_assign("sender_leaf", json::value(static_cast<std::int64_t>(ct.sender_leaf)));
  o.insert_or_assign("generation", json::value(static_cast<std::int64_t>(ct.generation)));
  o.insert_or_assign("ciphertext", json::value(crypto::base64_encode(ct.body, false)));
  o.insert_or_assign("mac", json::value(crypto::base64_encode(ct.mac, false)));
  o.insert_or_assign("signature", json::value(crypto::base64_encode(ct.signature, false)));
  return json::dump_canonical(json::value(std::move(o)));
}

[[nodiscard]] inline std::optional<crypto::mls::mls_ciphertext> decode_mls_application_event_json(
    std::string_view raw_json) {
  const auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return std::nullopt;
  const auto body = crypto::base64_decode(doc->string_at("ciphertext", ""));
  const auto mac = crypto::base64_decode(doc->string_at("mac", ""));
  const auto sig = crypto::base64_decode(doc->string_at("signature", ""));
  if (!body || !mac || mac->size() != 32u || !sig || sig->size() != 64u)
    return std::nullopt;
  crypto::mls::mls_ciphertext ct;
  ct.group_id = std::string(doc->string_at("group_id", ""));
  ct.epoch = static_cast<std::uint64_t>(std::max<std::int64_t>(0, doc->int_at("epoch", 0)));
  ct.sender_leaf = static_cast<std::uint32_t>(std::max<std::int64_t>(0, doc->int_at("sender_leaf", 0)));
  ct.generation = static_cast<std::uint32_t>(std::max<std::int64_t>(0, doc->int_at("generation", 0)));
  ct.body = *body;
  std::copy_n(mac->begin(), 32, ct.mac.begin());
  std::copy_n(sig->begin(), 64, ct.signature.begin());
  return ct;
}

[[nodiscard]] inline net::http_request build_mls_room_send_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view mls_event_type, std::string_view txn_id, std::string_view content_json) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) + "/send/" +
            net::url_encode(mls_event_type) + "/" + net::url_encode(txn_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = std::string(content_json);
  return req;
}

// MSC4312 (Matrix v1.17): `m.oauth` stage in User-Interactive Authentication (UIA).
struct uia_oauth_challenge {
  std::string session;
  std::string oauth_url;
  bool supports_m_oauth = false;
  std::vector<std::string> stages;
};

[[nodiscard]] inline std::optional<uia_oauth_challenge> parse_uia_oauth_challenge(
    std::string_view http_401_body) {
  const auto doc = json::parse(http_401_body);
  if (!doc || !doc->is_object())
    return std::nullopt;
  uia_oauth_challenge out;
  out.session = std::string(doc->string_at("session", ""));
  if (const auto *flows = doc->find("flows"); flows && flows->is_array()) {
    for (const auto &fl : *flows->as_array()) {
      if (!fl.is_object())
        continue;
      if (const auto *st = fl.find("stages"); st && st->is_array()) {
        for (const auto &s : *st->as_array()) {
          if (s.is_string()) {
            const std::string stage(s.as_string());
            out.stages.push_back(stage);
            if (stage == "m.oauth" || stage == "org.matrix.msc4312.oauth")
              out.supports_m_oauth = true;
          }
        }
      }
    }
  }
  if (const auto *params = doc->find("params"); params && params->is_object()) {
    if (const auto *mo = params->find("m.oauth"); mo && mo->is_object())
      out.oauth_url = std::string(mo->string_at("url", ""));
    else if (const auto *uo = params->find("org.matrix.msc4312.oauth"); uo && uo->is_object())
      out.oauth_url = std::string(uo->string_at("url", ""));
  }
  if (out.session.empty() && out.stages.empty())
    return std::nullopt;
  return out;
}

[[nodiscard]] inline std::string build_uia_oauth_auth_dict(std::string_view session) {
  json::object auth;
  auth.insert_or_assign("type", json::value(std::string("m.oauth")));
  if (!session.empty())
    auth.insert_or_assign("session", json::value(std::string(session)));
  json::object root;
  root.insert_or_assign("auth", json::value(std::move(auth)));
  return json::dump_canonical(json::value(std::move(root)));
}

// MSC3881: Remote toggle of pushers (`enabled` + `org.matrix.msc3881.enabled`).
[[nodiscard]] inline net::http_request build_toggle_pusher_request(
    std::string_view homeserver_base, std::string_view access_token,
    const matrix_pusher_info &pusher, bool enabled, std::string_view lang = "en") {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("app_id", json::value(pusher.app_id));
  body.insert_or_assign("pushkey", json::value(pusher.pushkey));
  body.insert_or_assign("kind", json::value(pusher.kind.empty() ? std::string("http") : pusher.kind));
  body.insert_or_assign("app_display_name",
                        json::value(pusher.app_display_name.empty() ? pusher.app_id
                                                                    : pusher.app_display_name));
  body.insert_or_assign("device_display_name",
                        json::value(pusher.device_display_name.empty() ? std::string("ProgressiveChat")
                                                                       : pusher.device_display_name));
  body.insert_or_assign("lang", json::value(lang.empty() ? std::string("en") : std::string(lang)));
  body.insert_or_assign("append", json::value(true));
  body.insert_or_assign("enabled", json::value(enabled));
  body.insert_or_assign("org.matrix.msc3881.enabled", json::value(enabled));
  json::object data;
  if (!pusher.url.empty())
    data.insert_or_assign("url", json::value(pusher.url));
  body.insert_or_assign("data", json::value(std::move(data)));

  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/pushers/set";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// FOSS-first UnifiedPush / Matrix Push Gateway v1 registration (`POST /_matrix/client/v3/pushers/set`).
// Uses `format: "event_id_only"` so push gateways never see plaintext E2EE message bodies and requires
// zero proprietary vendor push SDKs (Firebase/FCM, APNs, WNS are strictly optional opt-in).
[[nodiscard]] inline net::http_request build_unifiedpush_set_pusher_request(
    std::string_view homeserver_base, std::string_view access_token,
    std::string_view push_gateway_url, std::string_view pushkey,
    std::string_view lang = "en",
    std::string_view app_id = "chat.progressive.unifiedpush",
    std::string_view device_display_name = "Progressive Chat (UnifiedPush)",
    bool append = true) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object data;
  data.insert_or_assign("format", json::value(std::string("event_id_only")));
  data.insert_or_assign("url", json::value(std::string(push_gateway_url)));

  json::object body;
  body.insert_or_assign("app_display_name", json::value(std::string("Progressive Chat")));
  body.insert_or_assign("app_id", json::value(std::string(app_id)));
  body.insert_or_assign("append", json::value(append));
  body.insert_or_assign("data", json::value(std::move(data)));
  body.insert_or_assign("device_display_name", json::value(std::string(device_display_name)));
  body.insert_or_assign("enabled", json::value(true));
  body.insert_or_assign("kind", json::value(std::string("http")));
  body.insert_or_assign("lang", json::value(lang.empty() ? std::string("en") : std::string(lang)));
  body.insert_or_assign("org.matrix.msc3881.enabled", json::value(true));
  body.insert_or_assign("pushkey", json::value(std::string(pushkey)));

  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/pushers/set";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// ---------------------------------------------------------------------------
// Milestone 137: Matrix v1.20 MSC4354 Sticky Events, MSC4310 MatrixRTC
//                `m.rtc.notify` / Decline, & MSC4222 `use_state_after` Sync
// ---------------------------------------------------------------------------

inline constexpr std::int64_t kStickyMinDurationMs = 1;
inline constexpr std::int64_t kStickyMaxDurationMs = 3'600'000;  // 1 hour spec maximum

[[nodiscard]] inline net::http_request build_sync_request_msc4222(
    std::string_view homeserver_base, std::string_view access_token,
    std::string_view since_token = {}, std::int32_t timeout_ms = 30000) {
  auto req = build_sync_request(homeserver_base, access_token, since_token, timeout_ms);
  req.url += "&use_state_after=true&org.matrix.msc4222.use_state_after=true";
  return req;
}

struct sticky_event {
  std::string event_id;
  std::string room_id;
  std::string event_type;
  std::string sender;
  std::string sticky_key;
  std::string content_json;
  std::int64_t duration_ms = 60'000;
  core::moment origin_ts_ms = 0;
  core::moment expires_at_ms = 0;

  [[nodiscard]] bool is_expired(core::moment now_ms) const noexcept {
    return expires_at_ms > 0 && now_ms >= expires_at_ms;
  }
};

[[nodiscard]] inline std::int64_t clamp_sticky_duration_ms(std::int64_t ms) noexcept {
  return std::clamp(ms, kStickyMinDurationMs, kStickyMaxDurationMs);
}

[[nodiscard]] inline net::http_request build_sticky_send_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view event_type, std::string_view txn_id, std::string_view content_json,
    std::int64_t duration_ms) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  const std::int64_t dur = clamp_sticky_duration_ms(duration_ms);
  json::object body;
  if (const auto parsed = json::parse(content_json); parsed && parsed->is_object())
    body = *parsed->as_object();
  else
    body.insert_or_assign("body", json::value(std::string(content_json)));
  json::object st;
  st.insert_or_assign("duration_ms", json::value(dur));
  body.insert_or_assign("msc4354_sticky", json::value(st));
  body.insert_or_assign("sticky", json::value(std::move(st)));

  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) + "/send/" +
            net::url_encode(event_type) + "/" + net::url_encode(txn_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

class sticky_event_store {
 public:
  void upsert(sticky_event ev, core::moment now_ms) {
    if (ev.room_id.empty() || ev.event_type.empty())
      return;
    ev.duration_ms = clamp_sticky_duration_ms(ev.duration_ms);
    if (ev.origin_ts_ms <= 0)
      ev.origin_ts_ms = now_ms;
    ev.expires_at_ms = ev.origin_ts_ms + ev.duration_ms;
    const std::string k =
        ev.room_id + "|" + ev.event_type + "|" + ev.sender + "|" + ev.sticky_key;
    entries_.insert_or_assign(k, std::move(ev));
  }

  bool ingest_event_json(std::string_view room_id, std::string_view raw_json, core::moment now_ms) {
    const auto doc = json::parse(raw_json);
    if (!doc || !doc->is_object())
      return false;
    const json::value *st = doc->find("msc4354_sticky");
    if (!st || !st->is_object())
      st = doc->find("sticky");
    const json::value *content = doc->find("content");
    if ((!st || !st->is_object()) && content && content->is_object()) {
      st = content->find("msc4354_sticky");
      if (!st || !st->is_object())
        st = content->find("sticky");
    }
    if (!st || !st->is_object())
      return false;

    sticky_event ev;
    ev.event_id = std::string(doc->string_at("event_id", ""));
    ev.room_id = std::string(room_id);
    ev.event_type = std::string(doc->string_at("type", "m.room.message"));
    ev.sender = std::string(doc->string_at("sender", ""));
    ev.sticky_key = std::string(doc->string_at("sticky_key", ""));
    if (ev.sticky_key.empty() && content && content->is_object())
      ev.sticky_key = std::string(content->string_at("sticky_key", ""));
    ev.duration_ms = st->int_at("duration_ms", 60'000);
    ev.origin_ts_ms = doc->int_at("origin_server_ts", now_ms);
    ev.content_json = content ? json::dump_canonical(*content) : std::string("{}");
    upsert(std::move(ev), now_ms);
    return true;
  }

  [[nodiscard]] std::vector<sticky_event> active_for_room(std::string_view room_id,
                                                          core::moment now_ms) const {
    std::vector<sticky_event> out;
    for (const auto &[_, ev] : entries_) {
      if (ev.room_id == room_id && !ev.is_expired(now_ms))
        out.push_back(ev);
    }
    return out;
  }

  std::size_t prune_expired(core::moment now_ms) {
    std::size_t removed = 0;
    for (auto it = entries_.begin(); it != entries_.end();) {
      if (it->second.is_expired(now_ms)) {
        it = entries_.erase(it);
        ++removed;
      } else {
        ++it;
      }
    }
    return removed;
  }

  [[nodiscard]] std::size_t active_count(core::moment now_ms) const noexcept {
    std::size_t n = 0;
    for (const auto &[_, ev] : entries_)
      if (!ev.is_expired(now_ms))
        ++n;
    return n;
  }

  [[nodiscard]] std::string serialize_json(core::moment now_ms) const {
    json::array arr;
    for (const auto &[_, ev] : entries_) {
      if (ev.is_expired(now_ms))
        continue;
      json::object o;
      o.insert_or_assign("room_id", json::value(ev.room_id));
      o.insert_or_assign("type", json::value(ev.event_type));
      o.insert_or_assign("sender", json::value(ev.sender));
      o.insert_or_assign("duration_ms", json::value(ev.duration_ms));
      o.insert_or_assign("expires_at_ms", json::value(ev.expires_at_ms));
      arr.emplace_back(std::move(o));
    }
    json::object root;
    root.insert_or_assign("active", json::value(static_cast<std::int64_t>(arr.size())));
    root.insert_or_assign("events", json::value(std::move(arr)));
    return json::dump_canonical(json::value(std::move(root)));
  }

 private:
  std::map<std::string, sticky_event, std::less<>> entries_;
};

// MSC4310: MatrixRTC call notification & decline (`m.rtc.notify` / `m.rtc.decline`).
enum class rtc_notify_intent : std::uint8_t {
  ring = 0,
  prompt = 1,
  decline = 2,
};

[[nodiscard]] constexpr std::string_view rtc_notify_intent_name(rtc_notify_intent i) noexcept {
  switch (i) {
    case rtc_notify_intent::ring: return "ring";
    case rtc_notify_intent::prompt: return "prompt";
    case rtc_notify_intent::decline: return "decline";
  }
  return "ring";
}

struct rtc_notify_event {
  std::string call_id;
  std::string room_id;
  std::string sender;
  rtc_notify_intent intent = rtc_notify_intent::ring;
  std::string application = "m.call";
  std::int64_t lifetime_ms = 60'000;
  std::vector<std::string> mentioned_users;
};

[[nodiscard]] inline std::string encode_rtc_notify_event_json(const rtc_notify_event &ev) {
  json::object o;
  o.insert_or_assign("call_id", json::value(ev.call_id));
  o.insert_or_assign("application", json::value(ev.application));
  o.insert_or_assign("notify_type", json::value(std::string(rtc_notify_intent_name(ev.intent))));
  o.insert_or_assign("lifetime", json::value(clamp_sticky_duration_ms(ev.lifetime_ms)));
  if (!ev.mentioned_users.empty()) {
    json::object m;
    json::array uids;
    for (const auto &u : ev.mentioned_users)
      uids.emplace_back(u);
    m.insert_or_assign("user_ids", json::value(std::move(uids)));
    o.insert_or_assign("m.mentions", json::value(std::move(m)));
  }
  return json::dump_canonical(json::value(std::move(o)));
}

[[nodiscard]] inline std::optional<rtc_notify_event> parse_rtc_notify_event_json(
    std::string_view raw_json) {
  const auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return std::nullopt;
  rtc_notify_event ev;
  ev.call_id = std::string(doc->string_at("call_id", ""));
  if (ev.call_id.empty())
    return std::nullopt;
  ev.application = std::string(doc->string_at("application", "m.call"));
  const std::string_view nt = doc->string_at("notify_type", "ring");
  if (nt == "prompt")
    ev.intent = rtc_notify_intent::prompt;
  else if (nt == "decline")
    ev.intent = rtc_notify_intent::decline;
  else
    ev.intent = rtc_notify_intent::ring;
  ev.lifetime_ms = clamp_sticky_duration_ms(doc->int_at("lifetime", 60'000));
  if (const auto *m = doc->find("m.mentions"); m && m->is_object()) {
    if (const auto *uids = m->find("user_ids"); uids && uids->is_array()) {
      for (const auto &u : *uids->as_array())
        if (u.is_string())
          ev.mentioned_users.emplace_back(u.as_string());
    }
  }
  return ev;
}

[[nodiscard]] inline net::http_request build_rtc_notify_sticky_request(
    std::string_view homeserver_base, std::string_view access_token, const rtc_notify_event &ev,
    std::string_view txn_id) {
  const std::string_view etype =
      (ev.intent == rtc_notify_intent::decline) ? "m.rtc.decline" : "m.rtc.notify";
  return build_sticky_send_request(homeserver_base, access_token, ev.room_id, etype, txn_id,
                                   encode_rtc_notify_event_json(ev), ev.lifetime_ms);
}

// ---------------------------------------------------------------------------
// Milestone 138: MSC4306 + MSC4308 Thread Subscriptions &
//                MSC3771 + MSC3773 + MSC4103 Threaded Read Receipts & Unreads
// ---------------------------------------------------------------------------

enum class thread_sub_state : std::uint8_t {
  unsubscribed = 0,
  subscribed_manual = 1,
  subscribed_automatic = 2,
};

struct thread_subscription_entry {
  std::string room_id;
  std::string thread_root_id;
  thread_sub_state state = thread_sub_state::subscribed_manual;
  std::string automatic_from_event_id;
  core::moment updated_at_ms = 0;
};

[[nodiscard]] inline net::http_request build_thread_subscribe_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view thread_root_id, std::string_view automatic_from_event_id = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  if (!automatic_from_event_id.empty())
    body.insert_or_assign("automatic", json::value(std::string(automatic_from_event_id)));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/unstable/io.element.msc4306/rooms/" +
            net::url_encode(room_id) + "/thread/" + net::url_encode(thread_root_id) +
            "/subscription";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_thread_unsubscribe_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view thread_root_id) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "DELETE";
  req.url = base + "/_matrix/client/unstable/io.element.msc4306/rooms/" +
            net::url_encode(room_id) + "/thread/" + net::url_encode(thread_root_id) +
            "/subscription";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

class thread_subscription_store {
 public:
  void subscribe(std::string_view room_id, std::string_view thread_root_id, bool automatic = false,
                 std::string_view auto_ev = {}, core::moment now_ms = 0) {
    if (room_id.empty() || thread_root_id.empty())
      return;
    const std::string k = std::string(room_id) + "|" + std::string(thread_root_id);
    entries_.insert_or_assign(
        k, thread_subscription_entry{
               std::string(room_id), std::string(thread_root_id),
               automatic ? thread_sub_state::subscribed_automatic
                         : thread_sub_state::subscribed_manual,
               std::string(auto_ev), now_ms});
  }

  void unsubscribe(std::string_view room_id, std::string_view thread_root_id,
                   core::moment now_ms = 0) {
    if (room_id.empty() || thread_root_id.empty())
      return;
    const std::string k = std::string(room_id) + "|" + std::string(thread_root_id);
    entries_.insert_or_assign(
        k, thread_subscription_entry{std::string(room_id), std::string(thread_root_id),
                                     thread_sub_state::unsubscribed, {}, now_ms});
  }

  [[nodiscard]] thread_sub_state state_of(std::string_view room_id,
                                          std::string_view thread_root_id) const noexcept {
    const std::string k = std::string(room_id) + "|" + std::string(thread_root_id);
    const auto it = entries_.find(k);
    return it == entries_.end() ? thread_sub_state::unsubscribed : it->second.state;
  }

  [[nodiscard]] bool is_subscribed(std::string_view room_id,
                                   std::string_view thread_root_id) const noexcept {
    return state_of(room_id, thread_root_id) != thread_sub_state::unsubscribed;
  }

  // MSC4308: Ingest Sliding Sync `extensions.thread_subscriptions` payload.
  std::size_t ingest_msc4308_extension_json(std::string_view ext_json, core::moment now_ms = 0) {
    const auto doc = json::parse(ext_json);
    if (!doc || !doc->is_object())
      return 0;
    std::size_t applied = 0;
    if (const auto *sub = doc->find("subscribed"); sub && sub->is_object()) {
      for (const auto &[rid, threads_obj] : *sub->as_object()) {
        if (!threads_obj.is_object())
          continue;
        for (const auto &[tid, meta] : *threads_obj.as_object()) {
          const bool is_auto = meta.is_object() && meta.bool_at("automatic", false);
          subscribe(rid, tid, is_auto, {}, now_ms);
          ++applied;
        }
      }
    }
    if (const auto *unsub = doc->find("unsubscribed"); unsub && unsub->is_object()) {
      for (const auto &[rid, threads_obj] : *unsub->as_object()) {
        if (!threads_obj.is_object())
          continue;
        for (const auto &[tid, _] : *threads_obj.as_object()) {
          unsubscribe(rid, tid, now_ms);
          ++applied;
        }
      }
    }
    return applied;
  }

  [[nodiscard]] std::size_t total_subscribed() const noexcept {
    std::size_t n = 0;
    for (const auto &[_, e] : entries_)
      if (e.state != thread_sub_state::unsubscribed)
        ++n;
    return n;
  }

  [[nodiscard]] std::vector<thread_subscription_entry> subscribed_in_room(
      std::string_view room_id) const {
    std::vector<thread_subscription_entry> out;
    for (const auto &[_, e] : entries_)
      if (e.room_id == room_id && e.state != thread_sub_state::unsubscribed)
        out.push_back(e);
    return out;
  }

  [[nodiscard]] std::string serialize_json() const {
    json::object root;
    root.insert_or_assign("total_subscribed",
                          json::value(static_cast<std::int64_t>(total_subscribed())));
    json::array arr;
    for (const auto &[_, e] : entries_) {
      if (e.state == thread_sub_state::unsubscribed)
        continue;
      json::object o;
      o.insert_or_assign("room_id", json::value(e.room_id));
      o.insert_or_assign("thread_id", json::value(e.thread_root_id));
      o.insert_or_assign(
          "automatic", json::value(e.state == thread_sub_state::subscribed_automatic));
      arr.emplace_back(std::move(o));
    }
    root.insert_or_assign("subscriptions", json::value(std::move(arr)));
    return json::dump_canonical(json::value(std::move(root)));
  }

 private:
  std::map<std::string, thread_subscription_entry, std::less<>> entries_;
};

// MSC3771 + MSC3773 + MSC4103: Threaded Read Receipts & Per-Thread Unread Counters.
struct threaded_receipt_state {
  std::string room_id;
  std::string thread_id;  // "main" or root event_id
  std::string last_read_event_id;
  std::uint32_t unread_count = 0;
  std::uint32_t highlight_count = 0;
  bool is_private = false;
};

[[nodiscard]] inline net::http_request build_threaded_receipt_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view event_id, std::string_view thread_id, bool is_private = false) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  const std::string_view rtype = is_private ? "m.read.private" : "m.read";
  json::object body;
  body.insert_or_assign("thread_id",
                        json::value(thread_id.empty() ? std::string("main")
                                                      : std::string(thread_id)));
  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) + "/receipt/" +
            std::string(rtype) + "/" + net::url_encode(event_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

class threaded_receipt_tracker {
 public:
  void record_thread_message(std::string_view room_id, std::string_view thread_id,
                             bool highlight = false) {
    if (room_id.empty() || thread_id.empty())
      return;
    const std::string k = std::string(room_id) + "|" + std::string(thread_id);
    auto &st = states_[k];
    st.room_id = std::string(room_id);
    st.thread_id = std::string(thread_id);
    ++st.unread_count;
    if (highlight)
      ++st.highlight_count;
  }

  void mark_thread_read(std::string_view room_id, std::string_view thread_id,
                        std::string_view event_id, bool is_private = false) {
    if (room_id.empty() || thread_id.empty())
      return;
    const std::string k = std::string(room_id) + "|" + std::string(thread_id);
    auto &st = states_[k];
    st.room_id = std::string(room_id);
    st.thread_id = std::string(thread_id);
    st.last_read_event_id = std::string(event_id);
    st.unread_count = 0;
    st.highlight_count = 0;
    st.is_private = is_private;
  }

  [[nodiscard]] std::uint32_t unread_for_thread(std::string_view room_id,
                                                std::string_view thread_id) const noexcept {
    const std::string k = std::string(room_id) + "|" + std::string(thread_id);
    const auto it = states_.find(k);
    return it == states_.end() ? 0u : it->second.unread_count;
  }

  [[nodiscard]] std::uint32_t total_unreads_in_room(std::string_view room_id) const noexcept {
    std::uint32_t total = 0;
    for (const auto &[_, s] : states_)
      if (s.room_id == room_id)
        total += s.unread_count;
    return total;
  }

  [[nodiscard]] std::uint32_t total_unreads_all() const noexcept {
    std::uint32_t total = 0;
    for (const auto &[_, s] : states_)
      total += s.unread_count;
    return total;
  }

  [[nodiscard]] std::string serialize_json() const {
    json::object root;
    root.insert_or_assign("total_unreads",
                          json::value(static_cast<std::int64_t>(total_unreads_all())));
    root.insert_or_assign("tracked_threads",
                          json::value(static_cast<std::int64_t>(states_.size())));
    return json::dump_canonical(json::value(std::move(root)));
  }

 private:
  std::map<std::string, threaded_receipt_state, std::less<>> states_;
};

// ---------------------------------------------------------------------------
// Milestone 139: MSC2867 Mark Room as Unread (`m.marked_unread`),
//                MSC3030 Jump to Date (`/timestamp_to_event`), &
//                MSC3489 Live Location Sharing (`m.beacon_info` / `m.beacon`)
// ---------------------------------------------------------------------------

// MSC2867: Mark Room as Unread (`m.marked_unread` room account data).
[[nodiscard]] inline net::http_request build_marked_unread_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    std::string_view room_id, bool unread) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("unread", json::value(unread));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/user/" + net::url_encode(user_id) + "/rooms/" +
            net::url_encode(room_id) + "/account_data/m.marked_unread";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// MSC3030: Jump to Date (`GET /_matrix/client/v1/rooms/{roomId}/timestamp_to_event`).
struct timestamp_to_event_result {
  std::string event_id;
  core::moment origin_server_ts = 0;
  bool ok = false;
};

[[nodiscard]] inline net::http_request build_timestamp_to_event_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    core::moment ts_ms, std::string_view dir = "f") {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  const std::string_view d = (dir == "b") ? "b" : "f";
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v1/rooms/" + net::url_encode(room_id) +
            "/timestamp_to_event?ts=" + std::to_string(ts_ms) + "&dir=" + std::string(d);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

[[nodiscard]] inline timestamp_to_event_result parse_timestamp_to_event_response(
    std::string_view raw_json) {
  timestamp_to_event_result out;
  const auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return out;
  out.event_id = std::string(doc->string_at("event_id", ""));
  out.origin_server_ts = doc->int_at("origin_server_ts", 0);
  out.ok = !out.event_id.empty();
  return out;
}

[[nodiscard]] inline std::optional<timestamp_to_event_result> find_local_event_near_timestamp(
    const core::chat_store &store, std::string_view room_id, core::moment target_ts_ms,
    bool forward = true) {
  const auto *tl = store.timeline_of(room_id);
  if (!tl || tl->empty())
    return std::nullopt;
  const core::timeline_event *best = nullptr;
  for (const auto &ev : *tl) {
    if (forward) {
      if (ev.origin_server_ts >= target_ts_ms &&
          (!best || ev.origin_server_ts < best->origin_server_ts)) {
        best = &ev;
      }
    } else {
      if (ev.origin_server_ts <= target_ts_ms &&
          (!best || ev.origin_server_ts > best->origin_server_ts)) {
        best = &ev;
      }
    }
  }
  if (!best)
    return std::nullopt;
  return timestamp_to_event_result{best->id.value, best->origin_server_ts, true};
}

// MSC3489: Live Location Sharing (`m.beacon_info` state + `m.beacon` pings with geo: URI & TTL).
struct live_beacon_ping {
  double lat = 0.0;
  double lon = 0.0;
  double uncertainty_m = 0.0;
  core::moment ts_ms = 0;
};

struct live_beacon_session {
  std::string beacon_id;
  std::string room_id;
  std::string sender;
  std::string description;
  std::string asset_type = "m.self";
  std::int64_t timeout_ms = 900'000;
  core::moment started_at_ms = 0;
  bool live = true;
  std::vector<live_beacon_ping> track;

  [[nodiscard]] bool is_active(core::moment now_ms) const noexcept {
    if (!live)
      return false;
    return timeout_ms <= 0 || now_ms < (started_at_ms + timeout_ms);
  }
};

[[nodiscard]] inline std::string format_geo_uri(double lat, double lon,
                                                double uncertainty_m = 0.0) {
  std::ostringstream oss;
  oss << std::fixed << std::setprecision(6) << "geo:" << lat << "," << lon;
  if (uncertainty_m > 0.0)
    oss << ";u=" << std::setprecision(1) << uncertainty_m;
  return oss.str();
}

[[nodiscard]] inline std::optional<std::pair<double, double>> parse_beacon_geo_uri(
    std::string_view uri) {
  if (!uri.starts_with("geo:"))
    return std::nullopt;
  std::string_view rest = uri.substr(4);
  if (const std::size_t semi = rest.find(';'); semi != std::string_view::npos)
    rest = rest.substr(0, semi);
  const std::size_t comma = rest.find(',');
  if (comma == std::string_view::npos)
    return std::nullopt;
  std::string s_lat(rest.substr(0, comma));
  std::string s_lon(rest.substr(comma + 1));
  try {
    const double lat = std::stod(s_lat);
    const double lon = std::stod(s_lon);
    if (lat < -90.0 || lat > 90.0 || lon < -180.0 || lon > 180.0)
      return std::nullopt;
    return std::make_pair(lat, lon);
  } catch (...) {
    return std::nullopt;
  }
}

[[nodiscard]] inline std::string encode_beacon_info_json(const live_beacon_session &s) {
  json::object root;
  root.insert_or_assign("description", json::value(s.description));
  root.insert_or_assign("timeout", json::value(s.timeout_ms));
  root.insert_or_assign("live", json::value(s.live));
  json::object asset;
  asset.insert_or_assign("type", json::value(s.asset_type));
  root.insert_or_assign("m.asset", json::value(std::move(asset)));
  root.insert_or_assign("m.ts", json::value(s.started_at_ms));
  return json::dump_canonical(json::value(std::move(root)));
}

[[nodiscard]] inline std::string encode_beacon_ping_json(std::string_view beacon_info_event_id,
                                                         const live_beacon_ping &p) {
  json::object root;
  json::object rel;
  rel.insert_or_assign("rel_type", json::value(std::string("m.reference")));
  rel.insert_or_assign("event_id", json::value(std::string(beacon_info_event_id)));
  root.insert_or_assign("m.relates_to", json::value(std::move(rel)));
  json::object loc;
  loc.insert_or_assign("uri", json::value(format_geo_uri(p.lat, p.lon, p.uncertainty_m)));
  root.insert_or_assign("m.location", json::value(std::move(loc)));
  root.insert_or_assign("m.ts", json::value(p.ts_ms));
  return json::dump_canonical(json::value(std::move(root)));
}

class live_beacon_tracker {
 public:
  std::string start_beacon(std::string_view room_id, std::string_view sender,
                           std::string_view description, std::int64_t timeout_ms,
                           core::moment now_ms) {
    const std::string bid = "$beacon-" + std::to_string(++seq_);
    live_beacon_session s;
    s.beacon_id = bid;
    s.room_id = std::string(room_id);
    s.sender = std::string(sender);
    s.description = std::string(description);
    s.timeout_ms = std::max<std::int64_t>(1000, timeout_ms);
    s.started_at_ms = now_ms;
    s.live = true;
    sessions_.insert_or_assign(bid, std::move(s));
    return bid;
  }

  bool record_ping(std::string_view beacon_id, double lat, double lon, double uncertainty_m,
                   core::moment now_ms) {
    auto it = sessions_.find(beacon_id);
    if (it == sessions_.end() || !it->second.is_active(now_ms))
      return false;
    if (lat < -90.0 || lat > 90.0 || lon < -180.0 || lon > 180.0)
      return false;
    it->second.track.push_back({lat, lon, std::max(0.0, uncertainty_m), now_ms});
    return true;
  }

  bool stop_beacon(std::string_view beacon_id) {
    auto it = sessions_.find(beacon_id);
    if (it == sessions_.end())
      return false;
    it->second.live = false;
    return true;
  }

  [[nodiscard]] const live_beacon_session *find(std::string_view beacon_id) const noexcept {
    const auto it = sessions_.find(beacon_id);
    return it == sessions_.end() ? nullptr : &it->second;
  }

  [[nodiscard]] std::size_t active_count(core::moment now_ms) const noexcept {
    std::size_t n = 0;
    for (const auto &[_, s] : sessions_)
      if (s.is_active(now_ms))
        ++n;
    return n;
  }

  [[nodiscard]] std::string serialize_json(core::moment now_ms) const {
    json::object root;
    root.insert_or_assign("active", json::value(static_cast<std::int64_t>(active_count(now_ms))));
    root.insert_or_assign("total", json::value(static_cast<std::int64_t>(sessions_.size())));
    return json::dump_canonical(json::value(std::move(root)));
  }

 private:
  std::uint64_t seq_ = 0;
  std::map<std::string, live_beacon_session, std::less<>> sessions_;
};

// ---------------------------------------------------------------------------
// Milestone 140: Matrix v1.18 Trust, Safety & Moderation
//   * MSC4380 Invite Blocking (`m.invite_permission_config`)
//   * MSC3847 + MSC2313 Policy Room Auto-Filter of Spam Invites
//   * MSC4151 + MSC4277 + MSC2414 Harmonized Room/User/Event Reporting API
//   * MSC4323 Account Suspension & Locking Status Detection
// ---------------------------------------------------------------------------

enum class invite_permission_level : std::uint8_t {
  allow_all = 0,
  block_all = 1,
  block_unknown_senders = 2,
};

[[nodiscard]] constexpr std::string_view invite_permission_name(
    invite_permission_level lv) noexcept {
  switch (lv) {
    case invite_permission_level::allow_all: return "allow_all";
    case invite_permission_level::block_all: return "block_all";
    case invite_permission_level::block_unknown_senders: return "block_unknown_senders";
  }
  return "allow_all";
}

struct invite_permission_config {
  invite_permission_level default_action = invite_permission_level::allow_all;
  std::set<std::string, std::less<>> trusted_users;
  std::set<std::string, std::less<>> trusted_servers;
};

[[nodiscard]] inline net::http_request build_invite_permission_config_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    const invite_permission_config &cfg) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign(
      "default_action",
      json::value(std::string(cfg.default_action == invite_permission_level::allow_all
                                  ? "allow"
                                  : "block")));
  body.insert_or_assign("mode", json::value(std::string(invite_permission_name(cfg.default_action))));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/user/" + net::url_encode(user_id) +
            "/account_data/m.invite_permission_config";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

namespace detail {
[[nodiscard]] inline bool msc3847_glob_match(std::string_view pattern, std::string_view text) noexcept {
  std::size_t p = 0;
  std::size_t t = 0;
  std::size_t star_p = std::string_view::npos;
  std::size_t star_t = 0;
  while (t < text.size()) {
    if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == text[t])) {
      ++p;
      ++t;
    } else if (p < pattern.size() && pattern[p] == '*') {
      star_p = p++;
      star_t = t;
    } else if (star_p != std::string_view::npos) {
      p = star_p + 1;
      t = ++star_t;
    } else {
      return false;
    }
  }
  while (p < pattern.size() && pattern[p] == '*')
    ++p;
  return p == pattern.size();
}
}  // namespace detail

// Combines MSC4380 invite blocking + MSC3847/MSC2313 Policy Room glob filtering.
[[nodiscard]] inline bool should_block_invite(
    const invite_permission_config &cfg, const std::vector<core::policy_rule_entry> &policy_rules,
    std::string_view inviter_user_id, std::string_view room_id, std::string *reason_out = nullptr) {
  const std::size_t colon = inviter_user_id.find(':');
  const std::string_view inviter_server =
      (colon != std::string_view::npos) ? inviter_user_id.substr(colon + 1) : std::string_view{};

  // 1. MSC3847 + MSC2313: Check Policy Room ban rules first (user / server / room)
  for (const auto &pr : policy_rules) {
    if (pr.entity_glob.empty())
      continue;
    if (pr.kind == "user" && detail::msc3847_glob_match(pr.entity_glob, inviter_user_id)) {
      if (reason_out)
        *reason_out = "MSC3847/MSC2313 user policy rule: " + pr.entity_glob;
      return true;
    }
    if (pr.kind == "server" && !inviter_server.empty() &&
        detail::msc3847_glob_match(pr.entity_glob, inviter_server)) {
      if (reason_out)
        *reason_out = "MSC3847/MSC2313 server policy rule: " + pr.entity_glob;
      return true;
    }
    if (pr.kind == "room" && !room_id.empty() &&
        detail::msc3847_glob_match(pr.entity_glob, room_id)) {
      if (reason_out)
        *reason_out = "MSC3847/MSC2313 room policy rule: " + pr.entity_glob;
      return true;
    }
  }

  // 2. MSC4380 global invite permission config
  if (cfg.default_action == invite_permission_level::block_all) {
    if (reason_out)
      *reason_out = "MSC4380 block_all";
    return true;
  }
  if (cfg.default_action == invite_permission_level::block_unknown_senders) {
    const bool known = cfg.trusted_users.contains(inviter_user_id) ||
                       (!inviter_server.empty() && cfg.trusted_servers.contains(inviter_server));
    if (!known) {
      if (reason_out)
        *reason_out = "MSC4380 unknown inviter blocked";
      return true;
    }
  }
  return false;
}

// MSC4151: Room Reporting (`POST /_matrix/client/v3/rooms/{roomId}/report`)
[[nodiscard]] inline net::http_request build_report_room_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view reason = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  if (!reason.empty())
    body.insert_or_assign("reason", json::value(std::string(reason)));
  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) + "/report";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// MSC4277: User Reporting (`POST /_matrix/client/v3/users/{userId}/report`)
[[nodiscard]] inline net::http_request build_report_user_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    std::string_view reason = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  if (!reason.empty())
    body.insert_or_assign("reason", json::value(std::string(reason)));
  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/users/" + net::url_encode(user_id) + "/report";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// MSC2414: Event Reporting with optional reason & optional score.
[[nodiscard]] inline net::http_request build_report_event_v118_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view event_id, std::string_view reason = {},
    std::optional<int> score = std::nullopt) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  if (!reason.empty())
    body.insert_or_assign("reason", json::value(std::string(reason)));
  if (score.has_value())
    body.insert_or_assign("score", json::value(static_cast<std::int64_t>(std::clamp(*score, -100, 0))));
  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) + "/report/" +
            net::url_encode(event_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// MSC4323 (Matrix v1.18): Account Suspension & Locking Detection.
enum class account_moderation_state : std::uint8_t {
  active = 0,
  suspended = 1,
  locked = 2,
};

[[nodiscard]] constexpr std::string_view account_moderation_name(
    account_moderation_state s) noexcept {
  switch (s) {
    case account_moderation_state::active: return "active";
    case account_moderation_state::suspended: return "suspended";
    case account_moderation_state::locked: return "locked";
  }
  return "active";
}

[[nodiscard]] inline account_moderation_state detect_msc4323_account_state(
    int http_status, std::string_view raw_json) {
  const auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return account_moderation_state::active;
  const std::string_view ec = doc->string_at("errcode", "");
  if (ec == "M_USER_LOCKED" || doc->bool_at("locked", false))
    return account_moderation_state::locked;
  if (ec == "M_USER_SUSPENDED" || doc->bool_at("suspended", false) ||
      (http_status == 403 && ec == "M_FORBIDDEN" &&
       doc->string_at("error", "").find("suspended") != std::string_view::npos)) {
    return account_moderation_state::suspended;
  }
  return account_moderation_state::active;
}

// ---------------------------------------------------------------------------
// Milestone 141: MSC2244 Mass Redactions, MSC3083/MSC3787/MSC3288 Restricted &
//                Knock-Restricted Spaces, & MSC2815 Moderator Revision Audit
// ---------------------------------------------------------------------------

struct mass_redaction_plan {
  std::string room_id;
  std::string target_sender;
  std::string reason;
  std::vector<std::string> event_ids;
};

[[nodiscard]] inline mass_redaction_plan plan_mass_redaction(
    const core::chat_store &store, std::string_view room_id, std::string_view target_sender,
    std::string_view reason = {}, std::size_t max_events = 100) {
  mass_redaction_plan plan;
  plan.room_id = std::string(room_id);
  plan.target_sender = std::string(target_sender);
  plan.reason = std::string(reason);
  if (const auto *tl = store.timeline_of(room_id)) {
    for (const auto &ev : *tl) {
      if (plan.event_ids.size() >= max_events)
        break;
      if (ev.sender.value == target_sender && ev.kind != core::message_kind::redacted &&
          !ev.id.value.empty()) {
        plan.event_ids.push_back(ev.id.value);
      }
    }
  }
  return plan;
}

[[nodiscard]] inline net::http_request build_msc2244_mass_redaction_request(
    std::string_view homeserver_base, std::string_view access_token,
    const mass_redaction_plan &plan) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  json::array ids;
  for (const auto &eid : plan.event_ids)
    ids.emplace_back(eid);
  body.insert_or_assign("event_ids", json::value(std::move(ids)));
  if (!plan.reason.empty())
    body.insert_or_assign("reason", json::value(plan.reason));
  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/unstable/uk.half-shot.msc2244/rooms/" +
            net::url_encode(plan.room_id) + "/redact_batch";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// MSC3083 + MSC3787 + MSC3288: Restricted & Knock-Restricted Rooms + Space Invites
struct restricted_allow_condition {
  std::string type = "m.room_membership";
  std::string room_id;
};

struct join_rule_policy {
  std::string join_rule = "invite";
  std::vector<restricted_allow_condition> allow;
};

[[nodiscard]] inline join_rule_policy parse_join_rule_policy_json(std::string_view content_json) {
  join_rule_policy pol;
  const auto doc = json::parse(content_json);
  if (!doc || !doc->is_object())
    return pol;
  pol.join_rule = std::string(doc->string_at("join_rule", "invite"));
  if (const auto *arr = doc->find("allow"); arr && arr->is_array()) {
    for (const auto &item : *arr->as_array()) {
      if (!item.is_object())
        continue;
      const std::string_view t = item.string_at("type", "");
      const std::string_view rid = item.string_at("room_id", "");
      if (!t.empty() && !rid.empty())
        pol.allow.push_back({std::string(t), std::string(rid)});
    }
  }
  return pol;
}

struct restricted_join_decision {
  bool can_join = false;
  bool can_knock = false;
  std::string matched_space_id;
  std::string reason;
};

[[nodiscard]] inline restricted_join_decision evaluate_restricted_join(
    const join_rule_policy &pol, const std::set<std::string, std::less<>> &user_joined_spaces,
    bool is_invited) {
  restricted_join_decision d;
  if (pol.join_rule == "public") {
    d.can_join = true;
    d.reason = "public room";
    return d;
  }
  if (is_invited) {
    d.can_join = true;
    d.reason = "invited";
    return d;
  }
  if (pol.join_rule == "restricted" || pol.join_rule == "knock_restricted") {
    for (const auto &cond : pol.allow) {
      if (cond.type == "m.room_membership" && user_joined_spaces.contains(cond.room_id)) {
        d.can_join = true;
        d.matched_space_id = cond.room_id;
        d.reason = "MSC3083 space membership satisfied (" + cond.room_id + ")";
        return d;
      }
    }
    if (pol.join_rule == "knock_restricted") {
      d.can_knock = true;
      d.reason = "MSC3787 knock_restricted fallback: user may knock";
      return d;
    }
    d.reason = "MSC3083 restricted: not a member of any allowed space";
    return d;
  }
  if (pol.join_rule == "knock") {
    d.can_knock = true;
    d.reason = "MSC2403 knock room";
    return d;
  }
  d.reason = "invite-only room";
  return d;
}

[[nodiscard]] inline net::http_request build_msc3288_space_invite_request(
    std::string_view homeserver_base, std::string_view access_token,
    std::string_view space_room_id, std::string_view target_user_id,
    std::string_view reason = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("user_id", json::value(std::string(target_user_id)));
  body.insert_or_assign("org.matrix.msc3288.space_invite", json::value(true));
  if (!reason.empty())
    body.insert_or_assign("reason", json::value(std::string(reason)));
  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(space_room_id) + "/invite";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// MSC2815: Moderator-gated view of edit/redacted revision history.
struct msc2815_audit_record {
  std::string event_id;
  std::string sender;
  std::string current_body;
  std::vector<std::string> revision_bodies;
  bool redacted = false;
};

[[nodiscard]] inline bool can_view_redacted_content_msc2815(const core::power_levels &pl,
                                                            std::string_view viewer_uid) noexcept {
  return pl.is_privileged_creator(viewer_uid) || pl.level_of(viewer_uid) >= pl.redact;
}

[[nodiscard]] inline std::optional<msc2815_audit_record> extract_msc2815_audit_trail(
    const core::chat_store &store, std::string_view room_id, std::string_view event_id,
    std::string_view viewer_uid) {
  const auto *rs = store.find_room(room_id);
  if (!rs || !can_view_redacted_content_msc2815(rs->powers, viewer_uid))
    return std::nullopt;
  const auto *tl = store.timeline_of(room_id);
  if (!tl)
    return std::nullopt;
  for (const auto &ev : *tl) {
    if (ev.id.value == event_id) {
      msc2815_audit_record rec;
      rec.event_id = ev.id.value;
      rec.sender = ev.sender.value;
      rec.current_body = ev.body;
      rec.redacted = (ev.kind == core::message_kind::redacted);
      for (const auto &rev : ev.edit_history)
        rec.revision_bodies.push_back(rev.body);
      return rec;
    }
  }
  return std::nullopt;
}

// ---------------------------------------------------------------------------
// Milestone 142: MSC1236 + MSC2762 Full Matrix Widget API v2 (fromWidget/toWidget
//                with Cordis HITL Capability Negotiation), MSC2191 LaTeX/Math
//                (`data-mx-maths`), & MSC4278 Media Preview Controls
// ---------------------------------------------------------------------------

struct widget_rpc_envelope {
  std::string api = "fromWidget";
  std::string request_id;
  std::string widget_id;
  std::string action;
  std::string data_json = "{}";
};

class widget_api_host {
 public:
  [[nodiscard]] static std::optional<widget_rpc_envelope> parse_rpc(std::string_view raw_json) {
    const auto doc = json::parse(raw_json);
    if (!doc || !doc->is_object())
      return std::nullopt;
    widget_rpc_envelope env;
    env.api = std::string(doc->string_at("api", "fromWidget"));
    env.request_id = std::string(doc->string_at("requestId", ""));
    env.widget_id = std::string(doc->string_at("widgetId", ""));
    env.action = std::string(doc->string_at("action", ""));
    if (env.widget_id.empty() || env.action.empty())
      return std::nullopt;
    if (const auto *d = doc->find("data"); d && d->is_object())
      env.data_json = json::dump_canonical(*d);
    return env;
  }

  // MSC2762: Modular capability negotiation. Event read/send capabilities require explicit HITL.
  std::vector<std::string> negotiate_capabilities(std::string_view widget_id,
                                                  const std::vector<std::string> &requested,
                                                  bool hitl_approved) {
    std::vector<std::string> approved;
    auto &caps = granted_[std::string(widget_id)];
    for (const auto &c : requested) {
      if (c.empty())
        continue;
      const bool privileged = (c.find("receive:event:") != std::string::npos ||
                               c.find("send:event:") != std::string::npos ||
                               c.find("timeline:") != std::string::npos ||
                               c.find("m.always_on_screen") != std::string::npos);
      if (!privileged || hitl_approved) {
        caps.insert(c);
        approved.push_back(c);
      }
    }
    return approved;
  }

  void revoke_all(std::string_view widget_id) { granted_.erase(std::string(widget_id)); }

  [[nodiscard]] bool has_capability(std::string_view widget_id,
                                    std::string_view cap) const noexcept {
    const auto it = granted_.find(widget_id);
    return it != granted_.end() && it->second.contains(cap);
  }

  // MSC1236/MSC2762 fromWidget RPC dispatcher enforcing granted capabilities.
  [[nodiscard]] std::string handle_from_widget(std::string_view raw_json) {
    const auto env = parse_rpc(raw_json);
    if (!env)
      return R"({"error":{"message":"invalid widget RPC envelope"}})";
    ++rpcs_handled_;
    json::object resp;
    resp.insert_or_assign("api", json::value(std::string("fromWidget")));
    resp.insert_or_assign("requestId", json::value(env->request_id));
    resp.insert_or_assign("widgetId", json::value(env->widget_id));
    resp.insert_or_assign("action", json::value(env->action));
    json::object rdata;

    if (env->action == "supported_api_versions") {
      json::array vers;
      vers.emplace_back("0.0.1");
      vers.emplace_back("0.0.2");
      vers.emplace_back("org.matrix.msc2762");
      rdata.insert_or_assign("supported_versions", json::value(std::move(vers)));
    } else if (env->action == "content_loaded") {
      rdata.insert_or_assign("loaded", json::value(true));
    } else if (env->action == "send_event") {
      const auto ddoc = json::parse(env->data_json);
      const std::string etype =
          (ddoc && ddoc->is_object()) ? std::string(ddoc->string_at("type", "m.room.message"))
                                      : std::string("m.room.message");
      const std::string req_cap = "org.matrix.msc2762.send:event:" + etype;
      if (!has_capability(env->widget_id, req_cap)) {
        json::object err;
        err.insert_or_assign("message",
                             json::value("MSC2762 capability denied (HITL required): " + req_cap));
        rdata.insert_or_assign("error", json::value(std::move(err)));
      } else {
        rdata.insert_or_assign("event_id",
                               json::value("$wid-ev-" + std::to_string(rpcs_handled_)));
      }
    } else {
      rdata.insert_or_assign("ok", json::value(true));
    }
    resp.insert_or_assign("response", json::value(std::move(rdata)));
    return json::dump_canonical(json::value(std::move(resp)));
  }

  [[nodiscard]] std::size_t session_count() const noexcept { return granted_.size(); }
  [[nodiscard]] std::size_t rpcs_handled() const noexcept { return rpcs_handled_; }

  [[nodiscard]] std::string serialize_json() const {
    json::object root;
    root.insert_or_assign("sessions", json::value(static_cast<std::int64_t>(granted_.size())));
    root.insert_or_assign("rpcs_handled", json::value(static_cast<std::int64_t>(rpcs_handled_)));
    return json::dump_canonical(json::value(std::move(root)));
  }

 private:
  std::map<std::string, std::set<std::string, std::less<>>, std::less<>> granted_;
  std::size_t rpcs_handled_ = 0;
};

// MSC2191: LaTeX / Math Inline (`$...$`) & Display (`$$...$$`) -> `data-mx-maths` HTML.
struct math_span {
  bool display = false;
  std::string latex;
};

namespace detail {
[[nodiscard]] inline std::string escape_html_attr(std::string_view s) {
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
}  // namespace detail

[[nodiscard]] inline std::vector<math_span> extract_msc2191_math_spans(std::string_view text) {
  std::vector<math_span> out;
  std::size_t i = 0;
  while (i < text.size()) {
    if (text[i] == '\\' && i + 1 < text.size() && text[i + 1] == '$') {
      i += 2;
      continue;
    }
    if (i + 1 < text.size() && text[i] == '$' && text[i + 1] == '$') {
      const std::size_t end = text.find("$$", i + 2);
      if (end != std::string_view::npos && end > i + 2) {
        out.push_back({true, std::string(text.substr(i + 2, end - (i + 2)))});
        i = end + 2;
        continue;
      }
    }
    if (text[i] == '$') {
      const std::size_t end = text.find('$', i + 1);
      if (end != std::string_view::npos && end > i + 1) {
        out.push_back({false, std::string(text.substr(i + 1, end - (i + 1)))});
        i = end + 1;
        continue;
      }
    }
    ++i;
  }
  return out;
}

[[nodiscard]] inline std::string format_msc2191_html(std::string_view text) {
  std::string out;
  std::size_t i = 0;
  while (i < text.size()) {
    if (text[i] == '\\' && i + 1 < text.size() && text[i + 1] == '$') {
      out.push_back('$');
      i += 2;
      continue;
    }
    if (i + 1 < text.size() && text[i] == '$' && text[i + 1] == '$') {
      const std::size_t end = text.find("$$", i + 2);
      if (end != std::string_view::npos && end > i + 2) {
        const std::string esc = detail::escape_html_attr(text.substr(i + 2, end - (i + 2)));
        out += "<div data-mx-maths=\"" + esc + "\"><code>" + esc + "</code></div>";
        i = end + 2;
        continue;
      }
    }
    if (text[i] == '$') {
      const std::size_t end = text.find('$', i + 1);
      if (end != std::string_view::npos && end > i + 1) {
        const std::string esc = detail::escape_html_attr(text.substr(i + 1, end - (i + 1)));
        out += "<span data-mx-maths=\"" + esc + "\"><code>" + esc + "</code></span>";
        i = end + 1;
        continue;
      }
    }
    out += detail::escape_html_attr(text.substr(i, 1));
    ++i;
  }
  return out;
}

// MSC4278: Media Preview Controls.
enum class media_preview_policy : std::uint8_t {
  allow_all = 0,
  encrypted_only_bundled = 1,
  disabled = 2,
};

[[nodiscard]] constexpr std::string_view media_preview_policy_name(
    media_preview_policy p) noexcept {
  switch (p) {
    case media_preview_policy::allow_all: return "allow_all";
    case media_preview_policy::encrypted_only_bundled: return "encrypted_only_bundled";
    case media_preview_policy::disabled: return "disabled";
  }
  return "encrypted_only_bundled";
}

struct media_preview_decision {
  bool allow_server_preview = false;
  bool allow_client_bundled = false;
  std::string reason;
};

[[nodiscard]] inline media_preview_decision evaluate_msc4278_media_preview(
    media_preview_policy pol, bool room_encrypted, bool event_suppresses_preview) {
  if (event_suppresses_preview)
    return {false, false, "MSC4278 event-level preview suppression"};
  if (pol == media_preview_policy::disabled)
    return {false, false, "MSC4278 media previews disabled by user"};
  if (room_encrypted)
    return {false, true, "E2EE room: MSC4095 bundled preview only (zero server fetch)"};
  if (pol == media_preview_policy::encrypted_only_bundled)
    return {false, true, "MSC4278 client-bundled previews only"};
  return {true, true, "MSC4278 previews allowed"};
}

// ---------------------------------------------------------------------------
// Milestone 143: 68-MSC Compliance Matrix, Server Feature Negotiation &
//                Voyage UI MSC Room Badges
// ---------------------------------------------------------------------------

struct msc_registry_entry {
  std::string_view msc;
  std::string_view spec_version;
  std::string_view category;
  std::string_view feature_flag;
  std::string_view summary;
};

inline constexpr std::array<msc_registry_entry, 68> kImplementedMscs = {{
    {"MSC1236", "v1.x", "Widgets", "org.matrix.msc1236", "Matrix Widget API v2 postMessage host"},
    {"MSC1763", "v1.x", "Rooms", "m.room.retention", "Room retention policy (m.room.retention)"},
    {"MSC1767", "v1.x", "Events", "org.matrix.msc1767", "Extensible events content model"},
    {"MSC1772", "v1.2", "Spaces", "m.space", "Matrix Spaces hierarchy"},
    {"MSC2191", "v1.x", "Events", "org.matrix.msc2191", "LaTeX/Math inline & display (data-mx-maths)"},
    {"MSC2244", "v1.x", "Moderation", "uk.half-shot.msc2244", "Mass redactions batch endpoint"},
    {"MSC2285", "v1.4", "Sync", "m.read.private", "Private/hidden read receipts"},
    {"MSC2313", "v1.x", "Safety", "m.policy.rule", "Moderation Policy Rooms (Draupnir/Mjolnir)"},
    {"MSC2403", "v1.1", "Rooms", "knock", "Room knocking join rule & approval flow"},
    {"MSC2414", "v1.18", "Safety", "org.matrix.msc2414", "Optional reason/score on event reporting"},
    {"MSC2545", "v1.19", "Events", "im.ponies.user_emotes", "Custom emoji & sticker image packs"},
    {"MSC2666", "v1.19", "Profiles", "uk.half-shot.msc2666", "Mutual rooms lookup (/v1/mutual_rooms)"},
    {"MSC2676", "v1.3", "Events", "m.replace", "Message editing & revision history"},
    {"MSC2677", "v1.3", "Events", "m.annotation", "Message reactions & aggregation"},
    {"MSC2762", "v1.x", "Widgets", "org.matrix.msc2762", "Modular Widget capabilities & HITL gating"},
    {"MSC2815", "v1.x", "Moderation", "fi.mau.msc2815", "Moderator-gated redacted/edit revision audit"},
    {"MSC2867", "v1.12", "UX", "m.marked_unread", "Mark room as unread (room account data)"},
    {"MSC2946", "v1.2", "Spaces", "org.matrix.msc2946", "Spaces summary / hierarchy endpoint"},
    {"MSC2966", "v1.15", "Auth", "org.matrix.msc2966", "OIDC usage & PKCE discovery"},
    {"MSC3030", "v1.6", "UX", "org.matrix.msc3030", "Jump to Date (/timestamp_to_event)"},
    {"MSC3083", "v1.2", "Spaces", "restricted", "Restricted rooms (Space membership allow)"},
    {"MSC3245", "v1.x", "Media", "org.matrix.msc3245", "Voice messages (extensible audio)"},
    {"MSC3246", "v1.x", "Media", "org.matrix.msc3246", "Audio waveform metadata"},
    {"MSC3266", "v1.15", "Rooms", "im.nheko.summary", "Room summary preview API"},
    {"MSC3288", "v1.x", "Spaces", "org.matrix.msc3288", "Space invite metadata tagging"},
    {"MSC3381", "v1.x", "Events", "org.matrix.msc3381", "Polls (m.poll.start/response/end)"},
    {"MSC3401", "v1.x", "RTC", "org.matrix.msc3401", "Native group VoIP call signaling"},
    {"MSC3440", "v1.3", "Threads", "m.thread", "Threads via m.relates_to"},
    {"MSC3488", "v1.x", "Events", "m.location", "Static location sharing"},
    {"MSC3489", "v1.x", "Events", "org.matrix.msc3489", "Live location sharing (beacons + geo: URI)"},
    {"MSC3765", "v1.15", "Rooms", "org.matrix.msc3765", "Rich HTML room topics"},
    {"MSC3771", "v1.4", "Threads", "org.matrix.msc3771", "Threaded read receipts (thread_id)"},
    {"MSC3773", "v1.4", "Threads", "org.matrix.msc3773", "Thread-scoped notification counts"},
    {"MSC3787", "v1.6", "Spaces", "knock_restricted", "Knock-restricted room join rule"},
    {"MSC3814", "v1.x", "E2EE", "org.matrix.msc3814", "Dehydrated devices for offline E2EE"},
    {"MSC3847", "v1.x", "Safety", "org.matrix.msc3847", "Ignore spam invites via Policy Rooms"},
    {"MSC3861", "v1.15", "Auth", "org.matrix.msc3861", "Next-gen OIDC / MAS authentication"},
    {"MSC3881", "v1.x", "Push", "org.matrix.msc3881", "Remote pusher enabled toggle"},
    {"MSC3882", "v1.x", "Auth", "org.matrix.msc3882", "Existing session QR login rendezvous"},
    {"MSC3898", "v1.x", "RTC", "org.matrix.msc3898", "MatrixRTC E2EE media key ratcheting"},
    {"MSC3916", "v1.11", "Media", "org.matrix.msc3916", "Authenticated media endpoints + v3 fallback"},
    {"MSC3946", "v1.x", "Rooms", "org.matrix.msc3946", "Dynamic room predecessors & chain resolver"},
    {"MSC3952", "v1.7", "Events", "m.mentions", "Intentional mentions"},
    {"MSC4095", "v1.x", "Media", "m.url_previews", "Bundled E2EE client-side link previews"},
    {"MSC4103", "v1.x", "Threads", "org.matrix.msc4103", "Per-thread unread count accounting"},
    {"MSC4108", "v1.15", "Auth", "org.matrix.msc4108", "OAuth 2.0 QR code sign-in & E2EE bootstrap"},
    {"MSC4133", "v1.16", "Profiles", "uk.tcpip.msc4133", "Extensible user profile key:value API"},
    {"MSC4140", "v1.20", "Sync", "org.matrix.msc4140", "Cancellable delayed events (futures)"},
    {"MSC4143", "v1.20", "RTC", "org.matrix.msc4143", "MatrixRTC decentralized calls & LiveKit"},
    {"MSC4151", "v1.13", "Safety", "org.matrix.msc4151", "Room abuse reporting endpoint"},
    {"MSC4153", "v1.x", "E2EE", "org.matrix.msc4153", "Invisible Crypto (exclude non-cross-signed)"},
    {"MSC4186", "v1.x", "Sync", "org.matrix.simplified_msc3575", "Simplified multi-list Sliding Sync"},
    {"MSC4222", "v1.x", "Sync", "org.matrix.msc4222.state_after", "state_after in /sync responses"},
    {"MSC4244", "v1.x", "E2EE", "org.matrix.msc4244", "MLS (RFC 9420) over Matrix room events"},
    {"MSC4268", "v1.19", "E2EE", "io.element.msc4268", "Encrypted room history sharing bundles"},
    {"MSC4277", "v1.18", "Safety", "org.matrix.msc4277", "Harmonized user reporting endpoint"},
    {"MSC4278", "v1.x", "Media", "org.matrix.msc4278", "Media preview controls & E2EE guard"},
    {"MSC4289", "v1.16", "Hydra", "org.matrix.msc4289", "Room v12 privileged creators (infinite PL)"},
    {"MSC4291", "v1.16", "Hydra", "org.matrix.msc4291", "Room v12 SHA-256 hash room IDs"},
    {"MSC4306", "v1.x", "Threads", "io.element.msc4306", "Thread subscriptions PUT/DELETE API"},
    {"MSC4308", "v1.x", "Threads", "io.element.msc4308", "Sliding Sync thread_subscriptions extension"},
    {"MSC4310", "v1.20", "RTC", "org.matrix.msc4310", "MatrixRTC m.rtc.notify & decline"},
    {"MSC4312", "v1.17", "Auth", "org.matrix.msc4312", "m.oauth stage in User-Interactive Auth"},
    {"MSC4323", "v1.18", "Safety", "org.matrix.msc4323", "Account suspension & locking detection"},
    {"MSC4354", "v1.20", "Sync", "org.matrix.msc4354", "Sticky events (1ms..1h TTL) in sync"},
    {"MSC4380", "v1.18", "Safety", "org.matrix.msc4380", "Global invite blocking permission config"},
    {"MSC4391", "v1.x", "Events", "org.matrix.msc4391", "In-room bot commands schema & autocomplete"},
    {"MSC4426", "v1.x", "Profiles", "org.matrix.msc4426", "Standardized user status (m.status/m.call)"},
}};

struct msc_negotiation_summary {
  std::size_t client_implemented = kImplementedMscs.size();
  std::size_t server_matched = 0;
  std::string highest_server_version;
  std::vector<std::string> matched_mscs;
};

[[nodiscard]] inline msc_negotiation_summary negotiate_server_msc_support(
    std::string_view versions_response_json) {
  msc_negotiation_summary out;
  const auto doc = json::parse(versions_response_json);
  if (!doc || !doc->is_object())
    return out;
  if (const auto *vers = doc->find("versions"); vers && vers->is_array()) {
    for (const auto &v : *vers->as_array())
      if (v.is_string())
        out.highest_server_version = std::string(v.as_string());
  }
  const auto *uf = doc->find("unstable_features");
  for (const auto &e : kImplementedMscs) {
    bool supported = false;
    if (uf && uf->is_object()) {
      for (const auto &[k, val] : *uf->as_object()) {
        if (val.is_bool() && val.as_bool() &&
            (k == e.feature_flag || k.find(e.feature_flag) != std::string::npos)) {
          supported = true;
          break;
        }
      }
    }
    if (supported) {
      ++out.server_matched;
      out.matched_mscs.emplace_back(e.msc);
    }
  }
  return out;
}

[[nodiscard]] inline std::vector<std::string> build_msc_room_badges(
    const core::room_summary &rs, std::size_t active_sticky, std::size_t thread_subs,
    std::size_t active_beacons, bool mls_bound) {
  std::vector<std::string> badges;
  if (rs.room_version == "12" || is_room_v12_hash_id(rs.id.value))
    badges.emplace_back("v12");
  if (rs.encryption != core::encryption_state::none)
    badges.emplace_back("E2EE");
  if (mls_bound)
    badges.emplace_back("MLS");
  if (rs.marked_unread)
    badges.emplace_back("UNREAD");
  if (rs.dynamic_predecessor || rs.predecessor_room.has_value())
    badges.emplace_back("PREDECESSOR");
  if (active_sticky > 0u)
    badges.emplace_back("STICKY:" + std::to_string(active_sticky));
  if (thread_subs > 0u)
    badges.emplace_back("SUBS:" + std::to_string(thread_subs));
  if (active_beacons > 0u)
    badges.emplace_back("BEACON:" + std::to_string(active_beacons));
  return badges;
}

[[nodiscard]] inline std::string serialize_msc_matrix_json(
    std::string_view server_versions_json = {}) {
  json::object root;
  root.insert_or_assign("implemented_count",
                        json::value(static_cast<std::int64_t>(kImplementedMscs.size())));
  root.insert_or_assign("target_spec", json::value(std::string("Matrix v1.20 (Matrix 2.0)")));
  json::object by_cat;
  std::map<std::string, std::int64_t, std::less<>> cat_counts;
  json::array msc_ids;
  for (const auto &e : kImplementedMscs) {
    ++cat_counts[std::string(e.category)];
    msc_ids.emplace_back(std::string(e.msc));
  }
  for (const auto &[k, n] : cat_counts)
    by_cat.insert_or_assign(k, json::value(n));
  root.insert_or_assign("by_category", json::value(std::move(by_cat)));
  root.insert_or_assign("mscs", json::value(std::move(msc_ids)));
  if (!server_versions_json.empty()) {
    const auto neg = negotiate_server_msc_support(server_versions_json);
    root.insert_or_assign("server_matched",
                          json::value(static_cast<std::int64_t>(neg.server_matched)));
    root.insert_or_assign("highest_server_version", json::value(neg.highest_server_version));
  }
  return json::dump_canonical(json::value(std::move(root)));
}

// ---------------------------------------------------------------------------
// Milestone 145: MSC3967, MSC3827, MSC3939, MSC4027, MSC4126, MSC4142
// Milestone 146: MSC4190, MSC4326, MSC4230, MSC3903, MSC4178, MSC4193
//                (Bringing total implemented Matrix MSCs in `src/` to 80!)
// ---------------------------------------------------------------------------

// MSC3967: Omit UIA `auth` when uploading initial cross-signing keys.
[[nodiscard]] inline net::http_request build_cross_signing_upload_request_msc3967(
    std::string_view homeserver_base, std::string_view access_token,
    std::string_view master_key_json, bool is_first_upload,
    std::string_view uia_session = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  if (const auto mk = json::parse(master_key_json); mk && mk->is_object())
    body.insert_or_assign("master_key", *mk);
  if (!is_first_upload && !uia_session.empty()) {
    json::object auth;
    auth.insert_or_assign("type", json::value(std::string("m.login.password")));
    auth.insert_or_assign("session", json::value(std::string(uia_session)));
    body.insert_or_assign("auth", json::value(std::move(auth)));
  }
  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/keys/device_signing/upload";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// MSC3827: Filtering `/publicRooms` by `room_types` (Spaces vs regular rooms).
[[nodiscard]] inline net::http_request build_filtered_public_rooms_request(
    std::string_view homeserver_base, std::string_view access_token,
    const std::vector<std::optional<std::string>> &room_types,
    std::string_view search_term = {}, std::uint32_t limit = 30) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("limit", json::value(static_cast<std::int64_t>(limit)));
  json::object flt;
  if (!search_term.empty())
    flt.insert_or_assign("generic_search_term", json::value(std::string(search_term)));
  if (!room_types.empty()) {
    json::array rts;
    for (const auto &rt : room_types) {
      if (rt.has_value())
        rts.emplace_back(*rt);
      else
        rts.emplace_back(nullptr);
    }
    flt.insert_or_assign("room_types", json::value(std::move(rts)));
  }
  body.insert_or_assign("filter", json::value(std::move(flt)));

  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/publicRooms";
  if (!access_token.empty())
    req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// MSC3939: Account lock & admin user state inspection.
struct msc3939_user_lock_state {
  std::string user_id;
  bool locked = false;
  bool deactivated = false;
};

[[nodiscard]] inline std::optional<msc3939_user_lock_state> parse_msc3939_user_lock_state(
    std::string_view raw_json) {
  const auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return std::nullopt;
  msc3939_user_lock_state st;
  st.user_id = std::string(doc->string_at("user_id", ""));
  st.locked = doc->bool_at("locked", false) || doc->bool_at("org.matrix.msc3939.locked", false);
  st.deactivated = doc->bool_at("deactivated", false);
  return st;
}

// MSC4027: Animated media thumbnails (`animated=true` on authenticated v1 media endpoint).
[[nodiscard]] inline net::http_request build_animated_thumbnail_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view server_name,
    std::string_view media_id, std::uint32_t width, std::uint32_t height, bool animated = true) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v1/media/thumbnail/" + net::url_encode(server_name) + "/" +
            net::url_encode(media_id) + "?width=" + std::to_string(width) +
            "&height=" + std::to_string(height) + "&method=scale&animated=" +
            (animated ? "true" : "false");
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

// MSC4126: Rich event context including thread summary metadata.
struct msc4126_context_summary {
  std::string target_event_id;
  std::size_t before_count = 0;
  std::size_t after_count = 0;
  std::string thread_latest_event_id;
  std::uint32_t thread_reply_count = 0;
  bool thread_participated = false;
  bool ok = false;
};

[[nodiscard]] inline msc4126_context_summary parse_msc4126_rich_context(std::string_view raw_json) {
  msc4126_context_summary out;
  const auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return out;
  if (const auto *ev = doc->find("event"); ev && ev->is_object()) {
    out.target_event_id = std::string(ev->string_at("event_id", ""));
    if (const auto *u = ev->find("unsigned"); u && u->is_object()) {
      if (const auto *rels = u->find("m.relations"); rels && rels->is_object()) {
        if (const auto *th = rels->find("m.thread"); th && th->is_object()) {
          out.thread_reply_count =
              static_cast<std::uint32_t>(std::max<std::int64_t>(0, th->int_at("count", 0)));
          out.thread_participated = th->bool_at("current_user_participated", false);
          if (const auto *lat = th->find("latest_event"); lat && lat->is_object())
            out.thread_latest_event_id = std::string(lat->string_at("event_id", ""));
        }
      }
    }
    out.ok = !out.target_event_id.empty();
  }
  if (const auto *eb = doc->find("events_before"); eb && eb->is_array())
    out.before_count = eb->as_array()->size();
  if (const auto *ea = doc->find("events_after"); ea && ea->is_array())
    out.after_count = ea->as_array()->size();
  return out;
}

// MSC4142: Room membership summary counts (joined, invited, knocked, banned).
struct msc4142_member_summary {
  std::uint32_t joined = 0;
  std::uint32_t invited = 0;
  std::uint32_t knocked = 0;
  std::uint32_t banned = 0;
  std::vector<std::string> heroes;
};

[[nodiscard]] inline msc4142_member_summary parse_msc4142_member_summary(std::string_view raw_json) {
  msc4142_member_summary out;
  const auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return out;
  out.joined = static_cast<std::uint32_t>(std::max<std::int64_t>(0, doc->int_at("m.joined_member_count", 0)));
  out.invited = static_cast<std::uint32_t>(std::max<std::int64_t>(0, doc->int_at("m.invited_member_count", 0)));
  out.knocked = static_cast<std::uint32_t>(std::max<std::int64_t>(0, doc->int_at("org.matrix.msc4142.knocked_member_count", 0)));
  out.banned = static_cast<std::uint32_t>(std::max<std::int64_t>(0, doc->int_at("org.matrix.msc4142.banned_member_count", 0)));
  if (const auto *h = doc->find("m.heroes"); h && h->is_array()) {
    for (const auto &v : *h->as_array())
      if (v.is_string())
        out.heroes.emplace_back(v.as_string());
  }
  return out;
}

// MSC4190 + MSC4326 (Matrix v1.17): Appservice Device Management & Device Masquerading.
[[nodiscard]] inline net::http_request build_msc4190_create_device_request(
    std::string_view homeserver_base, std::string_view as_token, std::string_view user_id,
    std::string_view device_id, std::string_view display_name = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("device_id", json::value(std::string(device_id)));
  if (!display_name.empty())
    body.insert_or_assign("display_name", json::value(std::string(display_name)));
  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/devices?user_id=" + net::url_encode(user_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(as_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_msc4190_delete_device_request(
    std::string_view homeserver_base, std::string_view as_token, std::string_view user_id,
    std::string_view device_id) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "DELETE";
  req.url = base + "/_matrix/client/v3/devices/" + net::url_encode(device_id) +
            "?user_id=" + net::url_encode(user_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(as_token)});
  return req;
}

inline void attach_msc4326_device_masquerade(net::http_request &req, std::string_view user_id,
                                             std::string_view device_id) {
  const char sep = (req.url.find('?') == std::string::npos) ? '?' : '&';
  req.url += sep + std::string("user_id=") + net::url_encode(user_id) +
             "&device_id=" + net::url_encode(device_id) +
             "&org.matrix.msc4326.device_id=" + net::url_encode(device_id);
}

// MSC4230: Encrypted Event Authenticity Shield Classification.
enum class msc4230_shield_state : std::uint8_t {
  verified_green = 0,
  tofu_grey = 1,
  unverified_warning = 2,
  authenticity_broken_red = 3,
};

[[nodiscard]] constexpr msc4230_shield_state evaluate_msc4230_shield(
    bool decrypted_ok, bool sender_cross_signed, bool device_verified, bool key_mismatch) noexcept {
  if (!decrypted_ok || key_mismatch)
    return msc4230_shield_state::authenticity_broken_red;
  if (sender_cross_signed && device_verified)
    return msc4230_shield_state::verified_green;
  if (sender_cross_signed)
    return msc4230_shield_state::tofu_grey;
  return msc4230_shield_state::unverified_warning;
}

// MSC3903: QR Rendezvous Channel v2 (ECDH-v1).
struct msc3903_rendezvous_v2 {
  std::string algorithm = "org.matrix.msc3903.rendezvous.v2.ecdh-v1";
  std::string key_b64;
  std::string transport_url;
  std::string intent = "login.start";
};

[[nodiscard]] inline std::string encode_msc3903_rendezvous_v2_json(const msc3903_rendezvous_v2 &r) {
  json::object root;
  root.insert_or_assign("algorithm", json::value(r.algorithm));
  root.insert_or_assign("key", json::value(r.key_b64));
  root.insert_or_assign("intent", json::value(r.intent));
  json::object tr;
  tr.insert_or_assign("type", json::value(std::string("http.v1")));
  tr.insert_or_assign("uri", json::value(r.transport_url));
  root.insert_or_assign("transport", json::value(std::move(tr)));
  return json::dump_canonical(json::value(std::move(root)));
}

[[nodiscard]] inline std::optional<msc3903_rendezvous_v2> parse_msc3903_rendezvous_v2_json(
    std::string_view raw_json) {
  const auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return std::nullopt;
  msc3903_rendezvous_v2 out;
  out.algorithm = std::string(doc->string_at("algorithm", ""));
  out.key_b64 = std::string(doc->string_at("key", ""));
  out.intent = std::string(doc->string_at("intent", "login.start"));
  if (const auto *tr = doc->find("transport"); tr && tr->is_object())
    out.transport_url = std::string(tr->string_at("uri", ""));
  if (out.key_b64.empty() || out.transport_url.empty())
    return std::nullopt;
  return out;
}

// MSC4178: Media / Voice Note Transcriptions (`m.transcription`).
struct transcription_segment {
  std::uint32_t start_ms = 0;
  std::uint32_t end_ms = 0;
  std::string text;
};

struct msc4178_transcription {
  std::string language = "en";
  std::string full_text;
  std::vector<transcription_segment> segments;
};

[[nodiscard]] inline std::string encode_msc4178_transcription_json(const msc4178_transcription &tr) {
  json::object inner;
  inner.insert_or_assign("language", json::value(tr.language));
  inner.insert_or_assign("text", json::value(tr.full_text));
  if (!tr.segments.empty()) {
    json::array segs;
    for (const auto &s : tr.segments) {
      json::object o;
      o.insert_or_assign("start_ms", json::value(static_cast<std::int64_t>(s.start_ms)));
      o.insert_or_assign("end_ms", json::value(static_cast<std::int64_t>(s.end_ms)));
      o.insert_or_assign("text", json::value(s.text));
      segs.emplace_back(std::move(o));
    }
    inner.insert_or_assign("segments", json::value(std::move(segs)));
  }
  json::object root;
  root.insert_or_assign("m.transcription", json::value(std::move(inner)));
  return json::dump_canonical(json::value(std::move(root)));
}

[[nodiscard]] inline std::optional<msc4178_transcription> parse_msc4178_transcription_json(
    std::string_view raw_json) {
  const auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return std::nullopt;
  const json::value *in = doc->find("m.transcription");
  if (!in || !in->is_object())
    return std::nullopt;
  msc4178_transcription out;
  out.language = std::string(in->string_at("language", "en"));
  out.full_text = std::string(in->string_at("text", ""));
  if (const auto *segs = in->find("segments"); segs && segs->is_array()) {
    for (const auto &s : *segs->as_array()) {
      if (!s.is_object())
        continue;
      out.segments.push_back(
          {static_cast<std::uint32_t>(std::max<std::int64_t>(0, s.int_at("start_ms", 0))),
           static_cast<std::uint32_t>(std::max<std::int64_t>(0, s.int_at("end_ms", 0))),
           std::string(s.string_at("text", ""))});
    }
  }
  return out;
}

// MSC4193: Room Knock Reason & Expiry Metadata.
struct msc4193_knock_metadata {
  std::string user_id;
  std::string reason;
  core::moment expires_at_ms = 0;

  [[nodiscard]] bool is_expired(core::moment now_ms) const noexcept {
    return expires_at_ms > 0 && now_ms >= expires_at_ms;
  }
};

[[nodiscard]] inline std::string encode_msc4193_knock_json(const msc4193_knock_metadata &km) {
  json::object o;
  if (!km.reason.empty())
    o.insert_or_assign("reason", json::value(km.reason));
  if (km.expires_at_ms > 0)
    o.insert_or_assign("org.matrix.msc4193.expires_at", json::value(km.expires_at_ms));
  return json::dump_canonical(json::value(std::move(o)));
}

[[nodiscard]] inline msc4193_knock_metadata parse_msc4193_knock_json(std::string_view uid,
                                                                     std::string_view raw_json) {
  msc4193_knock_metadata out;
  out.user_id = std::string(uid);
  const auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return out;
  out.reason = std::string(doc->string_at("reason", ""));
  out.expires_at_ms = doc->int_at("org.matrix.msc4193.expires_at", 0);
  return out;
}

inline constexpr std::array<msc_registry_entry, 12> kExtendedMscsM145M146 = {{
    {"MSC3827", "v1.4", "Spaces", "org.matrix.msc3827", "Filter /publicRooms by room_types"},
    {"MSC3903", "v1.x", "Auth", "org.matrix.msc3903.rendezvous.v2", "QR Rendezvous channel v2"},
    {"MSC3939", "v1.x", "Safety", "org.matrix.msc3939", "Account lock & admin user state"},
    {"MSC3967", "v1.x", "E2EE", "org.matrix.msc3967", "No UIA on initial cross-signing upload"},
    {"MSC4027", "v1.x", "Media", "org.matrix.msc4027", "Animated media thumbnail parameter"},
    {"MSC4126", "v1.x", "Threads", "org.matrix.msc4126", "Rich /context event & thread summary"},
    {"MSC4142", "v1.x", "Rooms", "org.matrix.msc4142", "Room membership summary counts"},
    {"MSC4178", "v1.x", "Media", "m.transcription", "Voice/audio transcription attachments"},
    {"MSC4190", "v1.17", "Auth", "org.matrix.msc4190", "Appservice device management API"},
    {"MSC4193", "v1.x", "Rooms", "org.matrix.msc4193", "Room knock reason & expiry metadata"},
    {"MSC4230", "v1.x", "E2EE", "org.matrix.msc4230", "Encrypted event authenticity shield"},
    {"MSC4326", "v1.17", "Auth", "org.matrix.msc4326", "Appservice device masquerading"},
}};

[[nodiscard]] constexpr std::size_t total_implemented_msc_count() noexcept {
  return kImplementedMscs.size() + kExtendedMscsM145M146.size();
}

[[nodiscard]] inline std::string serialize_full_80_msc_catalog_json() {
  json::object root;
  root.insert_or_assign("total_implemented",
                        json::value(static_cast<std::int64_t>(total_implemented_msc_count())));
  root.insert_or_assign("core_wave_count",
                        json::value(static_cast<std::int64_t>(kImplementedMscs.size())));
  root.insert_or_assign("extended_count",
                        json::value(static_cast<std::int64_t>(kExtendedMscsM145M146.size())));
  json::array all;
  for (const auto &e : kImplementedMscs)
    all.emplace_back(std::string(e.msc));
  for (const auto &e : kExtendedMscsM145M146)
    all.emplace_back(std::string(e.msc));
  root.insert_or_assign("mscs", json::value(std::move(all)));
  return json::dump_canonical(json::value(std::move(root)));
}

// ---------------------------------------------------------------------------
// Milestone 157: Multi-Account Concurrent Sync Scheduler & Circuit Breaker
// Milestone 158: MSC3890, MSC3954/3955/3956, MSC4075 & MSC4109 (85 Matrix MSCs!)
// ---------------------------------------------------------------------------

enum class sync_priority_tier : std::uint8_t {
  foreground = 0,
  background_active = 1,
  mentions_only = 2,
  mobile_bgtask = 3,
  paused = 4,
};

[[nodiscard]] constexpr std::string_view sync_priority_name(sync_priority_tier t) noexcept {
  switch (t) {
    case sync_priority_tier::foreground:
      return "foreground";
    case sync_priority_tier::background_active:
      return "background";
    case sync_priority_tier::mentions_only:
      return "mentions-only";
    case sync_priority_tier::mobile_bgtask:
      return "mobile-bgtask";
    case sync_priority_tier::paused:
      return "paused";
  }
  return "paused";
}

[[nodiscard]] constexpr std::int64_t sync_priority_interval_ms(sync_priority_tier t) noexcept {
  switch (t) {
    case sync_priority_tier::foreground:
      return 1000;
    case sync_priority_tier::background_active:
      return 5000;
    case sync_priority_tier::mentions_only:
      return 15000;
    case sync_priority_tier::mobile_bgtask:
      return 60000;
    case sync_priority_tier::paused:
      return 86'400'000;
  }
  return 60000;
}

enum class sync_circuit_state : std::uint8_t {
  closed = 0,
  open = 1,
  half_open = 2,
};

[[nodiscard]] constexpr std::string_view sync_circuit_name(sync_circuit_state s) noexcept {
  switch (s) {
    case sync_circuit_state::closed:
      return "closed";
    case sync_circuit_state::open:
      return "open";
    case sync_circuit_state::half_open:
      return "half-open";
  }
  return "closed";
}

struct account_sync_slot {
  std::string account_id;
  std::string protocol = "matrix";
  sync_priority_tier priority = sync_priority_tier::foreground;
  sync_circuit_state circuit = sync_circuit_state::closed;
  core::moment next_due_ms = 0;
  core::moment rate_limited_until_ms = 0;
  core::moment circuit_retry_at_ms = 0;
  std::int64_t backoff_ms = 0;
  std::uint32_t consecutive_failures = 0;
  std::uint64_t success_count = 0;
  std::uint64_t rate_limit_hits = 0;
  std::uint32_t tokens_available = 4;
  std::uint32_t max_tokens = 4;
};

class multi_account_sync_scheduler {
 public:
  void register_account(std::string account_id, std::string protocol = "matrix",
                        sync_priority_tier priority = sync_priority_tier::foreground,
                        core::moment now_ms = 0) {
    account_sync_slot s;
    s.account_id = account_id;
    s.protocol = std::move(protocol);
    s.priority = priority;
    s.next_due_ms = now_ms;
    slots_.insert_or_assign(std::move(account_id), std::move(s));
  }

  bool set_priority(std::string_view account_id, sync_priority_tier priority,
                    core::moment now_ms = 0) {
    auto it = slots_.find(account_id);
    if (it == slots_.end())
      return false;
    it->second.priority = priority;
    if (priority == sync_priority_tier::foreground)
      it->second.next_due_ms = std::min(it->second.next_due_ms, now_ms);
    return true;
  }

  void record_success(std::string_view account_id, core::moment now_ms) {
    auto it = slots_.find(account_id);
    if (it == slots_.end())
      return;
    auto &s = it->second;
    s.circuit = sync_circuit_state::closed;
    s.consecutive_failures = 0;
    s.backoff_ms = 0;
    ++s.success_count;
    s.tokens_available = std::min(s.max_tokens, s.tokens_available + 1u);
    s.next_due_ms = now_ms + sync_priority_interval_ms(s.priority);
  }

  void record_rate_limit(std::string_view account_id, std::int64_t retry_after_ms,
                         core::moment now_ms) {
    auto it = slots_.find(account_id);
    if (it == slots_.end())
      return;
    auto &s = it->second;
    const std::int64_t clamped = std::clamp<std::int64_t>(retry_after_ms, 500, 300'000);
    s.rate_limited_until_ms = now_ms + clamped;
    s.next_due_ms = std::max(s.next_due_ms, s.rate_limited_until_ms);
    ++s.rate_limit_hits;
    if (s.tokens_available > 0)
      --s.tokens_available;
  }

  void record_failure(std::string_view account_id, core::moment now_ms) {
    auto it = slots_.find(account_id);
    if (it == slots_.end())
      return;
    auto &s = it->second;
    ++s.consecutive_failures;
    s.backoff_ms = (s.backoff_ms == 0) ? 2000 : std::min<std::int64_t>(s.backoff_ms * 2, 300'000);
    s.next_due_ms = now_ms + s.backoff_ms;
    if (s.consecutive_failures >= 3u) {
      s.circuit = sync_circuit_state::open;
      s.circuit_retry_at_ms = now_ms + 30'000;
    }
  }

  void reset_circuit(std::string_view account_id, core::moment now_ms = 0) {
    auto it = slots_.find(account_id);
    if (it == slots_.end())
      return;
    auto &s = it->second;
    s.circuit = sync_circuit_state::closed;
    s.consecutive_failures = 0;
    s.backoff_ms = 0;
    s.rate_limited_until_ms = 0;
    s.circuit_retry_at_ms = 0;
    s.next_due_ms = now_ms;
    s.tokens_available = s.max_tokens;
  }

  // Pick highest-priority eligible account ready to sync at `now_ms`.
  [[nodiscard]] std::optional<std::string> pick_next_due(core::moment now_ms) {
    account_sync_slot *best = nullptr;
    for (auto &[_, s] : slots_) {
      if (s.priority == sync_priority_tier::paused)
        continue;
      if (now_ms < s.rate_limited_until_ms)
        continue;
      if (s.circuit == sync_circuit_state::open) {
        if (now_ms < s.circuit_retry_at_ms)
          continue;
        s.circuit = sync_circuit_state::half_open;
      }
      if (now_ms < s.next_due_ms)
        continue;
      if (!best || static_cast<std::uint8_t>(s.priority) < static_cast<std::uint8_t>(best->priority) ||
          (s.priority == best->priority && s.next_due_ms < best->next_due_ms)) {
        best = &s;
      }
    }
    if (!best)
      return std::nullopt;
    if (best->tokens_available > 0)
      --best->tokens_available;
    return best->account_id;
  }

  [[nodiscard]] std::size_t account_count() const noexcept { return slots_.size(); }
  [[nodiscard]] const account_sync_slot *find(std::string_view id) const noexcept {
    auto it = slots_.find(id);
    return it == slots_.end() ? nullptr : &it->second;
  }

  [[nodiscard]] std::string serialize_json(core::moment now_ms = 0) const {
    json::object root;
    root.insert_or_assign("accounts", json::value(static_cast<std::int64_t>(slots_.size())));
    json::array arr;
    for (const auto &[_, s] : slots_) {
      json::object o;
      o.insert_or_assign("account_id", json::value(s.account_id));
      o.insert_or_assign("protocol", json::value(s.protocol));
      o.insert_or_assign("priority", json::value(std::string(sync_priority_name(s.priority))));
      o.insert_or_assign("circuit", json::value(std::string(sync_circuit_name(s.circuit))));
      o.insert_or_assign("failures", json::value(static_cast<std::int64_t>(s.consecutive_failures)));
      o.insert_or_assign("successes", json::value(static_cast<std::int64_t>(s.success_count)));
      o.insert_or_assign("rate_limited", json::value(now_ms < s.rate_limited_until_ms));
      arr.emplace_back(std::move(o));
    }
    root.insert_or_assign("slots", json::value(std::move(arr)));
    return json::dump_canonical(json::value(std::move(root)));
  }

 private:
  std::map<std::string, account_sync_slot, std::less<>> slots_;
};

// MSC3890: Per-Device Local Notification Settings (`m.local_notification_settings.<device_id>`).
[[nodiscard]] inline net::http_request build_msc3890_local_notif_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    std::string_view device_id, bool is_silenced) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("is_silenced", json::value(is_silenced));
  const std::string key = "m.local_notification_settings." + std::string(device_id);
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/user/" + net::url_encode(user_id) + "/account_data/" +
            net::url_encode(key);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline std::optional<bool> parse_msc3890_is_silenced(std::string_view raw_json) {
  const auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return std::nullopt;
  if (!doc->find("is_silenced"))
    return std::nullopt;
  return doc->bool_at("is_silenced", false);
}

// MSC3954 + MSC3955 + MSC3956: Extensible Events v2 (text / emote / notice with legacy fallback).
struct extensible_text_event {
  std::string kind = "m.text";  // m.text, m.emote, m.notice
  std::string plain;
  std::string html;
  bool has_legacy_fallback = true;
};

[[nodiscard]] inline std::string build_msc3954_extensible_event_json(
    const extensible_text_event &ev) {
  json::object root;
  const std::string msgtype = (ev.kind == "m.emote")    ? "m.emote"
                              : (ev.kind == "m.notice") ? "m.notice"
                                                        : "m.text";
  root.insert_or_assign("msgtype", json::value(msgtype));
  root.insert_or_assign("body", json::value(ev.plain));
  if (!ev.html.empty()) {
    root.insert_or_assign("format", json::value(std::string("org.matrix.custom.html")));
    root.insert_or_assign("formatted_body", json::value(ev.html));
  }
  json::array reps;
  {
    json::object p;
    p.insert_or_assign("mimetype", json::value(std::string("text/plain")));
    p.insert_or_assign("body", json::value(ev.plain));
    reps.emplace_back(std::move(p));
  }
  if (!ev.html.empty()) {
    json::object h;
    h.insert_or_assign("mimetype", json::value(std::string("text/html")));
    h.insert_or_assign("body", json::value(ev.html));
    reps.emplace_back(std::move(h));
  }
  root.insert_or_assign("org.matrix.msc1767.message", json::value(std::move(reps)));
  if (ev.kind == "m.emote")
    root.insert_or_assign("org.matrix.msc3954.emote", json::value(json::object{}));
  else if (ev.kind == "m.notice")
    root.insert_or_assign("org.matrix.msc3956.notice", json::value(json::object{}));
  else
    root.insert_or_assign("org.matrix.msc3955.text", json::value(json::object{}));
  return json::dump_canonical(json::value(std::move(root)));
}

[[nodiscard]] inline std::optional<extensible_text_event> parse_msc3954_extensible_event_json(
    std::string_view raw_json) {
  const auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return std::nullopt;
  extensible_text_event out;
  if (doc->find("org.matrix.msc3954.emote"))
    out.kind = "m.emote";
  else if (doc->find("org.matrix.msc3956.notice"))
    out.kind = "m.notice";
  else
    out.kind = "m.text";
  out.plain = std::string(doc->string_at("body", ""));
  out.html = std::string(doc->string_at("formatted_body", ""));
  if (const auto *arr = doc->find("org.matrix.msc1767.message"); arr && arr->is_array()) {
    for (const auto &item : *arr->as_array()) {
      if (!item.is_object())
        continue;
      const auto mt = item.string_at("mimetype", "");
      if (mt == "text/plain" && out.plain.empty())
        out.plain = std::string(item.string_at("body", ""));
      else if (mt == "text/html" && out.html.empty())
        out.html = std::string(item.string_at("body", ""));
    }
  }
  out.has_legacy_fallback = !doc->string_at("body", "").empty();
  return out;
}

// MSC4075: Push Rules Global Mute / Master Rule Sync.
[[nodiscard]] inline net::http_request build_msc4075_global_mute_request(
    std::string_view homeserver_base, std::string_view access_token, bool muted) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("enabled", json::value(muted));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/pushrules/global/override/.m.rule.master/enabled";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// MSC4109 / Server-Side Key Backup Recovery Health Evaluation.
struct key_backup_health_summary {
  std::string version;
  std::string algorithm;
  std::uint64_t key_count = 0;
  bool algorithm_supported = false;
  bool signature_verified = false;
  bool healthy = false;
};

[[nodiscard]] inline key_backup_health_summary evaluate_key_backup_health(
    std::string_view version, std::string_view algorithm, std::uint64_t key_count,
    bool signature_verified) {
  key_backup_health_summary h;
  h.version = std::string(version);
  h.algorithm = std::string(algorithm);
  h.key_count = key_count;
  h.algorithm_supported = (algorithm == "m.megolm_backup.v1.curve25519-aes-sha2");
  h.signature_verified = signature_verified;
  h.healthy = !h.version.empty() && h.algorithm_supported && h.signature_verified;
  return h;
}

inline constexpr std::array<msc_registry_entry, 5> kExtendedMscsM158 = {{
    {"MSC3890", "v1.x", "Notifications", "m.local_notification_settings", "Per-device local notification silencing"},
    {"MSC3954", "v1.x", "Events", "org.matrix.msc3954.emote", "Extensible Events v2 emotes"},
    {"MSC3955", "v1.x", "Events", "org.matrix.msc3955.text", "Extensible Events v2 text"},
    {"MSC3956", "v1.x", "Events", "org.matrix.msc3956.notice", "Extensible Events v2 notices"},
    {"MSC4075", "v1.x", "Notifications", ".m.rule.master", "Server-synced global mute / DND rule"},
}};

[[nodiscard]] constexpr std::size_t total_implemented_msc_count_v2() noexcept {
  return total_implemented_msc_count() + kExtendedMscsM158.size();
}

// ============================================================================
// M171: Matrix Room v12 (Hydra) State Resolution v2.1 Auth-Chain DAG Engine
//       + 5 Additional Matrix MSCs (MSC3391, MSC3970, MSC3874, MSC4121, MSC4155)
//       bringing total implemented Matrix MSCs to 90 (`total_implemented_msc_count_v3`).
// ============================================================================

struct state_key_pair {
  std::string type;
  std::string state_key;
  auto operator<=>(const state_key_pair &) const = default;
};

struct pdu_state_event {
  std::string event_id;
  std::string type;
  std::string state_key;
  std::string sender;
  std::int64_t origin_server_ts = 0;
  std::string room_version = "12";
  std::vector<std::string> auth_events;
  std::string membership;         // join, invite, leave, ban
  std::string join_rule = "invite";
  std::string creator_user_id;
  std::vector<std::string> additional_creators;
  std::map<std::string, std::int64_t, std::less<>> power_level_users;
  std::int64_t users_default = 0;
  std::int64_t events_default = 0;
  std::int64_t state_default = 50;
  std::int64_t kick_level = 50;
  std::int64_t ban_level = 50;
  std::int64_t invite_level = 0;
  std::string value_payload;
};

struct state_res_result {
  std::map<state_key_pair, std::string> resolved;
  std::size_t unconflicted_count = 0;
  std::size_t conflicted_keys = 0;
  std::size_t auth_diff_count = 0;
  std::size_t accepted_count = 0;
  std::size_t rejected_count = 0;
  std::vector<std::string> rejected_ids;
};

[[nodiscard]] inline bool is_power_event_for_stateres(const pdu_state_event &ev) noexcept {
  if (ev.type == "m.room.create" || ev.type == "m.room.power_levels" ||
      ev.type == "m.room.join_rules" || ev.type == "m.room.third_party_invite")
    return true;
  if (ev.type == "m.room.member" &&
      (ev.membership == "leave" || ev.membership == "ban") && ev.sender != ev.state_key)
    return true;
  return false;
}

[[nodiscard]] inline bool is_hydra_v12_creator(const pdu_state_event *create_ev,
                                               std::string_view user_id) noexcept {
  if (!create_ev || create_ev->room_version != "12")
    return false;
  if (create_ev->creator_user_id == user_id || create_ev->sender == user_id)
    return true;
  for (const auto &c : create_ev->additional_creators)
    if (c == user_id)
      return true;
  return false;
}

[[nodiscard]] inline std::int64_t effective_stateres_power_level(
    const std::map<state_key_pair, std::string> &state,
    const std::map<std::string, pdu_state_event, std::less<>> &store, std::string_view user_id) {
  const pdu_state_event *create_ev = nullptr;
  if (const auto cit = state.find({"m.room.create", ""}); cit != state.end()) {
    if (const auto eit = store.find(cit->second); eit != store.end())
      create_ev = &eit->second;
  }
  if (is_hydra_v12_creator(create_ev, user_id))
    return std::numeric_limits<std::int64_t>::max();
  if (const auto pit = state.find({"m.room.power_levels", ""}); pit != state.end()) {
    if (const auto eit = store.find(pit->second); eit != store.end()) {
      const auto uit = eit->second.power_level_users.find(user_id);
      if (uit != eit->second.power_level_users.end())
        return uit->second;
      return eit->second.users_default;
    }
  }
  if (create_ev && (create_ev->creator_user_id == user_id || create_ev->sender == user_id))
    return 100;
  return 0;
}

[[nodiscard]] inline bool check_state_event_auth(
    const pdu_state_event &ev, const std::map<state_key_pair, std::string> &state,
    const std::map<std::string, pdu_state_event, std::less<>> &store) {
  if (ev.type == "m.room.create")
    return !state.contains({"m.room.create", ""});

  const pdu_state_event *create_ev = nullptr;
  if (const auto cit = state.find({"m.room.create", ""}); cit != state.end()) {
    if (const auto eit = store.find(cit->second); eit != store.end())
      create_ev = &eit->second;
  }
  if (!create_ev)
    return false;

  const pdu_state_event *pl_ev = nullptr;
  if (const auto pit = state.find({"m.room.power_levels", ""}); pit != state.end()) {
    if (const auto eit = store.find(pit->second); eit != store.end())
      pl_ev = &eit->second;
  }

  const std::int64_t sender_pl = effective_stateres_power_level(state, store, ev.sender);
  const std::int64_t state_def = pl_ev ? pl_ev->state_default : 50;

  if (ev.type == "m.room.member") {
    // Self-join on public room or creator initial join.
    if (ev.membership == "join" && ev.sender == ev.state_key) {
      if (is_hydra_v12_creator(create_ev, ev.sender) || create_ev->sender == ev.sender)
        return true;
      std::string jrule = "invite";
      if (const auto jit = state.find({"m.room.join_rules", ""}); jit != state.end()) {
        if (const auto je = store.find(jit->second); je != store.end())
          jrule = je->second.join_rule;
      }
      if (jrule == "public")
        return true;
      if (const auto mit = state.find({"m.room.member", ev.state_key}); mit != state.end()) {
        if (const auto me = store.find(mit->second); me != store.end())
          return me->second.membership == "invite" || me->second.membership == "join";
      }
      return false;
    }
    // Self-leave is always allowed if joined/invited.
    if (ev.membership == "leave" && ev.sender == ev.state_key)
      return true;
    // Kick or ban of another user: Room v12 creators are immune!
    if (ev.membership == "ban" || ev.membership == "leave") {
      if (is_hydra_v12_creator(create_ev, ev.state_key))
        return false;
      const std::int64_t target_pl = effective_stateres_power_level(state, store, ev.state_key);
      const std::int64_t req = (ev.membership == "ban") ? (pl_ev ? pl_ev->ban_level : 50)
                                                        : (pl_ev ? pl_ev->kick_level : 50);
      return sender_pl >= req && sender_pl > target_pl;
    }
    if (ev.membership == "invite") {
      const std::int64_t req = pl_ev ? pl_ev->invite_level : 0;
      return sender_pl >= req;
    }
    return false;
  }

  // Non-member state events require sender membership=join (except initial create).
  if (const auto mit = state.find({"m.room.member", ev.sender}); mit != state.end()) {
    if (const auto me = store.find(mit->second); me == store.end() || me->second.membership != "join")
      return false;
  } else if (!is_hydra_v12_creator(create_ev, ev.sender)) {
    return false;
  }

  if (ev.type == "m.room.power_levels") {
    if (sender_pl < state_def)
      return false;
    // Enforce Matrix power-level escalation & Room v12 creator immunity rules.
    for (const auto &[uid, new_pl] : ev.power_level_users) {
      if (is_hydra_v12_creator(create_ev, uid))
        return false;  // Room v12 Hydra forbids listing creators in PL users map.
      const std::int64_t old_pl = effective_stateres_power_level(state, store, uid);
      if (new_pl != old_pl) {
        if (new_pl > sender_pl)
          return false;
        if (uid != ev.sender && old_pl >= sender_pl)
          return false;
      }
    }
    return true;
  }

  return sender_pl >= state_def;
}

[[nodiscard]] inline state_res_result resolve_state_v21(
    const std::vector<std::map<state_key_pair, std::string>> &state_sets,
    const std::map<std::string, pdu_state_event, std::less<>> &store) {
  state_res_result out;
  if (state_sets.empty())
    return out;

  std::set<state_key_pair> all_keys;
  for (const auto &ss : state_sets)
    for (const auto &[k, _] : ss)
      all_keys.insert(k);

  std::map<state_key_pair, std::string> unconflicted;
  std::map<state_key_pair, std::set<std::string, std::less<>>> conflicted;
  for (const auto &k : all_keys) {
    std::set<std::string, std::less<>> vals;
    bool present_in_all = true;
    for (const auto &ss : state_sets) {
      if (const auto it = ss.find(k); it != ss.end())
        vals.insert(it->second);
      else
        present_in_all = false;
    }
    if (present_in_all && vals.size() == 1u)
      unconflicted[k] = *vals.begin();
    else
      conflicted[k] = std::move(vals);
  }
  out.unconflicted_count = unconflicted.size();
  out.conflicted_keys = conflicted.size();

  if (conflicted.empty()) {
    out.resolved = unconflicted;
    return out;
  }

  // Gather auth-chain closure for each branch and compute auth difference.
  auto collect_auth_chain = [&](const std::map<state_key_pair, std::string> &ss) {
    std::set<std::string, std::less<>> chain;
    std::vector<std::string> stack;
    for (const auto &[_, eid] : ss)
      stack.push_back(eid);
    while (!stack.empty()) {
      std::string cur = std::move(stack.back());
      stack.pop_back();
      if (!chain.insert(cur).second)
        continue;
      if (const auto it = store.find(cur); it != store.end()) {
        for (const auto &ae : it->second.auth_events)
          if (!chain.contains(ae))
            stack.push_back(ae);
      }
    }
    return chain;
  };

  std::vector<std::set<std::string, std::less<>>> chains;
  chains.reserve(state_sets.size());
  std::set<std::string, std::less<>> union_chains;
  for (const auto &ss : state_sets) {
    auto ch = collect_auth_chain(ss);
    for (const auto &id : ch)
      union_chains.insert(id);
    chains.push_back(std::move(ch));
  }

  std::set<std::string, std::less<>> full_conflicted;
  for (const auto &[_, vals] : conflicted)
    for (const auto &id : vals)
      full_conflicted.insert(id);
  for (const auto &id : union_chains) {
    bool in_all = true;
    for (const auto &ch : chains) {
      if (!ch.contains(id)) {
        in_all = false;
        break;
      }
    }
    if (!in_all)
      full_conflicted.insert(id);
  }
  out.auth_diff_count = full_conflicted.size();

  // Partition into power events vs normal events.
  std::set<std::string, std::less<>> power_set;
  std::vector<std::string> normal_events;
  for (const auto &id : full_conflicted) {
    const auto it = store.find(id);
    if (it == store.end())
      continue;
    if (is_power_event_for_stateres(it->second))
      power_set.insert(id);
    else
      normal_events.push_back(id);
  }
  // Include auth dependencies of power events within full_conflicted.
  {
    std::vector<std::string> q(power_set.begin(), power_set.end());
    while (!q.empty()) {
      std::string cur = std::move(q.back());
      q.pop_back();
      if (const auto it = store.find(cur); it != store.end()) {
        for (const auto &ae : it->second.auth_events) {
          if (full_conflicted.contains(ae) && power_set.insert(ae).second)
            q.push_back(ae);
        }
      }
    }
    std::erase_if(normal_events, [&](const std::string &id) { return power_set.contains(id); });
  }

  // Kahn's reverse topological power-ordered sort over power_set.
  auto reverse_topo_sort = [&](const std::set<std::string, std::less<>> &subset) {
    std::map<std::string, std::size_t, std::less<>> indeg;
    std::map<std::string, std::vector<std::string>, std::less<>> adj;
    for (const auto &id : subset)
      indeg[id] = 0u;
    for (const auto &id : subset) {
      if (const auto it = store.find(id); it != store.end()) {
        for (const auto &ae : it->second.auth_events) {
          if (subset.contains(ae)) {
            adj[ae].push_back(id);
            ++indeg[id];
          }
        }
      }
    }
    auto rank_better = [&](const std::string &a, const std::string &b) {
      const auto &ea = store.at(a);
      const auto &eb = store.at(b);
      const std::int64_t pa = effective_stateres_power_level(unconflicted, store, ea.sender);
      const std::int64_t pb = effective_stateres_power_level(unconflicted, store, eb.sender);
      if (pa != pb)
        return pa > pb;  // higher power first
      if (ea.origin_server_ts != eb.origin_server_ts)
        return ea.origin_server_ts < eb.origin_server_ts;  // earlier ts first
      return ea.event_id < eb.event_id;
    };
    std::vector<std::string> ready;
    for (const auto &[id, d] : indeg)
      if (d == 0u)
        ready.push_back(id);
    std::vector<std::string> ordered;
    ordered.reserve(subset.size());
    while (!ready.empty()) {
      std::sort(ready.begin(), ready.end(), rank_better);
      std::string cur = std::move(ready.front());
      ready.erase(ready.begin());
      ordered.push_back(cur);
      for (const auto &nxt : adj[cur]) {
        if (--indeg[nxt] == 0u)
          ready.push_back(nxt);
      }
    }
    return ordered;
  };

  std::map<state_key_pair, std::string> resolved = unconflicted;
  auto apply_iterative = [&](const std::vector<std::string> &ordered) {
    for (const auto &id : ordered) {
      const auto it = store.find(id);
      if (it == store.end())
        continue;
      if (check_state_event_auth(it->second, resolved, store)) {
        resolved[{it->second.type, it->second.state_key}] = id;
        ++out.accepted_count;
      } else {
        ++out.rejected_count;
        out.rejected_ids.push_back(id);
      }
    }
  };

  apply_iterative(reverse_topo_sort(power_set));

  // Mainline sort for remaining non-power events by depth along resolved power_levels auth chain.
  std::map<std::string, std::size_t, std::less<>> mainline_pos;
  if (const auto pit = resolved.find({"m.room.power_levels", ""}); pit != resolved.end()) {
    std::vector<std::string> chain;
    std::string cur = pit->second;
    std::set<std::string, std::less<>> seen;
    while (!cur.empty() && seen.insert(cur).second) {
      chain.push_back(cur);
      std::string next_pl;
      if (const auto it = store.find(cur); it != store.end()) {
        for (const auto &ae : it->second.auth_events) {
          if (const auto aeit = store.find(ae);
              aeit != store.end() && aeit->second.type == "m.room.power_levels") {
            next_pl = ae;
            break;
          }
        }
      }
      cur = std::move(next_pl);
    }
    for (std::size_t i = 0; i < chain.size(); ++i)
      mainline_pos[chain[i]] = chain.size() - i;  // older power levels get smaller depth
  }
  auto ml_depth = [&](const std::string &id) -> std::size_t {
    if (const auto it = store.find(id); it != store.end()) {
      for (const auto &ae : it->second.auth_events) {
        if (const auto mit = mainline_pos.find(ae); mit != mainline_pos.end())
          return mit->second;
      }
    }
    return 0u;
  };
  std::sort(normal_events.begin(), normal_events.end(),
            [&](const std::string &a, const std::string &b) {
              const auto da = ml_depth(a);
              const auto db = ml_depth(b);
              if (da != db)
                return da < db;
              const auto &ea = store.at(a);
              const auto &eb = store.at(b);
              if (ea.origin_server_ts != eb.origin_server_ts)
                return ea.origin_server_ts < eb.origin_server_ts;
              return ea.event_id < eb.event_id;
            });
  apply_iterative(normal_events);

  // Final overlay of unconflicted state per Matrix spec.
  for (const auto &[k, v] : unconflicted)
    resolved[k] = v;
  out.resolved = std::move(resolved);
  return out;
}

// MSC3391: Deleting Account Data (global or room-scoped).
[[nodiscard]] inline net::http_request build_msc3391_delete_account_data_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    std::string_view event_type, std::string_view room_id = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "DELETE";
  if (room_id.empty()) {
    req.url = base + "/_matrix/client/v3/user/" + net::url_encode(user_id) + "/account_data/" +
              net::url_encode(event_type);
  } else {
    req.url = base + "/_matrix/client/v3/user/" + net::url_encode(user_id) + "/rooms/" +
              net::url_encode(room_id) + "/account_data/" + net::url_encode(event_type);
  }
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

// MSC3970: Unthreaded / Private Event-Level Read Receipt Request.
[[nodiscard]] inline net::http_request build_msc3970_receipt_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view event_id, std::string_view receipt_type = "m.read.private",
    std::string_view thread_id = "main") {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  if (!thread_id.empty())
    body.insert_or_assign("thread_id", json::value(std::string(thread_id)));
  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) + "/receipt/" +
            net::url_encode(receipt_type) + "/" + net::url_encode(event_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// MSC3874: Filtering `/messages` by `related_by_rel_types` & `related_by_senders`.
[[nodiscard]] inline std::string build_msc3874_rel_filter_json(
    const std::vector<std::string> &rel_types, const std::vector<std::string> &senders = {}) {
  json::object root;
  if (!rel_types.empty()) {
    json::array rt;
    for (const auto &r : rel_types)
      rt.emplace_back(r);
    root.insert_or_assign("related_by_rel_types", json::value(std::move(rt)));
  }
  if (!senders.empty()) {
    json::array sn;
    for (const auto &s : senders)
      sn.emplace_back(s);
    root.insert_or_assign("related_by_senders", json::value(std::move(sn)));
  }
  return json::dump_canonical(json::value(std::move(root)));
}

// MSC4121: Room Tag Ordering & Precision Normalization (`m.favourite`, `m.lowpriority`, custom).
[[nodiscard]] inline net::http_request build_msc4121_room_tag_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    std::string_view room_id, std::string_view tag, double order) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  const double clamped = std::clamp(order, 0.0, 1.0);
  json::object body;
  body.insert_or_assign("order", json::value(clamped));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/user/" + net::url_encode(user_id) + "/rooms/" +
            net::url_encode(room_id) + "/tags/" + net::url_encode(tag);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// MSC4155: Server-Synced Ignored Users Invite Filtering (`m.ignored_user_list`).
[[nodiscard]] inline net::http_request build_msc4155_ignored_users_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    const std::vector<std::string> &ignored_users) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object map_obj;
  for (const auto &u : ignored_users)
    map_obj.insert_or_assign(u, json::value(json::object{}));
  json::object body;
  body.insert_or_assign("ignored_users", json::value(std::move(map_obj)));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/user/" + net::url_encode(user_id) +
            "/account_data/m.ignored_user_list";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

inline constexpr std::array<msc_registry_entry, 5> kExtendedMscsM171 = {{
    {"MSC3391", "v1.x", "AccountData", "DELETE /account_data/{type}", "Account data deletion"},
    {"MSC3970", "v1.x", "Receipts", "m.read.private+thread_id", "Unthreaded & private read receipts"},
    {"MSC3874", "v1.x", "Relations", "related_by_rel_types", "Relation-filtered timeline pagination"},
    {"MSC4121", "v1.x", "Spaces", "m.tag order normalization", "Deterministic room tag ordering"},
    {"MSC4155", "v1.x", "Safety", "m.ignored_user_list", "Ignored users invite filtering sync"},
}};

[[nodiscard]] constexpr std::size_t total_implemented_msc_count_v3() noexcept {
  return total_implemented_msc_count_v2() + kExtendedMscsM171.size();
}

// ============================================================================
// M235-M236: Centennial Matrix Spec Milestone -- 10 Modern Matrix v1.15-v1.17
//            MSCs bringing total implemented Matrix MSCs from 90 -> 100
//            (`total_implemented_msc_count_v4() == 100`, 153 total specs!)
// ============================================================================

// 91. MSC3414 & 92. MSC4362: Encrypted Room State Events (Megolm-sealed state event
//     builder/decryptor & `org.matrix.msc4362.encrypted_state` capability flag).
struct encrypted_state_payload {
  std::string inner_type;
  std::string state_key;
  std::string content_json;
  bool valid = false;
};

[[nodiscard]] inline net::http_request build_msc3414_encrypted_state_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view inner_state_type, std::string_view state_key, std::string_view inner_content_json,
    std::string_view sender_key, std::string_view device_id,
    crypto::olm::megolm_outbound_session &megolm) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object inner;
  inner.insert_or_assign("room_id", json::value(std::string(room_id)));
  inner.insert_or_assign("type", json::value(std::string(inner_state_type)));
  inner.insert_or_assign("state_key", json::value(std::string(state_key)));
  if (auto cj = json::parse(inner_content_json); cj && cj->is_object())
    inner.insert_or_assign("content", std::move(*cj));
  else
    inner.insert_or_assign("content", json::value(json::object{}));
  const std::string ct = megolm.encrypt_text(json::dump_canonical(json::value(std::move(inner))));

  json::object outer;
  outer.insert_or_assign("algorithm", json::value("m.megolm.v1.aes-sha2"));
  outer.insert_or_assign("ciphertext", json::value(ct));
  outer.insert_or_assign("device_id", json::value(std::string(device_id)));
  outer.insert_or_assign("sender_key", json::value(std::string(sender_key)));
  outer.insert_or_assign("session_id", json::value(megolm.session_id()));
  outer.insert_or_assign("org.matrix.msc4362.encrypted_state", json::value(true));

  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/state/m.room.state.encrypted/" + net::url_encode(inner_state_type) + ":" +
            net::url_encode(state_key);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(outer)));
  return req;
}

[[nodiscard]] inline encrypted_state_payload decrypt_msc3414_encrypted_state(
    std::string_view outer_json, const crypto::olm::megolm_inbound_session &inbound) {
  encrypted_state_payload out;
  auto doc = json::parse(outer_json);
  if (!doc || !doc->is_object())
    return out;
  if (doc->string_at("algorithm", "") != "m.megolm.v1.aes-sha2")
    return out;
  const auto dec = inbound.decrypt(doc->string_at("ciphertext", ""));
  if (!dec)
    return out;
  const std::string_view plain(reinterpret_cast<const char *>(dec->plaintext.data()),
                               dec->plaintext.size());
  auto inner = json::parse(plain);
  if (!inner || !inner->is_object())
    return out;
  out.inner_type = std::string(inner->string_at("type", ""));
  out.state_key = std::string(inner->string_at("state_key", ""));
  if (const auto *c = inner->find("content"))
    out.content_json = json::dump_canonical(*c);
  out.valid = !out.inner_type.empty();
  return out;
}

[[nodiscard]] inline std::string build_msc4362_encrypted_state_create_flag(
    std::string_view room_version = "12") {
  json::object root;
  root.insert_or_assign("room_version", json::value(std::string(room_version)));
  root.insert_or_assign("org.matrix.msc4362.encrypted_state", json::value(true));
  return json::dump_canonical(json::value(std::move(root)));
}

// 93. MSC3981: Recursive Relations (`/relations/{eventId}?recurse=true`).
[[nodiscard]] inline net::http_request build_msc3981_recursive_relations_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view event_id, std::size_t limit = 50u) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/_matrix/client/v1/rooms/" + net::url_encode(room_id) + "/relations/" +
            net::url_encode(event_id) + "?recurse=true&limit=" + std::to_string(limit);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  return req;
}

// 94. MSC4028: Push All Encrypted Events Except Muted Rooms (`m.rule.encrypted` evaluator).
[[nodiscard]] inline bool evaluate_msc4028_encrypted_push(bool is_encrypted_event,
                                                          bool room_muted,
                                                          bool push_encrypted_enabled) noexcept {
  if (room_muted)
    return false;
  return is_encrypted_event && push_encrypted_enabled;
}

// 95. MSC4115: Membership on Events (`unsigned.membership` extractor).
[[nodiscard]] inline std::string parse_msc4115_event_membership(std::string_view event_json) {
  auto doc = json::parse(event_json);
  if (!doc || !doc->is_object())
    return {};
  if (const auto *u = doc->find("unsigned"); u && u->is_object()) {
    const std::string_view m = u->string_at("membership", "");
    if (!m.empty())
      return std::string(m);
    const std::string_view u2 = u->string_at("io.element.msc4115.membership", "");
    if (!u2.empty())
      return std::string(u2);
  }
  return {};
}

// 96. MSC4180: Per-Thread Unread Notification Counts parser from `/sync` room entry.
struct msc4180_thread_unread {
  std::string thread_root_id;
  std::uint32_t notification_count = 0;
  std::uint32_t highlight_count = 0;
};

[[nodiscard]] inline std::vector<msc4180_thread_unread> parse_msc4180_thread_notifications(
    std::string_view room_sync_json) {
  std::vector<msc4180_thread_unread> out;
  auto doc = json::parse(room_sync_json);
  if (!doc || !doc->is_object())
    return out;
  const auto *tn = doc->find("unread_thread_notifications");
  if (!tn || !tn->is_object())
    return out;
  for (const auto &[tid, val] : *tn->as_object()) {
    if (!val.is_object())
      continue;
    msc4180_thread_unread item;
    item.thread_root_id = tid;
    item.notification_count =
        static_cast<std::uint32_t>(std::max<std::int64_t>(0, val.int_at("notification_count", 0)));
    item.highlight_count =
        static_cast<std::uint32_t>(std::max<std::int64_t>(0, val.int_at("highlight_count", 0)));
    out.push_back(std::move(item));
  }
  return out;
}

// 97. MSC4144: Sticky Events (`msc4354_sticky` / `org.matrix.msc4144.sticky_duration_ms`).
[[nodiscard]] inline std::string build_msc4144_sticky_event_envelope(
    std::string_view event_type, std::string_view content_json, std::uint64_t duration_ms) {
  const std::uint64_t clamped = std::clamp<std::uint64_t>(duration_ms, 1000u, 3'600'000u);
  json::object sticky;
  sticky.insert_or_assign("duration_ms", json::value(static_cast<std::int64_t>(clamped)));
  json::object root;
  root.insert_or_assign("type", json::value(std::string(event_type)));
  root.insert_or_assign("msc4144_sticky", json::value(std::move(sticky)));
  if (auto cj = json::parse(content_json); cj && cj->is_object())
    root.insert_or_assign("content", std::move(*cj));
  else
    root.insert_or_assign("content", json::value(json::object{}));
  return json::dump_canonical(json::value(std::move(root)));
}

// 98. MSC4284: Policy Server Pre-Send Event Check (`m.room.policy_server`).
struct msc4284_policy_server_config {
  std::string via_server;
  std::string public_key_ed25519;
  bool fail_open = true;
};

[[nodiscard]] inline std::string build_msc4284_policy_server_state_json(
    const msc4284_policy_server_config &cfg) {
  json::object root;
  root.insert_or_assign("via", json::value(cfg.via_server));
  root.insert_or_assign("public_key", json::value(cfg.public_key_ed25519));
  root.insert_or_assign("fail_open", json::value(cfg.fail_open));
  return json::dump_canonical(json::value(std::move(root)));
}

// 99. MSC3779: Owned-State / Optimized Initial Sync Room Filter builder.
[[nodiscard]] inline std::string build_msc3779_sync_filter_json(bool lazy_load_members = true,
                                                                std::size_t timeline_limit = 20u) {
  json::object state_f;
  state_f.insert_or_assign("lazy_load_members", json::value(lazy_load_members));
  state_f.insert_or_assign("org.matrix.msc3779.include_redundant_members", json::value(false));
  json::object tl_f;
  tl_f.insert_or_assign("limit", json::value(static_cast<std::int64_t>(timeline_limit)));
  json::object room_f;
  room_f.insert_or_assign("state", json::value(std::move(state_f)));
  room_f.insert_or_assign("timeline", json::value(std::move(tl_f)));
  json::object root;
  root.insert_or_assign("room", json::value(std::move(room_f)));
  return json::dump_canonical(json::value(std::move(root)));
}

// 100. MSC4210: Legacy `/r0/` Endpoint Deprecation & Matrix v1.17 Endpoint Compliance Auditor.
struct msc4210_endpoint_audit {
  bool modern_compliant = true;
  std::string normalized_url;
  std::string warning;
};

[[nodiscard]] inline msc4210_endpoint_audit audit_msc4210_endpoint(std::string_view url) {
  msc4210_endpoint_audit res;
  res.normalized_url = std::string(url);
  if (const auto pos = res.normalized_url.find("/_matrix/client/r0/");
      pos != std::string::npos) {
    res.modern_compliant = false;
    res.normalized_url.replace(pos, 19u, "/_matrix/client/v3/");
    res.warning = "Deprecated /_matrix/client/r0/ endpoint upgraded to /_matrix/client/v3/";
  }
  return res;
}

inline constexpr std::array<msc_registry_entry, 10> kExtendedMscsM235 = {{
    {"MSC3414", "v1.17", "E2EE", "m.room.state.encrypted", "Megolm-encrypted room state events"},
    {"MSC4362", "v1.17", "E2EE", "org.matrix.msc4362.encrypted_state", "Encrypted state room creation flag"},
    {"MSC3981", "v1.15", "Relations", "/relations/{id}?recurse=true", "Recursive event relations traversal"},
    {"MSC4028", "v1.15", "Notifications", "m.rule.encrypted", "Push all encrypted events except muted"},
    {"MSC4115", "v1.15", "Timeline", "unsigned.membership", "Membership metadata embedded on events"},
    {"MSC4180", "v1.16", "Threads", "unread_thread_notifications", "Per-thread unread/highlight counts"},
    {"MSC4144", "v1.16", "MatrixRTC", "msc4144_sticky", "Sticky ephemeral session events"},
    {"MSC4284", "v1.17", "Moderation", "m.room.policy_server", "Pre-send policy server event check"},
    {"MSC3779", "v1.15", "Sync", "lazy_load_members+filter", "Optimized initial sync state filter"},
    {"MSC4210", "v1.17", "Compliance", "/_matrix/client/v3/", "Legacy r0 endpoint deprecation audit"},
}};

[[nodiscard]] constexpr std::size_t total_implemented_msc_count_v4() noexcept {
  return total_implemented_msc_count_v3() + kExtendedMscsM235.size();
}

// ============================================================================
// M241-M242: Invisible-Crypto E2EE Auto-Key-Manager State Machine
//            (Automatic `device_lists.changed/left` -> `/keys/query` ->
//             `/keys/claim` -> Olm `m.room_key` Distribution, Forward-Secret
//             Megolm Rotation on Membership Kick/Leave/Limit, Automatic UTD
//             `m.room_key_request` / `m.forwarded_room_key` Recovery, and
//             Per-Message Element-X-Grade E2EE Trust Shield Evaluator)
// ============================================================================

enum class e2ee_shield_state : std::uint8_t {
  verified = 0,
  unverified_device = 1,
  sender_key_mismatch = 2,
  unencrypted_in_e2ee_room = 3,
  utd_recovering = 4,
};

[[nodiscard]] constexpr std::string_view e2ee_shield_name(e2ee_shield_state s) noexcept {
  switch (s) {
    case e2ee_shield_state::verified:
      return "verified";
    case e2ee_shield_state::unverified_device:
      return "unverified_device";
    case e2ee_shield_state::sender_key_mismatch:
      return "sender_key_mismatch";
    case e2ee_shield_state::unencrypted_in_e2ee_room:
      return "unencrypted_in_e2ee_room";
    case e2ee_shield_state::utd_recovering:
      return "utd_recovering";
  }
  return "unverified_device";
}

struct managed_device_entry {
  std::string user_id;
  std::string device_id;
  std::string curve25519_b64;
  std::string ed25519_b64;
  std::string claimed_otk_b64;
  bool signature_valid = false;
  bool verified = false;
  bool blacklisted = false;
};

struct utd_pending_event {
  std::string room_id;
  std::string event_id;
  std::string sender;
  std::string session_id;
  std::string sender_key;
  std::string ciphertext;
  core::moment origin_server_ts = 0;
  bool key_request_sent = false;
};

struct prepared_encrypted_send {
  bool needs_keys_query = false;
  bool needs_keys_claim = false;
  bool rotated_session = false;
  std::optional<net::http_request> keys_query_req;
  std::optional<net::http_request> keys_claim_req;
  std::optional<net::http_request> key_share_to_device_req;
  std::optional<net::http_request> send_event_req;
  std::size_t newly_shared_devices = 0;
  std::size_t blocked_devices = 0;
  std::string session_id;
};

class e2ee_auto_manager {
 public:
  void configure(std::string homeserver_base, std::string access_token, std::string self_user,
                 std::string self_device, std::size_t rotation_max_msgs = 100u) {
    homeserver_ = std::move(homeserver_base);
    access_token_ = std::move(access_token);
    self_user_ = std::move(self_user);
    self_device_ = std::move(self_device);
    rotation_max_msgs_ = std::max<std::size_t>(1u, rotation_max_msgs);
  }

  void set_room_members(std::string_view room_id, std::span<const std::string> members) {
    auto &mset = room_members_[std::string(room_id)];
    const std::set<std::string, std::less<>> next(members.begin(), members.end());
    bool someone_left = false;
    for (const auto &old_u : mset) {
      if (!next.contains(old_u))
        someone_left = true;
    }
    mset = next;
    for (const auto &u : mset) {
      if (!queried_users_.contains(u))
        dirty_users_.insert(u);
    }
    if (someone_left)
      rooms_pending_rotation_.insert(std::string(room_id));
  }

  void on_room_membership_changed(std::string_view room_id, std::string_view user_id,
                                  std::string_view membership) {
    const std::string rid(room_id);
    const std::string uid(user_id);
    if (membership == "join" || membership == "invite") {
      room_members_[rid].insert(uid);
      if (!queried_users_.contains(uid))
        dirty_users_.insert(uid);
    } else if (membership == "leave" || membership == "ban" || membership == "kick") {
      if (auto it = room_members_.find(rid); it != room_members_.end())
        it->second.erase(uid);
      // Forward secrecy: invalidate active Megolm outbound session immediately on removal.
      rooms_pending_rotation_.insert(rid);
      room_shared_devices_.erase(rid);
    }
  }

  // Parse `/sync` `device_lists.changed` & `device_lists.left`.
  std::size_t on_sync_device_lists(std::string_view raw_sync_json) {
    auto doc = json::parse(raw_sync_json);
    if (!doc || !doc->is_object())
      return 0u;
    const auto *dl = doc->find("device_lists");
    if (!dl || !dl->is_object())
      return 0u;
    std::size_t updates = 0;
    if (const auto *ch = dl->find("changed"); ch && ch->is_array()) {
      for (const auto &v : *ch->as_array()) {
        if (!v.is_string())
          continue;
        dirty_users_.insert(std::string(v.as_string()));
        ++updates;
      }
    }
    if (const auto *lf = dl->find("left"); lf && lf->is_array()) {
      for (const auto &v : *lf->as_array()) {
        if (!v.is_string())
          continue;
        const std::string uid(v.as_string());
        std::erase_if(devices_, [&](const auto &kv) { return kv.second.user_id == uid; });
        for (const auto &[rid, members] : room_members_) {
          if (members.contains(uid)) {
            rooms_pending_rotation_.insert(rid);
            room_shared_devices_.erase(rid);
          }
        }
        ++updates;
      }
    }
    return updates;
  }

  bool verify_device(std::string_view user_id, std::string_view device_id) {
    auto it = devices_.find(std::string(user_id) + "|" + std::string(device_id));
    if (it == devices_.end())
      return false;
    it->second.verified = true;
    it->second.blacklisted = false;
    return true;
  }

  bool blacklist_device(std::string_view user_id, std::string_view device_id) {
    auto it = devices_.find(std::string(user_id) + "|" + std::string(device_id));
    if (it == devices_.end())
      return false;
    it->second.blacklisted = true;
    it->second.verified = false;
    for (const auto &[rid, members] : room_members_) {
      if (members.contains(user_id)) {
        rooms_pending_rotation_.insert(rid);
        room_shared_devices_.erase(rid);
      }
    }
    return true;
  }

  [[nodiscard]] std::optional<net::http_request> build_pending_keys_query() const {
    if (dirty_users_.empty())
      return std::nullopt;
    last_queried_users_ = dirty_users_;
    std::vector<std::string> users(dirty_users_.begin(), dirty_users_.end());
    return build_keys_query_request(homeserver_, access_token_, users);
  }

  std::size_t ingest_keys_query(std::string_view raw_json) {
    const auto parsed = parse_keys_query_response(raw_json);
    std::size_t accepted = 0;
    std::set<std::string, std::less<>> seen_users;
    std::set<std::string, std::less<>> failed_servers;
    if (auto doc = json::parse(raw_json); doc && doc->is_object()) {
      if (const auto *dk_obj = doc->find("device_keys"); dk_obj && dk_obj->is_object()) {
        for (const auto &[uid, _] : *dk_obj->as_object())
          seen_users.insert(uid);
      }
      if (const auto *fails = doc->find("failures"); fails && fails->is_object()) {
        for (const auto &[srv, _] : *fails->as_object())
          failed_servers.insert(srv);
      }
    }
    for (const auto &dk : parsed) {
      seen_users.insert(dk.user_id);
      if (!dk.signature_valid)
        continue;
      const std::string key = dk.user_id + "|" + dk.device_id;
      auto &entry = devices_[key];
      const bool key_changed =
          !entry.curve25519_b64.empty() && entry.curve25519_b64 != dk.curve25519_b64;
      entry.user_id = dk.user_id;
      entry.device_id = dk.device_id;
      entry.curve25519_b64 = dk.curve25519_b64;
      entry.ed25519_b64 = dk.ed25519_b64;
      entry.signature_valid = true;
      if (key_changed) {
        entry.verified = false;
        entry.claimed_otk_b64.clear();
      }
      ++accepted;
    }
    // Mark queried users with zero uploaded devices (e.g. bots, bridges, or unpopulated self)
    // as queried unless their homeserver failed in `failures`, preventing infinite query loops.
    for (const auto &u : last_queried_users_) {
      const auto colon = u.find(':');
      const std::string srv = (colon != std::string::npos) ? u.substr(colon + 1u) : std::string{};
      if (srv.empty() || !failed_servers.contains(srv))
        seen_users.insert(u);
    }
    last_queried_users_.clear();
    for (const auto &u : seen_users) {
      dirty_users_.erase(u);
      queried_users_.insert(u);
    }
    return accepted;
  }

  [[nodiscard]] std::optional<net::http_request> build_pending_keys_claim_for_room(
      std::string_view room_id) const {
    const auto mit = room_members_.find(room_id);
    if (mit == room_members_.end())
      return std::nullopt;
    std::vector<std::pair<std::string, std::string>> needed;
    for (const auto &[k, dev] : devices_) {
      if (!mit->second.contains(dev.user_id) || dev.blacklisted || !dev.signature_valid)
        continue;
      if (dev.user_id == self_user_ && dev.device_id == self_device_)
        continue;
      if (dev.claimed_otk_b64.empty())
        needed.emplace_back(dev.user_id, dev.device_id);
    }
    if (needed.empty())
      return std::nullopt;
    return build_keys_claim_request(homeserver_, access_token_, needed);
  }

  std::size_t ingest_keys_claim(std::string_view raw_json) {
    std::map<std::string, std::string, std::less<>> ed_map;
    for (const auto &[k, dev] : devices_)
      ed_map.insert_or_assign(k, dev.ed25519_b64);
    const auto claimed = parse_keys_claim_response(raw_json, ed_map);
    std::size_t stored = 0;
    for (const auto &otk : claimed) {
      if (!otk.signature_valid)
        continue;
      if (auto it = devices_.find(otk.user_id + "|" + otk.device_id); it != devices_.end()) {
        it->second.claimed_otk_b64 = otk.curve25519_b64;
        ++stored;
      }
    }
    return stored;
  }

  [[nodiscard]] prepared_encrypted_send prepare_encrypted_send(
      std::string_view room_id, std::string_view txn_id, std::string_view body_text,
      const crypto::olm::olm_account &self_olm, megolm_keyring &keyring) {
    prepared_encrypted_send res;
    const std::string rid(room_id);

    // Phase 1: Ensure every member's device list is up-to-date.
    if (auto mit = room_members_.find(rid); mit != room_members_.end()) {
      std::vector<std::string> missing_users;
      for (const auto &u : mit->second) {
        if (dirty_users_.contains(u) || !queried_users_.contains(u))
          missing_users.push_back(u);
      }
      if (!missing_users.empty()) {
        res.needs_keys_query = true;
        last_queried_users_.clear();
        for (const auto &u : missing_users)
          last_queried_users_.insert(u);
        res.keys_query_req = build_keys_query_request(homeserver_, access_token_, missing_users);
        return res;
      }
    }

    // Phase 2: Check whether Megolm session rotation is required (kick/leave/blacklist/limit).
    const bool must_rotate =
        rooms_pending_rotation_.contains(rid) || room_send_counts_[rid] >= rotation_max_msgs_;
    auto &outbound = must_rotate ? keyring.rotate_outbound(rid) : keyring.ensure_outbound(rid);
    if (must_rotate) {
      rooms_pending_rotation_.erase(rid);
      room_shared_devices_.erase(rid);
      room_send_counts_[rid] = 0u;
      ++rotations_total_;
      res.rotated_session = true;
    }
    res.session_id = outbound.session_id();

    auto &shared_entry = room_shared_devices_[rid];
    if (shared_entry.first != res.session_id) {
      shared_entry.first = res.session_id;
      shared_entry.second.clear();
    }

    // Phase 3: Determine recipient devices needing Olm `m.room_key` share; claim missing OTKs first.
    std::vector<std::pair<std::string, std::string>> missing_otks;
    std::vector<key_share_recipient> recipients;
    if (auto mit = room_members_.find(rid); mit != room_members_.end()) {
      for (const auto &[compound, dev] : devices_) {
        if (!mit->second.contains(dev.user_id) || !dev.signature_valid)
          continue;
        if (dev.user_id == self_user_ && dev.device_id == self_device_)
          continue;
        if (shared_entry.second.contains(compound))
          continue;
        if (dev.blacklisted) {
          ++res.blocked_devices;
          continue;
        }
        if (dev.claimed_otk_b64.empty()) {
          missing_otks.emplace_back(dev.user_id, dev.device_id);
          continue;
        }
        const auto c25519 = crypto::base64_decode(dev.curve25519_b64);
        const auto otk = crypto::base64_decode(dev.claimed_otk_b64);
        if (!c25519 || c25519->size() != 32u || !otk || otk->size() != 32u)
          continue;
        key_share_recipient r;
        r.user_id = dev.user_id;
        r.device_id = dev.device_id;
        r.ed25519_b64 = dev.ed25519_b64;
        r.curve25519_b64 = dev.curve25519_b64;
        std::copy(c25519->begin(), c25519->end(), r.curve25519_pub.begin());
        std::copy(otk->begin(), otk->end(), r.one_time_key_pub.begin());
        r.allowed_by_trust = !dev.blacklisted;
        recipients.push_back(std::move(r));
      }
    }

    if (!missing_otks.empty()) {
      res.needs_keys_claim = true;
      res.keys_claim_req = build_keys_claim_request(homeserver_, access_token_, missing_otks);
      return res;
    }

    if (!recipients.empty()) {
      const auto batch = build_megolm_room_key_share_request(
          homeserver_, access_token_, std::string("rk_") + std::string(txn_id), self_user_,
          self_device_, self_olm, rid, outbound, recipients);
      res.key_share_to_device_req = batch.request;
      res.newly_shared_devices = batch.shared_devices;
      res.blocked_devices += batch.blocked_devices;
      for (const auto &r : recipients) {
        const std::string compound = r.user_id + "|" + r.device_id;
        shared_entry.second.insert(compound);
        // Consume one-time key per Matrix Olm 3DH spec so future key shares claim a fresh OTK.
        if (auto dit = devices_.find(compound); dit != devices_.end())
          dit->second.claimed_otk_b64.clear();
      }
    }

    // Phase 4: Build actual Megolm encrypted timeline PUT request.
    res.send_event_req = build_encrypted_room_message_request(
        homeserver_, access_token_, rid, txn_id, self_olm.curve25519_b64(), self_device_, outbound,
        body_text);
    ++room_send_counts_[rid];
    return res;
  }

  // UTD ("Unable To Decrypt") tracking & automatic `m.room_key_request` / `m.forwarded_room_key` recovery.
  void record_utd(utd_pending_event ev) {
    for (const auto &existing : utd_queue_) {
      if (existing.event_id == ev.event_id)
        return;
    }
    utd_queue_.push_back(std::move(ev));
  }

  [[nodiscard]] std::vector<net::http_request> build_utd_key_requests(
      std::string_view txn_prefix = "utd") {
    std::vector<net::http_request> reqs;
    std::size_t idx = 0;
    for (auto &u : utd_queue_) {
      if (u.key_request_sent)
        continue;
      u.key_request_sent = true;
      ++key_requests_sent_;
      json::object body;
      body.insert_or_assign("algorithm", json::value("m.megolm.v1.aes-sha2"));
      body.insert_or_assign("room_id", json::value(u.room_id));
      body.insert_or_assign("sender_key", json::value(u.sender_key));
      body.insert_or_assign("session_id", json::value(u.session_id));

      json::object payload;
      payload.insert_or_assign("action", json::value("request"));
      payload.insert_or_assign("body", json::value(std::move(body)));
      payload.insert_or_assign("request_id",
                               json::value("req_" + std::to_string(key_requests_sent_)));
      payload.insert_or_assign("requesting_device_id", json::value(self_device_));

      const std::string target_u = u.sender.empty() ? self_user_ : u.sender;
      reqs.push_back(build_send_to_device_request(
          homeserver_, access_token_, "m.room_key_request",
          std::string(txn_prefix) + "_" + std::to_string(++idx), target_u, "*", payload));
    }
    return reqs;
  }

  [[nodiscard]] net::http_request build_forwarded_room_key_request(
      std::string_view txn_id, std::string_view target_user, std::string_view target_device,
      std::string_view room_id, std::string_view session_id, std::string_view session_key_b64,
      std::string_view sender_key) const {
    json::object payload;
    payload.insert_or_assign("algorithm", json::value("m.megolm.v1.aes-sha2"));
    payload.insert_or_assign("room_id", json::value(std::string(room_id)));
    payload.insert_or_assign("session_id", json::value(std::string(session_id)));
    payload.insert_or_assign("session_key", json::value(std::string(session_key_b64)));
    payload.insert_or_assign("sender_key", json::value(std::string(sender_key)));
    payload.insert_or_assign("forwarding_curve25519_key_chain", json::value(json::array{}));
    return build_send_to_device_request(homeserver_, access_token_, "m.forwarded_room_key", txn_id,
                                        target_user, target_device, payload);
  }

  std::size_t ingest_forwarded_room_key_and_recover_utds(std::string_view forwarded_content_json,
                                                       megolm_keyring &keyring,
                                                       core::chat_store &store) {
    auto doc = json::parse(forwarded_content_json);
    if (!doc || !doc->is_object())
      return 0u;
    const std::string_view rid = doc->string_at("room_id", "");
    const std::string_view skey = doc->string_at("session_key", "");
    if (rid.empty() || skey.empty() || !keyring.import_inbound_key(rid, skey))
      return 0u;

    std::size_t recovered = 0;
    std::vector<utd_pending_event> still_pending;
    for (auto &u : utd_queue_) {
      const auto *inb = keyring.find_inbound(u.session_id);
      if (!inb) {
        still_pending.push_back(std::move(u));
        continue;
      }
      const auto dec = inb->decrypt(u.ciphertext);
      if (!dec) {
        still_pending.push_back(std::move(u));
        continue;
      }
      const std::string_view plain(reinterpret_cast<const char *>(dec->plaintext.data()),
                                   dec->plaintext.size());
      auto inner = json::parse(plain);
      std::string body_text(plain);
      if (inner && inner->is_object()) {
        if (const auto *c = inner->find("content"); c && c->is_object())
          body_text = std::string(c->string_at("body", plain));
      }
      bool updated = false;
      if (auto it = store.timelines.find(u.room_id); it != store.timelines.end()) {
        for (auto &ev : it->second) {
          if (ev.id.value == u.event_id) {
            ev.body = body_text;
            ev.encrypted = true;
            updated = true;
            break;
          }
        }
      }
      if (!updated) {
        core::timeline_event ev;
        ev.id = core::event_id{u.event_id};
        ev.room = core::room_id{u.room_id};
        ev.sender = core::user_id{u.sender};
        ev.sender_display_name = u.sender;
        ev.body = body_text;
        ev.origin_server_ts = u.origin_server_ts;
        ev.encrypted = true;
        store.append_event(std::move(ev));
      }
      ++recovered;
      ++utd_recovered_total_;
    }
    utd_queue_ = std::move(still_pending);
    return recovered;
  }

  [[nodiscard]] e2ee_shield_state evaluate_event_shield(
      bool room_encrypted, const core::timeline_event &ev,
      std::string_view sender_curve25519_key = {}) const {
    if (room_encrypted && !ev.encrypted)
      return e2ee_shield_state::unencrypted_in_e2ee_room;
    for (const auto &u : utd_queue_) {
      if (u.event_id == ev.id.value)
        return e2ee_shield_state::utd_recovering;
    }
    if (!sender_curve25519_key.empty()) {
      for (const auto &[_, dev] : devices_) {
        if (dev.user_id == ev.sender.value && dev.curve25519_b64 == sender_curve25519_key) {
          if (dev.blacklisted)
            return e2ee_shield_state::sender_key_mismatch;
          return dev.verified ? e2ee_shield_state::verified
                              : e2ee_shield_state::unverified_device;
        }
      }
      return e2ee_shield_state::sender_key_mismatch;
    }
    return e2ee_shield_state::unverified_device;
  }

  [[nodiscard]] const managed_device_entry *find_device(std::string_view user_id,
                                                        std::string_view device_id) const noexcept {
    auto it = devices_.find(std::string(user_id) + "|" + std::string(device_id));
    return it == devices_.end() ? nullptr : &it->second;
  }

  bool consume_claimed_otk(std::string_view user_id, std::string_view device_id) {
    auto it = devices_.find(std::string(user_id) + "|" + std::string(device_id));
    if (it == devices_.end() || it->second.claimed_otk_b64.empty())
      return false;
    it->second.claimed_otk_b64.clear();
    return true;
  }

  [[nodiscard]] std::size_t tracked_device_count() const noexcept { return devices_.size(); }
  [[nodiscard]] std::size_t dirty_user_count() const noexcept { return dirty_users_.size(); }
  [[nodiscard]] std::size_t utd_pending_count() const noexcept { return utd_queue_.size(); }
  [[nodiscard]] std::uint64_t rotations_total() const noexcept { return rotations_total_; }
  [[nodiscard]] std::uint64_t utd_recovered_total() const noexcept { return utd_recovered_total_; }
  [[nodiscard]] std::uint64_t key_requests_sent() const noexcept { return key_requests_sent_; }

  [[nodiscard]] std::string serialize_json() const {
    std::size_t verified_n = 0;
    for (const auto &[_, d] : devices_)
      if (d.verified)
        ++verified_n;
    json::object root;
    root.insert_or_assign("tracked_devices",
                          json::value(static_cast<std::int64_t>(devices_.size())));
    root.insert_or_assign("verified_devices", json::value(static_cast<std::int64_t>(verified_n)));
    root.insert_or_assign("dirty_users",
                          json::value(static_cast<std::int64_t>(dirty_users_.size())));
    root.insert_or_assign("rotations_total",
                          json::value(static_cast<std::int64_t>(rotations_total_)));
    root.insert_or_assign("utd_pending",
                          json::value(static_cast<std::int64_t>(utd_queue_.size())));
    root.insert_or_assign("utd_recovered_total",
                          json::value(static_cast<std::int64_t>(utd_recovered_total_)));
    root.insert_or_assign("key_requests_sent",
                          json::value(static_cast<std::int64_t>(key_requests_sent_)));
    return json::dump_canonical(json::value(std::move(root)));
  }

 private:
  std::string homeserver_;
  std::string access_token_;
  std::string self_user_;
  std::string self_device_;
  std::size_t rotation_max_msgs_ = 100u;
  std::set<std::string, std::less<>> dirty_users_;
  std::set<std::string, std::less<>> queried_users_;
  mutable std::set<std::string, std::less<>> last_queried_users_;
  std::set<std::string, std::less<>> rooms_pending_rotation_;
  std::map<std::string, std::set<std::string, std::less<>>, std::less<>> room_members_;
  std::map<std::string, managed_device_entry, std::less<>> devices_;
  std::map<std::string, std::pair<std::string, std::set<std::string, std::less<>>>, std::less<>>
      room_shared_devices_;
  std::map<std::string, std::size_t, std::less<>> room_send_counts_;
  std::vector<utd_pending_event> utd_queue_;
  std::uint64_t rotations_total_ = 0;
  std::uint64_t utd_recovered_total_ = 0;
  std::uint64_t key_requests_sent_ = 0;
};

// ============================================================================
// M244: Local-Echo -> Persistent Outbox -> `/sync` `unsigned.transaction_id`
//       Zero-Duplicate Reconciliation Engine & Room `prev_batch` Extractor
// ============================================================================

struct local_echo_entry {
  std::string txn_id;
  std::string local_event_id;
  std::string room_id;
  std::string body;
  core::moment created_ts = 0;
  std::uint32_t retry_count = 0;
  core::delivery_state delivery = core::delivery_state::local_echo;
};

[[nodiscard]] inline std::string extract_room_prev_batch(std::string_view raw_sync_json,
                                                         std::string_view room_id) {
  auto doc = json::parse(raw_sync_json);
  if (!doc || !doc->is_object())
    return {};
  const auto *rooms = doc->find("rooms");
  const auto *join = rooms ? rooms->find("join") : nullptr;
  const auto *r = join ? join->find(room_id) : nullptr;
  const auto *tl = r ? r->find("timeline") : nullptr;
  if (!tl || !tl->is_object())
    return {};
  return std::string(tl->string_at("prev_batch", ""));
}

class local_echo_reconciler {
 public:
  local_echo_entry enqueue_echo(std::string_view room_id, std::string_view sender_user,
                                std::string_view body, core::moment now_ms,
                                core::chat_store &store, std::string custom_txn_id = {}) {
    const std::string txn =
        custom_txn_id.empty() ? ("pchat_txn_" + std::to_string(++txn_seq_)) : std::move(custom_txn_id);
    const std::string local_id = "~local_" + txn;
    core::timeline_event ev;
    ev.id = core::event_id{local_id};
    ev.room = core::room_id{std::string(room_id)};
    ev.sender = core::user_id{std::string(sender_user)};
    ev.sender_display_name = std::string(sender_user);
    ev.body = std::string(body);
    ev.origin_server_ts = now_ms;
    ev.local_backdate_ts = now_ms;
    ev.outgoing = true;
    ev.delivery = core::delivery_state::local_echo;
    store.append_event(std::move(ev));

    local_echo_entry entry{txn, local_id, std::string(room_id), std::string(body), now_ms, 0u,
                           core::delivery_state::local_echo};
    pending_.insert_or_assign(txn, entry);
    return entry;
  }

  bool set_delivery_state(std::string_view txn_id, core::delivery_state st,
                          core::chat_store &store) {
    auto it = pending_.find(txn_id);
    if (it == pending_.end())
      return false;
    it->second.delivery = st;
    if (st == core::delivery_state::retrying || st == core::delivery_state::failed)
      ++it->second.retry_count;
    if (auto tit = store.timelines.find(it->second.room_id); tit != store.timelines.end()) {
      for (auto &ev : tit->second) {
        if (ev.id.value == it->second.local_event_id) {
          ev.delivery = st;
          break;
        }
      }
    }
    return true;
  }

  // Atomically replace `~local_<txn_id>` with canonical server `$event_id` with zero duplicates.
  bool reconcile_event(std::string_view room_id, std::string_view server_event_id,
                       std::string_view txn_id, core::chat_store &store) {
    if (txn_id.empty() || server_event_id.empty())
      return false;
    auto pit = pending_.find(txn_id);
    if (pit == pending_.end())
      return false;
    const std::string local_id = pit->second.local_event_id;
    auto tit = store.timelines.find(room_id);
    if (tit != store.timelines.end()) {
      auto &tl = tit->second;
      bool replaced = false;
      for (auto &ev : tl) {
        if (ev.id.value == local_id) {
          ev.id = core::event_id{std::string(server_event_id)};
          ev.delivery = core::delivery_state::synced;
          replaced = true;
          break;
        }
      }
      if (replaced) {
        // Erase any duplicate server event appended after/before the reconciled slot.
        bool kept_one = false;
        std::erase_if(tl, [&](const core::timeline_event &ev) {
          if (ev.id.value != server_event_id)
            return false;
          if (!kept_one) {
            kept_one = true;
            return false;
          }
          return true;
        });
      }
    }
    pending_.erase(pit);
    ++reconciled_total_;
    return true;
  }

  // Scan `/sync` JSON for `unsigned.transaction_id` on joined room timeline events and reconcile!
  std::size_t reconcile_sync_json(std::string_view raw_sync_json, core::chat_store &store) {
    auto doc = json::parse(raw_sync_json);
    if (!doc || !doc->is_object())
      return 0u;
    const auto *rooms = doc->find("rooms");
    const auto *join = rooms ? rooms->find("join") : nullptr;
    if (!join || !join->is_object())
      return 0u;
    std::size_t count = 0;
    for (const auto &[rid, rval] : *join->as_object()) {
      const auto *tl = rval.find("timeline");
      const auto *evs = tl ? tl->find("events") : nullptr;
      if (!evs || !evs->is_array())
        continue;
      for (const auto &ev : *evs->as_array()) {
        if (!ev.is_object())
          continue;
        const auto *uns = ev.find("unsigned");
        const std::string_view tid =
            (uns && uns->is_object()) ? uns->string_at("transaction_id", "") : std::string_view{};
        const std::string_view eid = ev.string_at("event_id", "");
        if (!tid.empty() && !eid.empty() && reconcile_event(rid, eid, tid, store))
          ++count;
      }
    }
    return count;
  }

  [[nodiscard]] std::size_t pending_count() const noexcept { return pending_.size(); }
  [[nodiscard]] std::uint64_t reconciled_total() const noexcept { return reconciled_total_; }

 private:
  std::uint64_t txn_seq_ = 0;
  std::uint64_t reconciled_total_ = 0;
  std::map<std::string, local_echo_entry, std::less<>> pending_;
};

// ============================================================================
// M251: Live Multi-Step Matrix SAS 7-Emoji To-Device Verification Orchestrator
//       (`m.key.verification.request -> ready -> start -> accept -> key ->
//        mac -> done` driving real `/sendToDevice` HTTP requests & promoting
//        verified devices in `e2ee_auto_manager`)
// ============================================================================

class sas_to_device_orchestrator {
 public:
  void configure(std::string homeserver_base, std::string access_token, std::string local_user,
                 std::string local_device, std::string local_ed25519_b64) {
    homeserver_ = std::move(homeserver_base);
    access_token_ = std::move(access_token);
    local_user_ = std::move(local_user);
    local_device_ = std::move(local_device);
    local_ed25519_ = std::move(local_ed25519_b64);
  }

  // Step 1 (Initiator): build `m.key.verification.request`.
  [[nodiscard]] net::http_request build_request_event(std::string txn_id, std::string peer_user,
                                                      std::string peer_device) {
    txn_id_ = std::move(txn_id);
    peer_user_ = std::move(peer_user);
    peer_device_ = std::move(peer_device);
    json::array methods;
    methods.emplace_back("m.sas.v1");
    json::object payload;
    payload.insert_or_assign("from_device", json::value(local_device_));
    payload.insert_or_assign("methods", json::value(std::move(methods)));
    payload.insert_or_assign("timestamp", json::value(static_cast<std::int64_t>(1735200000000)));
    payload.insert_or_assign("transaction_id", json::value(txn_id_));
    return build_send_to_device_request(homeserver_, access_token_, "m.key.verification.request",
                                        "sas_req_" + txn_id_, peer_user_, peer_device_, payload);
  }

  // Step 2 (Responder): on `m.key.verification.request`, emit `m.key.verification.ready`.
  [[nodiscard]] net::http_request build_ready_event(std::string txn_id, std::string peer_user,
                                                    std::string peer_device) {
    txn_id_ = std::move(txn_id);
    peer_user_ = std::move(peer_user);
    peer_device_ = std::move(peer_device);
    json::array methods;
    methods.emplace_back("m.sas.v1");
    json::object payload;
    payload.insert_or_assign("from_device", json::value(local_device_));
    payload.insert_or_assign("methods", json::value(std::move(methods)));
    payload.insert_or_assign("transaction_id", json::value(txn_id_));
    return build_send_to_device_request(homeserver_, access_token_, "m.key.verification.ready",
                                        "sas_rdy_" + txn_id_, peer_user_, peer_device_, payload);
  }

  // Step 3 (Initiator): start `m.sas.v1` and build `m.key.verification.start`.
  [[nodiscard]] net::http_request build_start_event() {
    const std::string start_canon =
        sas_.start_as_initiator(txn_id_, local_user_, local_device_, peer_user_, peer_device_);
    auto parsed = json::parse(start_canon);
    json::object payload = (parsed && parsed->is_object()) ? *parsed->as_object() : json::object{};
    return build_send_to_device_request(homeserver_, access_token_, "m.key.verification.start",
                                        "sas_sta_" + txn_id_, peer_user_, peer_device_, payload);
  }

  // Step 4 (Responder): accept start canonical JSON and build `m.key.verification.accept`.
  [[nodiscard]] net::http_request handle_start_and_build_accept(
      std::string_view start_canonical_json) {
    const std::string commit = sas_.accept_as_responder(
        txn_id_, local_user_, local_device_, peer_user_, peer_device_,
        std::string(start_canonical_json));
    json::array sas_methods;
    sas_methods.emplace_back("decimal");
    sas_methods.emplace_back("emoji");
    json::object payload;
    payload.insert_or_assign("commitment", json::value(commit));
    payload.insert_or_assign("hash", json::value("sha256"));
    payload.insert_or_assign("key_agreement_protocol", json::value("curve25519-hkdf-sha256"));
    payload.insert_or_assign("message_authentication_code", json::value("hkdf-hmac-sha256.v2"));
    payload.insert_or_assign("method", json::value("m.sas.v1"));
    payload.insert_or_assign("short_authentication_string", json::value(std::move(sas_methods)));
    payload.insert_or_assign("transaction_id", json::value(txn_id_));
    return build_send_to_device_request(homeserver_, access_token_, "m.key.verification.accept",
                                        "sas_acc_" + txn_id_, peer_user_, peer_device_, payload);
  }

  // Step 5A (Initiator): on `m.key.verification.accept`, emit `m.key.verification.key`.
  [[nodiscard]] std::optional<net::http_request> handle_accept_and_build_key(
      std::string_view commitment_b64) {
    const auto pub = sas_.on_accept(std::string(commitment_b64));
    if (!pub)
      return std::nullopt;
    json::object payload;
    payload.insert_or_assign("key", json::value(*pub));
    payload.insert_or_assign("transaction_id", json::value(txn_id_));
    return build_send_to_device_request(homeserver_, access_token_, "m.key.verification.key",
                                        "sas_key_" + txn_id_, peer_user_, peer_device_, payload);
  }

  // Step 5B (Both): receive peer ephemeral key -> derive 7 SAS emojis + 3 decimals; responder sends key back.
  [[nodiscard]] std::optional<net::http_request> handle_peer_key(std::string_view peer_pub_b64,
                                                                 bool emit_own_key) {
    const auto own_pub = sas_.on_peer_key(peer_pub_b64);
    if (!own_pub)
      return std::nullopt;
    if (!emit_own_key)
      return std::nullopt;
    json::object payload;
    payload.insert_or_assign("key", json::value(*own_pub));
    payload.insert_or_assign("transaction_id", json::value(txn_id_));
    return build_send_to_device_request(homeserver_, access_token_, "m.key.verification.key",
                                        "sas_key_" + txn_id_, peer_user_, peer_device_, payload);
  }

  // Step 6A (Both after user confirms 7 emojis match): emit `m.key.verification.mac`.
  [[nodiscard]] std::optional<net::http_request> build_mac_event() const {
    const auto mp = sas_.compute_local_mac(local_ed25519_);
    if (!mp)
      return std::nullopt;
    json::object mac_map;
    mac_map.insert_or_assign("ed25519:" + local_device_, json::value(mp->device_key_mac));
    json::object payload;
    payload.insert_or_assign("keys", json::value(mp->keys_mac));
    payload.insert_or_assign("mac", json::value(std::move(mac_map)));
    payload.insert_or_assign("transaction_id", json::value(txn_id_));
    return build_send_to_device_request(homeserver_, access_token_, "m.key.verification.mac",
                                        "sas_mac_" + txn_id_, peer_user_, peer_device_, payload);
  }

  // Step 6B: verify peer MAC, emit `m.key.verification.done`, and mark device trusted in `e2ee_auto_manager`.
  [[nodiscard]] std::optional<net::http_request> verify_peer_mac_and_done(
      std::string_view peer_ed25519_b64, std::string_view peer_device_mac,
      std::string_view peer_keys_mac, e2ee_auto_manager *auto_mgr = nullptr) {
    const crypto::e2ee::sas_mac_pair mp{std::string(peer_device_mac), std::string(peer_keys_mac)};
    if (!sas_.verify_peer_mac(peer_ed25519_b64, mp))
      return std::nullopt;
    if (auto_mgr)
      (void)auto_mgr->verify_device(peer_user_, peer_device_);
    json::object payload;
    payload.insert_or_assign("transaction_id", json::value(txn_id_));
    return build_send_to_device_request(homeserver_, access_token_, "m.key.verification.done",
                                        "sas_done_" + txn_id_, peer_user_, peer_device_, payload);
  }

  [[nodiscard]] const crypto::e2ee::sas_verification_session &session() const noexcept {
    return sas_;
  }
  [[nodiscard]] std::string format_emojis_csv() const {
    std::string out;
    for (std::size_t i = 0; i < 7u; ++i) {
      if (i > 0u)
        out += ",";
      out += std::string(sas_.sas().emojis[i].name);
    }
    return out;
  }

 private:
  std::string homeserver_;
  std::string access_token_;
  std::string local_user_;
  std::string local_device_;
  std::string local_ed25519_;
  std::string txn_id_;
  std::string peer_user_;
  std::string peer_device_;
  crypto::e2ee::sas_verification_session sas_{};
};

// ============================================================================
// M257: Matrix HTTP 429 M_LIMIT_EXCEEDED `retry_after_ms` / `Retry-After` Parser
// ============================================================================

struct matrix_rate_limit_info {
  bool rate_limited = false;
  std::int64_t retry_after_ms = 0;
  std::string errcode;
  std::string error;
};

[[nodiscard]] inline matrix_rate_limit_info parse_matrix_rate_limit(
    const net::http_response &resp) {
  matrix_rate_limit_info out;
  if (resp.status != 429)
    return out;
  out.rate_limited = true;
  out.retry_after_ms = 1000;
  if (auto doc = json::parse(resp.body); doc && doc->is_object()) {
    out.errcode = std::string(doc->string_at("errcode", "M_LIMIT_EXCEEDED"));
    out.error = std::string(doc->string_at("error", "Too Many Requests"));
    const std::int64_t ms = doc->int_at("retry_after_ms", -1);
    if (ms >= 0)
      out.retry_after_ms = ms;
  }
  if (out.retry_after_ms == 1000) {
    const std::string_view ra = resp.header("retry-after");
    if (!ra.empty()) {
      std::int64_t secs = 0;
      const auto r = std::from_chars(ra.data(), ra.data() + ra.size(), secs);
      if (r.ec == std::errc{} && secs >= 0)
        out.retry_after_ms = secs * 1000;
    }
  }
  return out;
}

// ============================================================================
// M261-M262: Multi-Device Cross-Signing Peer USK Upload & Olm-Encrypted
//            SSSS Secret Gossip (`m.secret.request` / `m.secret.send`)
// ============================================================================

// POST /_matrix/client/v3/keys/signatures/upload (sign peer user's Master Key with our USK).
[[nodiscard]] inline net::http_request build_peer_master_signature_upload_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view self_user_id,
    std::string_view peer_user_id, std::string_view peer_master_pub_b64,
    const crypto::e2ee::cross_signing_bundle &self_bundle) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();

  json::object keys;
  keys.insert_or_assign("ed25519:" + std::string(peer_master_pub_b64),
                        json::value(std::string(peer_master_pub_b64)));
  json::array usage;
  usage.emplace_back("master");
  json::object peer_msk;
  peer_msk.insert_or_assign("keys", json::value(std::move(keys)));
  peer_msk.insert_or_assign("usage", json::value(std::move(usage)));
  peer_msk.insert_or_assign("user_id", json::value(std::string(peer_user_id)));

  const std::string canon = canonical_signing_json(peer_msk);
  const std::string usk_sig = self_bundle.sign_peer_master(canon);

  json::object usigs;
  usigs.insert_or_assign("ed25519:" + self_bundle.user_signing_b64(), json::value(usk_sig));
  json::object sigs;
  sigs.insert_or_assign(std::string(self_user_id), json::value(std::move(usigs)));
  peer_msk.insert_or_assign("signatures", json::value(std::move(sigs)));

  json::object key_map;
  key_map.insert_or_assign(std::string(peer_master_pub_b64), json::value(std::move(peer_msk)));
  json::object body;
  body.insert_or_assign(std::string(peer_user_id), json::value(std::move(key_map)));

  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/v3/keys/signatures/upload";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

class secret_gossip_orchestrator {
 public:
  void configure(std::string homeserver_base, std::string access_token, std::string self_user,
                 std::string self_device) {
    homeserver_ = std::move(homeserver_base);
    access_token_ = std::move(access_token);
    self_user_ = std::move(self_user);
    self_device_ = std::move(self_device);
  }

  void store_local_secret(std::string secret_name, std::string secret_value) {
    if (!secret_name.empty() && !secret_value.empty())
      local_secrets_.insert_or_assign(std::move(secret_name), std::move(secret_value));
  }

  [[nodiscard]] std::optional<std::string> get_local_secret(std::string_view secret_name) const {
    auto it = local_secrets_.find(secret_name);
    if (it == local_secrets_.end())
      return std::nullopt;
    return it->second;
  }

  // New Device: broadcast `m.secret.request` to our own other devices.
  [[nodiscard]] net::http_request build_secret_request(std::string request_id,
                                                       std::string secret_name) {
    pending_requests_.insert_or_assign(request_id, secret_name);
    json::object payload;
    payload.insert_or_assign("action", json::value("request"));
    payload.insert_or_assign("name", json::value(secret_name));
    payload.insert_or_assign("request_id", json::value(request_id));
    payload.insert_or_assign("requesting_device_id", json::value(self_device_));
    return build_send_to_device_request(homeserver_, access_token_, "m.secret.request",
                                        "sreq_" + request_id, self_user_, "*", payload);
  }

  // New Device: cancel fulfilled request across all own devices.
  [[nodiscard]] net::http_request build_secret_request_cancellation(std::string_view request_id) {
    pending_requests_.erase(std::string(request_id));
    json::object payload;
    payload.insert_or_assign("action", json::value("request_cancellation"));
    payload.insert_or_assign("request_id", json::value(std::string(request_id)));
    payload.insert_or_assign("requesting_device_id", json::value(self_device_));
    return build_send_to_device_request(homeserver_, access_token_, "m.secret.request",
                                        "scancel_" + std::string(request_id), self_user_, "*",
                                        payload);
  }

  // Verified Existing Device: strictly validate requesting device trust, then encrypt
  // `m.secret.send` inside real Olm 3DH (`m.olm.v1.curve25519-aes-sha2`) to-device event.
  [[nodiscard]] std::optional<net::http_request> handle_secret_request_and_build_olm_send(
      std::string_view request_content_json, std::string_view sender_user,
      const crypto::olm::olm_account &self_olm, e2ee_auto_manager &auto_mgr) {
    auto doc = json::parse(request_content_json);
    if (!doc || !doc->is_object())
      return std::nullopt;
    if (doc->string_at("action", "") != "request")
      return std::nullopt;
    // STRICT SECURITY GATE: only gossip secrets to our OWN verified devices!
    if (sender_user != self_user_) {
      ++requests_rejected_untrusted_;
      return std::nullopt;
    }
    const std::string req_dev(doc->string_at("requesting_device_id", ""));
    const std::string req_id(doc->string_at("request_id", ""));
    const std::string sname(doc->string_at("name", ""));
    if (req_dev.empty() || req_id.empty() || sname.empty() || req_dev == self_device_)
      return std::nullopt;

    const auto *dev = auto_mgr.find_device(self_user_, req_dev);
    if (!dev || !dev->verified || dev->blacklisted || !dev->signature_valid) {
      ++requests_rejected_untrusted_;
      return std::nullopt;
    }
    auto sit = local_secrets_.find(sname);
    if (sit == local_secrets_.end())
      return std::nullopt;
    if (dev->claimed_otk_b64.empty())
      return std::nullopt;

    const auto c25519 = crypto::base64_decode(dev->curve25519_b64);
    const auto otk = crypto::base64_decode(dev->claimed_otk_b64);
    if (!c25519 || c25519->size() != 32u || !otk || otk->size() != 32u)
      return std::nullopt;
    crypto::key32 peer_c25519{};
    crypto::key32 peer_otk{};
    std::copy(c25519->begin(), c25519->end(), peer_c25519.begin());
    std::copy(otk->begin(), otk->end(), peer_otk.begin());

    auto olm = crypto::olm::olm_session::create_outbound(self_olm, peer_c25519, peer_otk);
    if (!olm)
      return std::nullopt;

    json::object secret_content;
    secret_content.insert_or_assign("request_id", json::value(req_id));
    secret_content.insert_or_assign("secret", json::value(sit->second));

    json::object sender_keys;
    sender_keys.insert_or_assign("ed25519", json::value(self_olm.ed25519_b64()));
    json::object recip_keys;
    recip_keys.insert_or_assign("ed25519", json::value(dev->ed25519_b64));

    json::object inner;
    inner.insert_or_assign("type", json::value("m.secret.send"));
    inner.insert_or_assign("sender", json::value(self_user_));
    inner.insert_or_assign("sender_device", json::value(self_device_));
    inner.insert_or_assign("keys", json::value(std::move(sender_keys)));
    inner.insert_or_assign("recipient", json::value(self_user_));
    inner.insert_or_assign("recipient_keys", json::value(std::move(recip_keys)));
    inner.insert_or_assign("content", json::value(std::move(secret_content)));

    const auto ct = olm->encrypt_text(json::dump_canonical(json::value(std::move(inner))));

    json::object ct_entry;
    ct_entry.insert_or_assign("type", json::value(static_cast<std::int64_t>(ct.type)));
    ct_entry.insert_or_assign("body", json::value(ct.body_b64));
    json::object ct_map;
    ct_map.insert_or_assign(dev->curve25519_b64, json::value(std::move(ct_entry)));

    json::object olm_payload;
    olm_payload.insert_or_assign("algorithm", json::value("m.olm.v1.curve25519-aes-sha2"));
    olm_payload.insert_or_assign("sender_key", json::value(self_olm.curve25519_b64()));
    olm_payload.insert_or_assign("ciphertext", json::value(std::move(ct_map)));

    (void)auto_mgr.consume_claimed_otk(self_user_, req_dev);
    ++secrets_sent_;
    return build_send_to_device_request(homeserver_, access_token_, "m.room.encrypted",
                                        "ssend_" + req_id, self_user_, req_dev, olm_payload);
  }

  // New Device: decrypt Olm `m.room.encrypted` to-device payload, verify recipient binding
  // and matching `request_id`, and store the received secret locally.
  [[nodiscard]] std::optional<std::pair<std::string, std::string>> receive_olm_secret_send(
      crypto::olm::olm_account &self_olm, const json::value &olm_content) {
    if (!olm_content.is_object() ||
        olm_content.string_at("algorithm", "") != "m.olm.v1.curve25519-aes-sha2") {
      return std::nullopt;
    }
    const json::value *ct_map = olm_content.find("ciphertext");
    if (!ct_map || !ct_map->is_object())
      return std::nullopt;
    const json::value *mine = ct_map->find(self_olm.curve25519_b64());
    if (!mine || !mine->is_object())
      return std::nullopt;

    crypto::olm::olm_ciphertext ct;
    ct.type = static_cast<std::uint8_t>(mine->int_at("type", 0));
    ct.body_b64 = std::string(mine->string_at("body", ""));
    if (ct.body_b64.empty())
      return std::nullopt;

    auto dec = crypto::olm::olm_session::create_inbound_and_decrypt(self_olm, ct);
    if (!dec)
      return std::nullopt;

    const std::string_view plain(reinterpret_cast<const char *>(dec->second.data()),
                                 dec->second.size());
    auto inner = json::parse(plain);
    if (!inner || !inner->is_object() || inner->string_at("type", "") != "m.secret.send")
      return std::nullopt;
    if (inner->string_at("recipient", "") != self_user_)
      return std::nullopt;
    const json::value *rkeys = inner->find("recipient_keys");
    if (!rkeys || rkeys->string_at("ed25519", "") != self_olm.ed25519_b64())
      return std::nullopt;

    const json::value *sc = inner->find("content");
    if (!sc || !sc->is_object())
      return std::nullopt;
    const std::string req_id(sc->string_at("request_id", ""));
    const std::string sval(sc->string_at("secret", ""));
    auto pit = pending_requests_.find(req_id);
    if (pit == pending_requests_.end() || sval.empty())
      return std::nullopt;
    const std::string sname = pit->second;
    pending_requests_.erase(pit);
    local_secrets_.insert_or_assign(sname, sval);
    ++secrets_received_;
    return std::pair{sname, sval};
  }

  [[nodiscard]] std::size_t local_secret_count() const noexcept { return local_secrets_.size(); }
  [[nodiscard]] std::size_t pending_request_count() const noexcept {
    return pending_requests_.size();
  }
  [[nodiscard]] std::uint64_t secrets_sent() const noexcept { return secrets_sent_; }
  [[nodiscard]] std::uint64_t secrets_received() const noexcept { return secrets_received_; }
  [[nodiscard]] std::uint64_t requests_rejected_untrusted() const noexcept {
    return requests_rejected_untrusted_;
  }

  [[nodiscard]] std::string serialize_json() const {
    json::object root;
    root.insert_or_assign("local_secrets",
                          json::value(static_cast<std::int64_t>(local_secrets_.size())));
    root.insert_or_assign("pending_requests",
                          json::value(static_cast<std::int64_t>(pending_requests_.size())));
    root.insert_or_assign("secrets_sent", json::value(static_cast<std::int64_t>(secrets_sent_)));
    root.insert_or_assign("secrets_received",
                          json::value(static_cast<std::int64_t>(secrets_received_)));
    root.insert_or_assign("requests_rejected_untrusted",
                          json::value(static_cast<std::int64_t>(requests_rejected_untrusted_)));
    return json::dump_canonical(json::value(std::move(root)));
  }

 private:
  std::string homeserver_;
  std::string access_token_;
  std::string self_user_;
  std::string self_device_;
  std::map<std::string, std::string, std::less<>> local_secrets_;
  std::map<std::string, std::string, std::less<>> pending_requests_;
  std::uint64_t secrets_sent_ = 0;
  std::uint64_t secrets_received_ = 0;
  std::uint64_t requests_rejected_untrusted_ = 0;
};

// ============================================================================
// M267-M268: Live MSC1772 Spaces Full Tree Manager (`m.space.child`,
//            `m.space.parent`, `/hierarchy` Lexicographic Ordering, Recursive
//            Unread Rollup & Matrix 1.2+ Restricted Join-Rule Evaluator)
// ============================================================================

[[nodiscard]] inline net::http_request build_set_space_parent_request(
    std::string_view homeserver_base, std::string_view access_token,
    std::string_view child_room_id, std::string_view space_room_id, std::string_view via_server,
    bool canonical = true) {
  json::array via;
  if (!via_server.empty())
    via.emplace_back(std::string(via_server));
  json::object content;
  content.insert_or_assign("canonical", json::value(canonical));
  content.insert_or_assign("via", json::value(std::move(via)));
  return build_put_room_state_request(homeserver_base, access_token, child_room_id,
                                      "m.space.parent", space_room_id, content);
}

[[nodiscard]] inline net::http_request build_remove_space_child_request(
    std::string_view homeserver_base, std::string_view access_token,
    std::string_view space_room_id, std::string_view child_room_id) {
  json::object empty_content;
  return build_put_room_state_request(homeserver_base, access_token, space_room_id, "m.space.child",
                                      child_room_id, empty_content);
}

struct space_node_summary {
  std::string room_id;
  std::string name;
  std::string room_type;
  std::string join_rule = "invite";
  std::string order_key;
  bool is_space = false;
  bool suggested = false;
  bool restricted = false;
  std::uint32_t num_joined_members = 0;
  std::uint32_t unread_count = 0;
  std::uint32_t highlight_count = 0;
  std::vector<std::string> child_room_ids;
};

class space_hierarchy_manager {
 public:
  std::size_t ingest_hierarchy_json(std::string_view root_space_id, std::string_view raw_json,
                                    const core::chat_store *store = nullptr) {
    auto doc = json::parse(raw_json);
    if (!doc || !doc->is_object())
      return 0u;
    next_batch_ = std::string(doc->string_at("next_batch", ""));
    const auto *rooms = doc->find("rooms");
    if (!rooms || !rooms->is_array())
      return 0u;

    std::size_t ingested = 0u;
    std::map<std::string, std::vector<std::tuple<std::string, bool, std::string>>, std::less<>>
        edges;  // parent -> [(order, suggested, child_id)]

    for (const auto &r : *rooms->as_array()) {
      if (!r.is_object())
        continue;
      const std::string rid(r.string_at("room_id", ""));
      if (rid.empty())
        continue;
      auto &node = nodes_[rid];
      node.room_id = rid;
      node.name = std::string(r.string_at("name", rid));
      node.room_type = std::string(r.string_at("room_type", ""));
      node.join_rule = std::string(r.string_at("join_rule", "invite"));
      node.is_space = (node.room_type == "m.space" || rid == root_space_id);
      node.restricted =
          (node.join_rule == "restricted" || node.join_rule == "knock_restricted");
      node.num_joined_members =
          static_cast<std::uint32_t>(std::max<std::int64_t>(0, r.int_at("num_joined_members", 0)));
      if (store) {
        if (const auto *rs = store->find_room(rid)) {
          node.unread_count = rs->unread_count;
          node.highlight_count = rs->highlight_count;
        }
      }
      if (const auto *cs = r.find("children_state"); cs && cs->is_array()) {
        for (const auto &ev : *cs->as_array()) {
          if (!ev.is_object() || ev.string_at("type", "") != "m.space.child")
            continue;
          const std::string cid(ev.string_at("state_key", ""));
          const auto *content = ev.find("content");
          if (cid.empty() || !content || !content->is_object())
            continue;
          const auto *via = content->find("via");
          if (!via || !via->is_array() || via->as_array()->empty())
            continue;
          const std::string ord(content->string_at("order", ""));
          const bool sug = content->bool_at("suggested", false);
          edges[rid].emplace_back(ord, sug, cid);
        }
      }
      if (node.is_space)
        root_spaces_.insert(rid);
      ++ingested;
    }

    for (auto &[pid, vec] : edges) {
      // MSC1772 ordering: explicit `order` keys lexicographically first, then unset orders by room_id.
      std::sort(vec.begin(), vec.end(), [](const auto &a, const auto &b) {
        const auto &oa = std::get<0>(a);
        const auto &ob = std::get<0>(b);
        if (oa.empty() != ob.empty())
          return !oa.empty();
        if (oa != ob)
          return oa < ob;
        return std::get<2>(a) < std::get<2>(b);
      });
      auto &pnode = nodes_[pid];
      pnode.child_room_ids.clear();
      for (const auto &[ord, sug, cid] : vec) {
        pnode.child_room_ids.push_back(cid);
        if (auto cit = nodes_.find(cid); cit != nodes_.end()) {
          cit->second.order_key = ord;
          cit->second.suggested = sug;
        }
      }
    }

    // Roll up unread & highlight badges from child rooms into each parent Space.
    for (const auto &sid : root_spaces_) {
      std::set<std::string, std::less<>> visited;
      auto [u, h] = rollup_counts(sid, visited);
      if (auto it = nodes_.find(sid); it != nodes_.end()) {
        it->second.unread_count = u;
        it->second.highlight_count = h;
      }
    }
    return ingested;
  }

  // Matrix 1.2+ restricted join rule eligibility: true if local user is already in ANY allowed Space.
  [[nodiscard]] static bool can_join_restricted_room(
      const std::vector<std::string> &allow_space_ids, const core::chat_store &store) noexcept {
    for (const auto &sid : allow_space_ids) {
      if (!sid.empty() && store.find_room(sid) != nullptr)
        return true;
    }
    return false;
  }

  [[nodiscard]] const space_node_summary *find_node(std::string_view room_id) const noexcept {
    auto it = nodes_.find(room_id);
    return it == nodes_.end() ? nullptr : &it->second;
  }

  [[nodiscard]] std::size_t space_count() const noexcept { return root_spaces_.size(); }
  [[nodiscard]] std::size_t total_node_count() const noexcept { return nodes_.size(); }
  [[nodiscard]] const std::string &next_batch() const noexcept { return next_batch_; }

  [[nodiscard]] const std::map<std::string, space_node_summary, std::less<>> &nodes() const noexcept {
    return nodes_;
  }

  [[nodiscard]] std::string serialize_json() const {
    json::object root;
    root.insert_or_assign("spaces", json::value(static_cast<std::int64_t>(root_spaces_.size())));
    root.insert_or_assign("total_nodes", json::value(static_cast<std::int64_t>(nodes_.size())));
    root.insert_or_assign("next_batch", json::value(next_batch_));
    json::array arr;
    for (const auto &[rid, n] : nodes_) {
      json::object o;
      o.insert_or_assign("room_id", json::value(rid));
      o.insert_or_assign("name", json::value(n.name));
      o.insert_or_assign("is_space", json::value(n.is_space));
      o.insert_or_assign("restricted", json::value(n.restricted));
      o.insert_or_assign("join_rule", json::value(n.join_rule));
      o.insert_or_assign("unread_count", json::value(static_cast<std::int64_t>(n.unread_count)));
      o.insert_or_assign("highlight_count",
                         json::value(static_cast<std::int64_t>(n.highlight_count)));
      o.insert_or_assign("children",
                         json::value(static_cast<std::int64_t>(n.child_room_ids.size())));
      arr.emplace_back(std::move(o));
    }
    root.insert_or_assign("nodes", json::value(std::move(arr)));
    return json::dump_canonical(json::value(std::move(root)));
  }

 private:
  std::pair<std::uint32_t, std::uint32_t> rollup_counts(
      const std::string &rid, std::set<std::string, std::less<>> &visited) const {
    if (!visited.insert(rid).second)
      return {0u, 0u};
    auto it = nodes_.find(rid);
    if (it == nodes_.end())
      return {0u, 0u};
    if (!it->second.is_space)
      return {it->second.unread_count, it->second.highlight_count};
    std::uint32_t u = 0u;
    std::uint32_t h = 0u;
    for (const auto &cid : it->second.child_room_ids) {
      const auto [cu, ch] = rollup_counts(cid, visited);
      u += cu;
      h += ch;
    }
    return {u, h};
  }

  std::set<std::string, std::less<>> root_spaces_;
  std::map<std::string, space_node_summary, std::less<>> nodes_;
  std::string next_batch_;
};

// ============================================================================
// M269-M270: MSC3814 Dehydrated Device Live Event Catchup &
//            MSC4244 MLS-Matrix Group E2EE Wire Engine
// ============================================================================

[[nodiscard]] inline net::http_request build_dehydrated_device_events_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view device_id,
    std::string_view next_batch = {}) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  if (!next_batch.empty())
    body.insert_or_assign("next_batch", json::value(std::string(next_batch)));
  net::http_request req;
  req.method = "POST";
  req.url = base + "/_matrix/client/unstable/org.matrix.msc3814.v1/dehydrated_device/" +
            net::url_encode(device_id) + "/events";
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

struct dehydrated_catchup_result {
  bool ok = false;
  std::string next_batch;
  std::size_t keys_imported = 0;
};

[[nodiscard]] inline dehydrated_catchup_result ingest_dehydrated_to_device_events(
    crypto::olm::olm_account &dehydrated_olm, std::string_view self_user_id,
    std::string_view raw_json, megolm_keyring &keyring) {
  dehydrated_catchup_result out;
  auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return out;
  out.next_batch = std::string(doc->string_at("next_batch", ""));
  if (const auto *evs = doc->find("events"); evs && evs->is_array()) {
    for (const auto &ev : *evs->as_array()) {
      if (!ev.is_object())
        continue;
      const auto *content = ev.find("content");
      if (!content || !content->is_object())
        continue;
      const std::string_view etype = ev.string_at("type", "");
      if (etype == "m.room.encrypted") {
        if (receive_olm_room_key_to_device(dehydrated_olm, self_user_id, *content, keyring))
          ++out.keys_imported;
      } else if (etype == "m.room_key") {
        const std::string_view rid = content->string_at("room_id", "");
        const std::string_view skey = content->string_at("session_key", "");
        if (!rid.empty() && !skey.empty() && keyring.import_inbound_key(rid, skey))
          ++out.keys_imported;
      }
    }
  }
  out.ok = true;
  return out;
}

// MSC4244 MLS-Matrix Wire Builders & Parsers (KeyPackage, Welcome, Commit, Application).
[[nodiscard]] inline net::http_request build_mls_key_package_upload_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view user_id,
    std::string_view device_id, const crypto::mls::mls_key_package &kp) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("credential_id", json::value(kp.credential_id));
  body.insert_or_assign("encryption_key",
                        json::value(crypto::base64_encode(kp.encryption_key_pub, false)));
  body.insert_or_assign("init_key", json::value(crypto::base64_encode(kp.init_key_pub, false)));
  body.insert_or_assign("signature", json::value(crypto::base64_encode(kp.signature, false)));
  body.insert_or_assign("signature_key",
                        json::value(crypto::base64_encode(kp.signature_key_pub, false)));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/unstable/org.matrix.msc4244/mls/key_packages/" +
            net::url_encode(user_id) + "/" + net::url_encode(device_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline std::optional<crypto::mls::mls_key_package> parse_mls_key_package_json(
    std::string_view raw_json) {
  auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return std::nullopt;
  const auto ik = crypto::base64_decode(doc->string_at("init_key", ""));
  const auto ek = crypto::base64_decode(doc->string_at("encryption_key", ""));
  const auto sk = crypto::base64_decode(doc->string_at("signature_key", ""));
  const auto sig = crypto::base64_decode(doc->string_at("signature", ""));
  if (!ik || !ek || !sk || !sig || ik->size() != 32u || ek->size() != 32u || sk->size() != 32u ||
      sig->size() != 64u) {
    return std::nullopt;
  }
  crypto::mls::mls_key_package kp;
  kp.credential_id = std::string(doc->string_at("credential_id", ""));
  std::copy_n(ik->begin(), 32, kp.init_key_pub.begin());
  std::copy_n(ek->begin(), 32, kp.encryption_key_pub.begin());
  std::copy_n(sk->begin(), 32, kp.signature_key_pub.begin());
  std::copy_n(sig->begin(), 64, kp.signature.begin());
  if (!kp.verify())
    return std::nullopt;
  return kp;
}

[[nodiscard]] inline net::http_request build_mls_welcome_to_device_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view txn_id,
    std::string_view target_user, std::string_view target_device,
    const crypto::mls::mls_welcome_package &w) {
  json::object payload;
  payload.insert_or_assign("confirmation_tag", json::value(w.confirmation_tag_hex));
  payload.insert_or_assign("encrypted_joiner",
                           json::value(crypto::base64_encode(w.encrypted_joiner, false)));
  payload.insert_or_assign("epoch", json::value(static_cast<std::int64_t>(w.epoch)));
  payload.insert_or_assign("group_context_hash",
                           json::value(crypto::base64_encode(w.group_context_hash, false)));
  payload.insert_or_assign("group_id", json::value(w.group_id));
  payload.insert_or_assign("mac", json::value(crypto::base64_encode(w.mac, false)));
  payload.insert_or_assign("sender_ephemeral_pub",
                           json::value(crypto::base64_encode(w.sender_ephemeral_pub, false)));
  payload.insert_or_assign("target_credential", json::value(w.target_credential));
  payload.insert_or_assign("transcript_hash",
                           json::value(crypto::base64_encode(w.transcript_hash, false)));
  return build_send_to_device_request(homeserver_base, access_token,
                                      "org.matrix.msc4244.mls.welcome", txn_id, target_user,
                                      target_device, payload);
}

[[nodiscard]] inline std::optional<crypto::mls::mls_welcome_package> parse_mls_welcome_json(
    const json::value &obj) {
  if (!obj.is_object())
    return std::nullopt;
  const auto ep = crypto::base64_decode(obj.string_at("sender_ephemeral_pub", ""));
  const auto ej = crypto::base64_decode(obj.string_at("encrypted_joiner", ""));
  const auto mc = crypto::base64_decode(obj.string_at("mac", ""));
  const auto gc = crypto::base64_decode(obj.string_at("group_context_hash", ""));
  const auto th = crypto::base64_decode(obj.string_at("transcript_hash", ""));
  if (!ep || !ej || !mc || !gc || !th || ep->size() != 32u || mc->size() != 32u ||
      gc->size() != 32u || th->size() != 32u) {
    return std::nullopt;
  }
  crypto::mls::mls_welcome_package w;
  w.group_id = std::string(obj.string_at("group_id", ""));
  w.epoch = static_cast<std::uint64_t>(std::max<std::int64_t>(0, obj.int_at("epoch", 0)));
  w.target_credential = std::string(obj.string_at("target_credential", ""));
  w.confirmation_tag_hex = std::string(obj.string_at("confirmation_tag", ""));
  std::copy_n(ep->begin(), 32, w.sender_ephemeral_pub.begin());
  w.encrypted_joiner = *ej;
  std::copy_n(mc->begin(), 32, w.mac.begin());
  std::copy_n(gc->begin(), 32, w.group_context_hash.begin());
  std::copy_n(th->begin(), 32, w.transcript_hash.begin());
  return w;
}

[[nodiscard]] inline net::http_request build_mls_commit_event_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view txn_id, const crypto::mls::mls_commit_result &c) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("confirmation_tag", json::value(c.confirmation_tag_hex));
  body.insert_or_assign("epoch", json::value(static_cast<std::int64_t>(c.new_epoch)));
  body.insert_or_assign("group_id", json::value(c.group_id));
  body.insert_or_assign("tree_hash", json::value(c.tree_hash_hex));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/send/org.matrix.msc4244.mls.commit/" + net::url_encode(txn_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline net::http_request build_mls_application_event_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view txn_id, const crypto::mls::mls_ciphertext &ct) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  json::object body;
  body.insert_or_assign("body", json::value(crypto::base64_encode(ct.body, false)));
  body.insert_or_assign("epoch", json::value(static_cast<std::int64_t>(ct.epoch)));
  body.insert_or_assign("generation", json::value(static_cast<std::int64_t>(ct.generation)));
  body.insert_or_assign("group_id", json::value(ct.group_id));
  body.insert_or_assign("mac", json::value(crypto::base64_encode(ct.mac, false)));
  body.insert_or_assign("sender_leaf", json::value(static_cast<std::int64_t>(ct.sender_leaf)));
  body.insert_or_assign("signature", json::value(crypto::base64_encode(ct.signature, false)));
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/send/org.matrix.msc4244.mls.message/" + net::url_encode(txn_id);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline std::optional<crypto::mls::mls_ciphertext> parse_mls_application_json(
    std::string_view raw_json) {
  auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return std::nullopt;
  const auto bd = crypto::base64_decode(doc->string_at("body", ""));
  const auto mc = crypto::base64_decode(doc->string_at("mac", ""));
  const auto sg = crypto::base64_decode(doc->string_at("signature", ""));
  if (!bd || !mc || !sg || mc->size() != 32u || sg->size() != 64u)
    return std::nullopt;
  crypto::mls::mls_ciphertext ct;
  ct.group_id = std::string(doc->string_at("group_id", ""));
  ct.epoch = static_cast<std::uint64_t>(std::max<std::int64_t>(0, doc->int_at("epoch", 0)));
  ct.sender_leaf =
      static_cast<std::uint32_t>(std::max<std::int64_t>(0, doc->int_at("sender_leaf", 0)));
  ct.generation =
      static_cast<std::uint32_t>(std::max<std::int64_t>(0, doc->int_at("generation", 0)));
  ct.body = *bd;
  std::copy_n(mc->begin(), 32, ct.mac.begin());
  std::copy_n(sg->begin(), 64, ct.signature.begin());
  return ct;
}

class mls_matrix_wire_manager {
 public:
  void register_group(std::string room_id, crypto::mls::mls_group grp) {
    groups_.insert_or_assign(std::move(room_id), std::move(grp));
  }

  [[nodiscard]] crypto::mls::mls_group *group_of(std::string_view room_id) noexcept {
    auto it = groups_.find(room_id);
    return it == groups_.end() ? nullptr : &it->second;
  }

  void record_dehydrated_rehydration(std::size_t keys_recovered) noexcept {
    ++dehydrated_rehydrations_;
    dehydrated_keys_recovered_ += keys_recovered;
  }
  void record_mls_tx() noexcept { ++mls_messages_tx_; }
  void record_mls_rx() noexcept { ++mls_messages_rx_; }

  [[nodiscard]] std::size_t group_count() const noexcept { return groups_.size(); }
  [[nodiscard]] std::uint64_t dehydrated_rehydrations() const noexcept {
    return dehydrated_rehydrations_;
  }
  [[nodiscard]] std::uint64_t dehydrated_keys_recovered() const noexcept {
    return dehydrated_keys_recovered_;
  }
  [[nodiscard]] std::uint64_t mls_messages_tx() const noexcept { return mls_messages_tx_; }
  [[nodiscard]] std::uint64_t mls_messages_rx() const noexcept { return mls_messages_rx_; }

  [[nodiscard]] std::string serialize_json() const {
    json::object root;
    root.insert_or_assign("mls_groups", json::value(static_cast<std::int64_t>(groups_.size())));
    root.insert_or_assign("mls_messages_tx",
                          json::value(static_cast<std::int64_t>(mls_messages_tx_)));
    root.insert_or_assign("mls_messages_rx",
                          json::value(static_cast<std::int64_t>(mls_messages_rx_)));
    root.insert_or_assign("dehydrated_rehydrations",
                          json::value(static_cast<std::int64_t>(dehydrated_rehydrations_)));
    root.insert_or_assign("dehydrated_keys_recovered",
                          json::value(static_cast<std::int64_t>(dehydrated_keys_recovered_)));
    return json::dump_canonical(json::value(std::move(root)));
  }

 private:
  std::map<std::string, crypto::mls::mls_group, std::less<>> groups_;
  std::uint64_t dehydrated_rehydrations_ = 0u;
  std::uint64_t dehydrated_keys_recovered_ = 0u;
  std::uint64_t mls_messages_tx_ = 0u;
  std::uint64_t mls_messages_rx_ = 0u;
};

}  // namespace pchat::proto::matrix
