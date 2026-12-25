// SPDX-License-Identifier: AGPL-3.0-only
// pchat.agent.executor -- Pure C++26 sandboxed local/workspace agent tool
// executor, unified diff generator, and Cordis-governed multi-step tool loop
// (0% Rust; enforces workspace confinement, monotonic anti-CVE-2026-82533
// approval gates, doom-loop detection, and protected artifact guards).
module;
#if defined(__APPLE__)
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE 1
#endif
#include <TargetConditionals.h>
#elif !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif
#include <cstdio>
#include <stdio.h>
#if defined(_WIN32)
#define PCHAT_POPEN _popen
#define PCHAT_PCLOSE _pclose
#else
#define PCHAT_POPEN popen
#define PCHAT_PCLOSE pclose
#endif

export module pchat.agent.executor;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.agent.harness;
import pchat.agent.cordis;
import pchat.agent.protocols;

export namespace pchat::agent::exec {

namespace json = pchat::core::json;

struct tool_execution_result {
  bool ok = false;
  permission_verdict verdict = permission_verdict::allow;
  int exit_code = 0;
  std::string output;
  std::string diff_text;
  std::string error;
};

// Strictly confine relative paths inside workspace_root (blocks `../` & external paths).
[[nodiscard]] inline std::optional<std::filesystem::path> resolve_sandboxed_path(
    const std::filesystem::path &workspace_root, std::string_view rel_or_subpath) {
  if (workspace_root.empty() || rel_or_subpath.empty())
    return std::nullopt;
  const std::filesystem::path req(rel_or_subpath);
  if (req.is_absolute() || req.has_root_path() || req.has_root_name() ||
      req.has_root_directory())
    return std::nullopt;

  std::error_code ec;
  const std::filesystem::path canon_root = std::filesystem::weakly_canonical(workspace_root, ec);
  if (ec)
    return std::nullopt;
  const std::filesystem::path candidate = std::filesystem::weakly_canonical(canon_root / req, ec);
  if (ec)
    return std::nullopt;

  auto r_it = canon_root.begin();
  auto c_it = candidate.begin();
  for (; r_it != canon_root.end(); ++r_it, ++c_it) {
    if (c_it == candidate.end() || *r_it != *c_it)
      return std::nullopt;
  }
  return candidate;
}

// Pure C++26 unified diff formatter for the Quasi-WM `code_diff` pane.
[[nodiscard]] inline std::string generate_unified_diff(std::string_view rel_path,
                                                       std::string_view before_text,
                                                       std::string_view after_text) {
  auto split_lines = [](std::string_view s) {
    std::vector<std::string> out;
    std::size_t pos = 0;
    while (pos <= s.size()) {
      const std::size_t nl = s.find('\n', pos);
      if (nl == std::string_view::npos) {
        if (pos < s.size())
          out.emplace_back(s.substr(pos));
        break;
      }
      out.emplace_back(s.substr(pos, nl - pos));
      pos = nl + 1;
    }
    return out;
  };

  const auto old_lines = split_lines(before_text);
  const auto new_lines = split_lines(after_text);

  std::size_t prefix = 0;
  while (prefix < old_lines.size() && prefix < new_lines.size() &&
         old_lines[prefix] == new_lines[prefix]) {
    ++prefix;
  }
  std::size_t suffix = 0;
  while (suffix < (old_lines.size() - prefix) && suffix < (new_lines.size() - prefix) &&
         old_lines[old_lines.size() - 1 - suffix] == new_lines[new_lines.size() - 1 - suffix]) {
    ++suffix;
  }

  const std::size_t old_changed = old_lines.size() - prefix - suffix;
  const std::size_t new_changed = new_lines.size() - prefix - suffix;
  if (old_changed == 0 && new_changed == 0)
    return {};

  std::string out = "--- a/" + std::string(rel_path) + "\n+++ b/" + std::string(rel_path) + "\n";
  out += "@@ -" + std::to_string(prefix + 1) + "," + std::to_string(old_changed) + " +" +
         std::to_string(prefix + 1) + "," + std::to_string(new_changed) + " @@\n";
  if (prefix > 0)
    out += " " + old_lines[prefix - 1] + "\n";
  for (std::size_t i = 0; i < old_changed; ++i)
    out += "-" + old_lines[prefix + i] + "\n";
  for (std::size_t i = 0; i < new_changed; ++i)
    out += "+" + new_lines[prefix + i] + "\n";
  if (suffix > 0)
    out += " " + old_lines[old_lines.size() - suffix] + "\n";
  return out;
}

class tool_executor {
 public:
  explicit tool_executor(std::filesystem::path workspace_root = {})
      : workspace_root_(std::move(workspace_root)) {
    protected_guard_.protect_path("tests/");
    protected_guard_.protect_path(".git/");
  }

  void set_workspace(std::filesystem::path root) { workspace_root_ = std::move(root); }
  [[nodiscard]] const std::filesystem::path &workspace() const noexcept { return workspace_root_; }
  [[nodiscard]] cordis::protected_artifact_guard &protected_guard() noexcept {
    return protected_guard_;
  }
  [[nodiscard]] protocols::terminal_buffer &terminal() noexcept { return terminal_; }
  [[nodiscard]] const protocols::terminal_buffer &terminal() const noexcept { return terminal_; }
  [[nodiscard]] const std::string &last_diff_path() const noexcept { return last_diff_path_; }
  [[nodiscard]] const std::string &last_diff() const noexcept { return last_diff_; }

  // Milestone 86: Codex-style dry-run unified diff preview without modifying disk files.
  [[nodiscard]] tool_execution_result preview_apply_patch(std::string_view rel,
                                                          std::string_view target,
                                                          std::string_view replacement) const {
    tool_execution_result res;
    const auto resolved = resolve_sandboxed_path(workspace_root_, rel);
    if (!resolved) {
      res.error = "path escapes workspace sandbox";
      return res;
    }
    std::string before;
    {
      std::ifstream ifs(*resolved, std::ios::binary);
      if (!ifs) {
        res.error = "file not found: " + std::string(rel);
        return res;
      }
      before.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    }
    const std::size_t pos = before.find(target);
    if (target.empty() || pos == std::string::npos) {
      res.error = "patch target text not found";
      return res;
    }
    std::string after = before;
    after.replace(pos, target.size(), replacement);
    res.diff_text = generate_unified_diff(rel, before, after);
    res.output = "Dry-run patch valid for " + std::string(rel) + " (0 bytes written)";
    res.ok = true;
    return res;
  }

  [[nodiscard]] tool_execution_result execute(const agent_session_config &cfg,
                                              const tool_request &req) {
    tool_execution_result res;
    res.verdict = evaluate_permission(cfg, req);
    if (res.verdict != permission_verdict::allow) {
      res.ok = false;
      res.error = (res.verdict == permission_verdict::deny)
                      ? "tool denied by active approval policy"
                      : "tool requires explicit user confirmation";
      return res;
    }

    auto args_doc = json::parse(req.arguments_json.empty() ? "{}" : req.arguments_json);
    if (!args_doc || !args_doc->is_object()) {
      res.error = "invalid tool arguments JSON";
      return res;
    }

    if (req.tool_name == "list_dir")
      return exec_list_dir(*args_doc);
    if (req.tool_name == "read_file")
      return exec_read_file(*args_doc);
    if (req.tool_name == "search_files")
      return exec_search_files(*args_doc);
    if (req.tool_name == "write_file")
      return exec_write_file(*args_doc);
    if (req.tool_name == "edit_file")
      return exec_edit_file(*args_doc);
    if (req.tool_name == "apply_patch")
      return exec_apply_patch(*args_doc);
    if (req.tool_name == "delete_file")
      return exec_delete_file(*args_doc);
    if (req.tool_name == "git_status")
      return exec_git_status(*args_doc);
    if (req.tool_name == "git_diff")
      return exec_git_diff(*args_doc);
    if (req.tool_name == "git_log")
      return exec_git_log(*args_doc);
    if (req.tool_name == "git_branch")
      return exec_git_branch(*args_doc);
    if (req.tool_name == "run_command")
      return exec_run_command(*args_doc);

    res.error = "unknown sandbox tool: " + req.tool_name;
    return res;
  }

 private:
  std::filesystem::path workspace_root_;
  cordis::protected_artifact_guard protected_guard_{};
  protocols::terminal_buffer terminal_{300};
  std::string last_diff_path_;
  std::string last_diff_;

  tool_execution_result exec_list_dir(const json::value &args) {
    tool_execution_result res;
    const std::string_view sub = args.string_at("path", ".");
    const auto resolved = resolve_sandboxed_path(workspace_root_, sub);
    if (!resolved) {
      res.error = "path escapes workspace sandbox";
      return res;
    }
    std::error_code ec;
    if (!std::filesystem::is_directory(*resolved, ec)) {
      res.error = "not a directory";
      return res;
    }
    std::vector<std::string> names;
    for (const auto &entry : std::filesystem::directory_iterator(*resolved, ec)) {
      std::string name = entry.path().filename().string();
      if (entry.is_directory(ec))
        name.push_back('/');
      names.push_back(std::move(name));
    }
    std::ranges::sort(names);
    for (std::size_t i = 0; i < names.size(); ++i) {
      if (i > 0)
        res.output.push_back('\n');
      res.output += names[i];
    }
    res.ok = true;
    return res;
  }

  tool_execution_result exec_read_file(const json::value &args) {
    tool_execution_result res;
    const std::string_view rel = args.string_at("path", "");
    const auto resolved = resolve_sandboxed_path(workspace_root_, rel);
    if (!resolved) {
      res.error = "path escapes workspace sandbox";
      return res;
    }
    std::ifstream ifs(*resolved, std::ios::binary);
    if (!ifs) {
      res.error = "cannot open file: " + std::string(rel);
      return res;
    }
    const std::int64_t start_line = std::max<std::int64_t>(1, args.int_at("start_line", 1));
    const std::int64_t max_lines = std::clamp<std::int64_t>(args.int_at("max_lines", 200), 1, 1000);
    std::string line;
    std::int64_t ln = 0;
    std::int64_t emitted = 0;
    while (std::getline(ifs, line)) {
      ++ln;
      if (ln < start_line)
        continue;
      if (emitted >= max_lines)
        break;
      if (emitted > 0)
        res.output.push_back('\n');
      res.output += std::to_string(ln) + ": " + line;
      ++emitted;
    }
    res.ok = true;
    return res;
  }

  tool_execution_result exec_search_files(const json::value &args) {
    tool_execution_result res;
    const std::string_view query = args.string_at("query", "");
    if (query.empty()) {
      res.error = "missing search query";
      return res;
    }
    const auto base = resolve_sandboxed_path(workspace_root_, args.string_at("path", "."));
    if (!base) {
      res.error = "path escapes workspace sandbox";
      return res;
    }
    std::error_code ec;
    const std::filesystem::path canon_root = std::filesystem::weakly_canonical(workspace_root_, ec);
    if (ec) {
      res.error = "cannot resolve workspace root";
      return res;
    }
    std::size_t hits = 0;
    for (const auto &entry : std::filesystem::recursive_directory_iterator(*base, ec)) {
      if (hits >= 40)
        break;
      if (!entry.is_regular_file(ec))
        continue;
      if (entry.file_size(ec) > 512 * 1024)
        continue;
      std::ifstream ifs(entry.path());
      if (!ifs)
        continue;
      std::string line;
      std::size_t ln = 0;
      const std::string rel = std::filesystem::relative(entry.path(), canon_root, ec).generic_string();
      while (std::getline(ifs, line)) {
        ++ln;
        if (line.find(query) != std::string::npos) {
          if (!res.output.empty())
            res.output.push_back('\n');
          res.output += rel + ":" + std::to_string(ln) + ": " + line.substr(0, 120);
          if (++hits >= 40)
            break;
        }
      }
    }
    res.ok = true;
    return res;
  }

  static bool is_git_internal_path(std::string_view rel) noexcept {
    return rel == ".git" || rel.starts_with(".git/") || rel.starts_with(".git\\") ||
           rel.find("/.git/") != std::string_view::npos ||
           rel.find("\\.git\\") != std::string_view::npos;
  }

  static bool has_shell_metachar(std::string_view s) noexcept {
    for (char c : s) {
      if (c == ';' || c == '&' || c == '|' || c == '`' || c == '$' || c == '(' || c == ')' ||
          c == '<' || c == '>' || c == '\n' || c == '\r' || c == '\'' || c == '"') {
        return true;
      }
    }
    return false;
  }

  tool_execution_result exec_write_file(const json::value &args) {
    tool_execution_result res;
    const std::string_view rel = args.string_at("path", "");
    const std::string_view content = args.string_at("content", "");
    const bool create_dirs = args.bool_at("create_dirs", true);
    if (is_git_internal_path(rel)) {
      res.verdict = permission_verdict::deny;
      res.error = "writing inside .git/ is blocked by sandbox policy";
      return res;
    }
    const auto resolved = resolve_sandboxed_path(workspace_root_, rel);
    if (!resolved) {
      res.error = "path escapes workspace sandbox";
      return res;
    }
    std::string before;
    {
      std::ifstream ifs(*resolved, std::ios::binary);
      if (ifs)
        before.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    }
    std::error_code ec;
    if (create_dirs && resolved->has_parent_path())
      std::filesystem::create_directories(resolved->parent_path(), ec);
    {
      std::ofstream ofs(*resolved, std::ios::binary | std::ios::trunc);
      if (!ofs) {
        res.error = "failed to write file: " + std::string(rel);
        return res;
      }
      ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    }
    res.diff_text = generate_unified_diff(rel, before, content);
    last_diff_path_ = std::string(rel);
    last_diff_ = res.diff_text;
    res.output = "Wrote " + std::string(rel) + " (" + std::to_string(content.size()) + " bytes)";
    res.ok = true;
    return res;
  }

  tool_execution_result exec_edit_file(const json::value &args) {
    tool_execution_result res;
    const std::string_view rel = args.string_at("path", "");
    const std::string_view old_text = args.string_at("old_text", "");
    const std::string_view new_text = args.string_at("new_text", "");
    const bool replace_all = args.bool_at("replace_all", false);
    if (is_git_internal_path(rel)) {
      res.verdict = permission_verdict::deny;
      res.error = "editing inside .git/ is blocked by sandbox policy";
      return res;
    }
    const auto resolved = resolve_sandboxed_path(workspace_root_, rel);
    if (!resolved) {
      res.error = "path escapes workspace sandbox";
      return res;
    }
    if (old_text.empty()) {
      res.error = "old_text must be non-empty";
      return res;
    }
    std::string before;
    {
      std::ifstream ifs(*resolved, std::ios::binary);
      if (!ifs) {
        res.error = "file not found: " + std::string(rel);
        return res;
      }
      before.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    }
    std::size_t hits = 0;
    std::size_t scan = 0;
    while ((scan = before.find(old_text, scan)) != std::string::npos) {
      ++hits;
      scan += old_text.size();
    }
    if (hits == 0) {
      res.error = "edit target text not found";
      return res;
    }
    if (hits > 1 && !replace_all) {
      res.error = "edit target text matches " + std::to_string(hits) +
                  " locations; provide more context or set replace_all=true";
      return res;
    }
    std::string after;
    after.reserve(before.size() + new_text.size());
    std::size_t pos = 0;
    std::size_t replaced = 0;
    while (pos < before.size()) {
      const std::size_t found = before.find(old_text, pos);
      if (found == std::string::npos) {
        after.append(before.data() + pos, before.size() - pos);
        break;
      }
      after.append(before.data() + pos, found - pos);
      after.append(new_text.data(), new_text.size());
      pos = found + old_text.size();
      ++replaced;
      if (!replace_all) {
        after.append(before.data() + pos, before.size() - pos);
        break;
      }
    }
    {
      std::ofstream ofs(*resolved, std::ios::binary | std::ios::trunc);
      if (!ofs) {
        res.error = "failed to write edited file: " + std::string(rel);
        return res;
      }
      ofs.write(after.data(), static_cast<std::streamsize>(after.size()));
    }
    res.diff_text = generate_unified_diff(rel, before, after);
    last_diff_path_ = std::string(rel);
    last_diff_ = res.diff_text;
    res.output = "Edited " + std::string(rel) + " (" + std::to_string(replaced) + " replacement(s))";
    res.ok = true;
    return res;
  }

  tool_execution_result exec_git_readonly(std::string_view git_subcommand,
                                          std::string_view rel_path) {
    tool_execution_result res;
    if (workspace_root_.empty()) {
      res.error = "workspace root not configured";
      return res;
    }
    const std::string ws = workspace_root_.string();
    if (has_shell_metachar(ws)) {
      res.error = "workspace path contains unsupported shell characters";
      return res;
    }
    std::string safe_rel;
    if (!rel_path.empty()) {
      if (has_shell_metachar(rel_path) || !resolve_sandboxed_path(workspace_root_, rel_path)) {
        res.error = "git path escapes workspace sandbox";
        return res;
      }
      safe_rel = std::string(rel_path);
    }
#if defined(__EMSCRIPTEN__) || (defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
    res.error = "local git subprocess is disabled on mobile/WebAssembly; use AgyRemote or SSH";
    return res;
#else
    std::string cmd = "git -C \"" + ws + "\" " + std::string(git_subcommand);
    if (!safe_rel.empty())
      cmd += " -- \"" + safe_rel + "\"";
    cmd += " 2>&1";
    std::FILE *pipe = PCHAT_POPEN(cmd.c_str(), "r");
    if (!pipe) {
      res.error = "failed to launch git subprocess";
      return res;
    }
    char buf[512];
    while (std::fgets(buf, sizeof(buf), pipe) != nullptr) {
      res.output.append(buf);
      if (res.output.size() > 32 * 1024)
        break;
    }
    res.exit_code = PCHAT_PCLOSE(pipe);
    res.ok = (res.exit_code == 0);
    if (!res.ok)
      res.error = res.output.empty() ? ("git exited with code " + std::to_string(res.exit_code))
                                     : res.output;
    return res;
#endif
  }

  tool_execution_result exec_git_status(const json::value &args) {
    return exec_git_readonly("status --short --branch", args.string_at("path", ""));
  }

  tool_execution_result exec_git_diff(const json::value &args) {
    const bool staged = args.bool_at("staged", false);
    const std::string_view rel = args.string_at("path", "");
    auto res = exec_git_readonly(staged ? "diff --staged" : "diff", rel);
    if (res.ok && !res.output.empty()) {
      res.diff_text = res.output;
      last_diff_path_ = rel.empty() ? "git diff" : std::string(rel);
      last_diff_ = res.output;
    }
    return res;
  }

  tool_execution_result exec_git_log(const json::value &args) {
    const std::int64_t limit = std::clamp<std::int64_t>(args.int_at("limit", 10), 1, 50);
    return exec_git_readonly("log -n " + std::to_string(limit) + " --oneline --no-decorate",
                             args.string_at("path", ""));
  }

  tool_execution_result exec_git_branch(const json::value &) {
    return exec_git_readonly("branch -a", "");
  }

  tool_execution_result exec_apply_patch(const json::value &args) {
    tool_execution_result res;
    const std::string_view rel = args.string_at("path", "");
    const std::string_view target = args.string_at("target", "");
    const std::string_view replacement = args.string_at("replacement", "");
    const auto resolved = resolve_sandboxed_path(workspace_root_, rel);
    if (!resolved) {
      res.error = "path escapes workspace sandbox";
      return res;
    }
    std::string before;
    {
      std::ifstream ifs(*resolved, std::ios::binary);
      if (!ifs) {
        res.error = "file not found: " + std::string(rel);
        return res;
      }
      before.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    }
    const std::size_t pos = before.find(target);
    if (target.empty() || pos == std::string::npos) {
      res.error = "patch target text not found";
      return res;
    }
    std::string after = before;
    after.replace(pos, target.size(), replacement);
    {
      std::ofstream ofs(*resolved, std::ios::binary | std::ios::trunc);
      if (!ofs) {
        res.error = "failed to write patched file";
        return res;
      }
      ofs.write(after.data(), static_cast<std::streamsize>(after.size()));
    }
    res.diff_text = generate_unified_diff(rel, before, after);
    last_diff_path_ = std::string(rel);
    last_diff_ = res.diff_text;
    res.output = "Patched " + std::string(rel);
    res.ok = true;
    return res;
  }

  tool_execution_result exec_delete_file(const json::value &args) {
    tool_execution_result res;
    const std::string_view rel = args.string_at("path", "");
    if (protected_guard_.is_deletion_blocked(rel)) {
      res.verdict = permission_verdict::deny;
      res.error = "deletion blocked by protected_artifact_guard: " + std::string(rel);
      return res;
    }
    const auto resolved = resolve_sandboxed_path(workspace_root_, rel);
    if (!resolved) {
      res.error = "path escapes workspace sandbox";
      return res;
    }
    std::error_code ec;
    if (!std::filesystem::remove(*resolved, ec)) {
      res.error = "failed to remove file: " + std::string(rel);
      return res;
    }
    res.output = "Removed " + std::string(rel);
    res.ok = true;
    return res;
  }

  tool_execution_result exec_run_command(const json::value &args) {
    tool_execution_result res;
    const std::string cmd(args.string_at("command", ""));
    if (cmd.empty()) {
      res.error = "empty command";
      return res;
    }
#if defined(__EMSCRIPTEN__) || (defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
    terminal_.feed("$ " + cmd + "\n[local shell disabled in mobile/WASM sandbox]\n");
    res.error = "local shell execution is disabled on mobile/WebAssembly; use AgyRemote or SSH";
    return res;
#else
    terminal_.feed("$ " + cmd + "\n");
    std::FILE *pipe = PCHAT_POPEN(cmd.c_str(), "r");
    if (!pipe) {
      res.error = "failed to launch subprocess";
      return res;
    }
    char buf[512];
    while (std::fgets(buf, sizeof(buf), pipe) != nullptr) {
      const std::string_view chunk(buf);
      res.output.append(chunk);
      terminal_.feed(chunk);
      if (res.output.size() > 32 * 1024)
        break;
    }
    res.exit_code = PCHAT_PCLOSE(pipe);
    res.ok = (res.exit_code == 0);
    if (!res.ok && res.error.empty())
      res.error = "command exited with code " + std::to_string(res.exit_code);
    return res;
#endif
  }
};

// Cordis-governed multi-step agent tool loop runner with doom-loop & session-log integration.
struct tool_loop_summary {
  std::size_t executed = 0;
  std::size_t blocked = 0;
  bool doom_loop_tripped = false;
  std::vector<tool_execution_result> results;
};

[[nodiscard]] inline tool_loop_summary run_tool_loop(
    const agent_session_config &cfg, std::span<const tool_request> requests,
    tool_executor &executor, cordis::session_log &log, doom_loop_guard &doom_guard,
    std::uint32_t round_id, core::moment now_ms = 0) {
  tool_loop_summary summary;
  std::uint32_t step = 1;
  for (const auto &req : requests) {
    if (doom_guard.record_and_check_loop(req.tool_name, req.arguments_json)) {
      summary.doom_loop_tripped = true;
      log.append(round_id, step++, now_ms, cordis::log_entry_kind::tool_result, "doom_loop_guard",
                 "Halted repetitive tool loop on " + req.tool_name);
      break;
    }
    log.append(round_id, step, now_ms, cordis::log_entry_kind::tool_call, req.tool_name,
               req.arguments_json);
    auto r = executor.execute(cfg, req);
    log.append(round_id, step++, now_ms, cordis::log_entry_kind::tool_result, req.tool_name,
               r.ok ? r.output : ("ERROR: " + r.error));
    if (r.verdict != permission_verdict::allow) {
      ++summary.blocked;
      summary.results.push_back(std::move(r));
      break;
    }
    ++summary.executed;
    summary.results.push_back(std::move(r));
  }
  return summary;
}

}  // namespace pchat::agent::exec
