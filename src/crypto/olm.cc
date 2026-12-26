// SPDX-License-Identifier: AGPL-3.0-only
// pchat.crypto.olm -- Pure C++26 clean-room Matrix E2EE engines (0% Rust):
//   * Olm v1 (m.olm.v1.curve25519-aes-sha2): 3DH + Double Ratchet + skipped keys
//   * Megolm v1 (m.megolm.v1.aes-sha2): 4-component group ratchet + Ed25519 signatures
//   * Olm account identity & one-time keypool + canonical JSON signing
export module pchat.crypto.olm;

import std;
import pchat.crypto.primitives;
import pchat.crypto.curve25519;

namespace {

using pchat::crypto::byte_vec;
using pchat::crypto::hmac_sha256;
using pchat::crypto::key32;

void append_varint(byte_vec &out, std::uint64_t v) {
  while (v >= 0x80u) {
    out.push_back(static_cast<std::uint8_t>((v & 0x7Fu) | 0x80u));
    v >>= 7;
  }
  out.push_back(static_cast<std::uint8_t>(v));
}

bool read_varint(std::span<const std::uint8_t> buf, std::size_t &pos, std::uint64_t &out) noexcept {
  out = 0;
  unsigned shift = 0;
  while (pos < buf.size() && shift < 64) {
    const std::uint8_t b = buf[pos++];
    out |= static_cast<std::uint64_t>(b & 0x7Fu) << shift;
    if ((b & 0x80u) == 0)
      return true;
    shift += 7;
  }
  return false;
}

void append_bytes_field(byte_vec &out, std::uint8_t tag, std::span<const std::uint8_t> data) {
  out.push_back(tag);
  append_varint(out, data.size());
  out.insert(out.end(), data.begin(), data.end());
}

void append_varint_field(byte_vec &out, std::uint8_t tag, std::uint64_t value) {
  out.push_back(tag);
  append_varint(out, value);
}

struct derived_cipher_keys {
  std::array<std::uint8_t, 32> aes_key{};
  std::array<std::uint8_t, 32> hmac_key{};
  std::array<std::uint8_t, 16> iv{};
};

derived_cipher_keys derive_80_keys(std::span<const std::uint8_t> ikm, std::string_view info) {
  const std::span<const std::uint8_t> info_bytes(
      reinterpret_cast<const std::uint8_t *>(info.data()), info.size());
  const byte_vec okm = pchat::crypto::hkdf_sha256({}, ikm, info_bytes, 80);
  derived_cipher_keys k;
  std::copy_n(okm.begin(), 32, k.aes_key.begin());
  std::copy_n(okm.begin() + 32, 32, k.hmac_key.begin());
  std::copy_n(okm.begin() + 64, 16, k.iv.begin());
  return k;
}

std::pair<key32, key32> hkdf_root_chain(std::span<const std::uint8_t> salt,
                                        std::span<const std::uint8_t> ikm,
                                        std::string_view info) {
  const std::span<const std::uint8_t> info_bytes(
      reinterpret_cast<const std::uint8_t *>(info.data()), info.size());
  const byte_vec okm = pchat::crypto::hkdf_sha256(salt, ikm, info_bytes, 64);
  key32 root{};
  key32 chain{};
  std::copy_n(okm.begin(), 32, root.begin());
  std::copy_n(okm.begin() + 32, 32, chain.begin());
  return {root, chain};
}

std::pair<key32, key32> advance_symmetric_chain(const key32 &chain_key) noexcept {
  static constexpr std::array<std::uint8_t, 1> kMsgSeed = {0x01u};
  static constexpr std::array<std::uint8_t, 1> kNextSeed = {0x02u};
  const key32 msg_key = hmac_sha256(chain_key, kMsgSeed);
  const key32 next_ck = hmac_sha256(chain_key, kNextSeed);
  return {msg_key, next_ck};
}

}  // namespace

export namespace pchat::crypto::olm {

// ---------------------------------------------------------------------------
// Olm Account: Device Curve25519 + Ed25519 identity and One-Time Key pool
// ---------------------------------------------------------------------------

struct olm_account {
  x25519_keypair identity_x25519{};
  ed25519_keypair identity_ed25519{};
  std::map<std::string, x25519_keypair> one_time_keys;
  std::optional<x25519_keypair> fallback_key;
  std::uint64_t next_otk_id = 1;

  [[nodiscard]] static olm_account create() {
    olm_account acc;
    acc.identity_x25519 = generate_x25519_keypair();
    acc.identity_ed25519 = generate_ed25519_keypair();
    return acc;
  }

  [[nodiscard]] std::string curve25519_b64() const {
    return base64_encode(identity_x25519.public_key, false);
  }

  [[nodiscard]] std::string ed25519_b64() const {
    return base64_encode(identity_ed25519.public_key, false);
  }

  // Generate N Curve25519 one-time keys and return map<key_id, unpadded_b64_pubkey>.
  [[nodiscard]] std::map<std::string, std::string> generate_one_time_keys(std::size_t count) {
    std::map<std::string, std::string> published;
    for (std::size_t i = 0; i < count; ++i) {
      std::array<std::uint8_t, 6> id_bytes{};
      const std::uint64_t id = next_otk_id++;
      for (int b = 5; b >= 0; --b)
        id_bytes[static_cast<std::size_t>(b)] =
            static_cast<std::uint8_t>((id >> ((5 - b) * 8)) & 0xFFu);
      const std::string key_id = base64_encode(id_bytes, false);
      x25519_keypair kp = generate_x25519_keypair();
      published.insert_or_assign(key_id, base64_encode(kp.public_key, false));
      one_time_keys.insert_or_assign(key_id, kp);
    }
    return published;
  }

  void generate_fallback_key() { fallback_key = generate_x25519_keypair(); }

  [[nodiscard]] std::optional<x25519_keypair> consume_one_time_key(const key32 &pub) {
    for (auto it = one_time_keys.begin(); it != one_time_keys.end(); ++it) {
      if (constant_time_equal(it->second.public_key, pub)) {
        x25519_keypair found = it->second;
        one_time_keys.erase(it);
        return found;
      }
    }
    if (fallback_key && constant_time_equal(fallback_key->public_key, pub))
      return *fallback_key;
    return std::nullopt;
  }

  // Sign Matrix canonical JSON string and return unpadded Base64 Ed25519 signature.
  [[nodiscard]] std::string sign_canonical(std::string_view canonical_json) const {
    const std::span<const std::uint8_t> bytes(
        reinterpret_cast<const std::uint8_t *>(canonical_json.data()), canonical_json.size());
    return base64_encode(ed25519_sign(identity_ed25519.seed, bytes), false);
  }
};

[[nodiscard]] inline bool verify_canonical_signature(std::string_view ed25519_pub_b64,
                                                     std::string_view canonical_json,
                                                     std::string_view sig_b64) {
  const auto pub = base64_decode(ed25519_pub_b64);
  const auto sig = base64_decode(sig_b64);
  if (!pub || pub->size() != 32 || !sig || sig->size() != 64)
    return false;
  const std::span<const std::uint8_t> msg(
      reinterpret_cast<const std::uint8_t *>(canonical_json.data()), canonical_json.size());
  return ed25519_verify(std::span<const std::uint8_t, 32>(pub->data(), 32), msg,
                        std::span<const std::uint8_t, 64>(sig->data(), 64));
}

// ---------------------------------------------------------------------------
// Olm v1 Double Ratchet Session (m.olm.v1.curve25519-aes-sha2)
// ---------------------------------------------------------------------------

struct olm_ciphertext {
  std::uint8_t type = 1;  // 0 = PreKey message, 1 = Normal message
  std::string body_b64;   // Unpadded Base64 Olm wire payload
};

struct parsed_prekey_message {
  key32 one_time_key{};
  key32 identity_key{};
  key32 base_key{};
  byte_vec inner_message;
  bool valid = false;
};

struct parsed_normal_message {
  key32 ratchet_key{};
  std::uint32_t chain_index = 0;
  byte_vec ciphertext;
  std::array<std::uint8_t, 8> mac{};
  byte_vec authenticated_prefix;
  bool valid = false;
};

[[nodiscard]] inline parsed_prekey_message decode_prekey_wire(
    std::span<const std::uint8_t> wire) {
  parsed_prekey_message out;
  if (wire.empty() || wire[0] != 0x03u)
    return out;
  std::size_t pos = 1;
  bool has_otk = false, has_ik = false, has_bk = false, has_msg = false;
  while (pos < wire.size()) {
    const std::uint8_t tag = wire[pos++];
    std::uint64_t len = 0;
    if (!read_varint(wire, pos, len) || pos + len > wire.size())
      return out;
    const auto field = wire.subspan(pos, static_cast<std::size_t>(len));
    pos += static_cast<std::size_t>(len);
    if (tag == 0x0Au && field.size() == 32) {
      std::copy(field.begin(), field.end(), out.one_time_key.begin());
      has_otk = true;
    } else if (tag == 0x12u && field.size() == 32) {
      std::copy(field.begin(), field.end(), out.identity_key.begin());
      has_ik = true;
    } else if (tag == 0x1Au && field.size() == 32) {
      std::copy(field.begin(), field.end(), out.base_key.begin());
      has_bk = true;
    } else if (tag == 0x22u) {
      out.inner_message.assign(field.begin(), field.end());
      has_msg = true;
    }
  }
  out.valid = has_otk && has_ik && has_bk && has_msg;
  return out;
}

[[nodiscard]] inline parsed_normal_message decode_normal_wire(
    std::span<const std::uint8_t> wire) {
  parsed_normal_message out;
  if (wire.size() < 10 || wire[0] != 0x03u)
    return out;
  const auto body = wire.subspan(0, wire.size() - 8);
  std::copy_n(wire.end() - 8, 8, out.mac.begin());
  out.authenticated_prefix.assign(body.begin(), body.end());

  std::size_t pos = 1;
  bool has_rk = false, has_ci = false, has_ct = false;
  while (pos < body.size()) {
    const std::uint8_t tag = body[pos++];
    if (tag == 0x10u) {
      std::uint64_t idx = 0;
      if (!read_varint(body, pos, idx))
        return out;
      out.chain_index = static_cast<std::uint32_t>(idx);
      has_ci = true;
    } else if (tag == 0x0Au || tag == 0x22u) {
      std::uint64_t len = 0;
      if (!read_varint(body, pos, len) || pos + len > body.size())
        return out;
      const auto field = body.subspan(pos, static_cast<std::size_t>(len));
      pos += static_cast<std::size_t>(len);
      if (tag == 0x0Au && field.size() == 32) {
        std::copy(field.begin(), field.end(), out.ratchet_key.begin());
        has_rk = true;
      } else if (tag == 0x22u) {
        out.ciphertext.assign(field.begin(), field.end());
        has_ct = true;
      }
    } else {
      return out;
    }
  }
  out.valid = has_rk && has_ci && has_ct;
  return out;
}

class olm_session {
 public:
  // Alice creates an outbound session using Bob's identity key and one-time key (3DH).
  [[nodiscard]] static std::optional<olm_session> create_outbound(
      const olm_account &alice, const key32 &bob_identity_key, const key32 &bob_one_time_key) {
    olm_session s;
    const x25519_keypair base = generate_x25519_keypair();
    const auto dh1 = x25519_ecdh(alice.identity_x25519.secret, bob_one_time_key);
    const auto dh2 = x25519_ecdh(base.secret, bob_identity_key);
    const auto dh3 = x25519_ecdh(base.secret, bob_one_time_key);
    if (!dh1 || !dh2 || !dh3)
      return std::nullopt;

    std::array<std::uint8_t, 96> shared{};
    std::copy(dh1->begin(), dh1->end(), shared.begin());
    std::copy(dh2->begin(), dh2->end(), shared.begin() + 32);
    std::copy(dh3->begin(), dh3->end(), shared.begin() + 64);

    auto [rk, ck] = hkdf_root_chain({}, shared, "OLM_ROOT");
    secure_zero(shared);

    s.root_key_ = rk;
    s.send_ratchet_ = generate_x25519_keypair();
    s.has_send_chain_ = true;
    // Per Matrix Olm spec: initial sender ratchet key starts with first DH ratchet against Bob's OTK.
    const auto first_dh = x25519_ecdh(s.send_ratchet_.secret, bob_one_time_key);
    if (!first_dh)
      return std::nullopt;
    auto [rk2, sck] = hkdf_root_chain(s.root_key_, *first_dh, "OLM_RATCHET");
    s.root_key_ = rk2;
    s.send_chain_key_ = sck;
    s.send_index_ = 0;

    s.recv_ratchet_pub_ = bob_one_time_key;
    s.recv_chain_key_ = ck;
    s.has_recv_chain_ = true;
    s.recv_index_ = 0;

    s.received_first_reply_ = false;
    s.our_identity_pub_ = alice.identity_x25519.public_key;
    s.our_base_pub_ = base.public_key;
    s.their_otk_pub_ = bob_one_time_key;
    return s;
  }

  // Bob creates an inbound session from Alice's PreKey message and decrypts its payload.
  [[nodiscard]] static std::optional<std::pair<olm_session, byte_vec>> create_inbound_and_decrypt(
      olm_account &bob, const olm_ciphertext &prekey_msg) {
    if (prekey_msg.type != 0)
      return std::nullopt;
    const auto raw = base64_decode(prekey_msg.body_b64);
    if (!raw)
      return std::nullopt;
    const auto pk = decode_prekey_wire(*raw);
    if (!pk.valid)
      return std::nullopt;
    const auto otk = bob.consume_one_time_key(pk.one_time_key);
    if (!otk)
      return std::nullopt;

    const auto dh1 = x25519_ecdh(otk->secret, pk.identity_key);
    const auto dh2 = x25519_ecdh(bob.identity_x25519.secret, pk.base_key);
    const auto dh3 = x25519_ecdh(otk->secret, pk.base_key);
    if (!dh1 || !dh2 || !dh3)
      return std::nullopt;

    std::array<std::uint8_t, 96> shared{};
    std::copy(dh1->begin(), dh1->end(), shared.begin());
    std::copy(dh2->begin(), dh2->end(), shared.begin() + 32);
    std::copy(dh3->begin(), dh3->end(), shared.begin() + 64);

    auto [rk, ck] = hkdf_root_chain({}, shared, "OLM_ROOT");
    secure_zero(shared);

    olm_session s;
    s.root_key_ = rk;
    s.send_ratchet_ = *otk;
    s.send_chain_key_ = ck;
    s.has_send_chain_ = false;  // Bob advances DH ratchet before his first reply.
    s.has_recv_chain_ = false;
    s.received_first_reply_ = true;

    auto plain = s.decrypt_inner_normal(pk.inner_message);
    if (!plain)
      return std::nullopt;
    return std::make_pair(std::move(s), std::move(*plain));
  }

  [[nodiscard]] olm_ciphertext encrypt(std::span<const std::uint8_t> plaintext) {
    if (!has_send_chain_) {
      // Advance DH ratchet for our new sending chain.
      send_ratchet_ = generate_x25519_keypair();
      const auto dh = x25519_ecdh(send_ratchet_.secret, recv_ratchet_pub_);
      if (dh) {
        auto [rk, ck] = hkdf_root_chain(root_key_, *dh, "OLM_RATCHET");
        root_key_ = rk;
        send_chain_key_ = ck;
        send_index_ = 0;
        has_send_chain_ = true;
      }
    }

    const auto [msg_key, next_ck] = advance_symmetric_chain(send_chain_key_);
    send_chain_key_ = next_ck;
    const std::uint32_t idx = send_index_++;

    const auto keys = derive_80_keys(msg_key, "OLM_KEYS");
    const byte_vec ct = aes256_cbc_encrypt(keys.aes_key, keys.iv, plaintext);

    byte_vec normal;
    normal.push_back(0x03u);
    append_bytes_field(normal, 0x0Au, send_ratchet_.public_key);
    append_varint_field(normal, 0x10u, idx);
    append_bytes_field(normal, 0x22u, ct);
    const auto mac = hmac_sha256(keys.hmac_key, normal);
    normal.insert(normal.end(), mac.begin(), mac.begin() + 8);

    if (!received_first_reply_) {
      byte_vec prekey;
      prekey.push_back(0x03u);
      append_bytes_field(prekey, 0x0Au, their_otk_pub_);
      append_bytes_field(prekey, 0x12u, our_identity_pub_);
      append_bytes_field(prekey, 0x1Au, our_base_pub_);
      append_bytes_field(prekey, 0x22u, normal);
      return olm_ciphertext{0, base64_encode(prekey, false)};
    }
    return olm_ciphertext{1, base64_encode(normal, false)};
  }

  [[nodiscard]] olm_ciphertext encrypt_text(std::string_view text) {
    return encrypt(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t *>(text.data()), text.size()));
  }

  [[nodiscard]] std::optional<byte_vec> decrypt(const olm_ciphertext &msg) {
    const auto raw = base64_decode(msg.body_b64);
    if (!raw)
      return std::nullopt;
    if (msg.type == 0) {
      const auto pk = decode_prekey_wire(*raw);
      if (!pk.valid)
        return std::nullopt;
      return decrypt_inner_normal(pk.inner_message);
    }
    return decrypt_inner_normal(*raw);
  }

 private:
  struct skipped_key_id {
    key32 ratchet_pub{};
    std::uint32_t index = 0;
    auto operator<=>(const skipped_key_id &) const = default;
  };

  key32 root_key_{};
  x25519_keypair send_ratchet_{};
  key32 send_chain_key_{};
  std::uint32_t send_index_ = 0;
  bool has_send_chain_ = false;

  key32 recv_ratchet_pub_{};
  key32 recv_chain_key_{};
  std::uint32_t recv_index_ = 0;
  bool has_recv_chain_ = false;

  bool received_first_reply_ = false;
  key32 our_identity_pub_{};
  key32 our_base_pub_{};
  key32 their_otk_pub_{};
  std::map<skipped_key_id, key32> skipped_keys_;

  [[nodiscard]] std::optional<byte_vec> decrypt_with_msg_key(const parsed_normal_message &msg,
                                                             const key32 &msg_key) const {
    const auto keys = derive_80_keys(msg_key, "OLM_KEYS");
    const auto expected_mac = hmac_sha256(keys.hmac_key, msg.authenticated_prefix);
    if (!constant_time_equal(std::span<const std::uint8_t>(expected_mac.data(), 8), msg.mac))
      return std::nullopt;
    return aes256_cbc_decrypt(keys.aes_key, keys.iv, msg.ciphertext);
  }

  [[nodiscard]] std::optional<byte_vec> decrypt_inner_normal(std::span<const std::uint8_t> wire) {
    const auto msg = decode_normal_wire(wire);
    if (!msg.valid)
      return std::nullopt;

    // 1. Check skipped message keys (out-of-order delivery).
    const skipped_key_id skid{msg.ratchet_key, msg.chain_index};
    if (auto it = skipped_keys_.find(skid); it != skipped_keys_.end()) {
      auto plain = decrypt_with_msg_key(msg, it->second);
      if (plain) {
        skipped_keys_.erase(it);
        received_first_reply_ = true;
      }
      return plain;
    }

    // 2. If peer rotated their ratchet key, advance our receiving DH ratchet.
    const bool new_ratchet = !has_recv_chain_ || !constant_time_equal(recv_ratchet_pub_, msg.ratchet_key);
    key32 candidate_rk = root_key_;
    key32 candidate_ck = recv_chain_key_;
    std::uint32_t candidate_idx = recv_index_;

    if (new_ratchet) {
      const auto dh = x25519_ecdh(send_ratchet_.secret, msg.ratchet_key);
      if (!dh)
        return std::nullopt;
      auto [rk, ck] = hkdf_root_chain(root_key_, *dh, "OLM_RATCHET");
      candidate_rk = rk;
      candidate_ck = ck;
      candidate_idx = 0;
    }

    if (msg.chain_index < candidate_idx || msg.chain_index - candidate_idx > 2000u)
      return std::nullopt;

    // Derive skipped keys up to msg.chain_index without mutating session until MAC verifies.
    std::vector<std::pair<skipped_key_id, key32>> new_skipped;
    key32 walk_ck = candidate_ck;
    for (std::uint32_t i = candidate_idx; i < msg.chain_index; ++i) {
      const auto [mk, next_ck] = advance_symmetric_chain(walk_ck);
      new_skipped.push_back({{msg.ratchet_key, i}, mk});
      walk_ck = next_ck;
    }
    const auto [target_mk, after_ck] = advance_symmetric_chain(walk_ck);
    auto plain = decrypt_with_msg_key(msg, target_mk);
    if (!plain)
      return std::nullopt;

    // Commit state update only after MAC + decryption succeeded.
    for (auto &[k, v] : new_skipped) {
      if (skipped_keys_.size() < 2048)
        skipped_keys_.insert_or_assign(k, v);
    }
    if (new_ratchet) {
      root_key_ = candidate_rk;
      recv_ratchet_pub_ = msg.ratchet_key;
      has_recv_chain_ = true;
      has_send_chain_ = false;  // Trigger fresh DH ratchet on our next reply.
    }
    recv_chain_key_ = after_ck;
    recv_index_ = msg.chain_index + 1;
    received_first_reply_ = true;
    return plain;
  }
};

// ---------------------------------------------------------------------------
// Megolm v1 Group Ratchet (m.megolm.v1.aes-sha2)
// ---------------------------------------------------------------------------

struct megolm_ratchet {
  std::array<key32, 4> r{};
  std::uint32_t counter = 0;

  void advance_one() noexcept {
    static constexpr std::array<std::uint8_t, 1> s0 = {0x00u};
    static constexpr std::array<std::uint8_t, 1> s1 = {0x01u};
    static constexpr std::array<std::uint8_t, 1> s2 = {0x02u};
    static constexpr std::array<std::uint8_t, 1> s3 = {0x03u};
    ++counter;
    if ((counter & 0x00FFFFFFu) == 0) {
      r[0] = hmac_sha256(r[0], s0);
      r[1] = hmac_sha256(r[0], s1);
      r[2] = hmac_sha256(r[0], s2);
      r[3] = hmac_sha256(r[0], s3);
    } else if ((counter & 0x0000FFFFu) == 0) {
      r[1] = hmac_sha256(r[1], s1);
      r[2] = hmac_sha256(r[1], s2);
      r[3] = hmac_sha256(r[1], s3);
    } else if ((counter & 0x000000FFu) == 0) {
      r[2] = hmac_sha256(r[2], s2);
      r[3] = hmac_sha256(r[2], s3);
    } else {
      r[3] = hmac_sha256(r[3], s3);
    }
  }

  // Fast-forward ratchet cleanly to any future index >= counter.
  void advance_to(std::uint32_t target) noexcept {
    static constexpr std::array<std::uint8_t, 1> s0 = {0x00u};
    static constexpr std::array<std::uint8_t, 1> s1 = {0x01u};
    static constexpr std::array<std::uint8_t, 1> s2 = {0x02u};
    static constexpr std::array<std::uint8_t, 1> s3 = {0x03u};

    if (target <= counter)
      return;
    // Jump coarse 2^24 steps
    while ((counter >> 24) < (target >> 24)) {
      r[0] = hmac_sha256(r[0], s0);
      r[1] = hmac_sha256(r[0], s1);
      r[2] = hmac_sha256(r[0], s2);
      r[3] = hmac_sha256(r[0], s3);
      counter = ((counter >> 24) + 1u) << 24;
    }
    // Jump 2^16 steps
    while ((counter >> 16) < (target >> 16)) {
      r[1] = hmac_sha256(r[1], s1);
      r[2] = hmac_sha256(r[1], s2);
      r[3] = hmac_sha256(r[1], s3);
      counter = ((counter >> 16) + 1u) << 16;
    }
    // Jump 2^8 steps
    while ((counter >> 8) < (target >> 8)) {
      r[2] = hmac_sha256(r[2], s2);
      r[3] = hmac_sha256(r[2], s3);
      counter = ((counter >> 8) + 1u) << 8;
    }
    // Single steps
    while (counter < target) {
      r[3] = hmac_sha256(r[3], s3);
      ++counter;
    }
  }

  [[nodiscard]] std::array<std::uint8_t, 128> raw_bytes() const noexcept {
    std::array<std::uint8_t, 128> out{};
    for (std::size_t i = 0; i < 4; ++i)
      std::copy(r[i].begin(), r[i].end(), out.begin() + static_cast<std::ptrdiff_t>(i * 32));
    return out;
  }
};

class megolm_outbound_session {
 public:
  [[nodiscard]] static megolm_outbound_session create() {
    megolm_outbound_session s;
    for (auto &part : s.ratchet_.r)
      random_bytes(part);
    s.ratchet_.counter = 0;
    s.signing_key_ = generate_ed25519_keypair();
    return s;
  }

  [[nodiscard]] std::string session_id() const {
    return base64_encode(signing_key_.public_key, false);
  }

  [[nodiscard]] std::uint32_t message_index() const noexcept { return ratchet_.counter; }

  // Export m.room_key session_key (version=0x02 + 4B index + 128B ratchet + 32B Ed25519 pub + 64B sig).
  [[nodiscard]] std::string session_key_b64() const {
    byte_vec buf;
    buf.reserve(1 + 4 + 128 + 32 + 64);
    buf.push_back(0x02u);
    buf.push_back(static_cast<std::uint8_t>((ratchet_.counter >> 24) & 0xFFu));
    buf.push_back(static_cast<std::uint8_t>((ratchet_.counter >> 16) & 0xFFu));
    buf.push_back(static_cast<std::uint8_t>((ratchet_.counter >> 8) & 0xFFu));
    buf.push_back(static_cast<std::uint8_t>(ratchet_.counter & 0xFFu));
    const auto raw = ratchet_.raw_bytes();
    buf.insert(buf.end(), raw.begin(), raw.end());
    buf.insert(buf.end(), signing_key_.public_key.begin(), signing_key_.public_key.end());
    const sig64 sig = ed25519_sign(signing_key_.seed, buf);
    buf.insert(buf.end(), sig.begin(), sig.end());
    return base64_encode(buf, false);
  }

  // Encrypt plaintext and advance Megolm ratchet; returns unpadded Base64 Megolm ciphertext.
  [[nodiscard]] std::string encrypt(std::span<const std::uint8_t> plaintext) {
    const auto raw_r = ratchet_.raw_bytes();
    const auto keys = derive_80_keys(raw_r, "MEGOLM_KEYS");
    const byte_vec ct = aes256_cbc_encrypt(keys.aes_key, keys.iv, plaintext);

    byte_vec wire;
    wire.reserve(16 + ct.size() + 8 + 64);
    wire.push_back(0x03u);
    append_varint_field(wire, 0x08u, ratchet_.counter);
    append_bytes_field(wire, 0x12u, ct);

    const auto mac = hmac_sha256(keys.hmac_key, wire);
    wire.insert(wire.end(), mac.begin(), mac.begin() + 8);

    const sig64 sig = ed25519_sign(signing_key_.seed, wire);
    wire.insert(wire.end(), sig.begin(), sig.end());

    ratchet_.advance_one();
    return base64_encode(wire, false);
  }

  [[nodiscard]] std::string encrypt_text(std::string_view text) {
    return encrypt(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t *>(text.data()), text.size()));
  }

 private:
  megolm_ratchet ratchet_{};
  ed25519_keypair signing_key_{};
};

struct megolm_decrypted {
  byte_vec plaintext;
  std::uint32_t message_index = 0;
};

class megolm_inbound_session {
 public:
  // Import from m.room_key session_key (version 0x02 with Ed25519 self-sig)
  // OR exported room key (version 0x01 without sig).
  [[nodiscard]] static std::optional<megolm_inbound_session> import_session_key(
      std::string_view key_b64) {
    const auto raw = base64_decode(key_b64);
    if (!raw || raw->empty())
      return std::nullopt;
    const std::uint8_t ver = (*raw)[0];
    if (ver == 0x02u) {
      if (raw->size() != 1 + 4 + 128 + 32 + 64)
        return std::nullopt;
      const auto pub = std::span<const std::uint8_t, 32>(raw->data() + 133, 32);
      const auto sig = std::span<const std::uint8_t, 64>(raw->data() + 165, 64);
      const auto signed_part = std::span<const std::uint8_t>(raw->data(), 165);
      if (!ed25519_verify(pub, signed_part, sig))
        return std::nullopt;
    } else if (ver == 0x01u) {
      if (raw->size() != 1 + 4 + 128 + 32)
        return std::nullopt;
    } else {
      return std::nullopt;
    }

    megolm_inbound_session s;
    s.initial_.counter = (static_cast<std::uint32_t>((*raw)[1]) << 24) |
                         (static_cast<std::uint32_t>((*raw)[2]) << 16) |
                         (static_cast<std::uint32_t>((*raw)[3]) << 8) |
                         static_cast<std::uint32_t>((*raw)[4]);
    for (std::size_t i = 0; i < 4; ++i)
      std::copy_n(raw->begin() + static_cast<std::ptrdiff_t>(5 + i * 32), 32,
                  s.initial_.r[i].begin());
    std::copy_n(raw->begin() + 133, 32, s.signing_pub_.begin());
    return s;
  }

  [[nodiscard]] std::string session_id() const { return base64_encode(signing_pub_, false); }
  [[nodiscard]] std::uint32_t first_known_index() const noexcept { return initial_.counter; }

  // Export key backup format (version 0x01 + 4B index + 128B ratchet + 32B Ed25519 pub).
  [[nodiscard]] std::string export_at_index(std::uint32_t target_index) const {
    megolm_ratchet r = initial_;
    if (target_index > r.counter)
      r.advance_to(target_index);
    byte_vec buf;
    buf.reserve(1 + 4 + 128 + 32);
    buf.push_back(0x01u);
    buf.push_back(static_cast<std::uint8_t>((r.counter >> 24) & 0xFFu));
    buf.push_back(static_cast<std::uint8_t>((r.counter >> 16) & 0xFFu));
    buf.push_back(static_cast<std::uint8_t>((r.counter >> 8) & 0xFFu));
    buf.push_back(static_cast<std::uint8_t>(r.counter & 0xFFu));
    const auto raw = r.raw_bytes();
    buf.insert(buf.end(), raw.begin(), raw.end());
    buf.insert(buf.end(), signing_pub_.begin(), signing_pub_.end());
    return base64_encode(buf, false);
  }

  [[nodiscard]] std::optional<megolm_decrypted> decrypt(std::string_view ciphertext_b64) const {
    const auto wire = base64_decode(ciphertext_b64);
    if (!wire || wire->size() < 1 + 8 + 64 || (*wire)[0] != 0x03u)
      return std::nullopt;

    // 1. Verify Ed25519 signature over everything except the last 64 bytes.
    const auto signed_slice = std::span<const std::uint8_t>(wire->data(), wire->size() - 64);
    const auto sig_slice =
        std::span<const std::uint8_t, 64>(wire->data() + wire->size() - 64, 64);
    if (!ed25519_verify(signing_pub_, signed_slice, sig_slice))
      return std::nullopt;

    // 2. Parse protobuf fields (before 8-byte MAC).
    const auto payload = std::span<const std::uint8_t>(wire->data(), wire->size() - 72);
    const auto given_mac = std::span<const std::uint8_t>(wire->data() + wire->size() - 72, 8);
    std::size_t pos = 1;
    std::uint32_t msg_index = 0;
    byte_vec ct;
    bool has_idx = false, has_ct = false;
    while (pos < payload.size()) {
      const std::uint8_t tag = payload[pos++];
      if (tag == 0x08u) {
        std::uint64_t idx = 0;
        if (!read_varint(payload, pos, idx))
          return std::nullopt;
        msg_index = static_cast<std::uint32_t>(idx);
        has_idx = true;
      } else if (tag == 0x12u) {
        std::uint64_t len = 0;
        if (!read_varint(payload, pos, len) || pos + len > payload.size())
          return std::nullopt;
        ct.assign(payload.begin() + static_cast<std::ptrdiff_t>(pos),
                  payload.begin() + static_cast<std::ptrdiff_t>(pos + len));
        pos += static_cast<std::size_t>(len);
        has_ct = true;
      } else {
        return std::nullopt;
      }
    }
    if (!has_idx || !has_ct || msg_index < initial_.counter)
      return std::nullopt;

    // 3. Fast-forward ratchet copy to msg_index and verify HMAC-SHA256 before decrypting.
    megolm_ratchet r = initial_;
    r.advance_to(msg_index);
    const auto raw_r = r.raw_bytes();
    const auto keys = derive_80_keys(raw_r, "MEGOLM_KEYS");
    const auto expected_mac = hmac_sha256(keys.hmac_key, payload);
    if (!constant_time_equal(std::span<const std::uint8_t>(expected_mac.data(), 8), given_mac))
      return std::nullopt;

    auto plain = aes256_cbc_decrypt(keys.aes_key, keys.iv, ct);
    if (!plain)
      return std::nullopt;
    return megolm_decrypted{std::move(*plain), msg_index};
  }

 private:
  megolm_ratchet initial_{};
  key32 signing_pub_{};
};

// ============================================================================
// M181: Pure C++26 Post-Quantum Hybrid Double Ratchet (PQXDH + Periodic
//       FIPS 203 ML-KEM-768 KEM Ratchet + X25519 DH Ratchet + HKDF-SHA-256
//       Symmetric Chain + NIST SP 800-38D AES-256-GCM AEAD + Skipped-Key
//       Out-of-Order Recovery & Replay Rejection -- 0% Rust!)
// ============================================================================

struct pq_dr_header {
  std::uint32_t pq_epoch = 1;
  key32 dh_pub{};
  std::uint32_t prev_n = 0;
  std::uint32_t msg_n = 0;
  bool has_pq_kem = false;
  std::array<std::uint8_t, kMlkem768CtBytes> mlkem_ct{};
};

struct pq_dr_message {
  pq_dr_header header{};
  byte_vec ciphertext_and_tag{};
};

struct pq_dr_init_bundle {
  std::array<std::uint8_t, kMlkem768CtBytes> init_mlkem_ct{};
  key32 init_x25519_ct{};
};

namespace pqdr_detail {

[[nodiscard]] inline std::pair<key32, key32> kdf_rk(std::span<const std::uint8_t, 32> root_key,
                                                    std::span<const std::uint8_t, 32> dh_or_pq,
                                                    std::string_view info_tag) {
  const auto info = std::span<const std::uint8_t>(
      reinterpret_cast<const std::uint8_t *>(info_tag.data()), info_tag.size());
  auto out = hkdf_sha256(root_key, dh_or_pq, info, 64u);
  key32 next_rk{};
  key32 next_ck{};
  std::copy_n(out.begin(), 32u, next_rk.begin());
  std::copy_n(out.begin() + 32, 32u, next_ck.begin());
  secure_zero(out);
  return {next_rk, next_ck};
}

[[nodiscard]] inline std::pair<key32, key32> kdf_ck(std::span<const std::uint8_t, 32> chain_key) {
  static constexpr std::array<std::uint8_t, 1> kMsgTag = {0x01u};
  static constexpr std::array<std::uint8_t, 1> kNextTag = {0x02u};
  const key32 msg_key = hmac_sha256(chain_key, kMsgTag);
  const key32 next_ck = hmac_sha256(chain_key, kNextTag);
  return {next_ck, msg_key};
}

[[nodiscard]] inline byte_vec encode_header_aad(const pq_dr_header &h) {
  byte_vec aad;
  aad.reserve(80u);
  static constexpr std::string_view kPrefix = "PCHAT_PQDR_V1";
  for (char c : kPrefix)
    aad.push_back(static_cast<std::uint8_t>(c));
  auto push_u32 = [&](std::uint32_t v) {
    aad.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFFu));
    aad.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
    aad.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
    aad.push_back(static_cast<std::uint8_t>(v & 0xFFu));
  };
  push_u32(h.pq_epoch);
  aad.insert(aad.end(), h.dh_pub.begin(), h.dh_pub.end());
  push_u32(h.prev_n);
  push_u32(h.msg_n);
  aad.push_back(h.has_pq_kem ? 1u : 0u);
  if (h.has_pq_kem) {
    const auto ct_hash = sha3_256(h.mlkem_ct);
    aad.insert(aad.end(), ct_hash.begin(), ct_hash.end());
  }
  return aad;
}

[[nodiscard]] inline std::pair<key32, std::array<std::uint8_t, 12>> derive_aead_key_iv(
    std::span<const std::uint8_t, 32> msg_key) {
  static constexpr std::string_view kInfo = "PCHAT_PQDR_AEAD_V1";
  const auto info = std::span<const std::uint8_t>(
      reinterpret_cast<const std::uint8_t *>(kInfo.data()), kInfo.size());
  std::array<std::uint8_t, 32> zero_salt{};
  auto mat = hkdf_sha256(zero_salt, msg_key, info, 44u);
  key32 aes_key{};
  std::array<std::uint8_t, 12> iv{};
  std::copy_n(mat.begin(), 32u, aes_key.begin());
  std::copy_n(mat.begin() + 32, 12u, iv.begin());
  secure_zero(mat);
  return {aes_key, iv};
}

}  // namespace pqdr_detail

class pq_double_ratchet_session {
 public:
  static constexpr std::size_t kMaxSkip = 64u;

  pq_double_ratchet_session() = default;
  pq_double_ratchet_session(const pq_double_ratchet_session &) = default;
  pq_double_ratchet_session &operator=(const pq_double_ratchet_session &) = default;
  pq_double_ratchet_session(pq_double_ratchet_session &&) noexcept = default;
  pq_double_ratchet_session &operator=(pq_double_ratchet_session &&) noexcept = default;

  ~pq_double_ratchet_session() noexcept {
    secure_zero(root_key_);
    secure_zero(send_chain_key_);
    secure_zero(recv_chain_key_);
    secure_zero(dh_self_.secret);
    for (auto &[_, k] : skipped_keys_)
      secure_zero(k);
  }

  // Initiator (Alice) creates a PQ Double Ratchet session to Responder's (Bob's) hybrid pubkey.
  [[nodiscard]] static std::optional<std::pair<pq_double_ratchet_session, pq_dr_init_bundle>>
  create_initiator(std::span<const std::uint8_t, kMlkem768EkBytes> peer_mlkem_ek,
                   std::span<const std::uint8_t, 32> peer_x25519_pk,
                   std::span<const std::uint8_t, 32> seed) {
    const auto exp = shake256(seed, 64u);
    key32 eph_seed{};
    key32 dh_sk{};
    std::copy_n(exp.begin(), 32u, eph_seed.begin());
    std::copy_n(exp.begin() + 32, 32u, dh_sk.begin());

    const auto enc = pq_hybrid_encaps(peer_mlkem_ek, peer_x25519_pk, eph_seed);
    if (!enc)
      return std::nullopt;

    pq_double_ratchet_session sess;
    sess.root_key_ = enc->shared_secret;
    sess.dh_self_.secret = dh_sk;
    sess.dh_self_.public_key = x25519_public_from_secret(sess.dh_self_.secret);
    std::copy(peer_x25519_pk.begin(), peer_x25519_pk.end(), sess.dh_remote_.begin());
    sess.has_dh_remote_ = true;
    std::array<std::uint8_t, kMlkem768EkBytes> ek_copy{};
    std::copy(peer_mlkem_ek.begin(), peer_mlkem_ek.end(), ek_copy.begin());
    sess.peer_mlkem_ek_ = ek_copy;

    const auto dh_ss = x25519_ecdh(sess.dh_self_.secret, sess.dh_remote_);
    if (!dh_ss)
      return std::nullopt;
    auto [rk, ck] = pqdr_detail::kdf_rk(sess.root_key_, *dh_ss, "PCHAT_PQDR_DH_V1");
    sess.root_key_ = rk;
    sess.send_chain_key_ = ck;
    sess.send_chain_ready_ = true;
    sess.pq_epoch_ = 1u;

    pq_dr_init_bundle bundle;
    bundle.init_mlkem_ct = enc->mlkem_ct;
    bundle.init_x25519_ct = enc->x25519_ct;
    return std::make_pair(std::move(sess), std::move(bundle));
  }

  // Responder (Bob) creates a matching PQ Double Ratchet session from Alice's init bundle.
  [[nodiscard]] static std::optional<pq_double_ratchet_session> create_responder(
      const pq_hybrid_keypair &self_hybrid_kp, const pq_dr_init_bundle &bundle) {
    const auto ss = pq_hybrid_decaps(self_hybrid_kp, bundle.init_mlkem_ct, bundle.init_x25519_ct);
    if (!ss)
      return std::nullopt;
    pq_double_ratchet_session sess;
    sess.root_key_ = *ss;
    sess.dh_self_ = self_hybrid_kp.x25519;
    sess.mlkem_self_ = self_hybrid_kp.mlkem;
    sess.send_chain_ready_ = false;
    sess.recv_chain_ready_ = false;
    sess.pq_epoch_ = 1u;
    return sess;
  }

  void set_peer_mlkem_ek(std::span<const std::uint8_t, kMlkem768EkBytes> ek) {
    std::array<std::uint8_t, kMlkem768EkBytes> copy{};
    std::copy(ek.begin(), ek.end(), copy.begin());
    peer_mlkem_ek_ = copy;
  }

  [[nodiscard]] std::optional<pq_dr_message> encrypt(
      std::span<const std::uint8_t> plaintext,
      std::optional<std::array<std::uint8_t, 32>> pq_rekey_seed = std::nullopt) {
    if (!has_dh_remote_)
      return std::nullopt;

    bool did_dh = false;
    if (!send_chain_ready_) {
      prev_send_n_ = send_n_;
      send_n_ = 0;
      // Derive fresh X25519 ratchet keypair deterministically from root_key + ratchet counter.
      byte_vec mat(root_key_.begin(), root_key_.end());
      const std::uint64_t rc = ++dh_ratchet_counter_;
      for (int i = 0; i < 8; ++i)
        mat.push_back(static_cast<std::uint8_t>((rc >> (i * 8)) & 0xFFu));
      if (pq_rekey_seed)
        mat.insert(mat.end(), pq_rekey_seed->begin(), pq_rekey_seed->end());
      const auto sk_bytes = shake256(mat, 32u);
      std::copy_n(sk_bytes.begin(), 32u, dh_self_.secret.begin());
      dh_self_.public_key = x25519_public_from_secret(dh_self_.secret);
      const auto dh_ss = x25519_ecdh(dh_self_.secret, dh_remote_);
      if (!dh_ss)
        return std::nullopt;
      auto [rk, ck] = pqdr_detail::kdf_rk(root_key_, *dh_ss, "PCHAT_PQDR_DH_V1");
      root_key_ = rk;
      send_chain_key_ = ck;
      send_chain_ready_ = true;
      did_dh = true;
    }

    pq_dr_message out;
    if (pq_rekey_seed && peer_mlkem_ek_) {
      const auto pq_enc = mlkem768_encaps_deterministic(*peer_mlkem_ek_, *pq_rekey_seed);
      if (!pq_enc)
        return std::nullopt;
      if (!did_dh)
        prev_send_n_ = send_n_;
      send_n_ = 0;
      ++pq_epoch_;
      auto [rk, ck] = pqdr_detail::kdf_rk(root_key_, pq_enc->shared_secret, "PCHAT_PQDR_PQ_V1");
      root_key_ = rk;
      send_chain_key_ = ck;
      out.header.has_pq_kem = true;
      out.header.mlkem_ct = pq_enc->ciphertext;
    }

    auto [next_ck, msg_key] = pqdr_detail::kdf_ck(send_chain_key_);
    send_chain_key_ = next_ck;

    out.header.pq_epoch = pq_epoch_;
    out.header.dh_pub = dh_self_.public_key;
    out.header.prev_n = prev_send_n_;
    out.header.msg_n = send_n_++;

    const auto aad = pqdr_detail::encode_header_aad(out.header);
    auto [aes_key, iv] = pqdr_detail::derive_aead_key_iv(msg_key);
    out.ciphertext_and_tag = aes256_gcm_encrypt(aes_key, iv, aad, plaintext);
    secure_zero(msg_key);
    secure_zero(aes_key);
    ++messages_encrypted_;
    return out;
  }

  [[nodiscard]] std::optional<byte_vec> decrypt(const pq_dr_message &msg) {
    const auto aad = pqdr_detail::encode_header_aad(msg.header);

    // 1. Check skipped message keys cache first (out-of-order delivery).
    const skip_key sk{msg.header.dh_pub, msg.header.pq_epoch, msg.header.msg_n};
    if (const auto it = skipped_keys_.find(sk); it != skipped_keys_.end()) {
      auto [aes_key, iv] = pqdr_detail::derive_aead_key_iv(it->second);
      auto plain = aes256_gcm_decrypt(aes_key, iv, aad, msg.ciphertext_and_tag);
      secure_zero(aes_key);
      if (!plain)
        return std::nullopt;
      secure_zero(it->second);
      skipped_keys_.erase(it);
      ++messages_decrypted_;
      ++out_of_order_recovered_;
      return plain;
    }

    const bool need_dh = !recv_chain_ready_ || !has_dh_remote_ ||
                         !constant_time_equal(msg.header.dh_pub, dh_remote_);
    const bool need_pq = msg.header.has_pq_kem && (msg.header.pq_epoch > pq_epoch_);

    // 2. Reject replay of already-consumed message index on current chain.
    if (!need_dh && !need_pq && msg.header.msg_n < recv_n_)
      return std::nullopt;

    // 3. Perform DH and/or PQ ML-KEM-768 ratchet if sender advanced epoch.
    if (need_dh || need_pq) {
      if (recv_chain_ready_ && msg.header.prev_n > recv_n_) {
        if (!skip_recv_keys(msg.header.prev_n))
          return std::nullopt;
      }
      if (need_dh) {
        const auto dh_ss = x25519_ecdh(dh_self_.secret, msg.header.dh_pub);
        if (!dh_ss)
          return std::nullopt;
        auto [rk, ck] = pqdr_detail::kdf_rk(root_key_, *dh_ss, "PCHAT_PQDR_DH_V1");
        root_key_ = rk;
        recv_chain_key_ = ck;
        dh_remote_ = msg.header.dh_pub;
        has_dh_remote_ = true;
        recv_n_ = 0;
        recv_pq_epoch_ = msg.header.pq_epoch;
        recv_chain_ready_ = true;
        send_chain_ready_ = false;
      }
      if (need_pq) {
        if (!mlkem_self_)
          return std::nullopt;
        const key32 pq_ss = mlkem768_decaps(mlkem_self_->dk, msg.header.mlkem_ct);
        auto [rk, ck] = pqdr_detail::kdf_rk(root_key_, pq_ss, "PCHAT_PQDR_PQ_V1");
        root_key_ = rk;
        recv_chain_key_ = ck;
        pq_epoch_ = msg.header.pq_epoch;
        recv_pq_epoch_ = msg.header.pq_epoch;
        recv_n_ = 0;
        recv_chain_ready_ = true;
        send_chain_ready_ = false;
      }
    }

    // 4. Advance receiving chain to msg.header.msg_n, caching skipped keys (DoS bounded).
    if (msg.header.msg_n > recv_n_) {
      if (!skip_recv_keys(msg.header.msg_n))
        return std::nullopt;
    }

    auto [next_ck, msg_key] = pqdr_detail::kdf_ck(recv_chain_key_);
    auto [aes_key, iv] = pqdr_detail::derive_aead_key_iv(msg_key);
    auto plain = aes256_gcm_decrypt(aes_key, iv, aad, msg.ciphertext_and_tag);
    secure_zero(msg_key);
    secure_zero(aes_key);
    if (!plain)
      return std::nullopt;

    recv_chain_key_ = next_ck;
    ++recv_n_;
    ++messages_decrypted_;
    return plain;
  }

  [[nodiscard]] std::uint32_t pq_epoch() const noexcept { return pq_epoch_; }
  [[nodiscard]] std::uint64_t messages_encrypted() const noexcept { return messages_encrypted_; }
  [[nodiscard]] std::uint64_t messages_decrypted() const noexcept { return messages_decrypted_; }
  [[nodiscard]] std::uint64_t out_of_order_recovered() const noexcept {
    return out_of_order_recovered_;
  }
  [[nodiscard]] std::size_t skipped_key_cache_size() const noexcept { return skipped_keys_.size(); }

 private:
  struct skip_key {
    key32 dh_pub{};
    std::uint32_t pq_epoch = 0;
    std::uint32_t msg_n = 0;
    auto operator<=>(const skip_key &) const = default;
  };

  [[nodiscard]] bool skip_recv_keys(std::uint32_t until_n) {
    if (until_n < recv_n_)
      return false;
    const std::uint32_t gap = until_n - recv_n_;
    if (gap > kMaxSkip || skipped_keys_.size() + gap > kMaxSkip * 2u)
      return false;
    while (recv_n_ < until_n) {
      auto [next_ck, mk] = pqdr_detail::kdf_ck(recv_chain_key_);
      recv_chain_key_ = next_ck;
      skipped_keys_[{dh_remote_, recv_pq_epoch_, recv_n_}] = mk;
      ++recv_n_;
    }
    return true;
  }

  key32 root_key_{};
  key32 send_chain_key_{};
  key32 recv_chain_key_{};
  x25519_keypair dh_self_{};
  key32 dh_remote_{};
  bool has_dh_remote_ = false;
  bool send_chain_ready_ = false;
  bool recv_chain_ready_ = false;
  std::optional<mlkem768_keypair> mlkem_self_{};
  std::optional<std::array<std::uint8_t, kMlkem768EkBytes>> peer_mlkem_ek_{};
  std::uint32_t pq_epoch_ = 1;
  std::uint32_t recv_pq_epoch_ = 1;
  std::uint32_t send_n_ = 0;
  std::uint32_t recv_n_ = 0;
  std::uint32_t prev_send_n_ = 0;
  std::uint64_t dh_ratchet_counter_ = 0;
  std::uint64_t messages_encrypted_ = 0;
  std::uint64_t messages_decrypted_ = 0;
  std::uint64_t out_of_order_recovered_ = 0;
  std::map<skip_key, key32> skipped_keys_;
};

}  // namespace pchat::crypto::olm
