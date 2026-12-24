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
inline constexpr std::uint8_t kSshMsgKexInit = 20;
inline constexpr std::uint8_t kSshMsgNewKeys = 21;
inline constexpr std::uint8_t kSshMsgKexEcdhInit = 30;
inline constexpr std::uint8_t kSshMsgKexEcdhReply = 31;
inline constexpr std::uint8_t kSshMsgChannelOpen = 90;
inline constexpr std::uint8_t kSshMsgChannelData = 94;
inline constexpr std::uint8_t kSshMsgChannelRequest = 98;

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

}  // namespace pchat::agent::remote
