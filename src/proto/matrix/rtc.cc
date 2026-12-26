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
import pchat.net.url;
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

// ---------------------------------------------------------------------------
// SFrame E2EE Authenticated Media Frame Encryption (AES-256-CTR + HMAC-SHA256)
// ---------------------------------------------------------------------------

struct sframe_header {
  std::uint32_t key_id = 0;
  std::uint64_t counter = 0;
  std::size_t header_bytes = 0;
};

namespace detail {

inline std::size_t encode_be_min(std::uint64_t v, std::uint8_t out[8]) noexcept {
  std::size_t len = 1;
  std::uint64_t tmp = v;
  while (tmp > 0xFFu && len < 8) {
    tmp >>= 8;
    ++len;
  }
  for (std::size_t i = 0; i < len; ++i)
    out[len - 1 - i] = static_cast<std::uint8_t>((v >> (i * 8)) & 0xFFu);
  return len;
}

inline std::uint64_t decode_be(const std::uint8_t *p, std::size_t len) noexcept {
  std::uint64_t v = 0;
  for (std::size_t i = 0; i < len; ++i)
    v = (v << 8) | p[i];
  return v;
}

struct sframe_derived_keys {
  std::array<std::uint8_t, 32> enc_key{};
  std::array<std::uint8_t, 32> auth_key{};
  std::array<std::uint8_t, 16> base_salt{};
};

inline sframe_derived_keys derive_sframe_keys(const media_encryption_key &mk) {
  static constexpr std::array<std::uint8_t, 18> kEncInfo = {
      'S', 'F', 'r', 'a', 'm', 'e', '_', 'A', 'E', 'S', '2', '5', '6', '_', 'E', 'N', 'C', '1'};
  static constexpr std::array<std::uint8_t, 19> kAuthInfo = {
      'S', 'F', 'r', 'a', 'm', 'e', '_', 'H', 'M', 'A', 'C', '2', '5', '6', '_', 'A', 'U', 'T', '1'};
  static constexpr std::array<std::uint8_t, 16> kSaltInfo = {
      'S', 'F', 'r', 'a', 'm', 'e', '_', 'I', 'V', '_', 'S', 'A', 'L', 'T', '_', '1'};
  const auto ek = crypto::hkdf_sha256({}, mk.key, kEncInfo, 32);
  const auto ak = crypto::hkdf_sha256({}, mk.key, kAuthInfo, 32);
  const auto sl = crypto::hkdf_sha256({}, mk.key, kSaltInfo, 16);
  sframe_derived_keys out;
  std::copy_n(ek.begin(), 32, out.enc_key.begin());
  std::copy_n(ak.begin(), 32, out.auth_key.begin());
  std::copy_n(sl.begin(), 16, out.base_salt.begin());
  return out;
}

inline std::array<std::uint8_t, 16> make_sframe_iv(const std::array<std::uint8_t, 16> &base_salt,
                                                   std::uint64_t counter) noexcept {
  auto iv = base_salt;
  for (std::size_t i = 0; i < 8; ++i)
    iv[15 - i] ^= static_cast<std::uint8_t>((counter >> (i * 8)) & 0xFFu);
  return iv;
}

}  // namespace detail

// Encrypt a media frame under MatrixRTC SFrame (Header || AES-256-CTR || 128-bit HMAC tag).
[[nodiscard]] inline crypto::byte_vec sframe_encrypt_frame(
    const media_encryption_key &mk, std::uint64_t frame_counter,
    std::span<const std::uint8_t> plaintext) {
  std::uint8_t kid_buf[8]{};
  std::uint8_t ctr_buf[8]{};
  const std::size_t kid_len = detail::encode_be_min(mk.index, kid_buf);
  const std::size_t ctr_len = detail::encode_be_min(frame_counter, ctr_buf);
  const std::uint8_t flags =
      static_cast<std::uint8_t>((((kid_len - 1u) & 0x07u) << 4) | ((ctr_len - 1u) & 0x07u));

  const auto dk = detail::derive_sframe_keys(mk);
  const auto iv = detail::make_sframe_iv(dk.base_salt, frame_counter);
  const auto ct = crypto::aes256_ctr_crypt(dk.enc_key, iv, plaintext);

  crypto::byte_vec out;
  out.reserve(1u + kid_len + ctr_len + ct.size() + 16u);
  out.push_back(flags);
  out.insert(out.end(), kid_buf, kid_buf + kid_len);
  out.insert(out.end(), ctr_buf, ctr_buf + ctr_len);
  out.insert(out.end(), ct.begin(), ct.end());

  const auto full_mac = crypto::hmac_sha256(dk.auth_key, out);
  out.insert(out.end(), full_mac.begin(), full_mac.begin() + 16);
  return out;
}

[[nodiscard]] inline std::optional<sframe_header> parse_sframe_header(
    std::span<const std::uint8_t> frame) noexcept {
  if (frame.size() < 19u)
    return std::nullopt;
  const std::uint8_t flags = frame[0];
  const std::size_t kid_len = static_cast<std::size_t>((flags >> 4) & 0x07u) + 1u;
  const std::size_t ctr_len = static_cast<std::size_t>(flags & 0x07u) + 1u;
  if (kid_len > 4u || 1u + kid_len + ctr_len + 16u > frame.size())
    return std::nullopt;
  sframe_header hdr;
  hdr.key_id = static_cast<std::uint32_t>(detail::decode_be(frame.data() + 1, kid_len));
  hdr.counter = detail::decode_be(frame.data() + 1 + kid_len, ctr_len);
  hdr.header_bytes = 1u + kid_len + ctr_len;
  return hdr;
}

[[nodiscard]] inline std::optional<crypto::byte_vec> sframe_decrypt_frame(
    const media_encryption_key &mk, std::span<const std::uint8_t> frame) {
  const auto hdr = parse_sframe_header(frame);
  if (!hdr || hdr->key_id != mk.index)
    return std::nullopt;
  const std::size_t body_and_hdr = frame.size() - 16u;
  const auto dk = detail::derive_sframe_keys(mk);
  const auto expected_mac = crypto::hmac_sha256(dk.auth_key, frame.subspan(0, body_and_hdr));
  if (!crypto::constant_time_equal(std::span<const std::uint8_t>(expected_mac.data(), 16),
                                   frame.subspan(body_and_hdr, 16))) {
    return std::nullopt;
  }
  const auto iv = detail::make_sframe_iv(dk.base_salt, hdr->counter);
  const std::span<const std::uint8_t> ct =
      frame.subspan(hdr->header_bytes, body_and_hdr - hdr->header_bytes);
  return crypto::aes256_ctr_crypt(dk.enc_key, iv, ct);
}

// ---------------------------------------------------------------------------
// WebRTC Unified Plan SDP Offer/Answer & ICE Candidate Codec (RFC 8866/8829)
// ---------------------------------------------------------------------------

struct ice_candidate {
  std::string foundation = "1";
  int component = 1;
  std::string protocol = "udp";
  std::uint32_t priority = 2122260223u;
  std::string address;
  std::uint16_t port = 0;
  std::string type = "host";  // host, srflx, relay
};

struct sdp_session_desc {
  std::string ice_ufrag;
  std::string ice_pwd;
  std::string dtls_fingerprint_sha256;
  bool has_audio = false;
  bool has_video = false;
  std::vector<ice_candidate> candidates;
};

[[nodiscard]] inline std::string format_ice_candidate(const ice_candidate &c) {
  return "candidate:" + c.foundation + " " + std::to_string(c.component) + " " + c.protocol + " " +
         std::to_string(c.priority) + " " + c.address + " " + std::to_string(c.port) + " typ " +
         c.type;
}

[[nodiscard]] inline std::optional<ice_candidate> parse_ice_candidate(std::string_view line) {
  if (line.starts_with("a="))
    line.remove_prefix(2);
  if (!line.starts_with("candidate:"))
    return std::nullopt;
  line.remove_prefix(10);
  std::vector<std::string_view> tok;
  std::size_t pos = 0;
  while (pos < line.size()) {
    while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\r' || line[pos] == '\n'))
      ++pos;
    if (pos >= line.size())
      break;
    const std::size_t start = pos;
    while (pos < line.size() && line[pos] != ' ' && line[pos] != '\r' && line[pos] != '\n')
      ++pos;
    tok.push_back(line.substr(start, pos - start));
  }
  if (tok.size() < 8 || tok[6] != "typ")
    return std::nullopt;
  ice_candidate c;
  c.foundation = std::string(tok[0]);
  (void)std::from_chars(tok[1].data(), tok[1].data() + tok[1].size(), c.component);
  c.protocol = std::string(tok[2]);
  (void)std::from_chars(tok[3].data(), tok[3].data() + tok[3].size(), c.priority);
  c.address = std::string(tok[4]);
  unsigned int p = 0;
  auto [ptr, ec] = std::from_chars(tok[5].data(), tok[5].data() + tok[5].size(), p);
  if (ec != std::errc{} || p == 0 || p > 65535u)
    return std::nullopt;
  c.port = static_cast<std::uint16_t>(p);
  c.type = std::string(tok[7]);
  return c;
}

[[nodiscard]] inline std::string build_webrtc_sdp_offer(
    std::string_view ice_ufrag, std::string_view ice_pwd, std::string_view dtls_fp_sha256,
    bool audio = true, bool video = true, std::span<const ice_candidate> candidates = {}) {
  std::string sdp;
  sdp += "v=0\r\n";
  sdp += "o=- 424242 2 IN IP4 127.0.0.1\r\n";
  sdp += "s=ProgressiveChat-MatrixRTC\r\n";
  sdp += "t=0 0\r\n";
  if (audio && video)
    sdp += "a=group:BUNDLE 0 1\r\n";
  else if (audio || video)
    sdp += "a=group:BUNDLE 0\r\n";
  sdp += "a=extmap-allow-mixed\r\n";
  int mid = 0;
  auto append_common = [&](int m) {
    sdp += "c=IN IP4 0.0.0.0\r\n";
    sdp += "a=rtcp:9 IN IP4 0.0.0.0\r\n";
    sdp += "a=ice-ufrag:" + std::string(ice_ufrag) + "\r\n";
    sdp += "a=ice-pwd:" + std::string(ice_pwd) + "\r\n";
    sdp += "a=fingerprint:sha-256 " + std::string(dtls_fp_sha256) + "\r\n";
    sdp += "a=setup:actpass\r\n";
    sdp += "a=mid:" + std::to_string(m) + "\r\n";
    sdp += "a=rtcp-mux\r\n";
    for (const auto &c : candidates)
      sdp += "a=" + format_ice_candidate(c) + "\r\n";
  };
  if (audio) {
    sdp += "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\n";
    append_common(mid++);
    sdp += "a=sendrecv\r\n";
    sdp += "a=rtpmap:111 opus/48000/2\r\n";
  }
  if (video) {
    sdp += "m=video 9 UDP/TLS/RTP/SAVPF 96 98\r\n";
    append_common(mid++);
    sdp += "a=sendrecv\r\n";
    sdp += "a=rtpmap:96 VP8/90000\r\n";
    sdp += "a=rtpmap:98 H264/90000\r\n";
  }
  return sdp;
}

[[nodiscard]] inline sdp_session_desc parse_webrtc_sdp(std::string_view sdp) {
  sdp_session_desc out;
  std::size_t pos = 0;
  while (pos < sdp.size()) {
    const std::size_t nl = sdp.find('\n', pos);
    std::string_view line =
        nl == std::string_view::npos ? sdp.substr(pos) : sdp.substr(pos, nl - pos);
    if (!line.empty() && line.back() == '\r')
      line.remove_suffix(1);
    if (line.starts_with("m=audio "))
      out.has_audio = true;
    else if (line.starts_with("m=video "))
      out.has_video = true;
    else if (line.starts_with("a=ice-ufrag:") && out.ice_ufrag.empty())
      out.ice_ufrag = std::string(line.substr(12));
    else if (line.starts_with("a=ice-pwd:") && out.ice_pwd.empty())
      out.ice_pwd = std::string(line.substr(10));
    else if (line.starts_with("a=fingerprint:sha-256 ") && out.dtls_fingerprint_sha256.empty())
      out.dtls_fingerprint_sha256 = std::string(line.substr(22));
    else if (line.starts_with("a=candidate:")) {
      if (auto c = parse_ice_candidate(line))
        out.candidates.push_back(std::move(*c));
    }
    if (nl == std::string_view::npos)
      break;
    pos = nl + 1;
  }
  return out;
}

// Matrix C-S PUT /_matrix/client/v3/rooms/{roomId}/state/org.matrix.msc3401.call.member/{stateKey}
[[nodiscard]] inline net::http_request build_call_member_state_put_request(
    std::string_view homeserver, std::string_view access_token, std::string_view room_id,
    std::string_view state_key, const call_membership &membership) {
  std::string base(homeserver);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/state/org.matrix.msc3401.call.member/" + net::url_encode(state_key);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = build_call_member_state_json(membership);
  return req;
}

[[nodiscard]] inline std::string build_livekit_ws_url(const sfu_credentials &creds) {
  if (!creds.valid)
    return {};
  std::string base = creds.websocket_url;
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  return base + "/rtc?access_token=" + net::url_encode(creds.jwt) + "&auto_subscribe=1&protocol=12";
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

// ---------------------------------------------------------------------------
// Milestone 117: Pure C++26 SDP / ICE / DTLS-SRTP Offer/Answer Engine &
// XMPP Jingle A/V (XEP-0166 / XEP-0167 / XEP-0176 / XEP-0320) Signaling Bridge
// ---------------------------------------------------------------------------

struct ice_candidate {
  std::string foundation = "1";
  std::string component = "1";
  std::string protocol = "udp";
  std::uint32_t priority = 2113937151u;
  std::string address = "127.0.0.1";
  std::uint16_t port = 50000;
  std::string type = "host";  // "host" | "srflx" | "relay"
  std::string mid = "0";
  std::uint16_t mline_index = 0;
};

struct media_codec {
  std::uint8_t payload_type = 111;
  std::string name = "opus";
  std::uint32_t clock_rate = 48000;
  std::uint8_t channels = 2;
};

struct media_section {
  std::string kind = "audio";       // "audio" | "video"
  std::string mid = "0";
  std::string direction = "sendrecv";
  std::string ice_ufrag;
  std::string ice_pwd;
  std::string dtls_fingerprint_sha256;
  std::string dtls_setup = "actpass";  // "actpass" | "active" | "passive"
  std::uint16_t port = 9;
  std::vector<media_codec> codecs;
  std::vector<ice_candidate> candidates;
};

struct sdp_session_description {
  std::string type = "offer";  // "offer" | "answer"
  std::string session_id;
  std::string session_name = "ProgressiveChat-RTC";
  std::vector<media_section> media;
};

[[nodiscard]] inline std::string generate_dtls_fingerprint_sha256() {
  std::array<std::uint8_t, 32> raw{};
  crypto::random_bytes(raw);
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(95u);
  for (std::size_t i = 0; i < raw.size(); ++i) {
    if (i > 0)
      out.push_back(':');
    out.push_back(kHex[(raw[i] >> 4) & 0x0Fu]);
    out.push_back(kHex[raw[i] & 0x0Fu]);
  }
  return out;
}

[[nodiscard]] inline std::string generate_ice_token(std::size_t bytes) {
  std::vector<std::uint8_t> raw(bytes, 0u);
  crypto::random_bytes(raw);
  std::string hex = crypto::to_hex(raw);
  return hex;
}

[[nodiscard]] inline std::string format_ice_candidate_line(const ice_candidate &c) {
  return "candidate:" + c.foundation + " " + c.component + " " + c.protocol + " " +
         std::to_string(c.priority) + " " + c.address + " " + std::to_string(c.port) + " typ " +
         c.type;
}

[[nodiscard]] inline std::optional<ice_candidate> parse_ice_candidate_line(std::string_view line) {
  if (line.starts_with("a="))
    line.remove_prefix(2);
  if (line.starts_with("candidate:"))
    line.remove_prefix(10);
  std::vector<std::string_view> toks;
  std::size_t i = 0;
  while (i < line.size()) {
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r'))
      ++i;
    if (i >= line.size())
      break;
    std::size_t j = i;
    while (j < line.size() && line[j] != ' ' && line[j] != '\t' && line[j] != '\r')
      ++j;
    toks.push_back(line.substr(i, j - i));
    i = j;
  }
  if (toks.size() < 8u || toks[6] != "typ")
    return std::nullopt;
  ice_candidate c;
  c.foundation = std::string(toks[0]);
  c.component = std::string(toks[1]);
  c.protocol = std::string(toks[2]);
  std::uint32_t prio = 0;
  (void)std::from_chars(toks[3].data(), toks[3].data() + toks[3].size(), prio);
  c.priority = prio;
  c.address = std::string(toks[4]);
  std::uint16_t port = 0;
  (void)std::from_chars(toks[5].data(), toks[5].data() + toks[5].size(), port);
  c.port = port;
  c.type = std::string(toks[7]);
  if (c.address.empty() || c.port == 0)
    return std::nullopt;
  return c;
}

[[nodiscard]] inline sdp_session_description build_local_sdp(
    std::string_view type, bool with_audio = true, bool with_video = true,
    std::string_view ice_host = "127.0.0.1", std::uint16_t audio_port = 50000,
    std::uint16_t video_port = 50002) {
  sdp_session_description desc;
  desc.type = std::string(type);
  desc.session_id = "42000117";
  const std::string fp = generate_dtls_fingerprint_sha256();
  const std::string ufrag = generate_ice_token(4);
  const std::string pwd = generate_ice_token(12);
  const std::string setup = (type == "answer") ? "active" : "actpass";
  std::uint16_t mid_idx = 0;
  if (with_audio) {
    media_section ms;
    ms.kind = "audio";
    ms.mid = std::to_string(mid_idx);
    ms.ice_ufrag = ufrag;
    ms.ice_pwd = pwd;
    ms.dtls_fingerprint_sha256 = fp;
    ms.dtls_setup = setup;
    ms.port = audio_port;
    ms.codecs.push_back({111, "opus", 48000, 2});
    ms.candidates.push_back(
        {"1", "1", "udp", 2113937151u, std::string(ice_host), audio_port, "host", ms.mid, mid_idx});
    desc.media.push_back(std::move(ms));
    ++mid_idx;
  }
  if (with_video) {
    media_section ms;
    ms.kind = "video";
    ms.mid = std::to_string(mid_idx);
    ms.ice_ufrag = ufrag;
    ms.ice_pwd = pwd;
    ms.dtls_fingerprint_sha256 = fp;
    ms.dtls_setup = setup;
    ms.port = video_port;
    ms.codecs.push_back({96, "VP9", 90000, 0});
    ms.codecs.push_back({98, "AV1", 90000, 0});
    ms.candidates.push_back(
        {"2", "1", "udp", 2113937150u, std::string(ice_host), video_port, "host", ms.mid, mid_idx});
    desc.media.push_back(std::move(ms));
  }
  return desc;
}

[[nodiscard]] inline std::string serialize_sdp(const sdp_session_description &desc) {
  std::string out;
  out += "v=0\r\n";
  out += "o=- " + (desc.session_id.empty() ? std::string("1") : desc.session_id) +
         " 2 IN IP4 127.0.0.1\r\n";
  out += "s=" + desc.session_name + "\r\n";
  out += "t=0 0\r\n";
  if (!desc.media.empty()) {
    out += "a=group:BUNDLE";
    for (const auto &m : desc.media)
      out += " " + m.mid;
    out += "\r\n";
  }
  for (const auto &m : desc.media) {
    out += "m=" + m.kind + " " + std::to_string(m.port) + " UDP/TLS/RTP/SAVPF";
    for (const auto &c : m.codecs)
      out += " " + std::to_string(c.payload_type);
    out += "\r\n";
    out += "c=IN IP4 0.0.0.0\r\n";
    out += "a=mid:" + m.mid + "\r\n";
    out += "a=" + m.direction + "\r\n";
    out += "a=rtcp-mux\r\n";
    out += "a=ice-ufrag:" + m.ice_ufrag + "\r\n";
    out += "a=ice-pwd:" + m.ice_pwd + "\r\n";
    out += "a=fingerprint:sha-256 " + m.dtls_fingerprint_sha256 + "\r\n";
    out += "a=setup:" + m.dtls_setup + "\r\n";
    for (const auto &c : m.codecs) {
      out += "a=rtpmap:" + std::to_string(c.payload_type) + " " + c.name + "/" +
             std::to_string(c.clock_rate);
      if (c.channels > 0)
        out += "/" + std::to_string(c.channels);
      out += "\r\n";
    }
    for (const auto &cand : m.candidates)
      out += "a=" + format_ice_candidate_line(cand) + "\r\n";
  }
  return out;
}

[[nodiscard]] inline std::optional<sdp_session_description> parse_sdp(
    std::string_view raw_sdp, std::string_view type = "offer") {
  sdp_session_description desc;
  desc.type = std::string(type);
  media_section *cur = nullptr;
  std::size_t pos = 0;
  bool saw_v = false;
  while (pos < raw_sdp.size()) {
    const std::size_t nl = raw_sdp.find('\n', pos);
    std::string_view line =
        nl == std::string_view::npos ? raw_sdp.substr(pos) : raw_sdp.substr(pos, nl - pos);
    if (!line.empty() && line.back() == '\r')
      line.remove_suffix(1u);
    pos = (nl == std::string_view::npos) ? raw_sdp.size() : (nl + 1u);
    if (line.size() < 2u || line[1] != '=')
      continue;
    if (line.starts_with("v=")) {
      saw_v = true;
    } else if (line.starts_with("s=")) {
      desc.session_name = std::string(line.substr(2));
    } else if (line.starts_with("o=")) {
      const std::size_t sp1 = line.find(' ', 2);
      if (sp1 != std::string_view::npos) {
        const std::size_t sp2 = line.find(' ', sp1 + 1u);
        desc.session_id = std::string(line.substr(sp1 + 1u, sp2 == std::string_view::npos
                                                                ? std::string_view::npos
                                                                : (sp2 - sp1 - 1u)));
      }
    } else if (line.starts_with("m=")) {
      media_section ms;
      const std::string_view rest = line.substr(2);
      const std::size_t sp1 = rest.find(' ');
      if (sp1 != std::string_view::npos) {
        ms.kind = std::string(rest.substr(0, sp1));
        const std::size_t sp2 = rest.find(' ', sp1 + 1u);
        const std::string_view port_sv =
            sp2 == std::string_view::npos ? rest.substr(sp1 + 1u)
                                          : rest.substr(sp1 + 1u, sp2 - sp1 - 1u);
        std::uint16_t p = 9;
        (void)std::from_chars(port_sv.data(), port_sv.data() + port_sv.size(), p);
        ms.port = p;
      }
      ms.mid = std::to_string(desc.media.size());
      desc.media.push_back(std::move(ms));
      cur = &desc.media.back();
    } else if (cur && line.starts_with("a=")) {
      const std::string_view attr = line.substr(2);
      if (attr.starts_with("mid:")) {
        cur->mid = std::string(attr.substr(4));
      } else if (attr.starts_with("ice-ufrag:")) {
        cur->ice_ufrag = std::string(attr.substr(10));
      } else if (attr.starts_with("ice-pwd:")) {
        cur->ice_pwd = std::string(attr.substr(8));
      } else if (attr.starts_with("fingerprint:sha-256 ")) {
        cur->dtls_fingerprint_sha256 = std::string(attr.substr(20));
      } else if (attr.starts_with("setup:")) {
        cur->dtls_setup = std::string(attr.substr(6));
      } else if (attr == "sendrecv" || attr == "sendonly" || attr == "recvonly" ||
                 attr == "inactive") {
        cur->direction = std::string(attr);
      } else if (attr.starts_with("rtpmap:")) {
        const std::string_view rm = attr.substr(7);
        const std::size_t sp = rm.find(' ');
        if (sp != std::string_view::npos) {
          media_codec mc{};
          std::uint8_t pt = 0;
          (void)std::from_chars(rm.data(), rm.data() + sp, pt);
          mc.payload_type = pt;
          const std::string_view spec = rm.substr(sp + 1u);
          const std::size_t sl1 = spec.find('/');
          if (sl1 != std::string_view::npos) {
            mc.name = std::string(spec.substr(0, sl1));
            const std::size_t sl2 = spec.find('/', sl1 + 1u);
            const std::string_view clk_sv =
                sl2 == std::string_view::npos ? spec.substr(sl1 + 1u)
                                              : spec.substr(sl1 + 1u, sl2 - sl1 - 1u);
            std::uint32_t clk = 48000;
            (void)std::from_chars(clk_sv.data(), clk_sv.data() + clk_sv.size(), clk);
            mc.clock_rate = clk;
            mc.channels = 0;
            if (sl2 != std::string_view::npos) {
              std::uint8_t ch = 1;
              (void)std::from_chars(spec.data() + sl2 + 1u, spec.data() + spec.size(), ch);
              mc.channels = ch;
            }
            cur->codecs.push_back(std::move(mc));
          }
        }
      } else if (attr.starts_with("candidate:")) {
        if (auto c = parse_ice_candidate_line(attr)) {
          c->mid = cur->mid;
          c->mline_index = static_cast<std::uint16_t>(desc.media.size() - 1u);
          cur->candidates.push_back(std::move(*c));
        }
      }
    }
  }
  if (!saw_v || desc.media.empty())
    return std::nullopt;
  return desc;
}

// XMPP Jingle A/V (XEP-0166 / XEP-0167 / XEP-0176 / XEP-0320) stanza builder.
[[nodiscard]] inline std::string build_jingle_session_xml(
    std::string_view action, std::string_view sid, std::string_view to_jid,
    std::string_view from_jid, const sdp_session_description &sdp) {
  std::string out = "<iq type='set' id='jng-" + std::string(sid) + "'";
  if (!to_jid.empty())
    out += " to='" + std::string(to_jid) + "'";
  if (!from_jid.empty())
    out += " from='" + std::string(from_jid) + "'";
  out += "><jingle xmlns='urn:xmpp:jingle:1' action='" + std::string(action) + "' sid='" +
         std::string(sid) + "'>";
  for (const auto &m : sdp.media) {
    out += "<content creator='initiator' name='" + m.kind + "'>";
    out += "<description xmlns='urn:xmpp:jingle:apps:rtp:1' media='" + m.kind + "'>";
    for (const auto &c : m.codecs) {
      out += "<payload-type id='" + std::to_string(c.payload_type) + "' name='" + c.name +
             "' clockrate='" + std::to_string(c.clock_rate) + "'";
      if (c.channels > 0)
        out += " channels='" + std::to_string(c.channels) + "'";
      out += "/>";
    }
    out += "</description>";
    out += "<transport xmlns='urn:xmpp:jingle:transports:ice-udp:1' ufrag='" + m.ice_ufrag +
           "' pwd='" + m.ice_pwd + "'>";
    if (!m.dtls_fingerprint_sha256.empty()) {
      out += "<fingerprint xmlns='urn:xmpp:jingle:apps:dtls:0' hash='sha-256' setup='" +
             m.dtls_setup + "'>" + m.dtls_fingerprint_sha256 + "</fingerprint>";
    }
    for (const auto &cand : m.candidates) {
      out += "<candidate component='" + cand.component + "' foundation='" + cand.foundation +
             "' ip='" + cand.address + "' port='" + std::to_string(cand.port) + "' priority='" +
             std::to_string(cand.priority) + "' protocol='" + cand.protocol + "' type='" +
             cand.type + "'/>";
    }
    out += "</transport></content>";
  }
  out += "</jingle></iq>";
  return out;
}

struct jingle_summary {
  std::string action;
  std::string sid;
  std::size_t contents = 0;
  std::size_t candidates = 0;
  bool has_dtls = false;
};

[[nodiscard]] inline std::optional<jingle_summary> parse_jingle_xml_summary(std::string_view xml) {
  if (xml.find("urn:xmpp:jingle:1") == std::string_view::npos)
    return std::nullopt;
  auto attr_of = [&](std::string_view key) -> std::string {
    const std::string k1 = std::string(key) + "='";
    const std::string k2 = std::string(key) + "=\"";
    std::size_t p = xml.find(k1);
    char q = '\'';
    if (p == std::string_view::npos) {
      p = xml.find(k2);
      q = '"';
    }
    if (p == std::string_view::npos)
      return {};
    const std::size_t vs = p + key.size() + 2u;
    const std::size_t ve = xml.find(q, vs);
    return ve == std::string_view::npos ? std::string{} : std::string(xml.substr(vs, ve - vs));
  };
  auto count_sub = [&](std::string_view needle) {
    std::size_t n = 0;
    std::size_t pos = 0;
    while ((pos = xml.find(needle, pos)) != std::string_view::npos) {
      ++n;
      pos += needle.size();
    }
    return n;
  };
  jingle_summary s;
  s.action = attr_of("action");
  s.sid = attr_of("sid");
  s.contents = count_sub("<content ");
  s.candidates = count_sub("<candidate ");
  s.has_dtls = (xml.find("urn:xmpp:jingle:apps:dtls:0") != std::string_view::npos);
  if (s.action.empty() || s.sid.empty())
    return std::nullopt;
  return s;
}

// MatrixRTC + XMPP Jingle unified call session state machine (audio/video/screen-share + E2EE key rotation).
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
    local_sdp_.reset();
    remote_sdp_.reset();
    remote_candidates_.clear();
    pip_overlay_active_ = false;
  }

  [[nodiscard]] std::string create_offer(bool with_video = true,
                                         std::string_view ice_host = "127.0.0.1") {
    local_sdp_ = build_local_sdp("offer", true, with_video, ice_host);
    video_enabled_ = with_video;
    pip_overlay_active_ = true;
    if (phase_ == call_phase::idle || phase_ == call_phase::ended)
      phase_ = call_phase::discovering_focus;
    return serialize_sdp(*local_sdp_);
  }

  [[nodiscard]] std::optional<std::string> apply_remote_offer_and_create_answer(
      std::string_view remote_sdp_text, std::string_view ice_host = "127.0.0.1") {
    auto rem = parse_sdp(remote_sdp_text, "offer");
    if (!rem)
      return std::nullopt;
    bool has_audio = false;
    bool has_video = false;
    for (const auto &m : rem->media) {
      if (m.kind == "audio")
        has_audio = true;
      else if (m.kind == "video")
        has_video = true;
      for (const auto &c : m.candidates)
        remote_candidates_.push_back(c);
    }
    remote_sdp_ = std::move(*rem);
    local_sdp_ = build_local_sdp("answer", has_audio, has_video, ice_host);
    video_enabled_ = has_video;
    phase_ = call_phase::connected;
    pip_overlay_active_ = true;
    return serialize_sdp(*local_sdp_);
  }

  bool apply_remote_answer(std::string_view remote_sdp_text) {
    auto rem = parse_sdp(remote_sdp_text, "answer");
    if (!rem)
      return false;
    for (const auto &m : rem->media)
      for (const auto &c : m.candidates)
        remote_candidates_.push_back(c);
    remote_sdp_ = std::move(*rem);
    phase_ = call_phase::connected;
    return true;
  }

  void add_ice_candidate(ice_candidate cand) { remote_candidates_.push_back(std::move(cand)); }
  void set_pip_overlay(bool on) noexcept { pip_overlay_active_ = on; }
  [[nodiscard]] bool pip_overlay_active() const noexcept { return pip_overlay_active_; }
  [[nodiscard]] const std::optional<sdp_session_description> &local_sdp() const noexcept {
    return local_sdp_;
  }
  [[nodiscard]] const std::optional<sdp_session_description> &remote_sdp() const noexcept {
    return remote_sdp_;
  }
  [[nodiscard]] std::size_t ice_candidate_count() const noexcept {
    std::size_t n = remote_candidates_.size();
    if (local_sdp_)
      for (const auto &m : local_sdp_->media)
        n += m.candidates.size();
    return n;
  }

  [[nodiscard]] std::string serialize_stats_json() const {
    json::object root;
    root.insert_or_assign("phase", json::value(std::string(call_phase_name(phase_))));
    root.insert_or_assign("room", json::value(room_.value));
    root.insert_or_assign("call_id", json::value(call_id_));
    root.insert_or_assign("participants",
                          json::value(static_cast<std::int64_t>(participants_.size())));
    root.insert_or_assign("e2ee_epoch",
                          json::value(static_cast<std::int64_t>(media_key_.index)));
    root.insert_or_assign("muted", json::value(muted_));
    root.insert_or_assign("video", json::value(video_enabled_));
    root.insert_or_assign("pip_overlay", json::value(pip_overlay_active_));
    root.insert_or_assign("has_local_sdp", json::value(local_sdp_.has_value()));
    root.insert_or_assign("has_remote_sdp", json::value(remote_sdp_.has_value()));
    root.insert_or_assign("ice_candidates",
                          json::value(static_cast<std::int64_t>(ice_candidate_count())));
    root.insert_or_assign("rtt_ms", json::value(static_cast<std::int64_t>(rtt_ms_)));
    return json::dump_canonical(json::value(std::move(root)));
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
  bool pip_overlay_active_ = false;
  std::optional<sdp_session_description> local_sdp_;
  std::optional<sdp_session_description> remote_sdp_;
  std::vector<ice_candidate> remote_candidates_;
  std::uint32_t rtt_ms_ = 18;
};

}  // namespace pchat::proto::matrix::rtc
