// SPDX-License-Identifier: AGPL-3.0-only
// pchat.proto.irc.client -- Pure C++26 IRCv3 client state machine:
// CAP 302 negotiation, SASL PLAIN/EXTERNAL, STS policy parsing, batch &
// chathistory/multiline assembly, server-time, draft/reply, draft/react,
// draft/typing, draft/read-marker, and Soju/ZNC bouncer helpers.
export module pchat.proto.irc.client;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.proto.irc;

export namespace pchat::proto::irc {

enum class sasl_mechanism : std::uint8_t {
  none = 0,
  plain = 1,
  external = 2,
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

    if (m.command == "AUTHENTICATE") {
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
        if (enabled_caps_.contains("draft/chathistory"))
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
  [[nodiscard]] const std::set<std::string> &enabled_caps() const noexcept { return enabled_caps_; }
  [[nodiscard]] const sts_policy &discovered_sts() const noexcept { return sts_; }

 private:
  struct active_batch {
    std::string ref;
    std::string type;  // chathistory, draft/multiline, netjoin, ...
    std::string target;
    std::vector<message> messages;
  };

  irc_config cfg_;
  std::map<std::string, std::string> advertised_caps_;
  std::set<std::string> enabled_caps_;
  std::map<std::string, active_batch> batches_;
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
        replies.push_back(std::string("AUTHENTICATE ") +
                          (cfg_.sasl == sasl_mechanism::external ? "EXTERNAL\r\n" : "PLAIN\r\n"));
      } else if (!cap_ended_) {
        cap_ended_ = true;
        replies.push_back("CAP END\r\n");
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
    for (const auto &m : b.messages)
      ingest_message(m, store);
  }

  void ingest_message(const message &m, core::chat_store &store) {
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

}  // namespace pchat::proto::irc
