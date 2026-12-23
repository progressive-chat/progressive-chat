// SPDX-License-Identifier: AGPL-3.0-only
// pchat.ui:icons -- Vector icons for Voyage composer, spaces rail, and Quasi-WM.
export module pchat.ui:icons;

import std;
import skiff.nodes.icon;

export namespace pchat::ui::icons {

namespace nodes = skiff::nodes;
namespace marks = nodes::mark;
namespace steps = nodes::path_step;

[[nodiscard]] inline nodes::IconShape menu() {
  return {{{marks::line{-7.0f, -4.5f, 7.0f, -4.5f}, 1.8f},
           {marks::line{-7.0f, 0.0f, 7.0f, 0.0f}, 1.8f},
           {marks::line{-7.0f, 4.5f, 7.0f, 4.5f}, 1.8f}}};
}

[[nodiscard]] inline nodes::IconShape plus() {
  return {{{marks::line{-6.0f, 0.0f, 6.0f, 0.0f}, 1.8f},
           {marks::line{0.0f, -6.0f, 0.0f, 6.0f}, 1.8f}}};
}

[[nodiscard]] inline nodes::IconShape close() {
  return {{{marks::line{-5.5f, -5.5f, 5.5f, 5.5f}, 1.8f},
           {marks::line{-5.5f, 5.5f, 5.5f, -5.5f}, 1.8f}}};
}

// Voyage classic paper-plane send icon.
[[nodiscard]] inline nodes::IconShape send() {
  return {{{marks::path{{steps::move{-7.5f, -3.0f}, steps::line{8.0f, -6.5f},
                         steps::line{8.0f, 6.5f}, steps::line{-7.5f, 3.0f}, steps::close{}}},
            0.0f, true}}};
}

// Horizontal split icon (Left | Right).
[[nodiscard]] inline nodes::IconShape split_h() {
  return {{{marks::rect{-7.0f, -6.0f, 7.0f, 6.0f, 1.5f}, 1.5f},
           {marks::line{0.0f, -6.0f, 0.0f, 6.0f}, 1.5f}}};
}

// Vertical split icon (Top / Bottom).
[[nodiscard]] inline nodes::IconShape split_v() {
  return {{{marks::rect{-7.0f, -6.0f, 7.0f, 6.0f, 1.5f}, 1.5f},
           {marks::line{-7.0f, 0.0f, 7.0f, 0.0f}, 1.5f}}};
}

// Maximize / restore square.
[[nodiscard]] inline nodes::IconShape maximize() {
  return {{{marks::rect{-6.0f, -6.0f, 6.0f, 6.0f, 1.5f}, 1.7f}}};
}

// Sun/Moon surface theme icon.
[[nodiscard]] inline nodes::IconShape theme_toggle() {
  return {{{marks::circle{0.0f, 0.0f, 5.5f}, 1.7f},
           {marks::line{0.0f, -5.5f, 0.0f, 5.5f}, 1.5f}}};
}

// Context meter ring for agent sessions.
[[nodiscard]] inline nodes::IconShape context_ring(float fill_ratio, std::uint32_t track,
                                                   std::uint32_t active) {
  nodes::IconShape out{{{marks::circle{0.0f, 0.0f, 6.5f}, 2.2f, false, track}}};
  const float clamped = std::clamp(fill_ratio, 0.0f, 1.0f);
  if (clamped > 0.0f) {
    out.marks.push_back(
        {marks::arc{-6.5f, -6.5f, 6.5f, 6.5f, -90.0f, clamped * 360.0f}, 2.2f, false, active});
  }
  return out;
}

}  // namespace pchat::ui::icons
