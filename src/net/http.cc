// SPDX-License-Identifier: AGPL-3.0-only
// pchat.net.http -- Pure C++26 sans-I/O HTTP/1.1 encoder, response/chunked
// decoder, incremental SSE (text/event-stream) parser, and backoff policy.
export module pchat.net.http;

import std;
import pchat.net.url;

export namespace pchat::net {

struct http_request {
  std::string method = "GET";
  std::string url;
  std::vector<std::pair<std::string, std::string>> headers;
  std::string body;
  std::int32_t timeout_ms = 30'000;
};

struct http_response {
  int status = 0;
  std::string reason;
  std::map<std::string, std::string, std::less<>> headers_lower;
  std::string body;
  std::string error;

  [[nodiscard]] bool ok() const noexcept { return error.empty() && status >= 200 && status < 300; }

  [[nodiscard]] std::string_view header(std::string_view lower_name) const noexcept {
    auto it = headers_lower.find(lower_name);
    return it == headers_lower.end() ? std::string_view{} : std::string_view(it->second);
  }
};

[[nodiscard]] inline std::string ascii_lower(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) {
    const unsigned char u = static_cast<unsigned char>(c);
    out.push_back((u >= 'A' && u <= 'Z') ? static_cast<char>(u - 'A' + 'a') : c);
  }
  return out;
}

[[nodiscard]] inline std::string trim_ws(std::string_view s) {
  const auto first = s.find_first_not_of(" \t\r\n");
  if (first == std::string_view::npos)
    return {};
  const auto last = s.find_last_not_of(" \t\r\n");
  return std::string(s.substr(first, last - first + 1));
}

[[nodiscard]] inline std::string encode_http1_request(const http_request &req,
                                                      const parsed_url &u) {
  std::string out;
  out.reserve(256 + req.body.size());
  out += req.method;
  out.push_back(' ');
  out += u.request_target();
  out += " HTTP/1.1\r\n";

  bool has_host = false;
  bool has_ua = false;
  bool has_len = false;
  bool has_conn = false;
  for (const auto &[k, v] : req.headers) {
    const std::string lk = ascii_lower(k);
    if (lk == "host")
      has_host = true;
    else if (lk == "user-agent")
      has_ua = true;
    else if (lk == "content-length")
      has_len = true;
    else if (lk == "connection")
      has_conn = true;
  }
  if (!has_host)
    out += "Host: " + u.host_header() + "\r\n";
  if (!has_ua)
    out += "User-Agent: ProgressiveChat/0.1\r\n";
  if (!has_conn)
    out += "Connection: close\r\n";
  for (const auto &[k, v] : req.headers)
    out += k + ": " + v + "\r\n";
  if (!req.body.empty() && !has_len)
    out += "Content-Length: " + std::to_string(req.body.size()) + "\r\n";
  out += "\r\n";
  out += req.body;
  return out;
}

[[nodiscard]] inline std::optional<std::string> decode_chunked_body(std::string_view raw) {
  std::string out;
  std::size_t pos = 0;
  while (pos < raw.size()) {
    const std::size_t crlf = raw.find("\r\n", pos);
    if (crlf == std::string_view::npos)
      return std::nullopt;
    std::string_view size_str = raw.substr(pos, crlf - pos);
    if (const std::size_t semi = size_str.find(';'); semi != std::string_view::npos)
      size_str = size_str.substr(0, semi);
    std::size_t chunk_len = 0;
    auto [ptr, ec] =
        std::from_chars(size_str.data(), size_str.data() + size_str.size(), chunk_len, 16);
    if (ec != std::errc{})
      return std::nullopt;
    pos = crlf + 2;
    if (chunk_len == 0)
      return out;
    if (pos + chunk_len + 2 > raw.size())
      return std::nullopt;
    out.append(raw.data() + pos, chunk_len);
    pos += chunk_len + 2;
  }
  return out;
}

[[nodiscard]] inline http_response parse_http1_response(std::string_view raw) {
  http_response resp;
  const std::size_t header_end = raw.find("\r\n\r\n");
  if (header_end == std::string_view::npos) {
    resp.error = "incomplete HTTP headers";
    return resp;
  }
  const std::string_view head = raw.substr(0, header_end);
  const std::string_view body_slice = raw.substr(header_end + 4);

  const std::size_t first_crlf = head.find("\r\n");
  const std::string_view status_line =
      first_crlf == std::string_view::npos ? head : head.substr(0, first_crlf);
  const std::size_t sp1 = status_line.find(' ');
  if (sp1 == std::string_view::npos) {
    resp.error = "malformed HTTP status line";
    return resp;
  }
  const std::string_view after_sp1 = status_line.substr(sp1 + 1);
  const std::size_t sp2 = after_sp1.find(' ');
  const std::string_view code_str =
      sp2 == std::string_view::npos ? after_sp1 : after_sp1.substr(0, sp2);
  auto [ptr, ec] = std::from_chars(code_str.data(), code_str.data() + code_str.size(), resp.status);
  if (ec != std::errc{}) {
    resp.error = "invalid HTTP status code";
    return resp;
  }
  if (sp2 != std::string_view::npos)
    resp.reason = std::string(after_sp1.substr(sp2 + 1));

  if (first_crlf != std::string_view::npos) {
    std::size_t pos = first_crlf + 2;
    while (pos < head.size()) {
      const std::size_t nl = head.find("\r\n", pos);
      const std::string_view line =
          nl == std::string_view::npos ? head.substr(pos) : head.substr(pos, nl - pos);
      pos = nl == std::string_view::npos ? head.size() : nl + 2;
      if (const std::size_t colon = line.find(':'); colon != std::string_view::npos) {
        resp.headers_lower.insert_or_assign(ascii_lower(trim_ws(line.substr(0, colon))),
                                            trim_ws(line.substr(colon + 1)));
      }
    }
  }

  if (ascii_lower(resp.header("transfer-encoding")).find("chunked") != std::string::npos) {
    if (auto decoded = decode_chunked_body(body_slice))
      resp.body = std::move(*decoded);
    else
      resp.error = "malformed chunked HTTP body";
  } else {
    resp.body = std::string(body_slice);
  }
  return resp;
}

// Incremental Server-Sent Events (SSE) parser for OpenAI / Anthropic / Gemini streaming.
struct sse_event {
  std::string event_type;
  std::string data;
  std::string id;
};

// Incremental HTTP/1.1 Transfer-Encoding: chunked decoder for live streaming.
class chunked_stream_decoder {
 public:
  [[nodiscard]] std::string feed(std::string_view input) {
    buf_.append(input);
    std::string out;
    while (!done_) {
      if (need_crlf_) {
        if (buf_.size() < 2)
          break;
        buf_.erase(0, 2);
        need_crlf_ = false;
      }
      if (remaining_ == 0) {
        const std::size_t crlf = buf_.find("\r\n");
        if (crlf == std::string::npos)
          break;
        std::string_view size_str(buf_.data(), crlf);
        if (const std::size_t semi = size_str.find(';'); semi != std::string_view::npos)
          size_str = size_str.substr(0, semi);
        std::size_t len = 0;
        auto [ptr, ec] =
            std::from_chars(size_str.data(), size_str.data() + size_str.size(), len, 16);
        buf_.erase(0, crlf + 2);
        if (ec != std::errc{}) {
          failed_ = true;
          done_ = true;
          break;
        }
        if (len == 0) {
          done_ = true;
          break;
        }
        remaining_ = len;
      }
      if (remaining_ > 0) {
        if (buf_.empty())
          break;
        const std::size_t take = std::min(remaining_, buf_.size());
        out.append(buf_.data(), take);
        buf_.erase(0, take);
        remaining_ -= take;
        if (remaining_ == 0)
          need_crlf_ = true;
      }
    }
    return out;
  }

  [[nodiscard]] bool done() const noexcept { return done_; }
  [[nodiscard]] bool failed() const noexcept { return failed_; }

 private:
  std::string buf_;
  std::size_t remaining_ = 0;
  bool need_crlf_ = false;
  bool done_ = false;
  bool failed_ = false;
};

// Streaming HTTP response receiver (avoids std::function in transport boundaries).
struct http_stream_sink {
  virtual ~http_stream_sink() = default;
  virtual bool on_headers(int status,
                          const std::map<std::string, std::string, std::less<>> &headers_lower) {
    (void)status;
    (void)headers_lower;
    return true;
  }
  virtual bool on_body_chunk(std::string_view chunk) = 0;
};

class sse_parser {
 public:
  [[nodiscard]] std::vector<sse_event> feed(std::string_view chunk) {
    buf_.append(chunk);
    std::vector<sse_event> emitted;
    for (;;) {
      const std::size_t nl = buf_.find('\n');
      if (nl == std::string::npos)
        break;
      std::string line = buf_.substr(0, nl);
      buf_.erase(0, nl + 1);
      if (!line.empty() && line.back() == '\r')
        line.pop_back();
      if (line.empty()) {
        if (has_data_) {
          emitted.push_back(std::move(current_));
          current_ = {};
          has_data_ = false;
        }
        continue;
      }
      if (line.front() == ':')
        continue;  // SSE comment/keepalive
      const std::size_t colon = line.find(':');
      const std::string_view field =
          colon == std::string::npos ? std::string_view(line) : std::string_view(line).substr(0, colon);
      std::string_view value =
          colon == std::string::npos ? std::string_view{} : std::string_view(line).substr(colon + 1);
      if (!value.empty() && value.front() == ' ')
        value.remove_prefix(1);
      if (field == "data") {
        if (has_data_)
          current_.data.push_back('\n');
        current_.data.append(value);
        has_data_ = true;
      } else if (field == "event") {
        current_.event_type = std::string(value);
      } else if (field == "id") {
        current_.id = std::string(value);
      }
    }
    return emitted;
  }

 private:
  std::string buf_;
  sse_event current_{};
  bool has_data_ = false;
};

// Bounded exponential backoff for HTTP 429 / 5xx and offline outbox retries.
[[nodiscard]] constexpr std::int64_t retry_backoff_ms(std::uint32_t attempt,
                                                      std::int64_t server_hint_ms = 0,
                                                      std::int64_t base_ms = 500,
                                                      std::int64_t max_ms = 60'000) noexcept {
  if (server_hint_ms > 0)
    return std::min(server_hint_ms, max_ms);
  const std::uint32_t shift = std::min<std::uint32_t>(attempt, 10u);
  return std::min<std::int64_t>(base_ms << shift, max_ms);
}

// ============================================================================
// M186: Pure C++26 Multi-Protocol Wire-Format Packet & Frame Dissector
//       (RFC 5389 STUN, RFC 3550 RTP v2, RFC 4960 SCTP, IRCv3, XMPP, Matrix)
// ============================================================================
namespace dissect {

struct dissected_frame {
  std::string protocol = "unknown";
  bool valid = false;
  std::string summary;
  std::vector<std::pair<std::string, std::string>> fields;
};

namespace detail {

[[nodiscard]] inline std::uint16_t rd_be16(std::span<const std::uint8_t> b, std::size_t o) noexcept {
  return static_cast<std::uint16_t>((static_cast<std::uint16_t>(b[o]) << 8) | b[o + 1u]);
}

[[nodiscard]] inline std::uint32_t rd_be32(std::span<const std::uint8_t> b, std::size_t o) noexcept {
  return (static_cast<std::uint32_t>(b[o]) << 24) | (static_cast<std::uint32_t>(b[o + 1u]) << 16) |
         (static_cast<std::uint32_t>(b[o + 2u]) << 8) | static_cast<std::uint32_t>(b[o + 3u]);
}

[[nodiscard]] inline std::string hex_slice(std::span<const std::uint8_t> b) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(b.size() * 2u);
  for (std::uint8_t x : b) {
    out.push_back(kHex[(x >> 4) & 0xFu]);
    out.push_back(kHex[x & 0xFu]);
  }
  return out;
}

[[nodiscard]] inline std::string extract_xml_attr(std::string_view xml, std::string_view attr) {
  const std::string pat1 = std::string(attr) + "='";
  const std::string pat2 = std::string(attr) + "=\"";
  for (const auto &pat : {pat1, pat2}) {
    if (const auto pos = xml.find(pat); pos != std::string_view::npos) {
      const char q = pat.back();
      const auto start = pos + pat.size();
      const auto end = xml.find(q, start);
      if (end != std::string_view::npos)
        return std::string(xml.substr(start, end - start));
    }
  }
  return {};
}

[[nodiscard]] inline std::string extract_json_str(std::string_view js, std::string_view key) {
  const std::string pat = "\"" + std::string(key) + "\"";
  const auto p = js.find(pat);
  if (p == std::string_view::npos)
    return {};
  const auto colon = js.find(':', p + pat.size());
  if (colon == std::string_view::npos)
    return {};
  const auto q1 = js.find('"', colon + 1u);
  if (q1 == std::string_view::npos)
    return {};
  const auto q2 = js.find('"', q1 + 1u);
  if (q2 == std::string_view::npos)
    return {};
  return std::string(js.substr(q1 + 1u, q2 - q1 - 1u));
}

[[nodiscard]] inline std::string esc_json(std::string_view sv) {
  std::string out;
  out.reserve(sv.size() + 4u);
  for (char c : sv) {
    if (c == '"' || c == '\\') {
      out.push_back('\\');
      out.push_back(c);
    } else if (c == '\n') {
      out += "\\n";
    } else if (c == '\r') {
      out += "\\r";
    } else {
      out.push_back(c);
    }
  }
  return out;
}

}  // namespace detail

[[nodiscard]] inline dissected_frame dissect_binary_packet(std::span<const std::uint8_t> bytes) {
  dissected_frame f;
  if (bytes.size() >= 20u && detail::rd_be32(bytes, 4u) == 0x2112A442u &&
      (bytes[0] & 0xC0u) == 0x00u) {
    f.protocol = "STUN-RFC5389";
    const std::uint16_t mtype = detail::rd_be16(bytes, 0u);
    const std::uint16_t mlen = detail::rd_be16(bytes, 2u);
    const std::string txid = detail::hex_slice(bytes.subspan(8u, 12u));
    std::string kind = "Unknown";
    if (mtype == 0x0001u)
      kind = "BindingRequest";
    else if (mtype == 0x0101u)
      kind = "BindingSuccessResponse";
    else if (mtype == 0x0111u)
      kind = "BindingErrorResponse";
    f.valid = (20u + mlen <= bytes.size());
    f.fields.emplace_back("msg_type", kind);
    f.fields.emplace_back("length", std::to_string(mlen));
    f.fields.emplace_back("magic_cookie", "0x2112A442");
    f.fields.emplace_back("txid", txid);
    f.summary = "STUN " + kind + " len=" + std::to_string(mlen) + " txid=" + txid.substr(0, 8);
    return f;
  }

  if (bytes.size() >= 12u && ((bytes[0] >> 6) & 0x03u) == 2u) {
    f.protocol = "RTP-RFC3550";
    const std::uint8_t cc = bytes[0] & 0x0Fu;
    const bool marker = (bytes[1] & 0x80u) != 0u;
    const std::uint8_t pt = bytes[1] & 0x7Fu;
    const std::uint16_t seq = detail::rd_be16(bytes, 2u);
    const std::uint32_t ts = detail::rd_be32(bytes, 4u);
    const std::uint32_t ssrc = detail::rd_be32(bytes, 8u);
    const std::size_t hdr_len = 12u + static_cast<std::size_t>(cc) * 4u;
    f.valid = (hdr_len <= bytes.size());
    f.fields.emplace_back("version", "2");
    f.fields.emplace_back("payload_type", std::to_string(pt));
    f.fields.emplace_back("marker", marker ? "true" : "false");
    f.fields.emplace_back("seq", std::to_string(seq));
    f.fields.emplace_back("timestamp", std::to_string(ts));
    f.fields.emplace_back("ssrc", std::to_string(ssrc));
    f.fields.emplace_back("payload_bytes",
                          std::to_string(f.valid ? (bytes.size() - hdr_len) : 0u));
    f.summary = "RTPv2 pt=" + std::to_string(pt) + " seq=" + std::to_string(seq) +
                " ssrc=" + std::to_string(ssrc);
    return f;
  }

  if (bytes.size() >= 16u) {
    f.protocol = "SCTP-RFC4960";
    const std::uint16_t sport = detail::rd_be16(bytes, 0u);
    const std::uint16_t dport = detail::rd_be16(bytes, 2u);
    const std::uint32_t vtag = detail::rd_be32(bytes, 4u);
    const std::uint8_t ctype = bytes[12];
    const std::uint16_t clen = detail::rd_be16(bytes, 14u);
    std::string cname = "CHUNK_" + std::to_string(ctype);
    if (ctype == 0u)
      cname = "DATA";
    else if (ctype == 1u)
      cname = "INIT";
    else if (ctype == 3u)
      cname = "SACK";
    else if (ctype == 4u)
      cname = "HEARTBEAT";
    f.valid = (clen >= 4u && 12u + clen <= bytes.size());
    f.fields.emplace_back("src_port", std::to_string(sport));
    f.fields.emplace_back("dst_port", std::to_string(dport));
    f.fields.emplace_back("vtag", std::to_string(vtag));
    f.fields.emplace_back("chunk_type", cname);
    f.fields.emplace_back("chunk_len", std::to_string(clen));
    f.summary = "SCTP " + std::to_string(sport) + "->" + std::to_string(dport) + " " + cname;
    return f;
  }

  f.summary = "Unrecognized binary frame (" + std::to_string(bytes.size()) + " bytes)";
  return f;
}

[[nodiscard]] inline dissected_frame dissect_text_frame(std::string_view text) {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r' ||
                           text.front() == '\n')) {
    text.remove_prefix(1u);
  }
  while (!text.empty() && (text.back() == '\r' || text.back() == '\n'))
    text.remove_suffix(1u);

  dissected_frame f;
  if (text.empty())
    return f;

  // 1. Matrix JSON event / PDU
  if (text.front() == '{' && text.back() == '}') {
    f.protocol = "Matrix-JSON";
    const std::string ev_type = detail::extract_json_str(text, "type");
    const std::string room_id = detail::extract_json_str(text, "room_id");
    const std::string sender = detail::extract_json_str(text, "sender");
    const std::string alg = detail::extract_json_str(text, "algorithm");
    f.valid = !ev_type.empty() || !alg.empty();
    if (!ev_type.empty())
      f.fields.emplace_back("type", ev_type);
    if (!room_id.empty())
      f.fields.emplace_back("room_id", room_id);
    if (!sender.empty())
      f.fields.emplace_back("sender", sender);
    if (!alg.empty())
      f.fields.emplace_back("algorithm", alg);
    f.summary = "Matrix " + (ev_type.empty() ? std::string("object") : ev_type) +
                (sender.empty() ? "" : (" from=" + sender));
    return f;
  }

  // 2. XMPP XML stanza
  if (text.front() == '<') {
    f.protocol = "XMPP-XML";
    std::size_t end_tag = 1u;
    while (end_tag < text.size() && text[end_tag] != ' ' && text[end_tag] != '>' &&
           text[end_tag] != '/') {
      ++end_tag;
    }
    const std::string tag(text.substr(1u, end_tag - 1u));
    const std::string id = detail::extract_xml_attr(text, "id");
    const std::string from = detail::extract_xml_attr(text, "from");
    const std::string to = detail::extract_xml_attr(text, "to");
    const std::string stype = detail::extract_xml_attr(text, "type");
    const std::string xmlns = detail::extract_xml_attr(text, "xmlns");
    f.valid = !tag.empty() && text.find('>') != std::string_view::npos;
    f.fields.emplace_back("stanza", tag);
    if (!id.empty())
      f.fields.emplace_back("id", id);
    if (!from.empty())
      f.fields.emplace_back("from", from);
    if (!to.empty())
      f.fields.emplace_back("to", to);
    if (!stype.empty())
      f.fields.emplace_back("type", stype);
    if (!xmlns.empty())
      f.fields.emplace_back("xmlns", xmlns);
    f.summary = "XMPP <" + tag + ">" + (stype.empty() ? "" : (" type=" + stype));
    return f;
  }

  // 3. IRCv3 message line (@tags :prefix CMD params :trailing)
  f.protocol = "IRCv3";
  std::string_view cur = text;
  std::size_t tag_count = 0;
  if (cur.starts_with("@")) {
    const auto sp = cur.find(' ');
    if (sp != std::string_view::npos) {
      const std::string_view tags = cur.substr(1u, sp - 1u);
      if (!tags.empty()) {
        tag_count = 1u;
        for (char c : tags)
          if (c == ';')
            ++tag_count;
      }
      cur.remove_prefix(sp + 1u);
      while (!cur.empty() && cur.front() == ' ')
        cur.remove_prefix(1u);
    }
  }
  std::string prefix;
  if (cur.starts_with(":")) {
    const auto sp = cur.find(' ');
    if (sp != std::string_view::npos) {
      prefix = std::string(cur.substr(1u, sp - 1u));
      cur.remove_prefix(sp + 1u);
      while (!cur.empty() && cur.front() == ' ')
        cur.remove_prefix(1u);
    }
  }
  const auto cmd_end = cur.find(' ');
  const std::string verb(cmd_end == std::string_view::npos ? cur : cur.substr(0u, cmd_end));
  f.valid = !verb.empty();
  f.fields.emplace_back("tags", std::to_string(tag_count));
  if (!prefix.empty())
    f.fields.emplace_back("prefix", prefix);
  f.fields.emplace_back("command", verb);
  f.summary = "IRCv3 " + verb + " (tags=" + std::to_string(tag_count) +
              (prefix.empty() ? "" : (", from=" + prefix)) + ")";
  return f;
}

[[nodiscard]] inline std::string format_dissected_json(const dissected_frame &f) {
  std::string out = "{\"fields\":{";
  for (std::size_t i = 0; i < f.fields.size(); ++i) {
    if (i > 0u)
      out.push_back(',');
    out += "\"" + detail::esc_json(f.fields[i].first) + "\":\"" +
           detail::esc_json(f.fields[i].second) + "\"";
  }
  out += "},\"protocol\":\"" + detail::esc_json(f.protocol) + "\",\"summary\":\"" +
         detail::esc_json(f.summary) + "\",\"valid\":" + (f.valid ? "true" : "false") + "}";
  return out;
}

}  // namespace dissect

}  // namespace pchat::net
