// SPDX-License-Identifier: AGPL-3.0-only
// pchat.core.rich_text -- Pure C++26 Milestone 5 Voyage rich message parser &
// 18-palette syntax highlighter: Markdown tables, blockquotes, Voyage greentext
// (`>` and `<<< ... >>>`), spoilers, Misskey color tags ($[fg.color=...]),
// fenced code blocks, inline styles, and RLO bidi-override neutralization.
export module pchat.core.rich_text;

import std;

export namespace pchat::core::rich_text {

using argb = std::uint32_t;

enum class syntax_palette_id : std::uint8_t {
  element = 0,
  schildichat = 1,
  gruvbox = 2,
  catppuccin = 3,
  dracula = 4,
  solarized_dark = 5,
  solarized_light = 6,
  nord = 7,
  tokyo_night = 8,
  one_dark = 9,
  monokai = 10,
  github_dark = 11,
  github_light = 12,
  ayu_dark = 13,
  rose_pine = 14,
  everforest = 15,
  kanagawa = 16,
  oled_cyan = 17,
};

struct syntax_palette {
  std::string_view name;
  argb bg;
  argb plain;
  argb keyword;
  argb type_name;
  argb string_lit;
  argb number_lit;
  argb comment;
  argb preprocessor;
};

inline constexpr std::array<syntax_palette, 18> kVoyageSyntaxPalettes = {{
    {"Element", 0xFF1E1E1Eu, 0xFFE6E6E6u, 0xFF569CD6u, 0xFF4EC9B0u, 0xFFCE9178u, 0xFFB5CEA8u, 0xFF6A9955u, 0xFFC586C0u},
    {"SchildiChat", 0xFF212121u, 0xFFECEFF1u, 0xFF00BCD4u, 0xFF80CBC4u, 0xFFFFAB91u, 0xFFC5E1A5u, 0xFF78909Cu, 0xFFCE93D8u},
    {"Gruvbox", 0xFF282828u, 0xFFEBDBB2u, 0xFFFB4934u, 0xFFFABD2Fu, 0xFFB8BB26u, 0xFFD3869Bu, 0xFF928374u, 0xFF8EC07Cu},
    {"Catppuccin", 0xFF1E1E2Eu, 0xFFCDD6F4u, 0xFFCBA6F7u, 0xFFF9E2AFu, 0xFFA6E3A1u, 0xFFFAB387u, 0xFF6C7086u, 0xFFF38BA8u},
    {"Dracula", 0xFF282A36u, 0xFFF8F8F2u, 0xFFFF79C6u, 0xFF8BE9FDu, 0xFFF1FA8Cu, 0xFFBD93F9u, 0xFF6272A4u, 0xFF50FA7Bu},
    {"Solarized Dark", 0xFF002B36u, 0xFF839496u, 0xFF859900u, 0xFFB58900u, 0xFF2AA198u, 0xFFD33682u, 0xFF586E75u, 0xFFCB4B16u},
    {"Solarized Light", 0xFFFDF6E3u, 0xFF657B83u, 0xFF859900u, 0xFFB58900u, 0xFF2AA198u, 0xFFD33682u, 0xFF93A1A1u, 0xFFCB4B16u},
    {"Nord", 0xFF2E3440u, 0xFFD8DEE9u, 0xFF81A1C1u, 0xFF8FBCBBu, 0xFFA3BE8Cu, 0xFFB48EADu, 0xFF616E88u, 0xFF5E81ACu},
    {"Tokyo Night", 0xFF1A1B26u, 0xFFC0CAF5u, 0xFFBB9AF7u, 0xFF2AC3DEu, 0xFF9ECE6Au, 0xFFFF9E64u, 0xFF565F89u, 0xFF7DCFFFu},
    {"One Dark", 0xFF282C34u, 0xFFABB2BFu, 0xFFC678DDu, 0xFFE5C07Bu, 0xFF98C379u, 0xFFD19A66u, 0xFF5C6370u, 0xFF61AFEFu},
    {"Monokai", 0xFF272822u, 0xFFF8F8F2u, 0xFFF92672u, 0xFF66D9EFu, 0xFFE6DB74u, 0xFFAE81FFu, 0xFF75715Eu, 0xFFA6E22Eu},
    {"GitHub Dark", 0xFF0D1117u, 0xFFC9D1D9u, 0xFFFF7B72u, 0xFFFFA657u, 0xFFA5D6FFu, 0xFF79C0FFu, 0xFF8B949Eu, 0xFFD2A8FFu},
    {"GitHub Light", 0xFFF6F8FAu, 0xFF24292Fu, 0xFFCF222Eu, 0xFF953800u, 0xFF0A3069u, 0xFF0550AEu, 0xFF6E7781u, 0xFF8250DFu},
    {"Ayu Dark", 0xFF0B0E14u, 0xFFBFBDB6u, 0xFFFF8F40u, 0xFF59C2FFu, 0xFFAAD94Cu, 0xFFD2A6FFu, 0xFF636A72u, 0xFFE6B450u},
    {"Rose Pine", 0xFF191724u, 0xFFE0DEF4u, 0xFF31748Fu, 0xFF9CCFD8u, 0xFFF6C177u, 0xFFC4A7E7u, 0xFF6E6A86u, 0xFFEB6F92u},
    {"Everforest", 0xFF2D353Bu, 0xFFD3C6AAu, 0xFFE67E80u, 0xFFDBBC7Fu, 0xFFA7C080u, 0xFFD699B6u, 0xFF859289u, 0xFF7FBBB3u},
    {"Kanagawa", 0xFF1F1F28u, 0xFFDCD7BAu, 0xFF957FB8u, 0xFF7AA89Fu, 0xFF98BB6Cu, 0xFFD27E99u, 0xFF727169u, 0xFFE46876u},
    {"OLED Cyan", 0xFF000000u, 0xFFE0F7FAu, 0xFF00BCD4u, 0xFF4DD0E1u, 0xFF8BC34Au, 0xFFFFCA28u, 0xFF607D8Bu, 0xFFEC407Au},
}};

[[nodiscard]] constexpr const syntax_palette &palette_for(syntax_palette_id id) noexcept {
  return kVoyageSyntaxPalettes[static_cast<std::size_t>(id) % kVoyageSyntaxPalettes.size()];
}

enum class token_kind : std::uint8_t {
  plain = 0,
  keyword = 1,
  type_name = 2,
  string_lit = 3,
  number_lit = 4,
  comment = 5,
  preprocessor = 6,
};

struct code_token {
  token_kind kind = token_kind::plain;
  std::string text;
};

[[nodiscard]] inline argb token_color(const syntax_palette &pal, token_kind k) noexcept {
  switch (k) {
    case token_kind::plain: return pal.plain;
    case token_kind::keyword: return pal.keyword;
    case token_kind::type_name: return pal.type_name;
    case token_kind::string_lit: return pal.string_lit;
    case token_kind::number_lit: return pal.number_lit;
    case token_kind::comment: return pal.comment;
    case token_kind::preprocessor: return pal.preprocessor;
  }
  return pal.plain;
}

[[nodiscard]] inline bool is_ident_start(char c) noexcept {
  const unsigned char u = static_cast<unsigned char>(c);
  return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || u == '_';
}

[[nodiscard]] inline bool is_ident_char(char c) noexcept {
  const unsigned char u = static_cast<unsigned char>(c);
  return is_ident_start(c) || (u >= '0' && u <= '9');
}

[[nodiscard]] inline bool is_keyword_for_lang(std::string_view lang, std::string_view word) noexcept {
  static constexpr std::array<std::string_view, 32> kCpp = {
      "auto", "bool", "break", "case", "class", "const", "constexpr", "continue", "default",
      "delete", "do", "else", "enum", "export", "false", "for", "if", "import", "inline", "module",
      "namespace", "new", "noexcept", "nullptr", "return", "struct", "switch", "template", "true",
      "typename", "using", "while"};
  static constexpr std::array<std::string_view, 22> kPy = {
      "and", "as", "async", "await", "break", "class", "continue", "def", "elif", "else", "except",
      "False", "for", "from", "if", "import", "in", "None", "pass", "return", "True", "while"};
  static constexpr std::array<std::string_view, 18> kJs = {
      "async", "await", "const", "class", "default", "else", "export", "false", "for", "function",
      "if", "import", "let", "null", "return", "true", "var", "while"};
  static constexpr std::array<std::string_view, 14> kSh = {
      "case", "do", "done", "elif", "else", "esac", "export", "fi", "for", "function", "if", "in",
      "then", "while"};

  auto in_list = [&](auto &&arr) {
    for (std::string_view k : arr)
      if (k == word)
        return true;
    return false;
  };
  if (lang == "py" || lang == "python")
    return in_list(kPy);
  if (lang == "js" || lang == "ts" || lang == "javascript" || lang == "typescript")
    return in_list(kJs);
  if (lang == "sh" || lang == "bash" || lang == "zsh")
    return in_list(kSh);
  return in_list(kCpp);
}

[[nodiscard]] inline std::vector<code_token> highlight_code(std::string_view lang,
                                                            std::string_view code) {
  std::vector<code_token> out;
  const bool hash_comments = (lang == "py" || lang == "python" || lang == "sh" || lang == "bash" ||
                              lang == "cmake" || lang == "yaml");
  std::size_t i = 0;
  while (i < code.size()) {
    const char c = code[i];
    // Line comments (`//` or `#` for script languages)
    if ((c == '/' && i + 1 < code.size() && code[i + 1] == '/') || (hash_comments && c == '#')) {
      const std::size_t nl = code.find('\n', i);
      const std::size_t end = nl == std::string_view::npos ? code.size() : nl;
      out.push_back({token_kind::comment, std::string(code.substr(i, end - i))});
      i = end;
      continue;
    }
    // Block comments `/* ... */`
    if (c == '/' && i + 1 < code.size() && code[i + 1] == '*') {
      const std::size_t close = code.find("*/", i + 2);
      const std::size_t end = close == std::string_view::npos ? code.size() : close + 2;
      out.push_back({token_kind::comment, std::string(code.substr(i, end - i))});
      i = end;
      continue;
    }
    // C/C++ preprocessor directives `#include`, `#define`
    if (!hash_comments && c == '#') {
      const std::size_t nl = code.find('\n', i);
      const std::size_t end = nl == std::string_view::npos ? code.size() : nl;
      out.push_back({token_kind::preprocessor, std::string(code.substr(i, end - i))});
      i = end;
      continue;
    }
    // String literals `"..."` or `'...'`
    if (c == '"' || c == '\'') {
      const char q = c;
      std::size_t j = i + 1;
      while (j < code.size()) {
        if (code[j] == '\\' && j + 1 < code.size()) {
          j += 2;
          continue;
        }
        if (code[j++] == q)
          break;
      }
      out.push_back({token_kind::string_lit, std::string(code.substr(i, j - i))});
      i = j;
      continue;
    }
    // Numbers
    if (c >= '0' && c <= '9') {
      std::size_t j = i + 1;
      while (j < code.size() &&
             ((code[j] >= '0' && code[j] <= '9') || (code[j] >= 'a' && code[j] <= 'f') ||
              (code[j] >= 'A' && code[j] <= 'F') || code[j] == 'x' || code[j] == 'X' ||
              code[j] == '.' || code[j] == '\'' || code[j] == '_')) {
        ++j;
      }
      out.push_back({token_kind::number_lit, std::string(code.substr(i, j - i))});
      i = j;
      continue;
    }
    // Identifiers / keywords / PascalCase types
    if (is_ident_start(c)) {
      std::size_t j = i + 1;
      while (j < code.size() && is_ident_char(code[j]))
        ++j;
      const std::string_view word = code.substr(i, j - i);
      token_kind kind = token_kind::plain;
      if (is_keyword_for_lang(lang, word))
        kind = token_kind::keyword;
      else if (word.ends_with("_t") || (word[0] >= 'A' && word[0] <= 'Z'))
        kind = token_kind::type_name;
      out.push_back({kind, std::string(word)});
      i = j;
      continue;
    }
    out.push_back({token_kind::plain, std::string(1, c)});
    ++i;
  }
  return out;
}

// ---------------------------------------------------------------------------
// Voyage Rich Block & Inline Document AST (Tables, Greentext, Spoilers, Misskey)
// ---------------------------------------------------------------------------

enum class block_kind : std::uint8_t {
  paragraph = 0,
  code_block = 1,
  blockquote = 2,
  greentext = 3,
  table = 4,
};

struct inline_span {
  std::string text;
  bool bold = false;
  bool italic = false;
  bool underline = false;
  bool strikethrough = false;
  bool code = false;
  bool spoiler = false;
  bool subscript = false;
  bool superscript = false;
  std::optional<argb> fg_color;  // Misskey $[fg.color=#rrggbb ...]
  std::optional<argb> bg_color;  // Misskey $[bg.color=#rrggbb ...]
};

struct rich_block {
  block_kind kind = block_kind::paragraph;
  std::string language;  // For code_block
  std::string raw_text;
  std::vector<inline_span> spans;
  std::vector<std::vector<std::string>> table_rows;  // For table
};

[[nodiscard]] inline std::optional<argb> parse_hex_color(std::string_view hex) noexcept {
  if (hex.starts_with('#'))
    hex.remove_prefix(1);
  auto hex_val = [](char c) -> int {
    if (c >= '0' && c <= '9')
      return c - '0';
    if (c >= 'a' && c <= 'f')
      return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
      return c - 'A' + 10;
    return -1;
  };
  if (hex.size() == 3) {
    const int r = hex_val(hex[0]), g = hex_val(hex[1]), b = hex_val(hex[2]);
    if (r < 0 || g < 0 || b < 0)
      return std::nullopt;
    return 0xFF000000u | (static_cast<argb>(r * 17) << 16) | (static_cast<argb>(g * 17) << 8) |
           static_cast<argb>(b * 17);
  }
  if (hex.size() == 6) {
    argb rgb = 0;
    for (char c : hex) {
      const int v = hex_val(c);
      if (v < 0)
        return std::nullopt;
      rgb = (rgb << 4) | static_cast<argb>(v);
    }
    return 0xFF000000u | rgb;
  }
  return std::nullopt;
}

// Parse Voyage inline formatting (spoilers ||x||, underline __x__, strike ~~x~~,
// code `x`, and Misskey $[fg.color=#ff0000 text] / $[bg.color=0f0 text]).
[[nodiscard]] inline std::vector<inline_span> parse_inline_spans(std::string_view text) {
  std::vector<inline_span> out;
  std::string buf;
  auto flush = [&] {
    if (!buf.empty()) {
      out.push_back({std::move(buf)});
      buf.clear();
    }
  };
  std::size_t i = 0;
  while (i < text.size()) {
    // Misskey color tag: $[fg.color=#ff0000 body] or $[bg.color=0f0 body]
    if (text.substr(i).starts_with("$[fg.color=") || text.substr(i).starts_with("$[bg.color=")) {
      const bool is_fg = text[i + 2] == 'f';
      const std::size_t sp = text.find(' ', i + 11);
      const std::size_t close = sp == std::string_view::npos ? std::string_view::npos : text.find(']', sp);
      if (sp != std::string_view::npos && close != std::string_view::npos) {
        if (const auto col = parse_hex_color(text.substr(i + 11, sp - (i + 11)))) {
          flush();
          inline_span span;
          span.text = std::string(text.substr(sp + 1, close - (sp + 1)));
          if (is_fg)
            span.fg_color = *col;
          else
            span.bg_color = *col;
          out.push_back(std::move(span));
          i = close + 1;
          continue;
        }
      }
    }
    // Spoiler `||...||`
    if (text.substr(i).starts_with("||")) {
      const std::size_t end = text.find("||", i + 2);
      if (end != std::string_view::npos && end > i + 2) {
        flush();
        inline_span sp;
        sp.text = std::string(text.substr(i + 2, end - (i + 2)));
        sp.spoiler = true;
        out.push_back(std::move(sp));
        i = end + 2;
        continue;
      }
    }
    // Strikethrough `~~...~~`
    if (text.substr(i).starts_with("~~")) {
      const std::size_t end = text.find("~~", i + 2);
      if (end != std::string_view::npos && end > i + 2) {
        flush();
        inline_span sp;
        sp.text = std::string(text.substr(i + 2, end - (i + 2)));
        sp.strikethrough = true;
        out.push_back(std::move(sp));
        i = end + 2;
        continue;
      }
    }
    // Underline `__...__`
    if (text.substr(i).starts_with("__")) {
      const std::size_t end = text.find("__", i + 2);
      if (end != std::string_view::npos && end > i + 2) {
        flush();
        inline_span sp;
        sp.text = std::string(text.substr(i + 2, end - (i + 2)));
        sp.underline = true;
        out.push_back(std::move(sp));
        i = end + 2;
        continue;
      }
    }
    // Inline code `` `...` ``
    if (text[i] == '`') {
      const std::size_t end = text.find('`', i + 1);
      if (end != std::string_view::npos && end > i + 1) {
        flush();
        inline_span sp;
        sp.text = std::string(text.substr(i + 1, end - (i + 1)));
        sp.code = true;
        out.push_back(std::move(sp));
        i = end + 1;
        continue;
      }
    }
    buf.push_back(text[i++]);
  }
  flush();
  return out;
}

// Parse full Voyage rich message into structured blocks.
[[nodiscard]] inline std::vector<rich_block> parse_rich_message(std::string_view raw) {
  std::vector<rich_block> blocks;
  std::vector<std::string_view> lines;
  std::size_t pos = 0;
  while (pos <= raw.size()) {
    const std::size_t nl = raw.find('\n', pos);
    if (nl == std::string_view::npos) {
      lines.push_back(raw.substr(pos));
      break;
    }
    std::string_view line = raw.substr(pos, nl - pos);
    if (!line.empty() && line.back() == '\r')
      line.remove_suffix(1);
    lines.push_back(line);
    pos = nl + 1;
  }

  std::size_t i = 0;
  while (i < lines.size()) {
    const std::string_view line = lines[i];
    // Fenced code block ```lang
    if (line.starts_with("```")) {
      rich_block b;
      b.kind = block_kind::code_block;
      b.language = std::string(line.substr(3));
      ++i;
      while (i < lines.size() && !lines[i].starts_with("```")) {
        if (!b.raw_text.empty())
          b.raw_text.push_back('\n');
        b.raw_text.append(lines[i++]);
      }
      if (i < lines.size())
        ++i;
      blocks.push_back(std::move(b));
      continue;
    }
    // Voyage multi-line greentext `<<< ... >>>`
    if (line.starts_with("<<<")) {
      rich_block b;
      b.kind = block_kind::greentext;
      b.raw_text = std::string(line.substr(3));
      ++i;
      while (i < lines.size() && !lines[i].starts_with(">>>")) {
        if (!b.raw_text.empty())
          b.raw_text.push_back('\n');
        b.raw_text.append(lines[i++]);
      }
      if (i < lines.size())
        ++i;
      b.spans = parse_inline_spans(b.raw_text);
      blocks.push_back(std::move(b));
      continue;
    }
    // Markdown pipe table
    if (line.starts_with("|") && line.ends_with("|") && line.size() >= 3) {
      rich_block b;
      b.kind = block_kind::table;
      while (i < lines.size() && lines[i].starts_with("|") && lines[i].ends_with("|")) {
        std::vector<std::string> row;
        const std::string_view row_sv = lines[i].substr(1, lines[i].size() - 2);
        std::size_t p = 0;
        bool is_sep = true;
        while (p <= row_sv.size()) {
          const std::size_t bar = row_sv.find('|', p);
          std::string_view cell =
              bar == std::string_view::npos ? row_sv.substr(p) : row_sv.substr(p, bar - p);
          while (!cell.empty() && cell.front() == ' ')
            cell.remove_prefix(1);
          while (!cell.empty() && cell.back() == ' ')
            cell.remove_suffix(1);
          for (char ch : cell)
            if (ch != '-' && ch != ':')
              is_sep = false;
          row.emplace_back(cell);
          if (bar == std::string_view::npos)
            break;
          p = bar + 1;
        }
        if (!is_sep)
          b.table_rows.push_back(std::move(row));
        ++i;
      }
      blocks.push_back(std::move(b));
      continue;
    }
    // Greentext (`>text` with no space) vs standard blockquote (`> text`)
    if (line.starts_with(">")) {
      rich_block b;
      const bool is_green = line.size() > 1 && line[1] != ' ';
      b.kind = is_green ? block_kind::greentext : block_kind::blockquote;
      b.raw_text = std::string(is_green ? line.substr(1) : (line.size() > 2 ? line.substr(2) : ""));
      b.spans = parse_inline_spans(b.raw_text);
      blocks.push_back(std::move(b));
      ++i;
      continue;
    }
    if (!line.empty()) {
      rich_block b;
      b.kind = block_kind::paragraph;
      b.raw_text = std::string(line);
      b.spans = parse_inline_spans(b.raw_text);
      blocks.push_back(std::move(b));
    }
    ++i;
  }
  return blocks;
}

}  // namespace pchat::core::rich_text
