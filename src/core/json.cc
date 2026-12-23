// SPDX-License-Identifier: AGPL-3.0-only
// pchat.core.json -- Pure C++26 RFC 8259 JSON parser, DOM, and canonical
// serializer (compatible with Matrix canonical JSON signing rules).
export module pchat.core.json;

import std;

export namespace pchat::core::json {

struct value;
using array = std::vector<value>;
using object = std::map<std::string, value, std::less<>>;

struct value {
  using storage_t =
      std::variant<std::nullptr_t, bool, std::int64_t, double, std::string, array, object>;

  storage_t data{nullptr};

  value() = default;
  value(std::nullptr_t) noexcept : data(nullptr) {}
  value(bool b) noexcept : data(b) {}
  value(int i) noexcept : data(static_cast<std::int64_t>(i)) {}
  value(std::int64_t i) noexcept : data(i) {}
  value(double d) noexcept : data(d) {}
  value(const char *s) : data(std::string(s)) {}
  value(std::string_view s) : data(std::string(s)) {}
  value(std::string s) : data(std::move(s)) {}
  value(array a) : data(std::move(a)) {}
  value(object o) : data(std::move(o)) {}

  [[nodiscard]] bool is_null() const noexcept {
    return std::holds_alternative<std::nullptr_t>(data);
  }
  [[nodiscard]] bool is_bool() const noexcept { return std::holds_alternative<bool>(data); }
  [[nodiscard]] bool is_int() const noexcept {
    return std::holds_alternative<std::int64_t>(data);
  }
  [[nodiscard]] bool is_double() const noexcept { return std::holds_alternative<double>(data); }
  [[nodiscard]] bool is_number() const noexcept { return is_int() || is_double(); }
  [[nodiscard]] bool is_string() const noexcept {
    return std::holds_alternative<std::string>(data);
  }
  [[nodiscard]] bool is_array() const noexcept { return std::holds_alternative<array>(data); }
  [[nodiscard]] bool is_object() const noexcept { return std::holds_alternative<object>(data); }

  [[nodiscard]] bool as_bool(bool fallback = false) const noexcept {
    if (const auto *p = std::get_if<bool>(&data))
      return *p;
    return fallback;
  }

  [[nodiscard]] std::int64_t as_int(std::int64_t fallback = 0) const noexcept {
    if (const auto *p = std::get_if<std::int64_t>(&data))
      return *p;
    if (const auto *p = std::get_if<double>(&data))
      return static_cast<std::int64_t>(*p);
    return fallback;
  }

  [[nodiscard]] double as_double(double fallback = 0.0) const noexcept {
    if (const auto *p = std::get_if<double>(&data))
      return *p;
    if (const auto *p = std::get_if<std::int64_t>(&data))
      return static_cast<double>(*p);
    return fallback;
  }

  [[nodiscard]] std::string_view as_string(std::string_view fallback = {}) const noexcept {
    if (const auto *p = std::get_if<std::string>(&data))
      return *p;
    return fallback;
  }

  [[nodiscard]] const array *as_array() const noexcept { return std::get_if<array>(&data); }
  [[nodiscard]] array *as_array() noexcept { return std::get_if<array>(&data); }
  [[nodiscard]] const object *as_object() const noexcept { return std::get_if<object>(&data); }
  [[nodiscard]] object *as_object() noexcept { return std::get_if<object>(&data); }

  [[nodiscard]] const value *find(std::string_view key) const noexcept {
    const auto *obj = as_object();
    if (!obj)
      return nullptr;
    auto it = obj->find(key);
    return it == obj->end() ? nullptr : &it->second;
  }

  [[nodiscard]] std::string_view string_at(std::string_view key,
                                           std::string_view fallback = {}) const noexcept {
    const value *v = find(key);
    return v ? v->as_string(fallback) : fallback;
  }

  [[nodiscard]] std::int64_t int_at(std::string_view key,
                                    std::int64_t fallback = 0) const noexcept {
    const value *v = find(key);
    return v ? v->as_int(fallback) : fallback;
  }

  [[nodiscard]] bool bool_at(std::string_view key, bool fallback = false) const noexcept {
    const value *v = find(key);
    return v ? v->as_bool(fallback) : fallback;
  }

  friend bool operator==(const value &, const value &) = default;
};

struct parse_error {
  std::size_t offset = 0;
  std::string message;
};

namespace detail {

inline void append_utf8(std::string &out, std::uint32_t cp) {
  if (cp <= 0x7Fu) {
    out.push_back(static_cast<char>(cp));
  } else if (cp <= 0x7FFu) {
    out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
  } else if (cp <= 0xFFFFu) {
    out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
  } else if (cp <= 0x10FFFFu) {
    out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
  }
}

class parser {
 public:
  explicit parser(std::string_view input, std::size_t max_depth = 128)
      : input_(input), max_depth_(max_depth) {}

  [[nodiscard]] std::expected<value, parse_error> run() {
    skip_ws();
    auto parsed = parse_value(0);
    if (!parsed)
      return parsed;
    skip_ws();
    if (pos_ != input_.size())
      return std::unexpected(parse_error{pos_, "trailing characters after JSON value"});
    return parsed;
  }

 private:
  std::string_view input_;
  std::size_t pos_ = 0;
  std::size_t max_depth_ = 128;

  void skip_ws() noexcept {
    while (pos_ < input_.size()) {
      const char c = input_[pos_];
      if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
        ++pos_;
      else
        break;
    }
  }

  [[nodiscard]] bool eof() const noexcept { return pos_ >= input_.size(); }
  [[nodiscard]] char peek() const noexcept { return eof() ? '\0' : input_[pos_]; }

  [[nodiscard]] std::expected<value, parse_error> parse_value(std::size_t depth) {
    if (depth > max_depth_)
      return std::unexpected(parse_error{pos_, "maximum nesting depth exceeded"});
    skip_ws();
    if (eof())
      return std::unexpected(parse_error{pos_, "unexpected end of input"});
    const char c = peek();
    if (c == '{')
      return parse_object(depth + 1);
    if (c == '[')
      return parse_array(depth + 1);
    if (c == '"') {
      auto s = parse_string();
      if (!s)
        return std::unexpected(s.error());
      return value(std::move(*s));
    }
    if (c == 't')
      return parse_literal("true", value(true));
    if (c == 'f')
      return parse_literal("false", value(false));
    if (c == 'n')
      return parse_literal("null", value(nullptr));
    if (c == '-' || (c >= '0' && c <= '9'))
      return parse_number();
    return std::unexpected(parse_error{pos_, "unexpected character in JSON value"});
  }

  [[nodiscard]] std::expected<value, parse_error> parse_literal(std::string_view lit, value val) {
    if (input_.substr(pos_, lit.size()) != lit)
      return std::unexpected(parse_error{pos_, "invalid literal"});
    pos_ += lit.size();
    return val;
  }

  [[nodiscard]] std::expected<std::uint32_t, parse_error> parse_hex4() {
    if (pos_ + 4 > input_.size())
      return std::unexpected(parse_error{pos_, "incomplete unicode escape"});
    std::uint32_t code = 0;
    for (int i = 0; i < 4; ++i) {
      const char c = input_[pos_++];
      code <<= 4;
      if (c >= '0' && c <= '9')
        code |= static_cast<std::uint32_t>(c - '0');
      else if (c >= 'a' && c <= 'f')
        code |= static_cast<std::uint32_t>(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F')
        code |= static_cast<std::uint32_t>(c - 'A' + 10);
      else
        return std::unexpected(parse_error{pos_ - 1, "invalid hex digit in unicode escape"});
    }
    return code;
  }

  [[nodiscard]] std::expected<std::string, parse_error> parse_string() {
    if (peek() != '"')
      return std::unexpected(parse_error{pos_, "expected opening quote"});
    ++pos_;
    std::string out;
    while (!eof()) {
      const char c = input_[pos_++];
      if (c == '"')
        return out;
      if (static_cast<unsigned char>(c) < 0x20u)
        return std::unexpected(parse_error{pos_ - 1, "unescaped control character in string"});
      if (c != '\\') {
        out.push_back(c);
        continue;
      }
      if (eof())
        return std::unexpected(parse_error{pos_, "incomplete escape sequence"});
      const char esc = input_[pos_++];
      switch (esc) {
        case '"':
        case '\\':
        case '/':
          out.push_back(esc);
          break;
        case 'b':
          out.push_back('\b');
          break;
        case 'f':
          out.push_back('\f');
          break;
        case 'n':
          out.push_back('\n');
          break;
        case 'r':
          out.push_back('\r');
          break;
        case 't':
          out.push_back('\t');
          break;
        case 'u': {
          auto hi = parse_hex4();
          if (!hi)
            return std::unexpected(hi.error());
          std::uint32_t cp = *hi;
          if (cp >= 0xD800u && cp <= 0xDBFFu) {
            if (pos_ + 2 > input_.size() || input_[pos_] != '\\' || input_[pos_ + 1] != 'u')
              return std::unexpected(parse_error{pos_, "missing low surrogate"});
            pos_ += 2;
            auto lo = parse_hex4();
            if (!lo)
              return std::unexpected(lo.error());
            if (*lo < 0xDC00u || *lo > 0xDFFFu)
              return std::unexpected(parse_error{pos_, "invalid low surrogate"});
            cp = 0x10000u + (((cp - 0xD800u) << 10) | (*lo - 0xDC00u));
          } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
            return std::unexpected(parse_error{pos_, "unexpected lone low surrogate"});
          }
          append_utf8(out, cp);
          break;
        }
        default:
          return std::unexpected(parse_error{pos_ - 1, "invalid escape character"});
      }
    }
    return std::unexpected(parse_error{pos_, "unterminated string"});
  }

  [[nodiscard]] std::expected<value, parse_error> parse_number() {
    const std::size_t start = pos_;
    if (peek() == '-')
      ++pos_;
    if (eof())
      return std::unexpected(parse_error{pos_, "incomplete number"});
    if (peek() == '0') {
      ++pos_;
    } else if (peek() >= '1' && peek() <= '9') {
      while (!eof() && peek() >= '0' && peek() <= '9')
        ++pos_;
    } else {
      return std::unexpected(parse_error{pos_, "invalid number"});
    }
    bool is_float = false;
    if (!eof() && peek() == '.') {
      is_float = true;
      ++pos_;
      if (eof() || peek() < '0' || peek() > '9')
        return std::unexpected(parse_error{pos_, "expected digit after decimal point"});
      while (!eof() && peek() >= '0' && peek() <= '9')
        ++pos_;
    }
    if (!eof() && (peek() == 'e' || peek() == 'E')) {
      is_float = true;
      ++pos_;
      if (!eof() && (peek() == '+' || peek() == '-'))
        ++pos_;
      if (eof() || peek() < '0' || peek() > '9')
        return std::unexpected(parse_error{pos_, "expected digit in exponent"});
      while (!eof() && peek() >= '0' && peek() <= '9')
        ++pos_;
    }
    const std::string_view slice = input_.substr(start, pos_ - start);
    if (!is_float) {
      std::int64_t iv = 0;
      auto [ptr, ec] = std::from_chars(slice.data(), slice.data() + slice.size(), iv);
      if (ec == std::errc{} && ptr == slice.data() + slice.size())
        return value(iv);
    }
    double dv = 0.0;
    auto [ptr, ec] = std::from_chars(slice.data(), slice.data() + slice.size(), dv);
    if (ec != std::errc{} || ptr != slice.data() + slice.size())
      return std::unexpected(parse_error{start, "number out of range"});
    return value(dv);
  }

  [[nodiscard]] std::expected<value, parse_error> parse_array(std::size_t depth) {
    ++pos_;  // '['
    array items;
    skip_ws();
    if (!eof() && peek() == ']') {
      ++pos_;
      return value(std::move(items));
    }
    while (true) {
      auto item = parse_value(depth);
      if (!item)
        return std::unexpected(item.error());
      items.push_back(std::move(*item));
      skip_ws();
      if (eof())
        return std::unexpected(parse_error{pos_, "unterminated array"});
      if (peek() == ']') {
        ++pos_;
        return value(std::move(items));
      }
      if (peek() != ',')
        return std::unexpected(parse_error{pos_, "expected ',' or ']' in array"});
      ++pos_;
    }
  }

  [[nodiscard]] std::expected<value, parse_error> parse_object(std::size_t depth) {
    ++pos_;  // '{'
    object entries;
    skip_ws();
    if (!eof() && peek() == '}') {
      ++pos_;
      return value(std::move(entries));
    }
    while (true) {
      skip_ws();
      auto key = parse_string();
      if (!key)
        return std::unexpected(key.error());
      skip_ws();
      if (eof() || peek() != ':')
        return std::unexpected(parse_error{pos_, "expected ':' after object key"});
      ++pos_;
      auto val = parse_value(depth);
      if (!val)
        return std::unexpected(val.error());
      entries.insert_or_assign(std::move(*key), std::move(*val));
      skip_ws();
      if (eof())
        return std::unexpected(parse_error{pos_, "unterminated object"});
      if (peek() == '}') {
        ++pos_;
        return value(std::move(entries));
      }
      if (peek() != ',')
        return std::unexpected(parse_error{pos_, "expected ',' or '}' in object"});
      ++pos_;
    }
  }
};

inline void escape_string(std::string &out, std::string_view s) {
  out.push_back('"');
  for (unsigned char c : s) {
    switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\b':
        out += "\\b";
        break;
      case '\f':
        out += "\\f";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (c < 0x20u) {
          static constexpr char hex[] = "0123456789abcdef";
          out += "\\u00";
          out.push_back(hex[(c >> 4) & 0xFu]);
          out.push_back(hex[c & 0xFu]);
        } else {
          out.push_back(static_cast<char>(c));
        }
        break;
    }
  }
  out.push_back('"');
}

inline void write_value(std::string &out, const value &v) {
  std::visit(
      [&](const auto &arg) {
        using T = std::decay_t<decltype(arg)>;
        if constexpr (std::is_same_v<T, std::nullptr_t>) {
          out += "null";
        } else if constexpr (std::is_same_v<T, bool>) {
          out += arg ? "true" : "false";
        } else if constexpr (std::is_same_v<T, std::int64_t>) {
          out += std::to_string(arg);
        } else if constexpr (std::is_same_v<T, double>) {
          if (!std::isfinite(arg)) {
            out += "null";
          } else {
            char buf[64];
            auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), arg);
            if (ec == std::errc{})
              out.append(buf, ptr);
            else
              out += "0";
          }
        } else if constexpr (std::is_same_v<T, std::string>) {
          escape_string(out, arg);
        } else if constexpr (std::is_same_v<T, array>) {
          out.push_back('[');
          for (std::size_t i = 0; i < arg.size(); ++i) {
            if (i > 0)
              out.push_back(',');
            write_value(out, arg[i]);
          }
          out.push_back(']');
        } else if constexpr (std::is_same_v<T, object>) {
          // std::map orders keys lexicographically by UTF-8 code units,
          // matching Matrix Canonical JSON key ordering.
          out.push_back('{');
          bool first = true;
          for (const auto &[k, val] : arg) {
            if (!first)
              out.push_back(',');
            first = false;
            escape_string(out, k);
            out.push_back(':');
            write_value(out, val);
          }
          out.push_back('}');
        }
      },
      v.data);
}

}  // namespace detail

[[nodiscard]] inline std::expected<value, parse_error> parse(std::string_view input,
                                                             std::size_t max_depth = 128) {
  return detail::parser(input, max_depth).run();
}

// Canonical compact JSON serialization (lexicographically sorted keys, no extra whitespace).
[[nodiscard]] inline std::string dump_canonical(const value &v) {
  std::string out;
  out.reserve(128);
  detail::write_value(out, v);
  return out;
}

}  // namespace pchat::core::json
