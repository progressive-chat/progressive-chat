// SPDX-License-Identifier: AGPL-3.0-only
// pchat.net.ws -- Pure C++26 RFC 6455 WebSocket handshake & framing engine
// (powers AgyRemote offline egress tunnel, code-server, and XMPP over WS).
export module pchat.net.ws;

import std;
import pchat.crypto.primitives;

export namespace pchat::net::ws {

enum class opcode : std::uint8_t {
  continuation = 0x0u,
  text = 0x1u,
  binary = 0x2u,
  close = 0x8u,
  ping = 0x9u,
  pong = 0xAu,
};

struct frame {
  bool fin = true;
  opcode op = opcode::text;
  std::vector<std::uint8_t> payload;
};

// RFC 6455 §1.3 SHA-1 is required for Sec-WebSocket-Accept.
// Minimal pure C++26 FIPS 180-4 SHA-1 used exclusively for RFC 6455 handshake verification.
namespace detail {

inline std::array<std::uint8_t, 20> sha1(std::string_view input) noexcept {
  std::array<std::uint32_t, 5> h = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u,
                                    0xC3D2E1F0u};
  std::vector<std::uint8_t> msg(input.size());
  for (std::size_t i = 0; i < input.size(); ++i)
    msg[i] = static_cast<std::uint8_t>(input[i]);
  const std::uint64_t bit_len = static_cast<std::uint64_t>(msg.size()) * 8u;
  msg.push_back(0x80u);
  while ((msg.size() % 64u) != 56u)
    msg.push_back(0x00u);
  for (int i = 7; i >= 0; --i)
    msg.push_back(static_cast<std::uint8_t>((bit_len >> (i * 8)) & 0xFFu));

  auto rotl = [](std::uint32_t x, unsigned n) noexcept { return (x << n) | (x >> (32u - n)); };
  for (std::size_t off = 0; off < msg.size(); off += 64u) {
    std::array<std::uint32_t, 80> w{};
    for (std::size_t i = 0; i < 16; ++i) {
      w[i] = (static_cast<std::uint32_t>(msg[off + i * 4 + 0]) << 24) |
             (static_cast<std::uint32_t>(msg[off + i * 4 + 1]) << 16) |
             (static_cast<std::uint32_t>(msg[off + i * 4 + 2]) << 8) |
             static_cast<std::uint32_t>(msg[off + i * 4 + 3]);
    }
    for (std::size_t i = 16; i < 80; ++i)
      w[i] = rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

    auto [a, b, c, d, e] = h;
    for (std::size_t i = 0; i < 80; ++i) {
      std::uint32_t f = 0;
      std::uint32_t k = 0;
      if (i < 20) {
        f = (b & c) | ((~b) & d);
        k = 0x5A827999u;
      } else if (i < 40) {
        f = b ^ c ^ d;
        k = 0x6ED9EBA1u;
      } else if (i < 60) {
        f = (b & c) | (b & d) | (c & d);
        k = 0x8F1BBCDCu;
      } else {
        f = b ^ c ^ d;
        k = 0xCA62C1D6u;
      }
      const std::uint32_t temp = rotl(a, 5) + f + e + k + w[i];
      e = d;
      d = c;
      c = rotl(b, 30);
      b = a;
      a = temp;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
  }
  std::array<std::uint8_t, 20> out{};
  for (std::size_t i = 0; i < 5; ++i) {
    out[i * 4 + 0] = static_cast<std::uint8_t>((h[i] >> 24) & 0xFFu);
    out[i * 4 + 1] = static_cast<std::uint8_t>((h[i] >> 16) & 0xFFu);
    out[i * 4 + 2] = static_cast<std::uint8_t>((h[i] >> 8) & 0xFFu);
    out[i * 4 + 3] = static_cast<std::uint8_t>(h[i] & 0xFFu);
  }
  return out;
}

}  // namespace detail

[[nodiscard]] inline std::string compute_accept_key(std::string_view sec_websocket_key) {
  static constexpr std::string_view kGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
  std::string combined;
  combined.reserve(sec_websocket_key.size() + kGuid.size());
  combined += sec_websocket_key;
  combined += kGuid;
  const auto digest = detail::sha1(combined);
  return crypto::base64_encode(digest, true);
}

[[nodiscard]] inline std::vector<std::uint8_t> encode_frame(
    const frame &f, bool mask = true, std::array<std::uint8_t, 4> mask_key = {0x37, 0xFA, 0x21, 0x3D}) {
  std::vector<std::uint8_t> out;
  out.reserve(14 + f.payload.size());
  out.push_back(static_cast<std::uint8_t>((f.fin ? 0x80u : 0x00u) | static_cast<std::uint8_t>(f.op)));
  const std::uint8_t mask_bit = mask ? 0x80u : 0x00u;
  const std::size_t len = f.payload.size();
  if (len <= 125) {
    out.push_back(static_cast<std::uint8_t>(mask_bit | len));
  } else if (len <= 65535) {
    out.push_back(static_cast<std::uint8_t>(mask_bit | 126u));
    out.push_back(static_cast<std::uint8_t>((len >> 8) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>(len & 0xFFu));
  } else {
    out.push_back(static_cast<std::uint8_t>(mask_bit | 127u));
    for (int i = 7; i >= 0; --i)
      out.push_back(static_cast<std::uint8_t>((static_cast<std::uint64_t>(len) >> (i * 8)) & 0xFFu));
  }
  if (mask) {
    out.insert(out.end(), mask_key.begin(), mask_key.end());
    for (std::size_t i = 0; i < len; ++i)
      out.push_back(static_cast<std::uint8_t>(f.payload[i] ^ mask_key[i & 3u]));
  } else {
    out.insert(out.end(), f.payload.begin(), f.payload.end());
  }
  return out;
}

[[nodiscard]] inline std::optional<std::pair<frame, std::size_t>> decode_frame(
    std::span<const std::uint8_t> data) {
  if (data.size() < 2)
    return std::nullopt;
  frame f;
  f.fin = (data[0] & 0x80u) != 0;
  f.op = static_cast<opcode>(data[0] & 0x0Fu);
  const bool masked = (data[1] & 0x80u) != 0;
  std::uint64_t len = data[1] & 0x7Fu;
  std::size_t pos = 2;
  if (len == 126u) {
    if (data.size() < pos + 2)
      return std::nullopt;
    len = (static_cast<std::uint64_t>(data[pos]) << 8) | data[pos + 1];
    pos += 2;
  } else if (len == 127u) {
    if (data.size() < pos + 8)
      return std::nullopt;
    len = 0;
    for (int i = 0; i < 8; ++i)
      len = (len << 8) | data[pos++];
  }
  std::array<std::uint8_t, 4> mask_key{};
  if (masked) {
    if (data.size() < pos + 4)
      return std::nullopt;
    for (int i = 0; i < 4; ++i)
      mask_key[i] = data[pos++];
  }
  if (data.size() < pos + len)
    return std::nullopt;
  f.payload.resize(static_cast<std::size_t>(len));
  for (std::size_t i = 0; i < len; ++i)
    f.payload[i] = masked ? static_cast<std::uint8_t>(data[pos + i] ^ mask_key[i & 3u]) : data[pos + i];
  return std::pair{std::move(f), pos + static_cast<std::size_t>(len)};
}

}  // namespace pchat::net::ws
