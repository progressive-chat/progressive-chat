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

// Official Matrix 4S Recovery Key Base58 Codec:
// [0x8B, 0x01][32B raw key][1B XOR parity] -> Base58 grouped in 4-char blocks (`EsT...`).
[[nodiscard]] inline std::string encode_matrix_recovery_key(
    std::span<const std::uint8_t, 32> raw_key) {
  static constexpr std::string_view kB58 =
      "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";
  std::array<std::uint8_t, 35> buf{};
  buf[0] = 0x8Bu;
  buf[1] = 0x01u;
  std::copy(raw_key.begin(), raw_key.end(), buf.begin() + 2);
  std::uint8_t parity = 0u;
  for (std::size_t i = 0; i < 34u; ++i)
    parity ^= buf[i];
  buf[34] = parity;

  std::vector<std::uint8_t> digits(1, 0u);
  for (std::uint8_t b : buf) {
    int carry = static_cast<int>(b);
    for (auto &d : digits) {
      carry += static_cast<int>(d) << 8;
      d = static_cast<std::uint8_t>(carry % 58);
      carry /= 58;
    }
    while (carry > 0) {
      digits.push_back(static_cast<std::uint8_t>(carry % 58));
      carry /= 58;
    }
  }
  std::string raw_b58;
  for (std::size_t i = 0; i < buf.size() && buf[i] == 0u; ++i)
    raw_b58.push_back('1');
  for (auto it = digits.rbegin(); it != digits.rend(); ++it)
    raw_b58.push_back(kB58[*it]);

  std::string grouped;
  for (std::size_t i = 0; i < raw_b58.size(); ++i) {
    if (i > 0u && (i % 4u) == 0u)
      grouped.push_back(' ');
    grouped.push_back(raw_b58[i]);
  }
  return grouped;
}

[[nodiscard]] inline std::optional<key32> decode_matrix_recovery_key(
    std::string_view formatted_key) {
  static constexpr std::string_view kB58 =
      "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";
  std::vector<std::uint8_t> bytes(1, 0u);
  std::size_t leading_ones = 0;
  bool seen_non_one = false;
  for (char c : formatted_key) {
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
      continue;
    const std::size_t pos = kB58.find(c);
    if (pos == std::string_view::npos)
      return std::nullopt;
    if (!seen_non_one && c == '1') {
      ++leading_ones;
      continue;
    }
    seen_non_one = true;
    int carry = static_cast<int>(pos);
    for (auto &b : bytes) {
      carry += static_cast<int>(b) * 58;
      b = static_cast<std::uint8_t>(carry & 0xFF);
      carry >>= 8;
    }
    while (carry > 0) {
      bytes.push_back(static_cast<std::uint8_t>(carry & 0xFF));
      carry >>= 8;
    }
  }
  std::vector<std::uint8_t> out(leading_ones, 0u);
  for (auto it = bytes.rbegin(); it != bytes.rend(); ++it)
    out.push_back(*it);
  if (out.size() != 35u || out[0] != 0x8Bu || out[1] != 0x01u)
    return std::nullopt;
  std::uint8_t parity = 0u;
  for (std::size_t i = 0; i < 34u; ++i)
    parity ^= out[i];
  if (parity != out[34])
    return std::nullopt;
  key32 k{};
  std::copy_n(out.begin() + 2, 32u, k.begin());
  return k;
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

// ---------------------------------------------------------------------------
// Milestone 109: Pure C++26 MLS (RFC 9420) Group E2EE Engine (0% Rust)
// Ciphersuite: MLS_128_DHKEMX25519_AES256CTR_HMACSHA256_Ed25519
// Implements: KeyPackage (Ed25519-signed), Left-Balanced Binary Ratchet Tree
// & TreeKEM update_path, RFC 9420 Section 8 HKDF-Expand-Label ("MLS 1.0 ") Key
// Schedule, Welcome (X25519 ECDH encrypted joiner_secret), Commit with
// confirmation_tag, MLS-Exporter, and authenticated application messages.
// ---------------------------------------------------------------------------
export namespace pchat::crypto::mls {

[[nodiscard]] inline byte_vec hkdf_expand_label(std::span<const std::uint8_t> secret,
                                                std::string_view label,
                                                std::span<const std::uint8_t> context,
                                                std::size_t length) {
  const std::string full_label = "MLS 1.0 " + std::string(label);
  byte_vec info;
  info.reserve(2u + 1u + full_label.size() + 2u + context.size());
  info.push_back(static_cast<std::uint8_t>((length >> 8) & 0xFFu));
  info.push_back(static_cast<std::uint8_t>(length & 0xFFu));
  info.push_back(static_cast<std::uint8_t>(full_label.size() & 0xFFu));
  info.insert(info.end(), full_label.begin(), full_label.end());
  info.push_back(static_cast<std::uint8_t>((context.size() >> 8) & 0xFFu));
  info.push_back(static_cast<std::uint8_t>(context.size() & 0xFFu));
  info.insert(info.end(), context.begin(), context.end());
  return hkdf_sha256({}, secret, info, length);
}

[[nodiscard]] inline sha256_digest derive_secret(std::span<const std::uint8_t> secret,
                                                 std::string_view label) {
  const byte_vec out = hkdf_expand_label(secret, label, {}, 32);
  sha256_digest d{};
  std::copy_n(out.begin(), 32, d.begin());
  return d;
}

struct mls_key_package {
  std::string credential_id;
  key32 init_key_pub{};
  key32 encryption_key_pub{};
  key32 signature_key_pub{};
  sig64 signature{};

  [[nodiscard]] byte_vec tbs_bytes() const {
    byte_vec out;
    out.reserve(credential_id.size() + 97u);
    out.insert(out.end(), credential_id.begin(), credential_id.end());
    out.push_back(0x00u);
    out.insert(out.end(), init_key_pub.begin(), init_key_pub.end());
    out.insert(out.end(), encryption_key_pub.begin(), encryption_key_pub.end());
    out.insert(out.end(), signature_key_pub.begin(), signature_key_pub.end());
    return out;
  }

  [[nodiscard]] bool verify() const noexcept {
    if (credential_id.empty())
      return false;
    auto nonzero = [](const key32 &k) noexcept {
      std::uint8_t acc = 0;
      for (std::uint8_t b : k)
        acc |= b;
      return acc != 0;
    };
    if (!nonzero(init_key_pub) || !nonzero(encryption_key_pub) || !nonzero(signature_key_pub))
      return false;
    const byte_vec tbs = tbs_bytes();
    return ed25519_verify(signature_key_pub, tbs, signature);
  }

  [[nodiscard]] std::string ref_hash_hex() const {
    const byte_vec tbs = tbs_bytes();
    const auto d = sha256(tbs);
    return to_hex(d);
  }
};

struct mls_identity {
  std::string credential_id;
  x25519_keypair init_kp{};
  x25519_keypair enc_kp{};
  ed25519_keypair sig_kp{};

  [[nodiscard]] static mls_identity generate(std::string cred_id) {
    mls_identity id;
    id.credential_id = std::move(cred_id);
    id.init_kp = generate_x25519_keypair();
    id.enc_kp = generate_x25519_keypair();
    id.sig_kp = generate_ed25519_keypair();
    return id;
  }

  [[nodiscard]] mls_key_package make_key_package() const {
    mls_key_package kp;
    kp.credential_id = credential_id;
    kp.init_key_pub = init_kp.public_key;
    kp.encryption_key_pub = enc_kp.public_key;
    kp.signature_key_pub = sig_kp.public_key;
    const byte_vec tbs = kp.tbs_bytes();
    kp.signature = ed25519_sign(sig_kp.seed, tbs);
    return kp;
  }
};

struct mls_tree_node {
  bool blank = true;
  bool is_leaf = false;
  std::string credential_id;
  key32 encryption_pub{};
  key32 signature_pub{};
};

class mls_ratchet_tree {
 public:
  std::uint32_t add_leaf(const mls_key_package &kp) {
    for (std::uint32_t i = 0; i < leaf_count_; ++i) {
      if (nodes_[2u * i].blank) {
        fill_leaf(2u * i, kp);
        return i;
      }
    }
    const std::uint32_t idx = leaf_count_++;
    const std::size_t needed = (leaf_count_ == 0) ? 0u : (2u * leaf_count_ - 1u);
    if (nodes_.size() < needed)
      nodes_.resize(needed);
    fill_leaf(2u * idx, kp);
    return idx;
  }

  bool blank_leaf_by_credential(std::string_view cred) {
    for (std::uint32_t i = 0; i < leaf_count_; ++i) {
      auto &n = nodes_[2u * i];
      if (!n.blank && n.credential_id == cred) {
        n = {};
        n.is_leaf = true;
        // Blank parent path to force post-compromise regeneration on commit.
        for (std::uint32_t p : direct_path(i))
          if (p < nodes_.size())
            nodes_[p] = {};
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] std::optional<std::uint32_t> find_leaf(std::string_view cred) const noexcept {
    for (std::uint32_t i = 0; i < leaf_count_; ++i) {
      const auto &n = nodes_[2u * i];
      if (!n.blank && n.credential_id == cred)
        return i;
    }
    return std::nullopt;
  }

  [[nodiscard]] const mls_tree_node *leaf_node(std::uint32_t leaf_idx) const noexcept {
    const std::size_t ni = 2u * leaf_idx;
    if (leaf_idx >= leaf_count_ || ni >= nodes_.size() || nodes_[ni].blank)
      return nullptr;
    return &nodes_[ni];
  }

  [[nodiscard]] std::vector<std::uint32_t> direct_path(std::uint32_t leaf_idx) const {
    std::vector<std::uint32_t> path;
    if (leaf_count_ <= 1u || leaf_idx >= leaf_count_)
      return path;
    const std::uint32_t n = 2u * leaf_count_ - 1u;
    std::uint32_t x = 2u * leaf_idx;
    const std::uint32_t r = root_index(leaf_count_);
    while (x != r) {
      x = parent_index(x, n);
      if (x < n)
        path.push_back(x);
      else
        break;
    }
    return path;
  }

  // TreeKEM UpdatePath: generate fresh leaf secret, derive path secrets up to root, return commit_secret.
  [[nodiscard]] sha256_digest update_path(std::uint32_t committer_leaf) {
    sha256_digest secret{};
    random_bytes(secret);
    if (committer_leaf < leaf_count_) {
      auto &ln = nodes_[2u * committer_leaf];
      const key32 leaf_pub = x25519_public_from_secret(secret);
      ln.encryption_pub = leaf_pub;
    }
    for (std::uint32_t p : direct_path(committer_leaf)) {
      secret = derive_secret(secret, "path");
      if (p < nodes_.size()) {
        nodes_[p].blank = false;
        nodes_[p].is_leaf = false;
        nodes_[p].encryption_pub = x25519_public_from_secret(secret);
      }
    }
    return derive_secret(secret, "path");
  }

  [[nodiscard]] sha256_digest tree_hash() const {
    if (leaf_count_ == 0)
      return sha256("empty-mls-tree");
    return hash_subtree(root_index(leaf_count_), 2u * leaf_count_ - 1u);
  }

  [[nodiscard]] std::size_t active_member_count() const noexcept {
    std::size_t c = 0;
    for (std::uint32_t i = 0; i < leaf_count_; ++i)
      if (!nodes_[2u * i].blank)
        ++c;
    return c;
  }

  [[nodiscard]] std::vector<std::string> active_credentials() const {
    std::vector<std::string> out;
    for (std::uint32_t i = 0; i < leaf_count_; ++i)
      if (!nodes_[2u * i].blank)
        out.push_back(nodes_[2u * i].credential_id);
    return out;
  }

  [[nodiscard]] std::uint32_t leaf_count() const noexcept { return leaf_count_; }

 private:
  std::vector<mls_tree_node> nodes_;
  std::uint32_t leaf_count_ = 0;

  void fill_leaf(std::size_t ni, const mls_key_package &kp) {
    nodes_[ni].blank = false;
    nodes_[ni].is_leaf = true;
    nodes_[ni].credential_id = kp.credential_id;
    nodes_[ni].encryption_pub = kp.encryption_key_pub;
    nodes_[ni].signature_pub = kp.signature_key_pub;
  }

  [[nodiscard]] static std::uint32_t level(std::uint32_t x) noexcept {
    if ((x & 1u) == 0u)
      return 0;
    std::uint32_t k = 0;
    while (((x >> k) & 1u) == 1u)
      ++k;
    return k;
  }

  [[nodiscard]] static std::uint32_t root_index(std::uint32_t leaves) noexcept {
    if (leaves <= 1u)
      return 0;
    const std::uint32_t n = 2u * leaves - 1u;
    std::uint32_t r = 1;
    while ((r << 1) <= n)
      r <<= 1;
    return r - 1u;
  }

  [[nodiscard]] static std::uint32_t left_child(std::uint32_t x) noexcept {
    const std::uint32_t k = level(x);
    return k == 0 ? x : (x ^ (1u << (k - 1u)));
  }

  [[nodiscard]] static std::uint32_t right_child(std::uint32_t x, std::uint32_t n) noexcept {
    const std::uint32_t k = level(x);
    if (k == 0)
      return x;
    std::uint32_t r = x ^ (3u << (k - 1u));
    while (r >= n)
      r = left_child(r);
    return r;
  }

  [[nodiscard]] static std::uint32_t parent_step(std::uint32_t x) noexcept {
    const std::uint32_t k = level(x);
    const std::uint32_t b = (x >> (k + 1u)) & 1u;
    return (x | (1u << k)) ^ (b << (k + 1u));
  }

  [[nodiscard]] static std::uint32_t parent_index(std::uint32_t x, std::uint32_t n) noexcept {
    std::uint32_t p = parent_step(x);
    while (p >= n)
      p = parent_step(p);
    return p;
  }

  [[nodiscard]] sha256_digest hash_subtree(std::uint32_t x, std::uint32_t n) const {
    if (x >= nodes_.size())
      return sha256("blank");
    const auto &node = nodes_[x];
    byte_vec buf;
    if ((x & 1u) == 0u) {
      buf.push_back(0x01u);  // Leaf node tag
      if (!node.blank) {
        buf.insert(buf.end(), node.credential_id.begin(), node.credential_id.end());
        buf.insert(buf.end(), node.encryption_pub.begin(), node.encryption_pub.end());
        buf.insert(buf.end(), node.signature_pub.begin(), node.signature_pub.end());
      }
      return sha256(buf);
    }
    const auto lh = hash_subtree(left_child(x), n);
    const auto rh = hash_subtree(right_child(x, n), n);
    buf.push_back(0x02u);  // Parent node tag
    if (!node.blank)
      buf.insert(buf.end(), node.encryption_pub.begin(), node.encryption_pub.end());
    buf.insert(buf.end(), lh.begin(), lh.end());
    buf.insert(buf.end(), rh.begin(), rh.end());
    return sha256(buf);
  }
};

struct mls_epoch_secrets {
  sha256_digest init_secret{};
  sha256_digest joiner_secret{};
  sha256_digest epoch_secret{};
  sha256_digest encryption_secret{};
  sha256_digest exporter_secret{};
  sha256_digest confirmation_key{};
  sha256_digest membership_key{};
  sha256_digest resumption_psk{};
  sha256_digest confirmed_transcript_hash{};

  [[nodiscard]] static mls_epoch_secrets from_joiner(
      std::span<const std::uint8_t, 32> joiner,
      std::span<const std::uint8_t, 32> group_context_hash,
      std::span<const std::uint8_t, 32> transcript_hash) {
    mls_epoch_secrets s;
    std::copy(joiner.begin(), joiner.end(), s.joiner_secret.begin());
    std::copy(transcript_hash.begin(), transcript_hash.end(),
              s.confirmed_transcript_hash.begin());
    const byte_vec ep = hkdf_expand_label(s.joiner_secret, "epoch", group_context_hash, 32);
    std::copy_n(ep.begin(), 32, s.epoch_secret.begin());
    s.init_secret = derive_secret(s.epoch_secret, "init");
    s.encryption_secret = derive_secret(s.epoch_secret, "encryption");
    s.exporter_secret = derive_secret(s.epoch_secret, "exporter");
    s.confirmation_key = derive_secret(s.epoch_secret, "confirmation");
    s.membership_key = derive_secret(s.epoch_secret, "membership");
    s.resumption_psk = derive_secret(s.epoch_secret, "resumption");
    return s;
  }

  [[nodiscard]] static mls_epoch_secrets advance(
      std::span<const std::uint8_t, 32> prev_init_secret,
      std::span<const std::uint8_t, 32> commit_secret,
      std::span<const std::uint8_t, 32> group_context_hash,
      std::span<const std::uint8_t, 32> transcript_hash) {
    const byte_vec intermediate = hkdf_sha256(prev_init_secret, commit_secret, {}, 32);
    const byte_vec joiner_vec = hkdf_expand_label(intermediate, "joiner", group_context_hash, 32);
    sha256_digest joiner{};
    std::copy_n(joiner_vec.begin(), 32, joiner.begin());
    return from_joiner(joiner, group_context_hash, transcript_hash);
  }

  [[nodiscard]] std::string confirmation_tag_hex() const {
    const auto tag = hmac_sha256(confirmation_key, confirmed_transcript_hash);
    return to_hex(tag);
  }

  [[nodiscard]] byte_vec export_secret(std::string_view label,
                                       std::span<const std::uint8_t> context,
                                       std::size_t length) const {
    const auto derived = derive_secret(exporter_secret, label);
    const auto ctx_hash = sha256(context);
    return hkdf_expand_label(derived, "exported", ctx_hash, length);
  }
};

struct mls_welcome_package {
  std::string group_id;
  std::uint64_t epoch = 0;
  std::string target_credential;
  key32 sender_ephemeral_pub{};
  byte_vec encrypted_joiner{};
  sha256_digest mac{};
  sha256_digest group_context_hash{};
  sha256_digest transcript_hash{};
  std::string confirmation_tag_hex;
};

struct mls_commit_result {
  bool ok = false;
  std::string group_id;
  std::uint64_t new_epoch = 0;
  std::string tree_hash_hex;
  std::string confirmation_tag_hex;
  std::vector<mls_welcome_package> welcomes;
  std::string error;
};

struct mls_ciphertext {
  std::string group_id;
  std::uint64_t epoch = 0;
  std::uint32_t sender_leaf = 0;
  std::uint32_t generation = 0;
  byte_vec body;
  sha256_digest mac{};
  sig64 signature{};
};

class mls_group {
 public:
  [[nodiscard]] static mls_group create(std::string group_id, mls_identity creator) {
    mls_group g;
    g.group_id_ = std::move(group_id);
    g.self_id_ = std::move(creator);
    const auto kp = g.self_id_.make_key_package();
    g.self_leaf_ = g.tree_.add_leaf(kp);
    g.epoch_ = 0;
    sha256_digest init_seed{};
    random_bytes(init_seed);
    const auto gch = g.compute_group_context_hash();
    const auto th = sha256(g.group_id_ + ":epoch0");
    g.secrets_ = mls_epoch_secrets::from_joiner(init_seed, gch, th);
    return g;
  }

  bool stage_add(const mls_key_package &kp) {
    if (!kp.verify())
      return false;
    if (tree_.find_leaf(kp.credential_id).has_value())
      return false;
    pending_adds_.push_back(kp);
    return true;
  }

  bool stage_remove(std::string_view credential_id) {
    if (credential_id == self_id_.credential_id)
      return false;
    if (!tree_.find_leaf(credential_id).has_value())
      return false;
    pending_removes_.emplace_back(credential_id);
    return true;
  }

  [[nodiscard]] mls_commit_result commit() {
    mls_commit_result res;
    res.group_id = group_id_;
    std::vector<mls_key_package> newly_added;
    for (const auto &rem : pending_removes_)
      (void)tree_.blank_leaf_by_credential(rem);
    for (const auto &kp : pending_adds_) {
      if (kp.verify() && !tree_.find_leaf(kp.credential_id).has_value()) {
        (void)tree_.add_leaf(kp);
        newly_added.push_back(kp);
      }
    }
    pending_removes_.clear();
    pending_adds_.clear();

    const sha256_digest commit_secret = tree_.update_path(self_leaf_);
    ++epoch_;
    generation_ = 0;
    const auto gch = compute_group_context_hash();
    byte_vec t_in;
    t_in.insert(t_in.end(), secrets_.confirmed_transcript_hash.begin(),
                secrets_.confirmed_transcript_hash.end());
    t_in.insert(t_in.end(), gch.begin(), gch.end());
    const auto new_th = sha256(t_in);
    secrets_ = mls_epoch_secrets::advance(secrets_.init_secret, commit_secret, gch, new_th);

    res.ok = true;
    res.new_epoch = epoch_;
    res.tree_hash_hex = to_hex(tree_.tree_hash());
    res.confirmation_tag_hex = secrets_.confirmation_tag_hex();

    for (const auto &kp : newly_added) {
      const auto eph = generate_x25519_keypair();
      const auto shared = x25519_ecdh(eph.secret, kp.init_key_pub);
      if (!shared)
        continue;
      const byte_vec wk = hkdf_expand_label(*shared, "welcome", gch, 80);
      std::array<std::uint8_t, 32> aes_k{};
      std::array<std::uint8_t, 16> iv{};
      std::array<std::uint8_t, 32> mac_k{};
      std::copy_n(wk.begin(), 32, aes_k.begin());
      std::copy_n(wk.begin() + 32, 16, iv.begin());
      std::copy_n(wk.begin() + 48, 32, mac_k.begin());

      mls_welcome_package w;
      w.group_id = group_id_;
      w.epoch = epoch_;
      w.target_credential = kp.credential_id;
      w.sender_ephemeral_pub = eph.public_key;
      w.encrypted_joiner = aes256_ctr_crypt(aes_k, iv, secrets_.joiner_secret);
      w.mac = hmac_sha256(mac_k, w.encrypted_joiner);
      w.group_context_hash = gch;
      w.transcript_hash = new_th;
      w.confirmation_tag_hex = res.confirmation_tag_hex;
      res.welcomes.push_back(std::move(w));
    }
    return res;
  }

  [[nodiscard]] static std::optional<mls_group> join_from_welcome(
      const mls_welcome_package &w, mls_identity joiner_id, const mls_ratchet_tree &tree_snapshot) {
    const auto shared = x25519_ecdh(joiner_id.init_kp.secret, w.sender_ephemeral_pub);
    if (!shared)
      return std::nullopt;
    const byte_vec wk = hkdf_expand_label(*shared, "welcome", w.group_context_hash, 80);
    std::array<std::uint8_t, 32> aes_k{};
    std::array<std::uint8_t, 16> iv{};
    std::array<std::uint8_t, 32> mac_k{};
    std::copy_n(wk.begin(), 32, aes_k.begin());
    std::copy_n(wk.begin() + 32, 16, iv.begin());
    std::copy_n(wk.begin() + 48, 32, mac_k.begin());
    const auto expected_mac = hmac_sha256(mac_k, w.encrypted_joiner);
    if (!constant_time_equal(expected_mac, w.mac))
      return std::nullopt;
    const byte_vec plain_j = aes256_ctr_crypt(aes_k, iv, w.encrypted_joiner);
    if (plain_j.size() != 32u)
      return std::nullopt;
    sha256_digest joiner_sec{};
    std::copy_n(plain_j.begin(), 32, joiner_sec.begin());

    const auto leaf = tree_snapshot.find_leaf(joiner_id.credential_id);
    if (!leaf)
      return std::nullopt;
    mls_group g;
    g.group_id_ = w.group_id;
    g.self_id_ = std::move(joiner_id);
    g.tree_ = tree_snapshot;
    g.self_leaf_ = *leaf;
    g.epoch_ = w.epoch;
    g.secrets_ =
        mls_epoch_secrets::from_joiner(joiner_sec, w.group_context_hash, w.transcript_hash);
    if (g.secrets_.confirmation_tag_hex() != w.confirmation_tag_hex)
      return std::nullopt;
    return g;
  }

  [[nodiscard]] mls_ciphertext encrypt_application(std::string_view plaintext) {
    const std::uint32_t gen = generation_++;
    const auto km = derive_app_keys(self_leaf_, gen);
    mls_ciphertext ct;
    ct.group_id = group_id_;
    ct.epoch = epoch_;
    ct.sender_leaf = self_leaf_;
    ct.generation = gen;
    const std::span<const std::uint8_t> pt(
        reinterpret_cast<const std::uint8_t *>(plaintext.data()), plaintext.size());
    ct.body = aes256_ctr_crypt(km.aes_key, km.iv, pt);
    const byte_vec aad = build_aad(ct);
    ct.mac = hmac_sha256(km.mac_key, aad);
    ct.signature = ed25519_sign(self_id_.sig_kp.seed, aad);
    return ct;
  }

  [[nodiscard]] std::optional<std::string> decrypt_application(const mls_ciphertext &ct) const {
    if (ct.group_id != group_id_ || ct.epoch != epoch_)
      return std::nullopt;
    const auto *sender = tree_.leaf_node(ct.sender_leaf);
    if (!sender)
      return std::nullopt;
    const byte_vec aad = build_aad(ct);
    if (!ed25519_verify(sender->signature_pub, aad, ct.signature))
      return std::nullopt;
    const auto km = derive_app_keys(ct.sender_leaf, ct.generation);
    const auto expected_mac = hmac_sha256(km.mac_key, aad);
    if (!constant_time_equal(expected_mac, ct.mac))
      return std::nullopt;
    const byte_vec pt = aes256_ctr_crypt(km.aes_key, km.iv, ct.body);
    return std::string(pt.begin(), pt.end());
  }

  [[nodiscard]] std::string export_secret_hex(std::string_view label,
                                              std::size_t length = 32) const {
    const auto bytes = secrets_.export_secret(label, {}, length);
    return to_hex(bytes);
  }

  // Export an authenticated epoch-rekey Welcome package for an existing active member
  // after a Remove/Update Commit so surviving members advance to the new epoch cleanly.
  [[nodiscard]] std::optional<mls_welcome_package> export_welcome_for_member(
      const mls_key_package &member_kp) const {
    if (!member_kp.verify() || !tree_.find_leaf(member_kp.credential_id).has_value())
      return std::nullopt;
    const auto gch = compute_group_context_hash();
    const auto eph = generate_x25519_keypair();
    const auto shared = x25519_ecdh(eph.secret, member_kp.init_key_pub);
    if (!shared)
      return std::nullopt;
    const byte_vec wk = hkdf_expand_label(*shared, "welcome", gch, 80);
    std::array<std::uint8_t, 32> aes_k{};
    std::array<std::uint8_t, 16> iv{};
    std::array<std::uint8_t, 32> mac_k{};
    std::copy_n(wk.begin(), 32, aes_k.begin());
    std::copy_n(wk.begin() + 32, 16, iv.begin());
    std::copy_n(wk.begin() + 48, 32, mac_k.begin());

    mls_welcome_package w;
    w.group_id = group_id_;
    w.epoch = epoch_;
    w.target_credential = member_kp.credential_id;
    w.sender_ephemeral_pub = eph.public_key;
    w.encrypted_joiner = aes256_ctr_crypt(aes_k, iv, secrets_.joiner_secret);
    w.mac = hmac_sha256(mac_k, w.encrypted_joiner);
    w.group_context_hash = gch;
    w.transcript_hash = secrets_.confirmed_transcript_hash;
    w.confirmation_tag_hex = secrets_.confirmation_tag_hex();
    return w;
  }

  [[nodiscard]] const std::string &group_id() const noexcept { return group_id_; }
  [[nodiscard]] std::uint64_t epoch() const noexcept { return epoch_; }
  [[nodiscard]] const mls_ratchet_tree &tree() const noexcept { return tree_; }
  [[nodiscard]] std::string tree_hash_hex() const { return to_hex(tree_.tree_hash()); }
  [[nodiscard]] std::string confirmation_tag_hex() const { return secrets_.confirmation_tag_hex(); }
  [[nodiscard]] std::size_t pending_proposals() const noexcept {
    return pending_adds_.size() + pending_removes_.size();
  }

 private:
  struct app_key_material {
    std::array<std::uint8_t, 32> aes_key{};
    std::array<std::uint8_t, 16> iv{};
    std::array<std::uint8_t, 32> mac_key{};
  };

  std::string group_id_;
  mls_identity self_id_{};
  mls_ratchet_tree tree_{};
  std::uint32_t self_leaf_ = 0;
  std::uint64_t epoch_ = 0;
  std::uint32_t generation_ = 0;
  mls_epoch_secrets secrets_{};
  std::vector<mls_key_package> pending_adds_;
  std::vector<std::string> pending_removes_;

  [[nodiscard]] sha256_digest compute_group_context_hash() const {
    const auto th = tree_.tree_hash();
    byte_vec ctx;
    ctx.insert(ctx.end(), group_id_.begin(), group_id_.end());
    for (int i = 7; i >= 0; --i)
      ctx.push_back(static_cast<std::uint8_t>((epoch_ >> (i * 8)) & 0xFFu));
    ctx.insert(ctx.end(), th.begin(), th.end());
    return sha256(ctx);
  }

  [[nodiscard]] app_key_material derive_app_keys(std::uint32_t sender_leaf,
                                                 std::uint32_t gen) const {
    std::array<std::uint8_t, 16> ctx{};
    for (int i = 0; i < 8; ++i)
      ctx[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>((epoch_ >> (56 - i * 8)) & 0xFFu);
    for (int i = 0; i < 4; ++i)
      ctx[static_cast<std::size_t>(8 + i)] =
          static_cast<std::uint8_t>((sender_leaf >> (24 - i * 8)) & 0xFFu);
    for (int i = 0; i < 4; ++i)
      ctx[static_cast<std::size_t>(12 + i)] =
          static_cast<std::uint8_t>((gen >> (24 - i * 8)) & 0xFFu);
    const byte_vec mat = hkdf_expand_label(secrets_.encryption_secret, "application", ctx, 80);
    app_key_material out;
    std::copy_n(mat.begin(), 32, out.aes_key.begin());
    std::copy_n(mat.begin() + 32, 16, out.iv.begin());
    std::copy_n(mat.begin() + 48, 32, out.mac_key.begin());
    return out;
  }

  [[nodiscard]] static byte_vec build_aad(const mls_ciphertext &ct) {
    byte_vec aad;
    aad.reserve(ct.group_id.size() + 20u + ct.body.size());
    aad.insert(aad.end(), ct.group_id.begin(), ct.group_id.end());
    aad.push_back(0x00u);
    for (int i = 7; i >= 0; --i)
      aad.push_back(static_cast<std::uint8_t>((ct.epoch >> (i * 8)) & 0xFFu));
    for (int i = 3; i >= 0; --i)
      aad.push_back(static_cast<std::uint8_t>((ct.sender_leaf >> (i * 8)) & 0xFFu));
    for (int i = 3; i >= 0; --i)
      aad.push_back(static_cast<std::uint8_t>((ct.generation >> (i * 8)) & 0xFFu));
    aad.insert(aad.end(), ct.body.begin(), ct.body.end());
    return aad;
  }
};

}  // namespace pchat::crypto::mls
