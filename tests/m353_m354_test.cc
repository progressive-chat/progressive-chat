// SPDX-License-Identifier: AGPL-3.0-only
// M353-M354 tests: zero-raw-JSON human surfaces (media lightbox digest, spaces tree,
// call grid, quick switch) and Voyage Skia 10/10 chrome polish (pane header overlap fix,
// Clean-mode advanced-chrome hiding, live sidebar quick-filter chips).
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m353_m354;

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
    if (std::filesystem::exists(cand / "src" / "ui" / "window.cc", ec) && !ec)
      return cand;
  }
  return {};
}

}  // namespace

extern "C++" int main() {
  pchat_ios_engine_init();

  // 1. M353: media lightbox state is summarized as human text (never raw JSON braces).
  {
    (void)pchat_ios_open_media_lightbox("");
    const std::string lb = pchat_ios_human_summary("lightbox");
    PCHAT_EXPECT(lb.find('{') == std::string::npos);
    PCHAT_EXPECT(lb.find("Media Lightbox") != std::string::npos);
    (void)pchat_ios_lightbox_action("zoom_in");
    const std::string lb_zoom = pchat_ios_human_summary("lightbox");
    PCHAT_EXPECT(lb_zoom.find("Zoom:") != std::string::npos);
    PCHAT_EXPECT(lb_zoom.find("125%") != std::string::npos);
    (void)pchat_ios_lightbox_action("rotate");
    const std::string lb_rot = pchat_ios_human_summary("lightbox");
    PCHAT_EXPECT(lb_rot.find("Rotation: 90 deg") != std::string::npos);
    (void)pchat_ios_lightbox_action("close");
    const std::string lb_closed = pchat_ios_human_summary("lightbox");
    PCHAT_EXPECT(lb_closed.find("closed") != std::string::npos);
  }

  // 2. M353: spaces tree, call grid and quick switch panels stay brace-free.
  {
    const std::string sp = pchat_ios_human_summary("space_tree");
    PCHAT_EXPECT(!sp.empty());
    PCHAT_EXPECT(sp.find('{') == std::string::npos);
    const std::string call = pchat_ios_human_summary("call");
    PCHAT_EXPECT(!call.empty());
    PCHAT_EXPECT(call.find('{') == std::string::npos);
    const std::string qs = pchat_ios_human_summary("quick_switch");
    PCHAT_EXPECT(!qs.empty());
    PCHAT_EXPECT(qs.find('{') == std::string::npos);
  }

  // 3. M354: cross-shell source invariants for the polish batch.
  const auto root = find_repo_root();
  if (!root.empty()) {
    const std::string skia = read_all(root / "src" / "ui" / "window.cc");
    // Pane header overlap: tab-cycle pill shifts left of the members pill.
    PCHAT_EXPECT(skia.find("show_members ? -212.0f : -168.0f") != std::string::npos);
    // Clean mode hides tiling tools (advanced chrome) in the pane header.
    PCHAT_EXPECT(skia.find("if (show_adv && pane.bounds.w >= 390.0f)") != std::string::npos);
    PCHAT_EXPECT(skia.find("if (show_members) {") != std::string::npos);
    // Live sidebar quick filters wired to the engine state.
    PCHAT_EXPECT(skia.find("quick_filter_chips") != std::string::npos);
    PCHAT_EXPECT(skia.find("select_sidebar_filter_req") != std::string::npos);
    PCHAT_EXPECT(skia.find("room_matches_sidebar_query(room, canvas_info.sidebar_filter)") !=
                 std::string::npos);

    const std::string mac = read_all(root / "macos" / "macos_app.m");
    PCHAT_EXPECT(mac.find("pchat_ios_human_summary(\"lightbox\")") != std::string::npos);
    PCHAT_EXPECT(mac.find("pchat_ios_human_summary(\"space_tree\")") != std::string::npos);
    PCHAT_EXPECT(mac.find("pchat_ios_media_lightbox_json") == std::string::npos);

    const std::string win = read_all(root / "win32" / "win32_app.cc");
    PCHAT_EXPECT(win.find("pchat_ios_human_summary(\"quick_switch\")") != std::string::npos);

    const std::string reqs = read_all(root / "src" / "app" / "requests.cc");
    const std::string prog = read_all(root / "src" / "app" / "program.cc");
    PCHAT_EXPECT(reqs.find("select_sidebar_filter_req") != std::string::npos);
    PCHAT_EXPECT(prog.find("sidebar_filter_ = r.filter") != std::string::npos);
  }

  return pchat::test::finish("m353_m354");
}
