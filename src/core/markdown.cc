// SPDX-License-Identifier: AGPL-3.0-only
// pchat.core.markdown -- Slash-command parser, maubot/Voyage-style sed
// substitution engine, intentional mention extractor, and inline formatter.
export module pchat.core.markdown;

import std;

export namespace pchat::core::markdown {

struct slash_command {
  std::string name;  // Lowercase without leading '/'
  std::string args;
  bool valid = false;
};

struct sed_substitution {
  std::string pattern;
  std::string replacement;
  bool global = false;
  bool case_insensitive = false;
};

struct parsed_mentions {
  std::vector<std::string> user_ids;     // @user:server.org
  std::vector<std::string> room_aliases; // #room:server.org
  bool room_mention = false;             // @room
};

// Parse slash commands (/jumptodate, /agent, /raw, /html, /rainbow, /trans, /kick, etc.).
// Leading double-slash "//..." escapes a literal slash message.
[[nodiscard]] inline std::optional<slash_command> parse_slash_command(std::string_view input) {
  if (input.size() < 2 || input[0] != '/' || input[1] == '/')
    return std::nullopt;
  std::size_t sep = 1;
  while (sep < input.size() && input[sep] != ' ' && input[sep] != '\t' && input[sep] != '\n')
    ++sep;
  if (sep == 1)
    return std::nullopt;
  slash_command cmd;
  cmd.valid = true;
  cmd.name.reserve(sep - 1);
  for (std::size_t i = 1; i < sep; ++i) {
    const unsigned char c = static_cast<unsigned char>(input[i]);
    if (c >= 'A' && c <= 'Z')
      cmd.name.push_back(static_cast<char>(c - 'A' + 'a'));
    else
      cmd.name.push_back(static_cast<char>(c));
  }
  while (sep < input.size() && (input[sep] == ' ' || input[sep] == '\t'))
    ++sep;
  cmd.args = std::string(input.substr(sep));
  return cmd;
}

// Parse Voyage / maubot style `s/pattern/replacement/[gi]` sed expressions.
[[nodiscard]] inline std::optional<sed_substitution> parse_sed(std::string_view input) {
  if (input.size() < 4 || input[0] != 's' || input[1] != '/')
    return std::nullopt;
  auto read_part = [&](std::size_t &pos, std::string &out) -> bool {
    while (pos < input.size()) {
      if (input[pos] == '\\' && pos + 1 < input.size()) {
        out.push_back(input[pos + 1]);
        pos += 2;
        continue;
      }
      if (input[pos] == '/') {
        ++pos;
        return true;
      }
      out.push_back(input[pos++]);
    }
    return false;
  };
  sed_substitution sed;
  std::size_t pos = 2;
  if (!read_part(pos, sed.pattern) || sed.pattern.empty())
    return std::nullopt;
  const bool closed = read_part(pos, sed.replacement);
  if (closed) {
    for (; pos < input.size(); ++pos) {
      if (input[pos] == 'g')
        sed.global = true;
      else if (input[pos] == 'i')
        sed.case_insensitive = true;
      else
        return std::nullopt;
    }
  }
  return sed;
}

[[nodiscard]] inline std::optional<std::string> apply_sed(std::string_view original,
                                                          const sed_substitution &sed) {
  if (sed.pattern.empty())
    return std::nullopt;
  auto fold = [](char c) -> char {
    const unsigned char u = static_cast<unsigned char>(c);
    return (u >= 'A' && u <= 'Z') ? static_cast<char>(u - 'A' + 'a') : c;
  };
  auto match_at = [&](std::size_t idx) -> bool {
    if (idx + sed.pattern.size() > original.size())
      return false;
    for (std::size_t k = 0; k < sed.pattern.size(); ++k) {
      const char a = sed.case_insensitive ? fold(original[idx + k]) : original[idx + k];
      const char b = sed.case_insensitive ? fold(sed.pattern[k]) : sed.pattern[k];
      if (a != b)
        return false;
    }
    return true;
  };

  std::string result;
  result.reserve(original.size());
  bool changed = false;
  for (std::size_t i = 0; i < original.size();) {
    if ((!changed || sed.global) && match_at(i)) {
      result += sed.replacement;
      i += sed.pattern.size();
      changed = true;
    } else {
      result.push_back(original[i++]);
    }
  }
  if (!changed)
    return std::nullopt;
  return result;
}

// Extract Matrix intentional mentions (MSC3952): @user:server, #room:server, @room.
[[nodiscard]] inline parsed_mentions extract_mentions(std::string_view text) {
  parsed_mentions out;
  auto is_id_char = [](char c) noexcept {
    const unsigned char u = static_cast<unsigned char>(c);
    return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') ||
           c == '.' || c == '_' || c == '=' || c == '-' || c == '/' || c == ':';
  };
  auto is_boundary = [](char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '(' || c == '[' || c == ',' || c == ';';
  };

  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] != '@' && text[i] != '#')
      continue;
    if (i > 0 && !is_boundary(text[i - 1]))
      continue;
    const char sigil = text[i];
    std::size_t j = i + 1;
    while (j < text.size() && is_id_char(text[j]))
      ++j;
    while (j > i + 1 && (text[j - 1] == '.' || text[j - 1] == ':' || text[j - 1] == ','))
      --j;
    const std::string_view token = text.substr(i, j - i);
    if (token == "@room") {
      out.room_mention = true;
    } else if (token.find(':') != std::string_view::npos && token.size() >= 4) {
      if (sigil == '@')
        out.user_ids.emplace_back(token);
      else
        out.room_aliases.emplace_back(token);
    }
    i = j > i ? j - 1 : i;
  }
  return out;
}

}  // namespace pchat::core::markdown
