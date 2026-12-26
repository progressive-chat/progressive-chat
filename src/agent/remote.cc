// SPDX-License-Identifier: AGPL-3.0-only
// pchat.agent.remote -- Pure C++26 remote agent execution backends (0% Rust):
//   * SSH v2 transport framing (RFC 4253), curve25519-sha256 KEX exchange hash
//     (RFC 8731), RFC 4254 channel/pty-req/exec/subsystem builders
//   * SFTP v3 binary packet codec (INIT, OPENDIR, OPEN, READ, WRITE, STATUS, DATA)
//   * Live SSH banner & KEXINIT negotiation probe over net::stream_socket
//   * Remote code-server / VS Code workspace HTTP + WebSocket bridge
//   * AgyRemote remote tool execution & egress audit request builders
export module pchat.agent.remote;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.crypto.primitives;
import pchat.crypto.curve25519;
import pchat.net.url;
import pchat.net.http;
import pchat.net.proxy;
import pchat.net.transport;
import pchat.net.ws;
import pchat.agent.client;

export namespace pchat::agent::remote {

namespace json = pchat::core::json;

// ---------------------------------------------------------------------------
// 1. SSH v2 Binary Wire Codec (RFC 4251 / RFC 4253 / RFC 4254 / RFC 8731)
// ---------------------------------------------------------------------------

inline constexpr std::uint8_t kSshMsgDisconnect = 1;
inline constexpr std::uint8_t kSshMsgServiceRequest = 5;
inline constexpr std::uint8_t kSshMsgServiceAccept = 6;
inline constexpr std::uint8_t kSshMsgKexInit = 20;
inline constexpr std::uint8_t kSshMsgNewKeys = 21;
inline constexpr std::uint8_t kSshMsgKexEcdhInit = 30;
inline constexpr std::uint8_t kSshMsgKexEcdhReply = 31;
inline constexpr std::uint8_t kSshMsgUserauthRequest = 50;
inline constexpr std::uint8_t kSshMsgUserauthFailure = 51;
inline constexpr std::uint8_t kSshMsgUserauthSuccess = 52;
inline constexpr std::uint8_t kSshMsgChannelOpen = 90;
inline constexpr std::uint8_t kSshMsgChannelOpenConfirm = 91;
inline constexpr std::uint8_t kSshMsgChannelOpenFailure = 92;
inline constexpr std::uint8_t kSshMsgChannelData = 94;
inline constexpr std::uint8_t kSshMsgChannelEof = 96;
inline constexpr std::uint8_t kSshMsgChannelClose = 97;
inline constexpr std::uint8_t kSshMsgChannelRequest = 98;
inline constexpr std::uint8_t kSshMsgChannelSuccess = 99;
inline constexpr std::uint8_t kSshMsgChannelFailure = 100;

struct ssh_config {
  std::string host = "127.0.0.1";
  std::uint16_t port = 22;
  std::string username = "root";
  std::string client_banner = "SSH-2.0-ProgressiveChat_0.1";
};

struct ssh_kex_algorithms {
  std::string kex_algorithms;
  std::string server_host_key_algorithms;
  std::string encryption_c2s;
  std::string encryption_s2c;
  std::string mac_c2s;
  std::string mac_s2c;
  bool supports_curve25519 = false;
  bool supports_ed25519 = false;
};

struct ssh_probe_result {
  bool ok = false;
  std::string server_banner;
  ssh_kex_algorithms server_kex{};
  std::string error;
};

class ssh_writer {
 public:
  void put_byte(std::uint8_t b) { buf_.push_back(b); }
  void put_bool(bool v) { buf_.push_back(v ? 1u : 0u); }

  void put_u32(std::uint32_t v) {
    buf_.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFFu));
    buf_.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
    buf_.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
    buf_.push_back(static_cast<std::uint8_t>(v & 0xFFu));
  }

  void put_u64(std::uint64_t v) {
    put_u32(static_cast<std::uint32_t>(v >> 32));
    put_u32(static_cast<std::uint32_t>(v & 0xFFFFFFFFu));
  }

  void put_bytes(std::span<const std::uint8_t> data) {
    put_u32(static_cast<std::uint32_t>(data.size()));
    buf_.insert(buf_.end(), data.begin(), data.end());
  }

  void put_string(std::string_view s) {
    put_u32(static_cast<std::uint32_t>(s.size()));
    for (char c : s)
      buf_.push_back(static_cast<std::uint8_t>(c));
  }

  void put_raw(std::span<const std::uint8_t> data) {
    buf_.insert(buf_.end(), data.begin(), data.end());
  }

  // RFC 4251 mpint encoding for positive big-endian integers (e.g. X25519 shared secret).
  void put_mpint(std::span<const std::uint8_t> be_bytes) {
    std::size_t off = 0;
    while (off < be_bytes.size() && be_bytes[off] == 0)
      ++off;
    if (off == be_bytes.size()) {
      put_u32(0);
      return;
    }
    const bool need_pad = (be_bytes[off] & 0x80u) != 0;
    put_u32(static_cast<std::uint32_t>(be_bytes.size() - off + (need_pad ? 1u : 0u)));
    if (need_pad)
      buf_.push_back(0x00u);
    buf_.insert(buf_.end(), be_bytes.begin() + static_cast<std::ptrdiff_t>(off), be_bytes.end());
  }

  [[nodiscard]] const std::vector<std::uint8_t> &bytes() const noexcept { return buf_; }
  [[nodiscard]] std::vector<std::uint8_t> take() noexcept { return std::move(buf_); }

 private:
  std::vector<std::uint8_t> buf_;
};

class ssh_reader {
 public:
  explicit ssh_reader(std::span<const std::uint8_t> data) : data_(data) {}

  [[nodiscard]] bool ok() const noexcept { return !failed_; }
  [[nodiscard]] std::size_t remaining() const noexcept { return data_.size() - pos_; }

  std::uint8_t get_byte() {
    if (pos_ + 1 > data_.size()) {
      failed_ = true;
      return 0;
    }
    return data_[pos_++];
  }

  std::uint32_t get_u32() {
    if (pos_ + 4 > data_.size()) {
      failed_ = true;
      return 0;
    }
    const std::uint32_t v = (static_cast<std::uint32_t>(data_[pos_]) << 24) |
                            (static_cast<std::uint32_t>(data_[pos_ + 1]) << 16) |
                            (static_cast<std::uint32_t>(data_[pos_ + 2]) << 8) |
                            static_cast<std::uint32_t>(data_[pos_ + 3]);
    pos_ += 4;
    return v;
  }

  std::uint64_t get_u64() {
    const std::uint64_t hi = get_u32();
    const std::uint64_t lo = get_u32();
    return (hi << 32) | lo;
  }

  std::string get_string() {
    const std::uint32_t len = get_u32();
    if (failed_ || pos_ + len > data_.size()) {
      failed_ = true;
      return {};
    }
    std::string out(reinterpret_cast<const char *>(data_.data() + pos_), len);
    pos_ += len;
    return out;
  }

  std::vector<std::uint8_t> get_bytes() {
    const std::uint32_t len = get_u32();
    if (failed_ || pos_ + len > data_.size()) {
      failed_ = true;
      return {};
    }
    std::vector<std::uint8_t> out(data_.begin() + static_cast<std::ptrdiff_t>(pos_),
                                  data_.begin() + static_cast<std::ptrdiff_t>(pos_ + len));
    pos_ += len;
    return out;
  }

  void skip(std::size_t n) {
    if (pos_ + n > data_.size()) {
      failed_ = true;
      return;
    }
    pos_ += n;
  }

 private:
  std::span<const std::uint8_t> data_;
  std::size_t pos_ = 0;
  bool failed_ = false;
};

[[nodiscard]] inline std::optional<std::string> parse_ssh_banner(std::string_view raw) {
  std::size_t pos = 0;
  while (pos < raw.size()) {
    const std::size_t nl = raw.find('\n', pos);
    std::string_view line =
        nl == std::string_view::npos ? raw.substr(pos) : raw.substr(pos, nl - pos);
    if (!line.empty() && line.back() == '\r')
      line.remove_suffix(1);
    if (line.starts_with("SSH-2.0-") || line.starts_with("SSH-1.99-"))
      return std::string(line);
    if (nl == std::string_view::npos)
      break;
    pos = nl + 1;
  }
  return std::nullopt;
}

// RFC 4253 §6 Binary Packet Protocol encoder (block_size >= 8, padding >= 4).
[[nodiscard]] inline std::vector<std::uint8_t> encode_ssh_packet(
    std::span<const std::uint8_t> payload, std::size_t block_size = 8) {
  const std::size_t align = std::max<std::size_t>(block_size, 8);
  const std::size_t base_len = 4 + 1 + payload.size();
  std::size_t pad_len = align - (base_len % align);
  if (pad_len < 4)
    pad_len += align;
  const std::uint32_t packet_len = static_cast<std::uint32_t>(1 + payload.size() + pad_len);

  ssh_writer w;
  w.put_u32(packet_len);
  w.put_byte(static_cast<std::uint8_t>(pad_len));
  w.put_raw(payload);
  std::vector<std::uint8_t> pad(pad_len, 0u);
  crypto::random_bytes(pad);
  w.put_raw(pad);
  return w.take();
}

[[nodiscard]] inline std::optional<std::pair<std::vector<std::uint8_t>, std::size_t>>
decode_ssh_packet(std::span<const std::uint8_t> data) {
  if (data.size() < 6)
    return std::nullopt;
  ssh_reader r(data);
  const std::uint32_t packet_len = r.get_u32();
  if (packet_len < 2 || packet_len > 256 * 1024 || data.size() < 4u + packet_len)
    return std::nullopt;
  const std::uint8_t pad_len = r.get_byte();
  if (static_cast<std::size_t>(pad_len) + 1u > packet_len)
    return std::nullopt;
  const std::size_t payload_len = packet_len - 1u - pad_len;
  std::vector<std::uint8_t> payload(data.begin() + 5,
                                    data.begin() + static_cast<std::ptrdiff_t>(5 + payload_len));
  return std::pair{std::move(payload), static_cast<std::size_t>(4u + packet_len)};
}

[[nodiscard]] inline std::vector<std::uint8_t> build_kexinit_payload() {
  ssh_writer w;
  w.put_byte(kSshMsgKexInit);
  std::array<std::uint8_t, 16> cookie{};
  crypto::random_bytes(cookie);
  w.put_raw(cookie);
  w.put_string("curve25519-sha256,curve25519-sha256@libssh.org");
  w.put_string("ssh-ed25519");
  w.put_string("chacha20-poly1305@openssh.com,aes256-gcm@openssh.com");
  w.put_string("chacha20-poly1305@openssh.com,aes256-gcm@openssh.com");
  w.put_string("hmac-sha2-256");
  w.put_string("hmac-sha2-256");
  w.put_string("none");
  w.put_string("none");
  w.put_string("");
  w.put_string("");
  w.put_bool(false);
  w.put_u32(0);
  return w.take();
}

[[nodiscard]] inline std::optional<ssh_kex_algorithms> parse_kexinit_payload(
    std::span<const std::uint8_t> payload) {
  ssh_reader r(payload);
  if (r.get_byte() != kSshMsgKexInit)
    return std::nullopt;
  r.skip(16);  // cookie
  ssh_kex_algorithms out;
  out.kex_algorithms = r.get_string();
  out.server_host_key_algorithms = r.get_string();
  out.encryption_c2s = r.get_string();
  out.encryption_s2c = r.get_string();
  out.mac_c2s = r.get_string();
  out.mac_s2c = r.get_string();
  (void)r.get_string();  // compression c2s
  (void)r.get_string();  // compression s2c
  (void)r.get_string();  // languages c2s
  (void)r.get_string();  // languages s2c
  if (!r.ok())
    return std::nullopt;
  out.supports_curve25519 = out.kex_algorithms.find("curve25519-sha256") != std::string::npos;
  out.supports_ed25519 =
      out.server_host_key_algorithms.find("ssh-ed25519") != std::string::npos;
  return out;
}

[[nodiscard]] inline std::vector<std::uint8_t> build_kex_ecdh_init(
    const crypto::key32 &client_ephemeral_pub) {
  ssh_writer w;
  w.put_byte(kSshMsgKexEcdhInit);
  w.put_bytes(client_ephemeral_pub);
  return w.take();
}

// RFC 8731 curve25519-sha256 exchange hash H = SHA-256(V_C || V_S || I_C || I_S || K_S || Q_C || Q_S || K).
[[nodiscard]] inline crypto::key32 compute_curve25519_exchange_hash(
    std::string_view client_banner, std::string_view server_banner,
    std::span<const std::uint8_t> client_kexinit, std::span<const std::uint8_t> server_kexinit,
    std::span<const std::uint8_t> server_host_key_blob, const crypto::key32 &client_pub,
    const crypto::key32 &server_pub, const crypto::key32 &shared_secret) {
  ssh_writer w;
  w.put_string(client_banner);
  w.put_string(server_banner);
  w.put_bytes(client_kexinit);
  w.put_bytes(server_kexinit);
  w.put_bytes(server_host_key_blob);
  w.put_bytes(client_pub);
  w.put_bytes(server_pub);
  w.put_mpint(shared_secret);
  return crypto::sha256(w.bytes());
}

// RFC 4254 Channel Open ("session"), PTY request, Exec, and SFTP subsystem builders.
[[nodiscard]] inline std::vector<std::uint8_t> build_channel_open_session(
    std::uint32_t sender_channel, std::uint32_t initial_window = 2 * 1024 * 1024,
    std::uint32_t max_packet = 32768) {
  ssh_writer w;
  w.put_byte(kSshMsgChannelOpen);
  w.put_string("session");
  w.put_u32(sender_channel);
  w.put_u32(initial_window);
  w.put_u32(max_packet);
  return w.take();
}

[[nodiscard]] inline std::vector<std::uint8_t> build_pty_req(std::uint32_t recipient_channel,
                                                             std::string_view term = "xterm-256color",
                                                             std::uint32_t cols = 120,
                                                             std::uint32_t rows = 36) {
  ssh_writer w;
  w.put_byte(kSshMsgChannelRequest);
  w.put_u32(recipient_channel);
  w.put_string("pty-req");
  w.put_bool(true);
  w.put_string(term);
  w.put_u32(cols);
  w.put_u32(rows);
  w.put_u32(0);
  w.put_u32(0);
  w.put_string("");  // terminal modes
  return w.take();
}

[[nodiscard]] inline std::vector<std::uint8_t> build_exec_request(std::uint32_t recipient_channel,
                                                                  std::string_view command) {
  ssh_writer w;
  w.put_byte(kSshMsgChannelRequest);
  w.put_u32(recipient_channel);
  w.put_string("exec");
  w.put_bool(true);
  w.put_string(command);
  return w.take();
}

[[nodiscard]] inline std::vector<std::uint8_t> build_subsystem_request(
    std::uint32_t recipient_channel, std::string_view subsystem = "sftp") {
  ssh_writer w;
  w.put_byte(kSshMsgChannelRequest);
  w.put_u32(recipient_channel);
  w.put_string("subsystem");
  w.put_bool(true);
  w.put_string(subsystem);
  return w.take();
}

// ---------------------------------------------------------------------------
// 1b. RFC 8439 ChaCha20-Poly1305, RFC 4253 Key Derivation, OpenSSH AEAD
//     Transport (chacha20-poly1305@openssh.com) & RFC 8709/4252 Ed25519 Auth
// ---------------------------------------------------------------------------

using key64 = std::array<std::uint8_t, 64>;
using tag16 = std::array<std::uint8_t, 16>;

namespace detail {

[[nodiscard]] constexpr std::uint32_t load_le32(const std::uint8_t *p) noexcept {
  return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
         (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

constexpr void store_le32(std::uint8_t *p, std::uint32_t v) noexcept {
  p[0] = static_cast<std::uint8_t>(v & 0xFFu);
  p[1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
  p[2] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
  p[3] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
}

[[nodiscard]] constexpr std::uint32_t rotl32(std::uint32_t v, unsigned n) noexcept {
  return (v << n) | (v >> (32u - n));
}

constexpr void chacha_qr(std::uint32_t &a, std::uint32_t &b, std::uint32_t &c,
                         std::uint32_t &d) noexcept {
  a += b; d ^= a; d = rotl32(d, 16);
  c += d; b ^= c; b = rotl32(b, 12);
  a += b; d ^= a; d = rotl32(d, 8);
  c += d; b ^= c; b = rotl32(b, 7);
}

[[nodiscard]] inline std::array<std::uint8_t, 64> chacha20_block_words(
    std::span<const std::uint8_t, 32> key, std::uint32_t w12, std::uint32_t w13,
    std::uint32_t w14, std::uint32_t w15) noexcept {
  std::array<std::uint32_t, 16> st = {
      0x61707865u, 0x3320646eu, 0x79622d32u, 0x6b206574u,
      load_le32(key.data() + 0),  load_le32(key.data() + 4),
      load_le32(key.data() + 8),  load_le32(key.data() + 12),
      load_le32(key.data() + 16), load_le32(key.data() + 20),
      load_le32(key.data() + 24), load_le32(key.data() + 28),
      w12, w13, w14, w15,
  };
  auto w = st;
  for (int i = 0; i < 10; ++i) {
    chacha_qr(w[0], w[4], w[8], w[12]);
    chacha_qr(w[1], w[5], w[9], w[13]);
    chacha_qr(w[2], w[6], w[10], w[14]);
    chacha_qr(w[3], w[7], w[11], w[15]);
    chacha_qr(w[0], w[5], w[10], w[15]);
    chacha_qr(w[1], w[6], w[11], w[12]);
    chacha_qr(w[2], w[7], w[8], w[13]);
    chacha_qr(w[3], w[4], w[9], w[14]);
  }
  std::array<std::uint8_t, 64> out{};
  for (std::size_t i = 0; i < 16; ++i)
    store_le32(out.data() + i * 4, w[i] + st[i]);
  return out;
}

inline void chacha20_openssh_xor(std::span<const std::uint8_t, 32> key, std::uint64_t seq_num,
                                 std::uint64_t counter, std::span<std::uint8_t> data) noexcept {
  // OpenSSH PROTOCOL.chacha20poly1305: 64-bit counter (LE) + 64-bit big-endian seq IV.
  std::array<std::uint8_t, 8> iv{};
  for (std::size_t i = 0; i < 8; ++i)
    iv[7 - i] = static_cast<std::uint8_t>((seq_num >> (i * 8)) & 0xFFu);
  const std::uint32_t iv_lo = load_le32(iv.data());
  const std::uint32_t iv_hi = load_le32(iv.data() + 4);

  std::size_t off = 0;
  while (off < data.size()) {
    const auto ks = chacha20_block_words(
        key, static_cast<std::uint32_t>(counter & 0xFFFFFFFFu),
        static_cast<std::uint32_t>(counter >> 32), iv_lo, iv_hi);
    const std::size_t take = std::min<std::size_t>(64, data.size() - off);
    for (std::size_t i = 0; i < take; ++i)
      data[off + i] ^= ks[i];
    off += take;
    ++counter;
  }
}

}  // namespace detail

// RFC 8439 §2.4 IETF ChaCha20 stream cipher (32-byte key, 12-byte nonce, 32-bit counter).
inline void chacha20_ietf_xor(std::span<const std::uint8_t, 32> key,
                              std::span<const std::uint8_t, 12> nonce, std::uint32_t counter,
                              std::span<std::uint8_t> data) noexcept {
  const std::uint32_t n0 = detail::load_le32(nonce.data());
  const std::uint32_t n1 = detail::load_le32(nonce.data() + 4);
  const std::uint32_t n2 = detail::load_le32(nonce.data() + 8);
  std::size_t off = 0;
  while (off < data.size()) {
    const auto ks = detail::chacha20_block_words(key, counter, n0, n1, n2);
    const std::size_t take = std::min<std::size_t>(64, data.size() - off);
    for (std::size_t i = 0; i < take; ++i)
      data[off + i] ^= ks[i];
    off += take;
    ++counter;
  }
}

// RFC 8439 §2.5 Poly1305 one-time authenticator (constant-time 5x26-bit limb arithmetic).
[[nodiscard]] inline tag16 poly1305_mac(std::span<const std::uint8_t, 32> otk,
                                        std::span<const std::uint8_t> msg) noexcept {
  std::array<std::uint8_t, 16> r{};
  std::copy_n(otk.data(), 16, r.data());
  r[3] &= 15u;
  r[7] &= 15u;
  r[11] &= 15u;
  r[15] &= 15u;
  r[4] &= 252u;
  r[8] &= 252u;
  r[12] &= 252u;

  const std::uint32_t r0 = detail::load_le32(r.data() + 0) & 0x3FFFFFFu;
  const std::uint32_t r1 = (detail::load_le32(r.data() + 3) >> 2) & 0x3FFFF03u;
  const std::uint32_t r2 = (detail::load_le32(r.data() + 6) >> 4) & 0x3FFC0FFu;
  const std::uint32_t r3 = (detail::load_le32(r.data() + 9) >> 6) & 0x3F03FFFu;
  const std::uint32_t r4 = (detail::load_le32(r.data() + 12) >> 8) & 0x00FFFFFu;

  const std::uint32_t s1 = r1 * 5u;
  const std::uint32_t s2 = r2 * 5u;
  const std::uint32_t s3 = r3 * 5u;
  const std::uint32_t s4 = r4 * 5u;

  std::uint32_t h0 = 0, h1 = 0, h2 = 0, h3 = 0, h4 = 0;
  std::size_t off = 0;
  while (off < msg.size()) {
    const std::size_t n = std::min<std::size_t>(16, msg.size() - off);
    std::array<std::uint8_t, 17> blk{};
    std::copy_n(msg.data() + off, n, blk.data());
    blk[n] = 1u;
    off += n;

    h0 += detail::load_le32(blk.data() + 0) & 0x3FFFFFFu;
    h1 += (detail::load_le32(blk.data() + 3) >> 2) & 0x3FFFFFFu;
    h2 += (detail::load_le32(blk.data() + 6) >> 4) & 0x3FFFFFFu;
    h3 += (detail::load_le32(blk.data() + 9) >> 6) & 0x3FFFFFFu;
    h4 += (detail::load_le32(blk.data() + 12) >> 8) | (static_cast<std::uint32_t>(blk[16]) << 24);

    const std::uint64_t d0 = static_cast<std::uint64_t>(h0) * r0 +
                             static_cast<std::uint64_t>(h1) * s4 +
                             static_cast<std::uint64_t>(h2) * s3 +
                             static_cast<std::uint64_t>(h3) * s2 +
                             static_cast<std::uint64_t>(h4) * s1;
    std::uint64_t d1 = static_cast<std::uint64_t>(h0) * r1 +
                       static_cast<std::uint64_t>(h1) * r0 +
                       static_cast<std::uint64_t>(h2) * s4 +
                       static_cast<std::uint64_t>(h3) * s3 +
                       static_cast<std::uint64_t>(h4) * s2;
    std::uint64_t d2 = static_cast<std::uint64_t>(h0) * r2 +
                       static_cast<std::uint64_t>(h1) * r1 +
                       static_cast<std::uint64_t>(h2) * r0 +
                       static_cast<std::uint64_t>(h3) * s4 +
                       static_cast<std::uint64_t>(h4) * s3;
    std::uint64_t d3 = static_cast<std::uint64_t>(h0) * r3 +
                       static_cast<std::uint64_t>(h1) * r2 +
                       static_cast<std::uint64_t>(h2) * r1 +
                       static_cast<std::uint64_t>(h3) * r0 +
                       static_cast<std::uint64_t>(h4) * s4;
    std::uint64_t d4 = static_cast<std::uint64_t>(h0) * r4 +
                       static_cast<std::uint64_t>(h1) * r3 +
                       static_cast<std::uint64_t>(h2) * r2 +
                       static_cast<std::uint64_t>(h3) * r1 +
                       static_cast<std::uint64_t>(h4) * r0;

    std::uint64_t c = d0 >> 26;
    h0 = static_cast<std::uint32_t>(d0) & 0x3FFFFFFu;
    d1 += c;
    c = d1 >> 26;
    h1 = static_cast<std::uint32_t>(d1) & 0x3FFFFFFu;
    d2 += c;
    c = d2 >> 26;
    h2 = static_cast<std::uint32_t>(d2) & 0x3FFFFFFu;
    d3 += c;
    c = d3 >> 26;
    h3 = static_cast<std::uint32_t>(d3) & 0x3FFFFFFu;
    d4 += c;
    c = d4 >> 26;
    h4 = static_cast<std::uint32_t>(d4) & 0x3FFFFFFu;
    h0 += static_cast<std::uint32_t>(c * 5u);
    c = h0 >> 26;
    h0 &= 0x3FFFFFFu;
    h1 += static_cast<std::uint32_t>(c);
  }

  std::uint32_t c = h1 >> 26; h1 &= 0x3FFFFFFu; h2 += c;
  c = h2 >> 26; h2 &= 0x3FFFFFFu; h3 += c;
  c = h3 >> 26; h3 &= 0x3FFFFFFu; h4 += c;
  c = h4 >> 26; h4 &= 0x3FFFFFFu; h0 += c * 5u;
  c = h0 >> 26; h0 &= 0x3FFFFFFu; h1 += c;

  std::uint32_t g0 = h0 + 5u; c = g0 >> 26; g0 &= 0x3FFFFFFu;
  std::uint32_t g1 = h1 + c;  c = g1 >> 26; g1 &= 0x3FFFFFFu;
  std::uint32_t g2 = h2 + c;  c = g2 >> 26; g2 &= 0x3FFFFFFu;
  std::uint32_t g3 = h3 + c;  c = g3 >> 26; g3 &= 0x3FFFFFFu;
  std::uint32_t g4 = h4 + c - (1u << 26);

  const std::uint32_t mask = (g4 >> 31) - 1u;
  const std::uint32_t inv_mask = ~mask;
  h0 = (h0 & inv_mask) | (g0 & mask);
  h1 = (h1 & inv_mask) | (g1 & mask);
  h2 = (h2 & inv_mask) | (g2 & mask);
  h3 = (h3 & inv_mask) | (g3 & mask);
  h4 = (h4 & inv_mask) | (g4 & mask);

  h0 = h0 | (h1 << 26);
  h1 = (h1 >> 6) | (h2 << 20);
  h2 = (h2 >> 12) | (h3 << 14);
  h3 = (h3 >> 18) | (h4 << 8);

  std::uint64_t f = static_cast<std::uint64_t>(h0) + detail::load_le32(otk.data() + 16);
  h0 = static_cast<std::uint32_t>(f);
  f = static_cast<std::uint64_t>(h1) + detail::load_le32(otk.data() + 20) + (f >> 32);
  h1 = static_cast<std::uint32_t>(f);
  f = static_cast<std::uint64_t>(h2) + detail::load_le32(otk.data() + 24) + (f >> 32);
  h2 = static_cast<std::uint32_t>(f);
  f = static_cast<std::uint64_t>(h3) + detail::load_le32(otk.data() + 28) + (f >> 32);
  h3 = static_cast<std::uint32_t>(f);

  tag16 tag{};
  detail::store_le32(tag.data() + 0, h0);
  detail::store_le32(tag.data() + 4, h1);
  detail::store_le32(tag.data() + 8, h2);
  detail::store_le32(tag.data() + 12, h3);
  crypto::secure_zero(r);
  return tag;
}

// RFC 4253 §7.2 key derivation using SHA-256 (for curve25519-sha256).
struct ssh_session_keys {
  key64 c2s_enc_key{};  // Letter 'C': K_1[0..31] || K_2[32..63]
  key64 s2c_enc_key{};  // Letter 'D': K_1[0..31] || K_2[32..63]
};

[[nodiscard]] inline key64 derive_ssh_key64(const crypto::key32 &shared_secret,
                                            const crypto::key32 &exchange_hash, char letter,
                                            const crypto::key32 &session_id) {
  ssh_writer w1;
  w1.put_mpint(shared_secret);
  w1.put_raw(exchange_hash);
  w1.put_byte(static_cast<std::uint8_t>(letter));
  w1.put_raw(session_id);
  const crypto::key32 k1 = crypto::sha256(w1.bytes());

  ssh_writer w2;
  w2.put_mpint(shared_secret);
  w2.put_raw(exchange_hash);
  w2.put_raw(k1);
  const crypto::key32 k2 = crypto::sha256(w2.bytes());

  key64 out{};
  std::copy_n(k1.data(), 32, out.data());
  std::copy_n(k2.data(), 32, out.data() + 32);
  return out;
}

[[nodiscard]] inline ssh_session_keys derive_ssh_session_keys(
    const crypto::key32 &shared_secret, const crypto::key32 &exchange_hash,
    const crypto::key32 &session_id) {
  return {
      derive_ssh_key64(shared_secret, exchange_hash, 'C', session_id),
      derive_ssh_key64(shared_secret, exchange_hash, 'D', session_id),
  };
}

// Stateful SSH v2 transport supporting cleartext pre-NEWKEYS framing and full
// OpenSSH chacha20-poly1305@openssh.com AEAD authenticated encryption.
class ssh_transport_session {
 public:
  void activate_chacha20_poly1305(const key64 &c2s_key, const key64 &s2c_key, bool is_client) {
    tx_key_ = is_client ? c2s_key : s2c_key;
    rx_key_ = is_client ? s2c_key : c2s_key;
    encrypted_ = true;
  }

  [[nodiscard]] bool is_encrypted() const noexcept { return encrypted_; }
  [[nodiscard]] std::uint32_t tx_seq() const noexcept { return tx_seq_; }
  [[nodiscard]] std::uint32_t rx_seq() const noexcept { return rx_seq_; }

  [[nodiscard]] std::vector<std::uint8_t> seal_packet(std::span<const std::uint8_t> payload) {
    if (!encrypted_) {
      ++tx_seq_;
      return encode_ssh_packet(payload, 8);
    }
    const std::size_t base_body = 1u + payload.size();
    std::size_t pad_len = 8u - (base_body % 8u);
    if (pad_len < 4u)
      pad_len += 8u;
    const std::uint32_t packet_len = static_cast<std::uint32_t>(base_body + pad_len);

    std::vector<std::uint8_t> wire(4u + packet_len + 16u, 0u);
    wire[0] = static_cast<std::uint8_t>((packet_len >> 24) & 0xFFu);
    wire[1] = static_cast<std::uint8_t>((packet_len >> 16) & 0xFFu);
    wire[2] = static_cast<std::uint8_t>((packet_len >> 8) & 0xFFu);
    wire[3] = static_cast<std::uint8_t>(packet_len & 0xFFu);
    wire[4] = static_cast<std::uint8_t>(pad_len);
    std::copy(payload.begin(), payload.end(), wire.begin() + 5);
    crypto::random_bytes(std::span<std::uint8_t>(wire.data() + 5 + payload.size(), pad_len));

    const std::span<const std::uint8_t, 32> k1(tx_key_.data(), 32);
    const std::span<const std::uint8_t, 32> k2(tx_key_.data() + 32, 32);
    const std::uint64_t seq = tx_seq_++;

    // Encrypt 4-byte length with K_2 at counter 0.
    detail::chacha20_openssh_xor(k2, seq, 0, std::span<std::uint8_t>(wire.data(), 4));

    // Derive Poly1305 one-time key with K_1 at counter 0.
    crypto::key32 poly_key{};
    detail::chacha20_openssh_xor(k1, seq, 0, poly_key);

    // Encrypt packet body with K_1 at counter 1.
    detail::chacha20_openssh_xor(k1, seq, 1, std::span<std::uint8_t>(wire.data() + 4, packet_len));

    // Authenticate encrypted_len || encrypted_body with Poly1305.
    const tag16 mac = poly1305_mac(
        poly_key, std::span<const std::uint8_t>(wire.data(), 4u + packet_len));
    std::copy(mac.begin(), mac.end(), wire.begin() + static_cast<std::ptrdiff_t>(4u + packet_len));
    crypto::secure_zero(poly_key);
    return wire;
  }

  [[nodiscard]] std::optional<std::pair<std::vector<std::uint8_t>, std::size_t>> open_packet(
      std::span<const std::uint8_t> wire) {
    if (!encrypted_) {
      auto res = decode_ssh_packet(wire);
      if (res)
        ++rx_seq_;
      return res;
    }
    if (wire.size() < 20u)
      return std::nullopt;

    const std::span<const std::uint8_t, 32> k1(rx_key_.data(), 32);
    const std::span<const std::uint8_t, 32> k2(rx_key_.data() + 32, 32);
    const std::uint64_t seq = rx_seq_;

    std::array<std::uint8_t, 4> len_bytes{};
    std::copy_n(wire.data(), 4, len_bytes.data());
    detail::chacha20_openssh_xor(k2, seq, 0, len_bytes);
    const std::uint32_t packet_len = (static_cast<std::uint32_t>(len_bytes[0]) << 24) |
                                     (static_cast<std::uint32_t>(len_bytes[1]) << 16) |
                                     (static_cast<std::uint32_t>(len_bytes[2]) << 8) |
                                     static_cast<std::uint32_t>(len_bytes[3]);
    if (packet_len < 6u || packet_len > 256u * 1024u || wire.size() < 4u + packet_len + 16u)
      return std::nullopt;

    // Verify Poly1305 tag in constant time BEFORE decrypting payload.
    crypto::key32 poly_key{};
    detail::chacha20_openssh_xor(k1, seq, 0, poly_key);
    const tag16 expected_mac = poly1305_mac(
        poly_key, std::span<const std::uint8_t>(wire.data(), 4u + packet_len));
    crypto::secure_zero(poly_key);
    if (!crypto::constant_time_equal(expected_mac, wire.subspan(4u + packet_len, 16u)))
      return std::nullopt;

    std::vector<std::uint8_t> body(wire.begin() + 4,
                                   wire.begin() + static_cast<std::ptrdiff_t>(4u + packet_len));
    detail::chacha20_openssh_xor(k1, seq, 1, body);
    const std::uint8_t pad_len = body[0];
    if (pad_len < 4u || static_cast<std::size_t>(pad_len) + 1u > packet_len) {
      crypto::secure_zero(body);
      return std::nullopt;
    }
    const std::size_t payload_len = packet_len - 1u - pad_len;
    std::vector<std::uint8_t> payload(body.begin() + 1,
                                      body.begin() + static_cast<std::ptrdiff_t>(1 + payload_len));
    crypto::secure_zero(body);
    ++rx_seq_;
    return std::pair{std::move(payload), static_cast<std::size_t>(4u + packet_len + 16u)};
  }

  ~ssh_transport_session() {
    crypto::secure_zero(tx_key_);
    crypto::secure_zero(rx_key_);
  }

 private:
  key64 tx_key_{};
  key64 rx_key_{};
  std::uint32_t tx_seq_ = 0;
  std::uint32_t rx_seq_ = 0;
  bool encrypted_ = false;
};

// RFC 8709 ssh-ed25519 hostkey & RFC 4252 §7 publickey userauth helpers.
[[nodiscard]] inline std::vector<std::uint8_t> encode_ssh_ed25519_pubkey(
    const crypto::key32 &pub) {
  ssh_writer w;
  w.put_string("ssh-ed25519");
  w.put_bytes(pub);
  return w.take();
}

[[nodiscard]] inline std::optional<crypto::key32> parse_ssh_ed25519_pubkey(
    std::span<const std::uint8_t> blob) {
  ssh_reader r(blob);
  if (r.get_string() != "ssh-ed25519")
    return std::nullopt;
  const auto key_bytes = r.get_bytes();
  if (!r.ok() || key_bytes.size() != 32)
    return std::nullopt;
  crypto::key32 out{};
  std::copy_n(key_bytes.data(), 32, out.data());
  return out;
}

[[nodiscard]] inline std::vector<std::uint8_t> encode_ssh_ed25519_signature(
    const crypto::sig64 &sig) {
  ssh_writer w;
  w.put_string("ssh-ed25519");
  w.put_bytes(sig);
  return w.take();
}

[[nodiscard]] inline std::optional<crypto::sig64> parse_ssh_ed25519_signature(
    std::span<const std::uint8_t> blob) {
  ssh_reader r(blob);
  if (r.get_string() != "ssh-ed25519")
    return std::nullopt;
  const auto sig_bytes = r.get_bytes();
  if (!r.ok() || sig_bytes.size() != 64)
    return std::nullopt;
  crypto::sig64 out{};
  std::copy_n(sig_bytes.data(), 64, out.data());
  return out;
}

[[nodiscard]] inline std::vector<std::uint8_t> sign_ssh_ed25519_exchange_hash(
    const crypto::ed25519_keypair &host_kp, const crypto::key32 &exchange_hash) {
  const auto sig = crypto::ed25519_sign(host_kp.seed, exchange_hash);
  return encode_ssh_ed25519_signature(sig);
}

[[nodiscard]] inline bool verify_ssh_ed25519_host_signature(
    std::span<const std::uint8_t> host_key_blob, const crypto::key32 &exchange_hash,
    std::span<const std::uint8_t> sig_blob) {
  const auto pk = parse_ssh_ed25519_pubkey(host_key_blob);
  const auto sig = parse_ssh_ed25519_signature(sig_blob);
  if (!pk || !sig)
    return false;
  return crypto::ed25519_verify(*pk, exchange_hash, *sig);
}

[[nodiscard]] inline std::vector<std::uint8_t> build_service_request(
    std::string_view service = "ssh-userauth") {
  ssh_writer w;
  w.put_byte(kSshMsgServiceRequest);
  w.put_string(service);
  return w.take();
}

[[nodiscard]] inline std::vector<std::uint8_t> build_newkeys() {
  return {kSshMsgNewKeys};
}

[[nodiscard]] inline std::vector<std::uint8_t> build_userauth_publickey_ed25519(
    const crypto::key32 &session_id, std::string_view username,
    const crypto::ed25519_keypair &client_kp) {
  const auto pub_blob = encode_ssh_ed25519_pubkey(client_kp.public_key);

  ssh_writer to_sign;
  to_sign.put_bytes(session_id);
  to_sign.put_byte(kSshMsgUserauthRequest);
  to_sign.put_string(username);
  to_sign.put_string("ssh-connection");
  to_sign.put_string("publickey");
  to_sign.put_bool(true);
  to_sign.put_string("ssh-ed25519");
  to_sign.put_bytes(pub_blob);
  const auto sig_blob = encode_ssh_ed25519_signature(
      crypto::ed25519_sign(client_kp.seed, to_sign.bytes()));

  ssh_writer pkt;
  pkt.put_byte(kSshMsgUserauthRequest);
  pkt.put_string(username);
  pkt.put_string("ssh-connection");
  pkt.put_string("publickey");
  pkt.put_bool(true);
  pkt.put_string("ssh-ed25519");
  pkt.put_bytes(pub_blob);
  pkt.put_bytes(sig_blob);
  return pkt.take();
}

[[nodiscard]] inline std::optional<std::string> verify_userauth_publickey_ed25519(
    const crypto::key32 &session_id, std::span<const std::uint8_t> payload,
    const crypto::key32 &expected_client_pub) {
  ssh_reader r(payload);
  if (r.get_byte() != kSshMsgUserauthRequest)
    return std::nullopt;
  const std::string user = r.get_string();
  const std::string service = r.get_string();
  const std::string method = r.get_string();
  const std::uint8_t has_sig = r.get_byte();
  const std::string alg = r.get_string();
  const auto pub_blob = r.get_bytes();
  const auto sig_blob = r.get_bytes();
  if (!r.ok() || service != "ssh-connection" || method != "publickey" || has_sig != 1u ||
      alg != "ssh-ed25519") {
    return std::nullopt;
  }
  const auto pk = parse_ssh_ed25519_pubkey(pub_blob);
  const auto sig = parse_ssh_ed25519_signature(sig_blob);
  if (!pk || !sig || !crypto::constant_time_equal(*pk, expected_client_pub))
    return std::nullopt;

  ssh_writer to_verify;
  to_verify.put_bytes(session_id);
  to_verify.put_byte(kSshMsgUserauthRequest);
  to_verify.put_string(user);
  to_verify.put_string("ssh-connection");
  to_verify.put_string("publickey");
  to_verify.put_bool(true);
  to_verify.put_string("ssh-ed25519");
  to_verify.put_bytes(pub_blob);
  if (!crypto::ed25519_verify(*pk, to_verify.bytes(), *sig))
    return std::nullopt;
  return user;
}

// ---------------------------------------------------------------------------
// 1c. SSH TOFU / MITM Known-Hosts Store & Channel Wire Helpers
// ---------------------------------------------------------------------------

enum class host_key_verdict : std::uint8_t {
  newly_trusted = 0,
  matched = 1,
  mismatch_blocked = 2,
};

[[nodiscard]] inline std::string ssh_ed25519_fingerprint(const crypto::key32 &pub) {
  const auto blob = encode_ssh_ed25519_pubkey(pub);
  const auto hash = crypto::sha256(blob);
  return "SHA256:" + crypto::base64_encode(hash, false);
}

class ssh_known_hosts {
 public:
  [[nodiscard]] host_key_verdict observe_host_key(std::string_view host_port,
                                                  const crypto::key32 &ed25519_pub) {
    const std::string key(host_port);
    if (auto it = entries_.find(key); it != entries_.end()) {
      return crypto::constant_time_equal(it->second, ed25519_pub)
                 ? host_key_verdict::matched
                 : host_key_verdict::mismatch_blocked;
    }
    entries_.insert_or_assign(key, ed25519_pub);
    return host_key_verdict::newly_trusted;
  }

  [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }

 private:
  std::map<std::string, crypto::key32, std::less<>> entries_;
};

struct ssh_kex_ecdh_reply {
  std::vector<std::uint8_t> host_key_blob;
  crypto::key32 server_ephemeral_pub{};
  std::vector<std::uint8_t> signature_blob;
};

[[nodiscard]] inline std::vector<std::uint8_t> build_kex_ecdh_reply(
    std::span<const std::uint8_t> host_key_blob, const crypto::key32 &server_ephemeral_pub,
    std::span<const std::uint8_t> signature_blob) {
  ssh_writer w;
  w.put_byte(kSshMsgKexEcdhReply);
  w.put_bytes(host_key_blob);
  w.put_bytes(server_ephemeral_pub);
  w.put_bytes(signature_blob);
  return w.take();
}

[[nodiscard]] inline std::optional<ssh_kex_ecdh_reply> parse_kex_ecdh_reply(
    std::span<const std::uint8_t> payload) {
  ssh_reader r(payload);
  if (r.get_byte() != kSshMsgKexEcdhReply)
    return std::nullopt;
  ssh_kex_ecdh_reply out;
  out.host_key_blob = r.get_bytes();
  const auto spub = r.get_bytes();
  out.signature_blob = r.get_bytes();
  if (!r.ok() || spub.size() != 32u)
    return std::nullopt;
  std::copy_n(spub.data(), 32, out.server_ephemeral_pub.data());
  return out;
}

[[nodiscard]] inline std::vector<std::uint8_t> build_service_accept(
    std::string_view service = "ssh-userauth") {
  ssh_writer w;
  w.put_byte(kSshMsgServiceAccept);
  w.put_string(service);
  return w.take();
}

[[nodiscard]] inline std::vector<std::uint8_t> build_channel_open_confirmation(
    std::uint32_t recipient_channel, std::uint32_t sender_channel,
    std::uint32_t initial_window = 2 * 1024 * 1024, std::uint32_t max_packet = 32768) {
  ssh_writer w;
  w.put_byte(kSshMsgChannelOpenConfirm);
  w.put_u32(recipient_channel);
  w.put_u32(sender_channel);
  w.put_u32(initial_window);
  w.put_u32(max_packet);
  return w.take();
}

[[nodiscard]] inline std::vector<std::uint8_t> build_channel_data(
    std::uint32_t recipient_channel, std::span<const std::uint8_t> data) {
  ssh_writer w;
  w.put_byte(kSshMsgChannelData);
  w.put_u32(recipient_channel);
  w.put_bytes(data);
  return w.take();
}

[[nodiscard]] inline std::optional<std::pair<std::uint32_t, std::vector<std::uint8_t>>>
parse_channel_data(std::span<const std::uint8_t> payload) {
  ssh_reader r(payload);
  if (r.get_byte() != kSshMsgChannelData)
    return std::nullopt;
  const std::uint32_t ch = r.get_u32();
  auto bytes = r.get_bytes();
  if (!r.ok())
    return std::nullopt;
  return std::pair{ch, std::move(bytes)};
}

[[nodiscard]] inline std::vector<std::uint8_t> build_channel_success(
    std::uint32_t recipient_channel) {
  ssh_writer w;
  w.put_byte(kSshMsgChannelSuccess);
  w.put_u32(recipient_channel);
  return w.take();
}

[[nodiscard]] inline std::vector<std::uint8_t> build_channel_eof(std::uint32_t recipient_channel) {
  ssh_writer w;
  w.put_byte(kSshMsgChannelEof);
  w.put_u32(recipient_channel);
  return w.take();
}

[[nodiscard]] inline std::vector<std::uint8_t> build_channel_close(
    std::uint32_t recipient_channel) {
  ssh_writer w;
  w.put_byte(kSshMsgChannelClose);
  w.put_u32(recipient_channel);
  return w.take();
}

// ---------------------------------------------------------------------------
// 2. SFTP v3 Binary Packet Codec (draft-ietf-secsh-filexfer-02)
// ---------------------------------------------------------------------------

enum class sftp_type : std::uint8_t {
  init = 1,
  version = 2,
  open = 3,
  close = 4,
  read = 5,
  write = 6,
  opendir = 11,
  readdir = 12,
  status = 101,
  handle = 102,
  data = 103,
  name = 104,
};

struct sftp_packet {
  sftp_type type = sftp_type::status;
  std::uint32_t id_or_version = 0;
  std::vector<std::uint8_t> body;
};

[[nodiscard]] inline std::vector<std::uint8_t> wrap_sftp_frame(
    sftp_type t, std::span<const std::uint8_t> body) {
  ssh_writer w;
  w.put_u32(static_cast<std::uint32_t>(1u + body.size()));
  w.put_byte(static_cast<std::uint8_t>(t));
  w.put_raw(body);
  return w.take();
}

[[nodiscard]] inline std::vector<std::uint8_t> encode_sftp_init(std::uint32_t version = 3) {
  ssh_writer b;
  b.put_u32(version);
  return wrap_sftp_frame(sftp_type::init, b.bytes());
}

[[nodiscard]] inline std::vector<std::uint8_t> encode_sftp_opendir(std::uint32_t req_id,
                                                                   std::string_view path) {
  ssh_writer b;
  b.put_u32(req_id);
  b.put_string(path);
  return wrap_sftp_frame(sftp_type::opendir, b.bytes());
}

[[nodiscard]] inline std::vector<std::uint8_t> encode_sftp_open_read(std::uint32_t req_id,
                                                                     std::string_view path) {
  ssh_writer b;
  b.put_u32(req_id);
  b.put_string(path);
  b.put_u32(0x00000001u);  // SSH_FXF_READ
  b.put_u32(0u);           // empty ATTRS flags
  return wrap_sftp_frame(sftp_type::open, b.bytes());
}

[[nodiscard]] inline std::vector<std::uint8_t> encode_sftp_read(std::uint32_t req_id,
                                                                std::string_view handle,
                                                                std::uint64_t offset,
                                                                std::uint32_t len) {
  ssh_writer b;
  b.put_u32(req_id);
  b.put_string(handle);
  b.put_u64(offset);
  b.put_u32(len);
  return wrap_sftp_frame(sftp_type::read, b.bytes());
}

[[nodiscard]] inline std::vector<std::uint8_t> encode_sftp_write(
    std::uint32_t req_id, std::string_view handle, std::uint64_t offset,
    std::span<const std::uint8_t> data) {
  ssh_writer b;
  b.put_u32(req_id);
  b.put_string(handle);
  b.put_u64(offset);
  b.put_bytes(data);
  return wrap_sftp_frame(sftp_type::write, b.bytes());
}

[[nodiscard]] inline std::vector<std::uint8_t> encode_sftp_version(std::uint32_t version = 3) {
  ssh_writer b;
  b.put_u32(version);
  return wrap_sftp_frame(sftp_type::version, b.bytes());
}

[[nodiscard]] inline std::vector<std::uint8_t> encode_sftp_handle(std::uint32_t req_id,
                                                                  std::string_view handle) {
  ssh_writer b;
  b.put_u32(req_id);
  b.put_string(handle);
  return wrap_sftp_frame(sftp_type::handle, b.bytes());
}

[[nodiscard]] inline std::vector<std::uint8_t> encode_sftp_data(
    std::uint32_t req_id, std::span<const std::uint8_t> payload) {
  ssh_writer b;
  b.put_u32(req_id);
  b.put_bytes(payload);
  return wrap_sftp_frame(sftp_type::data, b.bytes());
}

[[nodiscard]] inline std::optional<std::pair<sftp_packet, std::size_t>> decode_sftp_packet(
    std::span<const std::uint8_t> data) {
  if (data.size() < 9)
    return std::nullopt;
  ssh_reader r(data);
  const std::uint32_t len = r.get_u32();
  if (len < 5 || len > 1024 * 1024 || data.size() < 4u + len)
    return std::nullopt;
  sftp_packet pkt;
  pkt.type = static_cast<sftp_type>(r.get_byte());
  pkt.id_or_version = r.get_u32();
  const std::size_t body_len = len - 5u;
  pkt.body.assign(data.begin() + 9, data.begin() + static_cast<std::ptrdiff_t>(9 + body_len));
  return std::pair{std::move(pkt), static_cast<std::size_t>(4u + len)};
}

// Live SSH v2 banner & KEXINIT probe over persistent net::stream_socket (proxy-aware).
[[nodiscard]] inline ssh_probe_result probe_ssh_server(const ssh_config &cfg,
                                                       const net::proxy_config &proxy = {}) {
  ssh_probe_result res;
  net::stream_socket sock;
  if (!sock.connect(cfg.host, cfg.port, false, proxy, 6'000, "ssh-" + cfg.host)) {
    res.error = sock.last_error();
    return res;
  }
  if (!sock.write_text(cfg.client_banner + "\r\n")) {
    res.error = sock.last_error();
    return res;
  }
  const auto our_kex = encode_ssh_packet(build_kexinit_payload());
  (void)sock.write_all(our_kex);

  std::vector<std::uint8_t> rx;
  std::array<std::uint8_t, 2048> chunk{};
  for (int iter = 0; iter < 6 && rx.size() < 8192; ++iter) {
    const std::ptrdiff_t n = sock.read_some(chunk);
    if (n <= 0)
      break;
    rx.insert(rx.end(), chunk.begin(), chunk.begin() + n);
    const std::string_view sv(reinterpret_cast<const char *>(rx.data()), rx.size());
    const std::size_t nl = sv.find('\n');
    if (nl != std::string_view::npos) {
      if (auto banner = parse_ssh_banner(sv.substr(0, nl + 1))) {
        res.server_banner = *banner;
        const std::span<const std::uint8_t> rest(rx.data() + nl + 1, rx.size() - (nl + 1));
        if (auto pkt = decode_ssh_packet(rest)) {
          if (auto kex = parse_kexinit_payload(pkt->first)) {
            res.server_kex = *kex;
            res.ok = true;
            break;
          }
        }
      }
    }
  }
  sock.close();
  if (!res.server_banner.empty())
    res.ok = true;
  else if (res.error.empty())
    res.error = "peer did not advertise an SSH-2.0 banner";
  return res;
}

// ---------------------------------------------------------------------------
// 2b. Full Live Encrypted SSH v2 Client Session (Exec & SFTP v3 over AEAD)
// ---------------------------------------------------------------------------

struct ssh_exec_result {
  bool ok = false;
  std::string stdout_text;
  std::string host_fingerprint;
  std::string error;
};

struct sftp_read_result {
  bool ok = false;
  std::vector<std::uint8_t> bytes;
  std::string error;
};

class ssh_client_session {
 public:
  bool connect_and_authenticate(const ssh_config &cfg, const crypto::ed25519_keypair &client_kp,
                                ssh_known_hosts *known_hosts = nullptr,
                                const net::proxy_config &proxy = {}) {
    close();
    if (!sock_.connect(cfg.host, cfg.port, false, proxy, 8'000, "ssh-live-" + cfg.host)) {
      last_error_ = sock_.last_error();
      return false;
    }
    if (!sock_.write_text(cfg.client_banner + "\r\n")) {
      last_error_ = sock_.last_error();
      return false;
    }
    const auto srv_banner = read_banner_line();
    if (!srv_banner) {
      last_error_ = "failed to read server SSH-2.0 banner";
      return false;
    }
    server_banner_ = *srv_banner;

    // 1. Exchange KEXINIT.
    const auto cli_kex = build_kexinit_payload();
    if (!send_packet(cli_kex)) {
      last_error_ = "failed to send KEXINIT";
      return false;
    }
    const auto srv_kex = read_packet();
    if (!srv_kex || !parse_kexinit_payload(*srv_kex)) {
      last_error_ = "invalid server KEXINIT";
      return false;
    }

    // 2. curve25519-sha256 ECDH exchange + RFC 8709 hostkey signature + TOFU check.
    const auto eph = crypto::generate_x25519_keypair();
    if (!send_packet(build_kex_ecdh_init(eph.public_key))) {
      last_error_ = "failed to send KEX_ECDH_INIT";
      return false;
    }
    const auto reply_pkt = read_packet();
    const auto reply = reply_pkt ? parse_kex_ecdh_reply(*reply_pkt) : std::nullopt;
    if (!reply) {
      last_error_ = "invalid KEX_ECDH_REPLY";
      return false;
    }
    const auto shared = crypto::x25519_ecdh(eph.secret, reply->server_ephemeral_pub);
    if (!shared) {
      last_error_ = "X25519 low-order point rejected";
      return false;
    }
    const auto H = compute_curve25519_exchange_hash(
        cfg.client_banner, server_banner_, cli_kex, *srv_kex, reply->host_key_blob,
        eph.public_key, reply->server_ephemeral_pub, *shared);

    if (!verify_ssh_ed25519_host_signature(reply->host_key_blob, H, reply->signature_blob)) {
      last_error_ = "ssh-ed25519 hostkey signature verification failed";
      return false;
    }
    const auto host_pk = parse_ssh_ed25519_pubkey(reply->host_key_blob);
    if (!host_pk) {
      last_error_ = "invalid ssh-ed25519 host public key";
      return false;
    }
    host_fingerprint_ = ssh_ed25519_fingerprint(*host_pk);
    if (known_hosts) {
      const std::string hp = cfg.host + ":" + std::to_string(cfg.port);
      if (known_hosts->observe_host_key(hp, *host_pk) == host_key_verdict::mismatch_blocked) {
        last_error_ = "MITM WARNING: host key mismatch for " + hp;
        return false;
      }
    }

    // 3. Exchange NEWKEYS and activate chacha20-poly1305@openssh.com AEAD.
    if (!send_packet(build_newkeys())) {
      last_error_ = "failed to send NEWKEYS";
      return false;
    }
    const auto srv_nk = read_packet();
    if (!srv_nk || srv_nk->empty() || (*srv_nk)[0] != kSshMsgNewKeys) {
      last_error_ = "expected server NEWKEYS";
      return false;
    }
    const auto keys = derive_ssh_session_keys(*shared, H, H);
    transport_.activate_chacha20_poly1305(keys.c2s_enc_key, keys.s2c_enc_key, true);
    session_id_ = H;

    // 4. Encrypted ssh-userauth service request + RFC 4252 Ed25519 publickey auth.
    if (!send_packet(build_service_request("ssh-userauth"))) {
      last_error_ = "failed to send encrypted service request";
      return false;
    }
    const auto svc_acc = read_packet();
    if (!svc_acc || svc_acc->empty() || (*svc_acc)[0] != kSshMsgServiceAccept) {
      last_error_ = "server did not accept ssh-userauth";
      return false;
    }
    if (!send_packet(build_userauth_publickey_ed25519(session_id_, cfg.username, client_kp))) {
      last_error_ = "failed to send Ed25519 publickey userauth";
      return false;
    }
    const auto auth_resp = read_packet();
    if (!auth_resp || auth_resp->empty() || (*auth_resp)[0] != kSshMsgUserauthSuccess) {
      last_error_ = "SSH Ed25519 publickey authentication rejected";
      return false;
    }
    authenticated_ = true;
    return true;
  }

  [[nodiscard]] ssh_exec_result exec_command(std::string_view command) {
    ssh_exec_result res;
    res.host_fingerprint = host_fingerprint_;
    if (!authenticated_) {
      res.error = "SSH session not authenticated";
      return res;
    }
    const std::uint32_t local_ch = next_channel_++;
    auto peer_ch = open_session_channel(local_ch);
    if (!peer_ch) {
      res.error = last_error_;
      return res;
    }
    if (!send_packet(build_exec_request(*peer_ch, command))) {
      res.error = "failed to send exec request";
      return res;
    }
    for (int i = 0; i < 64; ++i) {
      const auto pkt = read_packet();
      if (!pkt || pkt->empty())
        break;
      const std::uint8_t msg = (*pkt)[0];
      if (msg == kSshMsgChannelSuccess) {
        continue;
      } else if (msg == kSshMsgChannelFailure) {
        res.error = "remote exec request rejected";
        return res;
      } else if (msg == kSshMsgChannelData) {
        if (auto cd = parse_channel_data(*pkt)) {
          res.stdout_text.append(reinterpret_cast<const char *>(cd->second.data()),
                                 cd->second.size());
        }
      } else if (msg == kSshMsgChannelEof || msg == kSshMsgChannelClose) {
        break;
      }
    }
    (void)send_packet(build_channel_close(*peer_ch));
    res.ok = true;
    return res;
  }

  [[nodiscard]] sftp_read_result sftp_read_file(std::string_view remote_path) {
    sftp_read_result res;
    if (!authenticated_) {
      res.error = "SSH session not authenticated";
      return res;
    }
    const std::uint32_t local_ch = next_channel_++;
    auto peer_ch = open_session_channel(local_ch);
    if (!peer_ch) {
      res.error = last_error_;
      return res;
    }
    if (!send_packet(build_subsystem_request(*peer_ch, "sftp"))) {
      res.error = "failed to request sftp subsystem";
      return res;
    }
    const auto sub_ack = read_packet();
    if (!sub_ack || sub_ack->empty() || (*sub_ack)[0] != kSshMsgChannelSuccess) {
      res.error = "sftp subsystem rejected";
      return res;
    }

    auto sftp_exchange = [&](std::span<const std::uint8_t> req) -> std::optional<sftp_packet> {
      if (!send_packet(build_channel_data(*peer_ch, req)))
        return std::nullopt;
      std::vector<std::uint8_t> buf;
      for (int i = 0; i < 16; ++i) {
        const auto pkt = read_packet();
        if (!pkt || pkt->empty())
          return std::nullopt;
        if ((*pkt)[0] == kSshMsgChannelData) {
          if (auto cd = parse_channel_data(*pkt)) {
            buf.insert(buf.end(), cd->second.begin(), cd->second.end());
            if (auto sp = decode_sftp_packet(buf))
              return sp->first;
          }
        } else if ((*pkt)[0] == kSshMsgChannelEof || (*pkt)[0] == kSshMsgChannelClose) {
          break;
        }
      }
      return std::nullopt;
    };

    const auto ver = sftp_exchange(encode_sftp_init(3));
    if (!ver || ver->type != sftp_type::version) {
      res.error = "SFTP INIT failed";
      return res;
    }
    const auto hdl = sftp_exchange(encode_sftp_open_read(1, remote_path));
    if (!hdl || hdl->type != sftp_type::handle) {
      res.error = "SFTP OPEN failed";
      return res;
    }
    ssh_reader hr(hdl->body);
    const std::string handle_str = hr.get_string();
    if (!hr.ok() || handle_str.empty()) {
      res.error = "invalid SFTP handle";
      return res;
    }
    const auto dat = sftp_exchange(encode_sftp_read(2, handle_str, 0, 65536));
    if (!dat || dat->type != sftp_type::data) {
      res.error = "SFTP READ failed";
      return res;
    }
    ssh_reader dr(dat->body);
    res.bytes = dr.get_bytes();
    if (!dr.ok()) {
      res.error = "malformed SFTP DATA frame";
      return res;
    }
    (void)send_packet(build_channel_close(*peer_ch));
    res.ok = true;
    return res;
  }

  void close() {
    authenticated_ = false;
    rx_buf_.clear();
    sock_.close();
  }

  [[nodiscard]] const std::string &last_error() const noexcept { return last_error_; }
  [[nodiscard]] const std::string &host_fingerprint() const noexcept { return host_fingerprint_; }

 private:
  net::stream_socket sock_{};
  ssh_transport_session transport_{};
  crypto::key32 session_id_{};
  std::string server_banner_;
  std::string host_fingerprint_;
  std::string last_error_;
  std::vector<std::uint8_t> rx_buf_;
  std::uint32_t next_channel_ = 0;
  bool authenticated_ = false;

  bool send_packet(std::span<const std::uint8_t> payload) {
    const auto wire = transport_.seal_packet(payload);
    return sock_.write_all(wire);
  }

  std::optional<std::string> read_banner_line() {
    std::array<std::uint8_t, 1024> chunk{};
    for (int i = 0; i < 16 && rx_buf_.size() < 4096; ++i) {
      const std::string_view sv(reinterpret_cast<const char *>(rx_buf_.data()), rx_buf_.size());
      const std::size_t nl = sv.find('\n');
      if (nl != std::string_view::npos) {
        auto b = parse_ssh_banner(sv.substr(0, nl + 1));
        rx_buf_.erase(rx_buf_.begin(), rx_buf_.begin() + static_cast<std::ptrdiff_t>(nl + 1));
        if (b)
          return b;
        continue;
      }
      const std::ptrdiff_t n = sock_.read_some(chunk);
      if (n <= 0)
        return std::nullopt;
      rx_buf_.insert(rx_buf_.end(), chunk.begin(), chunk.begin() + n);
    }
    return std::nullopt;
  }

  std::optional<std::vector<std::uint8_t>> read_packet() {
    std::array<std::uint8_t, 4096> chunk{};
    for (int i = 0; i < 64; ++i) {
      if (auto pkt = transport_.open_packet(rx_buf_)) {
        rx_buf_.erase(rx_buf_.begin(),
                      rx_buf_.begin() + static_cast<std::ptrdiff_t>(pkt->second));
        return std::move(pkt->first);
      }
      const std::ptrdiff_t n = sock_.read_some(chunk);
      if (n <= 0)
        return std::nullopt;
      rx_buf_.insert(rx_buf_.end(), chunk.begin(), chunk.begin() + n);
    }
    return std::nullopt;
  }

  std::optional<std::uint32_t> open_session_channel(std::uint32_t local_ch) {
    if (!send_packet(build_channel_open_session(local_ch))) {
      last_error_ = "failed to send channel open";
      return std::nullopt;
    }
    const auto resp = read_packet();
    if (!resp || resp->empty() || (*resp)[0] != kSshMsgChannelOpenConfirm) {
      last_error_ = "channel open not confirmed";
      return std::nullopt;
    }
    ssh_reader r(*resp);
    (void)r.get_byte();
    (void)r.get_u32();  // recipient (local_ch)
    const std::uint32_t sender_peer_ch = r.get_u32();
    if (!r.ok()) {
      last_error_ = "malformed channel open confirmation";
      return std::nullopt;
    }
    return sender_peer_ch;
  }
};

// ---------------------------------------------------------------------------
// 3. Remote Code-Server / VS Code Workspace & AgyRemote Control Builders
// ---------------------------------------------------------------------------

struct code_server_config {
  std::string base_url = "http://127.0.0.1:8080";
  std::string token;
  std::string workspace_folder = "/workspace";
};

struct code_server_health {
  bool ok = false;
  std::string status_label;
  std::string last_heartbeat;
  std::string error;
};

[[nodiscard]] inline net::http_request build_code_server_health_request(
    const code_server_config &cfg) {
  std::string base = cfg.base_url;
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/healthz";
  req.timeout_ms = 6'000;
  if (!cfg.token.empty())
    req.headers.push_back({"Authorization", "Bearer " + cfg.token});
  return req;
}

[[nodiscard]] inline code_server_health parse_code_server_health(const net::http_response &resp) {
  code_server_health out;
  if (!resp.ok()) {
    out.error = resp.error.empty() ? ("HTTP " + std::to_string(resp.status)) : resp.error;
    return out;
  }
  out.ok = true;
  if (auto doc = json::parse(resp.body); doc && doc->is_object()) {
    out.status_label = std::string(doc->string_at("status", "alive"));
    out.last_heartbeat = std::to_string(doc->int_at("lastHeartbeat", 0));
  } else {
    out.status_label = resp.body.empty() ? "alive" : resp.body.substr(0, 64);
  }
  return out;
}

[[nodiscard]] inline std::string build_code_server_ws_upgrade(const code_server_config &cfg,
                                                              std::string_view ws_key_b64) {
  const auto u = net::parse_url(cfg.base_url);
  std::string out;
  out += "GET /?folder=" + net::url_encode(cfg.workspace_folder) + " HTTP/1.1\r\n";
  out += "Host: " + (u.valid ? u.host_header() : std::string("127.0.0.1:8080")) + "\r\n";
  out += "Upgrade: websocket\r\n";
  out += "Connection: Upgrade\r\n";
  out += "Sec-WebSocket-Key: " + std::string(ws_key_b64) + "\r\n";
  out += "Sec-WebSocket-Version: 13\r\n";
  if (!cfg.token.empty())
    out += "Cookie: code-server-session=" + cfg.token + "\r\n";
  out += "\r\n";
  return out;
}

[[nodiscard]] inline net::http_request build_agyremote_tool_rpc(std::string_view server_base,
                                                                std::string_view csrf_token,
                                                                std::string_view tool_name,
                                                                std::string_view args_json) {
  json::object body;
  body.insert_or_assign("tool_name", json::value(std::string(tool_name)));
  body.insert_or_assign("arguments_json", json::value(std::string(args_json)));
  return client::build_agyremote_rpc(
      server_base, "product.v1.WorkspaceService/ExecuteTool", csrf_token,
      json::dump_canonical(json::value(std::move(body))));
}

// ---------------------------------------------------------------------------
// 4. Milestone 118: Pure C++26 VT100/ANSI Virtual Screen & Terminal Multiplexer
// ---------------------------------------------------------------------------

struct vt_cell {
  char ch = ' ';
  std::uint8_t fg = 7;  // Standard ANSI 0..15
  std::uint8_t bg = 0;
  bool bold = false;
  bool underline = false;
  bool inverse = false;
};

class vt100_screen {
 public:
  explicit vt100_screen(std::size_t cols = 80, std::size_t rows = 24)
      : cols_(std::clamp<std::size_t>(cols, 16u, 240u)),
        rows_(std::clamp<std::size_t>(rows, 4u, 120u)),
        grid_(rows_, std::vector<vt_cell>(cols_)) {}

  void feed(std::string_view data) {
    for (char c : data)
      process_byte(static_cast<unsigned char>(c));
  }

  void clear_all() {
    for (auto &row : grid_)
      std::fill(row.begin(), row.end(), vt_cell{});
    cur_row_ = 0;
    cur_col_ = 0;
  }

  [[nodiscard]] std::string row_text(std::size_t r) const {
    if (r >= rows_)
      return {};
    std::string out;
    out.reserve(cols_);
    for (const auto &cell : grid_[r])
      out.push_back(cell.ch);
    while (!out.empty() && out.back() == ' ')
      out.pop_back();
    return out;
  }

  [[nodiscard]] std::string render_plain_screen() const {
    std::size_t last_nonempty = 0;
    bool any = false;
    for (std::size_t r = 0; r < rows_; ++r) {
      if (!row_text(r).empty()) {
        last_nonempty = r;
        any = true;
      }
    }
    if (!any)
      return {};
    std::string out;
    for (std::size_t r = 0; r <= last_nonempty; ++r) {
      if (r > 0)
        out.push_back('\n');
      out += row_text(r);
    }
    return out;
  }

  [[nodiscard]] vt_cell cell_at(std::size_t r, std::size_t c) const noexcept {
    if (r >= rows_ || c >= cols_)
      return {};
    return grid_[r][c];
  }

  [[nodiscard]] std::size_t cols() const noexcept { return cols_; }
  [[nodiscard]] std::size_t rows() const noexcept { return rows_; }
  [[nodiscard]] std::size_t cursor_row() const noexcept { return cur_row_; }
  [[nodiscard]] std::size_t cursor_col() const noexcept { return cur_col_; }
  [[nodiscard]] std::size_t scrollback_count() const noexcept { return scrollback_.size(); }
  [[nodiscard]] const std::vector<std::string> &scrollback() const noexcept { return scrollback_; }
  [[nodiscard]] const std::string &title() const noexcept { return title_; }

 private:
  enum class parse_state : std::uint8_t { normal, esc, csi, osc };

  void scroll_up() {
    if (rows_ == 0)
      return;
    scrollback_.push_back(row_text(0));
    if (scrollback_.size() > 256u)
      scrollback_.erase(scrollback_.begin());
    for (std::size_t r = 1; r < rows_; ++r)
      grid_[r - 1] = std::move(grid_[r]);
    grid_[rows_ - 1].assign(cols_, vt_cell{});
  }

  void newline() {
    if (cur_row_ + 1u < rows_)
      ++cur_row_;
    else
      scroll_up();
  }

  void put_char(char ch) {
    if (cur_col_ >= cols_) {
      cur_col_ = 0;
      newline();
    }
    vt_cell cell = pen_;
    cell.ch = ch;
    grid_[cur_row_][cur_col_++] = cell;
  }

  void handle_csi(char cmd) {
    std::vector<int> params;
    if (!csi_buf_.empty()) {
      std::size_t p = 0;
      while (p <= csi_buf_.size()) {
        const std::size_t semi = csi_buf_.find(';', p);
        const std::string_view part =
            semi == std::string::npos ? std::string_view(csi_buf_).substr(p)
                                      : std::string_view(csi_buf_).substr(p, semi - p);
        int val = 0;
        if (!part.empty())
          (void)std::from_chars(part.data(), part.data() + part.size(), val);
        params.push_back(val);
        if (semi == std::string::npos)
          break;
        p = semi + 1u;
      }
    }
    auto p0 = [&](int def) { return (!params.empty() && params[0] > 0) ? params[0] : def; };
    auto p1 = [&](int def) { return (params.size() > 1 && params[1] > 0) ? params[1] : def; };

    switch (cmd) {
      case 'A':
        cur_row_ = (cur_row_ > static_cast<std::size_t>(p0(1)))
                       ? (cur_row_ - static_cast<std::size_t>(p0(1)))
                       : 0u;
        break;
      case 'B':
        cur_row_ = std::min(rows_ - 1u, cur_row_ + static_cast<std::size_t>(p0(1)));
        break;
      case 'C':
        cur_col_ = std::min(cols_ - 1u, cur_col_ + static_cast<std::size_t>(p0(1)));
        break;
      case 'D':
        cur_col_ = (cur_col_ > static_cast<std::size_t>(p0(1)))
                       ? (cur_col_ - static_cast<std::size_t>(p0(1)))
                       : 0u;
        break;
      case 'H':
      case 'f':
        cur_row_ = std::min(rows_ - 1u, static_cast<std::size_t>(p0(1) - 1));
        cur_col_ = std::min(cols_ - 1u, static_cast<std::size_t>(p1(1) - 1));
        break;
      case 'J': {
        const int mode = params.empty() ? 0 : params[0];
        if (mode == 2) {
          clear_all();
        } else if (mode == 0) {
          for (std::size_t c = cur_col_; c < cols_; ++c)
            grid_[cur_row_][c] = vt_cell{};
          for (std::size_t r = cur_row_ + 1u; r < rows_; ++r)
            std::fill(grid_[r].begin(), grid_[r].end(), vt_cell{});
        }
        break;
      }
      case 'K': {
        const int mode = params.empty() ? 0 : params[0];
        if (mode == 2) {
          std::fill(grid_[cur_row_].begin(), grid_[cur_row_].end(), vt_cell{});
        } else if (mode == 1) {
          for (std::size_t c = 0; c <= std::min(cur_col_, cols_ - 1u); ++c)
            grid_[cur_row_][c] = vt_cell{};
        } else {
          for (std::size_t c = cur_col_; c < cols_; ++c)
            grid_[cur_row_][c] = vt_cell{};
        }
        break;
      }
      case 'm': {
        if (params.empty())
          params.push_back(0);
        for (int code : params) {
          if (code == 0)
            pen_ = vt_cell{};
          else if (code == 1)
            pen_.bold = true;
          else if (code == 4)
            pen_.underline = true;
          else if (code == 7)
            pen_.inverse = true;
          else if (code >= 30 && code <= 37)
            pen_.fg = static_cast<std::uint8_t>(code - 30);
          else if (code >= 90 && code <= 97)
            pen_.fg = static_cast<std::uint8_t>(code - 90 + 8);
          else if (code == 39)
            pen_.fg = 7;
          else if (code >= 40 && code <= 47)
            pen_.bg = static_cast<std::uint8_t>(code - 40);
          else if (code >= 100 && code <= 107)
            pen_.bg = static_cast<std::uint8_t>(code - 100 + 8);
          else if (code == 49)
            pen_.bg = 0;
        }
        break;
      }
      default:
        break;
    }
  }

  void process_byte(unsigned char b) {
    if (state_ == parse_state::normal) {
      if (b == 0x1Bu) {
        state_ = parse_state::esc;
      } else if (b == '\r') {
        cur_col_ = 0;
      } else if (b == '\n') {
        newline();
      } else if (b == '\b') {
        if (cur_col_ > 0)
          --cur_col_;
      } else if (b == '\t') {
        const std::size_t next_tab = ((cur_col_ / 8u) + 1u) * 8u;
        cur_col_ = std::min(cols_ - 1u, next_tab);
      } else if (b >= 0x20u && b <= 0x7Eu) {
        put_char(static_cast<char>(b));
      }
      return;
    }
    if (state_ == parse_state::esc) {
      if (b == '[') {
        csi_buf_.clear();
        state_ = parse_state::csi;
      } else if (b == ']') {
        osc_buf_.clear();
        state_ = parse_state::osc;
      } else {
        state_ = parse_state::normal;
      }
      return;
    }
    if (state_ == parse_state::csi) {
      if (b >= 0x40u && b <= 0x7Eu) {
        handle_csi(static_cast<char>(b));
        state_ = parse_state::normal;
      } else if (csi_buf_.size() < 64u) {
        csi_buf_.push_back(static_cast<char>(b));
      }
      return;
    }
    if (state_ == parse_state::osc) {
      if (b == 0x07u || b == '\\') {
        if (osc_buf_.starts_with("0;") || osc_buf_.starts_with("2;"))
          title_ = osc_buf_.substr(2);
        state_ = parse_state::normal;
      } else if (osc_buf_.size() < 128u && b != 0x1Bu) {
        osc_buf_.push_back(static_cast<char>(b));
      }
    }
  }

  std::size_t cols_ = 80;
  std::size_t rows_ = 24;
  std::vector<std::vector<vt_cell>> grid_;
  std::vector<std::string> scrollback_;
  std::size_t cur_row_ = 0;
  std::size_t cur_col_ = 0;
  vt_cell pen_{};
  parse_state state_ = parse_state::normal;
  std::string csi_buf_;
  std::string osc_buf_;
  std::string title_;
};

enum class term_backend : std::uint8_t {
  local = 0,
  ssh = 1,
  code_server = 2,
  agyremote = 3,
};

[[nodiscard]] constexpr std::string_view term_backend_name(term_backend b) noexcept {
  switch (b) {
    case term_backend::local: return "local";
    case term_backend::ssh: return "ssh";
    case term_backend::code_server: return "code-server";
    case term_backend::agyremote: return "agyremote";
  }
  return "local";
}

struct mux_session {
  std::string name;
  term_backend backend = term_backend::local;
  std::string target = "local";
  vt100_screen screen{80, 24};
  std::uint64_t bytes_tx = 0;
  std::uint64_t bytes_rx = 0;
};

class terminal_mux {
 public:
  bool create_session(std::string name, term_backend backend = term_backend::local,
                      std::string target = "local", std::size_t cols = 80, std::size_t rows = 24) {
    if (name.empty() || sessions_.contains(name))
      return false;
    mux_session s;
    s.name = name;
    s.backend = backend;
    s.target = target.empty() ? std::string(term_backend_name(backend)) : std::move(target);
    s.screen = vt100_screen(cols, rows);
    s.screen.feed("\x1b]0;" + name + "@" + s.target + "\x07" + "[" +
                  std::string(term_backend_name(backend)) + ":" + name + "]$ ");
    sessions_.insert_or_assign(name, std::move(s));
    active_name_ = std::move(name);
    return true;
  }

  bool attach(std::string_view name) {
    if (!sessions_.contains(name))
      return false;
    active_name_ = std::string(name);
    return true;
  }

  bool close_session(std::string_view name) {
    const auto it = sessions_.find(name);
    if (it == sessions_.end())
      return false;
    const bool was_active = (active_name_ == name);
    sessions_.erase(it);
    if (was_active)
      active_name_ = sessions_.empty() ? std::string{} : sessions_.begin()->first;
    return true;
  }

  bool send_input(std::string_view line) {
    auto *s = active_session_mut();
    if (!s)
      return false;
    s->bytes_tx += line.size() + 1u;
    const std::string echo = std::string(line) + "\r\n[" +
                             std::string(term_backend_name(s->backend)) + ":" + s->name + "]$ ";
    s->screen.feed(echo);
    s->bytes_rx += echo.size();
    return true;
  }

  bool feed_output(std::string_view name, std::string_view ansi_stream) {
    const auto it = sessions_.find(name);
    if (it == sessions_.end())
      return false;
    it->second.screen.feed(ansi_stream);
    it->second.bytes_rx += ansi_stream.size();
    return true;
  }

  [[nodiscard]] const mux_session *active_session() const noexcept {
    const auto it = sessions_.find(active_name_);
    return it == sessions_.end() ? nullptr : &it->second;
  }

  [[nodiscard]] const mux_session *find_session(std::string_view name) const noexcept {
    const auto it = sessions_.find(name);
    return it == sessions_.end() ? nullptr : &it->second;
  }

  [[nodiscard]] std::size_t session_count() const noexcept { return sessions_.size(); }
  [[nodiscard]] const std::string &active_name() const noexcept { return active_name_; }

  [[nodiscard]] std::vector<std::string> list_names() const {
    std::vector<std::string> out;
    out.reserve(sessions_.size());
    for (const auto &[k, _] : sessions_)
      out.push_back(k);
    return out;
  }

  [[nodiscard]] std::string serialize_json() const {
    json::object root;
    root.insert_or_assign("count", json::value(static_cast<std::int64_t>(sessions_.size())));
    root.insert_or_assign("active", json::value(active_name_));
    json::array arr;
    for (const auto &[name, s] : sessions_) {
      json::object o;
      o.insert_or_assign("name", json::value(name));
      o.insert_or_assign("backend", json::value(std::string(term_backend_name(s.backend))));
      o.insert_or_assign("target", json::value(s.target));
      o.insert_or_assign("cols", json::value(static_cast<std::int64_t>(s.screen.cols())));
      o.insert_or_assign("rows", json::value(static_cast<std::int64_t>(s.screen.rows())));
      o.insert_or_assign("title", json::value(s.screen.title()));
      o.insert_or_assign("scrollback",
                         json::value(static_cast<std::int64_t>(s.screen.scrollback_count())));
      o.insert_or_assign("bytes_tx", json::value(static_cast<std::int64_t>(s.bytes_tx)));
      o.insert_or_assign("bytes_rx", json::value(static_cast<std::int64_t>(s.bytes_rx)));
      arr.emplace_back(std::move(o));
    }
    root.insert_or_assign("sessions", json::value(std::move(arr)));
    return json::dump_canonical(json::value(std::move(root)));
  }

 private:
  [[nodiscard]] mux_session *active_session_mut() noexcept {
    const auto it = sessions_.find(active_name_);
    return it == sessions_.end() ? nullptr : &it->second;
  }

  std::map<std::string, mux_session, std::less<>> sessions_;
  std::string active_name_;
};

}  // namespace pchat::agent::remote
