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

// ---------------------------------------------------------------------------
// Milestone 151: Pure C++26 Real-Time Audio DSP, PCM Ring Buffer, Resampler,
//                Energy+ZCR VAD, Soft-Knee Noise Gate & MSC3246 Waveform Codec
// Milestone 152: Cross-Platform Audio I/O Device Engine, Live Voice Recorder
//                & Direct SRTP Audio Media Plane Bridge
// ---------------------------------------------------------------------------

enum class audio_backend_kind : std::uint8_t {
  loopback_sim = 0,
  sdl3_audio = 1,
  coreaudio_avf = 2,
  aaudio_oboe = 3,
  wasapi = 4,
  webaudio_worklet = 5,
};

[[nodiscard]] constexpr std::string_view audio_backend_name(audio_backend_kind k) noexcept {
  switch (k) {
    case audio_backend_kind::loopback_sim:
      return "loopback-sim";
    case audio_backend_kind::sdl3_audio:
      return "sdl3-audio";
    case audio_backend_kind::coreaudio_avf:
      return "coreaudio-avfoundation";
    case audio_backend_kind::aaudio_oboe:
      return "android-aaudio";
    case audio_backend_kind::wasapi:
      return "win32-wasapi";
    case audio_backend_kind::webaudio_worklet:
      return "webaudio-worklet";
  }
  return "loopback-sim";
}

[[nodiscard]] constexpr audio_backend_kind default_platform_audio_backend() noexcept {
#if defined(__APPLE__)
  return audio_backend_kind::coreaudio_avf;
#elif defined(__ANDROID__)
  return audio_backend_kind::aaudio_oboe;
#elif defined(_WIN32)
  return audio_backend_kind::wasapi;
#elif defined(__EMSCRIPTEN__)
  return audio_backend_kind::webaudio_worklet;
#else
  return audio_backend_kind::sdl3_audio;
#endif
}

// Single-producer/single-consumer style circular PCM16 sample ring buffer.
class pcm_ring_buffer {
 public:
  explicit pcm_ring_buffer(std::size_t capacity_samples = 96000)
      : buf_(std::max<std::size_t>(1, capacity_samples), 0) {}

  std::size_t write(std::span<const std::int16_t> in) noexcept {
    const std::size_t cap = buf_.size();
    const std::size_t avail = free_space();
    const std::size_t to_write = std::min(in.size(), avail);
    if (to_write < in.size())
      overflows_ += (in.size() - to_write);
    for (std::size_t i = 0; i < to_write; ++i) {
      buf_[write_pos_] = in[i];
      write_pos_ = (write_pos_ + 1u) % cap;
    }
    count_ += to_write;
    return to_write;
  }

  std::size_t read(std::span<std::int16_t> out) noexcept {
    const std::size_t cap = buf_.size();
    const std::size_t to_read = std::min(out.size(), count_);
    if (to_read < out.size())
      underflows_ += (out.size() - to_read);
    for (std::size_t i = 0; i < to_read; ++i) {
      out[i] = buf_[read_pos_];
      read_pos_ = (read_pos_ + 1u) % cap;
    }
    count_ -= to_read;
    return to_read;
  }

  void clear() noexcept {
    read_pos_ = 0;
    write_pos_ = 0;
    count_ = 0;
  }

  [[nodiscard]] std::size_t capacity() const noexcept { return buf_.size(); }
  [[nodiscard]] std::size_t available() const noexcept { return count_; }
  [[nodiscard]] std::size_t free_space() const noexcept { return buf_.size() - count_; }
  [[nodiscard]] std::uint64_t overflow_count() const noexcept { return overflows_; }
  [[nodiscard]] std::uint64_t underflow_count() const noexcept { return underflows_; }

 private:
  std::vector<std::int16_t> buf_;
  std::size_t read_pos_ = 0;
  std::size_t write_pos_ = 0;
  std::size_t count_ = 0;
  std::uint64_t overflows_ = 0;
  std::uint64_t underflows_ = 0;
};

// Pure C++26 linear PCM16 mono sample-rate converter (e.g., 48kHz <-> 16kHz / 44.1kHz -> 48kHz).
[[nodiscard]] inline std::vector<std::int16_t> resample_pcm16(
    std::span<const std::int16_t> input, std::uint32_t src_rate_hz, std::uint32_t dst_rate_hz) {
  if (input.empty() || src_rate_hz == 0 || dst_rate_hz == 0)
    return {};
  if (src_rate_hz == dst_rate_hz)
    return std::vector<std::int16_t>(input.begin(), input.end());

  const std::size_t out_len = std::max<std::size_t>(
      1u, static_cast<std::size_t>((static_cast<std::uint64_t>(input.size()) * dst_rate_hz) /
                                   src_rate_hz));
  std::vector<std::int16_t> out(out_len);
  const double ratio = static_cast<double>(src_rate_hz) / static_cast<double>(dst_rate_hz);
  for (std::size_t i = 0; i < out_len; ++i) {
    const double src_pos = static_cast<double>(i) * ratio;
    const std::size_t idx0 = std::min<std::size_t>(static_cast<std::size_t>(src_pos), input.size() - 1u);
    const std::size_t idx1 = std::min<std::size_t>(idx0 + 1u, input.size() - 1u);
    const double frac = src_pos - static_cast<double>(idx0);
    const double val = static_cast<double>(input[idx0]) * (1.0 - frac) +
                       static_cast<double>(input[idx1]) * frac;
    out[i] = static_cast<std::int16_t>(std::clamp(std::lround(val), -32768l, 32767l));
  }
  return out;
}

[[nodiscard]] inline float compute_rms_dbfs(std::span<const std::int16_t> frame) noexcept {
  if (frame.empty())
    return -96.0f;
  double sum_sq = 0.0;
  for (const std::int16_t s : frame) {
    const double norm = static_cast<double>(s) / 32768.0;
    sum_sq += norm * norm;
  }
  const double rms = std::sqrt(sum_sq / static_cast<double>(frame.size()));
  if (rms <= 1e-5)
    return -96.0f;
  return static_cast<float>(20.0 * std::log10(rms));
}

[[nodiscard]] inline float compute_zcr(std::span<const std::int16_t> frame) noexcept {
  if (frame.size() < 2u)
    return 0.0f;
  std::size_t crossings = 0;
  for (std::size_t i = 1; i < frame.size(); ++i) {
    if ((frame[i - 1] >= 0 && frame[i] < 0) || (frame[i - 1] < 0 && frame[i] >= 0))
      ++crossings;
  }
  return static_cast<float>(crossings) / static_cast<float>(frame.size() - 1u);
}

struct vad_config {
  float speech_threshold_dbfs = -38.0f;
  float min_zcr = 0.004f;
  float max_zcr = 0.45f;
  std::uint32_t hangover_frames = 4;
};

struct vad_frame_result {
  bool speech = false;
  float rms_dbfs = -96.0f;
  float zcr = 0.0f;
  float noise_floor_dbfs = -65.0f;
  std::uint16_t peak_norm_1024 = 0;
};

class voice_activity_detector {
 public:
  explicit voice_activity_detector(vad_config cfg = {}) noexcept : cfg_(cfg) {}

  [[nodiscard]] vad_frame_result process_frame(std::span<const std::int16_t> frame) noexcept {
    vad_frame_result r;
    r.rms_dbfs = compute_rms_dbfs(frame);
    r.zcr = compute_zcr(frame);
    std::int32_t max_abs = 0;
    for (const std::int16_t s : frame)
      max_abs = std::max<std::int32_t>(max_abs, std::abs(static_cast<std::int32_t>(s)));
    r.peak_norm_1024 = static_cast<std::uint16_t>(std::min<std::int32_t>(
        1024, (max_abs * 1024) / 32767));

    const float dynamic_thresh = std::max(cfg_.speech_threshold_dbfs, noise_floor_dbfs_ + 8.0f);
    const bool raw_speech =
        (r.rms_dbfs >= dynamic_thresh) && (r.zcr >= cfg_.min_zcr) && (r.zcr <= cfg_.max_zcr);
    if (raw_speech) {
      hangover_left_ = cfg_.hangover_frames;
      r.speech = true;
    } else {
      if (hangover_left_ > 0) {
        --hangover_left_;
        r.speech = true;
      } else {
        r.speech = false;
        // Slowly adapt background noise floor on silence frames.
        noise_floor_dbfs_ = 0.92f * noise_floor_dbfs_ + 0.08f * std::min(r.rms_dbfs, -40.0f);
      }
    }
    r.noise_floor_dbfs = noise_floor_dbfs_;
    ++frames_processed_;
    if (r.speech)
      ++speech_frames_;
    return r;
  }

  void set_threshold_dbfs(float db) noexcept { cfg_.speech_threshold_dbfs = db; }
  [[nodiscard]] const vad_config &config() const noexcept { return cfg_; }
  [[nodiscard]] std::uint64_t frames_processed() const noexcept { return frames_processed_; }
  [[nodiscard]] std::uint64_t speech_frames() const noexcept { return speech_frames_; }
  void reset() noexcept {
    noise_floor_dbfs_ = -65.0f;
    hangover_left_ = 0;
  }

 private:
  vad_config cfg_{};
  float noise_floor_dbfs_ = -65.0f;
  std::uint32_t hangover_left_ = 0;
  std::uint64_t frames_processed_ = 0;
  std::uint64_t speech_frames_ = 0;
};

// Soft-knee noise gate + peak limiter operating in-place on a PCM16 frame.
inline void apply_noise_gate_and_limiter(std::span<std::int16_t> frame, float gate_dbfs = -45.0f,
                                         float makeup_gain = 1.0f) noexcept {
  const float rms = compute_rms_dbfs(frame);
  float gain = makeup_gain;
  if (rms < gate_dbfs) {
    const float deficit = gate_dbfs - rms;
    gain *= std::clamp(1.0f - (deficit / 24.0f), 0.05f, 1.0f);
  }
  for (auto &s : frame) {
    const double scaled = static_cast<double>(s) * static_cast<double>(gain);
    s = static_cast<std::int16_t>(std::clamp(std::lround(scaled), -32767l, 32767l));
  }
}

// Extract MSC3246 normalized amplitude bars [0..1024] from PCM16 audio.
[[nodiscard]] inline std::vector<std::uint16_t> extract_msc3246_waveform(
    std::span<const std::int16_t> samples, std::size_t bars = 48) {
  if (bars == 0)
    return {};
  if (samples.empty())
    return std::vector<std::uint16_t>(bars, 0u);
  std::vector<std::uint16_t> out(bars, 0u);
  const std::size_t bucket = std::max<std::size_t>(1u, samples.size() / bars);
  for (std::size_t b = 0; b < bars; ++b) {
    const std::size_t start = b * bucket;
    if (start >= samples.size())
      break;
    const std::size_t end = std::min<std::size_t>(samples.size(), start + bucket);
    double sum_sq = 0.0;
    for (std::size_t i = start; i < end; ++i) {
      const double n = static_cast<double>(samples[i]) / 32768.0;
      sum_sq += n * n;
    }
    const double rms = std::sqrt(sum_sq / static_cast<double>(end - start));
    out[b] = static_cast<std::uint16_t>(
        std::clamp<long>(std::lround(rms * 1448.0), 0l, 1024l));
  }
  return out;
}

// Encode mono/stereo PCM16 samples into a standard 44-byte header RIFF/WAVE binary blob.
[[nodiscard]] inline std::vector<std::uint8_t> encode_wav_pcm16(
    std::span<const std::int16_t> samples, std::uint32_t sample_rate_hz = 48000,
    std::uint16_t channels = 1) {
  const std::uint32_t data_bytes = static_cast<std::uint32_t>(samples.size() * 2u);
  const std::uint32_t riff_size = 36u + data_bytes;
  const std::uint32_t byte_rate = sample_rate_hz * channels * 2u;
  const std::uint16_t block_align = static_cast<std::uint16_t>(channels * 2u);

  std::vector<std::uint8_t> wav;
  wav.reserve(44u + data_bytes);
  auto put4 = [&](const char *tag) {
    for (int i = 0; i < 4; ++i)
      wav.push_back(static_cast<std::uint8_t>(tag[i]));
  };
  auto put_le16 = [&](std::uint16_t v) {
    wav.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    wav.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
  };
  auto put_le32 = [&](std::uint32_t v) {
    wav.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    wav.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
    wav.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
    wav.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFFu));
  };

  put4("RIFF");
  put_le32(riff_size);
  put4("WAVE");
  put4("fmt ");
  put_le32(16u);
  put_le16(1u);  // PCM
  put_le16(channels);
  put_le32(sample_rate_hz);
  put_le32(byte_rate);
  put_le16(block_align);
  put_le16(16u);
  put4("data");
  put_le32(data_bytes);
  for (const std::int16_t s : samples)
    put_le16(static_cast<std::uint16_t>(s));
  return wav;
}

// Deterministic voiced sine-burst synthesizer for headless audio I/O & VAD verification.
[[nodiscard]] inline std::vector<std::int16_t> synthesize_test_voice_pcm16(
    std::uint32_t sample_rate_hz, std::uint32_t duration_ms, float freq_hz = 440.0f,
    float amplitude = 0.45f) {
  const std::size_t count =
      static_cast<std::size_t>((static_cast<std::uint64_t>(sample_rate_hz) * duration_ms) / 1000u);
  std::vector<std::int16_t> out(count, 0);
  constexpr double kTwoPi = 6.28318530717958647692;
  for (std::size_t i = 0; i < count; ++i) {
    const double t = static_cast<double>(i) / static_cast<double>(sample_rate_hz);
    const double wave = std::sin(kTwoPi * static_cast<double>(freq_hz) * t) * 0.7 +
                        std::sin(kTwoPi * static_cast<double>(freq_hz * 2.0f) * t) * 0.3;
    out[i] = static_cast<std::int16_t>(
        std::clamp(std::lround(wave * static_cast<double>(amplitude) * 32767.0), -32767l, 32767l));
  }
  return out;
}

struct audio_device_info {
  std::string id;
  std::string name;
  bool is_input = true;
  bool is_default = false;
  std::uint32_t sample_rate_hz = 48000;
  std::uint16_t channels = 1;
  audio_backend_kind backend = audio_backend_kind::sdl3_audio;
};

struct recorded_voice_note {
  std::vector<std::uint8_t> wav_bytes;
  std::vector<std::uint16_t> waveform;
  std::uint32_t duration_ms = 0;
  std::uint32_t sample_rate_hz = 48000;
  float speech_ratio = 0.0f;
  bool valid = false;
};

struct audio_srtp_bridge_report {
  std::size_t frames_captured = 0;
  std::size_t speech_frames = 0;
  std::size_t srtp_packets_sent = 0;
  std::size_t srtp_packets_decrypted = 0;
  std::size_t playback_samples_queued = 0;
  float avg_rms_dbfs = -96.0f;
  bool ok = false;
};

class audio_io_engine {
 public:
  audio_io_engine() : backend_(default_platform_audio_backend()) { populate_default_devices(); }

  void populate_default_devices() {
    devices_.clear();
    devices_.push_back(
        {"mic-default", "System Default Microphone", true, true, 48000, 1, backend_});
    devices_.push_back(
        {"spk-default", "System Default Speaker", false, true, 48000, 2, backend_});
    devices_.push_back(
        {"loopback-mic", "Progressive Chat Headless Loopback Mic", true, false, 48000, 1,
         audio_backend_kind::loopback_sim});
    devices_.push_back(
        {"loopback-spk", "Progressive Chat Headless Loopback Sink", false, false, 48000, 1,
         audio_backend_kind::loopback_sim});
    active_input_id_ = "mic-default";
    active_output_id_ = "spk-default";
  }

  bool start_recording(std::uint32_t sample_rate_hz = 48000) {
    sample_rate_hz_ = sample_rate_hz == 0 ? 48000u : sample_rate_hz;
    recorded_pcm_.clear();
    capture_ring_.clear();
    vad_.reset();
    rec_frames_ = 0;
    rec_speech_frames_ = 0;
    recording_ = true;
    return true;
  }

  // Feed captured PCM16 audio into ring buffer, noise gate, VAD, and voice note buffer.
  vad_frame_result push_capture_pcm(std::span<const std::int16_t> samples) {
    std::vector<std::int16_t> processed(samples.begin(), samples.end());
    apply_noise_gate_and_limiter(processed, -48.0f, 1.0f);
    (void)capture_ring_.write(processed);
    const auto vr = vad_.process_frame(processed);
    if (recording_) {
      recorded_pcm_.insert(recorded_pcm_.end(), processed.begin(), processed.end());
      ++rec_frames_;
      if (vr.speech)
        ++rec_speech_frames_;
    }
    return vr;
  }

  [[nodiscard]] recorded_voice_note stop_recording() {
    recording_ = false;
    recorded_voice_note note;
    if (recorded_pcm_.empty())
      return note;
    note.sample_rate_hz = sample_rate_hz_;
    note.duration_ms = static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(recorded_pcm_.size()) * 1000u) / sample_rate_hz_);
    note.waveform = extract_msc3246_waveform(recorded_pcm_, 48);
    note.wav_bytes = encode_wav_pcm16(recorded_pcm_, sample_rate_hz_, 1);
    note.speech_ratio =
        rec_frames_ > 0 ? (static_cast<float>(rec_speech_frames_) / static_cast<float>(rec_frames_))
                        : 0.0f;
    note.valid = !note.wav_bytes.empty();
    last_voice_note_ = note;
    return note;
  }

  // Direct bridge: capture 20ms PCM16 frames -> VAD -> SRTP AEAD protect -> jitter buffer ->
  // SRTP unprotect + replay check -> playback ring buffer.
  [[nodiscard]] audio_srtp_bridge_report pump_audio_over_srtp_loopback(
      const media_encryption_key &key, std::span<const std::int16_t> pcm_source,
      std::uint32_t sample_rate_hz = 16000) {
    audio_srtp_bridge_report rep;
    const std::size_t frame_samples = std::max<std::size_t>(160u, sample_rate_hz / 50u);  // 20ms
    playback_ring_.clear();
    srtp_replay_window replay;
    rtp_jitter_buffer jitter;
    std::uint16_t seq = 1;
    std::uint32_t ts = 0;
    double rms_sum = 0.0;

    for (std::size_t off = 0; off + frame_samples <= pcm_source.size(); off += frame_samples) {
      const auto chunk = pcm_source.subspan(off, frame_samples);
      const auto vr = vad_.process_frame(chunk);
      ++rep.frames_captured;
      rms_sum += static_cast<double>(vr.rms_dbfs);
      if (vr.speech)
        ++rep.speech_frames;

      std::vector<std::uint8_t> raw_bytes(chunk.size() * 2u);
      for (std::size_t i = 0; i < chunk.size(); ++i) {
        const auto u = static_cast<std::uint16_t>(chunk[i]);
        raw_bytes[i * 2u] = static_cast<std::uint8_t>(u & 0xFFu);
        raw_bytes[i * 2u + 1u] = static_cast<std::uint8_t>((u >> 8) & 0xFFu);
      }

      rtp_header hdr{};
      hdr.payload_type = 111u;
      hdr.seq = seq++;
      hdr.timestamp = ts;
      hdr.ssrc = 0x50434841u;
      hdr.marker = (rep.frames_captured == 1u);
      ts += static_cast<std::uint32_t>(frame_samples);

      const auto wire = srtp_protect(hdr, raw_bytes, key);
      ++rep.srtp_packets_sent;
      ++total_srtp_audio_packets_;

      const auto dec = srtp_unprotect(wire, key);
      if (dec && replay.check_and_accept(dec->header.seq)) {
        jitter.push(*dec);
      }
    }

    for (const auto &pkt : jitter.drain_ordered()) {
      ++rep.srtp_packets_decrypted;
      const std::size_t n_samples = pkt.payload.size() / 2u;
      std::vector<std::int16_t> out_pcm(n_samples);
      for (std::size_t i = 0; i < n_samples; ++i) {
        const std::uint16_t u = static_cast<std::uint16_t>(pkt.payload[i * 2u]) |
                                (static_cast<std::uint16_t>(pkt.payload[i * 2u + 1u]) << 8);
        out_pcm[i] = static_cast<std::int16_t>(u);
      }
      rep.playback_samples_queued += playback_ring_.write(out_pcm);
    }

    if (rep.frames_captured > 0)
      rep.avg_rms_dbfs = static_cast<float>(rms_sum / static_cast<double>(rep.frames_captured));
    rep.ok = (rep.frames_captured > 0) &&
             (rep.srtp_packets_decrypted == rep.srtp_packets_sent) &&
             (rep.playback_samples_queued > 0);
    last_bridge_report_ = rep;
    return rep;
  }

  [[nodiscard]] audio_backend_kind backend() const noexcept { return backend_; }
  [[nodiscard]] bool is_recording() const noexcept { return recording_; }
  [[nodiscard]] const std::vector<audio_device_info> &devices() const noexcept { return devices_; }
  [[nodiscard]] voice_activity_detector &vad() noexcept { return vad_; }
  [[nodiscard]] const voice_activity_detector &vad() const noexcept { return vad_; }
  [[nodiscard]] pcm_ring_buffer &capture_ring() noexcept { return capture_ring_; }
  [[nodiscard]] pcm_ring_buffer &playback_ring() noexcept { return playback_ring_; }
  [[nodiscard]] const std::optional<recorded_voice_note> &last_voice_note() const noexcept {
    return last_voice_note_;
  }
  [[nodiscard]] std::uint64_t total_srtp_audio_packets() const noexcept {
    return total_srtp_audio_packets_;
  }

  [[nodiscard]] std::string serialize_json() const {
    json::object root;
    root.insert_or_assign("backend", json::value(std::string(audio_backend_name(backend_))));
    root.insert_or_assign("recording", json::value(recording_));
    root.insert_or_assign("sample_rate_hz",
                          json::value(static_cast<std::int64_t>(sample_rate_hz_)));
    root.insert_or_assign("devices_count",
                          json::value(static_cast<std::int64_t>(devices_.size())));
    root.insert_or_assign("active_input", json::value(active_input_id_));
    root.insert_or_assign("active_output", json::value(active_output_id_));
    root.insert_or_assign("vad_threshold_dbfs",
                          json::value(static_cast<double>(vad_.config().speech_threshold_dbfs)));
    root.insert_or_assign("vad_frames_processed",
                          json::value(static_cast<std::int64_t>(vad_.frames_processed())));
    root.insert_or_assign("vad_speech_frames",
                          json::value(static_cast<std::int64_t>(vad_.speech_frames())));
    root.insert_or_assign("srtp_audio_packets",
                          json::value(static_cast<std::int64_t>(total_srtp_audio_packets_)));
    root.insert_or_assign("last_voice_note_ms",
                          json::value(static_cast<std::int64_t>(
                              last_voice_note_ ? last_voice_note_->duration_ms : 0u)));
    return json::dump_canonical(json::value(std::move(root)));
  }

 private:
  audio_backend_kind backend_;
  std::vector<audio_device_info> devices_;
  std::string active_input_id_;
  std::string active_output_id_;
  std::uint32_t sample_rate_hz_ = 48000;
  bool recording_ = false;
  pcm_ring_buffer capture_ring_{96000};
  pcm_ring_buffer playback_ring_{96000};
  voice_activity_detector vad_{};
  std::vector<std::int16_t> recorded_pcm_;
  std::size_t rec_frames_ = 0;
  std::size_t rec_speech_frames_ = 0;
  std::uint64_t total_srtp_audio_packets_ = 0;
  std::optional<recorded_voice_note> last_voice_note_;
  std::optional<audio_srtp_bridge_report> last_bridge_report_;
};

// ---------------------------------------------------------------------------
// Milestone 161: Pure C++26 RFC 4960 SCTP Chunk Codec + RFC 8832 WebRTC DCEP
//                DataChannels (`DATA_CHANNEL_OPEN`/`ACK`, CRC-32C Castagnoli)
// Milestone 162: Real-Time Video RTP Packetizer (VP8/AV1 Descriptor),
//                Simulcast Layer Selector (q/h/f), TWCC Bandwidth Estimator &
//                Screen-Share Tile Diff Codec
// ---------------------------------------------------------------------------

// RFC 4960 / RFC 3309 Castagnoli CRC-32C (0x82F63B78 reflected; "123456789" -> 0xE3069283).
[[nodiscard]] inline std::uint32_t crc32c_castagnoli(std::span<const std::uint8_t> data) noexcept {
  std::uint32_t crc = 0xFFFFFFFFu;
  for (const std::uint8_t b : data) {
    crc ^= static_cast<std::uint32_t>(b);
    for (int i = 0; i < 8; ++i)
      crc = (crc & 1u) ? ((crc >> 1) ^ 0x82F63B78u) : (crc >> 1);
  }
  return ~crc;
}

inline constexpr std::uint32_t kSctpPpidDcep = 50u;
inline constexpr std::uint32_t kSctpPpidString = 51u;
inline constexpr std::uint32_t kSctpPpidBinary = 53u;

struct sctp_data_packet {
  std::uint16_t src_port = 5000;
  std::uint16_t dst_port = 5000;
  std::uint32_t verification_tag = 0x50434854u;
  std::uint32_t tsn = 1;
  std::uint16_t stream_id = 0;
  std::uint16_t stream_seq = 0;
  std::uint32_t ppid = kSctpPpidString;
  bool unordered = false;
  bool begin = true;
  bool end = true;
  std::vector<std::uint8_t> payload;
};

[[nodiscard]] inline std::vector<std::uint8_t> encode_sctp_data_packet(const sctp_data_packet &p) {
  const std::uint16_t chunk_len = static_cast<std::uint16_t>(16u + p.payload.size());
  const std::size_t pad = (4u - (chunk_len % 4u)) % 4u;
  std::vector<std::uint8_t> out(12u + chunk_len + pad, 0u);

  auto put16 = [&](std::size_t off, std::uint16_t v) {
    out[off] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
    out[off + 1u] = static_cast<std::uint8_t>(v & 0xFFu);
  };
  auto put32 = [&](std::size_t off, std::uint32_t v) {
    out[off] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
    out[off + 1u] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
    out[off + 2u] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
    out[off + 3u] = static_cast<std::uint8_t>(v & 0xFFu);
  };
  auto put32_le = [&](std::size_t off, std::uint32_t v) {
    out[off] = static_cast<std::uint8_t>(v & 0xFFu);
    out[off + 1u] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
    out[off + 2u] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
    out[off + 3u] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
  };

  put16(0, p.src_port);
  put16(2, p.dst_port);
  put32(4, p.verification_tag);
  // Checksum bytes [8..11] stay 0 while computing CRC-32C
  out[12] = 0x00u;  // DATA chunk type
  out[13] = static_cast<std::uint8_t>((p.unordered ? 0x04u : 0u) | (p.begin ? 0x02u : 0u) |
                                      (p.end ? 0x01u : 0u));
  put16(14, chunk_len);
  put32(16, p.tsn);
  put16(20, p.stream_id);
  put16(22, p.stream_seq);
  put32(24, p.ppid);
  std::copy(p.payload.begin(), p.payload.end(), out.begin() + 28);

  const std::uint32_t crc = crc32c_castagnoli(out);
  put32_le(8, crc);  // RFC 4960 Appendix B stores CRC-32C in little-endian wire order
  return out;
}

[[nodiscard]] inline std::optional<sctp_data_packet> decode_sctp_data_packet(
    std::span<const std::uint8_t> raw) {
  if (raw.size() < 28u)
    return std::nullopt;
  auto get16 = [&](std::size_t off) -> std::uint16_t {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(raw[off]) << 8) | raw[off + 1u]);
  };
  auto get32 = [&](std::size_t off) -> std::uint32_t {
    return (static_cast<std::uint32_t>(raw[off]) << 24) |
           (static_cast<std::uint32_t>(raw[off + 1u]) << 16) |
           (static_cast<std::uint32_t>(raw[off + 2u]) << 8) | static_cast<std::uint32_t>(raw[off + 3u]);
  };
  const std::uint32_t wire_crc =
      static_cast<std::uint32_t>(raw[8]) | (static_cast<std::uint32_t>(raw[9]) << 8) |
      (static_cast<std::uint32_t>(raw[10]) << 16) | (static_cast<std::uint32_t>(raw[11]) << 24);
  std::vector<std::uint8_t> copy(raw.begin(), raw.end());
  copy[8] = copy[9] = copy[10] = copy[11] = 0u;
  if (crc32c_castagnoli(copy) != wire_crc)
    return std::nullopt;

  if (raw[12] != 0x00u)
    return std::nullopt;
  const std::uint16_t chunk_len = get16(14);
  if (chunk_len < 16u || 12u + chunk_len > raw.size())
    return std::nullopt;

  sctp_data_packet p;
  p.src_port = get16(0);
  p.dst_port = get16(2);
  p.verification_tag = get32(4);
  p.unordered = (raw[13] & 0x04u) != 0u;
  p.begin = (raw[13] & 0x02u) != 0u;
  p.end = (raw[13] & 0x01u) != 0u;
  p.tsn = get32(16);
  p.stream_id = get16(20);
  p.stream_seq = get16(22);
  p.ppid = get32(24);
  p.payload.assign(raw.begin() + 28, raw.begin() + static_cast<std::ptrdiff_t>(12u + chunk_len));
  return p;
}

// RFC 8832 WebRTC DataChannel Establishment Protocol (DCEP).
enum class dcep_channel_type : std::uint8_t {
  reliable = 0x00u,
  reliable_unordered = 0x80u,
  partial_rexmit = 0x01u,
  partial_timed = 0x02u,
};

struct dcep_open_message {
  dcep_channel_type channel_type = dcep_channel_type::reliable;
  std::uint16_t priority = 256;
  std::uint32_t reliability_param = 0;
  std::string label;
  std::string protocol;
};

[[nodiscard]] inline std::vector<std::uint8_t> encode_dcep_open(const dcep_open_message &m) {
  std::vector<std::uint8_t> out(12u + m.label.size() + m.protocol.size(), 0u);
  out[0] = 0x03u;  // DATA_CHANNEL_OPEN
  out[1] = static_cast<std::uint8_t>(m.channel_type);
  out[2] = static_cast<std::uint8_t>((m.priority >> 8) & 0xFFu);
  out[3] = static_cast<std::uint8_t>(m.priority & 0xFFu);
  out[4] = static_cast<std::uint8_t>((m.reliability_param >> 24) & 0xFFu);
  out[5] = static_cast<std::uint8_t>((m.reliability_param >> 16) & 0xFFu);
  out[6] = static_cast<std::uint8_t>((m.reliability_param >> 8) & 0xFFu);
  out[7] = static_cast<std::uint8_t>(m.reliability_param & 0xFFu);
  const auto ll = static_cast<std::uint16_t>(m.label.size());
  const auto pl = static_cast<std::uint16_t>(m.protocol.size());
  out[8] = static_cast<std::uint8_t>((ll >> 8) & 0xFFu);
  out[9] = static_cast<std::uint8_t>(ll & 0xFFu);
  out[10] = static_cast<std::uint8_t>((pl >> 8) & 0xFFu);
  out[11] = static_cast<std::uint8_t>(pl & 0xFFu);
  std::copy(m.label.begin(), m.label.end(), out.begin() + 12);
  std::copy(m.protocol.begin(), m.protocol.end(), out.begin() + 12 + ll);
  return out;
}

[[nodiscard]] inline std::vector<std::uint8_t> encode_dcep_ack() { return {0x02u}; }

[[nodiscard]] inline std::optional<dcep_open_message> parse_dcep_open(
    std::span<const std::uint8_t> raw) {
  if (raw.size() < 12u || raw[0] != 0x03u)
    return std::nullopt;
  dcep_open_message m;
  m.channel_type = static_cast<dcep_channel_type>(raw[1]);
  m.priority = static_cast<std::uint16_t>((static_cast<std::uint16_t>(raw[2]) << 8) | raw[3]);
  m.reliability_param = (static_cast<std::uint32_t>(raw[4]) << 24) |
                        (static_cast<std::uint32_t>(raw[5]) << 16) |
                        (static_cast<std::uint32_t>(raw[6]) << 8) | static_cast<std::uint32_t>(raw[7]);
  const std::uint16_t ll =
      static_cast<std::uint16_t>((static_cast<std::uint16_t>(raw[8]) << 8) | raw[9]);
  const std::uint16_t pl =
      static_cast<std::uint16_t>((static_cast<std::uint16_t>(raw[10]) << 8) | raw[11]);
  if (12u + ll + pl > raw.size())
    return std::nullopt;
  m.label.assign(reinterpret_cast<const char *>(raw.data() + 12u), ll);
  m.protocol.assign(reinterpret_cast<const char *>(raw.data() + 12u + ll), pl);
  return m;
}

struct webrtc_channel_info {
  std::uint16_t stream_id = 0;
  std::string label;
  std::string protocol;
  dcep_channel_type type = dcep_channel_type::reliable;
  bool open_acked = false;
  std::uint16_t next_seq = 0;
  std::uint64_t messages_rx = 0;
  std::uint64_t messages_tx = 0;
};

class webrtc_datachannel_mux {
 public:
  [[nodiscard]] std::vector<std::uint8_t> open_channel(
      std::string label, std::string protocol = "pchat/v1",
      dcep_channel_type type = dcep_channel_type::reliable) {
    const std::uint16_t sid = next_stream_id_;
    next_stream_id_ = static_cast<std::uint16_t>(next_stream_id_ + 2u);
    webrtc_channel_info ch;
    ch.stream_id = sid;
    ch.label = label;
    ch.protocol = protocol;
    ch.type = type;
    channels_.insert_or_assign(sid, ch);

    sctp_data_packet pkt;
    pkt.tsn = next_tsn_++;
    pkt.stream_id = sid;
    pkt.stream_seq = 0;
    pkt.ppid = kSctpPpidDcep;
    pkt.payload = encode_dcep_open({type, 256, 0, std::move(label), std::move(protocol)});
    return encode_sctp_data_packet(pkt);
  }

  [[nodiscard]] std::optional<std::vector<std::uint8_t>> send_text(std::uint16_t stream_id,
                                                                   std::string_view text) {
    auto it = channels_.find(stream_id);
    if (it == channels_.end())
      return std::nullopt;
    sctp_data_packet pkt;
    pkt.tsn = next_tsn_++;
    pkt.stream_id = stream_id;
    pkt.stream_seq = it->second.next_seq++;
    pkt.unordered = (it->second.type == dcep_channel_type::reliable_unordered);
    pkt.ppid = kSctpPpidString;
    pkt.payload.assign(text.begin(), text.end());
    ++it->second.messages_tx;
    return encode_sctp_data_packet(pkt);
  }

  // Ingest an incoming SCTP DATA packet; returns optional DCEP ACK wire packet + decoded text.
  struct rx_outcome {
    bool valid = false;
    bool is_dcep_open = false;
    bool is_dcep_ack = false;
    std::uint16_t stream_id = 0;
    std::string label;
    std::string text;
    std::optional<std::vector<std::uint8_t>> reply_wire;
  };

  [[nodiscard]] rx_outcome on_sctp_packet(std::span<const std::uint8_t> raw) {
    rx_outcome res;
    const auto pkt = decode_sctp_data_packet(raw);
    if (!pkt)
      return res;
    res.valid = true;
    res.stream_id = pkt->stream_id;

    if (pkt->ppid == kSctpPpidDcep) {
      if (const auto open = parse_dcep_open(pkt->payload)) {
        webrtc_channel_info ch;
        ch.stream_id = pkt->stream_id;
        ch.label = open->label;
        ch.protocol = open->protocol;
        ch.type = open->channel_type;
        ch.open_acked = true;
        channels_.insert_or_assign(pkt->stream_id, ch);
        res.is_dcep_open = true;
        res.label = open->label;

        sctp_data_packet ack;
        ack.tsn = next_tsn_++;
        ack.stream_id = pkt->stream_id;
        ack.ppid = kSctpPpidDcep;
        ack.payload = encode_dcep_ack();
        res.reply_wire = encode_sctp_data_packet(ack);
        return res;
      }
      if (!pkt->payload.empty() && pkt->payload[0] == 0x02u) {
        if (auto it = channels_.find(pkt->stream_id); it != channels_.end()) {
          it->second.open_acked = true;
          res.label = it->second.label;
        }
        res.is_dcep_ack = true;
        return res;
      }
    }

    if (auto it = channels_.find(pkt->stream_id); it != channels_.end()) {
      ++it->second.messages_rx;
      res.label = it->second.label;
    }
    res.text.assign(reinterpret_cast<const char *>(pkt->payload.data()), pkt->payload.size());
    return res;
  }

  [[nodiscard]] std::size_t channel_count() const noexcept { return channels_.size(); }
  [[nodiscard]] const webrtc_channel_info *find_channel(std::uint16_t sid) const noexcept {
    auto it = channels_.find(sid);
    return it == channels_.end() ? nullptr : &it->second;
  }

 private:
  std::uint16_t next_stream_id_ = 0;
  std::uint32_t next_tsn_ = 1;
  std::map<std::uint16_t, webrtc_channel_info> channels_;
};

// Milestone 162: Simulcast Layer Selector, TWCC Bandwidth Estimator, Video RTP Packetizer
//                & Screen-Share Tile Diff Codec.
enum class simulcast_layer : std::uint8_t {
  low_q = 0,   // 320x180 @ 150 kbps
  mid_h = 1,   // 640x360 @ 500 kbps
  high_f = 2,  // 1280x720 @ 1800 kbps
};

[[nodiscard]] constexpr std::string_view simulcast_layer_name(simulcast_layer l) noexcept {
  switch (l) {
    case simulcast_layer::low_q:
      return "q (320x180)";
    case simulcast_layer::mid_h:
      return "h (640x360)";
    case simulcast_layer::high_f:
      return "f (1280x720)";
  }
  return "q (320x180)";
}

[[nodiscard]] constexpr simulcast_layer select_simulcast_layer(std::uint32_t estimated_bps,
                                                               float loss_ratio) noexcept {
  if (loss_ratio > 0.12f || estimated_bps < 400'000u)
    return simulcast_layer::low_q;
  if (loss_ratio > 0.05f || estimated_bps < 1'400'000u)
    return simulcast_layer::mid_h;
  return simulcast_layer::high_f;
}

class twcc_bandwidth_estimator {
 public:
  void on_feedback(std::int64_t tx_delta_ms, std::int64_t rx_delta_ms, std::uint32_t bytes_sent,
                   bool packet_lost) noexcept {
    ++samples_;
    if (packet_lost)
      ++lost_;
    const std::int64_t delay_grad = rx_delta_ms - tx_delta_ms;
    ewma_delay_grad_ms_ = 0.85 * ewma_delay_grad_ms_ + 0.15 * static_cast<double>(delay_grad);
    (void)bytes_sent;

    if (packet_lost || ewma_delay_grad_ms_ > 15.0) {
      // Multiplicative decrease on congestion / loss
      estimated_bps_ = std::max<std::uint32_t>(120'000u, (estimated_bps_ * 85u) / 100u);
    } else if (ewma_delay_grad_ms_ < 4.0) {
      // Additive probe increase on clean network
      estimated_bps_ = std::min<std::uint32_t>(4'000'000u, estimated_bps_ + 45'000u);
    }
  }

  [[nodiscard]] std::uint32_t estimated_bps() const noexcept { return estimated_bps_; }
  [[nodiscard]] float loss_ratio() const noexcept {
    return samples_ == 0u ? 0.0f : static_cast<float>(lost_) / static_cast<float>(samples_);
  }
  [[nodiscard]] simulcast_layer recommended_layer() const noexcept {
    return select_simulcast_layer(estimated_bps_, loss_ratio());
  }

 private:
  std::uint32_t estimated_bps_ = 1'200'000u;
  double ewma_delay_grad_ms_ = 0.0;
  std::uint64_t samples_ = 0;
  std::uint64_t lost_ = 0;
};

// Packetize a compressed video frame into MTU-bounded RTP packets with 1-byte VP8-style descriptor.
[[nodiscard]] inline std::vector<rtp_packet> packetize_video_frame_rtp(
    std::span<const std::uint8_t> frame, std::uint16_t &seq, std::uint32_t timestamp,
    std::uint32_t ssrc, std::size_t max_payload_bytes = 1100u, bool keyframe = false) {
  std::vector<rtp_packet> out;
  if (frame.empty() || max_payload_bytes < 16u)
    return out;
  const std::size_t chunk_cap = max_payload_bytes - 1u;  // 1-byte descriptor
  for (std::size_t off = 0; off < frame.size(); off += chunk_cap) {
    const std::size_t take = std::min(chunk_cap, frame.size() - off);
    const bool is_first = (off == 0u);
    const bool is_last = (off + take >= frame.size());
    rtp_packet p;
    p.header.version = 2u;
    p.header.payload_type = 96u;  // Dynamic VP8/AV1 video PT
    p.header.marker = is_last;
    p.header.seq = seq++;
    p.header.timestamp = timestamp;
    p.header.ssrc = ssrc;
    const std::uint8_t desc = static_cast<std::uint8_t>((is_first ? 0x10u : 0x00u) |
                                                        (keyframe ? 0x01u : 0x00u));
    p.payload.reserve(1u + take);
    p.payload.push_back(desc);
    p.payload.insert(p.payload.end(), frame.begin() + static_cast<std::ptrdiff_t>(off),
                     frame.begin() + static_cast<std::ptrdiff_t>(off + take));
    out.push_back(std::move(p));
  }
  return out;
}

[[nodiscard]] inline std::optional<std::vector<std::uint8_t>> reassemble_video_frame_rtp(
    std::span<const rtp_packet> packets) {
  if (packets.empty() || !packets.back().header.marker)
    return std::nullopt;
  if (packets.front().payload.empty() || (packets.front().payload[0] & 0x10u) == 0u)
    return std::nullopt;
  std::vector<std::uint8_t> frame;
  for (const auto &p : packets) {
    if (p.payload.size() < 2u)
      return std::nullopt;
    frame.insert(frame.end(), p.payload.begin() + 1, p.payload.end());
  }
  return frame;
}

// Screen-share tile diff codec: transmits only modified `tile_sz x tile_sz` blocks.
struct dirty_screen_tile {
  std::uint16_t tx = 0;
  std::uint16_t ty = 0;
  std::vector<std::uint8_t> pixels;
};

[[nodiscard]] inline std::vector<dirty_screen_tile> encode_screen_tile_diff(
    std::span<const std::uint8_t> prev_frame, std::span<const std::uint8_t> cur_frame,
    std::uint16_t width, std::uint16_t height, std::uint16_t tile_sz = 16u) {
  std::vector<dirty_screen_tile> out;
  const std::size_t expected = static_cast<std::size_t>(width) * height;
  if (cur_frame.size() != expected || prev_frame.size() != expected || tile_sz == 0u)
    return out;
  for (std::uint16_t y = 0; y < height; y = static_cast<std::uint16_t>(y + tile_sz)) {
    for (std::uint16_t x = 0; x < width; x = static_cast<std::uint16_t>(x + tile_sz)) {
      const std::uint16_t tw = std::min<std::uint16_t>(tile_sz, static_cast<std::uint16_t>(width - x));
      const std::uint16_t th = std::min<std::uint16_t>(tile_sz, static_cast<std::uint16_t>(height - y));
      bool changed = false;
      for (std::uint16_t row = 0; row < th && !changed; ++row) {
        const std::size_t off = static_cast<std::size_t>(y + row) * width + x;
        if (!std::equal(prev_frame.begin() + static_cast<std::ptrdiff_t>(off),
                        prev_frame.begin() + static_cast<std::ptrdiff_t>(off + tw),
                        cur_frame.begin() + static_cast<std::ptrdiff_t>(off))) {
          changed = true;
        }
      }
      if (changed) {
        dirty_screen_tile dt;
        dt.tx = x;
        dt.ty = y;
        dt.pixels.reserve(static_cast<std::size_t>(tw) * th);
        for (std::uint16_t row = 0; row < th; ++row) {
          const std::size_t off = static_cast<std::size_t>(y + row) * width + x;
          dt.pixels.insert(dt.pixels.end(), cur_frame.begin() + static_cast<std::ptrdiff_t>(off),
                           cur_frame.begin() + static_cast<std::ptrdiff_t>(off + tw));
        }
        out.push_back(std::move(dt));
      }
    }
  }
  return out;
}

inline void apply_screen_tile_diff(std::vector<std::uint8_t> &frame,
                                   std::span<const dirty_screen_tile> tiles, std::uint16_t width,
                                   std::uint16_t height, std::uint16_t tile_sz = 16u) {
  if (frame.size() != static_cast<std::size_t>(width) * height || tile_sz == 0u)
    return;
  for (const auto &dt : tiles) {
    if (dt.tx >= width || dt.ty >= height)
      continue;
    const std::uint16_t tw = std::min<std::uint16_t>(tile_sz, static_cast<std::uint16_t>(width - dt.tx));
    const std::uint16_t th = std::min<std::uint16_t>(tile_sz, static_cast<std::uint16_t>(height - dt.ty));
    if (dt.pixels.size() != static_cast<std::size_t>(tw) * th)
      continue;
    for (std::uint16_t row = 0; row < th; ++row) {
      const std::size_t dst_off = static_cast<std::size_t>(dt.ty + row) * width + dt.tx;
      const std::size_t src_off = static_cast<std::size_t>(row) * tw;
      std::copy_n(dt.pixels.begin() + static_cast<std::ptrdiff_t>(src_off), tw,
                  frame.begin() + static_cast<std::ptrdiff_t>(dst_off));
    }
  }
}

// ============================================================================
// M178: Pure C++26 5-Band Parametric Biquad Audio Equalizer DSP
//       (Robert Bristow-Johnson Audio EQ Cookbook, Transposed Direct Form II,
//        for Progressive Radio live playback & MatrixRTC / Voice Calls)
// ============================================================================

enum class biquad_kind : std::uint8_t { peaking = 0, low_shelf = 1, high_shelf = 2 };

class biquad_filter {
 public:
  void configure(biquad_kind kind, double sample_rate_hz, double freq_hz, double q,
                 double gain_db) noexcept {
    static constexpr double kPi = 3.14159265358979323846;
    const double fs = std::max(8000.0, sample_rate_hz);
    const double f0 = std::clamp(freq_hz, 20.0, fs * 0.45);
    const double clamped_q = std::clamp(q, 0.25, 12.0);
    const double gdb = std::clamp(gain_db, -18.0, 18.0);
    const double w0 = 2.0 * kPi * f0 / fs;
    const double cw = std::cos(w0);
    const double sw = std::sin(w0);
    const double A = std::pow(10.0, gdb / 40.0);

    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a0 = 1.0, a1 = 0.0, a2 = 0.0;
    if (kind == biquad_kind::peaking) {
      const double alpha = sw / (2.0 * clamped_q);
      b0 = 1.0 + alpha * A;
      b1 = -2.0 * cw;
      b2 = 1.0 - alpha * A;
      a0 = 1.0 + alpha / A;
      a1 = -2.0 * cw;
      a2 = 1.0 - alpha / A;
    } else if (kind == biquad_kind::low_shelf) {
      const double alpha = (sw / 2.0) * std::sqrt(2.0);
      const double sa = 2.0 * std::sqrt(A) * alpha;
      b0 = A * ((A + 1.0) - (A - 1.0) * cw + sa);
      b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cw);
      b2 = A * ((A + 1.0) - (A - 1.0) * cw - sa);
      a0 = (A + 1.0) + (A - 1.0) * cw + sa;
      a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cw);
      a2 = (A + 1.0) + (A - 1.0) * cw - sa;
    } else {
      const double alpha = (sw / 2.0) * std::sqrt(2.0);
      const double sa = 2.0 * std::sqrt(A) * alpha;
      b0 = A * ((A + 1.0) + (A - 1.0) * cw + sa);
      b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cw);
      b2 = A * ((A + 1.0) + (A - 1.0) * cw - sa);
      a0 = (A + 1.0) - (A - 1.0) * cw + sa;
      a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cw);
      a2 = (A + 1.0) - (A - 1.0) * cw - sa;
    }

    b0_ = b0 / a0;
    b1_ = b1 / a0;
    b2_ = b2 / a0;
    a1_ = a1 / a0;
    a2_ = a2 / a0;
  }

  void reset_state() noexcept {
    z1_ = 0.0;
    z2_ = 0.0;
  }

  [[nodiscard]] double process(double x) noexcept {
    const double y = b0_ * x + z1_;
    z1_ = b1_ * x - a1_ * y + z2_;
    z2_ = b2_ * x - a2_ * y;
    return y;
  }

 private:
  double b0_ = 1.0, b1_ = 0.0, b2_ = 0.0, a1_ = 0.0, a2_ = 0.0;
  double z1_ = 0.0, z2_ = 0.0;
};

class five_band_eq {
 public:
  static constexpr std::array<double, 5> kCenterFreqsHz = {60.0, 230.0, 910.0, 3600.0, 14000.0};

  explicit five_band_eq(double sample_rate_hz = 48000.0) : sample_rate_(sample_rate_hz) {
    apply_preset("flat");
  }

  bool apply_preset(std::string_view name) {
    if (name == "flat") {
      gains_db_ = {0.0, 0.0, 0.0, 0.0, 0.0};
    } else if (name == "voice_clarity") {
      gains_db_ = {-6.0, -1.0, 2.5, 5.0, 1.0};
    } else if (name == "bass_boost") {
      gains_db_ = {8.0, 4.0, 0.0, -1.0, 0.0};
    } else if (name == "radio_warm") {
      gains_db_ = {3.5, 2.0, 0.5, -1.0, -2.5};
    } else if (name == "podcast") {
      gains_db_ = {-7.0, 0.0, 3.0, 4.5, 0.0};
    } else {
      return false;
    }
    preset_ = std::string(name);
    rebuild_filters();
    return true;
  }

  bool set_band_gain_db(std::size_t band_index, double gain_db) {
    if (band_index >= 5u)
      return false;
    gains_db_[band_index] = std::clamp(gain_db, -18.0, 18.0);
    preset_ = "custom";
    rebuild_filters();
    return true;
  }

  void reset_state() noexcept {
    for (auto &f : filters_)
      f.reset_state();
  }

  void process_pcm16_inplace(std::span<std::int16_t> samples) noexcept {
    for (std::int16_t &s : samples) {
      double x = static_cast<double>(s) / 32768.0;
      for (auto &f : filters_)
        x = f.process(x);
      const double clamped = std::clamp(x * 32768.0, -32768.0, 32767.0);
      s = static_cast<std::int16_t>(std::llround(clamped));
    }
    samples_processed_ += samples.size();
  }

  [[nodiscard]] static double compute_rms_dbfs(std::span<const std::int16_t> samples) noexcept {
    if (samples.empty())
      return -120.0;
    double sum_sq = 0.0;
    for (std::int16_t s : samples) {
      const double v = static_cast<double>(s) / 32768.0;
      sum_sq += v * v;
    }
    const double rms = std::sqrt(sum_sq / static_cast<double>(samples.size()));
    return rms < 1e-6 ? -120.0 : (20.0 * std::log10(rms));
  }

  [[nodiscard]] const std::string &preset() const noexcept { return preset_; }
  [[nodiscard]] const std::array<double, 5> &gains_db() const noexcept { return gains_db_; }
  [[nodiscard]] std::uint64_t samples_processed() const noexcept { return samples_processed_; }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("preset", core::json::value(preset_));
    root.insert_or_assign("sample_rate_hz",
                          core::json::value(static_cast<std::int64_t>(sample_rate_)));
    root.insert_or_assign("samples_processed",
                          core::json::value(static_cast<std::int64_t>(samples_processed_)));
    core::json::array bands;
    for (std::size_t i = 0; i < 5u; ++i) {
      core::json::object b;
      b.insert_or_assign("freq_hz", core::json::value(static_cast<std::int64_t>(kCenterFreqsHz[i])));
      b.insert_or_assign("gain_db", core::json::value(gains_db_[i]));
      bands.emplace_back(std::move(b));
    }
    root.insert_or_assign("bands", core::json::value(std::move(bands)));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  void rebuild_filters() noexcept {
    filters_[0].configure(biquad_kind::low_shelf, sample_rate_, kCenterFreqsHz[0], 0.707, gains_db_[0]);
    filters_[1].configure(biquad_kind::peaking, sample_rate_, kCenterFreqsHz[1], 1.1, gains_db_[1]);
    filters_[2].configure(biquad_kind::peaking, sample_rate_, kCenterFreqsHz[2], 1.1, gains_db_[2]);
    filters_[3].configure(biquad_kind::peaking, sample_rate_, kCenterFreqsHz[3], 1.1, gains_db_[3]);
    filters_[4].configure(biquad_kind::high_shelf, sample_rate_, kCenterFreqsHz[4], 0.707, gains_db_[4]);
    reset_state();
  }

  double sample_rate_ = 48000.0;
  std::string preset_ = "flat";
  std::array<double, 5> gains_db_{0.0, 0.0, 0.0, 0.0, 0.0};
  std::array<biquad_filter, 5> filters_{};
  std::uint64_t samples_processed_ = 0;
};

// ============================================================================
// M189: Pure C++26 Real-Time 64-Point Cooley-Tukey Radix-2 FFT Spectrum Analyzer
//       for Voyage Skia 16-Bar Live Audio Visualizer (Progressive Radio & Calls)
// ============================================================================
[[nodiscard]] inline std::array<float, 16> compute_audio_spectrum_16(
    std::span<const std::int16_t> pcm) noexcept {
  static constexpr std::size_t kN = 64u;
  static constexpr double kPi = 3.14159265358979323846;
  std::array<float, 16> bars{};
  if (pcm.empty())
    return bars;

  std::array<double, kN> re{};
  std::array<double, kN> im{};
  const std::size_t take = std::min(kN, pcm.size());
  for (std::size_t i = 0; i < take; ++i) {
    // Hann window to minimize spectral leakage
    const double win = 0.5 * (1.0 - std::cos(2.0 * kPi * static_cast<double>(i) /
                                             static_cast<double>(kN - 1u)));
    re[i] = (static_cast<double>(pcm[i]) / 32768.0) * win;
  }

  // Bit-reversal permutation for N = 64 (6 bits).
  for (std::size_t i = 1, j = 0; i < kN; ++i) {
    std::size_t bit = kN >> 1u;
    for (; (j & bit) != 0u; bit >>= 1u)
      j ^= bit;
    j ^= bit;
    if (i < j) {
      std::swap(re[i], re[j]);
      std::swap(im[i], im[j]);
    }
  }

  // Iterative Cooley-Tukey radix-2 DIT butterflies.
  for (std::size_t len = 2u; len <= kN; len <<= 1u) {
    const double ang = -2.0 * kPi / static_cast<double>(len);
    const double wlen_r = std::cos(ang);
    const double wlen_i = std::sin(ang);
    for (std::size_t i = 0; i < kN; i += len) {
      double wr = 1.0;
      double wi = 0.0;
      const std::size_t half = len >> 1u;
      for (std::size_t j = 0; j < half; ++j) {
        const double ur = re[i + j];
        const double ui = im[i + j];
        const double vr = re[i + j + half] * wr - im[i + j + half] * wi;
        const double vi = re[i + j + half] * wi + im[i + j + half] * wr;
        re[i + j] = ur + vr;
        im[i + j] = ui + vi;
        re[i + j + half] = ur - vr;
        im[i + j + half] = ui - vi;
        const double next_wr = wr * wlen_r - wi * wlen_i;
        wi = wr * wlen_i + wi * wlen_r;
        wr = next_wr;
      }
    }
  }

  // Group positive-frequency bins [1..32] into 16 visual bars (2 bins per bar).
  for (std::size_t b = 0; b < 16u; ++b) {
    const std::size_t k1 = 1u + 2u * b;
    const std::size_t k2 = std::min<std::size_t>(32u, k1 + 1u);
    const double m1 = std::sqrt(re[k1] * re[k1] + im[k1] * im[k1]) / 16.0;
    const double m2 = std::sqrt(re[k2] * re[k2] + im[k2] * im[k2]) / 16.0;
    const double mag = 0.5 * (m1 + m2);
    const double scaled = std::log1p(mag * 12.0) / std::log1p(12.0);
    bars[b] = static_cast<float>(std::clamp(scaled, 0.0, 1.0));
  }
  return bars;
}

[[nodiscard]] inline std::array<float, 16> synthesize_eq_preview_spectrum_16(
    const five_band_eq &eq, std::uint64_t frame_tick, bool playing) {
  std::array<float, 16> idle{};
  if (!playing)
    return idle;
  static constexpr double kPi = 3.14159265358979323846;
  const double phase = static_cast<double>(frame_tick % 1024u) * 0.14;
  std::array<std::int16_t, 64> pcm{};
  for (std::size_t i = 0; i < 64u; ++i) {
    const double t = static_cast<double>(i) / 48000.0;
    const double sig = 0.24 * std::sin(2.0 * kPi * 1500.0 * t + phase) +
                       0.20 * std::sin(2.0 * kPi * 3600.0 * t + phase * 1.3) +
                       0.16 * std::sin(2.0 * kPi * 7500.0 * t + phase * 0.7) +
                       0.14 * std::sin(2.0 * kPi * 14000.0 * t + phase * 1.7);
    pcm[i] = static_cast<std::int16_t>(std::clamp(std::llround(sig * 32767.0), -32768LL, 32767LL));
  }
  five_band_eq copy = eq;
  copy.reset_state();
  copy.process_pcm16_inplace(pcm);
  return compute_audio_spectrum_16(pcm);
}

// ============================================================================
// M255: Pure C++26 RFC 9605 SFrame E2EE Media Frame Cipher (`sframe_cipher`)
//       (AES-256-GCM AEAD + RFC 9605 Compact KID/CTR Header AAD + Strict
//        Monotonic Anti-Replay + Forward-Secret Epoch Ratchet for MatrixRTC /
//        LiveKit SFU E2EE Voice & Video Calls, 0% Rust)
// ============================================================================

class sframe_cipher {
 public:
  void set_base_key(std::uint8_t kid, std::span<const std::uint8_t, 32> base_key) {
    kid_ = static_cast<std::uint8_t>(kid & 0x07u);
    std::copy(base_key.begin(), base_key.end(), base_key_.begin());
    derive_subkeys();
    tx_ctr_ = 0u;
    rx_max_ctr_ = 0u;
    rx_seen_any_ = false;
    initialized_ = true;
  }

  // Forward-secret epoch ratchet (used when a call participant leaves the SFU room).
  void ratchet_epoch() {
    if (!initialized_)
      return;
    static constexpr std::string_view kRatchetInfo = "SFrame 1.0 Ratchet";
    const auto next = crypto::hkdf_sha256(
        {}, base_key_,
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(kRatchetInfo.data()),
                                      kRatchetInfo.size()),
        32u);
    std::copy_n(next.begin(), 32u, base_key_.begin());
    ++epoch_;
    kid_ = static_cast<std::uint8_t>((kid_ + 1u) & 0x07u);
    derive_subkeys();
    tx_ctr_ = 0u;
    rx_max_ctr_ = 0u;
    rx_seen_any_ = false;
  }

  [[nodiscard]] std::optional<crypto::byte_vec> encrypt_frame(
      std::span<const std::uint8_t> plaintext) {
    if (!initialized_)
      return std::nullopt;
    const std::uint64_t ctr = ++tx_ctr_;
    const auto hdr = encode_header(kid_, ctr);
    const auto iv = make_nonce(ctr);
    const auto ct_tag = crypto::aes256_gcm_encrypt(enc_key_, iv, hdr, plaintext);
    crypto::byte_vec wire;
    wire.reserve(hdr.size() + ct_tag.size());
    wire.insert(wire.end(), hdr.begin(), hdr.end());
    wire.insert(wire.end(), ct_tag.begin(), ct_tag.end());
    ++frames_encrypted_;
    return wire;
  }

  [[nodiscard]] std::optional<crypto::byte_vec> decrypt_frame(
      std::span<const std::uint8_t> wire_frame) {
    if (!initialized_ || wire_frame.size() < 2u + 16u)
      return std::nullopt;
    const std::uint8_t cfg = wire_frame[0];
    if ((cfg & 0x80u) != 0u || (cfg & 0x08u) != 0u)
      return std::nullopt;  // Compact 3-bit KID header mode
    const std::uint8_t kid = static_cast<std::uint8_t>(cfg & 0x07u);
    const std::size_t ctr_len = static_cast<std::size_t>(((cfg >> 4) & 0x07u) + 1u);
    const std::size_t hdr_len = 1u + ctr_len;
    if (kid != kid_ || wire_frame.size() < hdr_len + 16u)
      return std::nullopt;

    std::uint64_t ctr = 0u;
    for (std::size_t i = 0; i < ctr_len; ++i)
      ctr = (ctr << 8) | static_cast<std::uint64_t>(wire_frame[1u + i]);
    if (rx_seen_any_ && ctr <= rx_max_ctr_) {
      ++replays_blocked_;
      return std::nullopt;
    }

    const auto hdr = wire_frame.subspan(0, hdr_len);
    const auto ct_tag = wire_frame.subspan(hdr_len);
    const auto iv = make_nonce(ctr);
    auto plain = crypto::aes256_gcm_decrypt(enc_key_, iv, hdr, ct_tag);
    if (!plain)
      return std::nullopt;
    rx_max_ctr_ = ctr;
    rx_seen_any_ = true;
    ++frames_decrypted_;
    return plain;
  }

  [[nodiscard]] std::uint8_t kid() const noexcept { return kid_; }
  [[nodiscard]] std::uint64_t epoch() const noexcept { return epoch_; }
  [[nodiscard]] std::uint64_t frames_encrypted() const noexcept { return frames_encrypted_; }
  [[nodiscard]] std::uint64_t frames_decrypted() const noexcept { return frames_decrypted_; }
  [[nodiscard]] std::uint64_t replays_blocked() const noexcept { return replays_blocked_; }

 private:
  void derive_subkeys() {
    const std::string k_lbl = "SFrame 1.0 Secret key " + std::to_string(kid_);
    const std::string s_lbl = "SFrame 1.0 Secret salt " + std::to_string(kid_);
    const auto k = crypto::hkdf_sha256(
        {}, base_key_,
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(k_lbl.data()),
                                      k_lbl.size()),
        32u);
    const auto s = crypto::hkdf_sha256(
        {}, base_key_,
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(s_lbl.data()),
                                      s_lbl.size()),
        12u);
    std::copy_n(k.begin(), 32u, enc_key_.begin());
    std::copy_n(s.begin(), 12u, salt_.begin());
  }

  [[nodiscard]] static crypto::byte_vec encode_header(std::uint8_t kid, std::uint64_t ctr) {
    std::size_t len = 1u;
    for (std::uint64_t tmp = ctr >> 8; tmp > 0u; tmp >>= 8)
      ++len;
    crypto::byte_vec hdr;
    hdr.reserve(1u + len);
    hdr.push_back(static_cast<std::uint8_t>((((len - 1u) & 0x07u) << 4) | (kid & 0x07u)));
    for (std::size_t i = len; i > 0u; --i)
      hdr.push_back(static_cast<std::uint8_t>((ctr >> ((i - 1u) * 8u)) & 0xFFu));
    return hdr;
  }

  [[nodiscard]] std::array<std::uint8_t, 12> make_nonce(std::uint64_t ctr) const noexcept {
    std::array<std::uint8_t, 12> iv = salt_;
    for (std::size_t i = 0; i < 8u; ++i)
      iv[11u - i] ^= static_cast<std::uint8_t>((ctr >> (i * 8u)) & 0xFFu);
    return iv;
  }

  bool initialized_ = false;
  std::uint8_t kid_ = 0u;
  std::uint64_t epoch_ = 0u;
  std::array<std::uint8_t, 32> base_key_{};
  std::array<std::uint8_t, 32> enc_key_{};
  std::array<std::uint8_t, 12> salt_{};
  std::uint64_t tx_ctr_ = 0u;
  std::uint64_t rx_max_ctr_ = 0u;
  bool rx_seen_any_ = false;
  std::uint64_t frames_encrypted_ = 0u;
  std::uint64_t frames_decrypted_ = 0u;
  std::uint64_t replays_blocked_ = 0u;
};

// ============================================================================
// M265-M266: Live MatrixRTC Call Session Engine (MSC4143 `m.call.member`
//            State HTTP Builders, Participant Sync + Auto SFrame Epoch Ratchet,
//            LiveKit RFC 6455 Signaling Helpers & RTP-over-UDP SFrame Framing)
// ============================================================================

[[nodiscard]] inline net::http_request build_call_member_join_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view state_key, const call_membership &m) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/state/org.matrix.msc3401.call.member/" + net::url_encode(state_key);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = build_call_member_state_json(m);
  return req;
}

[[nodiscard]] inline net::http_request build_call_member_leave_request(
    std::string_view homeserver_base, std::string_view access_token, std::string_view room_id,
    std::string_view state_key) {
  std::string base(homeserver_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "PUT";
  req.url = base + "/_matrix/client/v3/rooms/" + net::url_encode(room_id) +
            "/state/org.matrix.msc3401.call.member/" + net::url_encode(state_key);
  req.headers.push_back({"Authorization", "Bearer " + std::string(access_token)});
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = R"({"memberships":[]})";
  return req;
}

[[nodiscard]] inline std::vector<call_membership> parse_call_member_state_events(
    std::string_view raw_json, std::string_view room_id = {}, core::moment now_ms = 0) {
  std::map<std::string, std::vector<call_membership>, std::less<>> by_state_key;
  auto doc = json::parse(raw_json);
  if (!doc)
    return {};

  auto consume_ev_array = [&](const json::value *arr) {
    if (!arr || !arr->is_array())
      return;
    for (const auto &ev : *arr->as_array()) {
      if (!ev.is_object())
        continue;
      const std::string_view etype = ev.string_at("type", "");
      if (etype != "org.matrix.msc3401.call.member" && etype != "m.call.member")
        continue;
      const std::string skey(ev.string_at("state_key", ev.string_at("sender", "")));
      const std::string sender(ev.string_at("sender", ""));
      const auto *content = ev.find("content");
      std::vector<call_membership> list;
      if (content && content->is_object()) {
        if (const auto *marr = content->find("memberships"); marr && marr->is_array()) {
          for (const auto &mo : *marr->as_array()) {
            if (!mo.is_object())
              continue;
            call_membership cm;
            cm.user_id = sender;
            cm.device_id = std::string(mo.string_at("device_id", ""));
            cm.call_id = std::string(mo.string_at("call_id", ""));
            cm.application = std::string(mo.string_at("application", "m.call"));
            cm.scope = std::string(mo.string_at("scope", "m.room"));
            cm.created_ts = mo.int_at("created_ts", 0);
            cm.expires_ts = mo.int_at("expires", mo.int_at("expires_ts", 0));
            if (now_ms > 0 && cm.is_expired(now_ms))
              continue;
            if (!cm.device_id.empty())
              list.push_back(std::move(cm));
          }
        }
      }
      by_state_key.insert_or_assign(skey, std::move(list));
    }
  };

  if (doc->is_array()) {
    consume_ev_array(&*doc);
  } else if (doc->is_object()) {
    const auto *rooms = doc->find("rooms");
    const auto *join = rooms ? rooms->find("join") : nullptr;
    if (join && join->is_object()) {
      for (const auto &[rid, rdata] : *join->as_object()) {
        if (!room_id.empty() && rid != room_id)
          continue;
        if (!rdata.is_object())
          continue;
        if (const auto *st = rdata.find("state"); st && st->is_object())
          consume_ev_array(st->find("events"));
        if (const auto *tl = rdata.find("timeline"); tl && tl->is_object())
          consume_ev_array(tl->find("events"));
      }
    }
  }

  std::vector<call_membership> out;
  for (auto &[_, vec] : by_state_key) {
    for (auto &m : vec)
      out.push_back(std::move(m));
  }
  return out;
}

[[nodiscard]] inline std::string build_livekit_ws_upgrade_request(std::string_view host,
                                                                  std::uint16_t port,
                                                                  std::string_view path_and_query,
                                                                  std::string_view sec_ws_key) {
  return "GET " + std::string(path_and_query.empty() ? "/rtc" : path_and_query) +
         " HTTP/1.1\r\nHost: " + std::string(host) + ":" + std::to_string(port) +
         "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: " +
         std::string(sec_ws_key) + "\r\nSec-WebSocket-Version: 13\r\n\r\n";
}

[[nodiscard]] inline std::string build_livekit_signal_json(std::string_view signal_type,
                                                           std::string_view room_id,
                                                           std::string_view payload_text = {},
                                                           bool muted = false) {
  json::object root;
  root.insert_or_assign("muted", json::value(muted));
  root.insert_or_assign("payload", json::value(std::string(payload_text)));
  root.insert_or_assign("room", json::value(std::string(room_id)));
  root.insert_or_assign("type", json::value(std::string(signal_type)));
  return json::dump_canonical(json::value(std::move(root)));
}

class matrix_rtc_call_engine {
 public:
  void join_call(std::string room_id, std::string user_id, std::string device_id,
                 std::string call_id, std::span<const std::uint8_t, 32> sframe_base_key) {
    in_call_ = true;
    room_id_ = std::move(room_id);
    self_user_ = std::move(user_id);
    self_device_ = std::move(device_id);
    call_id_ = std::move(call_id);
    tx_cipher_.set_base_key(0u, sframe_base_key);
    participants_.clear();
    participants_.insert(self_user_ + "|" + self_device_);
  }

  void leave_call() {
    in_call_ = false;
    participants_.clear();
    rx_ciphers_.clear();
  }

  void register_peer_cipher(std::string peer_id, std::uint8_t kid,
                            std::span<const std::uint8_t, 32> base_key) {
    sframe_cipher c;
    c.set_base_key(kid, base_key);
    rx_ciphers_.insert_or_assign(std::move(peer_id), std::move(c));
  }

  // Reconcile active `m.call.member` list -> automatically ratchet SFrame epoch whenever
  // ANY participant leaves so departing members lose forward access immediately!
  bool reconcile_participants(const std::vector<call_membership> &active) {
    std::set<std::string, std::less<>> next;
    for (const auto &m : active)
      next.insert(m.user_id + "|" + m.device_id);
    bool someone_left = false;
    for (const auto &prev : participants_) {
      if (!next.contains(prev)) {
        someone_left = true;
        rx_ciphers_.erase(prev);
      }
    }
    participants_ = std::move(next);
    if (someone_left && in_call_) {
      tx_cipher_.ratchet_epoch();
      ++auto_ratchets_;
      return true;
    }
    return false;
  }

  void ratchet_tx_and_peer(std::string_view peer_id = {}) {
    tx_cipher_.ratchet_epoch();
    ++auto_ratchets_;
    if (!peer_id.empty()) {
      if (auto it = rx_ciphers_.find(peer_id); it != rx_ciphers_.end())
        it->second.ratchet_epoch();
    }
  }

  void ratchet_peer_rx(std::string_view peer_id) {
    if (auto it = rx_ciphers_.find(peer_id); it != rx_ciphers_.end())
      it->second.ratchet_epoch();
  }

  // Wrap RFC 9605 SFrame AEAD ciphertext inside an RFC 3550 12-byte RTP v2 packet.
  [[nodiscard]] std::optional<crypto::byte_vec> encrypt_rtp_sframe_packet(
      std::uint8_t payload_type, std::uint16_t seq, std::uint32_t timestamp, std::uint32_t ssrc,
      std::span<const std::uint8_t> media_plaintext) {
    const auto sf = tx_cipher_.encrypt_frame(media_plaintext);
    if (!sf)
      return std::nullopt;
    crypto::byte_vec rtp(12u + sf->size());
    rtp[0] = 0x80u;  // RTP v2, no padding/ext/CSRC
    rtp[1] = static_cast<std::uint8_t>(payload_type & 0x7Fu);
    rtp[2] = static_cast<std::uint8_t>((seq >> 8) & 0xFFu);
    rtp[3] = static_cast<std::uint8_t>(seq & 0xFFu);
    rtp[4] = static_cast<std::uint8_t>((timestamp >> 24) & 0xFFu);
    rtp[5] = static_cast<std::uint8_t>((timestamp >> 16) & 0xFFu);
    rtp[6] = static_cast<std::uint8_t>((timestamp >> 8) & 0xFFu);
    rtp[7] = static_cast<std::uint8_t>(timestamp & 0xFFu);
    rtp[8] = static_cast<std::uint8_t>((ssrc >> 24) & 0xFFu);
    rtp[9] = static_cast<std::uint8_t>((ssrc >> 16) & 0xFFu);
    rtp[10] = static_cast<std::uint8_t>((ssrc >> 8) & 0xFFu);
    rtp[11] = static_cast<std::uint8_t>(ssrc & 0xFFu);
    std::copy(sf->begin(), sf->end(), rtp.begin() + 12u);
    ++frames_tx_;
    return rtp;
  }

  // Parse RFC 3550 RTP v2 packet & decrypt inner RFC 9605 SFrame AEAD frame for `peer_id`.
  [[nodiscard]] std::optional<crypto::byte_vec> decrypt_rtp_sframe_packet(
      std::string_view peer_id, std::span<const std::uint8_t> rtp_packet) {
    if (rtp_packet.size() < 12u + 18u || ((rtp_packet[0] >> 6) & 0x03u) != 2u)
      return std::nullopt;
    auto it = rx_ciphers_.find(peer_id);
    if (it == rx_ciphers_.end())
      return std::nullopt;
    const std::size_t csrc_n = static_cast<std::size_t>(rtp_packet[0] & 0x0Fu);
    const std::size_t hdr_len = 12u + csrc_n * 4u;
    if (rtp_packet.size() <= hdr_len)
      return std::nullopt;
    auto plain = it->second.decrypt_frame(rtp_packet.subspan(hdr_len));
    if (plain)
      ++frames_rx_;
    return plain;
  }

  [[nodiscard]] bool in_call() const noexcept { return in_call_; }
  [[nodiscard]] const std::string &room_id() const noexcept { return room_id_; }
  [[nodiscard]] std::size_t participant_count() const noexcept { return participants_.size(); }
  [[nodiscard]] std::uint64_t sframe_epoch() const noexcept { return tx_cipher_.epoch(); }
  [[nodiscard]] std::uint8_t sframe_kid() const noexcept { return tx_cipher_.kid(); }
  [[nodiscard]] std::uint64_t auto_ratchets() const noexcept { return auto_ratchets_; }
  [[nodiscard]] std::uint64_t frames_tx() const noexcept { return frames_tx_; }
  [[nodiscard]] std::uint64_t frames_rx() const noexcept { return frames_rx_; }

  [[nodiscard]] std::string serialize_json() const {
    json::object root;
    root.insert_or_assign("in_call", json::value(in_call_));
    root.insert_or_assign("room_id", json::value(room_id_));
    root.insert_or_assign("call_id", json::value(call_id_));
    root.insert_or_assign("participants",
                          json::value(static_cast<std::int64_t>(participants_.size())));
    root.insert_or_assign("sframe_epoch",
                          json::value(static_cast<std::int64_t>(tx_cipher_.epoch())));
    root.insert_or_assign("sframe_kid", json::value(static_cast<std::int64_t>(tx_cipher_.kid())));
    root.insert_or_assign("auto_ratchets",
                          json::value(static_cast<std::int64_t>(auto_ratchets_)));
    root.insert_or_assign("frames_tx", json::value(static_cast<std::int64_t>(frames_tx_)));
    root.insert_or_assign("frames_rx", json::value(static_cast<std::int64_t>(frames_rx_)));
    return json::dump_canonical(json::value(std::move(root)));
  }

 private:
  bool in_call_ = false;
  std::string room_id_;
  std::string self_user_;
  std::string self_device_;
  std::string call_id_;
  std::set<std::string, std::less<>> participants_;
  sframe_cipher tx_cipher_{};
  std::map<std::string, sframe_cipher, std::less<>> rx_ciphers_;
  std::uint64_t auto_ratchets_ = 0u;
  std::uint64_t frames_tx_ = 0u;
  std::uint64_t frames_rx_ = 0u;
};

}  // namespace pchat::proto::matrix::rtc
