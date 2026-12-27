// SPDX-License-Identifier: AGPL-3.0-only
// M339-M340 tests: Live Sandboxed Agent Worktree Diff Apply & Lossless Rollback:
// path-traversal protection (../../, absolute paths, drive letters), atomic file patching
// from unified diff hunks, new-file creation & cleanup on rollback, and end-to-end C ABI
// diff_apply -> disk mutation -> diff_discard -> byte-exact rollback loop.
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m339_m340;

import std;
import pchat.wm.layout;

namespace {

std::string read_text_file(const std::filesystem::path &p) {
  std::ifstream ifs(p, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
}

void write_text_file(const std::filesystem::path &p, std::string_view text) {
  std::error_code ec;
  if (p.has_parent_path())
    std::filesystem::create_directories(p.parent_path(), ec);
  std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
  ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
}

}  // namespace

extern "C++" int main() {
  using namespace pchat;

  std::error_code ec;
  const auto unique_tag =
      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
  const std::filesystem::path ws_root =
      std::filesystem::temp_directory_path(ec) / ("pchat_m339_ws_" + unique_tag);
  std::filesystem::create_directories(ws_root, ec);
  PCHAT_EXPECT(!ec && std::filesystem::is_directory(ws_root, ec));

  // 1. M339: Strict sandbox path rejection (traversal, absolute, Windows drive).
  {
    const char *evil_diffs[] = {
        "--- a/../../etc/passwd\n+++ b/../../etc/passwd\n@@ -1,1 +1,1 @@\n-root\n+pwned\n",
        "--- a/sub/../../../escape.txt\n+++ b/sub/../../../escape.txt\n@@ -0,0 +1,1 @@\n+x\n",
        "--- /etc/hosts\n+++ /etc/hosts\n@@ -1,1 +1,1 @@\n-a\n+b\n",
        "--- a/C:/Windows/win.ini\n+++ b/C:/Windows/win.ini\n@@ -1,1 +1,1 @@\n-a\n+b\n",
    };
    for (const char *d : evil_diffs) {
      const auto res = wm::rich_canvas::apply_unified_diff_to_workspace(ws_root, d);
      PCHAT_EXPECT(!res.ok);
      PCHAT_EXPECT(res.sandbox_violation);
    }
  }

  // 2. M339: Direct unified diff apply (modify existing + create new file) & lossless rollback.
  {
    const std::filesystem::path target = ws_root / "src" / "hello.txt";
    const std::string original = "alpha\nbeta\ngamma\ndelta\n";
    write_text_file(target, original);

    const std::string mod_diff =
        "--- a/src/hello.txt\n"
        "+++ b/src/hello.txt\n"
        "@@ -2,2 +2,3 @@\n"
        " beta\n"
        "-gamma\n"
        "+GAMMA_PATCHED\n"
        "+epsilon\n";
    const auto res = wm::rich_canvas::apply_unified_diff_to_workspace(ws_root, mod_diff);
    PCHAT_EXPECT(res.ok && !res.sandbox_violation);
    PCHAT_EXPECT(res.existed_before && res.hunks_applied == 1u);
    PCHAT_EXPECT(res.target_rel_path == "src/hello.txt");
    PCHAT_EXPECT(res.backup_content == original);
    PCHAT_EXPECT(read_text_file(target) == "alpha\nbeta\nGAMMA_PATCHED\nepsilon\ndelta\n");

    // Context mismatch must fail cleanly without corrupting disk.
    const std::string bad_ctx =
        "--- a/src/hello.txt\n"
        "+++ b/src/hello.txt\n"
        "@@ -1,1 +1,1 @@\n"
        "-DOES_NOT_EXIST\n"
        "+CORRUPT\n";
    const auto bad_res = wm::rich_canvas::apply_unified_diff_to_workspace(ws_root, bad_ctx);
    PCHAT_EXPECT(!bad_res.ok && !bad_res.sandbox_violation);
    PCHAT_EXPECT(read_text_file(target) == "alpha\nbeta\nGAMMA_PATCHED\nepsilon\ndelta\n");

    // Rollback restores original file byte-for-byte.
    PCHAT_EXPECT(wm::rich_canvas::rollback_unified_diff_backup(
        ws_root, res.target_rel_path, res.backup_content, res.existed_before));
    PCHAT_EXPECT(read_text_file(target) == original);

    // New-file creation & rollback removes the newly created file.
    const std::string new_file_diff =
        "--- /dev/null\n"
        "+++ b/docs/created.md\n"
        "@@ -0,0 +1,2 @@\n"
        "+# Created\n"
        "+Line two\n";
    const auto cres = wm::rich_canvas::apply_unified_diff_to_workspace(ws_root, new_file_diff);
    PCHAT_EXPECT(cres.ok && !cres.existed_before);
    PCHAT_EXPECT(std::filesystem::exists(ws_root / "docs" / "created.md", ec));
    PCHAT_EXPECT(read_text_file(ws_root / "docs" / "created.md") == "# Created\nLine two\n");
    PCHAT_EXPECT(wm::rich_canvas::rollback_unified_diff_backup(
        ws_root, cres.target_rel_path, cres.backup_content, cres.existed_before));
    PCHAT_EXPECT(!std::filesystem::exists(ws_root / "docs" / "created.md", ec));
  }

  // 3. M340: End-to-end C ABI bubble diff_apply -> real disk mutation -> diff_discard -> rollback
  //    + sandbox-escape block via C ABI.
  {
    pchat_ios_engine_init();
    PCHAT_EXPECT(pchat_ios_set_workspace_root(ws_root.string().c_str()) == 1);

    const std::filesystem::path app_file = ws_root / "src" / "live_edit.cc";
    const std::string before = "int v = 1;\nreturn v;\n";
    write_text_file(app_file, before);

    const char *patch_msg =
        "Agent patch ready:\n"
        "--- a/src/live_edit.cc\n"
        "+++ b/src/live_edit.cc\n"
        "@@ -1,2 +1,2 @@\n"
        "-int v = 1;\n"
        "+int v = 42;\n"
        " return v;\n";
    pchat_ios_submit_input(patch_msg);
    const std::size_t idx = pchat_ios_bubble_count() - 1u;

    const std::string ap = pchat_ios_bubble_action(idx, "diff_apply");
    PCHAT_EXPECT(ap == "diff:applied");
    PCHAT_EXPECT(read_text_file(app_file) == "int v = 42;\nreturn v;\n");

    const std::string ds = pchat_ios_bubble_action(idx, "diff_discard");
    PCHAT_EXPECT(ds == "diff:discarded");
    PCHAT_EXPECT(read_text_file(app_file) == before);

    // Malicious path-traversal diff bubble must be blocked and leave status "blocked".
    const char *evil_msg =
        "--- a/../../outside.txt\n"
        "+++ b/../../outside.txt\n"
        "@@ -0,0 +1,1 @@\n"
        "+bad\n";
    pchat_ios_submit_input(evil_msg);
    const std::size_t evil_idx = pchat_ios_bubble_count() - 1u;
    const std::string blk = pchat_ios_bubble_action(evil_idx, "diff_apply");
    PCHAT_EXPECT(blk == "diff:blocked");
    const std::string blk_json = pchat_ios_bubble_json(evil_idx);
    PCHAT_EXPECT(blk_json.find("\"diff_status\":\"blocked\"") != std::string::npos);
  }

  std::filesystem::remove_all(ws_root, ec);
  return pchat::test::finish("m339_m340");
}
