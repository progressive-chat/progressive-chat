// SPDX-License-Identifier: AGPL-3.0-only
// pchat.proto.matrix.rtc -- Pure C++26 MatrixRTC / Element Call signaling &
// E2EE media key engine (0% Rust):
//   * MSC3401 (`m.call.member` / `org.matrix.msc3401.call.member`) sticky state
//   * MSC4143 (`org.matrix.msc4143.rtc_foci`) `.well-known` LiveKit focus discovery
//   * LiveKit SFU JWT exchange request builder & parser (`/sfu/get`)
//   * MSC3898 MatrixRTC E2EE media frame key generation & epoch ratcheting
//   * Deterministic `rtc_call_session` call lifecycle state machine
export module pchat.proto.matrix.rtc;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.crypto.primitives;
import pchat.net.http;

export namespace pchat::proto::matrix::rtc {

namespace json = pchat::core::json;

struct rtc_focus {
  std::string type;                 // e.g. "livekit"
  std::string livekit_service_url;  // e.g. "https://livekit-jwt.call.matrix.org"
  std::string livekit_alias;        // room ID or alias for SFU slot
};

struct call_membership {
  std::string user_id;
  std::string device_id;
  std::string call_id;
  std::string application = "m.call";
  std::string scope = "m.room";
  core::moment created_ts = 0;
  core::moment expires_ts = 0;
  std::vector<rtc_focus> foci_preferred;

  [[nodiscard]] bool is_expired(core::moment now_ms) const noexcept {
    return expires_ts > 0 && now_ms >= expires_ts;
  }
};

struct sfu_credentials {
  std::string websocket_url;  // wss://...
  std::string jwt;
  bool valid = false;
};

// MSC3898 MatrixRTC E2EE Media Frame Key (AES-256 + monotonic ratchet epoch).
struct media_encryption_key {
  std::uint32_t index = 0;
  std::array<std::uint8_t, 32> key{};
  core::moment created_ts = 0;

  [[nodiscard]] std::string key_b64() const { return crypto::base64_encode(key, false); }
};

[[nodiscard]] inline media_encryption_key generate_media_key(std::uint32_t index,
                                                             core::moment now_ms = 0) {
  media_encryption_key out;
  out.index = index;
  crypto::random_bytes(out.key);
  out.created_ts = now_ms;
  return out;
}

// Forward-secret media key ratchet using HKDF-SHA256 (used when a member leaves).
[[nodiscard]] inline media_encryption_key ratchet_media_key(const media_encryption_key &prev,
                                                            core::moment now_ms = 0) {
  static constexpr std::array<std::uint8_t, 16> kInfo = {'M', 'A', 'T', 'R', 'I', 'X', '_', 'R',
                                                         'T', 'C', '_', 'M', 'S', 'C', '3', '8'};
  const auto derived = crypto::hkdf_sha256({}, prev.key, kInfo, 32);
  media_encryption_key next;
  next.index = prev.index + 1u;
  std::copy_n(derived.begin(), 32, next.key.begin());
  next.created_ts = now_ms;
  return next;
}

// Build `m.call.encryption_keys` to-device payload (MSC3898).
[[nodiscard]] inline std::string build_encryption_keys_json(std::string_view call_id,
                                                            std::string_view device_id,
                                                            const media_encryption_key &mk) {
  json::object key_entry;
  key_entry.insert_or_assign("index", json::value(static_cast<std::int64_t>(mk.index)));
  key_entry.insert_or_assign("key", json::value(mk.key_b64()));
  json::array keys;
  keys.emplace_back(std::move(key_entry));

  json::object root;
  root.insert_or_assign("call_id", json::value(std::string(call_id)));
  root.insert_or_assign("device_id", json::value(std::string(device_id)));
  root.insert_or_assign("keys", json::value(std::move(keys)));
  return json::dump_canonical(json::value(std::move(root)));
}

// Parse MSC4143 `org.matrix.msc4143.rtc_foci` from `/.well-known/matrix/client`.
[[nodiscard]] inline std::vector<rtc_focus> parse_well_known_rtc_foci(
    std::string_view well_known_json) {
  std::vector<rtc_focus> out;
  auto doc = json::parse(well_known_json);
  if (!doc || !doc->is_object())
    return out;
  const json::value *arr = doc->find("org.matrix.msc4143.rtc_foci");
  if (!arr)
    arr = doc->find("rtc_foci");
  if (!arr || !arr->is_array())
    return out;
  for (const auto &item : *arr->as_array()) {
    if (!item.is_object())
      continue;
    rtc_focus f;
    f.type = std::string(item.string_at("type", ""));
    f.livekit_service_url = std::string(item.string_at("livekit_service_url", ""));
    f.livekit_alias = std::string(item.string_at("livekit_alias", ""));
    if (!f.type.empty() && !f.livekit_service_url.empty())
      out.push_back(std::move(f));
  }
  return out;
}

// Build MSC3401 `org.matrix.msc3401.call.member` state content JSON.
[[nodiscard]] inline std::string build_call_member_state_json(const call_membership &m) {
  json::array foci;
  for (const auto &f : m.foci_preferred) {
    json::object fo;
    fo.insert_or_assign("type", json::value(f.type));
    fo.insert_or_assign("livekit_service_url", json::value(f.livekit_service_url));
    if (!f.livekit_alias.empty())
      fo.insert_or_assign("livekit_alias", json::value(f.livekit_alias));
    foci.emplace_back(std::move(fo));
  }
  json::object mem;
  mem.insert_or_assign("application", json::value(m.application));
  mem.insert_or_assign("call_id", json::value(m.call_id));
  mem.insert_or_assign("device_id", json::value(m.device_id));
  mem.insert_or_assign("scope", json::value(m.scope));
  mem.insert_or_assign("created_ts", json::value(m.created_ts));
  mem.insert_or_assign("expires", json::value(m.expires_ts));
  mem.insert_or_assign("foci_preferred", json::value(std::move(foci)));

  json::array list;
  list.emplace_back(std::move(mem));
  json::object root;
  root.insert_or_assign("memberships", json::value(std::move(list)));
  return json::dump_canonical(json::value(std::move(root)));
}

// Parse MSC3401 state event (`m.call.member` or `org.matrix.msc3401.call.member`).
[[nodiscard]] inline std::vector<call_membership> parse_call_member_event(
    const json::value &ev, core::moment now_ms = 0) {
  std::vector<call_membership> out;
  const std::string_view type = ev.string_at("type", "");
  if (type != "m.call.member" && type != "org.matrix.msc3401.call.member")
    return out;
  const std::string sender(ev.string_at("sender", ev.string_at("state_key", "")));
  const json::value *content = ev.find("content");
  if (!content || !content->is_object())
    return out;
  const json::value *memberships = content->find("memberships");
  if (!memberships || !memberships->is_array())
    return out;
  for (const auto &m : *memberships->as_array()) {
    if (!m.is_object())
      continue;
    call_membership cm;
    cm.user_id = sender;
    cm.application = std::string(m.string_at("application", "m.call"));
    cm.call_id = std::string(m.string_at("call_id", ""));
    cm.device_id = std::string(m.string_at("device_id", ""));
    cm.scope = std::string(m.string_at("scope", "m.room"));
    cm.created_ts = m.int_at("created_ts", 0);
    cm.expires_ts = m.int_at("expires", 0);
    if (const json::value *fp = m.find("foci_preferred"); fp && fp->is_array()) {
      for (const auto &fv : *fp->as_array()) {
        if (!fv.is_object())
          continue;
        rtc_focus f;
        f.type = std::string(fv.string_at("type", ""));
        f.livekit_service_url = std::string(fv.string_at("livekit_service_url", ""));
        f.livekit_alias = std::string(fv.string_at("livekit_alias", ""));
        if (!f.type.empty())
          cm.foci_preferred.push_back(std::move(f));
      }
    }
    if (now_ms > 0 && cm.is_expired(now_ms))
      continue;
    if (!cm.device_id.empty())
      out.push_back(std::move(cm));
  }
  return out;
}

// Build LiveKit JWT service `/sfu/get` request using Matrix OpenID token.
[[nodiscard]] inline net::http_request build_sfu_token_request(
    std::string_view livekit_service_url, std::string_view room_id, std::string_view device_id,
    std::string_view openid_access_token, std::string_view matrix_server_name) {
  std::string base(livekit_service_url);
  while (!base.empty() && base.back() == '/')
    base.pop_back();

  json::object oid;
  oid.insert_or_assign("access_token", json::value(std::string(openid_access_token)));
  oid.insert_or_assign("token_type", json::value("Bearer"));
  oid.insert_or_assign("matrix_server_name", json::value(std::string(matrix_server_name)));
  oid.insert_or_assign("expires_in", json::value(3600));

  json::object body;
  body.insert_or_assign("room", json::value(std::string(room_id)));
  body.insert_or_assign("device_id", json::value(std::string(device_id)));
  body.insert_or_assign("slot_id", json::value("m.call#ROOM"));
  body.insert_or_assign("openid_token", json::value(std::move(oid)));

  net::http_request req;
  req.method = "POST";
  req.url = base + "/sfu/get";
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = json::dump_canonical(json::value(std::move(body)));
  return req;
}

[[nodiscard]] inline sfu_credentials parse_sfu_token_response(std::string_view raw_json) {
  sfu_credentials out;
  auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return out;
  out.websocket_url = std::string(doc->string_at("url", ""));
  out.jwt = std::string(doc->string_at("jwt", ""));
  out.valid = !out.websocket_url.empty() && !out.jwt.empty();
  return out;
}

enum class call_phase : std::uint8_t {
  idle = 0,
  discovering_focus = 1,
  requesting_sfu_token = 2,
  connected = 3,
  ended = 4,
};

[[nodiscard]] constexpr std::string_view call_phase_name(call_phase p) noexcept {
  switch (p) {
    case call_phase::idle: return "Idle";
    case call_phase::discovering_focus: return "Discovering Focus";
    case call_phase::requesting_sfu_token: return "Requesting SFU Token";
    case call_phase::connected: return "Connected";
    case call_phase::ended: return "Ended";
  }
  return "Idle";
}

// MatrixRTC call session state machine (audio/video/screen-share + E2EE key rotation).
class rtc_call_session {
 public:
  void begin_join(core::room_id room, std::string self_user, std::string device_id,
                  core::moment now_ms = 0) {
    room_ = std::move(room);
    self_user_ = std::move(self_user);
    device_id_ = std::move(device_id);
    call_id_ = "rtc-" + std::to_string(now_ms > 0 ? now_ms : 1);
    phase_ = call_phase::discovering_focus;
    participants_.clear();
    media_key_ = generate_media_key(0, now_ms);
    muted_ = false;
    video_enabled_ = false;
    screen_sharing_ = false;
  }

  void set_discovered_focus(rtc_focus focus) {
    active_focus_ = std::move(focus);
    if (phase_ == call_phase::discovering_focus)
      phase_ = call_phase::requesting_sfu_token;
  }

  void mark_connected(sfu_credentials creds, core::moment now_ms = 0) {
    sfu_ = std::move(creds);
    phase_ = call_phase::connected;
    call_membership self_m;
    self_m.user_id = self_user_;
    self_m.device_id = device_id_;
    self_m.call_id = call_id_;
    self_m.created_ts = now_ms;
    self_m.expires_ts = now_ms + 3'600'000LL;
    if (active_focus_)
      self_m.foci_preferred.push_back(*active_focus_);
    upsert_participant(std::move(self_m));
  }

  void upsert_participant(call_membership m) {
    for (auto &p : participants_) {
      if (p.user_id == m.user_id && p.device_id == m.device_id) {
        p = std::move(m);
        return;
      }
    }
    participants_.push_back(std::move(m));
  }

  void evict_expired(core::moment now_ms) {
    const std::size_t before = participants_.size();
    std::erase_if(participants_, [&](const call_membership &m) { return m.is_expired(now_ms); });
    if (participants_.size() < before)
      rotate_media_key(now_ms);
  }

  void rotate_media_key(core::moment now_ms = 0) {
    media_key_ = ratchet_media_key(media_key_, now_ms);
  }

  void leave() {
    phase_ = call_phase::ended;
    participants_.clear();
    sfu_ = {};
  }

  void toggle_mute() noexcept { muted_ = !muted_; }
  void toggle_video() noexcept { video_enabled_ = !video_enabled_; }
  void toggle_screen_share() noexcept { screen_sharing_ = !screen_sharing_; }

  [[nodiscard]] call_phase phase() const noexcept { return phase_; }
  [[nodiscard]] const core::room_id &room() const noexcept { return room_; }
  [[nodiscard]] const std::string &call_id() const noexcept { return call_id_; }
  [[nodiscard]] const media_encryption_key &media_key() const noexcept { return media_key_; }
  [[nodiscard]] const std::vector<call_membership> &participants() const noexcept {
    return participants_;
  }
  [[nodiscard]] const std::optional<rtc_focus> &active_focus() const noexcept {
    return active_focus_;
  }
  [[nodiscard]] bool muted() const noexcept { return muted_; }
  [[nodiscard]] bool video_enabled() const noexcept { return video_enabled_; }
  [[nodiscard]] bool screen_sharing() const noexcept { return screen_sharing_; }

 private:
  core::room_id room_;
  std::string self_user_;
  std::string device_id_;
  std::string call_id_;
  call_phase phase_ = call_phase::idle;
  std::optional<rtc_focus> active_focus_;
  sfu_credentials sfu_{};
  media_encryption_key media_key_{};
  std::vector<call_membership> participants_;
  bool muted_ = false;
  bool video_enabled_ = false;
  bool screen_sharing_ = false;
};

}  // namespace pchat::proto::matrix::rtc
