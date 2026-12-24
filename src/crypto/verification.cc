// SPDX-License-Identifier: AGPL-3.0-only
// pchat.crypto.verification -- Pure C++26 Matrix Cross-Signing (MSK/SSK/USK),
// SAS v1 Emoji/Decimal device verification (m.sas.v1), Secret Storage SSSS
// (m.secret_storage.v1.aes-hmac-sha2), and Encrypted Media Attachments (v2).
export module pchat.crypto.verification;

import std;
import pchat.crypto.primitives;
import pchat.crypto.curve25519;
import pchat.crypto.olm;

export namespace pchat::crypto::e2ee {

// ---------------------------------------------------------------------------
// Matrix SAS v1 (m.sas.v1): Official 64-entry Emoji table & HKDF derivation
// ---------------------------------------------------------------------------

struct sas_emoji {
  std::uint8_t index;
  std::uint32_t codepoint;  // Primary Unicode codepoint for UI glyph rendering
  std::string_view name;    // Official English Matrix SAS description
};

inline constexpr std::array<sas_emoji, 64> kMatrixSasEmojis = {{
    {0, 0x1F436u, "Dog"},        {1, 0x1F431u, "Cat"},        {2, 0x1F981u, "Lion"},
    {3, 0x1F40Eu, "Horse"},      {4, 0x1F984u, "Unicorn"},    {5, 0x1F437u, "Pig"},
    {6, 0x1F418u, "Elephant"},   {7, 0x1F430u, "Rabbit"},     {8, 0x1F43Cu, "Panda"},
    {9, 0x1F413u, "Rooster"},    {10, 0x1F427u, "Penguin"},   {11, 0x1F422u, "Turtle"},
    {12, 0x1F41Fu, "Fish"},      {13, 0x1F419u, "Octopus"},   {14, 0x1F98Bu, "Butterfly"},
    {15, 0x1F337u, "Flower"},    {16, 0x1F333u, "Tree"},      {17, 0x1F335u, "Cactus"},
    {18, 0x1F344u, "Mushroom"},  {19, 0x1F30Fu, "Globe"},     {20, 0x1F319u, "Moon"},
    {21, 0x2601u, "Cloud"},      {22, 0x1F525u, "Fire"},      {23, 0x1F34Cu, "Banana"},
    {24, 0x1F34Eu, "Apple"},     {25, 0x1F353u, "Strawberry"},{26, 0x1F33Du, "Corn"},
    {27, 0x1F355u, "Pizza"},     {28, 0x1F382u, "Cake"},      {29, 0x2764u, "Heart"},
    {30, 0x1F600u, "Smiley"},    {31, 0x1F916u, "Robot"},     {32, 0x1F3A9u, "Hat"},
    {33, 0x1F453u, "Glasses"},   {34, 0x1F527u, "Spanner"},   {35, 0x1F385u, "Santa"},
    {36, 0x1F44Du, "Thumbs Up"}, {37, 0x2602u, "Umbrella"},   {38, 0x231Bu, "Hourglass"},
    {39, 0x23F0u, "Clock"},      {40, 0x1F381u, "Gift"},      {41, 0x1F4A1u, "Light Bulb"},
    {42, 0x1F4D5u, "Book"},      {43, 0x270Fu, "Pencil"},     {44, 0x1F4CEu, "Paperclip"},
    {45, 0x2702u, "Scissors"},   {46, 0x1F512u, "Lock"},      {47, 0x1F511u, "Key"},
    {48, 0x1F528u, "Hammer"},    {49, 0x260Eu, "Telephone"},  {50, 0x1F3C1u, "Flag"},
    {51, 0x1F682u, "Train"},     {52, 0x1F6B2u, "Bicycle"},   {53, 0x2708u, "Aeroplane"},
    {54, 0x1F680u, "Rocket"},    {55, 0x1F3C6u, "Trophy"},    {56, 0x26BDu, "Ball"},
    {57, 0x1F3B8u, "Guitar"},    {58, 0x1F3BAu, "Trumpet"},   {59, 0x1F514u, "Bell"},
    {60, 0x2693u, "Anchor"},     {61, 0x1F3A7u, "Headphones"},{62, 0x1F4C1u, "Folder"},
    {63, 0x1F4CCu, "Pin"},
}};

struct sas_result {
  std::array<sas_emoji, 7> emojis{};
  std::array<std::uint16_t, 3> decimals{};  // Each in [1000, 9191]
};

// Derive Matrix SAS v1 emojis (7x 6-bit) & decimals (3x 13-bit + 1000) via HKDF-SHA256.
[[nodiscard]] inline sas_result derive_sas(std::span<const std::uint8_t, 32> shared_secret,
                                           std::string_view sas_info) {
  const std::span<const std::uint8_t> info_bytes(
      reinterpret_cast<const std::uint8_t *>(sas_info.data()), sas_info.size());
  const byte_vec b = hkdf_sha256({}, shared_secret, info_bytes, 6);

  sas_result res;
  // Extract 7 consecutive 6-bit big-endian indices from bits 47..6 of b[0..5].
  const std::uint64_t bits = (static_cast<std::uint64_t>(b[0]) << 40) |
                             (static_cast<std::uint64_t>(b[1]) << 32) |
                             (static_cast<std::uint64_t>(b[2]) << 24) |
                             (static_cast<std::uint64_t>(b[3]) << 16) |
                             (static_cast<std::uint64_t>(b[4]) << 8) |
                             static_cast<std::uint64_t>(b[5]);
  for (std::size_t i = 0; i < 7; ++i) {
    const std::size_t idx = static_cast<std::size_t>((bits >> (42 - 6 * i)) & 0x3Fu);
    res.emojis[i] = kMatrixSasEmojis[idx];
  }
  // Extract 3 consecutive 13-bit numbers + 1000 from b[0..4].
  const std::uint64_t top40 = (static_cast<std::uint64_t>(b[0]) << 32) |
                              (static_cast<std::uint64_t>(b[1]) << 24) |
                              (static_cast<std::uint64_t>(b[2]) << 16) |
                              (static_cast<std::uint64_t>(b[3]) << 8) |
                              static_cast<std::uint64_t>(b[4]);
  res.decimals[0] = static_cast<std::uint16_t>(((top40 >> 27) & 0x1FFFu) + 1000u);
  res.decimals[1] = static_cast<std::uint16_t>(((top40 >> 14) & 0x1FFFu) + 1000u);
  res.decimals[2] = static_cast<std::uint16_t>(((top40 >> 1) & 0x1FFFu) + 1000u);
  return res;
}

// Compute hkdf-hmac-sha256.v2 MAC for Matrix m.key.verification.mac.
[[nodiscard]] inline std::string compute_sas_mac_v2(
    std::span<const std::uint8_t, 32> shared_secret, std::string_view info,
    std::string_view input) {
  const std::span<const std::uint8_t> info_bytes(
      reinterpret_cast<const std::uint8_t *>(info.data()), info.size());
  const byte_vec mac_key = hkdf_sha256({}, shared_secret, info_bytes, 32);
  const std::span<const std::uint8_t> input_bytes(
      reinterpret_cast<const std::uint8_t *>(input.data()), input.size());
  return base64_encode(hmac_sha256(mac_key, input_bytes), false);
}

// ---------------------------------------------------------------------------
// Interactive Matrix SAS v1 Verification State Machine (m.sas.v1)
// ---------------------------------------------------------------------------

enum class sas_phase : std::uint8_t {
  idle = 0,
  started = 1,
  accepted = 2,
  key_exchanged = 3,
  done = 4,
  cancelled = 5,
};

struct sas_mac_pair {
  std::string device_key_mac;
  std::string keys_mac;
};

class sas_verification_session {
 public:
  // Initiator begins verification and returns canonical m.key.verification.start JSON.
  [[nodiscard]] std::string start_as_initiator(std::string txn_id, std::string local_user,
                                               std::string local_device, std::string peer_user,
                                               std::string peer_device) {
    txn_id_ = std::move(txn_id);
    local_user_ = std::move(local_user);
    local_device_ = std::move(local_device);
    peer_user_ = std::move(peer_user);
    peer_device_ = std::move(peer_device);
    is_initiator_ = true;
    ephemeral_ = generate_x25519_keypair();
    start_canonical_json_ =
        "{\"from_device\":\"" + local_device_ +
        "\",\"hashes\":[\"sha256\"],\"key_agreement_protocols\":[\"curve25519-hkdf-sha256\"],"
        "\"message_authentication_codes\":[\"hkdf-hmac-sha256.v2\"],\"method\":\"m.sas.v1\","
        "\"short_authentication_string\":[\"decimal\",\"emoji\"],\"transaction_id\":\"" +
        txn_id_ + "\"}";
    phase_ = sas_phase::started;
    return start_canonical_json_;
  }

  // Responder accepts start event, generates ephemeral key, and returns SHA-256 commitment.
  [[nodiscard]] std::string accept_as_responder(std::string txn_id, std::string local_user,
                                                std::string local_device, std::string peer_user,
                                                std::string peer_device,
                                                std::string start_canonical_json) {
    txn_id_ = std::move(txn_id);
    local_user_ = std::move(local_user);
    local_device_ = std::move(local_device);
    peer_user_ = std::move(peer_user);
    peer_device_ = std::move(peer_device);
    is_initiator_ = false;
    ephemeral_ = generate_x25519_keypair();
    start_canonical_json_ = std::move(start_canonical_json);
    const std::string pub_b64 = base64_encode(ephemeral_.public_key, false);
    commitment_b64_ = compute_commitment(pub_b64, start_canonical_json_);
    phase_ = sas_phase::accepted;
    return commitment_b64_;
  }

  // Initiator receives responder's commitment and returns initiator's ephemeral public key.
  [[nodiscard]] std::optional<std::string> on_accept(std::string commitment_b64) {
    if (!is_initiator_ || phase_ != sas_phase::started || commitment_b64.empty())
      return std::nullopt;
    commitment_b64_ = std::move(commitment_b64);
    phase_ = sas_phase::accepted;
    return base64_encode(ephemeral_.public_key, false);
  }

  // Receive peer's ephemeral Curve25519 key, verify commitment (if initiator), and derive SAS.
  // Returns our own ephemeral public key (needed by responder to send back to initiator).
  [[nodiscard]] std::optional<std::string> on_peer_key(std::string_view peer_pub_b64) {
    if (phase_ != sas_phase::accepted)
      return std::nullopt;
    if (is_initiator_) {
      const std::string expected = compute_commitment(peer_pub_b64, start_canonical_json_);
      const std::span<const std::uint8_t> a(
          reinterpret_cast<const std::uint8_t *>(expected.data()), expected.size());
      const std::span<const std::uint8_t> b(
          reinterpret_cast<const std::uint8_t *>(commitment_b64_.data()), commitment_b64_.size());
      if (!constant_time_equal(a, b)) {
        phase_ = sas_phase::cancelled;
        return std::nullopt;
      }
    }
    const auto decoded = base64_decode(peer_pub_b64);
    if (!decoded || decoded->size() != 32u) {
      phase_ = sas_phase::cancelled;
      return std::nullopt;
    }
    std::copy_n(decoded->data(), 32, peer_pub_.data());
    const auto shared = x25519_ecdh(ephemeral_.secret, peer_pub_);
    if (!shared) {
      phase_ = sas_phase::cancelled;
      return std::nullopt;
    }
    shared_secret_ = *shared;
    const std::string local_pub_b64 = base64_encode(ephemeral_.public_key, false);
    const std::string init_u = is_initiator_ ? local_user_ : peer_user_;
    const std::string init_d = is_initiator_ ? local_device_ : peer_device_;
    const std::string init_k = is_initiator_ ? local_pub_b64 : std::string(peer_pub_b64);
    const std::string resp_u = is_initiator_ ? peer_user_ : local_user_;
    const std::string resp_d = is_initiator_ ? peer_device_ : local_device_;
    const std::string resp_k = is_initiator_ ? std::string(peer_pub_b64) : local_pub_b64;
    const std::string sas_info = "MATRIX_KEY_VERIFICATION_SAS|" + init_u + "|" + init_d + "|" +
                                 init_k + "|" + resp_u + "|" + resp_d + "|" + resp_k + "|" +
                                 txn_id_;
    sas_ = derive_sas(shared_secret_, sas_info);
    phase_ = sas_phase::key_exchanged;
    return local_pub_b64;
  }

  // Compute m.key.verification.mac tags for our Ed25519 device key.
  [[nodiscard]] std::optional<sas_mac_pair> compute_local_mac(
      std::string_view local_ed25519_b64) const {
    if (phase_ != sas_phase::key_exchanged && phase_ != sas_phase::done)
      return std::nullopt;
    const std::string base_info = "MATRIX_KEY_VERIFICATION_MAC" + local_user_ + local_device_ +
                                  peer_user_ + peer_device_ + txn_id_;
    const std::string key_id = "ed25519:" + local_device_;
    return sas_mac_pair{
        compute_sas_mac_v2(shared_secret_, base_info + key_id, local_ed25519_b64),
        compute_sas_mac_v2(shared_secret_, base_info + "KEY_IDS", key_id),
    };
  }

  // Verify peer's m.key.verification.mac tags in constant time and finalize verification.
  [[nodiscard]] bool verify_peer_mac(std::string_view peer_ed25519_b64,
                                     const sas_mac_pair &peer_mac) {
    if (phase_ != sas_phase::key_exchanged)
      return false;
    const std::string base_info = "MATRIX_KEY_VERIFICATION_MAC" + peer_user_ + peer_device_ +
                                  local_user_ + local_device_ + txn_id_;
    const std::string key_id = "ed25519:" + peer_device_;
    const std::string exp_dev =
        compute_sas_mac_v2(shared_secret_, base_info + key_id, peer_ed25519_b64);
    const std::string exp_ids = compute_sas_mac_v2(shared_secret_, base_info + "KEY_IDS", key_id);

    auto eq_str = [](std::string_view x, std::string_view y) {
      return constant_time_equal(
          std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(x.data()), x.size()),
          std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(y.data()),
                                        y.size()));
    };
    if (!eq_str(exp_dev, peer_mac.device_key_mac) || !eq_str(exp_ids, peer_mac.keys_mac)) {
      phase_ = sas_phase::cancelled;
      return false;
    }
    phase_ = sas_phase::done;
    return true;
  }

  [[nodiscard]] sas_phase phase() const noexcept { return phase_; }
  [[nodiscard]] const sas_result &sas() const noexcept { return sas_; }
  [[nodiscard]] const std::string &transaction_id() const noexcept { return txn_id_; }

 private:
  [[nodiscard]] static std::string compute_commitment(std::string_view pub_b64,
                                                      std::string_view start_json) {
    std::string combined;
    combined.reserve(pub_b64.size() + start_json.size());
    combined.append(pub_b64);
    combined.append(start_json);
    const auto h = sha256(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t *>(combined.data()), combined.size()));
    return base64_encode(h, false);
  }

  std::string txn_id_;
  std::string local_user_;
  std::string local_device_;
  std::string peer_user_;
  std::string peer_device_;
  std::string start_canonical_json_;
  std::string commitment_b64_;
  bool is_initiator_ = false;
  x25519_keypair ephemeral_{};
  key32 peer_pub_{};
  key32 shared_secret_{};
  sas_result sas_{};
  sas_phase phase_ = sas_phase::idle;
};

// ---------------------------------------------------------------------------
// Cross-Signing Bundle (MSK, SSK, USK) and Trust Chain Verification
// ---------------------------------------------------------------------------

struct cross_signing_bundle {
  ed25519_keypair master{};
  ed25519_keypair self_signing{};
  ed25519_keypair user_signing{};
  std::string ssk_sig_by_master;
  std::string usk_sig_by_master;

  [[nodiscard]] static cross_signing_bundle create(std::string_view user_id) {
    cross_signing_bundle b;
    b.master = generate_ed25519_keypair();
    b.self_signing = generate_ed25519_keypair();
    b.user_signing = generate_ed25519_keypair();
    b.ssk_sig_by_master = b.sign_with_master(b.canonical_subkey(user_id, "self_signing", b.self_signing.public_key));
    b.usk_sig_by_master = b.sign_with_master(b.canonical_subkey(user_id, "user_signing", b.user_signing.public_key));
    return b;
  }

  // Reconstruct full cross-signing identity & master signatures from decrypted SSSS Ed25519 seeds.
  [[nodiscard]] static cross_signing_bundle from_seeds(std::string_view user_id,
                                                       const key32 &master_seed,
                                                       const key32 &self_signing_seed,
                                                       const key32 &user_signing_seed) {
    cross_signing_bundle b;
    b.master.seed = master_seed;
    b.master.public_key = ed25519_public_from_seed(master_seed);
    b.self_signing.seed = self_signing_seed;
    b.self_signing.public_key = ed25519_public_from_seed(self_signing_seed);
    b.user_signing.seed = user_signing_seed;
    b.user_signing.public_key = ed25519_public_from_seed(user_signing_seed);
    b.ssk_sig_by_master =
        b.sign_with_master(b.canonical_subkey(user_id, "self_signing", b.self_signing.public_key));
    b.usk_sig_by_master =
        b.sign_with_master(b.canonical_subkey(user_id, "user_signing", b.user_signing.public_key));
    return b;
  }

  [[nodiscard]] std::string master_b64() const { return base64_encode(master.public_key, false); }
  [[nodiscard]] std::string self_signing_b64() const {
    return base64_encode(self_signing.public_key, false);
  }
  [[nodiscard]] std::string user_signing_b64() const {
    return base64_encode(user_signing.public_key, false);
  }

  [[nodiscard]] static std::string canonical_subkey(std::string_view user_id,
                                                    std::string_view usage,
                                                    const key32 &pub) {
    const std::string pub_b64 = base64_encode(pub, false);
    return "{\"keys\":{\"ed25519:" + pub_b64 + "\":\"" + pub_b64 + "\"},\"usage\":[\"" +
           std::string(usage) + "\"],\"user_id\":\"" + std::string(user_id) + "\"}";
  }

  [[nodiscard]] std::string sign_with_master(std::string_view canonical_json) const {
    const std::span<const std::uint8_t> bytes(
        reinterpret_cast<const std::uint8_t *>(canonical_json.data()), canonical_json.size());
    return base64_encode(ed25519_sign(master.seed, bytes), false);
  }

  [[nodiscard]] std::string sign_own_device(std::string_view device_canonical_json) const {
    const std::span<const std::uint8_t> bytes(
        reinterpret_cast<const std::uint8_t *>(device_canonical_json.data()),
        device_canonical_json.size());
    return base64_encode(ed25519_sign(self_signing.seed, bytes), false);
  }

  [[nodiscard]] std::string sign_peer_master(std::string_view peer_master_canonical_json) const {
    const std::span<const std::uint8_t> bytes(
        reinterpret_cast<const std::uint8_t *>(peer_master_canonical_json.data()),
        peer_master_canonical_json.size());
    return base64_encode(ed25519_sign(user_signing.seed, bytes), false);
  }

  [[nodiscard]] bool verify_device_chain(std::string_view user_id,
                                         std::string_view device_canonical_json,
                                         std::string_view device_sig_by_ssk) const {
    const std::string ssk_canon = canonical_subkey(user_id, "self_signing", self_signing.public_key);
    if (!olm::verify_canonical_signature(master_b64(), ssk_canon, ssk_sig_by_master))
      return false;
    return olm::verify_canonical_signature(self_signing_b64(), device_canonical_json,
                                           device_sig_by_ssk);
  }
};

// ---------------------------------------------------------------------------
// Matrix SSSS (m.secret_storage.v1.aes-hmac-sha2)
// ---------------------------------------------------------------------------

struct ssss_encrypted_secret {
  std::string iv_b64;
  std::string ciphertext_b64;
  std::string mac_b64;
};

[[nodiscard]] inline ssss_encrypted_secret ssss_encrypt(
    std::span<const std::uint8_t, 32> ssss_key, std::string_view secret_name,
    std::string_view plaintext_secret) {
  std::array<std::uint8_t, 16> iv{};
  random_bytes(iv);
  iv[8] &= 0x7Fu;  // Matrix spec: clear bit 63 to prevent 64-bit counter overflow.

  const std::span<const std::uint8_t> info_bytes(
      reinterpret_cast<const std::uint8_t *>(secret_name.data()), secret_name.size());
  const byte_vec okm = hkdf_sha256({}, ssss_key, info_bytes, 64);
  std::array<std::uint8_t, 32> aes_key{};
  std::array<std::uint8_t, 32> mac_key{};
  std::copy_n(okm.begin(), 32, aes_key.begin());
  std::copy_n(okm.begin() + 32, 32, mac_key.begin());

  const std::span<const std::uint8_t> pt(
      reinterpret_cast<const std::uint8_t *>(plaintext_secret.data()), plaintext_secret.size());
  const byte_vec ct = aes256_ctr_crypt(aes_key, iv, pt);
  const sha256_digest mac = hmac_sha256(mac_key, ct);

  secure_zero(aes_key);
  secure_zero(mac_key);
  return {base64_encode(iv, false), base64_encode(ct, false), base64_encode(mac, false)};
}

[[nodiscard]] inline std::optional<std::string> ssss_decrypt(
    std::span<const std::uint8_t, 32> ssss_key, std::string_view secret_name,
    const ssss_encrypted_secret &enc) {
  const auto iv = base64_decode(enc.iv_b64);
  const auto ct = base64_decode(enc.ciphertext_b64);
  const auto mac = base64_decode(enc.mac_b64);
  if (!iv || iv->size() != 16 || !ct || !mac || mac->size() != 32)
    return std::nullopt;

  const std::span<const std::uint8_t> info_bytes(
      reinterpret_cast<const std::uint8_t *>(secret_name.data()), secret_name.size());
  const byte_vec okm = hkdf_sha256({}, ssss_key, info_bytes, 64);
  std::array<std::uint8_t, 32> aes_key{};
  std::array<std::uint8_t, 32> mac_key{};
  std::copy_n(okm.begin(), 32, aes_key.begin());
  std::copy_n(okm.begin() + 32, 32, mac_key.begin());

  const sha256_digest expected_mac = hmac_sha256(mac_key, *ct);
  if (!constant_time_equal(expected_mac, *mac)) {
    secure_zero(aes_key);
    secure_zero(mac_key);
    return std::nullopt;
  }

  const byte_vec pt =
      aes256_ctr_crypt(aes_key, std::span<const std::uint8_t, 16>(iv->data(), 16), *ct);
  secure_zero(aes_key);
  secure_zero(mac_key);
  return std::string(reinterpret_cast<const char *>(pt.data()), pt.size());
}

[[nodiscard]] inline key32 derive_ssss_key_from_passphrase(std::string_view passphrase,
                                                           std::string_view salt,
                                                           std::uint32_t iterations = 5000) {
  const std::span<const std::uint8_t> pw(
      reinterpret_cast<const std::uint8_t *>(passphrase.data()), passphrase.size());
  const std::span<const std::uint8_t> sl(
      reinterpret_cast<const std::uint8_t *>(salt.data()), salt.size());
  const byte_vec dk = pbkdf2_hmac_sha512(pw, sl, iterations, 32);
  key32 out{};
  std::copy_n(dk.begin(), 32, out.begin());
  return out;
}

// ---------------------------------------------------------------------------
// Matrix Encrypted Media Attachments (v2: AES-256-CTR + SHA-256)
// ---------------------------------------------------------------------------

struct encrypted_attachment {
  byte_vec ciphertext;
  std::string key_b64url;
  std::string iv_b64;
  std::string sha256_b64;
};

[[nodiscard]] inline encrypted_attachment encrypt_matrix_attachment(
    std::span<const std::uint8_t> plaintext) {
  key32 key{};
  random_bytes(key);
  std::array<std::uint8_t, 16> iv{};
  random_bytes(std::span<std::uint8_t>(iv.data(), 8));  // Lower 8 bytes zero per Matrix spec.
  byte_vec ct = aes256_ctr_crypt(key, iv, plaintext);
  const sha256_digest digest = sha256(ct);
  return {std::move(ct), base64url_encode(key), base64_encode(iv, false),
          base64_encode(digest, false)};
}

[[nodiscard]] inline std::optional<byte_vec> decrypt_matrix_attachment(
    std::span<const std::uint8_t> ciphertext, std::string_view key_b64url, std::string_view iv_b64,
    std::string_view expected_sha256_b64) {
  const auto key = base64_decode(key_b64url);
  const auto iv = base64_decode(iv_b64);
  const auto exp_hash = base64_decode(expected_sha256_b64);
  if (!key || key->size() != 32 || !iv || iv->size() != 16 || !exp_hash || exp_hash->size() != 32)
    return std::nullopt;
  const sha256_digest actual = sha256(ciphertext);
  if (!constant_time_equal(actual, *exp_hash))
    return std::nullopt;
  return aes256_ctr_crypt(std::span<const std::uint8_t, 32>(key->data(), 32),
                          std::span<const std::uint8_t, 16>(iv->data(), 16), ciphertext);
}

// ---------------------------------------------------------------------------
// Milestone 34: Matrix Server-Side Key Backup
// (m.megolm_backup.v1.curve25519-aes-sha2: ephemeral X25519 + HKDF-SHA256 +
// AES-256-CBC + 8-byte truncated HMAC-SHA256)
// ---------------------------------------------------------------------------

struct megolm_backup_ciphertext {
  std::string ephemeral_b64;
  std::string ciphertext_b64;
  std::string mac_b64;
};

// Deterministically derive a Curve25519 backup keypair from a 32-byte SSSS recovery key.
[[nodiscard]] inline x25519_keypair megolm_backup_keypair_from_secret(
    std::span<const std::uint8_t, 32> raw_secret) noexcept {
  x25519_keypair kp{};
  std::copy(raw_secret.begin(), raw_secret.end(), kp.secret.begin());
  kp.secret[0] &= 248u;
  kp.secret[31] = static_cast<std::uint8_t>((kp.secret[31] & 127u) | 64u);
  kp.public_key = x25519_public_from_secret(kp.secret);
  return kp;
}

[[nodiscard]] inline std::optional<megolm_backup_ciphertext> encrypt_megolm_backup_session(
    std::span<const std::uint8_t, 32> backup_public_key, std::string_view session_data_json) {
  const x25519_keypair eph = generate_x25519_keypair();
  const auto shared = x25519_ecdh(eph.secret, backup_public_key);
  if (!shared)
    return std::nullopt;

  // Matrix Spec: HKDF-SHA256 with empty salt and empty info -> 80 bytes (32B AES, 32B MAC, 16B IV).
  const byte_vec okm = hkdf_sha256({}, *shared, {}, 80);
  std::array<std::uint8_t, 32> aes_key{};
  std::array<std::uint8_t, 32> mac_key{};
  std::array<std::uint8_t, 16> iv{};
  std::copy_n(okm.begin(), 32, aes_key.begin());
  std::copy_n(okm.begin() + 32, 32, mac_key.begin());
  std::copy_n(okm.begin() + 64, 16, iv.begin());

  const std::span<const std::uint8_t> pt(
      reinterpret_cast<const std::uint8_t *>(session_data_json.data()), session_data_json.size());
  const byte_vec ct = aes256_cbc_encrypt(aes_key, iv, pt);
  const sha256_digest full_mac = hmac_sha256(mac_key, ct);
  const std::span<const std::uint8_t> mac8(full_mac.data(), 8);

  secure_zero(aes_key);
  secure_zero(mac_key);
  return megolm_backup_ciphertext{
      base64_encode(eph.public_key, false),
      base64_encode(ct, false),
      base64_encode(mac8, false),
  };
}

[[nodiscard]] inline std::optional<std::string> decrypt_megolm_backup_session(
    std::span<const std::uint8_t, 32> backup_secret_key, const megolm_backup_ciphertext &enc) {
  const auto eph = base64_decode(enc.ephemeral_b64);
  const auto ct = base64_decode(enc.ciphertext_b64);
  const auto mac = base64_decode(enc.mac_b64);
  if (!eph || eph->size() != 32 || !ct || ct->empty() || !mac || mac->size() != 8)
    return std::nullopt;

  key32 sec{};
  std::copy(backup_secret_key.begin(), backup_secret_key.end(), sec.begin());
  sec[0] &= 248u;
  sec[31] = static_cast<std::uint8_t>((sec[31] & 127u) | 64u);

  const auto shared =
      x25519_ecdh(sec, std::span<const std::uint8_t, 32>(eph->data(), 32));
  secure_zero(sec);
  if (!shared)
    return std::nullopt;

  const byte_vec okm = hkdf_sha256({}, *shared, {}, 80);
  std::array<std::uint8_t, 32> aes_key{};
  std::array<std::uint8_t, 32> mac_key{};
  std::array<std::uint8_t, 16> iv{};
  std::copy_n(okm.begin(), 32, aes_key.begin());
  std::copy_n(okm.begin() + 32, 32, mac_key.begin());
  std::copy_n(okm.begin() + 64, 16, iv.begin());

  const sha256_digest full_mac = hmac_sha256(mac_key, *ct);
  const std::span<const std::uint8_t> expected8(full_mac.data(), 8);
  if (!constant_time_equal(expected8, *mac)) {
    secure_zero(aes_key);
    secure_zero(mac_key);
    return std::nullopt;
  }

  const auto pt = aes256_cbc_decrypt(aes_key, iv, *ct);
  secure_zero(aes_key);
  secure_zero(mac_key);
  if (!pt)
    return std::nullopt;
  return std::string(reinterpret_cast<const char *>(pt->data()), pt->size());
}

}  // namespace pchat::crypto::e2ee
