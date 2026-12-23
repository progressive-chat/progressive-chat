// SPDX-License-Identifier: AGPL-3.0-only
// Unit tests for Layer 5 Voyage theme palettes, monochrome split, and RLO defense.
module;
#include "tests.h"

export module pchat.test.theme;

import std;
import pchat.theme.palette;

int main() {
  using namespace pchat::theme;

  // Default Voyage Dark + Cyan
  const palette dark_cyan = build_palette(surface_mode::dark, accent_preset::cyan);
  PCHAT_EXPECT(dark_cyan.canvas == 0xFF212121u);
  PCHAT_EXPECT(dark_cyan.accent == 0xFF00BCD4u);

  // Pure Black OLED
  const palette oled = build_palette(surface_mode::pure_black, accent_preset::black);
  PCHAT_EXPECT(oled.canvas == 0xFF000000u);
  PCHAT_EXPECT(oled.bubble_in == 0xFF161616u);
  PCHAT_EXPECT(oled.bubble_out == 0xFF0D0D0Du);
  // Monochrome black accent flips foreground accent to white on dark surfaces
  PCHAT_EXPECT(oled.accent == 0xFFFFFFFFu && oled.accent_fill == 0xFF000000u);

  // Light theme monochrome white accent flips foreground accent to black
  const palette light_white = build_palette(surface_mode::light, accent_preset::white);
  PCHAT_EXPECT(light_white.accent == 0xFF000000u && light_white.accent_fill == 0xFFFFFFFFu);

  // Deterministic MXID colors & power-level colors
  PCHAT_EXPECT(mxid_color_for("@alice:matrix.org") == mxid_color_for("@alice:matrix.org"));
  PCHAT_EXPECT(power_level_color(100) == 0xFFF44336u);

  // Voyage RLO spoofing defense (U+202E = E2 80 AE)
  const std::string spoof = std::string("invoice_") + "\xE2\x80\xAE" + "gpj.exe";
  const std::string safe = sanitize_bidi_overrides(spoof);
  PCHAT_EXPECT(safe == "invoice_[BIDI]gpj.exe");

  return pchat::test::finish("pchat-theme-test");
}
