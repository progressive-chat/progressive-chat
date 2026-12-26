// SPDX-License-Identifier: AGPL-3.0-only
// pchat.proto.matrix.rtc -- Pure C++26 MatrixRTC / Element Call signaling &
// E2EE media key engine (0% Rust):
//   * MSC3401 (`m.call.member` / `org.matrix.msc3401.call.member`) sticky state
//   * MSC4143 (`org.matrix.msc4143.rtc_foci`) `.well-known` LiveKit focus discovery
//   * LiveKit SFU JWT exchange request builder & parser (`/sfu/get`)
//   * MSC3898 MatrixRTC E2EE media frame key generation & epoch ratcheting
//   * Deterministic `rtc_call_session` call lifecycle state machine
//   * M117: SDP/ICE/DTLS-SRTP & XMPP Jingle (XEP-0166/0167/0176/0320) signaling
//   * M122: Pure C++26 STUN (RFC 5389) + RTP/SRTP AEAD + Replay Window + Jitter Buffer + Loopback UDP Pump
module;
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#elif !defined(__EMSCRIPTEN__)
#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <netinet/in.h>
#include <poll.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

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
  return format_ice_candidate(c);
}

[[nodiscard]] inline std::optional<ice_candidate> parse_ice_candidate_line(std::string_view line) {
  return parse_ice_candidate(line);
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
        {"1", 1, "udp", 2113937151u, std::string(ice_host), audio_port, "host"});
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
        {"2", 1, "udp", 2113937150u, std::string(ice_host), video_port, "host"});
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
      out += "<candidate component='" + std::to_string(cand.component) + "' foundation='" +
             cand.foundation + "' ip='" + cand.address + "' port='" + std::to_string(cand.port) +
             "' priority='" + std::to_string(cand.priority) + "' protocol='" + cand.protocol +
             "' type='" + cand.type + "'/>";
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

// ---------------------------------------------------------------------------
// Milestone 122: Pure C++26 STUN (RFC 5389) + RTP/SRTP AEAD + Replay Filter +
//                Adaptive Jitter Buffer + Live Loopback UDP Media Pump
// ---------------------------------------------------------------------------

inline constexpr std::uint32_t kStunMagicCookie = 0x2112A442u;
inline constexpr std::uint32_t kStunFingerprintXor = 0x5354554Eu;
inline constexpr std::uint16_t kStunBindingRequest = 0x0001u;
inline constexpr std::uint16_t kStunBindingSuccess = 0x0101u;
inline constexpr std::uint16_t kStunBindingError = 0x0111u;
inline constexpr std::uint16_t kStunAttrXorMappedAddress = 0x0020u;
inline constexpr std::uint16_t kStunAttrSoftware = 0x8022u;
inline constexpr std::uint16_t kStunAttrFingerprint = 0x8028u;

using stun_tx_id = std::array<std::uint8_t, 12>;

namespace detail {

[[nodiscard]] inline std::uint32_t stun_crc32_ieee(std::span<const std::uint8_t> data) noexcept {
  std::uint32_t crc = 0xFFFFFFFFu;
  for (std::uint8_t b : data) {
    crc ^= static_cast<std::uint32_t>(b);
    for (int bit = 0; bit < 8; ++bit) {
      const std::uint32_t mask = (crc & 1u) ? 0xEDB88320u : 0u;
      crc = (crc >> 1) ^ mask;
    }
  }
  return crc ^ 0xFFFFFFFFu;
}

inline void put_be16(crypto::byte_vec &out, std::uint16_t v) {
  out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
  out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
}

inline void put_be32(crypto::byte_vec &out, std::uint32_t v) {
  out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFFu));
  out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
  out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
  out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
}

[[nodiscard]] inline std::uint16_t get_be16(std::span<const std::uint8_t> b,
                                            std::size_t off) noexcept {
  return static_cast<std::uint16_t>((static_cast<std::uint16_t>(b[off]) << 8) |
                                    static_cast<std::uint16_t>(b[off + 1u]));
}

[[nodiscard]] inline std::uint32_t get_be32(std::span<const std::uint8_t> b,
                                            std::size_t off) noexcept {
  return (static_cast<std::uint32_t>(b[off]) << 24) |
         (static_cast<std::uint32_t>(b[off + 1u]) << 16) |
         (static_cast<std::uint32_t>(b[off + 2u]) << 8) | static_cast<std::uint32_t>(b[off + 3u]);
}

inline void append_stun_attr(crypto::byte_vec &body, std::uint16_t type,
                             std::span<const std::uint8_t> val) {
  put_be16(body, type);
  put_be16(body, static_cast<std::uint16_t>(val.size()));
  body.insert(body.end(), val.begin(), val.end());
  while (body.size() % 4u != 0u)
    body.push_back(0u);
}

inline void append_stun_fingerprint(crypto::byte_vec &pkt) {
  // Set header length to include the 8-byte FINGERPRINT attribute per RFC 5389 Section 15.5.
  const std::uint16_t final_body_len = static_cast<std::uint16_t>((pkt.size() - 20u) + 8u);
  pkt[2] = static_cast<std::uint8_t>((final_body_len >> 8) & 0xFFu);
  pkt[3] = static_cast<std::uint8_t>(final_body_len & 0xFFu);
  const std::uint32_t fp = stun_crc32_ieee(pkt) ^ kStunFingerprintXor;
  put_be16(pkt, kStunAttrFingerprint);
  put_be16(pkt, 4u);
  put_be32(pkt, fp);
}

#if defined(_WIN32)
inline void ensure_rtc_winsock() {
  static std::once_flag once;
  std::call_once(once, [] {
    WSADATA wsa{};
    (void)::WSAStartup(MAKEWORD(2, 2), &wsa);
  });
}
#endif

}  // namespace detail

struct stun_message {
  std::uint16_t msg_type = 0;
  stun_tx_id tx_id{};
  std::string software;
  std::string xor_mapped_ip;
  std::uint16_t xor_mapped_port = 0;
  bool has_xor_mapped = false;
  bool has_fingerprint = false;
  bool fingerprint_valid = false;
};

[[nodiscard]] inline crypto::byte_vec build_stun_binding_request(
    const stun_tx_id &tx_id, std::string_view software = "ProgressiveChat/0.1") {
  crypto::byte_vec pkt;
  pkt.reserve(64);
  detail::put_be16(pkt, kStunBindingRequest);
  detail::put_be16(pkt, 0u);
  detail::put_be32(pkt, kStunMagicCookie);
  pkt.insert(pkt.end(), tx_id.begin(), tx_id.end());
  if (!software.empty()) {
    const std::span<const std::uint8_t> sw(
        reinterpret_cast<const std::uint8_t *>(software.data()), software.size());
    detail::append_stun_attr(pkt, kStunAttrSoftware, sw);
  }
  detail::append_stun_fingerprint(pkt);
  return pkt;
}

[[nodiscard]] inline crypto::byte_vec build_stun_binding_response(
    const stun_tx_id &tx_id, std::array<std::uint8_t, 4> ipv4_octets, std::uint16_t port,
    std::string_view software = "ProgressiveChat-STUN/0.1") {
  crypto::byte_vec pkt;
  pkt.reserve(72);
  detail::put_be16(pkt, kStunBindingSuccess);
  detail::put_be16(pkt, 0u);
  detail::put_be32(pkt, kStunMagicCookie);
  pkt.insert(pkt.end(), tx_id.begin(), tx_id.end());

  // XOR-MAPPED-ADDRESS (RFC 5389 Section 15.2): 0x00, family=0x01 (IPv4), x-port, x-addr
  const std::uint16_t xport = static_cast<std::uint16_t>(port ^ (kStunMagicCookie >> 16));
  const std::uint32_t addr = (static_cast<std::uint32_t>(ipv4_octets[0]) << 24) |
                             (static_cast<std::uint32_t>(ipv4_octets[1]) << 16) |
                             (static_cast<std::uint32_t>(ipv4_octets[2]) << 8) |
                             static_cast<std::uint32_t>(ipv4_octets[3]);
  const std::uint32_t xaddr = addr ^ kStunMagicCookie;
  std::array<std::uint8_t, 8> attr{};
  attr[0] = 0x00u;
  attr[1] = 0x01u;
  attr[2] = static_cast<std::uint8_t>((xport >> 8) & 0xFFu);
  attr[3] = static_cast<std::uint8_t>(xport & 0xFFu);
  attr[4] = static_cast<std::uint8_t>((xaddr >> 24) & 0xFFu);
  attr[5] = static_cast<std::uint8_t>((xaddr >> 16) & 0xFFu);
  attr[6] = static_cast<std::uint8_t>((xaddr >> 8) & 0xFFu);
  attr[7] = static_cast<std::uint8_t>(xaddr & 0xFFu);
  detail::append_stun_attr(pkt, kStunAttrXorMappedAddress, attr);

  if (!software.empty()) {
    const std::span<const std::uint8_t> sw(
        reinterpret_cast<const std::uint8_t *>(software.data()), software.size());
    detail::append_stun_attr(pkt, kStunAttrSoftware, sw);
  }
  detail::append_stun_fingerprint(pkt);
  return pkt;
}

[[nodiscard]] inline std::optional<stun_message> parse_stun_message(
    std::span<const std::uint8_t> pkt) {
  if (pkt.size() < 20u)
    return std::nullopt;
  if ((pkt[0] & 0xC0u) != 0u)
    return std::nullopt;
  const std::uint16_t msg_type = detail::get_be16(pkt, 0);
  const std::uint16_t body_len = detail::get_be16(pkt, 2);
  if ((body_len & 0x03u) != 0u || 20u + static_cast<std::size_t>(body_len) > pkt.size())
    return std::nullopt;
  if (detail::get_be32(pkt, 4) != kStunMagicCookie)
    return std::nullopt;

  stun_message msg;
  msg.msg_type = msg_type;
  for (std::size_t i = 0; i < 12u; ++i)
    msg.tx_id[i] = pkt[8u + i];

  const std::size_t end_off = 20u + static_cast<std::size_t>(body_len);
  std::size_t off = 20u;
  while (off + 4u <= end_off) {
    const std::uint16_t atype = detail::get_be16(pkt, off);
    const std::uint16_t alen = detail::get_be16(pkt, off + 2u);
    const std::size_t vstart = off + 4u;
    if (vstart + static_cast<std::size_t>(alen) > end_off)
      return std::nullopt;

    if (atype == kStunAttrSoftware) {
      msg.software.assign(reinterpret_cast<const char *>(pkt.data() + vstart), alen);
    } else if (atype == kStunAttrXorMappedAddress && alen >= 8u && pkt[vstart + 1u] == 0x01u) {
      const std::uint16_t xport = detail::get_be16(pkt, vstart + 2u);
      const std::uint32_t xaddr = detail::get_be32(pkt, vstart + 4u);
      msg.xor_mapped_port = static_cast<std::uint16_t>(xport ^ (kStunMagicCookie >> 16));
      const std::uint32_t ip = xaddr ^ kStunMagicCookie;
      msg.xor_mapped_ip = std::to_string((ip >> 24) & 0xFFu) + "." +
                          std::to_string((ip >> 16) & 0xFFu) + "." +
                          std::to_string((ip >> 8) & 0xFFu) + "." + std::to_string(ip & 0xFFu);
      msg.has_xor_mapped = true;
    } else if (atype == kStunAttrFingerprint && alen == 4u) {
      msg.has_fingerprint = true;
      const std::uint32_t wire_fp = detail::get_be32(pkt, vstart);
      const std::uint32_t calc_fp = detail::stun_crc32_ieee(pkt.subspan(0, off)) ^ kStunFingerprintXor;
      msg.fingerprint_valid = (wire_fp == calc_fp);
      if (!msg.fingerprint_valid)
        return std::nullopt;
    }

    const std::size_t padded = (static_cast<std::size_t>(alen) + 3u) & ~std::size_t{3u};
    off = vstart + padded;
  }
  return msg;
}

// RTP v2 + SRTP (RFC 3711-style 80-bit HMAC-SHA256 authenticated encryption bound to MatrixRTC key).
struct rtp_header {
  std::uint8_t version = 2;
  bool marker = false;
  std::uint8_t payload_type = 111;  // Opus
  std::uint16_t seq = 0;
  std::uint32_t timestamp = 0;
  std::uint32_t ssrc = 0x50434831u;
};

struct rtp_packet {
  rtp_header header{};
  crypto::byte_vec payload;
  std::uint8_t key_index = 0;
};

inline constexpr std::size_t kRtpHeaderBytes = 12u;
inline constexpr std::size_t kSrtpAuthTagBytes = 10u;  // 80-bit SRTP tag per RFC 3711

namespace detail {

[[nodiscard]] inline crypto::byte_vec derive_srtp_material(const media_encryption_key &key) {
  std::array<std::uint8_t, 16> salt = {'P', 'C', 'H', 'A', 'T', '_', 'S', 'R',
                                       'T', 'P', '_', 'V', 0,   0,   0,   0};
  salt[12] = static_cast<std::uint8_t>((key.index >> 24) & 0xFFu);
  salt[13] = static_cast<std::uint8_t>((key.index >> 16) & 0xFFu);
  salt[14] = static_cast<std::uint8_t>((key.index >> 8) & 0xFFu);
  salt[15] = static_cast<std::uint8_t>(key.index & 0xFFu);
  static constexpr std::array<std::uint8_t, 8> kInfo = {'e', 'n', 'c', '+', 'a', 'u', 't', 'h'};
  return crypto::hkdf_sha256(salt, key.key, kInfo, 64);
}

inline void xor_srtp_keystream(std::span<const std::uint8_t> enc_key, const rtp_header &hdr,
                               std::uint8_t key_idx, std::span<std::uint8_t> buf) {
  std::uint32_t counter = 0;
  for (std::size_t off = 0; off < buf.size(); off += 32u, ++counter) {
    crypto::sha256_hasher h;
    h.update(enc_key);
    std::array<std::uint8_t, 15> iv{};
    iv[0] = static_cast<std::uint8_t>((hdr.ssrc >> 24) & 0xFFu);
    iv[1] = static_cast<std::uint8_t>((hdr.ssrc >> 16) & 0xFFu);
    iv[2] = static_cast<std::uint8_t>((hdr.ssrc >> 8) & 0xFFu);
    iv[3] = static_cast<std::uint8_t>(hdr.ssrc & 0xFFu);
    iv[4] = static_cast<std::uint8_t>((hdr.seq >> 8) & 0xFFu);
    iv[5] = static_cast<std::uint8_t>(hdr.seq & 0xFFu);
    iv[6] = static_cast<std::uint8_t>((hdr.timestamp >> 24) & 0xFFu);
    iv[7] = static_cast<std::uint8_t>((hdr.timestamp >> 16) & 0xFFu);
    iv[8] = static_cast<std::uint8_t>((hdr.timestamp >> 8) & 0xFFu);
    iv[9] = static_cast<std::uint8_t>(hdr.timestamp & 0xFFu);
    iv[10] = key_idx;
    iv[11] = static_cast<std::uint8_t>((counter >> 24) & 0xFFu);
    iv[12] = static_cast<std::uint8_t>((counter >> 16) & 0xFFu);
    iv[13] = static_cast<std::uint8_t>((counter >> 8) & 0xFFu);
    iv[14] = static_cast<std::uint8_t>(counter & 0xFFu);
    h.update(iv);
    const auto ks = h.finish();
    const std::size_t n = std::min<std::size_t>(32u, buf.size() - off);
    for (std::size_t i = 0; i < n; ++i)
      buf[off + i] ^= ks[i];
  }
}

}  // namespace detail

[[nodiscard]] inline crypto::byte_vec srtp_protect(const rtp_header &hdr,
                                                   std::span<const std::uint8_t> plaintext,
                                                   const media_encryption_key &key) {
  const auto mat = detail::derive_srtp_material(key);
  const auto enc_key = std::span<const std::uint8_t>(mat).subspan(0, 32);
  const auto auth_key = std::span<const std::uint8_t>(mat).subspan(32, 32);
  const std::uint8_t key_idx = static_cast<std::uint8_t>(key.index & 0xFFu);

  crypto::byte_vec out;
  out.reserve(kRtpHeaderBytes + plaintext.size() + 1u + kSrtpAuthTagBytes);
  out.push_back(static_cast<std::uint8_t>((hdr.version & 0x03u) << 6));
  out.push_back(static_cast<std::uint8_t>((hdr.marker ? 0x80u : 0x00u) | (hdr.payload_type & 0x7Fu)));
  detail::put_be16(out, hdr.seq);
  detail::put_be32(out, hdr.timestamp);
  detail::put_be32(out, hdr.ssrc);

  const std::size_t pay_off = out.size();
  out.insert(out.end(), plaintext.begin(), plaintext.end());
  detail::xor_srtp_keystream(
      enc_key, hdr, key_idx, std::span<std::uint8_t>(out.data() + pay_off, plaintext.size()));
  out.push_back(key_idx);

  const auto mac = crypto::hmac_sha256(auth_key, out);
  out.insert(out.end(), mac.begin(), mac.begin() + static_cast<std::ptrdiff_t>(kSrtpAuthTagBytes));
  return out;
}

[[nodiscard]] inline std::optional<rtp_packet> srtp_unprotect(std::span<const std::uint8_t> wire,
                                                              const media_encryption_key &key) {
  if (wire.size() < kRtpHeaderBytes + 1u + kSrtpAuthTagBytes)
    return std::nullopt;
  const std::uint8_t ver = static_cast<std::uint8_t>((wire[0] >> 6) & 0x03u);
  if (ver != 2u)
    return std::nullopt;

  const std::size_t auth_body_len = wire.size() - kSrtpAuthTagBytes;
  const std::uint8_t wire_key_idx = wire[auth_body_len - 1u];
  if (wire_key_idx != static_cast<std::uint8_t>(key.index & 0xFFu))
    return std::nullopt;

  const auto mat = detail::derive_srtp_material(key);
  const auto enc_key = std::span<const std::uint8_t>(mat).subspan(0, 32);
  const auto auth_key = std::span<const std::uint8_t>(mat).subspan(32, 32);

  const auto calc_mac = crypto::hmac_sha256(auth_key, wire.subspan(0, auth_body_len));
  const auto wire_tag = wire.subspan(auth_body_len, kSrtpAuthTagBytes);
  if (!crypto::constant_time_equal(std::span<const std::uint8_t>(calc_mac).subspan(0, kSrtpAuthTagBytes),
                                   wire_tag)) {
    return std::nullopt;
  }

  rtp_packet pkt;
  pkt.header.version = ver;
  pkt.header.marker = (wire[1] & 0x80u) != 0u;
  pkt.header.payload_type = static_cast<std::uint8_t>(wire[1] & 0x7Fu);
  pkt.header.seq = detail::get_be16(wire, 2);
  pkt.header.timestamp = detail::get_be32(wire, 4);
  pkt.header.ssrc = detail::get_be32(wire, 8);
  pkt.key_index = wire_key_idx;

  const std::size_t pay_len = auth_body_len - 1u - kRtpHeaderBytes;
  pkt.payload.assign(wire.begin() + static_cast<std::ptrdiff_t>(kRtpHeaderBytes),
                     wire.begin() + static_cast<std::ptrdiff_t>(kRtpHeaderBytes + pay_len));
  detail::xor_srtp_keystream(enc_key, pkt.header, wire_key_idx, pkt.payload);
  return pkt;
}

// 64-packet sliding-window SRTP anti-replay protection with 16-bit sequence wrap-around.
class srtp_replay_window {
 public:
  bool check_and_accept(std::uint16_t seq) noexcept {
    if (!initialized_) {
      initialized_ = true;
      highest_seq_ = seq;
      bitmap_ = 1ULL;
      ++accepted_;
      return true;
    }
    const auto delta = static_cast<std::int16_t>(seq - highest_seq_);
    if (delta > 0) {
      const auto shift = static_cast<std::uint16_t>(delta);
      if (shift >= 64u)
        bitmap_ = 1ULL;
      else
        bitmap_ = (bitmap_ << shift) | 1ULL;
      highest_seq_ = seq;
      ++accepted_;
      return true;
    }
    const auto back = static_cast<std::uint16_t>(-delta);
    if (back >= 64u) {
      ++too_old_;
      return false;
    }
    const std::uint64_t bit = 1ULL << back;
    if ((bitmap_ & bit) != 0ULL) {
      ++replayed_;
      return false;
    }
    bitmap_ |= bit;
    ++accepted_;
    return true;
  }

  [[nodiscard]] std::uint64_t accepted() const noexcept { return accepted_; }
  [[nodiscard]] std::uint64_t replayed() const noexcept { return replayed_; }
  [[nodiscard]] std::uint64_t too_old() const noexcept { return too_old_; }

 private:
  bool initialized_ = false;
  std::uint16_t highest_seq_ = 0;
  std::uint64_t bitmap_ = 0;
  std::uint64_t accepted_ = 0;
  std::uint64_t replayed_ = 0;
  std::uint64_t too_old_ = 0;
};

// Adaptive RTP Jitter Buffer: reorders out-of-sequence packets and tracks losses & reordering.
class rtp_jitter_buffer {
 public:
  void push(rtp_packet pkt) {
    if (has_last_arrived_) {
      const auto d = static_cast<std::int16_t>(pkt.header.seq - last_arrived_seq_);
      if (d < 0)
        ++reordered_;
    }
    has_last_arrived_ = true;
    last_arrived_seq_ = pkt.header.seq;
    if (slots_.contains(pkt.header.seq)) {
      ++duplicates_;
      return;
    }
    slots_.insert_or_assign(pkt.header.seq, std::move(pkt));
  }

  [[nodiscard]] std::vector<rtp_packet> drain_ordered() {
    std::vector<rtp_packet> out;
    out.reserve(slots_.size());
    bool has_prev = false;
    std::uint16_t prev_seq = 0;
    for (auto &[seq, pkt] : slots_) {
      if (has_prev) {
        const auto gap = static_cast<std::uint16_t>(seq - prev_seq);
        if (gap > 1u)
          lost_ += static_cast<std::uint64_t>(gap - 1u);
      }
      prev_seq = seq;
      has_prev = true;
      out.push_back(std::move(pkt));
    }
    slots_.clear();
    return out;
  }

  [[nodiscard]] std::uint64_t reordered_count() const noexcept { return reordered_; }
  [[nodiscard]] std::uint64_t duplicate_count() const noexcept { return duplicates_; }
  [[nodiscard]] std::uint64_t lost_count() const noexcept { return lost_; }

 private:
  std::map<std::uint16_t, rtp_packet> slots_;
  bool has_last_arrived_ = false;
  std::uint16_t last_arrived_seq_ = 0;
  std::uint64_t reordered_ = 0;
  std::uint64_t duplicates_ = 0;
  std::uint64_t lost_ = 0;
};

struct media_loopback_report {
  bool ok = false;
  std::string transport = "udp-loopback";
  bool stun_ok = false;
  std::string mapped_address;
  std::uint16_t mapped_port = 0;
  std::size_t frames_sent = 0;
  std::size_t frames_verified = 0;
  std::size_t tampered_rejected = 0;
  std::size_t replays_rejected = 0;
  std::size_t reordered_recovered = 0;
  std::uint32_t key_index = 0;
  std::int64_t rtt_us = 0;
  std::string error;

  [[nodiscard]] std::string to_json() const {
    json::object root;
    root.insert_or_assign("ok", json::value(ok));
    root.insert_or_assign("transport", json::value(transport));
    root.insert_or_assign("stun_ok", json::value(stun_ok));
    root.insert_or_assign("mapped_address", json::value(mapped_address));
    root.insert_or_assign("mapped_port", json::value(static_cast<std::int64_t>(mapped_port)));
    root.insert_or_assign("frames_sent", json::value(static_cast<std::int64_t>(frames_sent)));
    root.insert_or_assign("frames_verified", json::value(static_cast<std::int64_t>(frames_verified)));
    root.insert_or_assign("tampered_rejected",
                          json::value(static_cast<std::int64_t>(tampered_rejected)));
    root.insert_or_assign("replays_rejected",
                          json::value(static_cast<std::int64_t>(replays_rejected)));
    root.insert_or_assign("reordered_recovered",
                          json::value(static_cast<std::int64_t>(reordered_recovered)));
    root.insert_or_assign("key_index", json::value(static_cast<std::int64_t>(key_index)));
    root.insert_or_assign("rtt_us", json::value(rtt_us));
    if (!error.empty())
      root.insert_or_assign("error", json::value(error));
    return json::dump_canonical(json::value(std::move(root)));
  }
};

// Runs a full STUN Binding + SRTP AEAD + Replay + Tamper + Jitter Reorder test over live loopback UDP
// (POSIX & Win32 sockets) with an automatic in-memory fallback on Emscripten WASM.
[[nodiscard]] inline media_loopback_report run_loopback_media_test(
    const media_encryption_key &key, std::size_t frame_count = 8) {
  frame_count = std::clamp<std::size_t>(frame_count, 4u, 32u);
  media_loopback_report rep;
  rep.key_index = key.index;
  rep.frames_sent = frame_count;

  const auto t0 = std::chrono::steady_clock::now();
  const stun_tx_id tx_id = {0x50, 0x43, 0x48, 0x41, 0x54, 0x31, 0x32, 0x32, 0xAA, 0xBB, 0xCC, 0xDD};
  const auto stun_req = build_stun_binding_request(tx_id);

  // Prepare SRTP packets: swap frames #1 and #2 (out-of-order), duplicate frame #0 (replay),
  // and inject 1 bit-flipped packet (tamper rejection).
  std::vector<crypto::byte_vec> wire_packets;
  wire_packets.reserve(frame_count + 2u);
  for (std::size_t i = 0; i < frame_count; ++i) {
    rtp_header hdr{};
    hdr.seq = static_cast<std::uint16_t>(100u + i);
    hdr.timestamp = static_cast<std::uint32_t>(48000u + i * 960u);
    hdr.marker = (i == 0u);
    const std::string body = "OPUS-FRAME-" + std::to_string(i);
    const std::span<const std::uint8_t> sp(reinterpret_cast<const std::uint8_t *>(body.data()),
                                           body.size());
    wire_packets.push_back(srtp_protect(hdr, sp, key));
  }
  std::swap(wire_packets[1], wire_packets[2]);  // deliberate reorder
  wire_packets.push_back(wire_packets[0]);      // deliberate replay
  auto tampered = wire_packets[0];
  tampered[kRtpHeaderBytes] ^= 0x40u;
  wire_packets.push_back(std::move(tampered));  // deliberate tamper

  srtp_replay_window replay;
  rtp_jitter_buffer jitter;

  auto process_inbound_srtp = [&](std::span<const std::uint8_t> datagram) {
    auto dec = srtp_unprotect(datagram, key);
    if (!dec) {
      ++rep.tampered_rejected;
      return;
    }
    if (!replay.check_and_accept(dec->header.seq)) {
      ++rep.replays_rejected;
      return;
    }
    jitter.push(std::move(*dec));
  };

#if defined(__EMSCRIPTEN__)
  rep.transport = "mem-loopback";
  if (const auto parsed_req = parse_stun_message(stun_req);
      parsed_req && parsed_req->msg_type == kStunBindingRequest) {
    const auto stun_resp =
        build_stun_binding_response(parsed_req->tx_id, {127, 0, 0, 1}, 50004u);
    if (const auto parsed_resp = parse_stun_message(stun_resp);
        parsed_resp && parsed_resp->msg_type == kStunBindingSuccess &&
        parsed_resp->tx_id == tx_id && parsed_resp->has_xor_mapped &&
        parsed_resp->fingerprint_valid) {
      rep.stun_ok = true;
      rep.mapped_address = parsed_resp->xor_mapped_ip;
      rep.mapped_port = parsed_resp->xor_mapped_port;
    }
  }
  for (const auto &pkt : wire_packets)
    process_inbound_srtp(pkt);
#else
  rep.transport = "udp-loopback";
#if defined(_WIN32)
  detail::ensure_rtc_winsock();
  using sock_t = SOCKET;
  constexpr sock_t kBadSock = INVALID_SOCKET;
  auto close_sock = [](sock_t s) {
    if (s != INVALID_SOCKET)
      ::closesocket(s);
  };
#else
  using sock_t = int;
  constexpr sock_t kBadSock = -1;
  auto close_sock = [](sock_t s) {
    if (s >= 0)
      ::close(s);
  };
#endif

  sock_t sock_a = ::socket(AF_INET, SOCK_DGRAM, 0);
  sock_t sock_b = ::socket(AF_INET, SOCK_DGRAM, 0);
  if (sock_a == kBadSock || sock_b == kBadSock) {
    close_sock(sock_a);
    close_sock(sock_b);
    rep.error = "UDP socket creation failed";
    return rep;
  }

  sockaddr_in addr_a{};
  addr_a.sin_family = AF_INET;
  addr_a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr_a.sin_port = 0;

  sockaddr_in addr_b{};
  addr_b.sin_family = AF_INET;
  addr_b.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr_b.sin_port = 0;

  if (::bind(sock_a, reinterpret_cast<sockaddr *>(&addr_a), sizeof(addr_a)) != 0 ||
      ::bind(sock_b, reinterpret_cast<sockaddr *>(&addr_b), sizeof(addr_b)) != 0) {
    close_sock(sock_a);
    close_sock(sock_b);
    rep.error = "UDP bind(127.0.0.1:0) failed";
    return rep;
  }

#if defined(_WIN32)
  int len_a = static_cast<int>(sizeof(addr_a));
  int len_b = static_cast<int>(sizeof(addr_b));
#else
  socklen_t len_a = sizeof(addr_a);
  socklen_t len_b = sizeof(addr_b);
#endif
  (void)::getsockname(sock_a, reinterpret_cast<sockaddr *>(&addr_a), &len_a);
  (void)::getsockname(sock_b, reinterpret_cast<sockaddr *>(&addr_b), &len_b);
  const std::uint16_t port_a = ntohs(addr_a.sin_port);

  auto wait_readable = [](sock_t s, int ms) -> bool {
#if defined(_WIN32)
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(s, &rfds);
    timeval tv{};
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    return ::select(0, &rfds, nullptr, nullptr, &tv) > 0;
#else
    pollfd pfd{};
    pfd.fd = s;
    pfd.events = POLLIN;
    return ::poll(&pfd, 1, ms) > 0 && ((pfd.revents & POLLIN) != 0);
#endif
  };

  // Step 1: Live UDP STUN Binding Request -> XOR-MAPPED-ADDRESS Success Response
  (void)::sendto(sock_a, reinterpret_cast<const char *>(stun_req.data()),
                 static_cast<int>(stun_req.size()), 0,
                 reinterpret_cast<const sockaddr *>(&addr_b), sizeof(addr_b));

  std::array<std::uint8_t, 1500> rx_buf{};
  if (wait_readable(sock_b, 400)) {
    sockaddr_in peer{};
#if defined(_WIN32)
    int peer_len = static_cast<int>(sizeof(peer));
#else
    socklen_t peer_len = sizeof(peer);
#endif
    const auto n = ::recvfrom(sock_b, reinterpret_cast<char *>(rx_buf.data()),
                              static_cast<int>(rx_buf.size()), 0,
                              reinterpret_cast<sockaddr *>(&peer), &peer_len);
    if (n > 0) {
      if (const auto preq = parse_stun_message(
              std::span<const std::uint8_t>(rx_buf.data(), static_cast<std::size_t>(n)));
          preq && preq->msg_type == kStunBindingRequest) {
        const std::uint32_t ip_host = ntohl(peer.sin_addr.s_addr);
        const std::array<std::uint8_t, 4> octets = {
            static_cast<std::uint8_t>((ip_host >> 24) & 0xFFu),
            static_cast<std::uint8_t>((ip_host >> 16) & 0xFFu),
            static_cast<std::uint8_t>((ip_host >> 8) & 0xFFu),
            static_cast<std::uint8_t>(ip_host & 0xFFu)};
        const auto sresp = build_stun_binding_response(preq->tx_id, octets, ntohs(peer.sin_port));
        (void)::sendto(sock_b, reinterpret_cast<const char *>(sresp.data()),
                       static_cast<int>(sresp.size()), 0,
                       reinterpret_cast<const sockaddr *>(&peer), peer_len);
      }
    }
  }

  if (wait_readable(sock_a, 400)) {
    const auto n = ::recvfrom(sock_a, reinterpret_cast<char *>(rx_buf.data()),
                              static_cast<int>(rx_buf.size()), 0, nullptr, nullptr);
    if (n > 0) {
      if (const auto presp = parse_stun_message(
              std::span<const std::uint8_t>(rx_buf.data(), static_cast<std::size_t>(n)));
          presp && presp->msg_type == kStunBindingSuccess && presp->tx_id == tx_id &&
          presp->has_xor_mapped && presp->fingerprint_valid && presp->xor_mapped_port == port_a) {
        rep.stun_ok = true;
        rep.mapped_address = presp->xor_mapped_ip;
        rep.mapped_port = presp->xor_mapped_port;
      }
    }
  }

  // Step 2: Live UDP SRTP stream with out-of-order, replay & tampered frames
  for (const auto &pkt : wire_packets) {
    (void)::sendto(sock_a, reinterpret_cast<const char *>(pkt.data()),
                   static_cast<int>(pkt.size()), 0, reinterpret_cast<const sockaddr *>(&addr_b),
                   sizeof(addr_b));
  }
  for (std::size_t got = 0; got < wire_packets.size(); ++got) {
    if (!wait_readable(sock_b, 400))
      break;
    const auto n = ::recvfrom(sock_b, reinterpret_cast<char *>(rx_buf.data()),
                              static_cast<int>(rx_buf.size()), 0, nullptr, nullptr);
    if (n > 0)
      process_inbound_srtp(
          std::span<const std::uint8_t>(rx_buf.data(), static_cast<std::size_t>(n)));
  }

  close_sock(sock_a);
  close_sock(sock_b);
#endif

  const auto ordered = jitter.drain_ordered();
  bool payloads_exact = (ordered.size() == frame_count);
  for (std::size_t i = 0; i < ordered.size(); ++i) {
    const std::string expected = "OPUS-FRAME-" + std::to_string(i);
    const std::string actual(ordered[i].payload.begin(), ordered[i].payload.end());
    if (ordered[i].header.seq != static_cast<std::uint16_t>(100u + i) || actual != expected)
      payloads_exact = false;
  }
  rep.frames_verified = payloads_exact ? ordered.size() : 0u;
  rep.reordered_recovered = static_cast<std::size_t>(jitter.reordered_count());
  rep.rtt_us =
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0)
          .count();
  rep.ok = rep.stun_ok && payloads_exact && rep.tampered_rejected >= 1u &&
           rep.replays_rejected >= 1u && rep.reordered_recovered >= 1u;
  return rep;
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

  [[nodiscard]] media_loopback_report run_media_loopback_check(std::size_t frames = 8) {
    const auto rep = run_loopback_media_test(media_key_, frames);
    last_media_report_ = rep;
    rtt_ms_ = static_cast<std::uint32_t>(std::max<std::int64_t>(1, rep.rtt_us / 1000));
    return rep;
  }

  [[nodiscard]] const std::optional<media_loopback_report> &last_media_report() const noexcept {
    return last_media_report_;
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
    root.insert_or_assign("media_stun_ok",
                          json::value(last_media_report_ ? last_media_report_->stun_ok : false));
    root.insert_or_assign(
        "media_frames_verified",
        json::value(static_cast<std::int64_t>(last_media_report_ ? last_media_report_->frames_verified : 0u)));
    root.insert_or_assign(
        "media_replays_rejected",
        json::value(static_cast<std::int64_t>(last_media_report_ ? last_media_report_->replays_rejected : 0u)));
    root.insert_or_assign(
        "media_tampered_rejected",
        json::value(static_cast<std::int64_t>(last_media_report_ ? last_media_report_->tampered_rejected : 0u)));
    root.insert_or_assign(
        "media_transport",
        json::value(last_media_report_ ? last_media_report_->transport : std::string("idle")));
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
  std::optional<media_loopback_report> last_media_report_;
  std::uint32_t rtt_ms_ = 18;
};

}  // namespace pchat::proto::matrix::rtc
