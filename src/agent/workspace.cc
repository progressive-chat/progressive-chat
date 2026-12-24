// SPDX-License-Identifier: AGPL-3.0-only
// pchat.agent.workspace -- Pure C++26 Non-Invasive Agentic Coding Workspace
// (Issue #51: project envelope separating repo/, agent-base/, toolchain/,
// junk/, and worktrees/ with unobtrusive AGENTS.md onboarding) AND isolated
// Git Worktree Sandbox manager for Swarm workers (0% Rust, zero shell eval).
module;
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#if !defined(__EMSCRIPTEN__) && !(defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#endif

export module pchat.agent.workspace;

import std;
import pchat.core.types;

export namespace pchat::agent::workspace {

// ---------------------------------------------------------------------------
// 1. Non-Invasive Project Envelope Layout (Issue #51)
// ---------------------------------------------------------------------------
// Keeps the actual git repository inside `<project>/repo/` untouched so personal
// agent instructions, nuances, plans, extra toolchains, and persistent scratch
// files never pollute commits or force teammates into one workflow.

struct project_envelope {
  std::filesystem::path project_root;
  std::filesystem::path repo_dir;        // <project>/repo
  std::filesystem::path agent_base_dir;  // <project>/agent-base
  std::filesystem::path actions_dir;     // <project>/agent-base/actions
  std::filesystem::path agents_md_file;  // <project>/agent-base/AGENTS.md
  std::filesystem::path nuances_file;    // <project>/agent-base/nuances.md
  std::filesystem::path scope_plan_file; // <project>/agent-base/scope-plan.md
  std::filesystem::path toolchain_dir;   // <project>/toolchain
  std::filesystem::path junk_dir;        // <project>/junk
  std::filesystem::path worktrees_dir;   // <project>/worktrees

  [[nodiscard]] static project_envelope from_root(const std::filesystem::path &root) {
    project_envelope e;
    e.project_root = root;
    e.repo_dir = root / "repo";
    e.agent_base_dir = root / "agent-base";
    e.actions_dir = e.agent_base_dir / "actions";
    e.agents_md_file = e.agent_base_dir / "AGENTS.md";
    e.nuances_file = e.agent_base_dir / "nuances.md";
    e.scope_plan_file = e.agent_base_dir / "scope-plan.md";
    e.toolchain_dir = root / "toolchain";
    e.junk_dir = root / "junk";
    e.worktrees_dir = root / "worktrees";
    return e;
  }
};

struct workspace_inspection {
  bool has_agents_md = false;
  bool is_noninvasive_envelope = false;
  bool has_toolchain_dir = false;
  bool has_junk_dir = false;
  std::filesystem::path agents_md_path;
  std::string unobtrusive_hint;  // Non-empty only when AGENTS.md is missing
};

[[nodiscard]] inline workspace_inspection inspect_workspace(const std::filesystem::path &root) {
  workspace_inspection out;
  std::error_code ec;
  const auto env = project_envelope::from_root(root);

  out.has_toolchain_dir = std::filesystem::is_directory(env.toolchain_dir, ec);
  out.has_junk_dir = std::filesystem::is_directory(env.junk_dir, ec);
  const bool has_agent_base = std::filesystem::is_directory(env.agent_base_dir, ec);
  out.is_noninvasive_envelope =
      has_agent_base && (std::filesystem::is_directory(env.repo_dir, ec) || out.has_toolchain_dir);

  if (std::filesystem::is_regular_file(env.agents_md_file, ec)) {
    out.has_agents_md = true;
    out.agents_md_path = env.agents_md_file;
  } else if (std::filesystem::is_regular_file(root / "AGENTS.md", ec)) {
    out.has_agents_md = true;
    out.agents_md_path = root / "AGENTS.md";
  } else if (std::filesystem::is_regular_file(env.repo_dir / "AGENTS.md", ec)) {
    out.has_agents_md = true;
    out.agents_md_path = env.repo_dir / "AGENTS.md";
  }

  if (!out.has_agents_md) {
    out.unobtrusive_hint =
        "Tip: Let's start with setting up AGENTS.md (run /workspace init for a non-invasive "
        "repo/ + agent-base/ + toolchain/ + junk/ layout).";
  }
  return out;
}

struct scaffold_result {
  bool ok = false;
  project_envelope envelope{};
  std::size_t files_created = 0;
  std::string error;
};

// Create a non-invasive personal agentic workspace without touching files inside repo/.
[[nodiscard]] inline scaffold_result scaffold_noninvasive_workspace(
    const std::filesystem::path &project_root, std::string_view project_name = "project") {
  scaffold_result res;
  res.envelope = project_envelope::from_root(project_root);
  std::error_code ec;

  const std::array<std::filesystem::path, 6> dirs = {
      res.envelope.repo_dir,     res.envelope.agent_base_dir, res.envelope.actions_dir,
      res.envelope.toolchain_dir, res.envelope.junk_dir,       res.envelope.worktrees_dir,
  };
  for (const auto &d : dirs) {
    std::filesystem::create_directories(d, ec);
    if (ec) {
      res.error = "failed to create directory " + d.string() + ": " + ec.message();
      return res;
    }
  }

  auto write_if_missing = [&](const std::filesystem::path &p, std::string_view content) -> bool {
    std::error_code iec;
    if (std::filesystem::exists(p, iec))
      return true;
    std::ofstream ofs(p, std::ios::binary);
    if (!ofs) {
      res.error = "failed to write " + p.string();
      return false;
    }
    ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    ++res.files_created;
    return ofs.good();
  };

  const std::string agents_md =
      "# AGENTS.md (" + std::string(project_name) + ")\n\n"
      "Non-invasive personal agentic workspace layout:\n"
      "- `../repo/` -- Git repository (kept clean for teammates)\n"
      "- `./actions/` -- Task-specific runbooks and action instructions\n"
      "- `./nuances.md` -- Registry of repository, compiler, and environment nuances\n"
      "- `./scope-plan.md` -- Active scope plan and verification checklist\n"
      "- `../toolchain/` -- Isolated extra compilers, SDKs, or tools (no system clutter)\n"
      "- `../junk/` -- Persistent scratch files, logs, and throwaway experiments\n"
      "- `../worktrees/` -- Isolated git worktrees for parallel Swarm workers\n";

  const std::string nuances_md =
      "# Nuances Registry\n\n"
      "Record non-obvious build flags, platform quirks, and CI invariants here.\n";

  const std::string plan_md =
      "# Current Scope Plan\n\n"
      "- [ ] Define current task scope and acceptance tests\n"
      "- [ ] Keep repository clean; store temporary artifacts in `../junk/`\n";

  const std::string action_md =
      "# Action: Build & Verify\n\n"
      "Prefer local `../../toolchain/bin` when a custom compiler or SDK is needed.\n";

  if (!write_if_missing(res.envelope.agents_md_file, agents_md) ||
      !write_if_missing(res.envelope.nuances_file, nuances_md) ||
      !write_if_missing(res.envelope.scope_plan_file, plan_md) ||
      !write_if_missing(res.envelope.actions_dir / "build-and-test.md", action_md)) {
    return res;
  }

  res.ok = true;
  return res;
}

// Read AGENTS.md, nuances.md, and scope-plan.md into a bounded system-prompt context overlay.
[[nodiscard]] inline std::string load_agent_context_overlay(
    const std::filesystem::path &root, std::size_t max_bytes = 8192) {
  const auto env = project_envelope::from_root(root);
  auto read_limited = [](const std::filesystem::path &p, std::size_t cap) -> std::string {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs)
      return {};
    std::string out(cap, '\0');
    ifs.read(out.data(), static_cast<std::streamsize>(cap));
    out.resize(static_cast<std::size_t>(ifs.gcount()));
    return out;
  };

  std::string out;
  auto append_doc = [&](std::string_view label, const std::filesystem::path &p) {
    if (out.size() >= max_bytes)
      return;
    const std::string body = read_limited(p, max_bytes - out.size());
    if (body.empty())
      return;
    out += "\n--- " + std::string(label) + " ---\n" + body + "\n";
  };

  std::error_code ec;
  if (std::filesystem::is_regular_file(env.agents_md_file, ec))
    append_doc("agent-base/AGENTS.md", env.agents_md_file);
  else if (std::filesystem::is_regular_file(root / "AGENTS.md", ec))
    append_doc("AGENTS.md", root / "AGENTS.md");

  append_doc("agent-base/nuances.md", env.nuances_file);
  append_doc("agent-base/scope-plan.md", env.scope_plan_file);

  if (std::filesystem::is_directory(env.toolchain_dir / "bin", ec))
    out += "\n[Isolated toolchain available at: " + (env.toolchain_dir / "bin").string() + "]\n";
  return out;
}

// ---------------------------------------------------------------------------
// 2. Isolated Git Worktree Sandbox for Swarm Workers (Milestone 29)
// ---------------------------------------------------------------------------

[[nodiscard]] inline bool is_valid_worker_slug(std::string_view name) noexcept {
  if (name.empty() || name.size() > 32u)
    return false;
  for (char c : name) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
    if (!ok)
      return false;
  }
  return name[0] != '-';
}

struct process_output {
  int exit_code = -1;
  std::string output;
};

// Direct argv subprocess runner (zero shell interpolation / zero command injection).
[[nodiscard]] inline process_output run_argv_capture(const std::vector<std::string> &argv) {
  process_output res;
  if (argv.empty())
    return res;
#if defined(__EMSCRIPTEN__) || (defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
  res.output = "git subprocess disabled on iOS/WebAssembly";
  return res;
#elif defined(_WIN32)
  SECURITY_ATTRIBUTES sa{};
  sa.nLength = sizeof(sa);
  sa.bInheritHandle = TRUE;
  HANDLE rd = nullptr, wr = nullptr;
  if (!::CreatePipe(&rd, &wr, &sa, 0))
    return res;
  ::SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

  std::string cmdline;
  for (std::size_t i = 0; i < argv.size(); ++i) {
    if (i > 0)
      cmdline.push_back(' ');
    const auto &a = argv[i];
    const bool need_q = a.empty() || a.find_first_of(" \t\"") != std::string::npos;
    if (!need_q) {
      cmdline += a;
      continue;
    }
    cmdline.push_back('"');
    for (char ch : a) {
      if (ch == '"')
        cmdline += "\\\"";
      else
        cmdline.push_back(ch);
    }
    cmdline.push_back('"');
  }

  STARTUPINFOA si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdOutput = wr;
  si.hStdError = wr;
  si.hStdInput = ::GetStdHandle(STD_INPUT_HANDLE);
  PROCESS_INFORMATION pi{};
  std::vector<char> mut(cmdline.begin(), cmdline.end());
  mut.push_back('\0');
  const BOOL ok = ::CreateProcessA(nullptr, mut.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                                   nullptr, nullptr, &si, &pi);
  ::CloseHandle(wr);
  if (!ok) {
    ::CloseHandle(rd);
    res.output = "CreateProcessA failed for " + argv[0];
    return res;
  }
  char buf[2048];
  DWORD got = 0;
  while (::ReadFile(rd, buf, sizeof(buf), &got, nullptr) && got > 0)
    res.output.append(buf, got);
  ::CloseHandle(rd);
  ::WaitForSingleObject(pi.hProcess, 15000);
  DWORD code = 1;
  ::GetExitCodeProcess(pi.hProcess, &code);
  ::CloseHandle(pi.hThread);
  ::CloseHandle(pi.hProcess);
  res.exit_code = static_cast<int>(code);
  return res;
#else
  int fds[2]{-1, -1};
  if (::pipe(fds) != 0)
    return res;
  const pid_t pid = ::fork();
  if (pid < 0) {
    ::close(fds[0]);
    ::close(fds[1]);
    return res;
  }
  if (pid == 0) {
    ::dup2(fds[1], STDOUT_FILENO);
    ::dup2(fds[1], STDERR_FILENO);
    ::close(fds[0]);
    ::close(fds[1]);
    std::vector<char *> c_args;
    c_args.reserve(argv.size() + 1);
    for (const auto &a : argv)
      c_args.push_back(const_cast<char *>(a.c_str()));
    c_args.push_back(nullptr);
    ::execvp(c_args[0], c_args.data());
    ::_exit(127);
  }
  ::close(fds[1]);
  char buf[2048];
  for (;;) {
    const ssize_t n = ::read(fds[0], buf, sizeof(buf));
    if (n <= 0)
      break;
    res.output.append(buf, static_cast<std::size_t>(n));
  }
  ::close(fds[0]);
  int status = 0;
  (void)::waitpid(pid, &status, 0);
  res.exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
  return res;
#endif
}

struct worktree_handle {
  bool ok = false;
  std::string worker_name;
  std::string branch_name;
  std::filesystem::path path;
  std::string error;
};

[[nodiscard]] inline worktree_handle create_swarm_worktree(
    const std::filesystem::path &repo_root, const std::filesystem::path &worktrees_root,
    std::string_view worker_name, std::string_view base_ref = "HEAD") {
  worktree_handle out;
  out.worker_name = std::string(worker_name);
  if (!is_valid_worker_slug(worker_name)) {
    out.error = "invalid worker slug (allowed: lowercase [a-z0-9_-], max 32 chars)";
    return out;
  }
  std::error_code ec;
  std::filesystem::create_directories(worktrees_root, ec);
  out.branch_name = "pchat-swarm/" + out.worker_name;
  out.path = worktrees_root / out.worker_name;

  const auto r = run_argv_capture({"git", "-C", repo_root.string(), "worktree", "add", "-b",
                                   out.branch_name, out.path.string(), std::string(base_ref)});
  if (r.exit_code != 0) {
    out.error = r.output.empty() ? "git worktree add failed" : r.output;
    return out;
  }
  out.ok = true;
  return out;
}

[[nodiscard]] inline std::string diff_swarm_worktree(const std::filesystem::path &worktree_path) {
  const auto d = run_argv_capture({"git", "-C", worktree_path.string(), "diff", "HEAD"});
  const auto st = run_argv_capture({"git", "-C", worktree_path.string(), "status", "--short"});
  return st.output + (d.output.empty() ? std::string{} : ("\n" + d.output));
}

[[nodiscard]] inline bool remove_swarm_worktree(const std::filesystem::path &repo_root,
                                                const worktree_handle &wt) {
  const auto r1 = run_argv_capture(
      {"git", "-C", repo_root.string(), "worktree", "remove", "--force", wt.path.string()});
  if (!wt.branch_name.empty()) {
    (void)run_argv_capture(
        {"git", "-C", repo_root.string(), "branch", "-D", wt.branch_name});
  }
  return r1.exit_code == 0;
}

}  // namespace pchat::agent::workspace
