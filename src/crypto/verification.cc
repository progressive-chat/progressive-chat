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

}  // namespace pchat::crypto::e2ee
