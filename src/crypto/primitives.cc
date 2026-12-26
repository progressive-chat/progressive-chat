// SPDX-License-Identifier: AGPL-3.0-only
// pchat.crypto.primitives -- Pure C++26 cryptographic primitives (0% Rust):
// SHA-256, HMAC-SHA256, HKDF-SHA256, constant-time compare, standard and
// unpadded Base64 (Matrix/Olm), and Matrix Recovery Key Base58.
export module pchat.crypto.primitives;

import std;

export namespace pchat::crypto {

using byte_vec = std::vector<std::uint8_t>;
using sha256_digest = std::array<std::uint8_t, 32>;
using sha512_digest = std::array<std::uint8_t, 64>;

// Platform-backed cryptographic random bytes (implemented in src/crypto/rng.cc).
void random_bytes(std::span<std::uint8_t> out);

[[nodiscard]] inline byte_vec random_vec(std::size_t n) {
  byte_vec out(n);
  if (n > 0)
    random_bytes(out);
  return out;
}

[[nodiscard]] inline bool constant_time_equal(std::span<const std::uint8_t> a,
                                              std::span<const std::uint8_t> b) noexcept {
  if (a.size() != b.size())
    return false;
  std::uint8_t diff = 0;
  for (std::size_t i = 0; i < a.size(); ++i)
    diff |= static_cast<std::uint8_t>(a[i] ^ b[i]);
  return diff == 0;
}

inline void secure_zero(std::span<std::uint8_t> buf) noexcept {
  volatile std::uint8_t *p = buf.data();
  for (std::size_t i = 0; i < buf.size(); ++i)
    p[i] = 0;
}

// FIPS 180-4 SHA-256 in pure C++26 (no external dependency required for core tests).
class sha256_hasher {
 public:
  sha256_hasher() noexcept { reset(); }

  void reset() noexcept {
    state_ = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
              0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    total_bits_ = 0;
    buf_len_ = 0;
  }

  void update(std::span<const std::uint8_t> data) noexcept {
    for (std::uint8_t b : data) {
      buf_[buf_len_++] = b;
      total_bits_ += 8;
      if (buf_len_ == 64) {
        compress(buf_.data());
        buf_len_ = 0;
      }
    }
  }

  void update(std::string_view text) noexcept {
    update(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t *>(text.data()), text.size()));
  }

  [[nodiscard]] sha256_digest finish() noexcept {
    const std::uint64_t bit_len = total_bits_;
    buf_[buf_len_++] = 0x80u;
    if (buf_len_ > 56) {
      while (buf_len_ < 64)
        buf_[buf_len_++] = 0;
      compress(buf_.data());
      buf_len_ = 0;
    }
    while (buf_len_ < 56)
      buf_[buf_len_++] = 0;
    for (int i = 7; i >= 0; --i)
      buf_[buf_len_++] = static_cast<std::uint8_t>((bit_len >> (i * 8)) & 0xFFu);
    compress(buf_.data());

    sha256_digest out{};
    for (std::size_t i = 0; i < 8; ++i) {
      out[i * 4 + 0] = static_cast<std::uint8_t>((state_[i] >> 24) & 0xFFu);
      out[i * 4 + 1] = static_cast<std::uint8_t>((state_[i] >> 16) & 0xFFu);
      out[i * 4 + 2] = static_cast<std::uint8_t>((state_[i] >> 8) & 0xFFu);
      out[i * 4 + 3] = static_cast<std::uint8_t>(state_[i] & 0xFFu);
    }
    return out;
  }

 private:
  std::array<std::uint32_t, 8> state_{};
  std::array<std::uint8_t, 64> buf_{};
  std::uint64_t total_bits_ = 0;
  std::size_t buf_len_ = 0;

  static constexpr std::uint32_t rotr(std::uint32_t x, unsigned n) noexcept {
    return (x >> n) | (x << (32u - n));
  }

  void compress(const std::uint8_t *block) noexcept {
    static constexpr std::array<std::uint32_t, 64> k = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u,
        0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu,
        0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu,
        0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
        0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
        0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
        0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u,
        0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u,
        0xc67178f2u};

    std::array<std::uint32_t, 64> w{};
    for (std::size_t i = 0; i < 16; ++i) {
      w[i] = (static_cast<std::uint32_t>(block[i * 4 + 0]) << 24) |
             (static_cast<std::uint32_t>(block[i * 4 + 1]) << 16) |
             (static_cast<std::uint32_t>(block[i * 4 + 2]) << 8) |
             static_cast<std::uint32_t>(block[i * 4 + 3]);
    }
    for (std::size_t i = 16; i < 64; ++i) {
      const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
      const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    auto [a, b, c, d, e, f, g, h] = state_;
    for (std::size_t i = 0; i < 64; ++i) {
      const std::uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
      const std::uint32_t ch = (e & f) ^ ((~e) & g);
      const std::uint32_t t1 = h + s1 + ch + k[i] + w[i];
      const std::uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
      const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const std::uint32_t t2 = s0 + maj;
      h = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
    state_[4] += e;
    state_[5] += f;
    state_[6] += g;
    state_[7] += h;
  }
};

[[nodiscard]] inline sha256_digest sha256(std::span<const std::uint8_t> data) noexcept {
  sha256_hasher h;
  h.update(data);
  return h.finish();
}

[[nodiscard]] inline sha256_digest sha256(std::string_view text) noexcept {
  sha256_hasher h;
  h.update(text);
  return h.finish();
}

[[nodiscard]] inline sha256_digest hmac_sha256(std::span<const std::uint8_t> key,
                                               std::span<const std::uint8_t> msg) noexcept {
  std::array<std::uint8_t, 64> block_key{};
  if (key.size() > 64) {
    const auto hashed = sha256(key);
    std::copy(hashed.begin(), hashed.end(), block_key.begin());
  } else {
    std::copy(key.begin(), key.end(), block_key.begin());
  }
  std::array<std::uint8_t, 64> ipad{};
  std::array<std::uint8_t, 64> opad{};
  for (std::size_t i = 0; i < 64; ++i) {
    ipad[i] = static_cast<std::uint8_t>(block_key[i] ^ 0x36u);
    opad[i] = static_cast<std::uint8_t>(block_key[i] ^ 0x5cu);
  }
  sha256_hasher inner;
  inner.update(ipad);
  inner.update(msg);
  const auto inner_digest = inner.finish();

  sha256_hasher outer;
  outer.update(opad);
  outer.update(inner_digest);
  const auto res = outer.finish();
  secure_zero(block_key);
  secure_zero(ipad);
  secure_zero(opad);
  return res;
}

// RFC 5869 HKDF-SHA256 (used by Matrix Olm, Megolm, SSSS, and SAS verification).
[[nodiscard]] inline byte_vec hkdf_sha256(std::span<const std::uint8_t> salt,
                                          std::span<const std::uint8_t> ikm,
                                          std::span<const std::uint8_t> info,
                                          std::size_t out_len) {
  std::array<std::uint8_t, 32> zero_salt{};
  const auto effective_salt = salt.empty() ? std::span<const std::uint8_t>(zero_salt) : salt;
  const auto prk = hmac_sha256(effective_salt, ikm);

  byte_vec okm;
  okm.reserve(out_len);
  byte_vec prev;
  std::uint8_t counter = 1;
  while (okm.size() < out_len && counter > 0) {
    byte_vec input;
    input.reserve(prev.size() + info.size() + 1);
    input.insert(input.end(), prev.begin(), prev.end());
    input.insert(input.end(), info.begin(), info.end());
    input.push_back(counter++);
    const auto block = hmac_sha256(prk, input);
    prev.assign(block.begin(), block.end());
    const std::size_t take = std::min<std::size_t>(block.size(), out_len - okm.size());
    okm.insert(okm.end(), block.begin(), block.begin() + static_cast<std::ptrdiff_t>(take));
  }
  return okm;
}

[[nodiscard]] inline std::string to_hex(std::span<const std::uint8_t> data) {
  static constexpr char hex[] = "0123456789abcdef";
  std::string out;
  out.reserve(data.size() * 2);
  for (std::uint8_t b : data) {
    out.push_back(hex[(b >> 4) & 0xFu]);
    out.push_back(hex[b & 0xFu]);
  }
  return out;
}

[[nodiscard]] inline std::string base64_encode(std::span<const std::uint8_t> data,
                                               bool padded = true) {
  static constexpr char tbl[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((data.size() + 2) / 3) * 4);
  for (std::size_t i = 0; i < data.size(); i += 3) {
    const std::uint32_t b0 = data[i];
    const bool has1 = i + 1 < data.size();
    const bool has2 = i + 2 < data.size();
    const std::uint32_t b1 = has1 ? data[i + 1] : 0u;
    const std::uint32_t b2 = has2 ? data[i + 2] : 0u;
    const std::uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
    out.push_back(tbl[(triple >> 18) & 0x3Fu]);
    out.push_back(tbl[(triple >> 12) & 0x3Fu]);
    if (has1)
      out.push_back(tbl[(triple >> 6) & 0x3Fu]);
    else if (padded)
      out.push_back('=');
    if (has2)
      out.push_back(tbl[triple & 0x3Fu]);
    else if (padded)
      out.push_back('=');
  }
  return out;
}

[[nodiscard]] inline std::optional<byte_vec> base64_decode(std::string_view input) {
  auto val = [](char c) -> int {
    if (c >= 'A' && c <= 'Z')
      return c - 'A';
    if (c >= 'a' && c <= 'z')
      return c - 'a' + 26;
    if (c >= '0' && c <= '9')
      return c - '0' + 52;
    if (c == '+' || c == '-')
      return 62;
    if (c == '/' || c == '_')
      return 63;
    return -1;
  };
  byte_vec out;
  out.reserve((input.size() * 3) / 4);
  std::uint32_t acc = 0;
  int bits = 0;
  for (char c : input) {
    if (c == '=' || c == '\n' || c == '\r' || c == ' ')
      continue;
    const int v = val(c);
    if (v < 0)
      return std::nullopt;
    acc = (acc << 6) | static_cast<std::uint32_t>(v);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<std::uint8_t>((acc >> bits) & 0xFFu));
    }
  }
  return out;
}

// Matrix SSSS Recovery Key Base58 encoding (prefix 0x8B, 0x01 + 32-byte key + parity byte).
[[nodiscard]] inline std::string base58_encode(std::span<const std::uint8_t> data) {
  static constexpr char alphabet[] = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";
  std::size_t zeros = 0;
  while (zeros < data.size() && data[zeros] == 0)
    ++zeros;
  std::vector<std::uint8_t> b58(((data.size() - zeros) * 138) / 100 + 1, 0);
  for (std::size_t i = zeros; i < data.size(); ++i) {
    std::uint32_t carry = data[i];
    for (auto it = b58.rbegin(); it != b58.rend(); ++it) {
      carry += static_cast<std::uint32_t>(*it) << 8;
      *it = static_cast<std::uint8_t>(carry % 58u);
      carry /= 58u;
    }
  }
  auto it = b58.begin();
  while (it != b58.end() && *it == 0)
    ++it;
  std::string out(zeros, '1');
  for (; it != b58.end(); ++it)
    out.push_back(alphabet[*it]);
  return out;
}

[[nodiscard]] inline std::string format_matrix_recovery_key(
    const std::array<std::uint8_t, 32> &raw_key) {
  std::array<std::uint8_t, 35> payload{};
  payload[0] = 0x8Bu;
  payload[1] = 0x01u;
  std::copy(raw_key.begin(), raw_key.end(), payload.begin() + 2);
  std::uint8_t parity = 0;
  for (std::size_t i = 0; i < 34; ++i)
    parity ^= payload[i];
  payload[34] = parity;
  const std::string encoded = base58_encode(payload);
  std::string grouped;
  for (std::size_t i = 0; i < encoded.size(); ++i) {
    if (i > 0 && i % 4 == 0)
      grouped.push_back(' ');
    grouped.push_back(encoded[i]);
  }
  return grouped;
}

[[nodiscard]] inline std::optional<byte_vec> base58_decode(std::string_view input) {
  static constexpr auto decode_char = [](char c) -> int {
    static constexpr char alphabet[] =
        "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";
    for (int i = 0; i < 58; ++i)
      if (alphabet[i] == c)
        return i;
    return -1;
  };
  std::string clean;
  clean.reserve(input.size());
  for (char c : input) {
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
      continue;
    clean.push_back(c);
  }
  if (clean.empty())
    return std::nullopt;
  std::size_t zeros = 0;
  while (zeros < clean.size() && clean[zeros] == '1')
    ++zeros;
  std::vector<std::uint8_t> b256(((clean.size() - zeros) * 733) / 1000 + 1, 0);
  for (std::size_t i = zeros; i < clean.size(); ++i) {
    const int val = decode_char(clean[i]);
    if (val < 0)
      return std::nullopt;
    std::uint32_t carry = static_cast<std::uint32_t>(val);
    for (auto it = b256.rbegin(); it != b256.rend(); ++it) {
      carry += static_cast<std::uint32_t>(*it) * 58u;
      *it = static_cast<std::uint8_t>(carry & 0xFFu);
      carry >>= 8;
    }
  }
  auto it = b256.begin();
  while (it != b256.end() && *it == 0)
    ++it;
  byte_vec out(zeros, 0);
  out.insert(out.end(), it, b256.end());
  return out;
}

// Parse & verify Matrix SSSS Base58 recovery key (prefix 0x8B 0x01 + 32B key + XOR parity).
[[nodiscard]] inline std::optional<std::array<std::uint8_t, 32>> parse_matrix_recovery_key(
    std::string_view formatted) {
  const auto raw = base58_decode(formatted);
  if (!raw || raw->size() != 35 || (*raw)[0] != 0x8Bu || (*raw)[1] != 0x01u)
    return std::nullopt;
  std::uint8_t parity = 0;
  for (std::size_t i = 0; i < 34; ++i)
    parity ^= (*raw)[i];
  if (parity != (*raw)[34])
    return std::nullopt;
  std::array<std::uint8_t, 32> key{};
  std::copy(raw->begin() + 2, raw->begin() + 34, key.begin());
  return key;
}

// Unpadded URL-safe Base64 (RFC 4648 Section 5; used by OIDC PKCE S256).
[[nodiscard]] inline std::string base64url_encode(std::span<const std::uint8_t> data) {
  std::string out = base64_encode(data, false);
  for (char &c : out) {
    if (c == '+')
      c = '-';
    else if (c == '/')
      c = '_';
  }
  return out;
}

// FIPS 180-4 SHA-512 (required by RFC 8032 Ed25519 and Matrix SSSS PBKDF2-HMAC-SHA512).
class sha512_hasher {
 public:
  sha512_hasher() noexcept { reset(); }

  void reset() noexcept {
    state_ = {0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL,
              0xa54ff53a5f1d36f1ULL, 0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL,
              0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL};
    total_bytes_ = 0;
    buf_len_ = 0;
  }

  void update(std::span<const std::uint8_t> data) noexcept {
    for (std::uint8_t b : data) {
      buf_[buf_len_++] = b;
      ++total_bytes_;
      if (buf_len_ == 128) {
        compress(buf_.data());
        buf_len_ = 0;
      }
    }
  }

  void update(std::string_view text) noexcept {
    update(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t *>(text.data()), text.size()));
  }

  [[nodiscard]] sha512_digest finish() noexcept {
    const std::uint64_t bit_lo = total_bytes_ << 3;
    const std::uint64_t bit_hi = total_bytes_ >> 61;
    buf_[buf_len_++] = 0x80u;
    if (buf_len_ > 112) {
      while (buf_len_ < 128)
        buf_[buf_len_++] = 0;
      compress(buf_.data());
      buf_len_ = 0;
    }
    while (buf_len_ < 112)
      buf_[buf_len_++] = 0;
    for (int i = 7; i >= 0; --i)
      buf_[buf_len_++] = static_cast<std::uint8_t>((bit_hi >> (i * 8)) & 0xFFu);
    for (int i = 7; i >= 0; --i)
      buf_[buf_len_++] = static_cast<std::uint8_t>((bit_lo >> (i * 8)) & 0xFFu);
    compress(buf_.data());

    sha512_digest out{};
    for (std::size_t i = 0; i < 8; ++i) {
      for (int j = 0; j < 8; ++j)
        out[i * 8 + static_cast<std::size_t>(j)] =
            static_cast<std::uint8_t>((state_[i] >> ((7 - j) * 8)) & 0xFFu);
    }
    return out;
  }

 private:
  std::array<std::uint64_t, 8> state_{};
  std::array<std::uint8_t, 128> buf_{};
  std::uint64_t total_bytes_ = 0;
  std::size_t buf_len_ = 0;

  static constexpr std::uint64_t rotr(std::uint64_t x, unsigned n) noexcept {
    return (x >> n) | (x << (64u - n));
  }

  void compress(const std::uint8_t *block) noexcept {
    static constexpr std::array<std::uint64_t, 80> k = {
        0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
        0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
        0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
        0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
        0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
        0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
        0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
        0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
        0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
        0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
        0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
        0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
        0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
        0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
        0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
        0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
        0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
        0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
        0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
        0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL};

    std::array<std::uint64_t, 80> w{};
    for (std::size_t i = 0; i < 16; ++i) {
      std::uint64_t v = 0;
      for (int j = 0; j < 8; ++j)
        v = (v << 8) | block[i * 8 + static_cast<std::size_t>(j)];
      w[i] = v;
    }
    for (std::size_t i = 16; i < 80; ++i) {
      const std::uint64_t s0 = rotr(w[i - 15], 1) ^ rotr(w[i - 15], 8) ^ (w[i - 15] >> 7);
      const std::uint64_t s1 = rotr(w[i - 2], 19) ^ rotr(w[i - 2], 61) ^ (w[i - 2] >> 6);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    auto [a, b, c, d, e, f, g, h] = state_;
    for (std::size_t i = 0; i < 80; ++i) {
      const std::uint64_t s1 = rotr(e, 14) ^ rotr(e, 18) ^ rotr(e, 41);
      const std::uint64_t ch = (e & f) ^ ((~e) & g);
      const std::uint64_t t1 = h + s1 + ch + k[i] + w[i];
      const std::uint64_t s0 = rotr(a, 28) ^ rotr(a, 34) ^ rotr(a, 39);
      const std::uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
      const std::uint64_t t2 = s0 + maj;
      h = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
    state_[4] += e;
    state_[5] += f;
    state_[6] += g;
    state_[7] += h;
  }
};

[[nodiscard]] inline sha512_digest sha512(std::span<const std::uint8_t> data) noexcept {
  sha512_hasher h;
  h.update(data);
  return h.finish();
}

[[nodiscard]] inline sha512_digest sha512(std::string_view text) noexcept {
  sha512_hasher h;
  h.update(text);
  return h.finish();
}

[[nodiscard]] inline sha512_digest hmac_sha512(std::span<const std::uint8_t> key,
                                               std::span<const std::uint8_t> msg) noexcept {
  std::array<std::uint8_t, 128> block_key{};
  if (key.size() > 128) {
    const auto hashed = sha512(key);
    std::copy(hashed.begin(), hashed.end(), block_key.begin());
  } else {
    std::copy(key.begin(), key.end(), block_key.begin());
  }
  std::array<std::uint8_t, 128> ipad{};
  std::array<std::uint8_t, 128> opad{};
  for (std::size_t i = 0; i < 128; ++i) {
    ipad[i] = static_cast<std::uint8_t>(block_key[i] ^ 0x36u);
    opad[i] = static_cast<std::uint8_t>(block_key[i] ^ 0x5cu);
  }
  sha512_hasher inner;
  inner.update(ipad);
  inner.update(msg);
  const auto inner_digest = inner.finish();

  sha512_hasher outer;
  outer.update(opad);
  outer.update(inner_digest);
  const auto res = outer.finish();
  secure_zero(block_key);
  secure_zero(ipad);
  secure_zero(opad);
  return res;
}

// RFC 2898 PBKDF2-HMAC-SHA512 (used by Matrix SSSS passphrase recovery).
[[nodiscard]] inline byte_vec pbkdf2_hmac_sha512(std::span<const std::uint8_t> password,
                                                 std::span<const std::uint8_t> salt,
                                                 std::uint32_t iterations, std::size_t out_len) {
  byte_vec out;
  out.reserve(out_len);
  std::uint32_t block_index = 1;
  while (out.size() < out_len) {
    byte_vec salt_block(salt.begin(), salt.end());
    salt_block.push_back(static_cast<std::uint8_t>((block_index >> 24) & 0xFFu));
    salt_block.push_back(static_cast<std::uint8_t>((block_index >> 16) & 0xFFu));
    salt_block.push_back(static_cast<std::uint8_t>((block_index >> 8) & 0xFFu));
    salt_block.push_back(static_cast<std::uint8_t>(block_index & 0xFFu));
    sha512_digest u = hmac_sha512(password, salt_block);
    sha512_digest acc = u;
    for (std::uint32_t i = 1; i < iterations; ++i) {
      u = hmac_sha512(password, u);
      for (std::size_t j = 0; j < 64; ++j)
        acc[j] ^= u[j];
    }
    const std::size_t take = std::min<std::size_t>(64, out_len - out.size());
    out.insert(out.end(), acc.begin(), acc.begin() + static_cast<std::ptrdiff_t>(take));
    ++block_index;
  }
  return out;
}

// RFC 2898 / RFC 7677 PBKDF2-HMAC-SHA256 (used by SASL SCRAM-SHA-256 for IRCv3 & XMPP).
[[nodiscard]] inline byte_vec pbkdf2_hmac_sha256(std::span<const std::uint8_t> password,
                                                 std::span<const std::uint8_t> salt,
                                                 std::uint32_t iterations, std::size_t out_len) {
  byte_vec out;
  out.reserve(out_len);
  if (iterations == 0 || out_len == 0)
    return out;
  std::uint32_t block_index = 1;
  while (out.size() < out_len) {
    byte_vec salt_block(salt.begin(), salt.end());
    salt_block.push_back(static_cast<std::uint8_t>((block_index >> 24) & 0xFFu));
    salt_block.push_back(static_cast<std::uint8_t>((block_index >> 16) & 0xFFu));
    salt_block.push_back(static_cast<std::uint8_t>((block_index >> 8) & 0xFFu));
    salt_block.push_back(static_cast<std::uint8_t>(block_index & 0xFFu));
    sha256_digest u = hmac_sha256(password, salt_block);
    sha256_digest acc = u;
    for (std::uint32_t i = 1; i < iterations; ++i) {
      u = hmac_sha256(password, u);
      for (std::size_t j = 0; j < 32; ++j)
        acc[j] ^= u[j];
    }
    const std::size_t take = std::min<std::size_t>(32, out_len - out.size());
    out.insert(out.end(), acc.begin(), acc.begin() + static_cast<std::ptrdiff_t>(take));
    ++block_index;
  }
  return out;
}

// FIPS 197 AES-256 block cipher (pure C++26, zero external dependencies).
class aes256_cipher {
 public:
  explicit aes256_cipher(std::span<const std::uint8_t, 32> key) noexcept { expand_key(key); }

  ~aes256_cipher() noexcept {
    secure_zero(std::span<std::uint8_t>(rk_.data(), rk_.size()));
  }

  void encrypt_block(std::span<const std::uint8_t, 16> in,
                     std::span<std::uint8_t, 16> out) const noexcept {
    std::array<std::uint8_t, 16> s{};
    std::copy(in.begin(), in.end(), s.begin());
    add_round_key(s, 0);
    for (std::size_t r = 1; r < 14; ++r) {
      for (auto &b : s)
        b = kSbox[b];
      shift_rows(s);
      mix_columns(s);
      add_round_key(s, r);
    }
    for (auto &b : s)
      b = kSbox[b];
    shift_rows(s);
    add_round_key(s, 14);
    std::copy(s.begin(), s.end(), out.begin());
  }

  void decrypt_block(std::span<const std::uint8_t, 16> in,
                     std::span<std::uint8_t, 16> out) const noexcept {
    std::array<std::uint8_t, 16> s{};
    std::copy(in.begin(), in.end(), s.begin());
    add_round_key(s, 14);
    for (std::size_t r = 13; r >= 1; --r) {
      inv_shift_rows(s);
      for (auto &b : s)
        b = kInvSbox[b];
      add_round_key(s, r);
      inv_mix_columns(s);
    }
    inv_shift_rows(s);
    for (auto &b : s)
      b = kInvSbox[b];
    add_round_key(s, 0);
    std::copy(s.begin(), s.end(), out.begin());
  }

 private:
  static constexpr std::array<std::uint8_t, 256> kSbox = {
      0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab,
      0x76, 0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4,
      0x72, 0xc0, 0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71,
      0xd8, 0x31, 0x15, 0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2,
      0xeb, 0x27, 0xb2, 0x75, 0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6,
      0xb3, 0x29, 0xe3, 0x2f, 0x84, 0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb,
      0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf, 0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45,
      0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8, 0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5,
      0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2, 0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44,
      0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73, 0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a,
      0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb, 0xe0, 0x32, 0x3a, 0x0a, 0x49,
      0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79, 0xe7, 0xc8, 0x37, 0x6d,
      0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08, 0xba, 0x78, 0x25,
      0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a, 0x70, 0x3e,
      0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e, 0xe1,
      0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
      0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb,
      0x16};

  static constexpr std::array<std::uint8_t, 256> kInvSbox = {
      0x52, 0x09, 0x6a, 0xd5, 0x30, 0x36, 0xa5, 0x38, 0xbf, 0x40, 0xa3, 0x9e, 0x81, 0xf3, 0xd7,
      0xfb, 0x7c, 0xe3, 0x39, 0x82, 0x9b, 0x2f, 0xff, 0x87, 0x34, 0x8e, 0x43, 0x44, 0xc4, 0xde,
      0xe9, 0xcb, 0x54, 0x7b, 0x94, 0x32, 0xa6, 0xc2, 0x23, 0x3d, 0xee, 0x4c, 0x95, 0x0b, 0x42,
      0xfa, 0xc3, 0x4e, 0x08, 0x2e, 0xa1, 0x66, 0x28, 0xd9, 0x24, 0xb2, 0x76, 0x5b, 0xa2, 0x49,
      0x6d, 0x8b, 0xd1, 0x25, 0x72, 0xf8, 0xf6, 0x64, 0x86, 0x68, 0x98, 0x16, 0xd4, 0xa4, 0x5c,
      0xcc, 0x5d, 0x65, 0xb6, 0x92, 0x6c, 0x70, 0x48, 0x50, 0xfd, 0xed, 0xb9, 0xda, 0x5e, 0x15,
      0x46, 0x57, 0xa7, 0x8d, 0x9d, 0x84, 0x90, 0xd8, 0xab, 0x00, 0x8c, 0xbc, 0xd3, 0x0a, 0xf7,
      0xe4, 0x58, 0x05, 0xb8, 0xb3, 0x45, 0x06, 0xd0, 0x2c, 0x1e, 0x8f, 0xca, 0x3f, 0x0f, 0x02,
      0xc1, 0xaf, 0xbd, 0x03, 0x01, 0x13, 0x8a, 0x6b, 0x3a, 0x91, 0x11, 0x41, 0x4f, 0x67, 0xdc,
      0xea, 0x97, 0xf2, 0xcf, 0xce, 0xf0, 0xb4, 0xe6, 0x73, 0x96, 0xac, 0x74, 0x22, 0xe7, 0xad,
      0x35, 0x85, 0xe2, 0xf9, 0x37, 0xe8, 0x1c, 0x75, 0xdf, 0x6e, 0x47, 0xf1, 0x1a, 0x71, 0x1d,
      0x29, 0xc5, 0x89, 0x6f, 0xb7, 0x62, 0x0e, 0xaa, 0x18, 0xbe, 0x1b, 0xfc, 0x56, 0x3e, 0x4b,
      0xc6, 0xd2, 0x79, 0x20, 0x9a, 0xdb, 0xc0, 0xfe, 0x78, 0xcd, 0x5a, 0xf4, 0x1f, 0xdd, 0xa8,
      0x33, 0x88, 0x07, 0xc7, 0x31, 0xb1, 0x12, 0x10, 0x59, 0x27, 0x80, 0xec, 0x5f, 0x60, 0x51,
      0x7f, 0xa9, 0x19, 0xb5, 0x4a, 0x0d, 0x2d, 0xe5, 0x7a, 0x9f, 0x93, 0xc9, 0x9c, 0xef, 0xa0,
      0xe0, 0x3b, 0x4d, 0xae, 0x2a, 0xf5, 0xb0, 0xc8, 0xeb, 0xbb, 0x3c, 0x83, 0x53, 0x99, 0x61,
      0x17, 0x2b, 0x04, 0x7e, 0xba, 0x77, 0xd6, 0x26, 0xe1, 0x69, 0x14, 0x63, 0x55, 0x21, 0x0c,
      0x7d};

  std::array<std::uint8_t, 240> rk_{};

  static constexpr std::uint8_t xtime(std::uint8_t x) noexcept {
    return static_cast<std::uint8_t>((x << 1) ^ ((x & 0x80u) ? 0x1bu : 0x00u));
  }

  static constexpr std::uint8_t gf_mul(std::uint8_t a, std::uint8_t b) noexcept {
    std::uint8_t p = 0;
    for (int i = 0; i < 8; ++i) {
      if (b & 1u)
        p ^= a;
      a = xtime(a);
      b >>= 1;
    }
    return p;
  }

  void expand_key(std::span<const std::uint8_t, 32> key) noexcept {
    static constexpr std::array<std::uint8_t, 8> rcon = {0x00, 0x01, 0x02, 0x04,
                                                         0x08, 0x10, 0x20, 0x40};
    std::copy(key.begin(), key.end(), rk_.begin());
    std::size_t bytes = 32;
    std::size_t rc = 1;
    while (bytes < 240) {
      std::array<std::uint8_t, 4> t = {rk_[bytes - 4], rk_[bytes - 3], rk_[bytes - 2],
                                       rk_[bytes - 1]};
      if (bytes % 32 == 0) {
        const std::uint8_t tmp = t[0];
        t[0] = static_cast<std::uint8_t>(kSbox[t[1]] ^ rcon[rc++]);
        t[1] = kSbox[t[2]];
        t[2] = kSbox[t[3]];
        t[3] = kSbox[tmp];
      } else if (bytes % 32 == 16) {
        for (auto &b : t)
          b = kSbox[b];
      }
      for (std::size_t i = 0; i < 4; ++i) {
        rk_[bytes] = static_cast<std::uint8_t>(rk_[bytes - 32] ^ t[i]);
        ++bytes;
      }
    }
  }

  void add_round_key(std::array<std::uint8_t, 16> &s, std::size_t round) const noexcept {
    const std::size_t off = round * 16;
    for (std::size_t i = 0; i < 16; ++i)
      s[i] ^= rk_[off + i];
  }

  static void shift_rows(std::array<std::uint8_t, 16> &s) noexcept {
    const std::array<std::uint8_t, 16> c = s;
    s[1] = c[5];
    s[5] = c[9];
    s[9] = c[13];
    s[13] = c[1];
    s[2] = c[10];
    s[6] = c[14];
    s[10] = c[2];
    s[14] = c[6];
    s[3] = c[15];
    s[7] = c[3];
    s[11] = c[7];
    s[15] = c[11];
  }

  static void inv_shift_rows(std::array<std::uint8_t, 16> &s) noexcept {
    const std::array<std::uint8_t, 16> c = s;
    s[1] = c[13];
    s[5] = c[1];
    s[9] = c[5];
    s[13] = c[9];
    s[2] = c[10];
    s[6] = c[14];
    s[10] = c[2];
    s[14] = c[6];
    s[3] = c[7];
    s[7] = c[11];
    s[11] = c[15];
    s[15] = c[3];
  }

  static void mix_columns(std::array<std::uint8_t, 16> &s) noexcept {
    for (std::size_t col = 0; col < 4; ++col) {
      const std::size_t i = col * 4;
      const std::uint8_t a0 = s[i], a1 = s[i + 1], a2 = s[i + 2], a3 = s[i + 3];
      const std::uint8_t t = static_cast<std::uint8_t>(a0 ^ a1 ^ a2 ^ a3);
      s[i] ^= static_cast<std::uint8_t>(t ^ xtime(static_cast<std::uint8_t>(a0 ^ a1)));
      s[i + 1] ^= static_cast<std::uint8_t>(t ^ xtime(static_cast<std::uint8_t>(a1 ^ a2)));
      s[i + 2] ^= static_cast<std::uint8_t>(t ^ xtime(static_cast<std::uint8_t>(a2 ^ a3)));
      s[i + 3] ^= static_cast<std::uint8_t>(t ^ xtime(static_cast<std::uint8_t>(a3 ^ a0)));
    }
  }

  static void inv_mix_columns(std::array<std::uint8_t, 16> &s) noexcept {
    for (std::size_t col = 0; col < 4; ++col) {
      const std::size_t i = col * 4;
      const std::uint8_t a0 = s[i], a1 = s[i + 1], a2 = s[i + 2], a3 = s[i + 3];
      s[i] = static_cast<std::uint8_t>(gf_mul(a0, 14) ^ gf_mul(a1, 11) ^ gf_mul(a2, 13) ^
                                       gf_mul(a3, 9));
      s[i + 1] = static_cast<std::uint8_t>(gf_mul(a0, 9) ^ gf_mul(a1, 14) ^ gf_mul(a2, 11) ^
                                           gf_mul(a3, 13));
      s[i + 2] = static_cast<std::uint8_t>(gf_mul(a0, 13) ^ gf_mul(a1, 9) ^ gf_mul(a2, 14) ^
                                           gf_mul(a3, 11));
      s[i + 3] = static_cast<std::uint8_t>(gf_mul(a0, 11) ^ gf_mul(a1, 13) ^ gf_mul(a2, 9) ^
                                           gf_mul(a3, 14));
    }
  }
};

// AES-256-CBC with PKCS#7 padding (exact Matrix Olm v1 & Megolm v1 cipher).
[[nodiscard]] inline byte_vec aes256_cbc_encrypt(std::span<const std::uint8_t, 32> key,
                                                 std::span<const std::uint8_t, 16> iv,
                                                 std::span<const std::uint8_t> plaintext) {
  aes256_cipher cipher(key);
  const std::uint8_t pad = static_cast<std::uint8_t>(16u - (plaintext.size() % 16u));
  byte_vec padded(plaintext.begin(), plaintext.end());
  padded.insert(padded.end(), pad, pad);

  byte_vec out(padded.size());
  std::array<std::uint8_t, 16> prev{};
  std::copy(iv.begin(), iv.end(), prev.begin());
  for (std::size_t off = 0; off < padded.size(); off += 16) {
    std::array<std::uint8_t, 16> blk{};
    for (std::size_t j = 0; j < 16; ++j)
      blk[j] = static_cast<std::uint8_t>(padded[off + j] ^ prev[j]);
    std::array<std::uint8_t, 16> enc{};
    cipher.encrypt_block(blk, enc);
    std::copy(enc.begin(), enc.end(), out.begin() + static_cast<std::ptrdiff_t>(off));
    prev = enc;
  }
  secure_zero(padded);
  return out;
}

[[nodiscard]] inline std::optional<byte_vec> aes256_cbc_decrypt(
    std::span<const std::uint8_t, 32> key, std::span<const std::uint8_t, 16> iv,
    std::span<const std::uint8_t> ciphertext) {
  if (ciphertext.empty() || (ciphertext.size() % 16u) != 0)
    return std::nullopt;
  aes256_cipher cipher(key);
  byte_vec plain(ciphertext.size());
  std::array<std::uint8_t, 16> prev{};
  std::copy(iv.begin(), iv.end(), prev.begin());
  for (std::size_t off = 0; off < ciphertext.size(); off += 16) {
    std::array<std::uint8_t, 16> blk{};
    std::copy(ciphertext.begin() + static_cast<std::ptrdiff_t>(off),
              ciphertext.begin() + static_cast<std::ptrdiff_t>(off + 16), blk.begin());
    std::array<std::uint8_t, 16> dec{};
    cipher.decrypt_block(blk, dec);
    for (std::size_t j = 0; j < 16; ++j)
      plain[off + j] = static_cast<std::uint8_t>(dec[j] ^ prev[j]);
    prev = blk;
  }
  const std::uint8_t pad = plain.back();
  std::uint8_t bad = static_cast<std::uint8_t>(pad == 0 || pad > 16);
  const std::size_t pad_start = bad ? plain.size() : (plain.size() - pad);
  for (std::size_t i = plain.size() - 16; i < plain.size(); ++i) {
    if (i >= pad_start)
      bad |= static_cast<std::uint8_t>(plain[i] ^ pad);
  }
  if (bad != 0) {
    secure_zero(plain);
    return std::nullopt;
  }
  plain.resize(pad_start);
  return plain;
}

// AES-256-CTR (128-bit big-endian counter; exact Matrix SSSS & Encrypted Attachment cipher).
[[nodiscard]] inline byte_vec aes256_ctr_crypt(std::span<const std::uint8_t, 32> key,
                                               std::span<const std::uint8_t, 16> iv,
                                               std::span<const std::uint8_t> input) {
  aes256_cipher cipher(key);
  std::array<std::uint8_t, 16> ctr{};
  std::copy(iv.begin(), iv.end(), ctr.begin());
  byte_vec out(input.size());
  std::array<std::uint8_t, 16> ks{};
  for (std::size_t off = 0; off < input.size(); off += 16) {
    cipher.encrypt_block(ctr, ks);
    const std::size_t take = std::min<std::size_t>(16, input.size() - off);
    for (std::size_t j = 0; j < take; ++j)
      out[off + j] = static_cast<std::uint8_t>(input[off + j] ^ ks[j]);
    for (int i = 15; i >= 0; --i) {
      if (++ctr[static_cast<std::size_t>(i)] != 0)
        break;
    }
  }
  secure_zero(ks);
  return out;
}

// FIPS 180-4 SHA-1 (used by XEP-0392 Consistent Color Generation & legacy interop; never for E2EE).
using sha1_digest = std::array<std::uint8_t, 20>;

[[nodiscard]] inline sha1_digest sha1(std::span<const std::uint8_t> data) noexcept {
  auto rotl32 = [](std::uint32_t x, unsigned int n) noexcept -> std::uint32_t {
    return (x << n) | (x >> (32u - n));
  };
  std::uint32_t h0 = 0x67452301u;
  std::uint32_t h1 = 0xEFCDAB89u;
  std::uint32_t h2 = 0x98BADCFEu;
  std::uint32_t h3 = 0x10325476u;
  std::uint32_t h4 = 0xC3D2E1F0u;

  const std::uint64_t bit_len = static_cast<std::uint64_t>(data.size()) * 8u;
  byte_vec msg(data.begin(), data.end());
  msg.push_back(0x80u);
  while ((msg.size() % 64u) != 56u)
    msg.push_back(0x00u);
  for (int i = 7; i >= 0; --i)
    msg.push_back(static_cast<std::uint8_t>((bit_len >> (i * 8)) & 0xFFu));

  std::array<std::uint32_t, 80> w{};
  for (std::size_t off = 0; off < msg.size(); off += 64u) {
    for (std::size_t i = 0; i < 16u; ++i) {
      w[i] = (static_cast<std::uint32_t>(msg[off + i * 4]) << 24) |
             (static_cast<std::uint32_t>(msg[off + i * 4 + 1]) << 16) |
             (static_cast<std::uint32_t>(msg[off + i * 4 + 2]) << 8) |
             static_cast<std::uint32_t>(msg[off + i * 4 + 3]);
    }
    for (std::size_t i = 16u; i < 80u; ++i)
      w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

    std::uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
    for (std::size_t i = 0; i < 80u; ++i) {
      std::uint32_t f = 0, k = 0;
      if (i < 20u) {
        f = (b & c) | ((~b) & d);
        k = 0x5A827999u;
      } else if (i < 40u) {
        f = b ^ c ^ d;
        k = 0x6ED9EBA1u;
      } else if (i < 60u) {
        f = (b & c) | (b & d) | (c & d);
        k = 0x8F1BBCDCu;
      } else {
        f = b ^ c ^ d;
        k = 0xCA62C1D6u;
      }
      const std::uint32_t tmp = rotl32(a, 5) + f + e + k + w[i];
      e = d;
      d = c;
      c = rotl32(b, 30);
      b = a;
      a = tmp;
    }
    h0 += a;
    h1 += b;
    h2 += c;
    h3 += d;
    h4 += e;
  }

  sha1_digest out{};
  const std::array<std::uint32_t, 5> hs = {h0, h1, h2, h3, h4};
  for (std::size_t i = 0; i < 5u; ++i) {
    out[i * 4] = static_cast<std::uint8_t>((hs[i] >> 24) & 0xFFu);
    out[i * 4 + 1] = static_cast<std::uint8_t>((hs[i] >> 16) & 0xFFu);
    out[i * 4 + 2] = static_cast<std::uint8_t>((hs[i] >> 8) & 0xFFu);
    out[i * 4 + 3] = static_cast<std::uint8_t>(hs[i] & 0xFFu);
  }
  return out;
}

[[nodiscard]] inline sha1_digest sha1(std::string_view text) noexcept {
  return sha1(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(text.data()),
                                            text.size()));
}

// NIST SP 800-38D AES-256-GCM AEAD (pure C++26, used by XEP-0454 `aesgcm://` encrypted media).
namespace detail {

[[nodiscard]] inline std::array<std::uint8_t, 16> gf128_mul(
    const std::array<std::uint8_t, 16> &x, const std::array<std::uint8_t, 16> &y) noexcept {
  std::array<std::uint8_t, 16> z{};
  std::array<std::uint8_t, 16> v = x;
  for (std::size_t i = 0; i < 128u; ++i) {
    const std::uint8_t ybit = static_cast<std::uint8_t>((y[i / 8u] >> (7u - (i % 8u))) & 1u);
    if (ybit != 0u) {
      for (std::size_t j = 0; j < 16u; ++j)
        z[j] ^= v[j];
    }
    const std::uint8_t lsb = v[15] & 1u;
    for (std::size_t j = 15; j > 0; --j)
      v[j] = static_cast<std::uint8_t>((v[j] >> 1) | ((v[j - 1] & 1u) << 7));
    v[0] >>= 1;
    if (lsb != 0u)
      v[0] ^= 0xE1u;
  }
  return z;
}

[[nodiscard]] inline std::array<std::uint8_t, 16> ghash(const std::array<std::uint8_t, 16> &h,
                                                        std::span<const std::uint8_t> aad,
                                                        std::span<const std::uint8_t> ct) noexcept {
  std::array<std::uint8_t, 16> y{};
  auto feed = [&](std::span<const std::uint8_t> s) noexcept {
    for (std::size_t off = 0; off < s.size(); off += 16u) {
      const std::size_t take = std::min<std::size_t>(16u, s.size() - off);
      for (std::size_t j = 0; j < take; ++j)
        y[j] ^= s[off + j];
      y = gf128_mul(y, h);
    }
  };
  feed(aad);
  feed(ct);
  const std::uint64_t aad_bits = static_cast<std::uint64_t>(aad.size()) * 8u;
  const std::uint64_t ct_bits = static_cast<std::uint64_t>(ct.size()) * 8u;
  for (int i = 0; i < 8; ++i) {
    y[static_cast<std::size_t>(i)] ^= static_cast<std::uint8_t>((aad_bits >> (56 - i * 8)) & 0xFFu);
    y[static_cast<std::size_t>(8 + i)] ^=
        static_cast<std::uint8_t>((ct_bits >> (56 - i * 8)) & 0xFFu);
  }
  return gf128_mul(y, h);
}

inline void gcm_inc32(std::array<std::uint8_t, 16> &ctr) noexcept {
  for (int i = 15; i >= 12; --i) {
    if (++ctr[static_cast<std::size_t>(i)] != 0)
      break;
  }
}

}  // namespace detail

// Encrypts plaintext under AES-256-GCM (96-bit IV) and appends the 16-byte authentication tag.
[[nodiscard]] inline byte_vec aes256_gcm_encrypt(std::span<const std::uint8_t, 32> key,
                                                 std::span<const std::uint8_t, 12> iv,
                                                 std::span<const std::uint8_t> aad,
                                                 std::span<const std::uint8_t> plaintext) {
  aes256_cipher cipher(key);
  std::array<std::uint8_t, 16> zero{};
  std::array<std::uint8_t, 16> h{};
  cipher.encrypt_block(zero, h);

  std::array<std::uint8_t, 16> j0{};
  std::copy(iv.begin(), iv.end(), j0.begin());
  j0[15] = 1u;

  std::array<std::uint8_t, 16> ctr = j0;
  byte_vec out(plaintext.size() + 16u);
  std::array<std::uint8_t, 16> ks{};
  for (std::size_t off = 0; off < plaintext.size(); off += 16u) {
    detail::gcm_inc32(ctr);
    cipher.encrypt_block(ctr, ks);
    const std::size_t take = std::min<std::size_t>(16u, plaintext.size() - off);
    for (std::size_t j = 0; j < take; ++j)
      out[off + j] = static_cast<std::uint8_t>(plaintext[off + j] ^ ks[j]);
  }

  const auto s =
      detail::ghash(h, aad, std::span<const std::uint8_t>(out.data(), plaintext.size()));
  std::array<std::uint8_t, 16> e_j0{};
  cipher.encrypt_block(j0, e_j0);
  for (std::size_t i = 0; i < 16u; ++i)
    out[plaintext.size() + i] = static_cast<std::uint8_t>(e_j0[i] ^ s[i]);

  secure_zero(ks);
  secure_zero(e_j0);
  secure_zero(h);
  return out;
}

// Authenticates & decrypts AES-256-GCM ciphertext||tag16; returns nullopt on tag mismatch.
[[nodiscard]] inline std::optional<byte_vec> aes256_gcm_decrypt(
    std::span<const std::uint8_t, 32> key, std::span<const std::uint8_t, 12> iv,
    std::span<const std::uint8_t> aad, std::span<const std::uint8_t> ciphertext_and_tag) {
  if (ciphertext_and_tag.size() < 16u)
    return std::nullopt;
  const std::size_t ct_len = ciphertext_and_tag.size() - 16u;
  const auto ct = ciphertext_and_tag.subspan(0, ct_len);
  const auto tag = ciphertext_and_tag.subspan(ct_len, 16u);

  aes256_cipher cipher(key);
  std::array<std::uint8_t, 16> zero{};
  std::array<std::uint8_t, 16> h{};
  cipher.encrypt_block(zero, h);

  std::array<std::uint8_t, 16> j0{};
  std::copy(iv.begin(), iv.end(), j0.begin());
  j0[15] = 1u;

  const auto s = detail::ghash(h, aad, ct);
  std::array<std::uint8_t, 16> e_j0{};
  cipher.encrypt_block(j0, e_j0);
  std::array<std::uint8_t, 16> expected_tag{};
  for (std::size_t i = 0; i < 16u; ++i)
    expected_tag[i] = static_cast<std::uint8_t>(e_j0[i] ^ s[i]);

  if (!constant_time_equal(expected_tag, tag)) {
    secure_zero(e_j0);
    secure_zero(h);
    return std::nullopt;
  }

  std::array<std::uint8_t, 16> ctr = j0;
  byte_vec plain(ct_len);
  std::array<std::uint8_t, 16> ks{};
  for (std::size_t off = 0; off < ct_len; off += 16u) {
    detail::gcm_inc32(ctr);
    cipher.encrypt_block(ctr, ks);
    const std::size_t take = std::min<std::size_t>(16u, ct_len - off);
    for (std::size_t j = 0; j < take; ++j)
      plain[off + j] = static_cast<std::uint8_t>(ct[off + j] ^ ks[j]);
  }
  secure_zero(ks);
  secure_zero(e_j0);
  secure_zero(h);
  return plain;
}

// ---------------------------------------------------------------------------
// Milestone 159: FIPS 202 Keccak-f[1600] (SHA3-256, SHA3-512, SHAKE128, SHAKE256)
//                Foundation for Pure C++26 Post-Quantum FIPS 203 ML-KEM-768
// ---------------------------------------------------------------------------
namespace detail {

inline void keccak_f1600(std::array<std::uint64_t, 25> &st) noexcept {
  static constexpr std::array<std::uint64_t, 24> kRC = {
      0x0000000000000001ULL, 0x0000000000008082ULL, 0x800000000000808aULL, 0x8000000080008000ULL,
      0x000000000000808bULL, 0x0000000080000001ULL, 0x8000000080008081ULL, 0x8000000000008009ULL,
      0x000000000000008aULL, 0x0000000000000088ULL, 0x0000000080008009ULL, 0x000000008000000aULL,
      0x000000008000808bULL, 0x800000000000008bULL, 0x8000000000008089ULL, 0x8000000000008003ULL,
      0x8000000000008002ULL, 0x8000000000000080ULL, 0x000000000000800aULL, 0x800000008000000aULL,
      0x8000000080008081ULL, 0x8000000000008080ULL, 0x0000000080000001ULL, 0x8000000080008008ULL,
  };
  static constexpr std::array<unsigned int, 24> kRho = {
      1, 3, 6, 10, 15, 21, 28, 36, 45, 55, 2, 14, 27, 41, 56, 8, 25, 43, 62, 18, 39, 61, 20, 44,
  };
  static constexpr std::array<std::size_t, 24> kPi = {
      10, 7, 11, 17, 18, 3, 5, 16, 8, 21, 24, 4, 15, 23, 19, 13, 12, 2, 20, 14, 22, 9, 6, 1,
  };
  auto rotl64 = [](std::uint64_t x, unsigned int n) noexcept -> std::uint64_t {
    return (x << n) | (x >> (64u - n));
  };

  for (std::size_t r = 0; r < 24u; ++r) {
    std::array<std::uint64_t, 5> bc{};
    for (std::size_t i = 0; i < 5u; ++i)
      bc[i] = st[i] ^ st[i + 5u] ^ st[i + 10u] ^ st[i + 15u] ^ st[i + 20u];
    for (std::size_t i = 0; i < 5u; ++i) {
      const std::uint64_t t = bc[(i + 4u) % 5u] ^ rotl64(bc[(i + 1u) % 5u], 1u);
      for (std::size_t j = 0; j < 25u; j += 5u)
        st[j + i] ^= t;
    }
    std::uint64_t t = st[1];
    for (std::size_t i = 0; i < 24u; ++i) {
      const std::size_t j = kPi[i];
      bc[0] = st[j];
      st[j] = rotl64(t, kRho[i]);
      t = bc[0];
    }
    for (std::size_t j = 0; j < 25u; j += 5u) {
      for (std::size_t i = 0; i < 5u; ++i)
        bc[i] = st[j + i];
      for (std::size_t i = 0; i < 5u; ++i)
        st[j + i] ^= (~bc[(i + 1u) % 5u]) & bc[(i + 2u) % 5u];
    }
    st[0] ^= kRC[r];
  }
}

[[nodiscard]] inline byte_vec keccak_sponge(std::span<const std::uint8_t> data,
                                            std::size_t rate_bytes, std::uint8_t domain_suffix,
                                            std::size_t out_len) {
  std::array<std::uint64_t, 25> st{};
  byte_vec buf(data.begin(), data.end());
  buf.push_back(domain_suffix);
  while ((buf.size() % rate_bytes) != 0u)
    buf.push_back(0x00u);
  buf.back() ^= 0x80u;

  for (std::size_t off = 0; off < buf.size(); off += rate_bytes) {
    for (std::size_t i = 0; i < rate_bytes / 8u; ++i) {
      std::uint64_t lane = 0;
      for (std::size_t b = 0; b < 8u; ++b)
        lane |= static_cast<std::uint64_t>(buf[off + i * 8u + b]) << (b * 8u);
      st[i] ^= lane;
    }
    keccak_f1600(st);
  }

  byte_vec out;
  out.reserve(out_len);
  while (out.size() < out_len) {
    for (std::size_t i = 0; i < rate_bytes / 8u && out.size() < out_len; ++i) {
      for (std::size_t b = 0; b < 8u && out.size() < out_len; ++b)
        out.push_back(static_cast<std::uint8_t>((st[i] >> (b * 8u)) & 0xFFu));
    }
    if (out.size() < out_len)
      keccak_f1600(st);
  }
  return out;
}

}  // namespace detail

[[nodiscard]] inline sha256_digest sha3_256(std::span<const std::uint8_t> data) {
  const auto v = detail::keccak_sponge(data, 136u, 0x06u, 32u);
  sha256_digest out{};
  std::copy_n(v.begin(), 32u, out.begin());
  return out;
}

[[nodiscard]] inline sha256_digest sha3_256(std::string_view text) {
  return sha3_256(std::span<const std::uint8_t>(
      reinterpret_cast<const std::uint8_t *>(text.data()), text.size()));
}

[[nodiscard]] inline sha512_digest sha3_512(std::span<const std::uint8_t> data) {
  const auto v = detail::keccak_sponge(data, 72u, 0x06u, 64u);
  sha512_digest out{};
  std::copy_n(v.begin(), 64u, out.begin());
  return out;
}

[[nodiscard]] inline byte_vec shake128(std::span<const std::uint8_t> data, std::size_t out_len) {
  return detail::keccak_sponge(data, 168u, 0x1Fu, out_len);
}

[[nodiscard]] inline byte_vec shake256(std::span<const std::uint8_t> data, std::size_t out_len) {
  return detail::keccak_sponge(data, 136u, 0x1Fu, out_len);
}

}  // namespace pchat::crypto
