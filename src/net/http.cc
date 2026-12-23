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

}  // namespace pchat::net
