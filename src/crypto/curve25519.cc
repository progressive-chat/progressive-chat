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

}  // namespace pchat::crypto
