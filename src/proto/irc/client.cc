// SPDX-License-Identifier: AGPL-3.0-only
// pchat.proto.irc.client -- Pure C++26 IRCv3 client state machine:
// CAP 302 negotiation, SASL PLAIN/EXTERNAL/SCRAM-SHA-256 (RFC 5802/7677),
// STS policy parsing, batch & chathistory/multiline/netjoin/netsplit assembly,
// labeled-response, server-time, draft/message-redaction, draft/message-edit,
// draft/reply, draft/react, draft/typing, draft/read-marker, MONITOR buddy
// tracking, extended-join/account-notify/away-notify/chghost/setname/multi-prefix,
// and Soju bouncer (`soju.im/bouncer-networks`) parity.
export module pchat.proto.irc.client;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.proto.irc;

export namespace pchat::proto::irc {

namespace json = pchat::core::json;

enum class sasl_mechanism : std::uint8_t {
  none = 0,
  plain = 1,
  external = 2,
  scram_sha_256 = 3,
};

struct irc_config {
  core::account_id account{"irc-1"};
  std::string server_host = "irc.libera.chat";
  std::uint16_t port = 6697;
  bool use_tls = true;
  std::string nick = "pchat_user";
  std::string username = "pchat";
  std::string realname = "Progressive Chat C++26";
  sasl_mechanism sasl = sasl_mechanism::plain;
  std::string sasl_account;
  std::string sasl_password;
  std::string scram_client_nonce;  // Optional deterministic nonce for SASL SCRAM-SHA-256
  std::vector<std::string> auto_join_channels;
};

struct sts_policy {
  std::uint16_t tls_port = 6697;
  std::int64_t duration_seconds = 0;
  bool preload = false;
  bool valid = false;
};

// Parse IRCv3 STS capability value (`port=6697,duration=2592000,preload`).
[[nodiscard]] inline sts_policy parse_sts_value(std::string_view val) {
  sts_policy p;
  std::size_t pos = 0;
  while (pos < val.size()) {
    const std::size_t comma = val.find(',', pos);
    const std::string_view item =
        comma == std::string_view::npos ? val.substr(pos) : val.substr(pos, comma - pos);
    pos = comma == std::string_view::npos ? val.size() : comma + 1;
    if (item == "preload") {
      p.preload = true;
    } else if (item.starts_with("port=")) {
      unsigned int port = 0;
      const auto sv = item.substr(5);
      auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), port);
      if (ec == std::errc{} && port > 0 && port <= 65535u) {
        p.tls_port = static_cast<std::uint16_t>(port);
        p.valid = true;
      }
    } else if (item.starts_with("duration=")) {
      std::int64_t dur = 0;
      const auto sv = item.substr(9);
      auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), dur);
      if (ec == std::errc{})
        p.duration_seconds = dur;
    }
  }
  return p;
}

// Parse ISO-8601 IRCv3 server-time (`2026-12-23T21:15:30.123Z`) to UTC milliseconds.
[[nodiscard]] inline core::moment parse_iso8601_ms(std::string_view ts) noexcept {
  if (ts.size() < 19)
    return 0;
  auto grab = [&](std::size_t off, std::size_t len, int &out) -> bool {
    if (off + len > ts.size())
      return false;
    auto [ptr, ec] = std::from_chars(ts.data() + off, ts.data() + off + len, out);
    return ec == std::errc{};
  };
  int year = 0, mon = 0, day = 0, hr = 0, min = 0, sec = 0, ms = 0;
  if (!grab(0, 4, year) || !grab(5, 2, mon) || !grab(8, 2, day) || !grab(11, 2, hr) ||
      !grab(14, 2, min) || !grab(17, 2, sec)) {
    return 0;
  }
  if (ts.size() >= 23 && ts[19] == '.')
    (void)grab(20, 3, ms);
  // Howard Hinnant civil-from-days inverse for UTC epoch seconds.
  const std::int64_t y = year - (mon <= 2 ? 1 : 0);
  const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
  const std::int64_t yoe = y - era * 400;
  const std::int64_t doy = (153 * (mon + (mon > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  const std::int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  const std::int64_t days = era * 146097 + doe - 719468;
  const std::int64_t secs = days * 86400 + hr * 3600 + min * 60 + sec;
  return secs * 1000 + ms;
}

// Build IRCv3 SASL PLAIN chunks (400-byte Base64 blocks per IRCv3 SASL 3.1/3.2).
[[nodiscard]] inline std::vector<std::string> build_sasl_plain_lines(std::string_view authzid,
                                                                     std::string_view authcid,
                                                                     std::string_view password) {
  std::vector<std::uint8_t> raw;
  raw.reserve(authzid.size() + authcid.size() + password.size() + 2);
  raw.insert(raw.end(), authzid.begin(), authzid.end());
  raw.push_back(0x00u);
  raw.insert(raw.end(), authcid.begin(), authcid.end());
  raw.push_back(0x00u);
  raw.insert(raw.end(), password.begin(), password.end());
  const std::string b64 = crypto::base64_encode(raw, true);

  std::vector<std::string> lines;
  for (std::size_t off = 0; off < b64.size(); off += 400) {
    lines.push_back("AUTHENTICATE " + b64.substr(off, std::min<std::size_t>(400, b64.size() - off)) +
                    "\r\n");
  }
  if (b64.empty() || (b64.size() % 400u) == 0)
    lines.push_back("AUTHENTICATE +\r\n");
  return lines;
}

// Build generic 400-byte Base64 AUTHENTICATE chunk lines (IRCv3 SASL 3.1/3.2).
[[nodiscard]] inline std::vector<std::string> build_sasl_authenticate_lines(
    std::string_view raw_payload) {
  std::vector<std::uint8_t> bytes(raw_payload.begin(), raw_payload.end());
  const std::string b64 = crypto::base64_encode(bytes, true);
  std::vector<std::string> lines;
  for (std::size_t off = 0; off < b64.size(); off += 400) {
    lines.push_back("AUTHENTICATE " + b64.substr(off, std::min<std::size_t>(400, b64.size() - off)) +
                    "\r\n");
  }
  if (b64.empty() || (b64.size() % 400u) == 0)
    lines.push_back("AUTHENTICATE +\r\n");
  return lines;
}

// ---------------------------------------------------------------------------
// Milestone 148: Pure C++26 SASL SCRAM-SHA-256 (RFC 5802 / RFC 7677)
// ---------------------------------------------------------------------------

[[nodiscard]] inline std::string scram_escape_username(std::string_view user) {
  std::string out;
  out.reserve(user.size() + 4);
  for (char c : user) {
    if (c == '=')
      out += "=3D";
    else if (c == ',')
      out += "=2C";
    else
      out.push_back(c);
  }
  return out;
}

class scram_sha256_client {
 public:
  // Step 1: Produce client-first-message (`n,,n=<user>,r=<c_nonce>`).
  [[nodiscard]] std::string start(std::string_view username, std::string_view password,
                                  std::string_view client_nonce = "pchat_nonce_26") {
    username_ = std::string(username);
    password_ = std::string(password);
    client_nonce_ = client_nonce.empty() ? std::string("pchat_nonce_26") : std::string(client_nonce);
    client_first_bare_ = "n=" + scram_escape_username(username_) + ",r=" + client_nonce_;
    step_ = 1;
    verified_ = false;
    return "n,," + client_first_bare_;
  }

  // Step 2: Process server-first-message (`r=<nonce>,s=<b64_salt>,i=<iter>`) and
  // produce client-final-message (`c=biws,r=<nonce>,p=<b64_proof>`).
  [[nodiscard]] std::expected<std::string, std::string> process_server_first(
      std::string_view server_first) {
    if (step_ != 1)
      return std::unexpected("SCRAM-SHA-256 client not awaiting server-first-message");

    std::string_view r_val;
    std::string_view s_val;
    std::uint32_t iterations = 0;

    std::size_t pos = 0;
    while (pos < server_first.size()) {
      const std::size_t comma = server_first.find(',', pos);
      const std::string_view tok =
          comma == std::string_view::npos ? server_first.substr(pos) : server_first.substr(pos, comma - pos);
      pos = comma == std::string_view::npos ? server_first.size() : comma + 1;
      if (tok.size() >= 2 && tok[1] == '=') {
        if (tok[0] == 'r')
          r_val = tok.substr(2);
        else if (tok[0] == 's')
          s_val = tok.substr(2);
        else if (tok[0] == 'i') {
          const auto iv = tok.substr(2);
          auto [ptr, ec] = std::from_chars(iv.data(), iv.data() + iv.size(), iterations);
          if (ec != std::errc{} || ptr != iv.data() + iv.size())
            return std::unexpected("SCRAM-SHA-256 invalid iteration count");
        }
      }
    }

    if (r_val.empty() || !r_val.starts_with(client_nonce_) || r_val.size() <= client_nonce_.size())
      return std::unexpected("SCRAM-SHA-256 invalid or unextended server nonce");
    if (s_val.empty() || iterations < 1 || iterations > 1'000'000u)
      return std::unexpected("SCRAM-SHA-256 invalid salt or iteration count");

    const auto salt_bytes = crypto::base64_decode(s_val);
    if (!salt_bytes || salt_bytes->empty())
      return std::unexpected("SCRAM-SHA-256 invalid base64 salt");

    const std::vector<std::uint8_t> pw_bytes(password_.begin(), password_.end());
    const auto salted_pw = crypto::pbkdf2_hmac_sha256(pw_bytes, *salt_bytes, iterations, 32);

    const std::string_view ck_label = "Client Key";
    const std::string_view sk_label = "Server Key";
    const auto client_key = crypto::hmac_sha256(
        salted_pw,
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(ck_label.data()),
                                      ck_label.size()));
    const auto stored_key = crypto::sha256(client_key);
    const auto server_key = crypto::hmac_sha256(
        salted_pw,
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(sk_label.data()),
                                      sk_label.size()));

    // GS2 header "n,," base64-encodes to "biws"
    const std::string client_final_no_proof = "c=biws,r=" + std::string(r_val);
    const std::string auth_msg =
        client_first_bare_ + "," + std::string(server_first) + "," + client_final_no_proof;
    const std::span<const std::uint8_t> auth_span(
        reinterpret_cast<const std::uint8_t *>(auth_msg.data()), auth_msg.size());

    const auto client_sig = crypto::hmac_sha256(stored_key, auth_span);
    std::array<std::uint8_t, 32> client_proof{};
    for (std::size_t i = 0; i < 32; ++i)
      client_proof[i] = static_cast<std::uint8_t>(client_key[i] ^ client_sig[i]);

    expected_server_sig_ = crypto::hmac_sha256(server_key, auth_span);
    step_ = 2;
    return client_final_no_proof + ",p=" + crypto::base64_encode(client_proof, true);
  }

  // Step 3: Verify server-final-message (`v=<b64_server_sig>`).
  [[nodiscard]] bool verify_server_final(std::string_view server_final) noexcept {
    if (step_ != 2 || !server_final.starts_with("v="))
      return false;
    const auto got = crypto::base64_decode(server_final.substr(2));
    if (!got || got->size() != expected_server_sig_.size())
      return false;
    verified_ = crypto::constant_time_equal(*got, expected_server_sig_);
    if (verified_)
      step_ = 3;
    return verified_;
  }

  [[nodiscard]] bool is_verified() const noexcept { return verified_; }
  [[nodiscard]] int step() const noexcept { return step_; }
  [[nodiscard]] const std::string &client_first_bare() const noexcept { return client_first_bare_; }
  [[nodiscard]] std::string expected_server_signature_b64() const {
    return crypto::base64_encode(expected_server_sig_, true);
  }

  void reset() noexcept {
    step_ = 0;
    verified_ = false;
    client_first_bare_.clear();
    expected_server_sig_.fill(0);
  }

 private:
  std::string username_;
  std::string password_;
  std::string client_nonce_;
  std::string client_first_bare_;
  crypto::sha256_digest expected_server_sig_{};
  int step_ = 0;
  bool verified_ = false;
};

// Pure C++26 RFC 7677 SCRAM-SHA-256 server verifier (for deterministic self-tests & `/irc scram`).
class scram_sha256_server_sim {
 public:
  scram_sha256_server_sim(std::string password, std::string salt_b64, std::uint32_t iterations = 4096,
                          std::string server_nonce = "srv_99")
      : password_(std::move(password)),
        salt_b64_(std::move(salt_b64)),
        iterations_(iterations),
        server_nonce_(std::move(server_nonce)) {}

  [[nodiscard]] std::expected<std::string, std::string> handle_client_first(
      std::string_view client_first) {
    if (!client_first.starts_with("n,,"))
      return std::unexpected("expected n,, GS2 header");
    client_first_bare_ = std::string(client_first.substr(3));
    const std::size_t rpos = client_first_bare_.find(",r=");
    if (rpos == std::string::npos)
      return std::unexpected("missing client nonce");
    combined_nonce_ = client_first_bare_.substr(rpos + 3) + server_nonce_;
    server_first_ =
        "r=" + combined_nonce_ + ",s=" + salt_b64_ + ",i=" + std::to_string(iterations_);
    return server_first_;
  }

  [[nodiscard]] std::expected<std::string, std::string> handle_client_final(
      std::string_view client_final) {
    const std::size_t ppos = client_final.find(",p=");
    if (ppos == std::string_view::npos)
      return std::unexpected("missing client proof");
    const std::string_view no_proof = client_final.substr(0, ppos);
    const auto proof = crypto::base64_decode(client_final.substr(ppos + 3));
    const auto salt = crypto::base64_decode(salt_b64_);
    if (!proof || proof->size() != 32 || !salt)
      return std::unexpected("invalid proof or salt");

    const std::vector<std::uint8_t> pw_bytes(password_.begin(), password_.end());
    const auto salted = crypto::pbkdf2_hmac_sha256(pw_bytes, *salt, iterations_, 32);
    const std::string_view ck_label = "Client Key";
    const std::string_view sk_label = "Server Key";
    const auto client_key = crypto::hmac_sha256(
        salted, std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(ck_label.data()),
                                              ck_label.size()));
    const auto stored_key = crypto::sha256(client_key);
    const auto server_key = crypto::hmac_sha256(
        salted, std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(sk_label.data()),
                                              sk_label.size()));

    const std::string auth_msg =
        client_first_bare_ + "," + server_first_ + "," + std::string(no_proof);
    const std::span<const std::uint8_t> auth_span(
        reinterpret_cast<const std::uint8_t *>(auth_msg.data()), auth_msg.size());
    const auto client_sig = crypto::hmac_sha256(stored_key, auth_span);

    std::array<std::uint8_t, 32> recovered_client_key{};
    for (std::size_t i = 0; i < 32; ++i)
      recovered_client_key[i] = static_cast<std::uint8_t>((*proof)[i] ^ client_sig[i]);
    const auto recovered_stored_key = crypto::sha256(recovered_client_key);
    if (!crypto::constant_time_equal(recovered_stored_key, stored_key))
      return std::unexpected("e=invalid-proof");

    const auto server_sig = crypto::hmac_sha256(server_key, auth_span);
    return "v=" + crypto::base64_encode(server_sig, true);
  }

 private:
  std::string password_;
  std::string salt_b64_;
  std::uint32_t iterations_;
  std::string server_nonce_;
  std::string client_first_bare_;
  std::string combined_nonce_;
  std::string server_first_;
};

// ---------------------------------------------------------------------------
// Milestone 147: Soju Bouncer, Multi-Prefix, Member Presence & CHATHISTORY
// ---------------------------------------------------------------------------

struct soju_network_info {
  std::string netid;
  std::string name;
  std::string host;
  std::uint16_t port = 6697;
  bool tls = true;
  std::string nick;
  std::string state = "unknown";
};

[[nodiscard]] inline soju_network_info parse_soju_network_attrs(std::string_view netid,
                                                                std::string_view attrs) {
  soju_network_info info;
  info.netid = std::string(netid);
  std::size_t pos = 0;
  while (pos < attrs.size()) {
    const std::size_t semi = attrs.find(';', pos);
    const std::string_view item =
        semi == std::string_view::npos ? attrs.substr(pos) : attrs.substr(pos, semi - pos);
    pos = semi == std::string_view::npos ? attrs.size() : semi + 1;
    const std::size_t eq = item.find('=');
    if (eq == std::string_view::npos)
      continue;
    const std::string_view k = item.substr(0, eq);
    const std::string v = unescape_tag_value(item.substr(eq + 1));
    if (k == "name")
      info.name = v;
    else if (k == "host" || k == "addr")
      info.host = v;
    else if (k == "nick")
      info.nick = v;
    else if (k == "state")
      info.state = v;
    else if (k == "tls")
      info.tls = (v != "0" && v != "false");
    else if (k == "port") {
      unsigned int p = 0;
      auto [ptr, ec] = std::from_chars(v.data(), v.data() + v.size(), p);
      if (ec == std::errc{} && p > 0 && p <= 65535u)
        info.port = static_cast<std::uint16_t>(p);
    }
  }
  return info;
}

struct chathistory_target_entry {
  std::string target;
  std::string latest_ts;
};

struct irc_member_state {
  std::string nick;
  std::string account;
  std::string user;
  std::string host;
  std::string realname;
  std::string away_reason;
  bool away = false;
  std::string mode_prefixes;  // IRCv3 multi-prefix (~&@%+)
};

struct irc_multi_prefix_nick {
  std::string prefixes;
  std::string nick;
};

// Extract all leading multi-prefix channel mode sigils (~&@%+) from RPL_NAMREPLY tokens.
[[nodiscard]] inline irc_multi_prefix_nick extract_multi_prefix(std::string_view token,
                                                                std::string_view sigils = "~&@%+") {
  std::size_t i = 0;
  while (i < token.size() && sigils.find(token[i]) != std::string_view::npos)
    ++i;
  return {std::string(token.substr(0, i)), std::string(token.substr(i))};
}

// Sans-I/O IRCv3 connection state machine producing outbound wire lines & mutating chat_store.
class ircv3_session {
 public:
  explicit ircv3_session(irc_config cfg) : cfg_(std::move(cfg)) {}

  // Emit initial CAP LS 302 + NICK + USER handshake lines.
  [[nodiscard]] std::vector<std::string> start_registration() {
    std::vector<std::string> out;
    out.push_back("CAP LS 302\r\n");
    out.push_back("NICK " + cfg_.nick + "\r\n");
    out.push_back("USER " + cfg_.username + " 0 * :" + cfg_.realname + "\r\n");
    return out;
  }

  // Build CHATHISTORY LATEST / BEFORE requests (Soju / Ergo / Oragono / modern IRCv3).
  [[nodiscard]] static std::string build_chathistory_latest(std::string_view target,
                                                            std::uint32_t limit = 50) {
    return "CHATHISTORY LATEST " + std::string(target) + " * " + std::to_string(limit) + "\r\n";
  }

  [[nodiscard]] static std::string build_chathistory_before(std::string_view target,
                                                            std::string_view ref_or_ts,
                                                            std::uint32_t limit = 50) {
    return "CHATHISTORY BEFORE " + std::string(target) + " " + std::string(ref_or_ts) + " " +
           std::to_string(limit) + "\r\n";
  }

  [[nodiscard]] static std::string build_chathistory_after(std::string_view target,
                                                           std::string_view ref_or_ts,
                                                           std::uint32_t limit = 50) {
    return "CHATHISTORY AFTER " + std::string(target) + " " + std::string(ref_or_ts) + " " +
           std::to_string(limit) + "\r\n";
  }

  [[nodiscard]] static std::string build_chathistory_between(std::string_view target,
                                                             std::string_view start_ref,
                                                             std::string_view end_ref,
                                                             std::uint32_t limit = 50) {
    return "CHATHISTORY BETWEEN " + std::string(target) + " " + std::string(start_ref) + " " +
           std::string(end_ref) + " " + std::to_string(limit) + "\r\n";
  }

  [[nodiscard]] static std::string build_chathistory_around(std::string_view target,
                                                            std::string_view ref_or_ts,
                                                            std::uint32_t limit = 50) {
    return "CHATHISTORY AROUND " + std::string(target) + " " + std::string(ref_or_ts) + " " +
           std::to_string(limit) + "\r\n";
  }

  [[nodiscard]] static std::string build_chathistory_targets(std::string_view start_ts,
                                                             std::string_view end_ts,
                                                             std::uint32_t limit = 50) {
    return "CHATHISTORY TARGETS " + std::string(start_ts) + " " + std::string(end_ts) + " " +
           std::to_string(limit) + "\r\n";
  }

  // Soju bouncer network management (`soju.im/bouncer-networks`).
  [[nodiscard]] static std::string build_soju_list_networks() {
    return "BOUNCER LISTNETWORKS\r\n";
  }

  [[nodiscard]] static std::string build_soju_add_network(std::string_view name,
                                                          std::string_view host,
                                                          std::uint16_t port = 6697,
                                                          std::string_view nick = {},
                                                          bool tls = true) {
    std::string attrs = "name=" + escape_tag_value(name) + ";addr=" + escape_tag_value(host) +
                        ";port=" + std::to_string(port) + ";tls=" + (tls ? "1" : "0");
    if (!nick.empty())
      attrs += ";nick=" + escape_tag_value(nick);
    return "BOUNCER ADDNETWORK " + attrs + "\r\n";
  }

  [[nodiscard]] static std::string build_soju_del_network(std::string_view netid) {
    return "BOUNCER DELNETWORK " + std::string(netid) + "\r\n";
  }

  // IRCv3 draft/message-redaction & draft/message-edit builders.
  [[nodiscard]] static std::string build_redact(std::string_view target, std::string_view msgid,
                                                std::string_view reason = {}) {
    if (reason.empty())
      return "REDACT " + std::string(target) + " " + std::string(msgid) + "\r\n";
    return "REDACT " + std::string(target) + " " + std::string(msgid) + " :" +
           std::string(reason) + "\r\n";
  }

  [[nodiscard]] static std::string build_edit(std::string_view target,
                                              std::string_view target_msgid,
                                              std::string_view new_text) {
    message m;
    m.tags.insert_or_assign("+draft/edit", std::string(target_msgid));
    m.command = "PRIVMSG";
    m.params = {std::string(target), std::string(new_text)};
    return serialize_line(m);
  }

  // IRCv3 labeled-response helper (attaches `@label=<id>` to any command).
  [[nodiscard]] static std::string build_labeled_line(std::string_view raw_cmd,
                                                      std::string_view label) {
    auto parsed = parse_line(raw_cmd);
    if (!parsed)
      return "@label=" + escape_tag_value(label) + " " + std::string(raw_cmd) + "\r\n";
    parsed->tags.insert_or_assign("label", std::string(label));
    return serialize_line(*parsed);
  }

  // IRCv3 MONITOR buddy online presence tracker (`MONITOR +/-/L/S/C`).
  [[nodiscard]] static std::string build_monitor_add(std::span<const std::string> nicks) {
    std::string joined;
    for (std::size_t i = 0; i < nicks.size(); ++i) {
      if (i > 0)
        joined.push_back(',');
      joined += nicks[i];
    }
    return "MONITOR + " + joined + "\r\n";
  }

  [[nodiscard]] static std::string build_monitor_remove(std::span<const std::string> nicks) {
    std::string joined;
    for (std::size_t i = 0; i < nicks.size(); ++i) {
      if (i > 0)
        joined.push_back(',');
      joined += nicks[i];
    }
    return "MONITOR - " + joined + "\r\n";
  }

  [[nodiscard]] static std::string build_monitor_list() { return "MONITOR L\r\n"; }
  [[nodiscard]] static std::string build_monitor_status() { return "MONITOR S\r\n"; }
  [[nodiscard]] static std::string build_monitor_clear() { return "MONITOR C\r\n"; }

  void register_label(std::string label, std::string request_kind) {
    pending_labels_.insert_or_assign(std::move(label), std::move(request_kind));
  }

  // Build IRCv3 typing TAGMSG (+draft/typing=active|done), MARKREAD, JOIN, and NICK.
  [[nodiscard]] static std::string build_typing_tagmsg(std::string_view target, bool active) {
    message m;
    m.tags.insert_or_assign("+draft/typing", active ? "active" : "done");
    m.command = "TAGMSG";
    m.params = {std::string(target)};
    return serialize_line(m);
  }

  [[nodiscard]] static std::string build_markread(std::string_view target,
                                                  std::string_view iso_timestamp) {
    return "MARKREAD " + std::string(target) + " timestamp=" + std::string(iso_timestamp) + "\r\n";
  }

  [[nodiscard]] static std::string build_nick(std::string_view new_nick) {
    return "NICK " + std::string(new_nick) + "\r\n";
  }

  [[nodiscard]] static std::string build_join(std::string_view channel) {
    return "JOIN " + std::string(channel) + "\r\n";
  }

  [[nodiscard]] static std::string build_part(std::string_view channel,
                                              std::string_view reason = {}) {
    if (reason.empty())
      return "PART " + std::string(channel) + "\r\n";
    return "PART " + std::string(channel) + " :" + std::string(reason) + "\r\n";
  }

  [[nodiscard]] static std::string build_topic(std::string_view channel,
                                               std::string_view topic = {}) {
    if (topic.empty())
      return "TOPIC " + std::string(channel) + "\r\n";
    return "TOPIC " + std::string(channel) + " :" + std::string(topic) + "\r\n";
  }

  [[nodiscard]] static std::string build_whois(std::string_view nick) {
    return "WHOIS " + std::string(nick) + "\r\n";
  }

  // Build PRIVMSG with optional draft/reply tag.
  [[nodiscard]] static std::string build_privmsg(std::string_view target, std::string_view text,
                                                 std::string_view reply_msgid = {}) {
    message m;
    if (!reply_msgid.empty())
      m.tags.insert_or_assign("+draft/reply", std::string(reply_msgid));
    m.command = "PRIVMSG";
    m.params = {std::string(target), std::string(text)};
    return serialize_line(m);
  }

  // Build TAGMSG reaction (+draft/react).
  [[nodiscard]] static std::string build_reaction(std::string_view target,
                                                  std::string_view target_msgid,
                                                  std::string_view emoji_or_key) {
    message m;
    m.tags.insert_or_assign("+draft/react", std::string(emoji_or_key));
    m.tags.insert_or_assign("+draft/reply", std::string(target_msgid));
    m.command = "TAGMSG";
    m.params = {std::string(target)};
    return serialize_line(m);
  }

  // Milestone 62: Build IRCv3 draft/multiline BATCH wire frames.
  [[nodiscard]] static std::vector<std::string> build_multiline_batch(
      std::string_view target, std::span<const std::string> lines,
      std::string_view batch_ref = "ml1") {
    std::vector<std::string> out;
    if (target.empty() || lines.empty())
      return out;
    const std::string ref = batch_ref.empty() ? std::string("ml1") : std::string(batch_ref);
    out.push_back("BATCH +" + ref + " draft/multiline " + std::string(target) + "\r\n");
    for (const auto &line : lines) {
      message m;
      m.tags.insert_or_assign("batch", ref);
      m.command = "PRIVMSG";
      m.params = {std::string(target), line};
      out.push_back(serialize_line(m));
    }
    out.push_back("BATCH -" + ref + "\r\n");
    return out;
  }

  // Feed one incoming IRC line; returns any immediate protocol replies (PONG, CAP REQ, SASL, JOIN).
  [[nodiscard]] std::vector<std::string> on_line(std::string_view raw_line,
                                                 core::chat_store &store) {
    std::vector<std::string> replies;
    const auto parsed = parse_line(raw_line);
    if (!parsed)
      return replies;
    const message &m = *parsed;

    if (m.command == "PING") {
      replies.push_back("PONG :" + std::string(m.param(0, "keepalive")) + "\r\n");
      return replies;
    }

    if (m.command == "CAP") {
      handle_cap(m, replies);
      return replies;
    }

    // Track IRCv3 labeled-response acknowledgements on standalone lines or ACK.
    if (const std::string_view lbl = m.tag("label"); !lbl.empty()) {
      if (auto it = pending_labels_.find(std::string(lbl)); it != pending_labels_.end()) {
        resolved_labels_.insert_or_assign(it->first, it->second);
        pending_labels_.erase(it);
        ++labeled_responses_matched_;
      }
      if (m.command == "ACK")
        return replies;
    }

    if (m.command == "AUTHENTICATE") {
      if (cfg_.sasl == sasl_mechanism::scram_sha_256) {
        const std::string_view payload = m.param(0);
        if (payload == "+" && scram_.step() == 0) {
          const std::string user = cfg_.sasl_account.empty() ? cfg_.nick : cfg_.sasl_account;
          const std::string nonce =
              cfg_.scram_client_nonce.empty() ? "pchat_scram_26" : cfg_.scram_client_nonce;
          const std::string cfirst = scram_.start(user, cfg_.sasl_password, nonce);
          for (auto &line : build_sasl_authenticate_lines(cfirst))
            replies.push_back(std::move(line));
        } else if (scram_.step() == 1 && !payload.empty() && payload != "+") {
          const auto dec = crypto::base64_decode(payload);
          if (!dec) {
            replies.push_back("AUTHENTICATE *\r\n");
            return replies;
          }
          const std::string sf(reinterpret_cast<const char *>(dec->data()), dec->size());
          const auto cfinal = scram_.process_server_first(sf);
          if (!cfinal) {
            replies.push_back("AUTHENTICATE *\r\n");
            return replies;
          }
          for (auto &line : build_sasl_authenticate_lines(*cfinal))
            replies.push_back(std::move(line));
        } else if (scram_.step() == 2 && !payload.empty() && payload != "+") {
          const auto dec = crypto::base64_decode(payload);
          if (!dec) {
            replies.push_back("AUTHENTICATE *\r\n");
            return replies;
          }
          const std::string sfin(reinterpret_cast<const char *>(dec->data()), dec->size());
          if (scram_.verify_server_final(sfin))
            replies.push_back("AUTHENTICATE +\r\n");
          else
            replies.push_back("AUTHENTICATE *\r\n");
        }
        return replies;
      }
      if (m.param(0) == "+") {
        if (cfg_.sasl == sasl_mechanism::external) {
          replies.push_back("AUTHENTICATE +\r\n");
        } else if (cfg_.sasl == sasl_mechanism::plain) {
          const std::string user = cfg_.sasl_account.empty() ? cfg_.nick : cfg_.sasl_account;
          for (auto &line : build_sasl_plain_lines(user, user, cfg_.sasl_password))
            replies.push_back(std::move(line));
        }
      }
      return replies;
    }

    // RPL_ISUPPORT (005): parse MONITOR=<limit> and PREFIX=(...)<sigils>
    if (m.command == "005") {
      for (std::size_t i = 1; i + 1 < m.params.size(); ++i) {
        const std::string_view tok = m.params[i];
        if (tok.starts_with("MONITOR=")) {
          std::uint32_t lim = 0;
          const auto v = tok.substr(8);
          auto [ptr, ec] = std::from_chars(v.data(), v.data() + v.size(), lim);
          if (ec == std::errc{})
            isupport_monitor_limit_ = lim;
        } else if (tok.starts_with("PREFIX=")) {
          const std::size_t rp = tok.find(')');
          if (rp != std::string_view::npos && rp + 1 < tok.size())
            prefix_sigils_ = std::string(tok.substr(rp + 1));
        }
      }
      return replies;
    }

    // Soju bouncer network update (`BOUNCER NETWORK <netid> <attrs>`).
    if (m.command == "BOUNCER" && m.params.size() >= 2 && m.params[0] == "NETWORK") {
      const std::string netid = m.params[1];
      const std::string_view attrs = m.params.size() >= 3 ? std::string_view(m.params[2]) : std::string_view{};
      if (attrs == "*") {
        bouncer_networks_.erase(netid);
      } else {
        bouncer_networks_.insert_or_assign(netid, parse_soju_network_attrs(netid, attrs));
      }
      return replies;
    }

    // IRCv3 MONITOR replies: 730 (online), 731 (offline), 732 (list)
    if ((m.command == "730" || m.command == "731" || m.command == "732") && m.params.size() >= 2) {
      const std::string_view csv = m.params.back();
      std::size_t pos = 0;
      while (pos < csv.size()) {
        const std::size_t comma = csv.find(',', pos);
        const std::string_view item =
            comma == std::string_view::npos ? csv.substr(pos) : csv.substr(pos, comma - pos);
        pos = comma == std::string_view::npos ? csv.size() : comma + 1;
        if (item.empty())
          continue;
        const std::size_t bang = item.find('!');
        const std::string nick(bang == std::string_view::npos ? item : item.substr(0, bang));
        if (m.command == "730") {
          monitored_online_.insert(nick);
          monitored_offline_.erase(nick);
          monitored_nicks_.insert(nick);
        } else if (m.command == "731") {
          monitored_offline_.insert(nick);
          monitored_online_.erase(nick);
          monitored_nicks_.insert(nick);
        } else {
          monitored_nicks_.insert(nick);
        }
      }
      return replies;
    }

    // SASL completion (903 = success, 904/905/906 = failure -> finish CAP END)
    if (m.command == "903" || m.command == "904" || m.command == "905" || m.command == "906") {
      sasl_authenticated_ = (m.command == "903");
      if (!cap_ended_) {
        cap_ended_ = true;
        replies.push_back("CAP END\r\n");
      }
      return replies;
    }

    // RPL_WELCOME (001)
    if (m.command == "001") {
      registered_ = true;
      for (const auto &ch : cfg_.auto_join_channels) {
        replies.push_back("JOIN " + ch + "\r\n");
        if (enabled_caps_.contains("draft/chathistory") || enabled_caps_.contains("chathistory"))
          replies.push_back(build_chathistory_latest(ch, 50));
      }
      return replies;
    }

    // BATCH +ref type [params...] / BATCH -ref
    if (m.command == "BATCH" && !m.params.empty()) {
      const std::string_view ref = m.params[0];
      if (ref.starts_with('+') && m.params.size() >= 2) {
        active_batch b;
        b.ref = std::string(ref.substr(1));
        b.type = m.params[1];
        if (m.params.size() >= 3)
          b.target = m.params[2];
        batches_.insert_or_assign(b.ref, std::move(b));
      } else if (ref.starts_with('-')) {
        const std::string key(ref.substr(1));
        if (auto it = batches_.find(key); it != batches_.end()) {
          flush_batch(it->second, store);
          batches_.erase(it);
        }
      }
      return replies;
    }

    // If message belongs to an open batch, buffer it until BATCH -ref.
    if (const std::string_view bref = m.tag("batch"); !bref.empty()) {
      if (auto it = batches_.find(std::string(bref)); it != batches_.end()) {
        it->second.messages.push_back(m);
        return replies;
      }
    }

    ingest_message(m, store);
    return replies;
  }

  [[nodiscard]] bool is_registered() const noexcept { return registered_; }
  [[nodiscard]] bool is_sasl_authenticated() const noexcept { return sasl_authenticated_; }
  [[nodiscard]] bool is_scram_verified() const noexcept { return scram_.is_verified(); }
  [[nodiscard]] const std::set<std::string> &enabled_caps() const noexcept { return enabled_caps_; }
  [[nodiscard]] const sts_policy &discovered_sts() const noexcept { return sts_; }
  [[nodiscard]] const std::map<std::string, soju_network_info, std::less<>> &bouncer_networks()
      const noexcept {
    return bouncer_networks_;
  }
  [[nodiscard]] const std::vector<chathistory_target_entry> &chathistory_targets() const noexcept {
    return chathistory_targets_;
  }
  [[nodiscard]] const std::map<std::string, irc_member_state, std::less<>> &members()
      const noexcept {
    return members_;
  }
  [[nodiscard]] const std::map<std::string, std::map<std::string, std::string, std::less<>>,
                               std::less<>> &
  channel_members() const noexcept {
    return channel_members_;
  }
  [[nodiscard]] const std::set<std::string, std::less<>> &monitored_online() const noexcept {
    return monitored_online_;
  }
  [[nodiscard]] const std::set<std::string, std::less<>> &monitored_offline() const noexcept {
    return monitored_offline_;
  }
  [[nodiscard]] std::uint32_t isupport_monitor_limit() const noexcept {
    return isupport_monitor_limit_;
  }
  [[nodiscard]] std::uint64_t labeled_responses_matched() const noexcept {
    return labeled_responses_matched_;
  }
  [[nodiscard]] std::uint64_t redacted_count() const noexcept { return redacted_count_; }
  [[nodiscard]] std::uint64_t edited_count() const noexcept { return edited_count_; }
  [[nodiscard]] std::uint64_t netjoin_batches_collapsed() const noexcept {
    return netjoin_batches_collapsed_;
  }
  [[nodiscard]] std::uint64_t netsplit_batches_collapsed() const noexcept {
    return netsplit_batches_collapsed_;
  }

 private:
  struct active_batch {
    std::string ref;
    std::string type;  // chathistory, draft/multiline, netjoin, netsplit, labeled-response, ...
    std::string target;
    std::vector<message> messages;
  };

  irc_config cfg_;
  scram_sha256_client scram_;
  std::map<std::string, std::string> advertised_caps_;
  std::set<std::string> enabled_caps_;
  std::map<std::string, active_batch> batches_;
  std::map<std::string, soju_network_info, std::less<>> bouncer_networks_;
  std::vector<chathistory_target_entry> chathistory_targets_;
  std::map<std::string, irc_member_state, std::less<>> members_;
  std::map<std::string, std::map<std::string, std::string, std::less<>>, std::less<>>
      channel_members_;
  std::set<std::string, std::less<>> monitored_nicks_;
  std::set<std::string, std::less<>> monitored_online_;
  std::set<std::string, std::less<>> monitored_offline_;
  std::map<std::string, std::string, std::less<>> pending_labels_;
  std::map<std::string, std::string, std::less<>> resolved_labels_;
  std::string prefix_sigils_ = "~&@%+";
  std::uint32_t isupport_monitor_limit_ = 0;
  std::uint64_t labeled_responses_matched_ = 0;
  std::uint64_t redacted_count_ = 0;
  std::uint64_t edited_count_ = 0;
  std::uint64_t netjoin_batches_collapsed_ = 0;
  std::uint64_t netsplit_batches_collapsed_ = 0;
  sts_policy sts_{};
  bool cap_ended_ = false;
  bool registered_ = false;
  bool sasl_authenticated_ = false;
  std::uint64_t next_seq_ = 1;

  void handle_cap(const message &m, std::vector<std::string> &replies) {
    const std::string_view sub = m.param(1);
    if (sub == "LS") {
      const bool more = (m.param(2) == "*");
      const std::string_view list = more ? m.param(3) : m.param(2);
      std::size_t pos = 0;
      while (pos < list.size()) {
        const std::size_t sp = list.find(' ', pos);
        const std::string_view tok =
            sp == std::string_view::npos ? list.substr(pos) : list.substr(pos, sp - pos);
        pos = sp == std::string_view::npos ? list.size() : sp + 1;
        if (tok.empty())
          continue;
        const std::size_t eq = tok.find('=');
        const std::string name(eq == std::string_view::npos ? tok : tok.substr(0, eq));
        const std::string val(eq == std::string_view::npos ? std::string_view{} : tok.substr(eq + 1));
        advertised_caps_.insert_or_assign(name, val);
        if (name == "sts")
          sts_ = parse_sts_value(val);
      }
      if (!more) {
        std::string req;
        for (const std::string_view cap : desired_ircv3_caps()) {
          if (advertised_caps_.contains(std::string(cap))) {
            if (!req.empty())
              req.push_back(' ');
            req += cap;
          }
        }
        if (!req.empty()) {
          replies.push_back("CAP REQ :" + req + "\r\n");
        } else if (!cap_ended_) {
          cap_ended_ = true;
          replies.push_back("CAP END\r\n");
        }
      }
    } else if (sub == "ACK") {
      const std::string_view list = m.param(2);
      std::size_t pos = 0;
      while (pos < list.size()) {
        const std::size_t sp = list.find(' ', pos);
        const std::string_view tok =
            sp == std::string_view::npos ? list.substr(pos) : list.substr(pos, sp - pos);
        pos = sp == std::string_view::npos ? list.size() : sp + 1;
        if (!tok.empty())
          enabled_caps_.insert(std::string(tok));
      }
      if (enabled_caps_.contains("sasl") && cfg_.sasl != sasl_mechanism::none) {
        std::string mech = "PLAIN";
        if (cfg_.sasl == sasl_mechanism::external)
          mech = "EXTERNAL";
        else if (cfg_.sasl == sasl_mechanism::scram_sha_256)
          mech = "SCRAM-SHA-256";
        replies.push_back("AUTHENTICATE " + mech + "\r\n");
      } else if (!cap_ended_) {
        cap_ended_ = true;
        replies.push_back("CAP END\r\n");
      }
    } else if (sub == "NEW") {
      // cap-notify: dynamically advertised capabilities
      const std::string_view list = m.param(2);
      std::string req;
      std::size_t pos = 0;
      while (pos < list.size()) {
        const std::size_t sp = list.find(' ', pos);
        const std::string_view tok =
            sp == std::string_view::npos ? list.substr(pos) : list.substr(pos, sp - pos);
        pos = sp == std::string_view::npos ? list.size() : sp + 1;
        if (tok.empty())
          continue;
        const std::size_t eq = tok.find('=');
        const std::string name(eq == std::string_view::npos ? tok : tok.substr(0, eq));
        const std::string val(eq == std::string_view::npos ? std::string_view{} : tok.substr(eq + 1));
        advertised_caps_.insert_or_assign(name, val);
        for (const std::string_view cap : desired_ircv3_caps()) {
          if (cap == name && !enabled_caps_.contains(name)) {
            if (!req.empty())
              req.push_back(' ');
            req += name;
          }
        }
      }
      if (!req.empty())
        replies.push_back("CAP REQ :" + req + "\r\n");
    } else if (sub == "DEL") {
      const std::string_view list = m.param(2);
      std::size_t pos = 0;
      while (pos < list.size()) {
        const std::size_t sp = list.find(' ', pos);
        const std::string_view tok =
            sp == std::string_view::npos ? list.substr(pos) : list.substr(pos, sp - pos);
        pos = sp == std::string_view::npos ? list.size() : sp + 1;
        if (!tok.empty())
          enabled_caps_.erase(std::string(tok));
      }
    } else if (sub == "NAK" && !cap_ended_) {
      cap_ended_ = true;
      replies.push_back("CAP END\r\n");
    }
  }

  core::room_summary &ensure_room(core::chat_store &store, const std::string &target) {
    const std::string room_id = "irc:" + cfg_.server_host + "/" + target;
    if (auto *r = store.find_room(room_id))
      return *r;
    core::room_summary created;
    created.id = core::room_id{room_id};
    created.account = cfg_.account;
    created.protocol = core::protocol_kind::irc;
    created.kind = (!target.empty() && (target[0] == '#' || target[0] == '&'))
                       ? core::room_kind::irc_channel
                       : core::room_kind::direct;
    created.name = target;
    store.rooms.push_back(std::move(created));
    return *store.find_room(room_id);
  }

  void flush_batch(const active_batch &b, core::chat_store &store) {
    if (b.type == "draft/multiline" && !b.messages.empty()) {
      message combined = b.messages.front();
      std::string full_body;
      for (std::size_t i = 0; i < b.messages.size(); ++i) {
        if (i > 0 && !b.messages[i].tags.contains("draft/multiline-concat"))
          full_body.push_back('\n');
        full_body += std::string(b.messages[i].param(1));
      }
      if (combined.params.size() >= 2)
        combined.params[1] = std::move(full_body);
      ingest_message(combined, store);
      return;
    }
    if (b.type == "draft/chathistory-targets" || b.type == "chathistory-targets") {
      for (const auto &m : b.messages) {
        if (m.command == "CHATHISTORY" && m.params.size() >= 3 && m.params[0] == "TARGETS") {
          chathistory_targets_.push_back({m.params[1], m.params[2]});
        }
      }
      return;
    }
    if ((b.type == "netjoin" || b.type == "netsplit") && !b.messages.empty()) {
      const bool is_split = (b.type == "netsplit");
      if (is_split)
        ++netsplit_batches_collapsed_;
      else
        ++netjoin_batches_collapsed_;

      std::string room_target =
          (!b.target.empty() && (b.target[0] == '#' || b.target[0] == '&')) ? b.target
                                                                            : std::string{};
      std::vector<std::string> nicks;
      for (const auto &m : b.messages) {
        if (!m.source.nick_or_server.empty())
          nicks.push_back(m.source.nick_or_server);
        if (room_target.empty() && m.command == "JOIN" && !m.params.empty())
          room_target = m.params[0];
      }
      if (room_target.empty())
        room_target = "#server";
      auto &room = ensure_room(store, room_target);
      std::string summary =
          std::string(is_split ? "[netsplit] " : "[netjoin] ") + std::to_string(nicks.size()) +
          (is_split ? " user(s) split (" : " user(s) rejoined (");
      for (std::size_t i = 0; i < std::min<std::size_t>(nicks.size(), 4); ++i) {
        if (i > 0)
          summary += ", ";
        summary += nicks[i];
      }
      if (nicks.size() > 4)
        summary += ", +" + std::to_string(nicks.size() - 4) + " more";
      summary += ")";
      core::timeline_event ev;
      ev.id = core::event_id{"irc-batch-" + b.ref + "-" + std::to_string(next_seq_++)};
      ev.room = room.id;
      ev.sender = core::user_id{"server"};
      ev.sender_display_name = "server";
      ev.kind = core::message_kind::state;
      ev.body = std::move(summary);
      ev.delivery = core::delivery_state::synced;
      store.append_event(std::move(ev));
      return;
    }
    for (const auto &m : b.messages)
      ingest_message(m, store);
  }

  void ingest_message(const message &m, core::chat_store &store) {
    // IRCv3 draft/message-redaction (`REDACT <target> <msgid> [:<reason>]`).
    if (m.command == "REDACT" && m.params.size() >= 2) {
      const std::string target = m.params[0];
      const std::string msgid = m.params[1];
      const std::string reason = m.params.size() >= 3 ? m.params[2] : std::string{};
      auto &room = ensure_room(store, target);
      if (auto it = store.timelines.find(room.id.value); it != store.timelines.end()) {
        for (auto &ev : it->second) {
          if (ev.id.value == msgid) {
            ev.kind = core::message_kind::redacted;
            ev.body = reason.empty() ? "[Redacted]" : ("[Redacted: " + reason + "]");
            ++redacted_count_;
            break;
          }
        }
      }
      return;
    }

    // IRCv3 RPL_NAMREPLY (353) with multi-prefix (~&@%+).
    if (m.command == "353" && m.params.size() >= 4) {
      const std::string chan = m.params[2];
      const std::string_view names = m.params[3];
      auto &cmap = channel_members_[chan];
      std::size_t pos = 0;
      while (pos < names.size()) {
        const std::size_t sp = names.find(' ', pos);
        const std::string_view tok =
            sp == std::string_view::npos ? names.substr(pos) : names.substr(pos, sp - pos);
        pos = sp == std::string_view::npos ? names.size() : sp + 1;
        if (tok.empty())
          continue;
        const auto mp = extract_multi_prefix(tok, prefix_sigils_);
        if (!mp.nick.empty()) {
          cmap.insert_or_assign(mp.nick, mp.prefixes);
          auto &st = members_[mp.nick];
          st.nick = mp.nick;
          st.mode_prefixes = mp.prefixes;
        }
      }
      return;
    }

    // IRCv3 extended-join (`JOIN #chan account :realname`) or standard JOIN.
    if (m.command == "JOIN" && !m.params.empty() && !m.source.nick_or_server.empty()) {
      const std::string chan = m.params[0];
      const std::string nick = m.source.nick_or_server;
      auto &st = members_[nick];
      st.nick = nick;
      if (!m.source.user.empty())
        st.user = m.source.user;
      if (!m.source.host.empty())
        st.host = m.source.host;
      if (m.params.size() >= 2)
        st.account = (m.params[1] == "*") ? std::string{} : m.params[1];
      if (m.params.size() >= 3)
        st.realname = m.params[2];
      channel_members_[chan].try_emplace(nick, st.mode_prefixes);
      (void)ensure_room(store, chan);
      return;
    }

    // IRCv3 account-notify (`:nick!u@h ACCOUNT <acct|*>`)
    if (m.command == "ACCOUNT" && !m.params.empty() && !m.source.nick_or_server.empty()) {
      auto &st = members_[m.source.nick_or_server];
      st.nick = m.source.nick_or_server;
      st.account = (m.params[0] == "*") ? std::string{} : m.params[0];
      return;
    }

    // IRCv3 away-notify (`:nick!u@h AWAY [:reason]`)
    if (m.command == "AWAY" && !m.source.nick_or_server.empty()) {
      auto &st = members_[m.source.nick_or_server];
      st.nick = m.source.nick_or_server;
      if (m.params.empty() || m.params[0].empty()) {
        st.away = false;
        st.away_reason.clear();
      } else {
        st.away = true;
        st.away_reason = m.params[0];
      }
      return;
    }

    // IRCv3 chghost (`:nick!u@h CHGHOST <newuser> <newhost>`)
    if (m.command == "CHGHOST" && m.params.size() >= 2 && !m.source.nick_or_server.empty()) {
      auto &st = members_[m.source.nick_or_server];
      st.nick = m.source.nick_or_server;
      st.user = m.params[0];
      st.host = m.params[1];
      return;
    }

    // IRCv3 setname (`:nick!u@h SETNAME :<newrealname>`)
    if (m.command == "SETNAME" && !m.params.empty() && !m.source.nick_or_server.empty()) {
      auto &st = members_[m.source.nick_or_server];
      st.nick = m.source.nick_or_server;
      st.realname = m.params[0];
      return;
    }
    if (m.command == "TOPIC" || m.command == "332") {
      const std::string target(m.command == "332" ? m.param(1) : m.param(0));
      const std::string topic(m.command == "332" ? m.param(2) : m.param(1));
      if (!target.empty())
        ensure_room(store, target).topic_plain = topic;
      return;
    }
    if (m.command == "MARKREAD" && !m.params.empty()) {
      ensure_room(store, m.params[0]).unread_count = 0;
      return;
    }
    if (m.command == "TAGMSG" && !m.params.empty()) {
      auto &room = ensure_room(store, m.params[0]);
      const std::string_view typing = m.tag("+draft/typing");
      if (typing == "active") {
        if (std::ranges::find(room.typing_users, m.source.nick_or_server) ==
            room.typing_users.end()) {
          room.typing_users.push_back(m.source.nick_or_server);
        }
      } else if (typing == "done") {
        std::erase(room.typing_users, m.source.nick_or_server);
      }
      const std::string_view react = m.tag("+draft/react");
      const std::string_view reply_id = m.tag("+draft/reply");
      if (!react.empty() && !reply_id.empty()) {
        if (auto it = store.timelines.find(room.id.value); it != store.timelines.end()) {
          for (auto &ev : it->second) {
            if (ev.id.value == reply_id) {
              ev.reactions.push_back(
                  {std::string(react), {core::user_id{m.source.nick_or_server}},
                   m.source.nick_or_server == cfg_.nick});
              break;
            }
          }
        }
      }
      return;
    }
    if ((m.command == "PRIVMSG" || m.command == "NOTICE") && m.params.size() >= 2) {
      const std::string target =
          m.params[0] == cfg_.nick ? m.source.nick_or_server : m.params[0];
      auto &room = ensure_room(store, target);

      // IRCv3 draft/message-edit (`+draft/edit=<orig_msgid>` or `draft/edit=<orig_msgid>`).
      const std::string_view edit_id =
          !m.tag("+draft/edit").empty() ? m.tag("+draft/edit") : m.tag("draft/edit");
      if (!edit_id.empty()) {
        if (auto it = store.timelines.find(room.id.value); it != store.timelines.end()) {
          for (auto &ev : it->second) {
            if (ev.id.value == edit_id) {
              const std::string_view rev_id = m.tag("msgid");
              ev.edit_history.push_back(
                  {core::event_id{rev_id.empty() ? ("irc-edit-" + std::to_string(next_seq_++))
                                                 : std::string(rev_id)},
                   ev.body, parse_iso8601_ms(m.tag("time"))});
              ev.body = m.params[1];
              ++edited_count_;
              return;
            }
          }
        }
      }

      core::timeline_event ev;
      const std::string_view msgid = m.tag("msgid");
      ev.id = core::event_id{msgid.empty() ? ("irc-" + std::to_string(next_seq_++))
                                           : std::string(msgid)};
      ev.room = room.id;
      ev.sender = core::user_id{m.source.nick_or_server};
      ev.sender_display_name = m.source.nick_or_server;
      ev.outgoing = (m.source.nick_or_server == cfg_.nick);
      ev.origin_server_ts = parse_iso8601_ms(m.tag("time"));
      ev.delivery = core::delivery_state::synced;

      std::string body = m.params[1];
      if (body.size() >= 9 && body.starts_with("\x01" "ACTION ") && body.back() == '\x01') {
        ev.kind = core::message_kind::emote;
        body = body.substr(8, body.size() - 9);
      } else if (m.command == "NOTICE") {
        ev.kind = core::message_kind::notice;
      } else {
        ev.kind = core::message_kind::text;
      }
      ev.body = std::move(body);
      if (const std::string_view rep = m.tag("+draft/reply"); !rep.empty())
        ev.reply_to = core::event_id{std::string(rep)};
      store.append_event(std::move(ev));
    }
  }
};

// ---------------------------------------------------------------------------
// Milestone 148: 25-Spec IRCv3 Deep Parity Registry & JSON Report
// ---------------------------------------------------------------------------

struct ircv3_spec_entry {
  std::string_view id;
  std::string_view category;
  std::string_view summary;
};

inline constexpr std::array<ircv3_spec_entry, 25> kImplementedIrcV3Specs = {{
    {"CAP-302", "Core", "Multi-line CAP LS 302 capability negotiation"},
    {"cap-notify", "Core", "Dynamic CAP NEW / CAP DEL capability updates"},
    {"sasl-3.2", "Auth", "IRCv3 SASL 3.1/3.2 400-byte Base64 chunking"},
    {"SASL-PLAIN", "Auth", "SASL PLAIN authentication"},
    {"SASL-EXTERNAL", "Auth", "SASL EXTERNAL TLS client-cert authentication"},
    {"SASL-SCRAM-SHA-256", "Auth", "Pure C++26 RFC 5802/7677 SCRAM-SHA-256"},
    {"sts", "Transport", "Strict Transport Security policy upgrade"},
    {"message-tags", "Messaging", "IRCv3 tag escaping/unescaping & TAGMSG"},
    {"server-time", "Messaging", "ISO-8601 UTC millisecond message timestamps"},
    {"msgid", "Messaging", "Unique server-assigned message identifiers"},
    {"echo-message", "Messaging", "Outbound message echo correlation"},
    {"labeled-response", "Messaging", "Client @label request/ACK/batch matching"},
    {"batch", "Batches", "IRCv3 BATCH framing & buffering"},
    {"draft/chathistory", "History", "CHATHISTORY LATEST/BEFORE/AFTER/BETWEEN/AROUND/TARGETS"},
    {"draft/multiline", "Batches", "Multi-line PRIVMSG batch assembly & emission"},
    {"netjoin-netsplit", "Batches", "Collapsed netjoin/netsplit state summaries"},
    {"draft/message-redaction", "Messaging", "REDACT wire builder & timeline redaction"},
    {"draft/message-edit", "Messaging", "+draft/edit revision history preservation"},
    {"draft/reply", "Messaging", "Message reply tagging & relation linking"},
    {"draft/react", "Messaging", "TAGMSG emoji reaction aggregation"},
    {"draft/typing", "Presence", "+draft/typing active/done notifications"},
    {"draft/read-marker", "Sync", "MARKREAD unread cursor synchronization"},
    {"soju.im/bouncer-networks", "Bouncer", "Soju LISTNETWORKS/ADDNETWORK/DELNETWORK"},
    {"MONITOR", "Presence", "IRCv3 MONITOR +/-/L/S/C & 730/731/732 buddy tracker"},
    {"presence-membership-v3", "Presence", "extended-join, account-notify, away-notify, chghost, setname, multi-prefix"},
}};

[[nodiscard]] inline std::string serialize_ircv3_parity_json(const ircv3_session *sess = nullptr) {
  json::object root;
  root.insert_or_assign("implemented_count",
                        json::value(static_cast<std::int64_t>(kImplementedIrcV3Specs.size())));
  root.insert_or_assign("sasl_scram_sha256", json::value(true));
  if (sess != nullptr) {
    root.insert_or_assign("registered", json::value(sess->is_registered()));
    root.insert_or_assign("sasl_authenticated", json::value(sess->is_sasl_authenticated()));
    root.insert_or_assign("scram_verified", json::value(sess->is_scram_verified()));
    root.insert_or_assign("enabled_caps",
                          json::value(static_cast<std::int64_t>(sess->enabled_caps().size())));
    root.insert_or_assign("bouncer_networks",
                          json::value(static_cast<std::int64_t>(sess->bouncer_networks().size())));
    root.insert_or_assign("monitored_online",
                          json::value(static_cast<std::int64_t>(sess->monitored_online().size())));
    root.insert_or_assign("labeled_responses_matched",
                          json::value(static_cast<std::int64_t>(sess->labeled_responses_matched())));
    root.insert_or_assign("redacted_count",
                          json::value(static_cast<std::int64_t>(sess->redacted_count())));
    root.insert_or_assign("edited_count",
                          json::value(static_cast<std::int64_t>(sess->edited_count())));
    root.insert_or_assign("netjoin_batches_collapsed",
                          json::value(static_cast<std::int64_t>(sess->netjoin_batches_collapsed())));
    root.insert_or_assign("netsplit_batches_collapsed",
                          json::value(static_cast<std::int64_t>(sess->netsplit_batches_collapsed())));
  }
  json::array arr;
  for (const auto &s : kImplementedIrcV3Specs) {
    json::object o;
    o.insert_or_assign("id", json::value(std::string(s.id)));
    o.insert_or_assign("category", json::value(std::string(s.category)));
    o.insert_or_assign("summary", json::value(std::string(s.summary)));
    arr.emplace_back(std::move(o));
  }
  root.insert_or_assign("specs", json::value(std::move(arr)));
  return json::dump_canonical(json::value(std::move(root)));
}

}  // namespace pchat::proto::irc
