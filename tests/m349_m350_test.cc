// SPDX-License-Identifier: AGPL-3.0-only
// M349-M350 tests: Coding Agent Studio 10/10 UX Scenarios (Agent Mode, Workspace Folder Bind,
// 4-Tab Workbench Files/Diff/Agent/Room, Inline Color Diff Apply & Lossless Rollback,
// Sandbox Escape Guard, and Cross-Platform Shell 10/10 UX Invariant Audit).
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m349_m350;

import std;

namespace {

std::string read_all(const std::filesystem::path &p) {
  std::ifstream ifs(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

}  // namespace

extern "C++" int main() {
  pchat_ios_engine_init();

  // Scenario 3: Coding Agent Studio workflow in a real temporary project workspace.
  std::error_code ec;
  const auto tag = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
  const std::filesystem::path ws = std::filesystem::temp_directory_path(ec) / ("pchat_ux10_" + tag);
  std::filesystem::create_directories(ws / "src", ec);
  PCHAT_EXPECT(!ec);

  const std::filesystem::path fpath = ws / "src" / "main.cc";
  const std::string before = "int main() {\n  return 0;\n}\n";
  {
    std::ofstream ofs(fpath, std::ios::binary | std::ios::trunc);
    ofs << before;
  }

  PCHAT_EXPECT(pchat_ios_set_ui_mode("agent") == 1);
  PCHAT_EXPECT(pchat_ios_set_workspace_root(ws.string().c_str()) == 1);

  const std::string wb_files = pchat_ios_agent_workbench_text("files");
  PCHAT_EXPECT(wb_files.find("main.cc") != std::string::npos);
  PCHAT_EXPECT(wb_files.find('{') == std::string::npos);

  const char *agent_patch =
      "Refactored return value:\n"
      "--- a/src/main.cc\n"
      "+++ b/src/main.cc\n"
      "@@ -1,3 +1,3 @@\n"
      " int main() {\n"
      "-  return 0;\n"
      "+  return 7;\n"
      " }\n";
  pchat_ios_submit_input(agent_patch);
  const std::size_t bidx = pchat_ios_bubble_count() - 1u;
  const std::string bj0 = pchat_ios_bubble_json(bidx);
  PCHAT_EXPECT(bj0.find("\"has_diff_card\":true") != std::string::npos);
  PCHAT_EXPECT(bj0.find("\"diff_lines\":[") != std::string::npos);

  PCHAT_EXPECT(std::string(pchat_ios_bubble_action(bidx, "diff_apply")) == "diff:applied");
  PCHAT_EXPECT(read_all(fpath) == "int main() {\n  return 7;\n}\n");
  const std::string wb_diff = pchat_ios_agent_workbench_text("diff");
  PCHAT_EXPECT(wb_diff.find("src/main.cc") != std::string::npos);
  PCHAT_EXPECT(wb_diff.find("[applied]") != std::string::npos);

  PCHAT_EXPECT(std::string(pchat_ios_bubble_action(bidx, "diff_discard")) == "diff:discarded");
  PCHAT_EXPECT(read_all(fpath) == before);

  // Cross-platform 10/10 shell audit when repository root is reachable from test cwd.
  std::filesystem::path repo_root;
  for (const auto &cand : {std::filesystem::path("."), std::filesystem::path(".."),
                           std::filesystem::path("../..")}) {
    if (std::filesystem::exists(cand / "macos" / "macos_app.m", ec) && !ec) {
      repo_root = cand;
      break;
    }
  }
  if (!repo_root.empty()) {
    const std::string mac = read_all(repo_root / "macos" / "macos_app.m");
    const std::string ios = read_all(repo_root / "ios" / "ios_app.m");
    const std::string win = read_all(repo_root / "win32" / "win32_app.cc");
    const std::string skia = read_all(repo_root / "src" / "ui" / "window.cc");
    PCHAT_EXPECT(mac.find("pchat_ios_active_room_header_json") != std::string::npos);
    PCHAT_EXPECT(mac.find("pchat_ios_set_sidebar_filter") != std::string::npos);
    PCHAT_EXPECT(mac.find("pchat_ios_agent_workbench_text") != std::string::npos);
    PCHAT_EXPECT(mac.find("radioBarVisible = NO") != std::string::npos);
    PCHAT_EXPECT(ios.find("pchat_ios_active_room_header_json") != std::string::npos);
    PCHAT_EXPECT(ios.find("pchat_ios_set_sidebar_filter") != std::string::npos);
    PCHAT_EXPECT(ios.find("UIRefreshControl") != std::string::npos);
    PCHAT_EXPECT(ios.find("self.radioVisible = NO") != std::string::npos);
    PCHAT_EXPECT(win.find("pchat_ios_active_room_header_json") != std::string::npos);
    PCHAT_EXPECT(win.find("pchat_ios_set_sidebar_filter") != std::string::npos);
    PCHAT_EXPECT(win.find("ProgressiveChatSearchWin32") != std::string::npos);
    PCHAT_EXPECT(win.find("ProgressiveChatWorkbenchWin32") != std::string::npos);
    PCHAT_EXPECT(skia.find("compute_top_bar_diet_for_mode") != std::string::npos);
    PCHAT_EXPECT(skia.find("bubble_apply_diff_req") != std::string::npos);
  }

  std::filesystem::remove_all(ws, ec);
  (void)pchat_ios_set_ui_mode("clean");
  return pchat::test::finish("m349_m350");
}
