// SPDX-License-Identifier: AGPL-3.0-only
// M355-M357 tests: hover-reveal action pills and emoji reactions on macOS, live autocomplete
// strip plus wheel-aware jump pill on Win32, and inline one-tap bubble actions plus a native
// long-press context menu on iOS/iPadOS.
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m355_m356;

import std;

namespace {

std::string read_all(const std::filesystem::path &p) {
  std::ifstream ifs(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

std::filesystem::path find_repo_root() {
  std::error_code ec;
  for (const auto &cand : {std::filesystem::path("."), std::filesystem::path(".."),
                           std::filesystem::path("../..")}) {
    if (std::filesystem::exists(cand / "macos" / "macos_app.m", ec) && !ec)
      return cand;
  }
  return {};
}

}  // namespace

extern "C++" int main() {
  pchat_ios_engine_init();

  // 1. M355: arbitrary reaction keys are accepted (emoji pill bar), +1 keeps working.
  {
    pchat_ios_submit_input("Reaction target message");
    const std::size_t idx = pchat_ios_bubble_count() - 1u;
    const std::string heart = pchat_ios_bubble_action(idx, "react:heart");
    PCHAT_EXPECT(heart == "reacted:heart");
    const std::string fire = pchat_ios_bubble_action(idx, "react:fire");
    PCHAT_EXPECT(fire == "reacted:fire");
    const std::string plus = pchat_ios_bubble_action(idx, "react_plus1");
    PCHAT_EXPECT(plus == "reacted:+1");
    const std::string bj = pchat_ios_bubble_json(idx);
    PCHAT_EXPECT(bj.find("heart") != std::string::npos);
    PCHAT_EXPECT(bj.find("fire") != std::string::npos);
    PCHAT_EXPECT(bj.find("+1") != std::string::npos);
  }

  // 2. M355-M357: cross-shell source invariants.
  const auto root = find_repo_root();
  if (!root.empty()) {
    const std::string mac = read_all(root / "macos" / "macos_app.m");
    PCHAT_EXPECT(mac.find("@interface PChatHoverView") != std::string::npos);
    PCHAT_EXPECT(mac.find("NSTrackingMouseEnteredAndExited") != std::string::npos);
    PCHAT_EXPECT(mac.find("onBubbleReactKey:") != std::string::npos);
    PCHAT_EXPECT(mac.find("weakPillBar.hidden") != std::string::npos);
    PCHAT_EXPECT(mac.find("- (void)concludeDragOperation:") != std::string::npos);
    PCHAT_EXPECT(mac.find("self.layer.borderWidth = 2.0;") != std::string::npos);

    const std::string win = read_all(root / "win32" / "win32_app.cc");
    PCHAT_EXPECT(win.find("void refresh_ac_chips(HWND hwnd)") != std::string::npos);
    PCHAT_EXPECT(win.find("void apply_ac_chip(HWND hwnd, int slot)") != std::string::npos);
    PCHAT_EXPECT(win.find("case WM_MOUSEWHEEL:") != std::string::npos);
    PCHAT_EXPECT(win.find("kIdAcChip0") != std::string::npos);
    PCHAT_EXPECT(win.find("refresh_ac_chips(hwnd);") != std::string::npos);

    const std::string ios = read_all(root / "ios" / "ios_app.m");
    PCHAT_EXPECT(ios.find("@property(strong, nonatomic) UIStackView *actionsRow;") !=
                 std::string::npos);
    PCHAT_EXPECT(ios.find("- (void)onInlineActionTapped:") != std::string::npos);
    PCHAT_EXPECT(ios.find("UIContextMenuConfiguration") != std::string::npos);
    PCHAT_EXPECT(ios.find("self.actionsHeightConstraint.constant =") != std::string::npos);
    PCHAT_EXPECT(ios.find("accessibilityIdentifier = act[1]") != std::string::npos);
  }

  return pchat::test::finish("m355_m356");
}
