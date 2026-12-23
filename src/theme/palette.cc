// SPDX-License-Identifier: AGPL-3.0-only
// pchat.theme.palette -- Voyage-inspired theme system: Dark (default), Pure Black
// OLED, and Light surfaces; 30-color accent picker with monochrome semantic split;
// 8 deterministic MXID sender colors; power-level name colors; and RLO bidi defense.
export module pchat.theme.palette;

import std;

export namespace pchat::theme {

using argb = std::uint32_t;

enum class surface_mode : std::uint8_t {
  dark = 0,       // Voyage / SchildiChat Dark (#212121 / #303030)
  pure_black = 1, // Voyage OLED Pure Black (#000000, incoming #161616, outgoing #0D0D0D)
  light = 2,      // Voyage / SchildiChat Light (#FAFAFA / #FFFFFF)
};

enum class accent_preset : std::uint8_t {
  cyan = 0,       // Voyage default (#00BCD4)
  element = 1,    // #0DBD8B
  teal = 2,       // #008577
  turquoise = 3,  // #00C1C1
  blue = 4,       // #2196F3
  bluelight = 5,  // #03A9F4
  denim = 6,      // #1560BD
  indigo = 7,     // #5C6BC0
  purple = 8,     // #673AB7
  violet = 9,     // #8B5CF6
  lavender = 10,  // #A78BFA
  periwinkle = 11,// #6366F1
  pink = 12,      // #E91E63
  magenta = 13,   // #EC4899
  rose = 14,      // #FB7185
  carnation = 15, // #FB83B2
  red = 16,       // #FF0000
  lava = 17,      // #B20120
  vibecoder = 18, // #DE7356
  orange = 19,    // #FF9800
  amber = 20,     // #FFA000
  peach = 21,     // #FDBA74
  yellow = 22,    // #FBC02D
  gold = 23,      // #CFB53B
  lime = 24,      // #C0CA33
  green = 25,     // #8BC34A
  greendark = 26, // #4CAF50
  slate = 27,     // #64748B
  white = 28,     // #FFFFFF (monochrome)
  black = 29,     // #000000 (monochrome)
};

struct accent_entry {
  accent_preset preset;
  argb color;
  std::string_view name;
};

inline constexpr std::array<accent_entry, 30> voyage_accents = {{
    {accent_preset::cyan, 0xFF00BCD4u, "Cyan"},
    {accent_preset::element, 0xFF0DBD8Bu, "Element"},
    {accent_preset::teal, 0xFF008577u, "Teal"},
    {accent_preset::turquoise, 0xFF00C1C1u, "Turquoise"},
    {accent_preset::blue, 0xFF2196F3u, "Blue"},
    {accent_preset::bluelight, 0xFF03A9F4u, "Light Blue"},
    {accent_preset::denim, 0xFF1560BDu, "Denim"},
    {accent_preset::indigo, 0xFF5C6BC0u, "Indigo"},
    {accent_preset::purple, 0xFF673AB7u, "Purple"},
    {accent_preset::violet, 0xFF8B5CF6u, "Violet"},
    {accent_preset::lavender, 0xFFA78BFAu, "Lavender"},
    {accent_preset::periwinkle, 0xFF6366F1u, "Periwinkle"},
    {accent_preset::pink, 0xFFE91E63u, "Pink"},
    {accent_preset::magenta, 0xFFEC4899u, "Magenta"},
    {accent_preset::rose, 0xFFFB7185u, "Rose"},
    {accent_preset::carnation, 0xFFFB83B2u, "Carnation"},
    {accent_preset::red, 0xFFFF0000u, "Red"},
    {accent_preset::lava, 0xFFB20120u, "Lava"},
    {accent_preset::vibecoder, 0xFFDE7356u, "Vibecoder"},
    {accent_preset::orange, 0xFFFF9800u, "Orange"},
    {accent_preset::amber, 0xFFFFA000u, "Amber"},
    {accent_preset::peach, 0xFFFDBA74u, "Peach"},
    {accent_preset::yellow, 0xFFFBC02Du, "Yellow"},
    {accent_preset::gold, 0xFFCFB53Bu, "Gold"},
    {accent_preset::lime, 0xFFC0CA33u, "Lime"},
    {accent_preset::green, 0xFF8BC34Au, "Green"},
    {accent_preset::greendark, 0xFF4CAF50u, "Dark Green"},
    {accent_preset::slate, 0xFF64748Bu, "Slate"},
    {accent_preset::white, 0xFFFFFFFFu, "White"},
    {accent_preset::black, 0xFF000000u, "Black"},
}};

// Voyage 8 deterministic MXID username colors.
inline constexpr std::array<argb, 8> mxid_colors = {
    0xFF4189C9u, 0xFFAA43A7u, 0xFF48A188u, 0xFFB3526Du,
    0xFFBE6A31u, 0xFF299EA0u, 0xFF5C57DFu, 0xFF69A011u,
};

[[nodiscard]] constexpr argb accent_color_of(accent_preset preset) noexcept {
  for (const auto &e : voyage_accents)
    if (e.preset == preset)
      return e.color;
  return 0xFF00BCD4u;
}

[[nodiscard]] constexpr argb mxid_color_for(std::string_view user_id) noexcept {
  std::uint32_t hash = 0;
  for (unsigned char c : user_id)
    hash = hash * 31u + c;
  return mxid_colors[hash % mxid_colors.size()];
}

// Voyage / SchildiChat power-level username tinting.
[[nodiscard]] constexpr argb power_level_color(std::int32_t level) noexcept {
  if (level >= 100)
    return 0xFFF44336u;
  if (level >= 95)
    return 0xFFFF5722u;
  if (level >= 51)
    return 0xFF03A9F4u;
  if (level >= 50)
    return 0xFF2196F3u;
  if (level >= 1)
    return 0xFFCDDC39u;
  return 0xFF8BC34Au;
}

[[nodiscard]] constexpr double relative_luminance(argb c) noexcept {
  const double r = static_cast<double>((c >> 16) & 0xFFu) / 255.0;
  const double g = static_cast<double>((c >> 8) & 0xFFu) / 255.0;
  const double b = static_cast<double>(c & 0xFFu) / 255.0;
  return 0.2126 * r + 0.7152 * g + 0.0722 * b;
}

struct palette {
  argb canvas = 0xFF212121u;          // Main room background
  argb rail = 0xFF181818u;            // Left spaces rail
  argb sidebar = 0xFF282828u;         // Room list surface
  argb toolbar = 0xFF303030u;         // Top header / WM pane header
  argb surface_raised = 0xFF3A3A3Au;  // Active row / floating chip / code block
  argb bubble_in = 0xFF303030u;       // Incoming human message bubble
  argb bubble_out = 0xFF173D44u;      // Outgoing message bubble
  argb composer_bg = 0xFF252525u;     // Classic flat composer bar
  argb divider = 0x1FFFFFFFu;         // Thin hairline separator
  argb wm_divider = 0xFF3F3F3Fu;      // Quasi-WM split divider
  argb wm_focus_ring = 0xFF00BCD4u;   // Active WM pane highlight
  argb text_primary = 0xFFFFFFFFu;
  argb text_secondary = 0xB3FFFFFFu;
  argb text_tertiary = 0x80FFFFFFu;
  argb accent = 0xFF00BCD4u;          // Foreground tint (vctr_accent)
  argb accent_fill = 0xFF00BCD4u;     // Button/badge fill (vctr_accent_fill)
  argb on_accent = 0xFF001417u;       // Foreground over accent_fill
  argb unread_bg = 0xFF00BCD4u;
  argb unread_fg = 0xFF001417u;
  argb highlight_bg = 0xFFFF5252u;
  argb thought_green = 0xFF81C784u;   // Folded agent thinking / greentext
  argb badge_matrix = 0xFF0DBD8Bu;
  argb badge_irc = 0xFFFF9800u;
  argb badge_xmpp = 0xFF2196F3u;
  argb badge_agent = 0xFFAB47BCu;
  argb error = 0xFFEF5350u;
  argb warning = 0xFFFFB74Du;
  argb ok = 0xFF66BB6Au;
};

[[nodiscard]] constexpr palette build_palette(surface_mode mode,
                                              accent_preset preset = accent_preset::cyan) noexcept {
  palette p;
  const argb raw_accent = accent_color_of(preset);
  const bool dark_bg = (mode != surface_mode::light);

  if (mode == surface_mode::dark) {
    p.canvas = 0xFF212121u;
    p.rail = 0xFF171717u;
    p.sidebar = 0xFF262626u;
    p.toolbar = 0xFF303030u;
    p.surface_raised = 0xFF3B3B3Bu;
    p.bubble_in = 0xFF303030u;
    p.bubble_out = 0xFF163B42u;
    p.composer_bg = 0xFF252525u;
    p.divider = 0x1FFFFFFFu;
    p.wm_divider = 0xFF424242u;
    p.text_primary = 0xFFFFFFFFu;
    p.text_secondary = 0xB3FFFFFFu;
    p.text_tertiary = 0x80FFFFFFu;
    p.thought_green = 0xFF81C784u;
  } else if (mode == surface_mode::pure_black) {
    p.canvas = 0xFF000000u;
    p.rail = 0xFF000000u;
    p.sidebar = 0xFF080808u;
    p.toolbar = 0xFF0E0E0Eu;
    p.surface_raised = 0xFF1A1A1Au;
    p.bubble_in = 0xFF161616u;
    p.bubble_out = 0xFF0D0D0Du;
    p.composer_bg = 0xFF050505u;
    p.divider = 0x26FFFFFFu;
    p.wm_divider = 0xFF222222u;
    p.text_primary = 0xFFFFFFFFu;
    p.text_secondary = 0xB3FFFFFFu;
    p.text_tertiary = 0x80FFFFFFu;
    p.thought_green = 0xFF69F0AEu;
  } else {
    p.canvas = 0xFFFAFAFAu;
    p.rail = 0xFFECECECu;
    p.sidebar = 0xFFF5F5F5u;
    p.toolbar = 0xFFFFFFFFu;
    p.surface_raised = 0xFFE8E8E8u;
    p.bubble_in = 0xFFFFFFFFu;
    p.bubble_out = 0xFFD9F3F7u;
    p.composer_bg = 0xFFFFFFFFu;
    p.divider = 0x1F000000u;
    p.wm_divider = 0xFFD0D0D0u;
    p.text_primary = 0xDE000000u;
    p.text_secondary = 0x8A000000u;
    p.text_tertiary = 0x4C000000u;
    p.thought_green = 0xFF2E7D32u;
  }

  // Voyage monochrome accent semantic split (vctr_accent vs vctr_accent_fill vs on_accent).
  p.accent_fill = raw_accent;
  if (preset == accent_preset::black && dark_bg)
    p.accent = 0xFFFFFFFFu;
  else if (preset == accent_preset::white && !dark_bg)
    p.accent = 0xFF000000u;
  else
    p.accent = raw_accent;

  p.on_accent = relative_luminance(p.accent_fill) > 0.45 ? 0xFF000000u : 0xFFFFFFFFu;
  p.unread_bg = p.accent_fill;
  p.unread_fg = p.on_accent;
  p.wm_focus_ring = p.accent;
  return p;
}

// Voyage RLO bidi-spoofing defense: replace hostile Unicode bidirectional
// override/isolate control codepoints (U+202A..U+202E, U+2066..U+2069) with a
// visible placeholder box while leaving legitimate RTL text untouched.
[[nodiscard]] inline std::string sanitize_bidi_overrides(std::string_view input) {
  std::string out;
  out.reserve(input.size());
  for (std::size_t i = 0; i < input.size();) {
    const unsigned char b0 = static_cast<unsigned char>(input[i]);
    if (b0 == 0xE2u && i + 2 < input.size()) {
      const unsigned char b1 = static_cast<unsigned char>(input[i + 1]);
      const unsigned char b2 = static_cast<unsigned char>(input[i + 2]);
      const bool is_override = (b1 == 0x80u && b2 >= 0xAAu && b2 <= 0xAEu);
      const bool is_isolate = (b1 == 0x81u && b2 >= 0xA6u && b2 <= 0xA9u);
      if (is_override || is_isolate) {
        out += "[BIDI]";
        i += 3;
        continue;
      }
    }
    out.push_back(input[i++]);
  }
  return out;
}

}  // namespace pchat::theme
