// SPDX-License-Identifier: AGPL-3.0-only
// pchat.proto.matrix.client -- Matrix Client-Server & Sliding Sync (MSC4186)
// state machine: .well-known discovery, password login, full /sync ingestion
// into core::chat_store, desync gap detection, and latency percentiles.
export module pchat.proto.matrix.client;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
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

  void record_latency(std::int64_t ms) {
    ++total_syncs;
    latencies_ms.push_back(ms);
    if (latencies_ms.size() > 256)
      latencies_ms.erase(latencies_ms.begin());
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

struct sync_outcome {
  std::string next_batch;
  std::vector<sync_gap_report> gaps;
  std::size_t rooms_updated = 0;
  std::size_t events_added = 0;
  bool ok = false;
  std::string error;
};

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

// Build MSC4186 Simplified Sliding Sync POST request.
[[nodiscard]] inline net::http_request build_sliding_sync_request(
    std::string_view homeserver_base, std::string_view access_token,
    std::string_view pos_token = {}, std::int32_t timeline_limit = 20) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  std::string url = base + "/_matrix/client/unstable/org.matrix.simplified_msc3575/sync";
  if (!pos_token.empty())
    url += "?pos=" + net::url_encode(pos_token);

  json::object list_all;
  json::array ranges;
  json::array first_range;
  first_range.emplace_back(0);
  first_range.emplace_back(49);
  ranges.emplace_back(std::move(first_range));
  list_all.insert_or_assign("ranges", json::value(std::move(ranges)));
  list_all.insert_or_assign("timeline_limit", json::value(timeline_limit));

  json::object lists;
  lists.insert_or_assign("all_rooms", json::value(std::move(list_all)));

  json::object body;
  body.insert_or_assign("lists", json::value(std::move(lists)));

  net::http_request req;
  req.method = "POST";
  req.url = std::move(url);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

// Ingest a Matrix /sync JSON response directly into core::chat_store.
[[nodiscard]] inline sync_outcome ingest_sync_response(
    core::chat_store &store, const core::account_id &account, std::string_view self_user_id,
    std::string_view raw_json, sync_metrics *metrics = nullptr) {
  sync_outcome out;
  auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object()) {
    out.error = "invalid /sync JSON";
    return out;
  }
  out.next_batch = std::string(doc->string_at("next_batch", ""));

  const json::value *rooms = doc->find("rooms");
  const json::value *join = rooms ? rooms->find("join") : nullptr;
  if (join && join->is_object()) {
    for (const auto &[rid, rdata] : *join->as_object()) {
      if (!rdata.is_object())
        continue;
      ++out.rooms_updated;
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
            } else if (etype == "m.room.power_levels") {
              room->powers = parse_power_levels(*content);
            } else if (etype == "m.room.encryption") {
              if (room->encryption == core::encryption_state::none)
                room->encryption = core::encryption_state::unverified;
            }
          }
        }
      }

      // Ephemeral events (typing indicators)
      if (const json::value *eph = rdata.find("ephemeral"); eph && eph->is_object()) {
        if (const json::value *evs = eph->find("events"); evs && evs->is_array()) {
          for (const auto &ev : *evs->as_array()) {
            if (ev.string_at("type", "") == "m.typing") {
              room->typing_users.clear();
              const json::value *content = ev.find("content");
              const json::value *uids = content ? content->find("user_ids") : nullptr;
              if (uids && uids->is_array()) {
                for (const auto &u : *uids->as_array())
                  if (u.is_string())
                    room->typing_users.emplace_back(u.as_string());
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
            const std::string_view etype = ev.string_at("type", "");
            if (etype == "m.room.redaction") {
              const std::string_view target = ev.string_at("redacts", "");
              auto it = store.timelines.find(rid);
              if (!target.empty() && it != store.timelines.end()) {
                for (auto &existing : it->second) {
                  if (existing.id.value == target) {
                    existing.kind = core::message_kind::redacted;
                    existing.body = "Message redacted";
                    existing.formatted_html.clear();
                  }
                }
              }
              continue;
            }
            if (auto rx = parse_reaction_event(ev)) {
              auto it = store.timelines.find(rid);
              if (it != store.timelines.end()) {
                for (auto &existing : it->second) {
                  if (existing.id == rx->target_event_id) {
                    bool found = false;
                    for (auto &grp : existing.reactions) {
                      if (grp.key == rx->key) {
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
              continue;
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
    }
  }

  store.sort_rooms();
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

}  // namespace pchat::proto::matrix
