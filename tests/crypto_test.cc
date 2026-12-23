// SPDX-License-Identifier: AGPL-3.0-only
// Unit tests for Layer 1 pure C++26 cryptographic primitives (0% Rust).
module;
#include "tests.h"

export module pchat.test.crypto;

import std;
import pchat.crypto.primitives;

int main() {
  using namespace pchat::crypto;

  // FIPS 180-4 SHA-256 known test vector ("abc")
  const auto digest = sha256("abc");
  PCHAT_EXPECT(to_hex(digest) ==
               "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

  // RFC 4231 HMAC-SHA256 test case 2 (key="Jefe", data="what do ya want for nothing?")
  const std::string key = "Jefe";
  const std::string data = "what do ya want for nothing?";
  const auto mac = hmac_sha256(
      std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(key.data()), key.size()),
      std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(data.data()), data.size()));
  PCHAT_EXPECT(to_hex(mac) ==
               "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");

  // HKDF-SHA256 deterministic derivation
  const byte_vec ikm(32, 0x0bu);
  const byte_vec salt = {0x00, 0x01, 0x02, 0x03};
  const byte_vec info = {'O', 'L', 'M', '_', 'R', 'O', 'O', 'T'};
  const auto okm = hkdf_sha256(salt, ikm, info, 64);
  PCHAT_EXPECT(okm.size() == 64);
  PCHAT_EXPECT(constant_time_equal(okm, hkdf_sha256(salt, ikm, info, 64)));

  // Unpadded Base64 (Matrix canonical) & decode roundtrip
  const byte_vec raw = {'M', 'a', 't', 'r', 'i', 'x', '2', '6'};
  const std::string b64 = base64_encode(raw, false);
  PCHAT_EXPECT(b64.find('=') == std::string::npos);
  const auto decoded = base64_decode(b64);
  PCHAT_EXPECT(decoded.has_value() && constant_time_equal(raw, *decoded));

  // Matrix SSSS Recovery Key Base58 grouping (starts with "Es" for prefix 0x8B 0x01)
  std::array<std::uint8_t, 32> recovery{};
  recovery.fill(0x42u);
  const std::string formatted = format_matrix_recovery_key(recovery);
  PCHAT_EXPECT(formatted.starts_with("Es"));
  PCHAT_EXPECT(formatted.find(' ') != std::string::npos);

  return pchat::test::finish("pchat-crypto-test");
}
