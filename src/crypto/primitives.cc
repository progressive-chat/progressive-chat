// SPDX-License-Identifier: AGPL-3.0-only
// pchat.crypto.primitives -- Pure C++26 cryptographic primitives (0% Rust):
// SHA-256, HMAC-SHA256, HKDF-SHA256, constant-time compare, standard and
// unpadded Base64 (Matrix/Olm), and Matrix Recovery Key Base58.
export module pchat.crypto.primitives;

import std;

export namespace pchat::crypto {

using byte_vec = std::vector<std::uint8_t>;
using sha256_digest = std::array<std::uint8_t, 32>;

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

}  // namespace pchat::crypto
