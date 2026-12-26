// SPDX-License-Identifier: AGPL-3.0-only
// pchat.crypto.curve25519 -- Pure C++26 constant-time RFC 7748 X25519 key
// exchange and RFC 8032 Ed25519 digital signatures (0% Rust, zero external
// crypto dependencies; runs identically on Linux, macOS, Windows, Android, iOS,
// and WebAssembly).
export module pchat.crypto.curve25519;

import std;
import pchat.crypto.primitives;

namespace {

using gf = std::array<std::int64_t, 16>;

constexpr gf kGf0 = {0};
constexpr gf kGf1 = {1};
constexpr gf k121665 = {0xdb41, 1};
constexpr gf kD = {0x78a3, 0x1359, 0x4dca, 0x75eb, 0xd8ab, 0x4141, 0x0a4d, 0x0070,
                   0xe898, 0x7779, 0x4079, 0x8cc7, 0xfe73, 0x2b6f, 0x6cee, 0x5203};
constexpr gf kD2 = {0xf159, 0x26b2, 0x9b94, 0xebd6, 0xb156, 0x8283, 0x149a, 0x00e0,
                    0xd130, 0xeef3, 0x80f2, 0x198e, 0xfce7, 0x56df, 0xd9dc, 0x2406};
constexpr gf kX = {0xd51a, 0x8f25, 0x2d60, 0xc956, 0xa7b2, 0x9525, 0xc760, 0x692c,
                   0xdc5c, 0xfdd6, 0xe231, 0xc0a4, 0x53fe, 0xcd6e, 0x36d3, 0x2169};
constexpr gf kY = {0x6658, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666,
                   0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666};
constexpr gf kI = {0xa0b0, 0x4a0e, 0x1b27, 0xc4ee, 0xe478, 0xad2f, 0x1806, 0x2f43,
                   0xd7a7, 0x3dfb, 0x0099, 0x2b4d, 0xdf0b, 0x4fc1, 0x2480, 0x2b83};

constexpr std::array<std::uint8_t, 32> kL = {
    0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10};

void car25519(gf &o) noexcept {
  for (int i = 0; i < 16; ++i) {
    o[static_cast<std::size_t>(i)] += (1LL << 16);
    const std::int64_t c = o[static_cast<std::size_t>(i)] >> 16;
    const std::size_t next = static_cast<std::size_t>((i + 1) * (i < 15));
    o[next] += (c - 1) + 37 * (c - 1) * (i == 15);
    o[static_cast<std::size_t>(i)] -= c << 16;
  }
}

void sel25519(gf &p, gf &q, int b) noexcept {
  const std::int64_t c = ~static_cast<std::int64_t>(b - 1);
  for (std::size_t i = 0; i < 16; ++i) {
    const std::int64_t t = c & (p[i] ^ q[i]);
    p[i] ^= t;
    q[i] ^= t;
  }
}

void pack25519(std::uint8_t o[32], const gf &n) noexcept {
  gf t = n;
  car25519(t);
  car25519(t);
  car25519(t);
  gf m{};
  for (int j = 0; j < 2; ++j) {
    m[0] = t[0] - 0xffed;
    for (int i = 1; i < 15; ++i) {
      m[static_cast<std::size_t>(i)] =
          t[static_cast<std::size_t>(i)] - 0xffff - ((m[static_cast<std::size_t>(i - 1)] >> 16) & 1);
      m[static_cast<std::size_t>(i - 1)] &= 0xffff;
    }
    m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
    const int b = static_cast<int>((m[15] >> 16) & 1);
    m[14] &= 0xffff;
    sel25519(t, m, 1 - b);
  }
  for (std::size_t i = 0; i < 16; ++i) {
    o[2 * i] = static_cast<std::uint8_t>(t[i] & 0xff);
    o[2 * i + 1] = static_cast<std::uint8_t>(t[i] >> 8);
  }
}

void unpack25519(gf &o, const std::uint8_t n[32]) noexcept {
  for (std::size_t i = 0; i < 16; ++i)
    o[i] = static_cast<std::int64_t>(n[2 * i]) + (static_cast<std::int64_t>(n[2 * i + 1]) << 8);
  o[15] &= 0x7fff;
}

void A(gf &o, const gf &a, const gf &b) noexcept {
  for (std::size_t i = 0; i < 16; ++i)
    o[i] = a[i] + b[i];
}

void Z(gf &o, const gf &a, const gf &b) noexcept {
  for (std::size_t i = 0; i < 16; ++i)
    o[i] = a[i] - b[i];
}

void M(gf &o, const gf &a, const gf &b) noexcept {
  std::array<std::int64_t, 31> t{};
  for (std::size_t i = 0; i < 16; ++i)
    for (std::size_t j = 0; j < 16; ++j)
      t[i + j] += a[i] * b[j];
  for (std::size_t i = 0; i < 15; ++i)
    t[i] += 38 * t[i + 16];
  for (std::size_t i = 0; i < 16; ++i)
    o[i] = t[i];
  car25519(o);
  car25519(o);
}

void S(gf &o, const gf &a) noexcept { M(o, a, a); }

void inv25519(gf &o, const gf &i) noexcept {
  gf c = i;
  for (int a = 253; a >= 0; --a) {
    S(c, c);
    if (a != 2 && a != 4)
      M(c, c, i);
  }
  o = c;
}

void pow2523(gf &o, const gf &i) noexcept {
  gf c = i;
  for (int a = 250; a >= 0; --a) {
    S(c, c);
    if (a != 1)
      M(c, c, i);
  }
  o = c;
}

int neq25519(const gf &a, const gf &b) noexcept {
  std::uint8_t c[32]{};
  std::uint8_t d[32]{};
  pack25519(c, a);
  pack25519(d, b);
  return !pchat::crypto::constant_time_equal(c, d);
}

std::uint8_t par25519(const gf &a) noexcept {
  std::uint8_t d[32]{};
  pack25519(d, a);
  return d[0] & 1u;
}

using point4 = std::array<gf, 4>;

void ed_add(point4 &p, const point4 &q) noexcept {
  gf a{}, b{}, c{}, d{}, t{}, e{}, f{}, g{}, h{};
  Z(a, p[1], p[0]);
  Z(t, q[1], q[0]);
  M(a, a, t);
  A(b, p[0], p[1]);
  A(t, q[0], q[1]);
  M(b, b, t);
  M(c, p[3], q[3]);
  M(c, c, kD2);
  M(d, p[2], q[2]);
  A(d, d, d);
  Z(e, b, a);
  Z(f, d, c);
  A(g, d, c);
  A(h, b, a);
  M(p[0], e, f);
  M(p[1], h, g);
  M(p[2], g, f);
  M(p[3], e, h);
}

void cswap(point4 &p, point4 &q, std::uint8_t b) noexcept {
  for (std::size_t i = 0; i < 4; ++i)
    sel25519(p[i], q[i], b);
}

void pack_point(std::uint8_t r[32], const point4 &p) noexcept {
  gf tx{}, ty{}, zi{};
  inv25519(zi, p[2]);
  M(tx, p[0], zi);
  M(ty, p[1], zi);
  pack25519(r, ty);
  r[31] ^= static_cast<std::uint8_t>(par25519(tx) << 7);
}

void scalarmult_ed(point4 &p, point4 q, const std::uint8_t s[32]) noexcept {
  p[0] = kGf0;
  p[1] = kGf1;
  p[2] = kGf1;
  p[3] = kGf0;
  for (int i = 255; i >= 0; --i) {
    const std::uint8_t b = (s[static_cast<std::size_t>(i / 8)] >> (i & 7)) & 1u;
    cswap(p, q, b);
    ed_add(q, p);
    ed_add(p, p);
    cswap(p, q, b);
  }
}

void scalarbase_ed(point4 &p, const std::uint8_t s[32]) noexcept {
  point4 q{};
  q[0] = kX;
  q[1] = kY;
  q[2] = kGf1;
  M(q[3], kX, kY);
  scalarmult_ed(p, q, s);
}

void modL(std::uint8_t r[32], std::int64_t x[64]) noexcept {
  for (int i = 63; i >= 32; --i) {
    std::int64_t carry = 0;
    int j = i - 32;
    for (; j < i - 12; ++j) {
      x[j] += carry - 16 * x[i] * static_cast<std::int64_t>(kL[static_cast<std::size_t>(j - (i - 32))]);
      carry = (x[j] + 128) >> 8;
      x[j] -= carry << 8;
    }
    x[j] += carry;
    x[i] = 0;
  }
  std::int64_t carry = 0;
  for (int j = 0; j < 32; ++j) {
    x[j] += carry - (x[31] >> 4) * static_cast<std::int64_t>(kL[static_cast<std::size_t>(j)]);
    carry = x[j] >> 8;
    x[j] &= 255;
  }
  for (int j = 0; j < 32; ++j)
    x[j] -= carry * static_cast<std::int64_t>(kL[static_cast<std::size_t>(j)]);
  for (int i = 0; i < 32; ++i) {
    x[i + 1] += x[i] >> 8;
    r[i] = static_cast<std::uint8_t>(x[i] & 255);
  }
}

void reduce_scalar(std::uint8_t r[64]) noexcept {
  std::int64_t x[64]{};
  for (std::size_t i = 0; i < 64; ++i)
    x[i] = static_cast<std::int64_t>(r[i]);
  for (std::size_t i = 0; i < 64; ++i)
    r[i] = 0;
  modL(r, x);
}

bool unpackneg(point4 &r, const std::uint8_t p[32]) noexcept {
  gf t{}, chk{}, num{}, den{}, den2{}, den4{}, den6{};
  r[2] = kGf1;
  unpack25519(r[1], p);
  S(num, r[1]);
  M(den, num, kD);
  Z(num, num, r[2]);
  A(den, r[2], den);

  S(den2, den);
  S(den4, den2);
  M(den6, den4, den2);
  M(t, den6, num);
  M(t, t, den);

  pow2523(t, t);
  M(t, t, num);
  M(t, t, den);
  M(t, t, den);
  M(r[0], t, den);

  S(chk, r[0]);
  M(chk, chk, den);
  if (neq25519(chk, num))
    M(r[0], r[0], kI);

  S(chk, r[0]);
  M(chk, chk, den);
  if (neq25519(chk, num))
    return false;

  if (par25519(r[0]) == (p[31] >> 7))
    Z(r[0], kGf0, r[0]);

  M(r[3], r[0], r[1]);
  return true;
}

bool is_canonical_scalar(std::span<const std::uint8_t, 32> s) noexcept {
  // Check s < L in little-endian comparison from MSB to LSB.
  for (int i = 31; i >= 0; --i) {
    const std::size_t idx = static_cast<std::size_t>(i);
    if (s[idx] < kL[idx])
      return true;
    if (s[idx] > kL[idx])
      return false;
  }
  return false;  // s == L is non-canonical.
}

}  // namespace

export namespace pchat::crypto {

using key32 = std::array<std::uint8_t, 32>;
using sig64 = std::array<std::uint8_t, 64>;

struct x25519_keypair {
  key32 secret{};
  key32 public_key{};
};

struct ed25519_keypair {
  key32 seed{};
  key32 public_key{};
};

// RFC 7748 X25519 scalar multiplication: out = scalar * peer_u.
[[nodiscard]] inline key32 x25519_scalarmult(std::span<const std::uint8_t, 32> scalar,
                                             std::span<const std::uint8_t, 32> peer_u) noexcept {
  std::uint8_t z[32]{};
  for (std::size_t i = 0; i < 32; ++i)
    z[i] = scalar[i];
  z[0] &= 248u;
  z[31] = static_cast<std::uint8_t>((z[31] & 127u) | 64u);

  gf x{};
  unpack25519(x, peer_u.data());  // Automatically masks top bit (0x7fff) per RFC 7748.

  gf a = kGf1, b = x, c = kGf0, d = kGf1, e{}, f{};
  for (int i = 254; i >= 0; --i) {
    const int bit = (z[static_cast<std::size_t>(i >> 3)] >> (i & 7)) & 1;
    sel25519(a, b, bit);
    sel25519(c, d, bit);
    A(e, a, c);
    Z(a, a, c);
    A(c, b, d);
    Z(b, b, d);
    S(d, e);
    S(f, a);
    M(a, c, a);
    M(c, b, e);
    A(e, a, c);
    Z(a, a, c);
    S(b, a);
    Z(c, d, f);
    M(a, c, k121665);
    A(a, a, d);
    M(c, c, a);
    M(a, d, f);
    M(d, b, x);
    S(b, e);
    sel25519(a, b, bit);
    sel25519(c, d, bit);
  }
  inv25519(c, c);
  M(a, a, c);

  key32 out{};
  pack25519(out.data(), a);
  secure_zero(z);
  return out;
}

[[nodiscard]] inline key32 x25519_public_from_secret(
    std::span<const std::uint8_t, 32> secret) noexcept {
  static constexpr key32 kBasepoint = {9};
  return x25519_scalarmult(secret, kBasepoint);
}

// Perform X25519 ECDH and reject low-order all-zero outputs (RFC 7748 Section 6.1).
[[nodiscard]] inline std::optional<key32> x25519_ecdh(
    std::span<const std::uint8_t, 32> my_secret,
    std::span<const std::uint8_t, 32> peer_public) noexcept {
  const key32 shared = x25519_scalarmult(my_secret, peer_public);
  std::uint8_t acc = 0;
  for (std::uint8_t b : shared)
    acc |= b;
  if (acc == 0)
    return std::nullopt;
  return shared;
}

[[nodiscard]] inline x25519_keypair generate_x25519_keypair() {
  x25519_keypair kp;
  random_bytes(kp.secret);
  kp.secret[0] &= 248u;
  kp.secret[31] = static_cast<std::uint8_t>((kp.secret[31] & 127u) | 64u);
  kp.public_key = x25519_public_from_secret(kp.secret);
  return kp;
}

// RFC 8032 Ed25519 public key derivation from 32-byte seed.
[[nodiscard]] inline key32 ed25519_public_from_seed(
    std::span<const std::uint8_t, 32> seed) noexcept {
  sha512_digest h = sha512(seed);
  h[0] &= 248u;
  h[31] = static_cast<std::uint8_t>((h[31] & 63u) | 64u);
  point4 p{};
  scalarbase_ed(p, h.data());
  key32 pk{};
  pack_point(pk.data(), p);
  secure_zero(h);
  return pk;
}

[[nodiscard]] inline ed25519_keypair generate_ed25519_keypair() {
  ed25519_keypair kp;
  random_bytes(kp.seed);
  kp.public_key = ed25519_public_from_seed(kp.seed);
  return kp;
}

// RFC 8032 Ed25519 deterministic signature (64 bytes: R || S).
[[nodiscard]] inline sig64 ed25519_sign(std::span<const std::uint8_t, 32> seed,
                                        std::span<const std::uint8_t> message) {
  sha512_digest az = sha512(seed);
  az[0] &= 248u;
  az[31] = static_cast<std::uint8_t>((az[31] & 63u) | 64u);

  point4 pub_pt{};
  scalarbase_ed(pub_pt, az.data());
  key32 pk{};
  pack_point(pk.data(), pub_pt);

  // r = SHA-512(az[32..64] || message) mod L
  sha512_hasher rh;
  rh.update(std::span<const std::uint8_t>(az.data() + 32, 32));
  rh.update(message);
  sha512_digest r = rh.finish();
  reduce_scalar(r.data());

  point4 R_pt{};
  scalarbase_ed(R_pt, r.data());
  sig64 sig{};
  pack_point(sig.data(), R_pt);

  // h = SHA-512(R || pk || message) mod L
  sha512_hasher hh;
  hh.update(std::span<const std::uint8_t>(sig.data(), 32));
  hh.update(pk);
  hh.update(message);
  sha512_digest hram = hh.finish();
  reduce_scalar(hram.data());

  // S = (r + h * a) mod L
  std::int64_t x[64]{};
  for (std::size_t i = 0; i < 32; ++i)
    x[i] = static_cast<std::int64_t>(r[i]);
  for (std::size_t i = 0; i < 32; ++i) {
    for (std::size_t j = 0; j < 32; ++j)
      x[i + j] += static_cast<std::int64_t>(hram[i]) * static_cast<std::int64_t>(az[j]);
  }
  modL(sig.data() + 32, x);

  secure_zero(az);
  secure_zero(r);
  return sig;
}

// RFC 8032 Ed25519 signature verification (enforces canonical S < L).
[[nodiscard]] inline bool ed25519_verify(std::span<const std::uint8_t, 32> public_key,
                                         std::span<const std::uint8_t> message,
                                         std::span<const std::uint8_t, 64> sig) noexcept {
  if (!is_canonical_scalar(sig.subspan<32, 32>()))
    return false;
  point4 A_neg{};
  if (!unpackneg(A_neg, public_key.data()))
    return false;

  // Reject all 8 small-order torsion public keys (e.g., all-zero order-4 point):
  // A lies in the order-8 torsion subgroup iff 8 * A == identity (0, 1).
  {
    point4 torsion = A_neg;
    ed_add(torsion, torsion);
    ed_add(torsion, torsion);
    ed_add(torsion, torsion);
    std::uint8_t packed8[32]{};
    pack_point(packed8, torsion);
    static constexpr std::uint8_t kIdentity[32] = {1};
    if (constant_time_equal(packed8, kIdentity))
      return false;
  }

  sha512_hasher hh;
  hh.update(sig.subspan<0, 32>());
  hh.update(public_key);
  hh.update(message);
  sha512_digest h = hh.finish();
  reduce_scalar(h.data());

  point4 p{}, q{};
  scalarmult_ed(p, A_neg, h.data());
  scalarbase_ed(q, sig.data() + 32);
  ed_add(p, q);

  std::uint8_t check[32]{};
  pack_point(check, p);
  return constant_time_equal(check, sig.subspan<0, 32>());
}

// ---------------------------------------------------------------------------
// Milestone 159: Pure C++26 FIPS 203 ML-KEM-768 (Kyber-768) & X25519+ML-KEM-768
//                Hybrid Post-Quantum Key Encapsulation (X-Wing Style, 0% Rust)
// ---------------------------------------------------------------------------

inline constexpr std::size_t kMlkem768EkBytes = 1184u;
inline constexpr std::size_t kMlkem768DkBytes = 2400u;
inline constexpr std::size_t kMlkem768CtBytes = 1088u;
inline constexpr std::size_t kMlkem768SsBytes = 32u;

struct mlkem768_keypair {
  std::array<std::uint8_t, kMlkem768EkBytes> ek{};
  std::array<std::uint8_t, kMlkem768DkBytes> dk{};
};

struct mlkem768_encaps_result {
  key32 shared_secret{};
  std::array<std::uint8_t, kMlkem768CtBytes> ciphertext{};
};

namespace pq_detail {

inline constexpr std::int32_t kQ = 3329;
inline constexpr std::size_t kK = 3u;
using poly = std::array<std::uint16_t, 256u>;

[[nodiscard]] consteval std::uint8_t bitrev7(std::uint8_t x) noexcept {
  std::uint8_t r = 0;
  for (int i = 0; i < 7; ++i)
    r = static_cast<std::uint8_t>((r << 1) | ((x >> i) & 1u));
  return r;
}

[[nodiscard]] consteval std::uint16_t pow_mod_q(std::uint32_t base, std::uint32_t exp) noexcept {
  std::uint32_t res = 1u;
  base %= 3329u;
  while (exp > 0u) {
    if (exp & 1u)
      res = (res * base) % 3329u;
    base = (base * base) % 3329u;
    exp >>= 1u;
  }
  return static_cast<std::uint16_t>(res);
}

[[nodiscard]] consteval std::array<std::uint16_t, 128u> build_zetas() noexcept {
  std::array<std::uint16_t, 128u> out{};
  for (std::size_t i = 0; i < 128u; ++i)
    out[i] = pow_mod_q(17u, bitrev7(static_cast<std::uint8_t>(i)));
  return out;
}

[[nodiscard]] consteval std::array<std::uint16_t, 128u> build_gammas() noexcept {
  std::array<std::uint16_t, 128u> out{};
  for (std::size_t i = 0; i < 128u; ++i)
    out[i] = pow_mod_q(17u, 2u * bitrev7(static_cast<std::uint8_t>(i)) + 1u);
  return out;
}

inline constexpr auto kZetas = build_zetas();
inline constexpr auto kGammas = build_gammas();

[[nodiscard]] inline std::uint16_t mod_q(std::int32_t x) noexcept {
  const std::int32_t r = x % kQ;
  return static_cast<std::uint16_t>(r < 0 ? r + kQ : r);
}

[[nodiscard]] inline poly ntt(poly a) noexcept {
  std::size_t i = 1u;
  for (std::size_t len = 128u; len >= 2u; len >>= 1u) {
    for (std::size_t start = 0; start < 256u; start += 2u * len) {
      const std::int32_t z = kZetas[i++];
      for (std::size_t j = start; j < start + len; ++j) {
        const std::int32_t t = (z * static_cast<std::int32_t>(a[j + len])) % kQ;
        a[j + len] = mod_q(static_cast<std::int32_t>(a[j]) - t);
        a[j] = mod_q(static_cast<std::int32_t>(a[j]) + t);
      }
    }
  }
  return a;
}

[[nodiscard]] inline poly intt(poly a) noexcept {
  std::size_t i = 127u;
  for (std::size_t len = 2u; len <= 128u; len <<= 1u) {
    for (std::size_t start = 0; start < 256u; start += 2u * len) {
      const std::int32_t z = kZetas[i--];
      for (std::size_t j = start; j < start + len; ++j) {
        const std::int32_t t = a[j];
        a[j] = mod_q(t + static_cast<std::int32_t>(a[j + len]));
        a[j + len] = mod_q(z * (static_cast<std::int32_t>(a[j + len]) - t));
      }
    }
  }
  for (auto &c : a)
    c = static_cast<std::uint16_t>((static_cast<std::uint32_t>(c) * 3303u) % 3329u);
  return a;
}

[[nodiscard]] inline poly mul_ntt(const poly &a, const poly &b) noexcept {
  poly c{};
  for (std::size_t i = 0; i < 128u; ++i) {
    const std::int32_t g = kGammas[i];
    const std::int32_t a0 = a[2u * i];
    const std::int32_t a1 = a[2u * i + 1u];
    const std::int32_t b0 = b[2u * i];
    const std::int32_t b1 = b[2u * i + 1u];
    c[2u * i] = mod_q(a0 * b0 + ((a1 * b1) % kQ) * g);
    c[2u * i + 1u] = mod_q(a0 * b1 + a1 * b0);
  }
  return c;
}

[[nodiscard]] inline std::uint16_t compress_d(std::uint16_t x, std::uint32_t d) noexcept {
  const std::uint32_t num = (static_cast<std::uint32_t>(x) << d) + 1664u;
  return static_cast<std::uint16_t>((num / 3329u) & ((1u << d) - 1u));
}

[[nodiscard]] inline std::uint16_t decompress_d(std::uint16_t y, std::uint32_t d) noexcept {
  const std::uint32_t num = static_cast<std::uint32_t>(y) * 3329u + (1u << (d - 1u));
  return static_cast<std::uint16_t>(num >> d);
}

inline void byte_encode(const poly &f, std::uint32_t d, std::uint8_t *dst) noexcept {
  const std::size_t nbytes = 32u * d;
  std::fill_n(dst, nbytes, std::uint8_t{0});
  for (std::size_t i = 0; i < 256u; ++i) {
    for (std::uint32_t b = 0; b < d; ++b) {
      if ((f[i] >> b) & 1u) {
        const std::size_t idx = i * d + b;
        dst[idx / 8u] = static_cast<std::uint8_t>(dst[idx / 8u] | (1u << (idx % 8u)));
      }
    }
  }
}

[[nodiscard]] inline poly byte_decode(const std::uint8_t *src, std::uint32_t d) noexcept {
  poly f{};
  const std::uint16_t m = (d == 12u) ? 3329u : static_cast<std::uint16_t>(1u << d);
  for (std::size_t i = 0; i < 256u; ++i) {
    std::uint16_t v = 0;
    for (std::uint32_t b = 0; b < d; ++b) {
      const std::size_t idx = i * d + b;
      v = static_cast<std::uint16_t>(v | (((src[idx / 8u] >> (idx % 8u)) & 1u) << b));
    }
    f[i] = static_cast<std::uint16_t>(v % m);
  }
  return f;
}

[[nodiscard]] inline poly sample_ntt(std::span<const std::uint8_t, 32> rho, std::uint8_t j,
                                     std::uint8_t i) {
  std::array<std::uint8_t, 34u> seed{};
  std::copy(rho.begin(), rho.end(), seed.begin());
  seed[32] = j;
  seed[33] = i;
  const auto stream = shake128(seed, 1008u);
  poly a{};
  std::size_t cnt = 0;
  std::size_t p = 0;
  while (cnt < 256u && p + 2u < stream.size()) {
    const std::uint16_t d1 =
        static_cast<std::uint16_t>(stream[p] | ((stream[p + 1u] & 0x0Fu) << 8));
    const std::uint16_t d2 =
        static_cast<std::uint16_t>((stream[p + 1u] >> 4) | (static_cast<std::uint16_t>(stream[p + 2u]) << 4));
    p += 3u;
    if (d1 < 3329u)
      a[cnt++] = d1;
    if (d2 < 3329u && cnt < 256u)
      a[cnt++] = d2;
  }
  return a;
}

[[nodiscard]] inline poly sample_cbd2(std::span<const std::uint8_t, 32> sigma, std::uint8_t nonce) {
  std::array<std::uint8_t, 33u> in{};
  std::copy(sigma.begin(), sigma.end(), in.begin());
  in[32] = nonce;
  const auto buf = shake256(in, 128u);
  poly f{};
  for (std::size_t i = 0; i < 256u; ++i) {
    const std::uint8_t nib = static_cast<std::uint8_t>(buf[i / 2u] >> (4u * (i & 1u)));
    const std::int32_t x = (nib & 1u) + ((nib >> 1) & 1u);
    const std::int32_t y = ((nib >> 2) & 1u) + ((nib >> 3) & 1u);
    f[i] = mod_q(x - y);
  }
  return f;
}

inline void kpke_encrypt(std::span<const std::uint8_t, kMlkem768EkBytes> ek,
                         std::span<const std::uint8_t, 32> m,
                         std::span<const std::uint8_t, 32> r,
                         std::array<std::uint8_t, kMlkem768CtBytes> &ct_out) {
  std::array<poly, kK> t{};
  for (std::size_t i = 0; i < kK; ++i)
    t[i] = byte_decode(ek.data() + i * 384u, 12u);
  std::array<std::uint8_t, 32u> rho{};
  std::copy_n(ek.data() + 1152u, 32u, rho.begin());

  std::array<std::array<poly, kK>, kK> a_mat{};
  for (std::size_t i = 0; i < kK; ++i)
    for (std::size_t j = 0; j < kK; ++j)
      a_mat[i][j] = sample_ntt(rho, static_cast<std::uint8_t>(j), static_cast<std::uint8_t>(i));

  std::array<poly, kK> y{};
  std::array<poly, kK> e1{};
  for (std::size_t i = 0; i < kK; ++i) {
    y[i] = ntt(sample_cbd2(r, static_cast<std::uint8_t>(i)));
    e1[i] = sample_cbd2(r, static_cast<std::uint8_t>(kK + i));
  }
  const poly e2 = sample_cbd2(r, static_cast<std::uint8_t>(2u * kK));

  for (std::size_t i = 0; i < kK; ++i) {
    poly acc{};
    for (std::size_t j = 0; j < kK; ++j) {
      const poly prod = mul_ntt(a_mat[j][i], y[j]);
      for (std::size_t c = 0; c < 256u; ++c)
        acc[c] = mod_q(static_cast<std::int32_t>(acc[c]) + static_cast<std::int32_t>(prod[c]));
    }
    const poly inv = intt(acc);
    poly u_comp{};
    for (std::size_t c = 0; c < 256u; ++c) {
      const std::uint16_t u =
          mod_q(static_cast<std::int32_t>(inv[c]) + static_cast<std::int32_t>(e1[i][c]));
      u_comp[c] = compress_d(u, 10u);
    }
    byte_encode(u_comp, 10u, ct_out.data() + i * 320u);
  }

  const poly m_bits = byte_decode(m.data(), 1u);
  poly vacc{};
  for (std::size_t j = 0; j < kK; ++j) {
    const poly prod = mul_ntt(t[j], y[j]);
    for (std::size_t c = 0; c < 256u; ++c)
      vacc[c] = mod_q(static_cast<std::int32_t>(vacc[c]) + static_cast<std::int32_t>(prod[c]));
  }
  const poly vinv = intt(vacc);
  poly v_comp{};
  for (std::size_t c = 0; c < 256u; ++c) {
    const std::uint16_t mu = decompress_d(m_bits[c], 1u);
    const std::uint16_t v =
        mod_q(static_cast<std::int32_t>(vinv[c]) + static_cast<std::int32_t>(e2[c]) +
              static_cast<std::int32_t>(mu));
    v_comp[c] = compress_d(v, 4u);
  }
  byte_encode(v_comp, 4u, ct_out.data() + 960u);
}

[[nodiscard]] inline key32 kpke_decrypt(std::span<const std::uint8_t, 1152> dk_pke,
                                        std::span<const std::uint8_t, kMlkem768CtBytes> ct) {
  std::array<poly, kK> u{};
  std::array<poly, kK> s{};
  for (std::size_t i = 0; i < kK; ++i) {
    const poly uc = byte_decode(ct.data() + i * 320u, 10u);
    for (std::size_t c = 0; c < 256u; ++c)
      u[i][c] = decompress_d(uc[c], 10u);
    s[i] = byte_decode(dk_pke.data() + i * 384u, 12u);
  }
  const poly vc = byte_decode(ct.data() + 960u, 4u);
  poly acc{};
  for (std::size_t i = 0; i < kK; ++i) {
    const poly prod = mul_ntt(s[i], ntt(u[i]));
    for (std::size_t c = 0; c < 256u; ++c)
      acc[c] = mod_q(static_cast<std::int32_t>(acc[c]) + static_cast<std::int32_t>(prod[c]));
  }
  const poly inv = intt(acc);
  poly w{};
  for (std::size_t c = 0; c < 256u; ++c) {
    const std::uint16_t v = decompress_d(vc[c], 4u);
    w[c] = compress_d(mod_q(static_cast<std::int32_t>(v) - static_cast<std::int32_t>(inv[c])), 1u);
  }
  key32 m{};
  byte_encode(w, 1u, m.data());
  return m;
}

}  // namespace pq_detail

// FIPS 203 Section 7.2 Encapsulation Key Modulus Check (every 12-bit coeff must be < 3329).
[[nodiscard]] inline bool mlkem768_validate_ek(
    std::span<const std::uint8_t, kMlkem768EkBytes> ek) noexcept {
  for (std::size_t p = 0; p < 1152u; p += 3u) {
    const std::uint16_t c0 = static_cast<std::uint16_t>(ek[p] | ((ek[p + 1u] & 0x0Fu) << 8));
    const std::uint16_t c1 =
        static_cast<std::uint16_t>((ek[p + 1u] >> 4) | (static_cast<std::uint16_t>(ek[p + 2u]) << 4));
    if (c0 >= 3329u || c1 >= 3329u)
      return false;
  }
  return true;
}

// FIPS 203 Algorithm 16: ML-KEM-768 KeyGen_internal(d, z).
[[nodiscard]] inline mlkem768_keypair mlkem768_keygen_deterministic(
    std::span<const std::uint8_t, 32> d, std::span<const std::uint8_t, 32> z) {
  std::array<std::uint8_t, 33u> d_k{};
  std::copy(d.begin(), d.end(), d_k.begin());
  d_k[32] = 3u;  // FIPS 203 domain separator k = 3
  const auto g = sha3_512(d_k);
  std::array<std::uint8_t, 32u> rho{};
  std::array<std::uint8_t, 32u> sigma{};
  std::copy_n(g.begin(), 32u, rho.begin());
  std::copy_n(g.begin() + 32, 32u, sigma.begin());

  std::array<std::array<pq_detail::poly, 3u>, 3u> a_mat{};
  for (std::size_t i = 0; i < 3u; ++i)
    for (std::size_t j = 0; j < 3u; ++j)
      a_mat[i][j] = pq_detail::sample_ntt(rho, static_cast<std::uint8_t>(j),
                                          static_cast<std::uint8_t>(i));

  std::array<pq_detail::poly, 3u> s{};
  std::array<pq_detail::poly, 3u> e{};
  for (std::size_t i = 0; i < 3u; ++i) {
    s[i] = pq_detail::ntt(pq_detail::sample_cbd2(sigma, static_cast<std::uint8_t>(i)));
    e[i] = pq_detail::ntt(pq_detail::sample_cbd2(sigma, static_cast<std::uint8_t>(3u + i)));
  }

  mlkem768_keypair kp;
  for (std::size_t i = 0; i < 3u; ++i) {
    pq_detail::poly t = e[i];
    for (std::size_t j = 0; j < 3u; ++j) {
      const auto prod = pq_detail::mul_ntt(a_mat[i][j], s[j]);
      for (std::size_t c = 0; c < 256u; ++c)
        t[c] = pq_detail::mod_q(static_cast<std::int32_t>(t[c]) + static_cast<std::int32_t>(prod[c]));
    }
    pq_detail::byte_encode(t, 12u, kp.ek.data() + i * 384u);
    pq_detail::byte_encode(s[i], 12u, kp.dk.data() + i * 384u);
  }
  std::copy(rho.begin(), rho.end(), kp.ek.data() + 1152u);
  std::copy(kp.ek.begin(), kp.ek.end(), kp.dk.data() + 1152u);
  const auto h_ek = sha3_256(kp.ek);
  std::copy(h_ek.begin(), h_ek.end(), kp.dk.data() + 2336u);
  std::copy(z.begin(), z.end(), kp.dk.data() + 2368u);
  return kp;
}

// FIPS 203 Algorithm 17: ML-KEM-768 Encaps_internal(ek, m).
[[nodiscard]] inline std::optional<mlkem768_encaps_result> mlkem768_encaps_deterministic(
    std::span<const std::uint8_t, kMlkem768EkBytes> ek, std::span<const std::uint8_t, 32> m) {
  if (!mlkem768_validate_ek(ek))
    return std::nullopt;
  const auto h_ek = sha3_256(ek);
  std::array<std::uint8_t, 64u> mh{};
  std::copy(m.begin(), m.end(), mh.begin());
  std::copy(h_ek.begin(), h_ek.end(), mh.begin() + 32);
  const auto kr = sha3_512(mh);

  mlkem768_encaps_result out;
  std::copy_n(kr.begin(), 32u, out.shared_secret.begin());
  std::array<std::uint8_t, 32u> r{};
  std::copy_n(kr.begin() + 32, 32u, r.begin());
  pq_detail::kpke_encrypt(ek, m, r, out.ciphertext);
  return out;
}

// FIPS 203 Algorithm 18: ML-KEM-768 Decaps_internal(dk, c) with constant-time implicit rejection.
[[nodiscard]] inline key32 mlkem768_decaps(
    std::span<const std::uint8_t, kMlkem768DkBytes> dk,
    std::span<const std::uint8_t, kMlkem768CtBytes> ct) {
  const auto dk_pke = dk.subspan<0, 1152>();
  const auto ek = dk.subspan<1152, kMlkem768EkBytes>();
  const auto h = dk.subspan<2336, 32>();
  const auto z = dk.subspan<2368, 32>();

  const key32 m_p = pq_detail::kpke_decrypt(dk_pke, ct);
  std::array<std::uint8_t, 64u> mh{};
  std::copy(m_p.begin(), m_p.end(), mh.begin());
  std::copy(h.begin(), h.end(), mh.begin() + 32);
  const auto kr = sha3_512(mh);

  key32 k_p{};
  std::array<std::uint8_t, 32u> r_p{};
  std::copy_n(kr.begin(), 32u, k_p.begin());
  std::copy_n(kr.begin() + 32, 32u, r_p.begin());

  byte_vec zc;
  zc.reserve(32u + kMlkem768CtBytes);
  zc.insert(zc.end(), z.begin(), z.end());
  zc.insert(zc.end(), ct.begin(), ct.end());
  const auto k_bar = shake256(zc, 32u);

  std::array<std::uint8_t, kMlkem768CtBytes> c_p{};
  pq_detail::kpke_encrypt(ek, m_p, r_p, c_p);

  const bool eq = constant_time_equal(ct, c_p);
  const std::uint8_t mask = eq ? 0xFFu : 0x00u;
  key32 out{};
  for (std::size_t i = 0; i < 32u; ++i)
    out[i] = static_cast<std::uint8_t>((k_p[i] & mask) | (k_bar[i] & static_cast<std::uint8_t>(~mask)));
  return out;
}

// X-Wing Style Hybrid Post-Quantum KEM: X25519 + FIPS 203 ML-KEM-768 Combiner.
struct pq_hybrid_keypair {
  mlkem768_keypair mlkem{};
  x25519_keypair x25519{};
};

struct pq_hybrid_encaps_result {
  key32 shared_secret{};
  std::array<std::uint8_t, kMlkem768CtBytes> mlkem_ct{};
  key32 x25519_ct{};
};

[[nodiscard]] inline key32 combine_pq_hybrid_ss(std::span<const std::uint8_t, 32> ss_pq,
                                                std::span<const std::uint8_t, 32> ss_x25519,
                                                std::span<const std::uint8_t, 32> x25519_ct,
                                                std::span<const std::uint8_t, 32> x25519_pk) {
  static constexpr std::array<std::uint8_t, 6> kXWingLabel = {0x5cu, 0x2eu, 0x2fu, 0x2fu, 0x5eu, 0x5cu};
  byte_vec buf;
  buf.reserve(6u + 128u);
  buf.insert(buf.end(), kXWingLabel.begin(), kXWingLabel.end());
  buf.insert(buf.end(), ss_pq.begin(), ss_pq.end());
  buf.insert(buf.end(), ss_x25519.begin(), ss_x25519.end());
  buf.insert(buf.end(), x25519_ct.begin(), x25519_ct.end());
  buf.insert(buf.end(), x25519_pk.begin(), x25519_pk.end());
  return sha3_256(buf);
}

[[nodiscard]] inline pq_hybrid_keypair pq_hybrid_keygen(std::span<const std::uint8_t, 32> seed) {
  const auto expanded = shake256(seed, 96u);
  std::array<std::uint8_t, 32u> d{};
  std::array<std::uint8_t, 32u> z{};
  std::array<std::uint8_t, 32u> xsk{};
  std::copy_n(expanded.begin(), 32u, d.begin());
  std::copy_n(expanded.begin() + 32, 32u, z.begin());
  std::copy_n(expanded.begin() + 64, 32u, xsk.begin());
  pq_hybrid_keypair kp;
  kp.mlkem = mlkem768_keygen_deterministic(d, z);
  kp.x25519.secret = xsk;
  kp.x25519.public_key = x25519_public_from_secret(kp.x25519.secret);
  return kp;
}

[[nodiscard]] inline std::optional<pq_hybrid_encaps_result> pq_hybrid_encaps(
    std::span<const std::uint8_t, kMlkem768EkBytes> mlkem_ek,
    std::span<const std::uint8_t, 32> x25519_pk, std::span<const std::uint8_t, 32> eph_seed) {
  const auto expanded = shake256(eph_seed, 64u);
  std::array<std::uint8_t, 32u> m{};
  std::array<std::uint8_t, 32u> eph_xsk{};
  std::copy_n(expanded.begin(), 32u, m.begin());
  std::copy_n(expanded.begin() + 32, 32u, eph_xsk.begin());

  const auto pq = mlkem768_encaps_deterministic(mlkem_ek, m);
  if (!pq)
    return std::nullopt;
  const auto ss_x = x25519_ecdh(eph_xsk, x25519_pk);
  if (!ss_x)
    return std::nullopt;

  pq_hybrid_encaps_result out;
  out.mlkem_ct = pq->ciphertext;
  out.x25519_ct = x25519_public_from_secret(eph_xsk);
  out.shared_secret = combine_pq_hybrid_ss(pq->shared_secret, *ss_x, out.x25519_ct, x25519_pk);
  return out;
}

[[nodiscard]] inline std::optional<key32> pq_hybrid_decaps(
    const pq_hybrid_keypair &kp, std::span<const std::uint8_t, kMlkem768CtBytes> mlkem_ct,
    std::span<const std::uint8_t, 32> x25519_ct) {
  const key32 ss_pq = mlkem768_decaps(kp.mlkem.dk, mlkem_ct);
  const auto ss_x = x25519_ecdh(kp.x25519.secret, x25519_ct);
  if (!ss_x)
    return std::nullopt;
  return combine_pq_hybrid_ss(ss_pq, *ss_x, x25519_ct, kp.x25519.public_key);
}

// ============================================================================
// M169: Pure C++26 Post-Quantum Hash-Based Signatures (WOTS+ & XMSS-SHAKE-128)
//       + Hybrid Ed25519+XMSS-SHAKE-128 Cross-Signing & Device Attestation
// Built strictly atop FIPS 202 SHAKE256 (n=16B = 128-bit PQ security, w=16,
// len1=32, len2=3, len=35 WOTS+ chains, configurable Merkle tree height 1..8).
// ============================================================================
inline constexpr std::size_t kXmssN = 16u;
inline constexpr std::uint32_t kWotsW = 16u;
inline constexpr std::size_t kWotsLen1 = 32u;
inline constexpr std::size_t kWotsLen2 = 3u;
inline constexpr std::size_t kWotsLen = kWotsLen1 + kWotsLen2;  // 35 chains

using xmss_node = std::array<std::uint8_t, kXmssN>;

namespace xmss_detail {

inline void append_be32(byte_vec &dst, std::uint32_t v) {
  dst.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFFu));
  dst.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
  dst.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
  dst.push_back(static_cast<std::uint8_t>(v & 0xFFu));
}

inline void append_adrs(byte_vec &dst, std::uint32_t tag, std::uint32_t a, std::uint32_t b,
                        std::uint32_t c) {
  append_be32(dst, tag);
  append_be32(dst, a);
  append_be32(dst, b);
  append_be32(dst, c);
}

[[nodiscard]] inline xmss_node shake_n(std::span<const std::uint8_t> in) {
  const auto out = shake256(in, kXmssN);
  xmss_node n{};
  std::copy_n(out.begin(), kXmssN, n.begin());
  return n;
}

[[nodiscard]] inline xmss_node prf_sk(const xmss_node &sk_seed, const xmss_node &pub_seed,
                                      std::uint32_t leaf, std::uint32_t chain) {
  byte_vec buf;
  buf.reserve(16u + 32u);
  append_adrs(buf, 1u, leaf, chain, 0u);
  buf.insert(buf.end(), sk_seed.begin(), sk_seed.end());
  buf.insert(buf.end(), pub_seed.begin(), pub_seed.end());
  return shake_n(buf);
}

[[nodiscard]] inline xmss_node chain_step(const xmss_node &pub_seed, std::uint32_t leaf,
                                          std::uint32_t chain, std::uint32_t step,
                                          const xmss_node &x) {
  byte_vec buf;
  buf.reserve(16u + 32u);
  append_adrs(buf, 2u, leaf, chain, step);
  buf.insert(buf.end(), pub_seed.begin(), pub_seed.end());
  buf.insert(buf.end(), x.begin(), x.end());
  return shake_n(buf);
}

[[nodiscard]] inline xmss_node chain_eval(const xmss_node &pub_seed, std::uint32_t leaf,
                                          std::uint32_t chain, std::uint32_t start,
                                          std::uint32_t steps, const xmss_node &x) {
  xmss_node cur = x;
  for (std::uint32_t s = start; s < start + steps; ++s)
    cur = chain_step(pub_seed, leaf, chain, s, cur);
  return cur;
}

[[nodiscard]] inline xmss_node wots_pk_compress(const xmss_node &pub_seed, std::uint32_t leaf,
                                                const std::array<xmss_node, kWotsLen> &pks) {
  byte_vec buf;
  buf.reserve(16u + kXmssN + kWotsLen * kXmssN);
  append_adrs(buf, 3u, leaf, 0u, 0u);
  buf.insert(buf.end(), pub_seed.begin(), pub_seed.end());
  for (const auto &pk : pks)
    buf.insert(buf.end(), pk.begin(), pk.end());
  return shake_n(buf);
}

[[nodiscard]] inline xmss_node tree_hash_node(const xmss_node &pub_seed, std::uint32_t height,
                                              std::uint32_t idx, const xmss_node &left,
                                              const xmss_node &right) {
  byte_vec buf;
  buf.reserve(16u + 3u * kXmssN);
  append_adrs(buf, 4u, height, idx, 0u);
  buf.insert(buf.end(), pub_seed.begin(), pub_seed.end());
  buf.insert(buf.end(), left.begin(), left.end());
  buf.insert(buf.end(), right.begin(), right.end());
  return shake_n(buf);
}

[[nodiscard]] inline std::array<std::uint8_t, kWotsLen> msg_digest_nibbles(
    const xmss_node &r, const xmss_node &root, std::uint32_t leaf,
    std::span<const std::uint8_t> msg) {
  byte_vec buf;
  buf.reserve(16u + 2u * kXmssN + msg.size());
  append_adrs(buf, 5u, leaf, 0u, 0u);
  buf.insert(buf.end(), r.begin(), r.end());
  buf.insert(buf.end(), root.begin(), root.end());
  buf.insert(buf.end(), msg.begin(), msg.end());
  const xmss_node dig = shake_n(buf);

  std::array<std::uint8_t, kWotsLen> nib{};
  std::uint32_t csum = 0;
  for (std::size_t i = 0; i < kXmssN; ++i) {
    nib[2u * i] = static_cast<std::uint8_t>((dig[i] >> 4) & 0x0Fu);
    nib[2u * i + 1u] = static_cast<std::uint8_t>(dig[i] & 0x0Fu);
    csum += (15u - nib[2u * i]) + (15u - nib[2u * i + 1u]);
  }
  nib[32] = static_cast<std::uint8_t>((csum >> 8) & 0x0Fu);
  nib[33] = static_cast<std::uint8_t>((csum >> 4) & 0x0Fu);
  nib[34] = static_cast<std::uint8_t>(csum & 0x0Fu);
  return nib;
}

[[nodiscard]] inline xmss_node prf_msg(const xmss_node &sk_prf, std::uint32_t leaf,
                                       std::span<const std::uint8_t> msg) {
  byte_vec buf;
  buf.reserve(16u + kXmssN + msg.size());
  append_adrs(buf, 6u, leaf, 0u, 0u);
  buf.insert(buf.end(), sk_prf.begin(), sk_prf.end());
  buf.insert(buf.end(), msg.begin(), msg.end());
  return shake_n(buf);
}

[[nodiscard]] inline byte_vec domain_bind_hybrid(std::span<const std::uint8_t> msg) {
  static constexpr char kDomain[] = "pchat-hybrid-ed25519-xmss-v1";
  byte_vec out;
  out.reserve(sizeof(kDomain) + msg.size());
  for (std::size_t i = 0; i < sizeof(kDomain); ++i)  // includes trailing NUL separator
    out.push_back(static_cast<std::uint8_t>(kDomain[i]));
  out.insert(out.end(), msg.begin(), msg.end());
  return out;
}

}  // namespace xmss_detail

struct xmss_public_key {
  xmss_node root{};
  xmss_node pub_seed{};
  std::uint8_t height = 4;
};

struct xmss_signature {
  std::uint32_t leaf_index = 0;
  xmss_node r{};
  std::array<xmss_node, kWotsLen> wots_sig{};
  std::vector<xmss_node> auth_path{};
};

struct xmss_keypair {
  xmss_node sk_seed{};
  xmss_node sk_prf{};
  xmss_public_key pk{};
  std::uint32_t next_leaf_index = 0;
  std::vector<std::vector<xmss_node>> tree_levels{};

  [[nodiscard]] std::uint32_t max_signatures() const noexcept {
    return static_cast<std::uint32_t>(1u) << pk.height;
  }

  [[nodiscard]] std::uint32_t remaining_signatures() const noexcept {
    const std::uint32_t cap = max_signatures();
    return next_leaf_index >= cap ? 0u : (cap - next_leaf_index);
  }
};

[[nodiscard]] inline xmss_keypair xmss_keygen(std::span<const std::uint8_t, 32> seed,
                                              std::uint8_t height = 4) {
  const std::uint8_t h = std::clamp<std::uint8_t>(height, 1u, 8u);
  const auto exp = shake256(seed, 3u * kXmssN);
  xmss_keypair kp;
  std::copy_n(exp.begin(), kXmssN, kp.sk_seed.begin());
  std::copy_n(exp.begin() + static_cast<std::ptrdiff_t>(kXmssN), kXmssN, kp.sk_prf.begin());
  std::copy_n(exp.begin() + static_cast<std::ptrdiff_t>(2u * kXmssN), kXmssN,
              kp.pk.pub_seed.begin());
  kp.pk.height = h;
  kp.next_leaf_index = 0;

  const std::uint32_t leaf_count = static_cast<std::uint32_t>(1u) << h;
  std::vector<xmss_node> leaves;
  leaves.reserve(leaf_count);
  for (std::uint32_t lf = 0; lf < leaf_count; ++lf) {
    std::array<xmss_node, kWotsLen> pks{};
    for (std::uint32_t ch = 0; ch < kWotsLen; ++ch) {
      const auto sk_el = xmss_detail::prf_sk(kp.sk_seed, kp.pk.pub_seed, lf, ch);
      pks[ch] = xmss_detail::chain_eval(kp.pk.pub_seed, lf, ch, 0u, kWotsW - 1u, sk_el);
    }
    leaves.push_back(xmss_detail::wots_pk_compress(kp.pk.pub_seed, lf, pks));
  }

  kp.tree_levels.clear();
  kp.tree_levels.reserve(static_cast<std::size_t>(h) + 1u);
  kp.tree_levels.push_back(std::move(leaves));
  for (std::uint32_t lvl = 1; lvl <= h; ++lvl) {
    const auto &prev = kp.tree_levels.back();
    std::vector<xmss_node> cur;
    cur.reserve(prev.size() / 2u);
    for (std::size_t i = 0; i < prev.size() / 2u; ++i) {
      cur.push_back(xmss_detail::tree_hash_node(kp.pk.pub_seed, lvl, static_cast<std::uint32_t>(i),
                                                prev[2u * i], prev[2u * i + 1u]));
    }
    kp.tree_levels.push_back(std::move(cur));
  }
  kp.pk.root = kp.tree_levels.back()[0];
  return kp;
}

[[nodiscard]] inline std::optional<xmss_signature> xmss_sign(xmss_keypair &kp,
                                                             std::span<const std::uint8_t> msg) {
  if (kp.next_leaf_index >= kp.max_signatures())
    return std::nullopt;
  if (kp.tree_levels.size() < static_cast<std::size_t>(kp.pk.height) + 1u)
    return std::nullopt;

  const std::uint32_t lf = kp.next_leaf_index++;
  xmss_signature sig;
  sig.leaf_index = lf;
  sig.r = xmss_detail::prf_msg(kp.sk_prf, lf, msg);
  const auto nib = xmss_detail::msg_digest_nibbles(sig.r, kp.pk.root, lf, msg);
  for (std::uint32_t ch = 0; ch < kWotsLen; ++ch) {
    const auto sk_el = xmss_detail::prf_sk(kp.sk_seed, kp.pk.pub_seed, lf, ch);
    sig.wots_sig[ch] = xmss_detail::chain_eval(kp.pk.pub_seed, lf, ch, 0u, nib[ch], sk_el);
  }
  sig.auth_path.reserve(kp.pk.height);
  for (std::uint32_t lvl = 0; lvl < kp.pk.height; ++lvl) {
    const std::uint32_t sib = (lf >> lvl) ^ 1u;
    sig.auth_path.push_back(kp.tree_levels[lvl][sib]);
  }
  return sig;
}

[[nodiscard]] inline bool xmss_verify(const xmss_public_key &pk, std::span<const std::uint8_t> msg,
                                      const xmss_signature &sig) {
  if (pk.height < 1u || pk.height > 8u)
    return false;
  if (sig.auth_path.size() != pk.height)
    return false;
  const std::uint32_t cap = static_cast<std::uint32_t>(1u) << pk.height;
  if (sig.leaf_index >= cap)
    return false;

  const auto nib = xmss_detail::msg_digest_nibbles(sig.r, pk.root, sig.leaf_index, msg);
  std::array<xmss_node, kWotsLen> pks{};
  for (std::uint32_t ch = 0; ch < kWotsLen; ++ch) {
    pks[ch] = xmss_detail::chain_eval(pk.pub_seed, sig.leaf_index, ch, nib[ch],
                                      (kWotsW - 1u) - nib[ch], sig.wots_sig[ch]);
  }
  xmss_node node = xmss_detail::wots_pk_compress(pk.pub_seed, sig.leaf_index, pks);
  for (std::uint32_t lvl = 0; lvl < pk.height; ++lvl) {
    const std::uint32_t parent_idx = sig.leaf_index >> (lvl + 1u);
    if (((sig.leaf_index >> lvl) & 1u) == 0u)
      node = xmss_detail::tree_hash_node(pk.pub_seed, lvl + 1u, parent_idx, node, sig.auth_path[lvl]);
    else
      node = xmss_detail::tree_hash_node(pk.pub_seed, lvl + 1u, parent_idx, sig.auth_path[lvl], node);
  }
  return constant_time_equal(node, pk.root);
}

// Hybrid Post-Quantum Cross-Signing: RFC 8032 Ed25519 + XMSS-SHAKE-128.
struct pq_hybrid_sig_keypair {
  ed25519_keypair ed25519{};
  xmss_keypair xmss{};
};

struct pq_hybrid_signature {
  sig64 ed25519_sig{};
  xmss_signature xmss_sig{};
};

[[nodiscard]] inline pq_hybrid_sig_keypair pq_hybrid_sig_keygen(
    std::span<const std::uint8_t, 32> seed, std::uint8_t xmss_height = 4) {
  const auto exp = shake256(seed, 64u);
  key32 ed_seed{};
  key32 xmss_seed{};
  std::copy_n(exp.begin(), 32u, ed_seed.begin());
  std::copy_n(exp.begin() + 32, 32u, xmss_seed.begin());

  pq_hybrid_sig_keypair kp;
  kp.ed25519.seed = ed_seed;
  kp.ed25519.public_key = ed25519_public_from_seed(kp.ed25519.seed);
  kp.xmss = xmss_keygen(xmss_seed, xmss_height);
  return kp;
}

[[nodiscard]] inline std::optional<pq_hybrid_signature> pq_hybrid_sign(
    pq_hybrid_sig_keypair &kp, std::span<const std::uint8_t> msg) {
  const auto bound = xmss_detail::domain_bind_hybrid(msg);
  auto xsig = xmss_sign(kp.xmss, bound);
  if (!xsig)
    return std::nullopt;
  pq_hybrid_signature out;
  out.ed25519_sig = ed25519_sign(kp.ed25519.seed, bound);
  out.xmss_sig = std::move(*xsig);
  return out;
}

[[nodiscard]] inline bool pq_hybrid_verify(std::span<const std::uint8_t, 32> ed25519_pk,
                                           const xmss_public_key &xmss_pk,
                                           std::span<const std::uint8_t> msg,
                                           const pq_hybrid_signature &sig) {
  const auto bound = xmss_detail::domain_bind_hybrid(msg);
  const bool ed_ok = ed25519_verify(ed25519_pk, bound, sig.ed25519_sig);
  const bool pq_ok = xmss_verify(xmss_pk, bound, sig.xmss_sig);
  return ed_ok && pq_ok;
}

}  // namespace pchat::crypto
