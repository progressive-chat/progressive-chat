// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 201 + Milestone 202 (109th Headless C++26 CTest Suite):
//   * M201: Pure C++26 Live Workspace File Explorer Tree (`workspace_file_tree`: sandboxed scan,
//           file-type badges C++/ObjC/Py/CMake/MD/JSON/DIR, expand/collapse folders, fuzzy filter,
//           traversal-guarded file preview & canonical JSON)
//   * M202: Interactive Agent Mission Control Overlay (`swarm_ecosystem_overlay`: Build/Plan/Explore
//           mode buttons, live Snapshot & FS Rescan buttons) & Shared C ABI
//           (`pchat_ios_workspace_files_json`, `pchat_ios_cycle_agent_mode`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m201_m202;

import std;
import pchat.agent.workspace;

using namespace pchat;

extern "C++" int main() {
  // 1. M201: Workspace File Explorer Tree (scan, badges, collapse, filter, sandbox preview).
  {
    const auto tmp = std::filesystem::temp_directory_path() / "pchat_m201_filetree_ws";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp / "src" / "ui", ec);
    std::filesystem::create_directories(tmp / ".git", ec);
    {
      std::ofstream(tmp / "CMakeLists.txt") << "cmake_minimum_required(VERSION 4.0)\n";
      std::ofstream(tmp / "src" / "ui" / "window.cc") << "// Voyage UI\nint ui_ok = 1;\n";
      std::ofstream(tmp / "README.md") << "# Progressive Chat\n";
      std::ofstream(tmp / ".git" / "HEAD") << "ref: refs/heads/main\n";
    }

    agent::workspace::workspace_file_tree ft;
    ft.scan(tmp);
    PCHAT_EXPECT(ft.total_entries() >= 5u);  // src, src/ui, window.cc, CMakeLists.txt, README.md

    const auto all_vis = ft.visible_entries();
    bool saw_cpp = false;
    bool saw_cmake = false;
    bool saw_git = false;
    for (const auto &e : all_vis) {
      if (e.rel_path == "src/ui/window.cc" && e.badge == "C++")
        saw_cpp = true;
      if (e.rel_path == "CMakeLists.txt" && e.badge == "CMake")
        saw_cmake = true;
      if (e.rel_path.find(".git") != std::string::npos)
        saw_git = true;
    }
    PCHAT_EXPECT(saw_cpp && saw_cmake && !saw_git);

    // Collapsing "src" hides "src/ui" and "src/ui/window.cc".
    PCHAT_EXPECT(!ft.toggle_dir("src"));
    const auto collapsed = ft.visible_entries();
    PCHAT_EXPECT(collapsed.size() < all_vis.size());

    // Fuzzy filter still locates "window.cc" cleanly.
    const auto filt = ft.visible_entries("window");
    PCHAT_EXPECT(filt.size() == 1u && filt[0].badge == "C++");

    // Sandboxed preview succeeds on valid relative path and rejects traversal!
    const auto pv = ft.preview_file("src/ui/window.cc", 10u);
    PCHAT_EXPECT(pv.has_value() && pv->find("Voyage UI") != std::string::npos);
    PCHAT_EXPECT(!ft.preview_file("../etc/passwd", 10u).has_value());

    const std::string js = ft.serialize_json("window");
    PCHAT_EXPECT(js.find("\"badge\":\"C++\"") != std::string::npos);
    std::filesystem::remove_all(tmp, ec);
  }

  // 2. M202: Shared C ABI Agent Mode Cycling & Workspace File Tree JSON.
  {
    pchat_ios_engine_init();
    const std::string m0 = pchat_ios_agent_mode();
    const std::string m1 = pchat_ios_cycle_agent_mode();
    const std::string m2 = pchat_ios_cycle_agent_mode();
    const std::string m3 = pchat_ios_cycle_agent_mode();
    PCHAT_EXPECT(m0 != m1 && m1 != m2 && m3 == m0);

    const std::string wf = pchat_ios_workspace_files_json("");
    PCHAT_EXPECT(wf.find("\"entries\":[") != std::string::npos);
  }

  return pchat::test::finish("m201_m202");
}
