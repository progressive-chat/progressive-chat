// SPDX-License-Identifier: AGPL-3.0-only
// pchat.proto.xmpp.client -- Pure C++26 XMPP client & XEP engine (0% Rust):
//   * RFC 6120 stream open, STARTTLS, SASL2 (XEP-0388) + Bind2 (XEP-0386)
//   * Stream Management (XEP-0198) with unacked stanza replay queue
//   * MAM (XEP-0313), Carbons (XEP-0280), MUC (XEP-0045), HTTP Upload + aesgcm:// (XEP-0363/0454)
//   * OMEMO (XEP-0384) envelope encrypt/decrypt over pure C++26 X25519 + AES-256-CTR + HMAC
//   * Live ingestion of messages, edits (XEP-0308), retractions (XEP-0424), replies & reactions
export module pchat.proto.xmpp.client;

import std;
import pchat.core.types;
import pchat.core.xml;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.crypto.curve25519;
import pchat.proto.xmpp;

export namespace pchat::proto::xmpp {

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
};

}  // namespace pchat::proto::xmpp
