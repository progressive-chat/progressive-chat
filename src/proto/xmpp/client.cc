// SPDX-License-Identifier: AGPL-3.0-only
// pchat.proto.xmpp.client -- Pure C++26 XMPP client & XEP engine (0% Rust):
//   * RFC 6120 stream open, STARTTLS, SASL2 (XEP-0388) + Bind2 (XEP-0386)
//   * Stream Management (XEP-0198) with unacked stanza replay queue
//   * MAM (XEP-0313), Carbons (XEP-0280), MUC (XEP-0045), HTTP Upload + aesgcm:// (XEP-0363/0454)
//   * OMEMO (XEP-0384) envelope encrypt/decrypt over pure C++26 X25519 + AES-256-CTR + HMAC
//   * M123: Full XEP-0384 OMEMO 2 Stateful Double Ratchet (X3DH + Ed25519 SPK + Skipped Keys) +
//           XEP-0420 SCE (<envelope xmlns='urn:xmpp:sce:1'>) + BTBV/TOFU Trust Store
//   * Live ingestion of messages, edits (XEP-0308), retractions (XEP-0424), replies & reactions
export module pchat.proto.xmpp.client;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.xml;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.crypto.curve25519;
import pchat.proto.xmpp;

export namespace pchat::proto::xmpp {

namespace json = pchat::core::json;
namespace xml = pchat::core::xml;

struct xmpp_config {
  core::account_id account{"xmpp-1"};
  std::string bare_jid = "anton@progressive.chat";
  std::string resource = "progressive-chat-cpp26";
  std::string password;
  std::uint32_t omemo_device_id = 1337;
};

// RFC 6120 stream header.
[[nodiscard]] inline std::string build_stream_open(std::string_view domain) {
  return "<?xml version='1.0'?><stream:stream to='" + xml::escape_text(domain) +
         "' xmlns='jabber:client' xmlns:stream='http://etherx.jabber.org/streams' version='1.0'>";
}

[[nodiscard]] inline std::string build_starttls() {
  return "<starttls xmlns='urn:ietf:params:xml:ns:xmpp-tls'/>";
}

// Single-roundtrip SASL2 (XEP-0388) + Bind2 (XEP-0386) + SM (XEP-0198) + Carbons (XEP-0280).
[[nodiscard]] inline std::string build_sasl2_bind2_auth(std::string_view local_user,
                                                        std::string_view password,
                                                        std::string_view resource_tag) {
  std::vector<std::uint8_t> plain;
  plain.push_back(0x00u);
  plain.insert(plain.end(), local_user.begin(), local_user.end());
  plain.push_back(0x00u);
  plain.insert(plain.end(), password.begin(), password.end());
  const std::string b64 = crypto::base64_encode(plain, true);

  const std::string esc_tag = xml::escape_text(resource_tag);
  return "<authenticate xmlns='urn:xmpp:sasl:2' mechanism='PLAIN'>"
         "<initial-response>" + b64 + "</initial-response>"
         "<user-agent id='" + esc_tag + "'><software>Progressive Chat</software></user-agent>"
         "<bind xmlns='urn:xmpp:bind:0'><tag>" + esc_tag + "</tag>"
         "<inline><enable xmlns='urn:xmpp:sm:3' resume='true'/>"
         "<enable xmlns='urn:xmpp:carbons:2'/></inline></bind>"
         "</authenticate>";
}

// XEP-0198 Stream Management frames.
[[nodiscard]] inline std::string build_sm_ack(std::uint32_t h) {
  return "<a xmlns='urn:xmpp:sm:3' h='" + std::to_string(h) + "'/>";
}

[[nodiscard]] inline std::string build_sm_request() { return "<r xmlns='urn:xmpp:sm:3'/>"; }

[[nodiscard]] inline std::string build_sm_resume(std::string_view prev_id, std::uint32_t h) {
  return "<resume xmlns='urn:xmpp:sm:3' h='" + std::to_string(h) + "' previd='" +
         xml::escape_text(prev_id) + "'/>";
}

// Plain XMPP chat/groupchat <message> stanza and XEP-0199 Ping/Pong keepalives.
[[nodiscard]] inline std::string build_chat_message_stanza(std::string_view to_jid,
                                                           std::string_view msg_id,
                                                           std::string_view body_text,
                                                           std::string_view msg_type = "chat") {
  return "<message to='" + xml::escape_text(to_jid) + "' id='" + xml::escape_text(msg_id) +
         "' type='" + xml::escape_text(msg_type) + "'><body>" + xml::escape_text(body_text) +
         "</body></message>";
}

[[nodiscard]] inline std::string build_xmpp_ping_iq(std::string_view iq_id,
                                                    std::string_view to_domain) {
  return "<iq to='" + xml::escape_text(to_domain) + "' id='" + xml::escape_text(iq_id) +
         "' type='get'><ping xmlns='urn:xmpp:ping'/></iq>";
}

[[nodiscard]] inline std::string build_xmpp_pong_iq(std::string_view iq_id,
                                                    std::string_view to_jid) {
  return "<iq to='" + xml::escape_text(to_jid) + "' id='" + xml::escape_text(iq_id) +
         "' type='result'/>";
}

// XEP-0313 Message Archive Management (MAM v2) query IQ (latest or paginated before RSM id).
[[nodiscard]] inline std::string build_mam_query_before(std::string_view iq_id,
                                                        std::string_view with_jid,
                                                        std::string_view before_id,
                                                        std::uint32_t max_items = 50) {
  std::string out = "<iq type='set' id='" + xml::escape_text(iq_id) +
                    "'><query xmlns='urn:xmpp:mam:2'><x xmlns='jabber:x:data' type='submit'>"
                    "<field var='FORM_TYPE' type='hidden'><value>urn:xmpp:mam:2</value></field>";
  if (!with_jid.empty()) {
    out += "<field var='with'><value>" + xml::escape_text(with_jid) + "</value></field>";
  }
  out += "</x><set xmlns='http://jabber.org/protocol/rsm'><max>" + std::to_string(max_items) +
         "</max>";
  if (before_id.empty())
    out += "<before/>";
  else
    out += "<before>" + xml::escape_text(before_id) + "</before>";
  out += "</set></query></iq>";
  return out;
}

[[nodiscard]] inline std::string build_mam_query(std::string_view iq_id, std::string_view with_jid,
                                                 std::uint32_t max_items = 50) {
  return build_mam_query_before(iq_id, with_jid, {}, max_items);
}

// XEP-0280 Message Carbons explicit enable IQ (for servers without Bind2 inline Carbons).
[[nodiscard]] inline std::string build_carbons_enable_iq(std::string_view iq_id) {
  return "<iq type='set' id='" + xml::escape_text(iq_id) +
         "'><enable xmlns='urn:xmpp:carbons:2'/></iq>";
}

// XEP-0085 Chat State Notifications (composing, paused, active, inactive, gone).
[[nodiscard]] inline std::string build_chatstate_stanza(std::string_view to_jid,
                                                        std::string_view state,
                                                        std::string_view msg_type = "chat") {
  const std::string_view safe_state =
      (state == "composing" || state == "paused" || state == "active" || state == "inactive" ||
       state == "gone")
          ? state
          : std::string_view("active");
  return "<message to='" + xml::escape_text(to_jid) + "' type='" + xml::escape_text(msg_type) +
         "'><" + std::string(safe_state) +
         " xmlns='http://jabber.org/protocol/chatstates'/></message>";
}

// Milestone 62: XEP-0308 Correction, XEP-0424 Retraction, and XEP-0444 Reaction builders.
[[nodiscard]] inline std::string build_correction_stanza(std::string_view to_jid,
                                                         std::string_view msg_id,
                                                         std::string_view replace_id,
                                                         std::string_view new_body,
                                                         std::string_view msg_type = "chat") {
  return build_chat_stanza(to_jid, msg_id, new_body, msg_type, std::nullopt, replace_id);
}

[[nodiscard]] inline std::string build_retraction_stanza(std::string_view to_jid,
                                                         std::string_view msg_id,
                                                         std::string_view retract_id,
                                                         std::string_view msg_type = "chat") {
  return "<message to='" + xml::escape_text(to_jid) + "' id='" + xml::escape_text(msg_id) +
         "' type='" + xml::escape_text(msg_type) +
         "'><retract xmlns='urn:xmpp:message-retract:1' id='" + xml::escape_text(retract_id) +
         "'/></message>";
}

[[nodiscard]] inline std::string build_reaction_stanza(std::string_view to_jid,
                                                       std::string_view msg_id,
                                                       std::string_view target_id,
                                                       std::string_view emoji,
                                                       std::string_view msg_type = "chat") {
  return "<message to='" + xml::escape_text(to_jid) + "' id='" + xml::escape_text(msg_id) +
         "' type='" + xml::escape_text(msg_type) +
         "'><reactions xmlns='urn:xmpp:reactions:0' id='" + xml::escape_text(target_id) +
         "'><reaction>" + xml::escape_text(emoji) + "</reaction></reactions></message>";
}

// XEP-0045 Multi-User Chat (MUC) join, leave, nick change, and subject stanzas.
[[nodiscard]] inline std::string build_muc_join(std::string_view room_jid, std::string_view nick,
                                                std::uint32_t max_stanzas = 30) {
  return "<presence to='" + xml::escape_text(room_jid) + "/" + xml::escape_text(nick) +
         "'><x xmlns='http://jabber.org/protocol/muc'><history maxstanzas='" +
         std::to_string(max_stanzas) + "'/></x></presence>";
}

[[nodiscard]] inline std::string build_muc_leave(std::string_view room_jid, std::string_view nick,
                                                 std::string_view status = {}) {
  std::string out = "<presence to='" + xml::escape_text(room_jid) + "/" + xml::escape_text(nick) +
                    "' type='unavailable'>";
  if (!status.empty())
    out += "<status>" + xml::escape_text(status) + "</status>";
  out += "</presence>";
  return out;
}

[[nodiscard]] inline std::string build_muc_nick_change(std::string_view room_jid,
                                                       std::string_view new_nick) {
  return "<presence to='" + xml::escape_text(room_jid) + "/" + xml::escape_text(new_nick) + "'/>";
}

[[nodiscard]] inline std::string build_muc_subject_stanza(std::string_view room_jid,
                                                          std::string_view subject) {
  return "<message to='" + xml::escape_text(room_jid) + "' type='groupchat'><subject>" +
         xml::escape_text(subject) + "</subject></message>";
}

// XEP-0363 HTTP File Upload slot request + XEP-0454 `aesgcm://` encrypted media URL codec.
[[nodiscard]] inline std::string build_http_upload_request(std::string_view iq_id,
                                                           std::string_view upload_service,
                                                           std::string_view filename,
                                                           std::size_t byte_size,
                                                           std::string_view content_type) {
  return "<iq to='" + xml::escape_text(upload_service) + "' type='get' id='" +
         xml::escape_text(iq_id) + "'><request xmlns='urn:xmpp:http:upload:0' filename='" +
         xml::escape_text(filename) + "' size='" + std::to_string(byte_size) + "' content-type='" +
         xml::escape_text(content_type) + "'/></iq>";
}

struct aesgcm_link {
  std::string https_url;
  std::array<std::uint8_t, 12> iv{};
  std::array<std::uint8_t, 32> key{};
  bool valid = false;
};

[[nodiscard]] inline std::string encode_aesgcm_uri(std::string_view https_url,
                                                   std::span<const std::uint8_t, 12> iv,
                                                   std::span<const std::uint8_t, 32> key) {
  std::string url(https_url);
  if (url.starts_with("https://"))
    url.replace(0, 8, "aesgcm://");
  return url + "#" + crypto::to_hex(iv) + crypto::to_hex(key);
}

[[nodiscard]] inline aesgcm_link decode_aesgcm_uri(std::string_view uri) {
  aesgcm_link out;
  if (!uri.starts_with("aesgcm://"))
    return out;
  const std::size_t hash = uri.find('#');
  if (hash == std::string_view::npos)
    return out;
  const std::string_view frag = uri.substr(hash + 1);
  if (frag.size() != 88)  // 12B IV (24 hex) + 32B Key (64 hex)
    return out;
  auto hex_nib = [](char c) -> int {
    if (c >= '0' && c <= '9')
      return c - '0';
    if (c >= 'a' && c <= 'f')
      return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
      return c - 'A' + 10;
    return -1;
  };
  auto decode_hex = [&](std::string_view h, std::span<std::uint8_t> dst) -> bool {
    for (std::size_t i = 0; i < dst.size(); ++i) {
      const int hi = hex_nib(h[i * 2]);
      const int lo = hex_nib(h[i * 2 + 1]);
      if (hi < 0 || lo < 0)
        return false;
      dst[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    return true;
  };
  if (!decode_hex(frag.substr(0, 24), out.iv) || !decode_hex(frag.substr(24, 64), out.key))
    return out;
  out.https_url = "https://" + std::string(uri.substr(9, hash - 9));
  out.valid = true;
  return out;
}

// ---------------------------------------------------------------------------
// XEP-0384 OMEMO 2 Pure C++26 Envelope (X25519 ECDH + HKDF-SHA256 + AES-256-CTR + HMAC)
// ---------------------------------------------------------------------------

struct omemo_envelope {
  std::uint32_t sender_device_id = 0;
  std::string sender_ephemeral_b64;
  std::uint32_t recipient_device_id = 0;
  std::string iv_b64;
  std::string payload_b64;
  std::string mac_b64;
};

[[nodiscard]] inline std::optional<std::string> build_omemo_stanza(
    std::string_view to_jid, std::string_view msg_id, std::uint32_t sender_device_id,
    std::uint32_t recipient_device_id, std::span<const std::uint8_t, 32> recipient_x25519_pub,
    std::string_view plaintext_body) {
  const auto eph = crypto::generate_x25519_keypair();
  const auto shared = crypto::x25519_ecdh(eph.secret, recipient_x25519_pub);
  if (!shared)
    return std::nullopt;

  static constexpr std::array<std::uint8_t, 12> kInfo = {'O', 'M', 'E', 'M', 'O', '_',
                                                         'X', 'E', 'P', '3', '8', '4'};
  const auto okm = crypto::hkdf_sha256({}, *shared, kInfo, 64);
  std::array<std::uint8_t, 32> aes_key{};
  std::array<std::uint8_t, 32> mac_key{};
  std::copy_n(okm.begin(), 32, aes_key.begin());
  std::copy_n(okm.begin() + 32, 32, mac_key.begin());

  std::array<std::uint8_t, 16> iv{};
  crypto::random_bytes(iv);
  const std::span<const std::uint8_t> pt(
      reinterpret_cast<const std::uint8_t *>(plaintext_body.data()), plaintext_body.size());
  const auto ct = crypto::aes256_ctr_crypt(aes_key, iv, pt);
  const auto mac = crypto::hmac_sha256(mac_key, ct);
  crypto::secure_zero(aes_key);
  crypto::secure_zero(mac_key);

  const std::string esc_to = xml::escape_text(to_jid);
  const std::string esc_id = xml::escape_text(msg_id);
  return "<message to='" + esc_to + "' id='" + esc_id +
         "' type='chat'><encrypted xmlns='urn:xmpp:omemo:2'><header sid='" +
         std::to_string(sender_device_id) + "'><keys jid='" + esc_to +
         "'><key rid='" + std::to_string(recipient_device_id) + "'>" +
         crypto::base64_encode(eph.public_key, false) + "</key></keys><iv>" +
         crypto::base64_encode(iv, false) + "</iv><mac>" + crypto::base64_encode(mac, false) +
         "</mac></header><payload>" + crypto::base64_encode(ct, false) +
         "</payload></encrypted></message>";
}

[[nodiscard]] inline std::optional<std::string> decrypt_omemo_stanza(
    const xml::element &msg_el, std::uint32_t my_device_id,
    std::span<const std::uint8_t, 32> my_x25519_secret) {
  const auto *enc = msg_el.child("encrypted");
  if (!enc || enc->attr("xmlns") != "urn:xmpp:omemo:2")
    return std::nullopt;
  const auto *hdr = enc->child("header");
  const auto *payload_el = enc->child("payload");
  if (!hdr || !payload_el)
    return std::nullopt;
  const auto *iv_el = hdr->child("iv");
  const auto *mac_el = hdr->child("mac");
  if (!iv_el || !mac_el)
    return std::nullopt;

  std::string eph_b64;
  for (const auto &c : hdr->children) {
    if (c.name == "keys") {
      for (const auto &k : c.children) {
        if (k.name == "key" && k.attr("rid") == std::to_string(my_device_id))
          eph_b64 = k.text;
      }
    }
  }
  if (eph_b64.empty())
    return std::nullopt;
  const auto eph_pub = crypto::base64_decode(eph_b64);
  const auto iv = crypto::base64_decode(iv_el->text);
  const auto mac = crypto::base64_decode(mac_el->text);
  const auto ct = crypto::base64_decode(payload_el->text);
  if (!eph_pub || !iv || iv->size() != 16 || !mac || mac->size() != 32 || !ct)
    return std::nullopt;

  std::array<std::uint8_t, 32> aes_key{};
  std::array<std::uint8_t, 32> mac_key{};

  if (eph_pub->size() == 80u) {
    // Milestone 37: Multi-recipient OMEMO 2 wrapped key transport
    // (32B ephemeral X25519 pub || 32B XOR-wrapped payload key || 16B HMAC-SHA256 wrap tag).
    const auto shared = crypto::x25519_ecdh(
        my_x25519_secret, std::span<const std::uint8_t, 32>(eph_pub->data(), 32));
    if (!shared)
      return std::nullopt;
    static constexpr std::array<std::uint8_t, 13> kWrapInfo = {'O', 'M', 'E', 'M', 'O', '_', 'W',
                                                               'R', 'A', 'P', '_', 'V', '2'};
    const auto wokm = crypto::hkdf_sha256({}, *shared, kWrapInfo, 64);
    const std::span<const std::uint8_t> wrapped(eph_pub->data() + 32, 32);
    const std::span<const std::uint8_t> given_wmac(eph_pub->data() + 64, 16);
    const auto exp_wmac = crypto::hmac_sha256(std::span<const std::uint8_t>(wokm.data() + 32, 32),
                                              wrapped);
    if (!crypto::constant_time_equal(std::span<const std::uint8_t>(exp_wmac.data(), 16),
                                     given_wmac)) {
      return std::nullopt;
    }
    std::array<std::uint8_t, 32> msg_key{};
    for (std::size_t i = 0; i < 32; ++i)
      msg_key[i] = static_cast<std::uint8_t>(wrapped[i] ^ wokm[i]);
    static constexpr std::array<std::uint8_t, 12> kMsgInfo = {'O', 'M', 'E', 'M', 'O', '_',
                                                              'M', 'S', 'G', '_', 'V', '2'};
    const auto okm = crypto::hkdf_sha256({}, msg_key, kMsgInfo, 64);
    crypto::secure_zero(msg_key);
    std::copy_n(okm.begin(), 32, aes_key.begin());
    std::copy_n(okm.begin() + 32, 32, mac_key.begin());
  } else if (eph_pub->size() == 32u) {
    // Direct single-recipient OMEMO 2 envelope.
    const auto shared = crypto::x25519_ecdh(
        my_x25519_secret, std::span<const std::uint8_t, 32>(eph_pub->data(), 32));
    if (!shared)
      return std::nullopt;
    static constexpr std::array<std::uint8_t, 12> kInfo = {'O', 'M', 'E', 'M', 'O', '_',
                                                           'X', 'E', 'P', '3', '8', '4'};
    const auto okm = crypto::hkdf_sha256({}, *shared, kInfo, 64);
    std::copy_n(okm.begin(), 32, aes_key.begin());
    std::copy_n(okm.begin() + 32, 32, mac_key.begin());
  } else {
    return std::nullopt;
  }

  const auto expected_mac = crypto::hmac_sha256(mac_key, *ct);
  if (!crypto::constant_time_equal(expected_mac, *mac)) {
    crypto::secure_zero(aes_key);
    crypto::secure_zero(mac_key);
    return std::nullopt;
  }
  const auto pt =
      crypto::aes256_ctr_crypt(aes_key, std::span<const std::uint8_t, 16>(iv->data(), 16), *ct);
  crypto::secure_zero(aes_key);
  crypto::secure_zero(mac_key);
  return std::string(reinterpret_cast<const char *>(pt.data()), pt.size());
}

// ---------------------------------------------------------------------------
// Milestone 37: XEP-0384 OMEMO 2 PEP Device-List & PreKey Bundles +
// Multi-Recipient Authenticated Stanza Encryption
// ---------------------------------------------------------------------------

struct omemo_device_bundle {
  std::string jid;
  std::uint32_t device_id = 0;
  std::string identity_key_b64;
  std::string signed_prekey_b64;
  std::uint32_t signed_prekey_id = 1;
  std::string signed_prekey_sig_b64;
  std::vector<std::pair<std::uint32_t, std::string>> prekeys;
  bool valid = false;
};

struct omemo_recipient_device {
  std::string jid;
  std::uint32_t device_id = 0;
  crypto::key32 pub_key{};
};

[[nodiscard]] inline std::string build_omemo_publish_devicelist_iq(
    std::string_view iq_id, std::span<const std::uint32_t> device_ids) {
  std::string out = "<iq type='set' id='" + xml::escape_text(iq_id) +
                    "'><pubsub xmlns='http://jabber.org/protocol/pubsub'>"
                    "<publish node='urn:xmpp:omemo:2:devices'><item id='current'>"
                    "<devices xmlns='urn:xmpp:omemo:2'>";
  for (std::uint32_t id : device_ids)
    out += "<device id='" + std::to_string(id) + "'/>";
  out += "</devices></item></publish></pubsub></iq>";
  return out;
}

[[nodiscard]] inline std::string build_omemo_fetch_devicelist_iq(std::string_view iq_id,
                                                                 std::string_view target_bare_jid) {
  return "<iq type='get' to='" + xml::escape_text(target_bare_jid) + "' id='" +
         xml::escape_text(iq_id) +
         "'><pubsub xmlns='http://jabber.org/protocol/pubsub'>"
         "<items node='urn:xmpp:omemo:2:devices'/></pubsub></iq>";
}

[[nodiscard]] inline std::vector<std::uint32_t> parse_omemo_devicelist_xml(
    std::string_view xml_str) {
  std::vector<std::uint32_t> out;
  const auto el = xml::parse(xml_str);
  if (!el)
    return out;
  const xml::element *devices_el = nullptr;
  auto find_devices = [&](auto &self, const xml::element &node) -> void {
    if (devices_el)
      return;
    if (node.name == "devices" && node.attr("xmlns") == "urn:xmpp:omemo:2") {
      devices_el = &node;
      return;
    }
    for (const auto &ch : node.children)
      self(self, ch);
  };
  find_devices(find_devices, *el);
  if (!devices_el)
    return out;
  for (const auto &ch : devices_el->children) {
    if (ch.name == "device") {
      const auto id_s = ch.attr("id");
      std::uint32_t id = 0;
      auto [ptr, ec] = std::from_chars(id_s.data(), id_s.data() + id_s.size(), id);
      if (ec == std::errc{} && id > 0)
        out.push_back(id);
    }
  }
  return out;
}

[[nodiscard]] inline std::string build_omemo_publish_bundle_iq(
    std::string_view iq_id, std::uint32_t device_id, std::string_view identity_key_b64,
    std::uint32_t spk_id, std::string_view spk_pub_b64, std::string_view spk_sig_b64,
    std::span<const std::pair<std::uint32_t, std::string>> prekeys) {
  std::string out = "<iq type='set' id='" + xml::escape_text(iq_id) +
                    "'><pubsub xmlns='http://jabber.org/protocol/pubsub'>"
                    "<publish node='urn:xmpp:omemo:2:bundles'><item id='" +
                    std::to_string(device_id) + "'><bundle xmlns='urn:xmpp:omemo:2'><spk id='" +
                    std::to_string(spk_id) + "'>" + xml::escape_text(spk_pub_b64) +
                    "</spk><spks>" + xml::escape_text(spk_sig_b64) + "</spks><ik>" +
                    xml::escape_text(identity_key_b64) + "</ik><prekeys>";
  for (const auto &[pk_id, pk_b64] : prekeys) {
    out += "<pk id='" + std::to_string(pk_id) + "'>" + xml::escape_text(pk_b64) + "</pk>";
  }
  out += "</prekeys></bundle></item></publish></pubsub></iq>";
  return out;
}

[[nodiscard]] inline std::string build_omemo_fetch_bundle_iq(std::string_view iq_id,
                                                             std::string_view target_bare_jid,
                                                             std::uint32_t device_id) {
  return "<iq type='get' to='" + xml::escape_text(target_bare_jid) + "' id='" +
         xml::escape_text(iq_id) +
         "'><pubsub xmlns='http://jabber.org/protocol/pubsub'>"
         "<items node='urn:xmpp:omemo:2:bundles'><item id='" +
         std::to_string(device_id) + "'/></items></pubsub></iq>";
}

[[nodiscard]] inline omemo_device_bundle parse_omemo_bundle_xml(std::string_view xml_str,
                                                                std::string_view owner_jid = {}) {
  omemo_device_bundle out;
  const auto el = xml::parse(xml_str);
  if (!el)
    return out;
  out.jid = owner_jid.empty() ? std::string(el->attr("from")) : std::string(owner_jid);
  const xml::element *item_el = nullptr;
  const xml::element *bundle_el = nullptr;
  auto walk = [&](auto &self, const xml::element &node) -> void {
    if (bundle_el)
      return;
    if (node.name == "item")
      item_el = &node;
    if (node.name == "bundle" && node.attr("xmlns") == "urn:xmpp:omemo:2") {
      bundle_el = &node;
      return;
    }
    for (const auto &ch : node.children)
      self(self, ch);
  };
  walk(walk, *el);
  if (!bundle_el)
    return out;
  if (item_el) {
    const auto id_s = item_el->attr("id");
    (void)std::from_chars(id_s.data(), id_s.data() + id_s.size(), out.device_id);
  }
  if (const auto *ik = bundle_el->child("ik"))
    out.identity_key_b64 = ik->text;
  if (const auto *spk = bundle_el->child("spk")) {
    out.signed_prekey_b64 = spk->text;
    const auto sid_s = spk->attr("id");
    (void)std::from_chars(sid_s.data(), sid_s.data() + sid_s.size(), out.signed_prekey_id);
  }
  if (const auto *spks = bundle_el->child("spks"))
    out.signed_prekey_sig_b64 = spks->text;
  if (const auto *pks = bundle_el->child("prekeys")) {
    for (const auto &pk : pks->children) {
      if (pk.name == "pk" && !pk.text.empty()) {
        std::uint32_t pid = 0;
        const auto pid_s = pk.attr("id");
        (void)std::from_chars(pid_s.data(), pid_s.data() + pid_s.size(), pid);
        out.prekeys.emplace_back(pid, pk.text);
      }
    }
  }
  out.valid = (out.device_id > 0 && !out.identity_key_b64.empty() && !out.signed_prekey_b64.empty());
  return out;
}

// Encrypt once and wrap the 32-byte payload key for every recipient device across JIDs.
[[nodiscard]] inline std::optional<std::string> build_omemo_multi_recipient_stanza(
    std::string_view to_jid, std::string_view msg_id, std::uint32_t sender_device_id,
    std::span<const omemo_recipient_device> recipients, std::string_view plaintext_body,
    std::string_view msg_type = "chat") {
  if (recipients.empty())
    return std::nullopt;

  std::array<std::uint8_t, 32> msg_key{};
  std::array<std::uint8_t, 16> iv{};
  crypto::random_bytes(msg_key);
  crypto::random_bytes(iv);

  static constexpr std::array<std::uint8_t, 12> kMsgInfo = {'O', 'M', 'E', 'M', 'O', '_',
                                                            'M', 'S', 'G', '_', 'V', '2'};
  const auto okm = crypto::hkdf_sha256({}, msg_key, kMsgInfo, 64);
  std::array<std::uint8_t, 32> aes_key{};
  std::array<std::uint8_t, 32> mac_key{};
  std::copy_n(okm.begin(), 32, aes_key.begin());
  std::copy_n(okm.begin() + 32, 32, mac_key.begin());

  const std::span<const std::uint8_t> pt(
      reinterpret_cast<const std::uint8_t *>(plaintext_body.data()), plaintext_body.size());
  const auto ct = crypto::aes256_ctr_crypt(aes_key, iv, pt);
  const auto mac = crypto::hmac_sha256(mac_key, ct);
  crypto::secure_zero(aes_key);
  crypto::secure_zero(mac_key);

  std::map<std::string, std::vector<std::pair<std::uint32_t, std::string>>, std::less<>> by_jid;
  static constexpr std::array<std::uint8_t, 13> kWrapInfo = {'O', 'M', 'E', 'M', 'O', '_', 'W',
                                                             'R', 'A', 'P', '_', 'V', '2'};
  for (const auto &r : recipients) {
    const auto eph = crypto::generate_x25519_keypair();
    const auto shared = crypto::x25519_ecdh(eph.secret, r.pub_key);
    if (!shared)
      continue;
    const auto wokm = crypto::hkdf_sha256({}, *shared, kWrapInfo, 64);
    std::array<std::uint8_t, 32> wrapped{};
    for (std::size_t i = 0; i < 32; ++i)
      wrapped[i] = static_cast<std::uint8_t>(msg_key[i] ^ wokm[i]);
    const auto wmac =
        crypto::hmac_sha256(std::span<const std::uint8_t>(wokm.data() + 32, 32), wrapped);
    std::array<std::uint8_t, 80> blob{};
    std::copy_n(eph.public_key.begin(), 32, blob.begin());
    std::copy_n(wrapped.begin(), 32, blob.begin() + 32);
    std::copy_n(wmac.begin(), 16, blob.begin() + 64);
    by_jid[r.jid.empty() ? std::string(to_jid) : r.jid].emplace_back(
        r.device_id, crypto::base64_encode(blob, false));
  }
  crypto::secure_zero(msg_key);
  if (by_jid.empty())
    return std::nullopt;

  std::string out = "<message to='" + xml::escape_text(to_jid) + "' id='" +
                    xml::escape_text(msg_id) + "' type='" + xml::escape_text(msg_type) +
                    "'><encrypted xmlns='urn:xmpp:omemo:2'><header sid='" +
                    std::to_string(sender_device_id) + "'>";
  for (const auto &[rjid, devs] : by_jid) {
    out += "<keys jid='" + xml::escape_text(rjid) + "'>";
    for (const auto &[rid, kblob] : devs)
      out += "<key rid='" + std::to_string(rid) + "'>" + kblob + "</key>";
    out += "</keys>";
  }
  out += "<iv>" + crypto::base64_encode(iv, false) + "</iv><mac>" +
         crypto::base64_encode(mac, false) + "</mac></header><payload>" +
         crypto::base64_encode(ct, false) + "</payload></encrypted></message>";
  return out;
}

// ---------------------------------------------------------------------------
// Unified XMPP Stanza Ingestion into core::chat_store (incl. MAM/Carbons/OMEMO)
// ---------------------------------------------------------------------------

class xmpp_session {
 public:
  explicit xmpp_session(xmpp_config cfg) : cfg_(std::move(cfg)) {
    omemo_keypair_ = crypto::generate_x25519_keypair();
  }

  [[nodiscard]] const crypto::x25519_keypair &omemo_keypair() const noexcept {
    return omemo_keypair_;
  }
  [[nodiscard]] std::uint32_t device_id() const noexcept { return cfg_.omemo_device_id; }
  [[nodiscard]] stream_management_state &sm() noexcept { return sm_; }

  void register_peer_bundle(omemo_device_bundle bundle) {
    if (!bundle.valid || bundle.jid.empty())
      return;
    const auto pj = jid::parse(bundle.jid);
    const std::string bare = pj ? pj->bare() : bundle.jid;
    bundle.jid = bare;
    peer_bundles_[bare].insert_or_assign(bundle.device_id, std::move(bundle));
  }

  [[nodiscard]] std::vector<omemo_recipient_device> recipients_for_jid(
      std::string_view target_jid) const {
    std::vector<omemo_recipient_device> out;
    const auto pj = jid::parse(target_jid);
    const std::string bare = pj ? pj->bare() : std::string(target_jid);
    auto it = peer_bundles_.find(bare);
    if (it == peer_bundles_.end())
      return out;
    for (const auto &[did, b] : it->second) {
      const auto pub = crypto::base64_decode(b.signed_prekey_b64);
      if (!pub || pub->size() != 32u)
        continue;
      omemo_recipient_device rec;
      rec.jid = bare;
      rec.device_id = did;
      std::copy_n(pub->data(), 32, rec.pub_key.begin());
      out.push_back(std::move(rec));
    }
    return out;
  }

  [[nodiscard]] std::size_t peer_bundle_count() const noexcept {
    std::size_t total = 0;
    for (const auto &[_, m] : peer_bundles_)
      total += m.size();
    return total;
  }

  void track_outbound(std::string stanza_xml) {
    sm_.on_outbound_stanza();
    unacked_.push_back({sm_.outbound_sent, std::move(stanza_xml)});
  }

  void handle_sm_ack(std::uint32_t h) {
    sm_.on_server_ack(h);
    std::erase_if(unacked_, [&](const auto &p) { return p.first <= h; });
  }

  [[nodiscard]] std::size_t pending_replay_count() const noexcept { return unacked_.size(); }
  [[nodiscard]] const std::string &last_mam_first_id() const noexcept { return last_mam_first_; }
  [[nodiscard]] const std::string &last_mam_last_id() const noexcept { return last_mam_last_; }
  [[nodiscard]] bool mam_complete() const noexcept { return mam_complete_; }
  [[nodiscard]] bool carbons_enabled() const noexcept { return carbons_enabled_; }
  void set_carbons_enabled(bool enabled) noexcept { carbons_enabled_ = enabled; }
  [[nodiscard]] std::uint64_t sm_ack_requests_received() const noexcept {
    return sm_ack_requests_received_;
  }
  [[nodiscard]] std::uint64_t moderated_count() const noexcept { return moderated_count_; }
  [[nodiscard]] const std::map<std::string, std::string, std::less<>> &occupant_nicks()
      const noexcept {
    return occupant_nicks_;
  }
  [[nodiscard]] const std::map<std::string, std::vector<std::string>, std::less<>> &fastenings()
      const noexcept {
    return fastenings_;
  }

  // XEP-0198 Stream Management replay: drop acked stanzas and return remaining XML stanzas in order.
  [[nodiscard]] std::vector<std::string> replay_unacked_stanzas(std::uint32_t server_acked_h) {
    handle_sm_ack(server_acked_h);
    std::vector<std::string> out;
    out.reserve(unacked_.size());
    for (const auto &[_, stanza] : unacked_)
      out.push_back(stanza);
    return out;
  }

  // Parse one XML stanza (message, MAM result, carbon, SM ack) and apply to chat_store.
  bool ingest_xml(std::string_view stanza_xml, core::chat_store &store, core::moment now_ms = 0) {
    const auto el = xml::parse(stanza_xml);
    if (!el)
      return false;

    if (el->name == "a" && el->attr("xmlns") == "urn:xmpp:sm:3") {
      std::uint32_t h = 0;
      const auto hs = el->attr("h");
      auto [ptr, ec] = std::from_chars(hs.data(), hs.data() + hs.size(), h);
      if (ec == std::errc{})
        handle_sm_ack(h);
      return true;
    }

    if (el->name == "enabled" && el->attr("xmlns") == "urn:xmpp:sm:3") {
      sm_.enabled = true;
      sm_.resume_id = std::string(el->attr("id"));
      sm_.inbound_handled = 0;
      sm_.outbound_sent = 0;
      sm_.outbound_acked = 0;
      return true;
    }

    if (el->name == "resumed" && el->attr("xmlns") == "urn:xmpp:sm:3") {
      sm_.enabled = true;
      if (!el->attr("previd").empty())
        sm_.resume_id = std::string(el->attr("previd"));
      std::uint32_t h = 0;
      const auto hs = el->attr("h");
      auto [ptr, ec] = std::from_chars(hs.data(), hs.data() + hs.size(), h);
      if (ec == std::errc{})
        handle_sm_ack(h);
      return true;
    }

    if (el->name == "r" && el->attr("xmlns") == "urn:xmpp:sm:3") {
      ++sm_ack_requests_received_;
      return true;
    }

    // Ingest XEP-0384 OMEMO 2 PEP device bundles & XEP-0313 MAM <fin> RSM cursors from <iq type='result'>.
    if (el->name == "iq" && el->attr("type") == "result") {
      if (const auto *fin = el->child("fin"); fin && fin->attr("xmlns") == "urn:xmpp:mam:2") {
        mam_complete_ = (fin->attr("complete") == "true");
        if (const auto *rsm = fin->child("set")) {
          if (const auto *f = rsm->child("first"))
            last_mam_first_ = f->text;
          if (const auto *l = rsm->child("last"))
            last_mam_last_ = l->text;
        }
        return true;
      }
      auto bundle = parse_omemo_bundle_xml(stanza_xml);
      if (bundle.valid) {
        register_peer_bundle(std::move(bundle));
        return true;
      }
      return false;
    }

    // Unwrap XEP-0313 MAM <message><result xmlns='urn:xmpp:mam:2'><forwarded><message>...
    // and XEP-0280 Carbon <message><received|sent xmlns='urn:xmpp:carbons:2'><forwarded><message>...
    const xml::element *target_msg = &(*el);
    if (el->name == "message") {
      if (const auto *res = el->child("result"); res && res->attr("xmlns") == "urn:xmpp:mam:2") {
        if (const auto *fwd = res->child("forwarded")) {
          if (const auto *inner = fwd->child("message"))
            target_msg = inner;
        }
      } else {
        for (const auto &c : el->children) {
          if ((c.name == "received" || c.name == "sent") &&
              c.attr("xmlns") == "urn:xmpp:carbons:2") {
            if (const auto *fwd = c.child("forwarded")) {
              if (const auto *inner = fwd->child("message")) {
                target_msg = inner;
                break;
              }
            }
          }
        }
      }
    }

    // XEP-0085 Chat State Notifications (composing / paused / active / inactive / gone)
    if (target_msg->name == "message") {
      std::string_view chatstate;
      for (const auto &ch : target_msg->children) {
        if (ch.attr("xmlns") == "http://jabber.org/protocol/chatstates") {
          chatstate = ch.name;
          break;
        }
      }
      if (!chatstate.empty()) {
        const auto fj = jid::parse(target_msg->attr("from"));
        const std::string fbare = fj ? fj->bare() : std::string(target_msg->attr("from"));
        if (!fbare.empty() && fbare != cfg_.bare_jid) {
          const std::string rid = "xmpp:" + fbare;
          if (!store.find_room(rid)) {
            core::room_summary rs;
            rs.id = core::room_id{rid};
            rs.account = cfg_.account;
            rs.protocol = core::protocol_kind::xmpp;
            rs.kind = target_msg->attr("type") == "groupchat" ? core::room_kind::xmpp_muc
                                                              : core::room_kind::direct;
            rs.name = fbare;
            store.rooms.push_back(std::move(rs));
          }
          if (auto *rs = store.find_room(rid)) {
            if (chatstate == "composing") {
              if (std::ranges::find(rs->typing_users, fbare) == rs->typing_users.end())
                rs->typing_users.push_back(fbare);
            } else {
              std::erase(rs->typing_users, fbare);
            }
          }
          if (!target_msg->child("body") && !target_msg->child("encrypted"))
            return true;
        }
      }
    }

    auto parsed = parse_message_stanza(*target_msg);
    if (!parsed)
      return false;
    sm_.on_inbound_stanza();

    const auto from_j = jid::parse(parsed->from);
    const auto to_j = jid::parse(parsed->to);
    const std::string from_bare = from_j ? from_j->bare() : parsed->from;
    const std::string to_bare = to_j ? to_j->bare() : parsed->to;
    const bool outgoing = (from_bare == cfg_.bare_jid);
    const std::string peer = (parsed->type == "groupchat" || !outgoing) ? from_bare : to_bare;
    const std::string room_id = "xmpp:" + peer;

    if (!store.find_room(room_id)) {
      core::room_summary rs;
      rs.id = core::room_id{room_id};
      rs.account = cfg_.account;
      rs.protocol = core::protocol_kind::xmpp;
      rs.kind = parsed->type == "groupchat" ? core::room_kind::xmpp_muc : core::room_kind::direct;
      rs.name = peer;
      store.rooms.push_back(std::move(rs));
    }

    // XEP-0421 Anonymous Occupant ID tracking
    if (parsed->occupant_id && !parsed->occupant_id->empty()) {
      const std::string nick =
          (from_j && !from_j->resource.empty()) ? from_j->resource : from_bare;
      occupant_nicks_.insert_or_assign(*parsed->occupant_id, nick);
    }

    // XEP-0425 Message Moderation (takes precedence over plain retraction)
    if (parsed->moderated_id) {
      if (auto it = store.timelines.find(room_id); it != store.timelines.end()) {
        for (auto &ev : it->second) {
          if (ev.id.value == *parsed->moderated_id) {
            ev.kind = core::message_kind::redacted;
            ev.body = "[Moderated" +
                      (parsed->moderated_by.empty() ? std::string{} : (" by " + parsed->moderated_by)) +
                      (parsed->moderated_reason.empty() ? std::string{}
                                                        : (": " + parsed->moderated_reason)) +
                      "]";
            ++moderated_count_;
          }
        }
      }
      return true;
    }

    // XEP-0422 Message Fastening tracking
    if (parsed->fasten_to_id && !parsed->fasten_to_id->empty()) {
      fastenings_[*parsed->fasten_to_id].push_back(parsed->id.empty() ? from_bare : parsed->id);
      if (parsed->body.empty() && !parsed->omemo_encrypted)
        return true;
    }

    // XEP-0424 Retraction
    if (parsed->retract_id) {
      if (auto it = store.timelines.find(room_id); it != store.timelines.end()) {
        for (auto &ev : it->second) {
          if (ev.id.value == *parsed->retract_id) {
            ev.kind = core::message_kind::redacted;
            ev.body = "Message redacted";
          }
        }
      }
      return true;
    }

    // XEP-0308 Last Message Correction
    if (parsed->replaces_id) {
      if (auto it = store.timelines.find(room_id); it != store.timelines.end()) {
        for (auto &ev : it->second) {
          if (ev.id.value == *parsed->replaces_id) {
            ev.edit_history.push_back({ev.id, ev.body, ev.origin_server_ts});
            ev.body = parsed->body;
            return true;
          }
        }
      }
    }

    // XEP-0444 Reactions
    if (parsed->reaction_to && !parsed->reactions.empty()) {
      if (auto it = store.timelines.find(room_id); it != store.timelines.end()) {
        for (auto &ev : it->second) {
          if (ev.id.value == *parsed->reaction_to) {
            for (const auto &rk : parsed->reactions) {
              ev.reactions.push_back({rk, {core::user_id{from_bare}}, outgoing});
            }
            return true;
          }
        }
      }
    }

    // XEP-0384 OMEMO decryption when encrypted element is present
    std::string final_body = parsed->body;
    bool encrypted = parsed->omemo_encrypted;
    if (encrypted) {
      if (auto plain = decrypt_omemo_stanza(*target_msg, cfg_.omemo_device_id, omemo_keypair_.secret)) {
        final_body = std::move(*plain);
        if (auto *r = store.find_room(room_id))
          r->encryption = core::encryption_state::verified;
      } else if (final_body.empty()) {
        final_body = "[OMEMO encrypted message]";
      }
    }

    core::timeline_event ev;
    ev.id = core::event_id{parsed->id.empty() ? ("xmpp-" + std::to_string(next_seq_++)) : parsed->id};
    ev.room = core::room_id{room_id};
    ev.sender = core::user_id{from_bare};
    ev.sender_display_name = (parsed->type == "groupchat" && from_j && !from_j->resource.empty())
                                 ? from_j->resource
                                 : from_bare;
    ev.body = std::move(final_body);
    ev.origin_server_ts = now_ms;
    ev.outgoing = outgoing;
    ev.encrypted = encrypted;
    ev.delivery = core::delivery_state::synced;
    if (parsed->reply_to_id)
      ev.reply_to = core::event_id{*parsed->reply_to_id};
    store.append_event(std::move(ev));
    return true;
  }

 private:
  xmpp_config cfg_;
  crypto::x25519_keypair omemo_keypair_{};
  stream_management_state sm_{};
  std::vector<std::pair<std::uint32_t, std::string>> unacked_;
  std::map<std::string, std::map<std::uint32_t, omemo_device_bundle>, std::less<>> peer_bundles_;
  std::string last_mam_first_;
  std::string last_mam_last_;
  bool mam_complete_ = false;
  bool carbons_enabled_ = false;
  std::uint64_t next_seq_ = 1;
  std::uint64_t sm_ack_requests_received_ = 0;
  std::uint64_t moderated_count_ = 0;
  std::map<std::string, std::string, std::less<>> occupant_nicks_;
  std::map<std::string, std::vector<std::string>, std::less<>> fastenings_;
};

// ---------------------------------------------------------------------------
// Milestone 123: Pure C++26 XEP-0420 SCE + XEP-0384 OMEMO 2 Stateful Double
//                Ratchet (X3DH + Ed25519 SPK + Skipped Keys) + BTBV Trust Store
// ---------------------------------------------------------------------------

struct sce_envelope {
  std::string body;
  std::string from_jid;
  std::string to_jid;
  std::string timestamp_iso;
  std::size_t rpad_bytes = 0;
};

[[nodiscard]] inline std::string build_sce_envelope_xml(
    std::string_view body, std::string_view from_bare_jid, std::string_view to_bare_jid,
    std::string_view timestamp_iso = "2026-12-26T12:00:00Z", std::size_t rpad_len = 16) {
  std::vector<std::uint8_t> pad(std::clamp<std::size_t>(rpad_len, 8u, 128u));
  crypto::random_bytes(pad);
  const std::string rpad_b64 = crypto::base64_encode(pad, false);
  return "<envelope xmlns='urn:xmpp:sce:1'><content><body xmlns='jabber:client'>" +
         xml::escape_text(body) + "</body></content><rpad>" + rpad_b64 + "</rpad><from jid='" +
         xml::escape_text(from_bare_jid) + "'/><to jid='" + xml::escape_text(to_bare_jid) +
         "'/><time stamp='" + xml::escape_text(timestamp_iso) + "'/></envelope>";
}

[[nodiscard]] inline std::optional<sce_envelope> parse_and_verify_sce_envelope(
    std::string_view xml_str, std::string_view expected_from_bare = {},
    std::string_view expected_to_bare = {}) {
  const auto root = xml::parse(xml_str);
  if (!root || root->name != "envelope" || root->attr("xmlns") != "urn:xmpp:sce:1")
    return std::nullopt;
  const auto *content = root->child("content");
  if (!content)
    return std::nullopt;
  const auto *body_el = content->child("body");
  if (!body_el)
    return std::nullopt;
  const auto *from_el = root->child("from");
  const auto *to_el = root->child("to");
  if (!from_el || !to_el)
    return std::nullopt;

  sce_envelope out;
  out.body = body_el->text;
  out.from_jid = std::string(from_el->attr("jid"));
  out.to_jid = std::string(to_el->attr("jid"));
  if (const auto *time_el = root->child("time"))
    out.timestamp_iso = std::string(time_el->attr("stamp"));
  if (const auto *rpad_el = root->child("rpad"))
    out.rpad_bytes = rpad_el->text.size();

  // XEP-0420 Section 4.2: Affix anti-spoofing / surreptitious forwarding verification.
  if (!expected_from_bare.empty() && out.from_jid != expected_from_bare)
    return std::nullopt;
  if (!expected_to_bare.empty() && out.to_jid != expected_to_bare)
    return std::nullopt;
  return out;
}

struct omemo2_public_bundle {
  std::string bare_jid;
  std::uint32_t device_id = 0;
  crypto::key32 ik_sign_pub{};
  crypto::key32 ik_dh_pub{};
  std::uint32_t spk_id = 1;
  crypto::key32 spk_pub{};
  crypto::sig64 spk_sig{};
  std::uint32_t opk_id = 0;
  std::optional<crypto::key32> opk_pub;

  [[nodiscard]] std::string fingerprint_hex() const {
    std::array<std::uint8_t, 64> raw{};
    std::copy(ik_sign_pub.begin(), ik_sign_pub.end(), raw.begin());
    std::copy(ik_dh_pub.begin(), ik_dh_pub.end(), raw.begin() + 32);
    const auto dig = crypto::sha256(raw);
    return crypto::to_hex(dig);
  }
};

struct omemo2_identity {
  std::string bare_jid;
  std::uint32_t device_id = 1337;
  crypto::ed25519_keypair ik_sign{};
  crypto::x25519_keypair ik_dh{};
  std::uint32_t spk_id = 1;
  crypto::x25519_keypair spk{};
  crypto::sig64 spk_sig{};
  std::map<std::uint32_t, crypto::x25519_keypair> opks;

  [[nodiscard]] static omemo2_identity generate(std::string jid, std::uint32_t dev_id = 1337,
                                                std::size_t opk_count = 8) {
    omemo2_identity id;
    id.bare_jid = std::move(jid);
    id.device_id = dev_id;
    id.ik_sign = crypto::generate_ed25519_keypair();
    id.ik_dh = crypto::generate_x25519_keypair();
    id.spk_id = 1;
    id.spk = crypto::generate_x25519_keypair();
    id.spk_sig = crypto::ed25519_sign(id.ik_sign.seed, id.spk.public_key);
    for (std::uint32_t i = 1; i <= static_cast<std::uint32_t>(opk_count); ++i)
      id.opks.insert_or_assign(i, crypto::generate_x25519_keypair());
    return id;
  }

  [[nodiscard]] omemo2_public_bundle public_bundle(std::uint32_t pick_opk_id = 1) const {
    omemo2_public_bundle b;
    b.bare_jid = bare_jid;
    b.device_id = device_id;
    b.ik_sign_pub = ik_sign.public_key;
    b.ik_dh_pub = ik_dh.public_key;
    b.spk_id = spk_id;
    b.spk_pub = spk.public_key;
    b.spk_sig = spk_sig;
    if (const auto it = opks.find(pick_opk_id); it != opks.end()) {
      b.opk_id = it->first;
      b.opk_pub = it->second.public_key;
    } else if (!opks.empty()) {
      b.opk_id = opks.begin()->first;
      b.opk_pub = opks.begin()->second.public_key;
    }
    return b;
  }

  [[nodiscard]] std::string fingerprint_hex() const { return public_bundle().fingerprint_hex(); }
};

[[nodiscard]] inline bool verify_omemo2_bundle(const omemo2_public_bundle &b) noexcept {
  return crypto::ed25519_verify(b.ik_sign_pub, b.spk_pub, b.spk_sig);
}

struct omemo2_ratchet_message {
  crypto::key32 dh_pub{};
  std::uint32_t n = 0;
  std::uint32_t pn = 0;
  bool is_prekey = false;
  std::uint32_t used_opk_id = 0;
  crypto::key32 initiator_ik_pub{};
  crypto::key32 initiator_ek_pub{};
  crypto::byte_vec ciphertext;
  std::array<std::uint8_t, 16> mac{};
};

namespace detail {

inline std::pair<crypto::key32, crypto::key32> omemo2_kdf_rk(
    const crypto::key32 &rk, const crypto::key32 &dh_out) {
  static constexpr std::array<std::uint8_t, 15> kInfo = {'O', 'M', 'E', 'M', 'O', '2', '_', 'R',
                                                         'A', 'T', 'C', 'H', 'E', 'T', '1'};
  const auto okm = crypto::hkdf_sha256(rk, dh_out, kInfo, 64);
  crypto::key32 new_rk{};
  crypto::key32 new_ck{};
  std::copy_n(okm.begin(), 32, new_rk.begin());
  std::copy_n(okm.begin() + 32, 32, new_ck.begin());
  return {new_rk, new_ck};
}

inline std::pair<crypto::key32, crypto::key32> omemo2_kdf_ck(const crypto::key32 &ck) {
  static constexpr std::array<std::uint8_t, 1> kMsgConst = {0x01u};
  static constexpr std::array<std::uint8_t, 1> kNextConst = {0x02u};
  const auto mk_dig = crypto::hmac_sha256(ck, kMsgConst);
  const auto nk_dig = crypto::hmac_sha256(ck, kNextConst);
  crypto::key32 mk{};
  crypto::key32 nk{};
  std::copy_n(mk_dig.begin(), 32, mk.begin());
  std::copy_n(nk_dig.begin(), 32, nk.begin());
  return {nk, mk};
}

inline void omemo2_xor_ctr(const crypto::key32 &mk, std::span<const std::uint8_t> nonce,
                           std::span<std::uint8_t> buf) {
  std::uint32_t ctr = 0;
  for (std::size_t off = 0; off < buf.size(); off += 32u, ++ctr) {
    crypto::sha256_hasher h;
    h.update(mk);
    h.update(nonce);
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

inline std::array<std::uint8_t, 16> omemo2_compute_mac(
    const crypto::key32 &mk, const crypto::key32 &dh_pub, std::uint32_t n, std::uint32_t pn,
    std::span<const std::uint8_t> ct) {
  crypto::byte_vec ad;
  ad.reserve(32u + 8u + ct.size());
  ad.insert(ad.end(), dh_pub.begin(), dh_pub.end());
  for (int s = 24; s >= 0; s -= 8)
    ad.push_back(static_cast<std::uint8_t>((n >> s) & 0xFFu));
  for (int s = 24; s >= 0; s -= 8)
    ad.push_back(static_cast<std::uint8_t>((pn >> s) & 0xFFu));
  ad.insert(ad.end(), ct.begin(), ct.end());
  const auto full = crypto::hmac_sha256(mk, ad);
  std::array<std::uint8_t, 16> tag{};
  std::copy_n(full.begin(), 16, tag.begin());
  return tag;
}

}  // namespace detail

// Full XEP-0384 OMEMO 2 Stateful Double Ratchet session with X3DH handshake, DH ratchet steps,
// out-of-order skipped message keys, replay defense, and XEP-0420 SCE envelope binding.
class omemo2_ratchet_session {
 public:
  [[nodiscard]] static std::optional<omemo2_ratchet_session> initiate_x3dh(
      const omemo2_identity &self, const omemo2_public_bundle &remote) {
    if (!verify_omemo2_bundle(remote))
      return std::nullopt;
    const auto ek = crypto::generate_x25519_keypair();
    const auto dh1 = crypto::x25519_ecdh(self.ik_dh.secret, remote.spk_pub);
    const auto dh2 = crypto::x25519_ecdh(ek.secret, remote.ik_dh_pub);
    const auto dh3 = crypto::x25519_ecdh(ek.secret, remote.spk_pub);
    if (!dh1 || !dh2 || !dh3)
      return std::nullopt;

    crypto::byte_vec ikm;
    ikm.reserve(128);
    ikm.insert(ikm.end(), dh1->begin(), dh1->end());
    ikm.insert(ikm.end(), dh2->begin(), dh2->end());
    ikm.insert(ikm.end(), dh3->begin(), dh3->end());
    std::uint32_t opk_used = 0;
    if (remote.opk_pub) {
      const auto dh4 = crypto::x25519_ecdh(ek.secret, *remote.opk_pub);
      if (!dh4)
        return std::nullopt;
      ikm.insert(ikm.end(), dh4->begin(), dh4->end());
      opk_used = remote.opk_id;
    }

    static constexpr std::array<std::uint8_t, 14> kSalt = {'O', 'M', 'E', 'M', 'O', '2', '_',
                                                           'X', '3', 'D', 'H', '_', 'V', '1'};
    static constexpr std::array<std::uint8_t, 4> kInfo = {'r', 'o', 'o', 't'};
    const auto sk_vec = crypto::hkdf_sha256(kSalt, ikm, kInfo, 32);

    omemo2_ratchet_session sess;
    sess.peer_jid_ = remote.bare_jid;
    sess.peer_device_id_ = remote.device_id;
    sess.dh_self_ = crypto::generate_x25519_keypair();
    sess.dh_remote_ = remote.spk_pub;
    sess.has_remote_dh_ = true;

    crypto::key32 sk{};
    std::copy_n(sk_vec.begin(), 32, sk.begin());
    const auto dh_step = crypto::x25519_ecdh(sess.dh_self_.secret, sess.dh_remote_);
    if (!dh_step)
      return std::nullopt;
    const auto [rk, ck_s] = detail::omemo2_kdf_rk(sk, *dh_step);
    sess.root_key_ = rk;
    sess.send_chain_key_ = ck_s;
    sess.has_send_chain_ = true;
    sess.pending_prekey_ = true;
    sess.prekey_ik_pub_ = self.ik_dh.public_key;
    sess.prekey_ek_pub_ = ek.public_key;
    sess.prekey_opk_id_ = opk_used;
    return sess;
  }

  [[nodiscard]] static std::optional<omemo2_ratchet_session> respond_x3dh(
      const omemo2_identity &self, std::string peer_jid, std::uint32_t peer_dev_id,
      const crypto::key32 &remote_ik_pub, const crypto::key32 &remote_ek_pub,
      std::uint32_t used_opk_id = 0) {
    const auto dh1 = crypto::x25519_ecdh(self.spk.secret, remote_ik_pub);
    const auto dh2 = crypto::x25519_ecdh(self.ik_dh.secret, remote_ek_pub);
    const auto dh3 = crypto::x25519_ecdh(self.spk.secret, remote_ek_pub);
    if (!dh1 || !dh2 || !dh3)
      return std::nullopt;

    crypto::byte_vec ikm;
    ikm.reserve(128);
    ikm.insert(ikm.end(), dh1->begin(), dh1->end());
    ikm.insert(ikm.end(), dh2->begin(), dh2->end());
    ikm.insert(ikm.end(), dh3->begin(), dh3->end());
    if (used_opk_id != 0) {
      const auto it = self.opks.find(used_opk_id);
      if (it == self.opks.end())
        return std::nullopt;
      const auto dh4 = crypto::x25519_ecdh(it->second.secret, remote_ek_pub);
      if (!dh4)
        return std::nullopt;
      ikm.insert(ikm.end(), dh4->begin(), dh4->end());
    }

    static constexpr std::array<std::uint8_t, 14> kSalt = {'O', 'M', 'E', 'M', 'O', '2', '_',
                                                           'X', '3', 'D', 'H', '_', 'V', '1'};
    static constexpr std::array<std::uint8_t, 4> kInfo = {'r', 'o', 'o', 't'};
    const auto sk_vec = crypto::hkdf_sha256(kSalt, ikm, kInfo, 32);

    omemo2_ratchet_session sess;
    sess.peer_jid_ = std::move(peer_jid);
    sess.peer_device_id_ = peer_dev_id;
    std::copy_n(sk_vec.begin(), 32, sess.root_key_.begin());
    sess.dh_self_ = self.spk;
    sess.has_remote_dh_ = false;
    sess.has_send_chain_ = false;
    return sess;
  }

  [[nodiscard]] std::optional<omemo2_ratchet_message> encrypt(std::string_view plaintext) {
    if (!has_send_chain_)
      return std::nullopt;
    const auto [next_ck, mk] = detail::omemo2_kdf_ck(send_chain_key_);
    send_chain_key_ = next_ck;

    omemo2_ratchet_message msg;
    msg.dh_pub = dh_self_.public_key;
    msg.n = ns_++;
    msg.pn = pn_;
    if (pending_prekey_) {
      msg.is_prekey = true;
      msg.initiator_ik_pub = prekey_ik_pub_;
      msg.initiator_ek_pub = prekey_ek_pub_;
      msg.used_opk_id = prekey_opk_id_;
      pending_prekey_ = false;
    }

    msg.ciphertext.assign(reinterpret_cast<const std::uint8_t *>(plaintext.data()),
                          reinterpret_cast<const std::uint8_t *>(plaintext.data() + plaintext.size()));
    std::array<std::uint8_t, 8> nonce{};
    for (int i = 0; i < 4; ++i)
      nonce[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>((msg.n >> (24 - i * 8)) & 0xFFu);
    for (int i = 0; i < 4; ++i)
      nonce[static_cast<std::size_t>(4 + i)] = static_cast<std::uint8_t>((msg.pn >> (24 - i * 8)) & 0xFFu);
    detail::omemo2_xor_ctr(mk, nonce, msg.ciphertext);
    msg.mac = detail::omemo2_compute_mac(mk, msg.dh_pub, msg.n, msg.pn, msg.ciphertext);
    ++messages_sent_;
    return msg;
  }

  [[nodiscard]] std::optional<std::string> decrypt(const omemo2_ratchet_message &msg) {
    // 1. Check skipped out-of-order message keys first (one-time use for forward secrecy & replay defense).
    const std::string skip_key = crypto::to_hex(msg.dh_pub) + ":" + std::to_string(msg.n);
    if (const auto it = skipped_keys_.find(skip_key); it != skipped_keys_.end()) {
      const crypto::key32 mk = it->second;
      const auto expected = detail::omemo2_compute_mac(mk, msg.dh_pub, msg.n, msg.pn, msg.ciphertext);
      if (!crypto::constant_time_equal(expected, msg.mac))
        return std::nullopt;
      skipped_keys_.erase(it);
      return decrypt_with_mk(mk, msg);
    }

    // 2. If peer rotated their DH ratchet public key, perform DH ratchet step.
    if (!has_remote_dh_ || msg.dh_pub != dh_remote_) {
      if (has_recv_chain_) {
        if (!skip_recv_keys_until(msg.pn))
          return std::nullopt;
      }
      if (!dh_ratchet_step(msg.dh_pub))
        return std::nullopt;
    }

    if (!has_recv_chain_ || msg.n < nr_)
      return std::nullopt;  // Replay or expired message number

    if (!skip_recv_keys_until(msg.n))
      return std::nullopt;

    const auto [next_ck, mk] = detail::omemo2_kdf_ck(recv_chain_key_);
    const auto expected = detail::omemo2_compute_mac(mk, msg.dh_pub, msg.n, msg.pn, msg.ciphertext);
    if (!crypto::constant_time_equal(expected, msg.mac))
      return std::nullopt;

    recv_chain_key_ = next_ck;
    ++nr_;
    ++messages_received_;
    return decrypt_with_mk(mk, msg);
  }

  // Wrap plaintext into XEP-0420 SCE XML, Double-Ratchet encrypt it, and emit an XEP-0384 OMEMO 2 stanza.
  [[nodiscard]] std::optional<std::string> encrypt_sce_stanza(
      std::string_view from_bare, std::string_view to_bare, std::uint32_t self_device_id,
      std::string_view msg_id, std::string_view body,
      std::string_view timestamp_iso = "2026-12-26T12:00:00Z") {
    const std::string sce = build_sce_envelope_xml(body, from_bare, to_bare, timestamp_iso, 16);
    const auto enc = encrypt(sce);
    if (!enc)
      return std::nullopt;

    std::string out = "<message from='" + xml::escape_text(from_bare) + "' to='" +
                      xml::escape_text(to_bare) + "' id='" + xml::escape_text(msg_id) +
                      "' type='chat'><encrypted xmlns='urn:xmpp:omemo:2' ratchet='2'>"
                      "<header sid='" + std::to_string(self_device_id) + "' dh='" +
                      crypto::base64_encode(enc->dh_pub, true) + "' n='" +
                      std::to_string(enc->n) + "' pn='" + std::to_string(enc->pn) + "' mac='" +
                      crypto::base64_encode(enc->mac, true) + "'";
    if (enc->is_prekey) {
      out += " prekey='true' opk='" + std::to_string(enc->used_opk_id) + "' ik='" +
             crypto::base64_encode(enc->initiator_ik_pub, true) + "' ek='" +
             crypto::base64_encode(enc->initiator_ek_pub, true) + "'";
    }
    out += "><keys jid='" + xml::escape_text(to_bare) + "'><key rid='" +
           std::to_string(peer_device_id_) + "'>" + crypto::base64_encode(enc->dh_pub, true) +
           "</key></keys></header><payload>" + crypto::base64_encode(enc->ciphertext, true) +
           "</payload></encrypted></message>";
    return out;
  }

  [[nodiscard]] std::optional<sce_envelope> decrypt_sce_stanza(
      std::string_view stanza_xml, std::string_view expected_from_bare = {},
      std::string_view expected_to_bare = {}) {
    const auto root = xml::parse(stanza_xml);
    if (!root)
      return std::nullopt;
    const auto *enc_el = root->child("encrypted");
    if (!enc_el || enc_el->attr("xmlns") != "urn:xmpp:omemo:2")
      return std::nullopt;
    const auto *hdr = enc_el->child("header");
    const auto *pay = enc_el->child("payload");
    if (!hdr || !pay)
      return std::nullopt;

    const auto dh_b = crypto::base64_decode(hdr->attr("dh"));
    const auto mac_b = crypto::base64_decode(hdr->attr("mac"));
    const auto ct_b = crypto::base64_decode(pay->text);
    if (!dh_b || dh_b->size() != 32u || !mac_b || mac_b->size() != 16u || !ct_b)
      return std::nullopt;

    omemo2_ratchet_message msg;
    std::copy_n(dh_b->begin(), 32, msg.dh_pub.begin());
    std::copy_n(mac_b->begin(), 16, msg.mac.begin());
    msg.ciphertext = *ct_b;
    const std::string_view n_s = hdr->attr("n");
    const std::string_view pn_s = hdr->attr("pn");
    (void)std::from_chars(n_s.data(), n_s.data() + n_s.size(), msg.n);
    (void)std::from_chars(pn_s.data(), pn_s.data() + pn_s.size(), msg.pn);

    const auto plain = decrypt(msg);
    if (!plain)
      return std::nullopt;
    const std::string_view from_check =
        expected_from_bare.empty() ? root->attr("from") : expected_from_bare;
    const std::string_view to_check =
        expected_to_bare.empty() ? root->attr("to") : expected_to_bare;
    return parse_and_verify_sce_envelope(*plain, from_check, to_check);
  }

  [[nodiscard]] std::uint32_t dh_ratchet_steps() const noexcept { return dh_ratchet_steps_; }
  [[nodiscard]] std::uint32_t messages_sent() const noexcept { return messages_sent_; }
  [[nodiscard]] std::uint32_t messages_received() const noexcept { return messages_received_; }
  [[nodiscard]] std::size_t skipped_key_count() const noexcept { return skipped_keys_.size(); }
  [[nodiscard]] const std::string &peer_jid() const noexcept { return peer_jid_; }
  [[nodiscard]] std::uint32_t peer_device_id() const noexcept { return peer_device_id_; }

 private:
  static constexpr std::size_t kMaxSkippedKeys = 64;

  [[nodiscard]] std::string decrypt_with_mk(const crypto::key32 &mk,
                                            const omemo2_ratchet_message &msg) const {
    crypto::byte_vec plain = msg.ciphertext;
    std::array<std::uint8_t, 8> nonce{};
    for (int i = 0; i < 4; ++i)
      nonce[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>((msg.n >> (24 - i * 8)) & 0xFFu);
    for (int i = 0; i < 4; ++i)
      nonce[static_cast<std::size_t>(4 + i)] = static_cast<std::uint8_t>((msg.pn >> (24 - i * 8)) & 0xFFu);
    detail::omemo2_xor_ctr(mk, nonce, plain);
    return std::string(plain.begin(), plain.end());
  }

  bool skip_recv_keys_until(std::uint32_t target_n) {
    if (target_n < nr_)
      return true;
    if (static_cast<std::size_t>(target_n - nr_) > kMaxSkippedKeys)
      return false;
    const std::string dh_hex = crypto::to_hex(dh_remote_);
    while (nr_ < target_n) {
      const auto [next_ck, mk] = detail::omemo2_kdf_ck(recv_chain_key_);
      recv_chain_key_ = next_ck;
      if (skipped_keys_.size() >= kMaxSkippedKeys)
        skipped_keys_.erase(skipped_keys_.begin());
      skipped_keys_.insert_or_assign(dh_hex + ":" + std::to_string(nr_), mk);
      ++nr_;
    }
    return true;
  }

  bool dh_ratchet_step(const crypto::key32 &new_remote_pub) {
    pn_ = ns_;
    ns_ = 0;
    nr_ = 0;
    dh_remote_ = new_remote_pub;
    has_remote_dh_ = true;

    const auto dh_recv = crypto::x25519_ecdh(dh_self_.secret, dh_remote_);
    if (!dh_recv)
      return false;
    const auto [rk1, ck_r] = detail::omemo2_kdf_rk(root_key_, *dh_recv);
    root_key_ = rk1;
    recv_chain_key_ = ck_r;
    has_recv_chain_ = true;

    dh_self_ = crypto::generate_x25519_keypair();
    const auto dh_send = crypto::x25519_ecdh(dh_self_.secret, dh_remote_);
    if (!dh_send)
      return false;
    const auto [rk2, ck_s] = detail::omemo2_kdf_rk(root_key_, *dh_send);
    root_key_ = rk2;
    send_chain_key_ = ck_s;
    has_send_chain_ = true;
    ++dh_ratchet_steps_;
    return true;
  }

  std::string peer_jid_;
  std::uint32_t peer_device_id_ = 0;
  crypto::key32 root_key_{};
  crypto::key32 send_chain_key_{};
  crypto::key32 recv_chain_key_{};
  crypto::x25519_keypair dh_self_{};
  crypto::key32 dh_remote_{};
  bool has_remote_dh_ = false;
  bool has_send_chain_ = false;
  bool has_recv_chain_ = false;
  std::uint32_t ns_ = 0;
  std::uint32_t nr_ = 0;
  std::uint32_t pn_ = 0;
  bool pending_prekey_ = false;
  crypto::key32 prekey_ik_pub_{};
  crypto::key32 prekey_ek_pub_{};
  std::uint32_t prekey_opk_id_ = 0;
  std::uint32_t dh_ratchet_steps_ = 0;
  std::uint32_t messages_sent_ = 0;
  std::uint32_t messages_received_ = 0;
  std::map<std::string, crypto::key32, std::less<>> skipped_keys_;
};

// XEP-0384 OMEMO 2 BTBV (Blind Trust Before Verification) / TOFU Trust Store.
enum class omemo2_trust_level : std::uint8_t {
  undecided = 0,
  tofu_blind_trusted = 1,
  verified = 2,
  untrusted = 3,
  identity_changed = 4,
};

[[nodiscard]] constexpr std::string_view omemo2_trust_name(omemo2_trust_level t) noexcept {
  switch (t) {
    case omemo2_trust_level::undecided: return "UNDECIDED";
    case omemo2_trust_level::tofu_blind_trusted: return "TOFU";
    case omemo2_trust_level::verified: return "VERIFIED";
    case omemo2_trust_level::untrusted: return "UNTRUSTED";
    case omemo2_trust_level::identity_changed: return "IDENTITY_CHANGED";
  }
  return "UNDECIDED";
}

struct omemo2_trust_entry {
  std::string bare_jid;
  std::uint32_t device_id = 0;
  std::string fingerprint_hex;
  omemo2_trust_level level = omemo2_trust_level::undecided;
};

class omemo2_trust_store {
 public:
  omemo2_trust_level observe_device(std::string_view bare_jid, std::uint32_t device_id,
                                    std::string_view fingerprint_hex, bool btbv_enabled = true) {
    const std::string key = make_key(bare_jid, device_id);
    if (auto it = entries_.find(key); it != entries_.end()) {
      if (it->second.fingerprint_hex != fingerprint_hex) {
        it->second.fingerprint_hex = std::string(fingerprint_hex);
        it->second.level = omemo2_trust_level::identity_changed;
      }
      return it->second.level;
    }
    omemo2_trust_entry e;
    e.bare_jid = std::string(bare_jid);
    e.device_id = device_id;
    e.fingerprint_hex = std::string(fingerprint_hex);
    e.level = btbv_enabled ? omemo2_trust_level::tofu_blind_trusted : omemo2_trust_level::undecided;
    entries_.insert_or_assign(key, std::move(e));
    return entries_[key].level;
  }

  bool set_trust(std::string_view bare_jid, std::uint32_t device_id, omemo2_trust_level lvl) {
    const auto it = entries_.find(make_key(bare_jid, device_id));
    if (it == entries_.end())
      return false;
    it->second.level = lvl;
    return true;
  }

  [[nodiscard]] bool can_encrypt_to(std::string_view bare_jid,
                                    std::uint32_t device_id) const noexcept {
    const auto it = entries_.find(make_key(bare_jid, device_id));
    if (it == entries_.end())
      return false;
    return it->second.level == omemo2_trust_level::verified ||
           it->second.level == omemo2_trust_level::tofu_blind_trusted;
  }

  [[nodiscard]] omemo2_trust_level trust_of(std::string_view bare_jid,
                                            std::uint32_t device_id) const noexcept {
    const auto it = entries_.find(make_key(bare_jid, device_id));
    return it == entries_.end() ? omemo2_trust_level::undecided : it->second.level;
  }

  [[nodiscard]] std::size_t trusted_count() const noexcept {
    std::size_t n = 0;
    for (const auto &[_, e] : entries_)
      if (e.level == omemo2_trust_level::verified ||
          e.level == omemo2_trust_level::tofu_blind_trusted)
        ++n;
    return n;
  }

  [[nodiscard]] std::size_t total_count() const noexcept { return entries_.size(); }

 private:
  static std::string make_key(std::string_view jid, std::uint32_t dev) {
    return std::string(jid) + "#" + std::to_string(dev);
  }

  std::map<std::string, omemo2_trust_entry, std::less<>> entries_;
};

// Runtime facade combining OMEMO 2 identity, Double Ratchet sessions, SCE verification & BTBV trust.
class omemo2_manager {
 public:
  void ensure_initialized(std::string_view bare_jid = "anton@progressive.chat",
                          std::uint32_t device_id = 1337) {
    if (!initialized_) {
      self_ = omemo2_identity::generate(std::string(bare_jid), device_id, 8);
      initialized_ = true;
    }
  }

  [[nodiscard]] bool initialized() const noexcept { return initialized_; }
  [[nodiscard]] const omemo2_identity &identity() const noexcept { return self_; }
  [[nodiscard]] omemo2_trust_store &trust() noexcept { return trust_; }
  [[nodiscard]] const omemo2_trust_store &trust() const noexcept { return trust_; }

  bool establish_peer_session(const omemo2_public_bundle &peer_bundle) {
    ensure_initialized();
    const auto lvl =
        trust_.observe_device(peer_bundle.bare_jid, peer_bundle.device_id, peer_bundle.fingerprint_hex());
    if (lvl == omemo2_trust_level::untrusted || lvl == omemo2_trust_level::identity_changed)
      return false;
    auto sess = omemo2_ratchet_session::initiate_x3dh(self_, peer_bundle);
    if (!sess)
      return false;
    sessions_.insert_or_assign(peer_bundle.bare_jid + "#" + std::to_string(peer_bundle.device_id),
                               std::move(*sess));
    return true;
  }

  [[nodiscard]] omemo2_ratchet_session *find_session(std::string_view bare_jid,
                                                     std::uint32_t device_id) {
    const auto it = sessions_.find(std::string(bare_jid) + "#" + std::to_string(device_id));
    return it == sessions_.end() ? nullptr : &it->second;
  }

  // Self-test round-trip: Alice (self) <-> ephemeral Bob over X3DH + Double Ratchet + XEP-0420 SCE.
  [[nodiscard]] bool run_sce_roundtrip(std::string_view plaintext, std::string *stanza_out = nullptr) {
    ensure_initialized();
    const auto bob = omemo2_identity::generate("bob@progressive.chat", 4242, 4);
    const auto bob_bundle = bob.public_bundle(1);
    (void)trust_.observe_device(bob.bare_jid, bob.device_id, bob_bundle.fingerprint_hex());
    auto alice_s = omemo2_ratchet_session::initiate_x3dh(self_, bob_bundle);
    if (!alice_s)
      return false;
    const auto st = alice_s->encrypt_sce_stanza(self_.bare_jid, bob.bare_jid, self_.device_id,
                                                "omemo2-rt-1", plaintext);
    if (!st)
      return false;
    const auto root = xml::parse(*st);
    const auto *enc_n = root ? root->child("encrypted") : nullptr;
    const auto *hdr = enc_n ? enc_n->child("header") : nullptr;
    if (!hdr)
      return false;
    const auto ik_b = crypto::base64_decode(hdr->attr("ik"));
    const auto ek_b = crypto::base64_decode(hdr->attr("ek"));
    if (!ik_b || ik_b->size() != 32u || !ek_b || ek_b->size() != 32u)
      return false;
    crypto::key32 ik_k{};
    crypto::key32 ek_k{};
    std::copy_n(ik_b->begin(), 32, ik_k.begin());
    std::copy_n(ek_b->begin(), 32, ek_k.begin());
    auto bob_s = omemo2_ratchet_session::respond_x3dh(bob, self_.bare_jid, self_.device_id, ik_k,
                                                      ek_k, 1);
    if (!bob_s)
      return false;
    const auto dec = bob_s->decrypt_sce_stanza(*st, self_.bare_jid, bob.bare_jid);
    if (!dec || dec->body != plaintext)
      return false;
    ++sce_verified_count_;
    sessions_.insert_or_assign(bob.bare_jid + "#" + std::to_string(bob.device_id),
                               std::move(*alice_s));
    if (stanza_out)
      *stanza_out = *st;
    return true;
  }

  [[nodiscard]] std::size_t session_count() const noexcept { return sessions_.size(); }
  [[nodiscard]] std::size_t sce_verified_count() const noexcept { return sce_verified_count_; }

  [[nodiscard]] std::string serialize_json() const {
    json::object root;
    root.insert_or_assign("initialized", json::value(initialized_));
    root.insert_or_assign("bare_jid", json::value(self_.bare_jid));
    root.insert_or_assign("device_id", json::value(static_cast<std::int64_t>(self_.device_id)));
    root.insert_or_assign("fingerprint",
                          json::value(initialized_ ? self_.fingerprint_hex() : std::string{}));
    root.insert_or_assign("sessions", json::value(static_cast<std::int64_t>(sessions_.size())));
    root.insert_or_assign("trusted_devices",
                          json::value(static_cast<std::int64_t>(trust_.trusted_count())));
    root.insert_or_assign("total_devices",
                          json::value(static_cast<std::int64_t>(trust_.total_count())));
    root.insert_or_assign("sce_verified",
                          json::value(static_cast<std::int64_t>(sce_verified_count_)));
    return json::dump_canonical(json::value(std::move(root)));
  }

 private:
  bool initialized_ = false;
  omemo2_identity self_{};
  omemo2_trust_store trust_{};
  std::map<std::string, omemo2_ratchet_session, std::less<>> sessions_;
  std::size_t sce_verified_count_ = 0;
};

// ---------------------------------------------------------------------------
// Milestone 149: XEP-0369 MIX, XEP-0421 Occupant-ID, XEP-0422 Fastening,
//                XEP-0425 Moderation, XEP-0461+0428 Replies/Fallback,
//                XEP-0482 Call Invites, XEP-0392 Consistent Color Generation
// Milestone 150: XEP-0388 SASL2 + XEP-0386 Bind2 + XEP-0484 FAST Tokens,
//                XEP-0198 SM Enable/Replay, XEP-0363 Upload Slot Parser,
//                XEP-0454 AES-256-GCM `aesgcm://` Encrypt/Decrypt, 28-XEP Parity
// ---------------------------------------------------------------------------

// XEP-0369 MIX (Mediated Information eXchange -- next-gen XMPP group chat).
struct mix_channel_state {
  std::string channel_jid;
  std::string participant_id;
  std::string nick;
  std::vector<std::string> subscribed_nodes;
  bool joined = false;
};

[[nodiscard]] inline std::string build_mix_join_iq(
    std::string_view iq_id, std::string_view channel_jid, std::string_view nick,
    std::span<const std::string_view> nodes = {}) {
  std::string out = "<iq type='set' to='" + xml::escape_text(channel_jid) + "' id='" +
                    xml::escape_text(iq_id) + "'><join xmlns='urn:xmpp:mix:core:1'>";
  if (nodes.empty()) {
    out += "<subscribe node='urn:xmpp:mix:nodes:messages'/>"
           "<subscribe node='urn:xmpp:mix:nodes:participants'/>"
           "<subscribe node='urn:xmpp:mix:nodes:info'/>"
           "<subscribe node='urn:xmpp:mix:nodes:jidmap'/>";
  } else {
    for (const auto n : nodes)
      out += "<subscribe node='" + xml::escape_text(n) + "'/>";
  }
  if (!nick.empty())
    out += "<nick>" + xml::escape_text(nick) + "</nick>";
  out += "</join></iq>";
  return out;
}

[[nodiscard]] inline std::string build_mix_leave_iq(std::string_view iq_id,
                                                    std::string_view channel_jid) {
  return "<iq type='set' to='" + xml::escape_text(channel_jid) + "' id='" +
         xml::escape_text(iq_id) + "'><leave xmlns='urn:xmpp:mix:core:1'/></iq>";
}

[[nodiscard]] inline std::string build_mix_set_nick_iq(std::string_view iq_id,
                                                       std::string_view channel_jid,
                                                       std::string_view new_nick) {
  return "<iq type='set' to='" + xml::escape_text(channel_jid) + "' id='" +
         xml::escape_text(iq_id) + "'><setnick xmlns='urn:xmpp:mix:core:1'><nick>" +
         xml::escape_text(new_nick) + "</nick></setnick></iq>";
}

[[nodiscard]] inline std::optional<mix_channel_state> parse_mix_join_result_iq(
    std::string_view iq_xml) {
  const auto el = xml::parse(iq_xml);
  if (!el || el->name != "iq" || el->attr("type") != "result")
    return std::nullopt;
  const auto *join = el->child("join");
  if (!join || join->attr("xmlns") != "urn:xmpp:mix:core:1")
    return std::nullopt;
  mix_channel_state st;
  st.channel_jid = std::string(el->attr("from"));
  st.participant_id = std::string(join->attr("id"));
  st.joined = true;
  for (const auto &c : join->children) {
    if (c.name == "subscribe" && !c.attr("node").empty())
      st.subscribed_nodes.emplace_back(c.attr("node"));
    else if (c.name == "nick")
      st.nick = c.text;
  }
  return st;
}

// XEP-0422 Message Fastening stanza builder.
[[nodiscard]] inline std::string build_fastening_stanza(std::string_view to_jid,
                                                        std::string_view msg_id,
                                                        std::string_view target_id,
                                                        std::string_view inner_xml,
                                                        bool clear_existing = false) {
  return "<message to='" + xml::escape_text(to_jid) + "' id='" + xml::escape_text(msg_id) +
         "' type='groupchat'><apply-to xmlns='urn:xmpp:fasten:0' id='" +
         xml::escape_text(target_id) + "'" + (clear_existing ? " clear='true'" : "") + ">" +
         std::string(inner_xml) + "</apply-to></message>";
}

// XEP-0425 Message Moderation IQ builder (`urn:xmpp:message-moderate:1`).
[[nodiscard]] inline std::string build_moderation_iq(std::string_view iq_id,
                                                     std::string_view room_jid,
                                                     std::string_view target_stanza_id,
                                                     std::string_view reason = {}) {
  std::string out = "<iq type='set' to='" + xml::escape_text(room_jid) + "' id='" +
                    xml::escape_text(iq_id) +
                    "'><moderate xmlns='urn:xmpp:message-moderate:1' id='" +
                    xml::escape_text(target_stanza_id) +
                    "'><retract xmlns='urn:xmpp:message-retract:1'/>";
  if (!reason.empty())
    out += "<reason>" + xml::escape_text(reason) + "</reason>";
  out += "</moderate></iq>";
  return out;
}

// XEP-0461 Replies + XEP-0428 Fallback Indication builder & stripper.
[[nodiscard]] inline std::string build_reply_with_fallback_stanza(
    std::string_view to_jid, std::string_view msg_id, std::string_view reply_to_id,
    std::string_view reply_to_jid, std::string_view quoted_preview, std::string_view body,
    std::string_view type = "chat") {
  const std::string fallback_prefix = "> " + std::string(quoted_preview) + "\n";
  const std::size_t end_idx = fallback_prefix.size();
  return "<message to='" + xml::escape_text(to_jid) + "' id='" + xml::escape_text(msg_id) +
         "' type='" + xml::escape_text(type) + "'><reply xmlns='urn:xmpp:reply:0' to='" +
         xml::escape_text(reply_to_jid) + "' id='" + xml::escape_text(reply_to_id) +
         "'/><fallback xmlns='urn:xmpp:fallback:0' for='urn:xmpp:reply:0'><body start='0' end='" +
         std::to_string(end_idx) + "'/></fallback><body>" +
         xml::escape_text(fallback_prefix + std::string(body)) + "</body></message>";
}

[[nodiscard]] inline std::string strip_xep0428_fallback(std::string_view body, std::size_t start,
                                                        std::size_t end) {
  if (start >= end || end > body.size())
    return std::string(body);
  return std::string(body.substr(0, start)) + std::string(body.substr(end));
}

// XEP-0482 Call Invites (`urn:xmpp:call-invites:0`).
struct xmpp_call_invite_event {
  std::string kind;  // invite, accept, reject, retract, left
  std::string call_id;
  std::string jingle_sid;
  bool audio = true;
  bool video = false;
  bool valid = false;
};

[[nodiscard]] inline std::string build_call_invite_stanza(std::string_view to_jid,
                                                          std::string_view call_id,
                                                          std::string_view jingle_sid,
                                                          bool video = false) {
  return "<message to='" + xml::escape_text(to_jid) +
         "' type='chat'><invite xmlns='urn:xmpp:call-invites:0' id='" + xml::escape_text(call_id) +
         "' audio='true' video='" + (video ? "true" : "false") + "'><jingle sid='" +
         xml::escape_text(jingle_sid) + "'/></invite></message>";
}

[[nodiscard]] inline std::string build_call_response_stanza(std::string_view to_jid,
                                                            std::string_view kind,
                                                            std::string_view call_id,
                                                            std::string_view jingle_sid = {}) {
  std::string out = "<message to='" + xml::escape_text(to_jid) + "' type='chat'><" +
                    std::string(kind) + " xmlns='urn:xmpp:call-invites:0' id='" +
                    xml::escape_text(call_id) + "'";
  if (!jingle_sid.empty() && kind == "accept")
    out += "><jingle sid='" + xml::escape_text(jingle_sid) + "'/></" + std::string(kind) + ">";
  else
    out += "/>";
  out += "</message>";
  return out;
}

[[nodiscard]] inline xmpp_call_invite_event parse_call_invite_stanza(std::string_view xml_str) {
  xmpp_call_invite_event ev;
  const auto el = xml::parse(xml_str);
  if (!el || el->name != "message")
    return ev;
  for (const auto &c : el->children) {
    if (c.attr("xmlns") == "urn:xmpp:call-invites:0" &&
        (c.name == "invite" || c.name == "accept" || c.name == "reject" || c.name == "retract" ||
         c.name == "left")) {
      ev.kind = c.name;
      ev.call_id = std::string(c.attr("id"));
      ev.audio = (c.attr("audio", "true") != "false");
      ev.video = (c.attr("video", "false") == "true");
      if (const auto *j = c.child("jingle"))
        ev.jingle_sid = std::string(j->attr("sid"));
      ev.valid = !ev.call_id.empty();
      return ev;
    }
  }
  return ev;
}

// XEP-0392 Consistent Color Generation (v0.8 deterministic SHA-1 -> YCbCr -> RGB).
struct xep0392_rgb {
  std::uint8_t r = 0;
  std::uint8_t g = 0;
  std::uint8_t b = 0;

  [[nodiscard]] std::uint32_t argb() const noexcept {
    return 0xFF000000u | (static_cast<std::uint32_t>(r) << 16) |
           (static_cast<std::uint32_t>(g) << 8) | static_cast<std::uint32_t>(b);
  }

  [[nodiscard]] std::string hex() const {
    const std::array<std::uint8_t, 3> bytes = {r, g, b};
    return "#" + crypto::to_hex(bytes);
  }
};

[[nodiscard]] inline xep0392_rgb compute_xep0392_color(std::string_view identifier) noexcept {
  const auto digest = crypto::sha1(identifier);
  const std::uint16_t raw =
      static_cast<std::uint16_t>(digest[0]) | (static_cast<std::uint16_t>(digest[1]) << 8);
  constexpr double kTwoPi = 6.28318530717958647692;
  const double angle = (static_cast<double>(raw) / 65536.0) * kTwoPi;
  double cr = std::sin(angle);
  double cb = std::cos(angle);
  const double factor = 0.5 / std::max(std::abs(cr), std::abs(cb));
  cr *= factor;
  cb *= factor;
  // ITU-R BT.601 YCbCr -> RGB with Y=0.5 (balanced contrast on dark & light Voyage themes)
  constexpr double kY = 0.5;
  constexpr double kKr = 0.299;
  constexpr double kKb = 0.114;
  constexpr double kKg = 1.0 - kKr - kKb;
  const double r = std::clamp(2.0 * (1.0 - kKr) * cr + kY, 0.0, 1.0);
  const double b = std::clamp(2.0 * (1.0 - kKb) * cb + kY, 0.0, 1.0);
  const double g = std::clamp((kY - kKr * r - kKb * b) / kKg, 0.0, 1.0);
  return {static_cast<std::uint8_t>(std::lround(r * 255.0)),
          static_cast<std::uint8_t>(std::lround(g * 255.0)),
          static_cast<std::uint8_t>(std::lround(b * 255.0))};
}

// XEP-0198 Stream Management `<enable>` stanza builder.
[[nodiscard]] inline std::string build_sm_enable(bool resume = true,
                                                 std::uint32_t max_seconds = 300) {
  return "<enable xmlns='urn:xmpp:sm:3' resume='" + std::string(resume ? "true" : "false") +
         "' max='" + std::to_string(max_seconds) + "'/>";
}

// XEP-0388 SASL2 + XEP-0386 Bind 2 + XEP-0484 FAST Token Authentication.
struct fast_token_record {
  std::string token;
  std::string mechanism = "HT-SHA-256-NONE";
  std::string expiry_iso;
  std::string domain;
  bool valid = false;
};

[[nodiscard]] inline std::string compute_ht_sha256_none_b64(
    std::string_view token, std::string_view initiator_label = "Initiator") {
  const auto mac = crypto::hmac_sha256(
      std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(token.data()),
                                    token.size()),
      std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(initiator_label.data()),
                                    initiator_label.size()));
  return crypto::base64_encode(mac, true);
}

[[nodiscard]] inline std::string build_sasl2_fast_request_auth(
    std::string_view local_user, std::string_view password, std::string_view resource_tag,
    std::string_view fast_mech = "HT-SHA-256-NONE") {
  std::vector<std::uint8_t> plain;
  plain.push_back(0x00u);
  plain.insert(plain.end(), local_user.begin(), local_user.end());
  plain.push_back(0x00u);
  plain.insert(plain.end(), password.begin(), password.end());
  const std::string b64 = crypto::base64_encode(plain, true);
  return "<authenticate xmlns='urn:xmpp:sasl:2' mechanism='PLAIN'>"
         "<initial-response>" +
         b64 +
         "</initial-response>"
         "<user-agent id='" +
         xml::escape_text(resource_tag) +
         "'><software>Progressive Chat C++26</software></user-agent>"
         "<bind xmlns='urn:xmpp:bind:0'><tag>" +
         xml::escape_text(resource_tag) +
         "</tag><inline><enable xmlns='urn:xmpp:sm:3' resume='true'/>"
         "<enable xmlns='urn:xmpp:carbons:2'/></inline></bind>"
         "<request-token xmlns='urn:xmpp:fast:0' mechanism='" +
         xml::escape_text(fast_mech) + "'/></authenticate>";
}

[[nodiscard]] inline std::string build_sasl2_fast_token_auth(
    const fast_token_record &rec, std::string_view resource_tag,
    std::string_view prev_sm_id = {}, std::uint32_t sm_h = 0) {
  const std::string init_resp = compute_ht_sha256_none_b64(rec.token);
  std::string out = "<authenticate xmlns='urn:xmpp:sasl:2' mechanism='" +
                    xml::escape_text(rec.mechanism) + "'><initial-response>" + init_resp +
                    "</initial-response><fast xmlns='urn:xmpp:fast:0'/>";
  if (!prev_sm_id.empty()) {
    out += "<resume xmlns='urn:xmpp:sm:3' h='" + std::to_string(sm_h) + "' previd='" +
           xml::escape_text(prev_sm_id) + "'/>";
  } else {
    out += "<bind xmlns='urn:xmpp:bind:0'><tag>" + xml::escape_text(resource_tag) +
           "</tag><inline><enable xmlns='urn:xmpp:sm:3' resume='true'/></inline></bind>";
  }
  out += "</authenticate>";
  return out;
}

struct sasl2_success_info {
  std::string authorization_identifier;
  std::string bound_jid;
  std::string sm_resume_id;
  fast_token_record fast_token;
  bool ok = false;
};

[[nodiscard]] inline sasl2_success_info parse_sasl2_success_xml(std::string_view xml_str) {
  sasl2_success_info out;
  const auto el = xml::parse(xml_str);
  if (!el || el->name != "success" || el->attr("xmlns") != "urn:xmpp:sasl:2")
    return out;
  out.ok = true;
  if (const auto *aid = el->child("authorization-identifier"))
    out.authorization_identifier = aid->text;
  if (const auto *bnd = el->child("bound"); bnd && bnd->attr("xmlns") == "urn:xmpp:bind:0") {
    out.bound_jid = std::string(bnd->attr("jid"));
    if (const auto *en = bnd->child("enabled"); en && en->attr("xmlns") == "urn:xmpp:sm:3")
      out.sm_resume_id = std::string(en->attr("id"));
  }
  if (const auto *tok = el->child("token"); tok && tok->attr("xmlns") == "urn:xmpp:fast:0") {
    out.fast_token.token = std::string(tok->attr("token"));
    out.fast_token.expiry_iso = std::string(tok->attr("expiry"));
    out.fast_token.valid = !out.fast_token.token.empty();
  }
  return out;
}

// XEP-0363 HTTP File Upload slot IQ result parser.
struct http_upload_slot {
  std::string put_url;
  std::string get_url;
  std::map<std::string, std::string, std::less<>> put_headers;
  bool valid = false;
};

[[nodiscard]] inline http_upload_slot parse_http_upload_slot_iq(std::string_view iq_xml) {
  http_upload_slot slot;
  const auto el = xml::parse(iq_xml);
  if (!el || el->name != "iq" || el->attr("type") != "result")
    return slot;
  const auto *sl = el->child("slot");
  if (!sl || sl->attr("xmlns") != "urn:xmpp:http:upload:0")
    return slot;
  if (const auto *put = sl->child("put")) {
    slot.put_url = std::string(put->attr("url"));
    for (const auto &h : put->children) {
      if (h.name == "header" && !h.attr("name").empty())
        slot.put_headers.insert_or_assign(std::string(h.attr("name")), h.text);
    }
  }
  if (const auto *get = sl->child("get"))
    slot.get_url = std::string(get->attr("url"));
  slot.valid = !slot.put_url.empty() && !slot.get_url.empty();
  return slot;
}

// XEP-0454 OMEMO Media Sharing (`aesgcm://`) real AES-256-GCM payload encrypt & decrypt.
struct xep0454_encrypted_media {
  std::string aesgcm_uri;
  crypto::byte_vec ciphertext_and_tag;
  bool ok = false;
};

[[nodiscard]] inline xep0454_encrypted_media encrypt_xep0454_media(
    std::string_view https_url, std::span<const std::uint8_t> plaintext,
    std::span<const std::uint8_t, 12> iv, std::span<const std::uint8_t, 32> key) {
  xep0454_encrypted_media out;
  out.ciphertext_and_tag = crypto::aes256_gcm_encrypt(key, iv, {}, plaintext);
  out.aesgcm_uri = encode_aesgcm_uri(https_url, iv, key);
  out.ok = !out.aesgcm_uri.empty() && out.ciphertext_and_tag.size() == plaintext.size() + 16u;
  return out;
}

[[nodiscard]] inline std::optional<crypto::byte_vec> decrypt_xep0454_media(
    std::string_view aesgcm_uri, std::span<const std::uint8_t> ciphertext_and_tag) {
  const auto link = decode_aesgcm_uri(aesgcm_uri);
  if (!link.valid)
    return std::nullopt;
  return crypto::aes256_gcm_decrypt(link.key, link.iv, {}, ciphertext_and_tag);
}

// ---------------------------------------------------------------------------
// Milestone 150: 28-XEP XMPP Deep Parity Registry & JSON Report
// ---------------------------------------------------------------------------

struct xmpp_xep_entry {
  std::string_view id;
  std::string_view category;
  std::string_view summary;
};

inline constexpr std::array<xmpp_xep_entry, 28> kImplementedXmppXeps = {{
    {"RFC-6120", "Core", "XMPP Core XML streams & STARTTLS"},
    {"RFC-6121", "Core", "XMPP IM messaging, presence & bare/full JIDs"},
    {"XEP-0045", "GroupChat", "Multi-User Chat (MUC) join/leave/nick/subject"},
    {"XEP-0085", "Presence", "Chat State Notifications (composing/paused/active)"},
    {"XEP-0166", "Calls", "Jingle session signaling"},
    {"XEP-0167", "Calls", "Jingle RTP A/V sessions"},
    {"XEP-0176", "Calls", "Jingle ICE-UDP transport candidates"},
    {"XEP-0198", "Transport", "Stream Management enable/ack/resume/replay"},
    {"XEP-0199", "Transport", "XMPP Ping keepalive IQ"},
    {"XEP-0280", "Sync", "Message Carbons multi-device sync"},
    {"XEP-0297", "Sync", "Stanza Forwarding (<forwarded>)"},
    {"XEP-0308", "Messaging", "Last Message Correction & edit history"},
    {"XEP-0313", "Sync", "Message Archive Management (MAM) + RSM paging"},
    {"XEP-0320", "Calls", "Jingle DTLS-SRTP fingerprint exchange"},
    {"XEP-0363", "Media", "HTTP File Upload slot request & parser"},
    {"XEP-0369", "GroupChat", "MIX Mediated Information eXchange channels"},
    {"XEP-0384", "E2EE", "OMEMO 2 Stateful Double Ratchet + X3DH + PEP"},
    {"XEP-0386", "Auth", "Bind 2 inline resource binding"},
    {"XEP-0388", "Auth", "Extensible SASL Profile (SASL2)"},
    {"XEP-0392", "UI", "Consistent Color Generation (SHA-1 YCbCr->RGB)"},
    {"XEP-0420", "E2EE", "Stanza Content Encryption (SCE) anti-spoofing"},
    {"XEP-0421", "GroupChat", "Anonymous Unique Occupant Identifiers"},
    {"XEP-0422", "Messaging", "Message Fastening (<apply-to>)"},
    {"XEP-0424", "Messaging", "Message Retraction"},
    {"XEP-0425", "Moderation", "MUC/MIX Message Moderation IQ & tombstone"},
    {"XEP-0428", "Messaging", "Fallback Indication stripping"},
    {"XEP-0444", "Messaging", "Message Reactions"},
    {"XEP-0454-0461-0482-0484", "Modern", "AES-256-GCM aesgcm://, Replies, Call Invites & FAST Tokens"},
}};

[[nodiscard]] inline std::string serialize_xmpp_parity_json(const xmpp_session *sess = nullptr,
                                                            const omemo2_manager *omemo = nullptr) {
  json::object root;
  root.insert_or_assign("implemented_count",
                        json::value(static_cast<std::int64_t>(kImplementedXmppXeps.size())));
  root.insert_or_assign("aes256_gcm_xep0454", json::value(true));
  root.insert_or_assign("fast_sasl2_bind2", json::value(true));
  root.insert_or_assign("mix_xep0369", json::value(true));
  if (sess != nullptr) {
    root.insert_or_assign("sm_pending_replay",
                          json::value(static_cast<std::int64_t>(sess->pending_replay_count())));
    root.insert_or_assign("carbons_enabled", json::value(sess->carbons_enabled()));
    root.insert_or_assign("moderated_count",
                          json::value(static_cast<std::int64_t>(sess->moderated_count())));
    root.insert_or_assign("occupant_ids_tracked",
                          json::value(static_cast<std::int64_t>(sess->occupant_nicks().size())));
  }
  if (omemo != nullptr) {
    root.insert_or_assign("omemo2_sessions",
                          json::value(static_cast<std::int64_t>(omemo->session_count())));
  }
  json::array arr;
  for (const auto &x : kImplementedXmppXeps) {
    json::object o;
    o.insert_or_assign("id", json::value(std::string(x.id)));
    o.insert_or_assign("category", json::value(std::string(x.category)));
    o.insert_or_assign("summary", json::value(std::string(x.summary)));
    arr.emplace_back(std::move(o));
  }
  root.insert_or_assign("xeps", json::value(std::move(arr)));
  return json::dump_canonical(json::value(std::move(root)));
}

}  // namespace pchat::proto::xmpp
