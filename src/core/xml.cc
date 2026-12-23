// SPDX-License-Identifier: AGPL-3.0-only
// pchat.core.xml -- Lightweight pure C++26 XML element tree parser and writer
// for XMPP stanzas and sanitized Matrix formatted HTML bodies.
export module pchat.core.xml;

import std;

export namespace pchat::core::xml {

struct element {
  std::string name;
  std::map<std::string, std::string, std::less<>> attrs;
  std::string text;
  std::vector<element> children;

  [[nodiscard]] std::string_view attr(std::string_view key,
                                      std::string_view fallback = {}) const noexcept {
    auto it = attrs.find(key);
    return it == attrs.end() ? fallback : std::string_view(it->second);
  }

  [[nodiscard]] const element *child(std::string_view child_name) const noexcept {
    for (const auto &c : children)
      if (c.name == child_name)
        return &c;
    return nullptr;
  }

  friend bool operator==(const element &, const element &) = default;
};

[[nodiscard]] inline std::string escape_text(std::string_view input) {
  std::string out;
  out.reserve(input.size());
  for (char c : input) {
    switch (c) {
      case '&':
        out += "&amp;";
        break;
      case '<':
        out += "&lt;";
        break;
      case '>':
        out += "&gt;";
        break;
      case '"':
        out += "&quot;";
        break;
      case '\'':
        out += "&apos;";
        break;
      default:
        out.push_back(c);
        break;
    }
  }
  return out;
}

[[nodiscard]] inline std::string unescape_text(std::string_view input) {
  std::string out;
  out.reserve(input.size());
  for (std::size_t i = 0; i < input.size(); ++i) {
    if (input[i] != '&') {
      out.push_back(input[i]);
      continue;
    }
    const std::size_t semi = input.find(';', i + 1);
    if (semi == std::string_view::npos) {
      out.push_back(input[i]);
      continue;
    }
    const std::string_view ent = input.substr(i + 1, semi - i - 1);
    if (ent == "amp") {
      out.push_back('&');
      i = semi;
    } else if (ent == "lt") {
      out.push_back('<');
      i = semi;
    } else if (ent == "gt") {
      out.push_back('>');
      i = semi;
    } else if (ent == "quot") {
      out.push_back('"');
      i = semi;
    } else if (ent == "apos") {
      out.push_back('\'');
      i = semi;
    } else {
      out.push_back('&');
    }
  }
  return out;
}

inline void serialize_into(std::string &out, const element &el) {
  out.push_back('<');
  out += el.name;
  for (const auto &[k, v] : el.attrs) {
    out.push_back(' ');
    out += k;
    out += "=\"";
    out += escape_text(v);
    out.push_back('"');
  }
  if (el.text.empty() && el.children.empty()) {
    out += "/>";
    return;
  }
  out.push_back('>');
  if (!el.text.empty())
    out += escape_text(el.text);
  for (const auto &c : el.children)
    serialize_into(out, c);
  out += "</";
  out += el.name;
  out.push_back('>');
}

[[nodiscard]] inline std::string serialize(const element &el) {
  std::string out;
  out.reserve(128);
  serialize_into(out, el);
  return out;
}

[[nodiscard]] inline std::optional<element> parse_element(std::string_view input,
                                                          std::size_t &pos,
                                                          std::size_t depth = 0) {
  if (depth > 64)
    return std::nullopt;
  auto skip_ws = [&] {
    while (pos < input.size() &&
           (input[pos] == ' ' || input[pos] == '\t' || input[pos] == '\r' || input[pos] == '\n'))
      ++pos;
  };
  skip_ws();
  if (pos >= input.size() || input[pos] != '<')
    return std::nullopt;
  ++pos;
  if (pos < input.size() && (input[pos] == '/' || input[pos] == '?' || input[pos] == '!'))
    return std::nullopt;

  element el;
  const std::size_t name_start = pos;
  while (pos < input.size() && input[pos] != ' ' && input[pos] != '\t' && input[pos] != '\r' &&
         input[pos] != '\n' && input[pos] != '/' && input[pos] != '>')
    ++pos;
  el.name = std::string(input.substr(name_start, pos - name_start));
  if (el.name.empty())
    return std::nullopt;

  while (pos < input.size()) {
    skip_ws();
    if (pos >= input.size())
      return std::nullopt;
    if (input[pos] == '/' && pos + 1 < input.size() && input[pos + 1] == '>') {
      pos += 2;
      return el;
    }
    if (input[pos] == '>') {
      ++pos;
      break;
    }
    const std::size_t kstart = pos;
    while (pos < input.size() && input[pos] != '=' && input[pos] != ' ' && input[pos] != '>' &&
           input[pos] != '/')
      ++pos;
    std::string key(input.substr(kstart, pos - kstart));
    skip_ws();
    if (pos >= input.size() || input[pos] != '=')
      return std::nullopt;
    ++pos;
    skip_ws();
    if (pos >= input.size() || (input[pos] != '"' && input[pos] != '\''))
      return std::nullopt;
    const char quote = input[pos++];
    const std::size_t vstart = pos;
    while (pos < input.size() && input[pos] != quote)
      ++pos;
    if (pos >= input.size())
      return std::nullopt;
    std::string val = unescape_text(input.substr(vstart, pos - vstart));
    ++pos;
    el.attrs.insert_or_assign(std::move(key), std::move(val));
  }

  while (pos < input.size()) {
    if (input[pos] == '<') {
      if (pos + 1 < input.size() && input[pos + 1] == '/') {
        pos += 2;
        const std::size_t cstart = pos;
        while (pos < input.size() && input[pos] != '>')
          ++pos;
        if (pos >= input.size())
          return std::nullopt;
        const std::string_view close_name = input.substr(cstart, pos - cstart);
        ++pos;
        if (close_name != el.name)
          return std::nullopt;
        return el;
      }
      auto child = parse_element(input, pos, depth + 1);
      if (!child)
        return std::nullopt;
      el.children.push_back(std::move(*child));
    } else {
      const std::size_t tstart = pos;
      while (pos < input.size() && input[pos] != '<')
        ++pos;
      el.text += unescape_text(input.substr(tstart, pos - tstart));
    }
  }
  return std::nullopt;
}

[[nodiscard]] inline std::optional<element> parse(std::string_view input) {
  std::size_t pos = 0;
  return parse_element(input, pos, 0);
}

}  // namespace pchat::core::xml
