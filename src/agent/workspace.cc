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
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <signal.h>
#include <stdlib.h>
#include <sys/select.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#endif

export module pchat.agent.workspace;

import std;
import pchat.core.types;
import pchat.core.json;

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

// Milestone 58 (Issue #51): Project Actions discovery and loading from
// `<project>/agent-base/actions/` (fallback `<project>/actions/`).
struct project_action {
  std::string name;
  std::filesystem::path path;
  std::string summary;
  std::string content;
};

[[nodiscard]] inline std::vector<project_action> list_project_actions(
    const std::filesystem::path &root, std::size_t max_bytes_per_action = 16384) {
  std::vector<project_action> out;
  const auto env = project_envelope::from_root(root);
  std::error_code ec;
  std::filesystem::path dir;
  if (std::filesystem::is_directory(env.actions_dir, ec)) {
    dir = env.actions_dir;
  } else if (std::filesystem::is_directory(root / "actions", ec)) {
    dir = root / "actions";
  } else {
    return out;
  }
  for (const auto &entry : std::filesystem::directory_iterator(dir, ec)) {
    if (ec)
      break;
    std::error_code fe;
    if (!entry.is_regular_file(fe))
      continue;
    const auto ext = entry.path().extension().string();
    if (ext != ".md" && ext != ".txt" && ext != ".sh")
      continue;
    std::ifstream ifs(entry.path(), std::ios::binary);
    if (!ifs)
      continue;
    std::string body(max_bytes_per_action, '\0');
    ifs.read(body.data(), static_cast<std::streamsize>(max_bytes_per_action));
    body.resize(static_cast<std::size_t>(ifs.gcount()));

    std::string summary;
    std::size_t pos = 0;
    while (pos < body.size()) {
      const std::size_t nl = body.find('\n', pos);
      std::string line =
          (nl == std::string::npos) ? body.substr(pos) : body.substr(pos, nl - pos);
      if (!line.empty() && line.back() == '\r')
        line.pop_back();
      const auto first = line.find_first_not_of(" \t#");
      if (first != std::string::npos) {
        const auto last = line.find_last_not_of(" \t");
        summary = line.substr(first, last - first + 1);
        if (summary.size() > 80u)
          summary = summary.substr(0, 77u) + "...";
        break;
      }
      if (nl == std::string::npos)
        break;
      pos = nl + 1;
    }
    project_action act;
    act.name = entry.path().stem().string();
    act.path = entry.path();
    act.summary = std::move(summary);
    act.content = std::move(body);
    if (!act.name.empty())
      out.push_back(std::move(act));
  }
  std::ranges::sort(out, [](const project_action &a, const project_action &b) {
    return a.name < b.name;
  });
  return out;
}

[[nodiscard]] inline std::optional<project_action> load_project_action(
    const std::filesystem::path &root, std::string_view name, std::size_t max_bytes = 16384) {
  if (name.empty())
    return std::nullopt;
  for (auto &act : list_project_actions(root, max_bytes)) {
    if (act.name == name)
      return std::move(act);
  }
  return std::nullopt;
}

// Milestone 60 (Issue #51): Live Nuances Registry & Scope-Plan Checklist helpers.
[[nodiscard]] inline bool append_project_nuance(const std::filesystem::path &root,
                                                std::string_view nuance_text) {
  if (nuance_text.empty())
    return false;
  const auto env = project_envelope::from_root(root);
  std::error_code ec;
  std::filesystem::create_directories(env.agent_base_dir, ec);
  if (ec)
    return false;
  const bool existed = std::filesystem::exists(env.nuances_file, ec);
  std::ofstream ofs(env.nuances_file, std::ios::binary | std::ios::app);
  if (!ofs)
    return false;
  if (!existed)
    ofs << "# Nuances Registry\n\n";
  ofs << "- " << nuance_text << "\n";
  return ofs.good();
}

[[nodiscard]] inline std::vector<std::string> list_project_nuances(
    const std::filesystem::path &root) {
  std::vector<std::string> out;
  const auto env = project_envelope::from_root(root);
  std::ifstream ifs(env.nuances_file, std::ios::binary);
  if (!ifs)
    return out;
  std::string line;
  while (std::getline(ifs, line)) {
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    const auto first = line.find_first_not_of(" \t");
    if (first == std::string::npos)
      continue;
    std::string_view sv(line.data() + first, line.size() - first);
    if (sv.starts_with("- ") || sv.starts_with("* ")) {
      sv.remove_prefix(2);
      while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t'))
        sv.remove_prefix(1);
      if (!sv.empty())
        out.emplace_back(sv);
    }
  }
  return out;
}

struct scope_plan_item {
  std::size_t index = 0;  // 1-based checklist index
  bool done = false;
  std::string text;
};

[[nodiscard]] inline std::vector<scope_plan_item> read_scope_plan(
    const std::filesystem::path &root) {
  std::vector<scope_plan_item> out;
  const auto env = project_envelope::from_root(root);
  std::ifstream ifs(env.scope_plan_file, std::ios::binary);
  if (!ifs)
    return out;
  std::string line;
  while (std::getline(ifs, line)) {
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    const auto first = line.find_first_not_of(" \t");
    if (first == std::string::npos)
      continue;
    const std::string_view sv(line.data() + first, line.size() - first);
    if (sv.starts_with("- [ ] ") || sv.starts_with("- [x] ") || sv.starts_with("- [X] ")) {
      const bool done = (sv[3] == 'x' || sv[3] == 'X');
      out.push_back({out.size() + 1u, done, std::string(sv.substr(6))});
    }
  }
  return out;
}

[[nodiscard]] inline std::size_t add_scope_plan_item(const std::filesystem::path &root,
                                                     std::string_view text) {
  if (text.empty())
    return 0;
  const auto env = project_envelope::from_root(root);
  std::error_code ec;
  std::filesystem::create_directories(env.agent_base_dir, ec);
  if (ec)
    return 0;
  const bool existed = std::filesystem::exists(env.scope_plan_file, ec);
  {
    std::ofstream ofs(env.scope_plan_file, std::ios::binary | std::ios::app);
    if (!ofs)
      return 0;
    if (!existed)
      ofs << "# Current Scope Plan\n\n";
    ofs << "- [ ] " << text << "\n";
    if (!ofs.good())
      return 0;
  }
  return read_scope_plan(root).size();
}

[[nodiscard]] inline bool complete_scope_plan_item(const std::filesystem::path &root,
                                                   std::size_t one_based_index) {
  if (one_based_index == 0)
    return false;
  const auto env = project_envelope::from_root(root);
  std::vector<std::string> lines;
  {
    std::ifstream ifs(env.scope_plan_file, std::ios::binary);
    if (!ifs)
      return false;
    std::string line;
    while (std::getline(ifs, line)) {
      if (!line.empty() && line.back() == '\r')
        line.pop_back();
      lines.push_back(std::move(line));
    }
  }
  std::size_t seen = 0;
  bool updated = false;
  for (auto &line : lines) {
    const auto first = line.find_first_not_of(" \t");
    if (first == std::string::npos)
      continue;
    const std::string_view sv(line.data() + first, line.size() - first);
    if (sv.starts_with("- [ ] ") || sv.starts_with("- [x] ") || sv.starts_with("- [X] ")) {
      ++seen;
      if (seen == one_based_index) {
        line[first + 3] = 'x';
        updated = true;
        break;
      }
    }
  }
  if (!updated)
    return false;
  std::ofstream ofs(env.scope_plan_file, std::ios::binary | std::ios::trunc);
  if (!ofs)
    return false;
  for (const auto &l : lines)
    ofs << l << "\n";
  return ofs.good();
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
  bool terminated = false;
};

// Build a PATH string with `<project>/toolchain/bin` prepended (deduplicated, OS-native separator).
[[nodiscard]] inline std::string build_toolchain_path_env(
    const std::filesystem::path &project_root, std::string_view existing_path) {
  const auto tc_bin = (project_envelope::from_root(project_root).toolchain_dir / "bin").string();
#if defined(_WIN32)
  constexpr char kSep = ';';
#else
  constexpr char kSep = ':';
#endif
  if (existing_path.empty())
    return tc_bin;
  if (existing_path == tc_bin ||
      (existing_path.starts_with(tc_bin) && existing_path.size() > tc_bin.size() &&
       existing_path[tc_bin.size()] == kSep)) {
    return std::string(existing_path);
  }
  return tc_bin + kSep + std::string(existing_path);
}

// Streaming direct argv subprocess runner with live chunk callback and atomic cancellation
// (zero shell interpolation; thread-safe child working directory & PATH prefix).
[[nodiscard]] inline process_output run_argv_streaming(
    const std::vector<std::string> &argv, const std::filesystem::path &cwd,
    const std::filesystem::path &extra_path_prefix,
    std::function<void(std::string_view)> on_chunk = {},
    const std::atomic<bool> *cancel_flag = nullptr) {
  process_output res;
  if (argv.empty())
    return res;
#if defined(__EMSCRIPTEN__) || (defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
  (void)cwd;
  (void)extra_path_prefix;
  (void)on_chunk;
  (void)cancel_flag;
  res.output = "subprocess disabled on iOS/WebAssembly";
  return res;
#elif defined(_WIN32)
  SECURITY_ATTRIBUTES sa{};
  sa.nLength = sizeof(sa);
  sa.bInheritHandle = TRUE;
  HANDLE rd = nullptr, wr = nullptr;
  if (!::CreatePipe(&rd, &wr, &sa, 0))
    return res;
  ::SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

  // Resolve argv[0] inside extra_path_prefix first if present (CreateProcessA searches parent PATH).
  std::vector<std::string> eff_argv = argv;
  if (!extra_path_prefix.empty() && !eff_argv[0].empty()) {
    std::error_code ec;
    const std::filesystem::path cand = extra_path_prefix / eff_argv[0];
    if (std::filesystem::is_regular_file(cand, ec)) {
      eff_argv[0] = cand.string();
    } else if (std::filesystem::is_regular_file(cand.string() + ".exe", ec)) {
      eff_argv[0] = cand.string() + ".exe";
    } else if (std::filesystem::is_regular_file(cand.string() + ".cmd", ec)) {
      eff_argv[0] = cand.string() + ".cmd";
    }
  }

  std::string cmdline;
  for (std::size_t i = 0; i < eff_argv.size(); ++i) {
    if (i > 0)
      cmdline.push_back(' ');
    const auto &a = eff_argv[i];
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

  std::vector<char> env_block;
  void *env_ptr = nullptr;
  if (!extra_path_prefix.empty()) {
    const std::string pref = extra_path_prefix.string();
    if (LPCH raw_env = ::GetEnvironmentStringsA()) {
      bool replaced_path = false;
      const char *p = raw_env;
      while (*p != '\0') {
        const std::string entry(p);
        p += entry.size() + 1;
        const std::size_t eq = entry.find('=');
        bool is_path = false;
        if (eq == 4) {
          auto low = [](char c) {
            return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
          };
          is_path = (low(entry[0]) == 'p' && low(entry[1]) == 'a' && low(entry[2]) == 't' &&
                     low(entry[3]) == 'h');
        }
        if (is_path && !replaced_path) {
          const std::string updated = "PATH=" + pref + ";" + entry.substr(eq + 1);
          env_block.insert(env_block.end(), updated.begin(), updated.end());
          env_block.push_back('\0');
          replaced_path = true;
        } else {
          env_block.insert(env_block.end(), entry.begin(), entry.end());
          env_block.push_back('\0');
        }
      }
      ::FreeEnvironmentStringsA(raw_env);
      if (!replaced_path) {
        const std::string added = "PATH=" + pref;
        env_block.insert(env_block.end(), added.begin(), added.end());
        env_block.push_back('\0');
      }
      env_block.push_back('\0');
      env_ptr = env_block.data();
    }
  }

  const std::string cwd_str = cwd.empty() ? std::string{} : cwd.string();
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
                                   env_ptr, cwd_str.empty() ? nullptr : cwd_str.c_str(), &si, &pi);
  ::CloseHandle(wr);
  if (!ok) {
    ::CloseHandle(rd);
    res.output = "CreateProcessA failed for " + eff_argv[0];
    return res;
  }
  char buf[2048];
  for (;;) {
    DWORD avail = 0;
    const BOOL peek_ok = ::PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr);
    if (peek_ok && avail > 0) {
      DWORD got = 0;
      const DWORD to_read = std::min<DWORD>(avail, static_cast<DWORD>(sizeof(buf)));
      if (::ReadFile(rd, buf, to_read, &got, nullptr) && got > 0) {
        const std::string_view chunk(buf, got);
        res.output.append(chunk);
        if (on_chunk)
          on_chunk(chunk);
      }
      continue;
    }
    if (cancel_flag && cancel_flag->load(std::memory_order_relaxed)) {
      ::TerminateProcess(pi.hProcess, 137);
      res.terminated = true;
      break;
    }
    if (!peek_ok || ::WaitForSingleObject(pi.hProcess, 40) == WAIT_OBJECT_0) {
      DWORD rem = 0;
      while (::PeekNamedPipe(rd, nullptr, 0, nullptr, &rem, nullptr) && rem > 0) {
        DWORD got = 0;
        const DWORD to_read = std::min<DWORD>(rem, static_cast<DWORD>(sizeof(buf)));
        if (!::ReadFile(rd, buf, to_read, &got, nullptr) || got == 0)
          break;
        const std::string_view chunk(buf, got);
        res.output.append(chunk);
        if (on_chunk)
          on_chunk(chunk);
      }
      break;
    }
  }
  ::CloseHandle(rd);
  ::WaitForSingleObject(pi.hProcess, 2000);
  DWORD code = 1;
  ::GetExitCodeProcess(pi.hProcess, &code);
  ::CloseHandle(pi.hThread);
  ::CloseHandle(pi.hProcess);
  res.exit_code = res.terminated ? -15 : static_cast<int>(code);
  return res;
#else
  int fds[2]{-1, -1};
  if (::pipe(fds) != 0)
    return res;
  const std::string cwd_str = cwd.empty() ? std::string{} : cwd.string();
  const std::string pref_str = extra_path_prefix.empty() ? std::string{} : extra_path_prefix.string();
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
    if (!cwd_str.empty() && ::chdir(cwd_str.c_str()) != 0)
      ::_exit(126);
    if (!pref_str.empty()) {
      const char *old_p = ::getenv("PATH");
      const std::string next_p =
          (old_p && *old_p) ? (pref_str + ":" + std::string(old_p)) : pref_str;
      (void)::setenv("PATH", next_p.c_str(), 1);
    }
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
    if (cancel_flag && cancel_flag->load(std::memory_order_relaxed)) {
      (void)::kill(pid, SIGTERM);
      res.terminated = true;
      break;
    }
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fds[0], &rfds);
    timeval tv{};
    tv.tv_sec = 0;
    tv.tv_usec = 80'000;
    const int ready = ::select(fds[0] + 1, &rfds, nullptr, nullptr, &tv);
    if (ready > 0) {
      const ssize_t n = ::read(fds[0], buf, sizeof(buf));
      if (n <= 0)
        break;
      const std::string_view chunk(buf, static_cast<std::size_t>(n));
      res.output.append(chunk);
      if (on_chunk)
        on_chunk(chunk);
    } else if (ready < 0) {
      break;
    }
  }
  ::close(fds[0]);
  int status = 0;
  if (res.terminated) {
    bool reaped = false;
    for (int i = 0; i < 10; ++i) {
      if (::waitpid(pid, &status, WNOHANG) == pid) {
        reaped = true;
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (!reaped) {
      (void)::kill(pid, SIGKILL);
      (void)::waitpid(pid, &status, 0);
    }
    res.exit_code = -15;
    return res;
  }
  (void)::waitpid(pid, &status, 0);
  res.exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
  return res;
#endif
}

// Direct argv subprocess runner with optional working directory & prepended PATH entry.
[[nodiscard]] inline process_output run_argv_in_env(
    const std::vector<std::string> &argv, const std::filesystem::path &cwd = {},
    const std::filesystem::path &extra_path_prefix = {}) {
  return run_argv_streaming(argv, cwd, extra_path_prefix);
}

// Direct argv subprocess runner (zero shell interpolation / zero command injection).
[[nodiscard]] inline process_output run_argv_capture(const std::vector<std::string> &argv) {
  return run_argv_streaming(argv, {}, {});
}

// Streaming variant of `run_in_project_toolchain` with live output chunks & cancellation.
[[nodiscard]] inline process_output run_in_project_toolchain_streaming(
    const std::filesystem::path &project_root, const std::vector<std::string> &argv,
    std::function<void(std::string_view)> on_chunk = {},
    const std::atomic<bool> *cancel_flag = nullptr) {
  const auto env = project_envelope::from_root(project_root);
  std::error_code ec;
  const std::filesystem::path cwd =
      std::filesystem::is_directory(env.repo_dir, ec) ? env.repo_dir : project_root;
  const std::filesystem::path tc_bin = env.toolchain_dir / "bin";
  const std::filesystem::path prefix =
      std::filesystem::is_directory(tc_bin, ec) ? tc_bin : std::filesystem::path{};
  return run_argv_streaming(argv, cwd, prefix, std::move(on_chunk), cancel_flag);
}

// Execute a command inside `<project>/repo/` with `<project>/toolchain/bin` prepended to PATH
// (Issue #51: isolated per-project toolchains without polluting the host OS).
[[nodiscard]] inline process_output run_in_project_toolchain(
    const std::filesystem::path &project_root, const std::vector<std::string> &argv) {
  return run_in_project_toolchain_streaming(project_root, argv);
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

struct worktree_apply_result {
  bool ok = false;
  std::string patch_applied;
  std::string error;
};

// Atomically validate and apply uncommitted changes (including newly created files)
// from an isolated Swarm git worktree back onto `repo_root` without polluting git history.
[[nodiscard]] inline worktree_apply_result apply_swarm_worktree(
    const std::filesystem::path &repo_root, const worktree_handle &wt,
    const std::filesystem::path &scratch_dir = {}) {
  worktree_apply_result out;
  if (!wt.ok || wt.path.empty()) {
    out.error = "invalid worktree handle";
    return out;
  }
  // Register intent-to-add for untracked files so `git diff HEAD` includes them cleanly.
  (void)run_argv_capture({"git", "-C", wt.path.string(), "add", "-N", "."});
  const auto diff = run_argv_capture({"git", "-C", wt.path.string(), "diff", "--binary", "HEAD"});
  if (diff.exit_code != 0) {
    out.error = diff.output.empty() ? "git diff failed in worktree" : diff.output;
    return out;
  }
  if (diff.output.empty()) {
    out.ok = true;
    return out;
  }

  std::error_code ec;
  const std::filesystem::path base_tmp =
      scratch_dir.empty() ? std::filesystem::temp_directory_path(ec) : scratch_dir;
  std::filesystem::create_directories(base_tmp, ec);
  const std::filesystem::path patch_file =
      base_tmp / ("pchat_wt_" + (wt.worker_name.empty() ? "worker" : wt.worker_name) + ".patch");
  {
    std::ofstream ofs(patch_file, std::ios::binary | std::ios::trunc);
    if (!ofs) {
      out.error = "failed to write temporary patch file";
      return out;
    }
    ofs.write(diff.output.data(), static_cast<std::streamsize>(diff.output.size()));
    if (!ofs.good()) {
      out.error = "failed writing patch payload";
      return out;
    }
  }

  const auto chk = run_argv_capture(
      {"git", "-C", repo_root.string(), "apply", "--check", "--whitespace=nowarn",
       patch_file.string()});
  if (chk.exit_code != 0) {
    std::filesystem::remove(patch_file, ec);
    out.error = "patch conflict check failed: " + chk.output;
    return out;
  }

  const auto app = run_argv_capture(
      {"git", "-C", repo_root.string(), "apply", "--whitespace=nowarn", patch_file.string()});
  std::filesystem::remove(patch_file, ec);
  if (app.exit_code != 0) {
    out.error = "git apply failed: " + app.output;
    return out;
  }
  out.ok = true;
  out.patch_applied = diff.output;
  return out;
}

// ---------------------------------------------------------------------------
// 3. Milestone 76: Pure C++26 Sandboxed Workspace Snapshots & /rewind
// ---------------------------------------------------------------------------

struct workspace_snapshot_entry {
  std::string id;
  std::string label;
  std::size_t file_count = 0;
  std::size_t total_bytes = 0;
  core::moment created_ts = 0;
  std::filesystem::path snapshot_dir;
};

struct snapshot_diff_summary {
  bool ok = false;
  std::vector<std::string> modified;
  std::vector<std::string> added;
  std::vector<std::string> deleted;
  std::string error;
};

struct snapshot_rewind_result {
  bool ok = false;
  std::size_t restored_files = 0;
  std::size_t removed_files = 0;
  std::string error;
};

class snapshot_manager {
 public:
  static constexpr std::string_view kSnapshotRootDir = ".pchat-snapshots";

  [[nodiscard]] std::optional<workspace_snapshot_entry> create_snapshot(
      const std::filesystem::path &workspace_root, std::string label, core::moment now_ms = 0) {
    std::error_code ec;
    if (workspace_root.empty() || !std::filesystem::is_directory(workspace_root, ec))
      return std::nullopt;
    const std::string id = "snap-" + std::to_string(next_id_++);
    const std::filesystem::path snap_dir = workspace_root / std::string(kSnapshotRootDir) / id;
    std::filesystem::create_directories(snap_dir, ec);
    if (ec)
      return std::nullopt;

    workspace_snapshot_entry entry;
    entry.id = id;
    entry.label = label.empty() ? id : std::move(label);
    entry.created_ts = now_ms;
    entry.snapshot_dir = snap_dir;

    const auto files = collect_workspace_files(workspace_root);
    for (const auto &rel : files) {
      const auto src = workspace_root / rel;
      const auto dst = snap_dir / rel;
      if (dst.has_parent_path())
        std::filesystem::create_directories(dst.parent_path(), ec);
      std::filesystem::copy_file(src, dst, std::filesystem::copy_options::overwrite_existing, ec);
      if (!ec) {
        ++entry.file_count;
        const auto sz = std::filesystem::file_size(src, ec);
        if (!ec)
          entry.total_bytes += static_cast<std::size_t>(sz);
      }
      ec.clear();
    }
    entries_.push_back(entry);
    return entry;
  }

  [[nodiscard]] snapshot_diff_summary diff_snapshot(const std::filesystem::path &workspace_root,
                                                    std::string_view id) const {
    snapshot_diff_summary out;
    const auto *ent = find(id);
    if (!ent) {
      out.error = "unknown snapshot id: " + std::string(id);
      return out;
    }
    std::error_code ec;
    if (!std::filesystem::is_directory(ent->snapshot_dir, ec)) {
      out.error = "snapshot directory missing on disk";
      return out;
    }
    const auto cur_files = collect_workspace_files(workspace_root);
    const auto snap_files = collect_snapshot_files(ent->snapshot_dir);
    std::set<std::string, std::less<>> cur_set;
    std::set<std::string, std::less<>> snap_set;
    for (const auto &p : cur_files)
      cur_set.insert(p.generic_string());
    for (const auto &p : snap_files)
      snap_set.insert(p.generic_string());

    for (const auto &rel : cur_set) {
      if (!snap_set.contains(rel)) {
        out.added.push_back(rel);
      } else if (!files_equal(workspace_root / rel, ent->snapshot_dir / rel)) {
        out.modified.push_back(rel);
      }
    }
    for (const auto &rel : snap_set) {
      if (!cur_set.contains(rel))
        out.deleted.push_back(rel);
    }
    out.ok = true;
    return out;
  }

  [[nodiscard]] snapshot_rewind_result rewind_snapshot(const std::filesystem::path &workspace_root,
                                                       std::string_view id) const {
    snapshot_rewind_result out;
    const auto *ent = find(id);
    if (!ent) {
      out.error = "unknown snapshot id: " + std::string(id);
      return out;
    }
    std::error_code ec;
    if (!std::filesystem::is_directory(ent->snapshot_dir, ec)) {
      out.error = "snapshot directory missing on disk";
      return out;
    }
    const auto cur_files = collect_workspace_files(workspace_root);
    const auto snap_files = collect_snapshot_files(ent->snapshot_dir);
    std::set<std::string, std::less<>> snap_set;
    for (const auto &p : snap_files)
      snap_set.insert(p.generic_string());

    // Remove newly created files not present in the target snapshot.
    for (const auto &rel : cur_files) {
      if (!snap_set.contains(rel.generic_string())) {
        if (std::filesystem::remove(workspace_root / rel, ec) && !ec)
          ++out.removed_files;
        ec.clear();
      }
    }
    // Restore every file captured in the snapshot.
    for (const auto &rel : snap_files) {
      const auto src = ent->snapshot_dir / rel;
      const auto dst = workspace_root / rel;
      if (dst.has_parent_path())
        std::filesystem::create_directories(dst.parent_path(), ec);
      std::filesystem::copy_file(src, dst, std::filesystem::copy_options::overwrite_existing, ec);
      if (!ec)
        ++out.restored_files;
      ec.clear();
    }
    out.ok = true;
    return out;
  }

  [[nodiscard]] const workspace_snapshot_entry *find(std::string_view id) const noexcept {
    for (const auto &e : entries_)
      if (e.id == id || e.label == id)
        return &e;
    return nullptr;
  }

  [[nodiscard]] const std::vector<workspace_snapshot_entry> &entries() const noexcept {
    return entries_;
  }
  [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }

 private:
  static bool is_skipped_top_dir(std::string_view name) noexcept {
    return name == ".git" || name == kSnapshotRootDir || name == "worktrees" ||
           name == "node_modules" || name == "build" || name.starts_with("build-");
  }

  static std::vector<std::filesystem::path> collect_workspace_files(
      const std::filesystem::path &root) {
    std::vector<std::filesystem::path> out;
    std::error_code ec;
    auto it = std::filesystem::recursive_directory_iterator(
        root, std::filesystem::directory_options::skip_permission_denied, ec);
    for (; !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
      const auto rel = std::filesystem::relative(it->path(), root, ec);
      if (ec || rel.empty()) {
        ec.clear();
        continue;
      }
      const std::string first_seg = rel.begin()->string();
      if (is_skipped_top_dir(first_seg)) {
        if (it->is_directory(ec))
          it.disable_recursion_pending();
        continue;
      }
      if (!it->is_regular_file(ec))
        continue;
      const auto sz = it->file_size(ec);
      if (ec || sz > 512u * 1024u)
        continue;
      out.push_back(rel);
      if (out.size() >= 256u)
        break;
    }
    return out;
  }

  static std::vector<std::filesystem::path> collect_snapshot_files(
      const std::filesystem::path &snap_root) {
    std::vector<std::filesystem::path> out;
    std::error_code ec;
    for (const auto &entry : std::filesystem::recursive_directory_iterator(snap_root, ec)) {
      if (ec)
        break;
      if (!entry.is_regular_file(ec))
        continue;
      const auto rel = std::filesystem::relative(entry.path(), snap_root, ec);
      if (!ec && !rel.empty())
        out.push_back(rel);
    }
    return out;
  }

  static bool files_equal(const std::filesystem::path &a, const std::filesystem::path &b) {
    std::ifstream fa(a, std::ios::binary);
    std::ifstream fb(b, std::ios::binary);
    if (!fa || !fb)
      return false;
    const std::string sa((std::istreambuf_iterator<char>(fa)), std::istreambuf_iterator<char>());
    const std::string sb((std::istreambuf_iterator<char>(fb)), std::istreambuf_iterator<char>());
    return sa == sb;
  }

  std::vector<workspace_snapshot_entry> entries_;
  std::uint64_t next_id_ = 1;
};

// ---------------------------------------------------------------------------
// 4. Milestone 84: Hierarchical Read-Only Project Rules Loader (Issue #51)
// ---------------------------------------------------------------------------
// Discovers personal envelope rules (`agent-base/AGENTS.md`, `agent-base/nuances.md`)
// and repository rules (`AGENTS.md`, `CLAUDE.md`, `.cursorrules`) in deterministic
// priority order without mutating tracked repository files.

struct project_rule_file {
  std::string source_label;
  std::filesystem::path path;
  std::string content;
};

struct loaded_project_rules {
  std::vector<project_rule_file> files;
  std::string merged_prompt;
};

[[nodiscard]] inline loaded_project_rules load_hierarchical_project_rules(
    const std::filesystem::path &workspace_root, std::size_t max_chars = 12'000) {
  loaded_project_rules out;
  std::error_code ec;
  if (workspace_root.empty() || !std::filesystem::is_directory(workspace_root, ec))
    return out;

  const std::vector<std::pair<std::string, std::filesystem::path>> candidates = {
      {"agent-base/AGENTS.md", workspace_root / "agent-base" / "AGENTS.md"},
      {"agent-base/nuances.md", workspace_root / "agent-base" / "nuances.md"},
      {"AGENTS.md", workspace_root / "AGENTS.md"},
      {"CLAUDE.md", workspace_root / "CLAUDE.md"},
      {".cursorrules", workspace_root / ".cursorrules"},
      {"repo/AGENTS.md", workspace_root / "repo" / "AGENTS.md"},
      {"repo/CLAUDE.md", workspace_root / "repo" / "CLAUDE.md"},
  };

  std::set<std::string, std::less<>> seen_paths;
  for (const auto &[label, p] : candidates) {
    if (!std::filesystem::is_regular_file(p, ec)) {
      ec.clear();
      continue;
    }
    const auto canon = std::filesystem::weakly_canonical(p, ec).generic_string();
    ec.clear();
    if (!seen_paths.insert(canon).second)
      continue;
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs)
      continue;
    std::string body((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    while (!body.empty() && (body.back() == '\n' || body.back() == '\r' || body.back() == ' '))
      body.pop_back();
    if (body.empty())
      continue;
    if (out.merged_prompt.size() + body.size() + label.size() + 16u > max_chars) {
      const std::size_t rem =
          max_chars > out.merged_prompt.size() + label.size() + 24u
              ? (max_chars - out.merged_prompt.size() - label.size() - 24u)
              : 0u;
      if (rem == 0u)
        break;
      body.resize(rem);
    }
    if (!out.merged_prompt.empty())
      out.merged_prompt += "\n\n";
    out.merged_prompt += "[RULE: " + label + "]\n" + body;
    out.files.push_back({label, p, std::move(body)});
  }
  return out;
}

// ---------------------------------------------------------------------------
// Milestone 94: Pure C++26 Zero-Dependency Workspace Symbol & Module Indexer
// ---------------------------------------------------------------------------

struct indexed_symbol {
  std::string kind;  // "module", "struct", "class", "enum", "func"
  std::string name;
  std::string rel_path;
  std::uint32_t line = 0;
};

struct workspace_code_index {
  std::size_t files_scanned = 0;
  std::size_t modules_found = 0;
  std::size_t imports_found = 0;
  std::vector<indexed_symbol> symbols;
  // Milestone 96: Module & local-header dependency graph edges.
  std::map<std::string, std::string, std::less<>> file_to_module;
  std::map<std::string, std::vector<std::string>, std::less<>> module_imports;

  struct dependency_view {
    std::string target;
    std::vector<std::string> imports;
    std::vector<std::string> imported_by;
  };

  [[nodiscard]] dependency_view inspect_dependencies(std::string_view target_query) const {
    dependency_view out;
    std::string resolved(target_query);
    if (const auto fm = file_to_module.find(resolved); fm != file_to_module.end()) {
      resolved = fm->second;
    } else if (!module_imports.contains(resolved)) {
      // Allow matching by file path suffix or module name substring.
      for (const auto &[path, mod] : file_to_module) {
        if (path.ends_with(resolved) || mod == resolved) {
          resolved = mod;
          break;
        }
      }
      if (!module_imports.contains(resolved)) {
        for (const auto &[node, _] : module_imports) {
          if (node.ends_with(resolved)) {
            resolved = node;
            break;
          }
        }
      }
    }
    out.target = resolved;
    if (const auto it = module_imports.find(resolved); it != module_imports.end())
      out.imports = it->second;
    for (const auto &[node, deps] : module_imports) {
      if (node == resolved)
        continue;
      if (std::ranges::find(deps, resolved) != deps.end())
        out.imported_by.push_back(node);
    }
    std::ranges::sort(out.imported_by);
    return out;
  }

  // Milestone 98: Workspace Refactor Blast-Radius Report uniting symbol search + reverse graph.
  struct refactor_impact_report {
    std::string query;
    std::vector<std::string> direct_files;
    std::vector<std::string> direct_modules;
    std::vector<std::string> reverse_dependents;
    std::string risk_level = "low";
  };

  [[nodiscard]] refactor_impact_report analyze_refactor_impact(std::string_view query) const {
    refactor_impact_report rep;
    rep.query = std::string(query);
    std::set<std::string, std::less<>> files_set;
    std::set<std::string, std::less<>> mods_set;
    for (const auto &hit : search(query, 64)) {
      files_set.insert(hit.rel_path);
      if (const auto fm = file_to_module.find(hit.rel_path); fm != file_to_module.end())
        mods_set.insert(fm->second);
      else
        mods_set.insert(hit.rel_path);
    }
    const auto dv = inspect_dependencies(query);
    if (!dv.imports.empty() || !dv.imported_by.empty() || module_imports.contains(dv.target))
      mods_set.insert(dv.target);
    for (const auto &[path, mod] : file_to_module) {
      if (mods_set.contains(mod))
        files_set.insert(path);
    }

    // Transitive BFS across reverse dependents (up to 3 hops) for accurate blast radius.
    std::set<std::string, std::less<>> rev_set;
    std::vector<std::string> frontier(mods_set.begin(), mods_set.end());
    for (int hop = 0; hop < 3 && !frontier.empty(); ++hop) {
      std::vector<std::string> next_frontier;
      for (const auto &cur : frontier) {
        const auto cur_dv = inspect_dependencies(cur);
        for (const auto &dep : cur_dv.imported_by) {
          if (!mods_set.contains(dep) && rev_set.insert(dep).second)
            next_frontier.push_back(dep);
        }
      }
      frontier = std::move(next_frontier);
    }

    rep.direct_files.assign(files_set.begin(), files_set.end());
    rep.direct_modules.assign(mods_set.begin(), mods_set.end());
    rep.reverse_dependents.assign(rev_set.begin(), rev_set.end());
    const std::size_t affected = rep.direct_files.size() + rep.reverse_dependents.size();
    if (affected >= 4u)
      rep.risk_level = "high";
    else if (affected >= 2u)
      rep.risk_level = "medium";
    else
      rep.risk_level = "low";
    return rep;
  }

  [[nodiscard]] std::vector<indexed_symbol> search(std::string_view query,
                                                   std::size_t limit = 16) const {
    std::vector<indexed_symbol> exact_hits;
    std::vector<indexed_symbol> sub_hits;
    std::string qlow(query);
    for (char &c : qlow)
      c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (qlow.empty())
      return {};
    for (const auto &s : symbols) {
      std::string nlow = s.name;
      for (char &c : nlow)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      if (nlow == qlow)
        exact_hits.push_back(s);
      else if (nlow.find(qlow) != std::string::npos)
        sub_hits.push_back(s);
    }
    std::vector<indexed_symbol> out;
    out.reserve(std::min(limit, exact_hits.size() + sub_hits.size()));
    for (auto &h : exact_hits) {
      if (out.size() >= limit)
        break;
      out.push_back(std::move(h));
    }
    for (auto &h : sub_hits) {
      if (out.size() >= limit)
        break;
      out.push_back(std::move(h));
    }
    return out;
  }
};

[[nodiscard]] inline workspace_code_index build_workspace_code_index(
    const std::filesystem::path &root, std::size_t max_files = 512) {
  workspace_code_index idx;
  std::error_code ec;
  if (root.empty() || !std::filesystem::is_directory(root, ec))
    return idx;

  auto is_ident_char = [](unsigned char c) noexcept {
    return std::isalnum(c) != 0 || c == '_' || c == '.';
  };
  auto extract_ident = [&](std::string_view sv) -> std::string {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t'))
      sv.remove_prefix(1);
    std::size_t n = 0;
    while (n < sv.size() && is_ident_char(static_cast<unsigned char>(sv[n])))
      ++n;
    return std::string(sv.substr(0, n));
  };
  auto is_source_ext = [](std::string_view ext) noexcept {
    return ext == ".cc" || ext == ".cpp" || ext == ".cxx" || ext == ".h" || ext == ".hpp" ||
           ext == ".m" || ext == ".mm" || ext == ".py" || ext == ".ts" || ext == ".js" ||
           ext == ".go" || ext == ".rs";
  };

  std::filesystem::recursive_directory_iterator it(
      root, std::filesystem::directory_options::skip_permission_denied, ec);
  std::filesystem::recursive_directory_iterator end;
  for (; it != end && !ec && idx.files_scanned < max_files; it.increment(ec)) {
    const auto &entry = *it;
    const std::string fname = entry.path().filename().string();
    if (entry.is_directory(ec)) {
      if (fname == ".git" || fname == "build" || fname == "node_modules" || fname == ".cache" ||
          fname == "vendor" || fname == "dist" || fname == "out") {
        it.disable_recursion_pending();
      }
      continue;
    }
    if (!entry.is_regular_file(ec))
      continue;
    const std::string ext = entry.path().extension().string();
    if (!is_source_ext(ext))
      continue;
    std::ifstream ifs(entry.path(), std::ios::binary);
    if (!ifs)
      continue;
    ++idx.files_scanned;
    const std::string rel = std::filesystem::relative(entry.path(), root, ec).generic_string();
    ec.clear();

    std::string line;
    std::uint32_t lineno = 0;
    std::string file_module;
    std::vector<std::string> file_deps;
    auto push_dep = [&](std::string dep) {
      if (dep.empty())
        return;
      if (std::ranges::find(file_deps, dep) == file_deps.end())
        file_deps.push_back(std::move(dep));
    };
    while (std::getline(ifs, line)) {
      ++lineno;
      if (!line.empty() && line.back() == '\r')
        line.pop_back();
      const auto first = line.find_first_not_of(" \t");
      if (first == std::string::npos)
        continue;
      std::string_view sv(line.data() + first, line.size() - first);
      if (sv.starts_with("#include \"")) {
        const auto q2 = sv.find('"', 10);
        if (q2 != std::string_view::npos && q2 > 10)
          push_dep(std::string(sv.substr(10, q2 - 10)));
        continue;
      }
      if (sv.starts_with("//") || sv.starts_with("#") || sv.starts_with("*"))
        continue;

      if (sv.starts_with("export module ")) {
        const std::string mod = extract_ident(sv.substr(14));
        if (!mod.empty()) {
          ++idx.modules_found;
          file_module = mod;
          idx.file_to_module.insert_or_assign(rel, mod);
          idx.symbols.push_back({"module", mod, rel, lineno});
        }
        continue;
      }
      if (sv.starts_with("import ")) {
        ++idx.imports_found;
        const std::string imp = extract_ident(sv.substr(7));
        if (!imp.empty() && imp != "std")
          push_dep(imp);
        continue;
      }
      const bool is_fwd_decl =
          (sv.back() == ';' && sv.find('{') == std::string_view::npos);
      if (sv.starts_with("enum class ")) {
        if (!is_fwd_decl) {
          const std::string name = extract_ident(sv.substr(11));
          if (!name.empty())
            idx.symbols.push_back({"enum", name, rel, lineno});
        }
        continue;
      }
      if (sv.starts_with("struct ") && !is_fwd_decl) {
        const std::string name = extract_ident(sv.substr(7));
        if (!name.empty())
          idx.symbols.push_back({"struct", name, rel, lineno});
        continue;
      }
      if (sv.starts_with("class ") && !is_fwd_decl) {
        const std::string name = extract_ident(sv.substr(6));
        if (!name.empty())
          idx.symbols.push_back({"class", name, rel, lineno});
        continue;
      }
      if (sv.starts_with("def ") && ext == ".py") {
        const std::string name = extract_ident(sv.substr(4));
        if (!name.empty())
          idx.symbols.push_back({"func", name, rel, lineno});
        continue;
      }
      if (sv.starts_with("function ") && (ext == ".js" || ext == ".ts")) {
        const std::string name = extract_ident(sv.substr(9));
        if (!name.empty())
          idx.symbols.push_back({"func", name, rel, lineno});
        continue;
      }
      if (sv.starts_with("func ") && ext == ".go") {
        const std::string name = extract_ident(sv.substr(5));
        if (!name.empty())
          idx.symbols.push_back({"func", name, rel, lineno});
        continue;
      }
    }
    const std::string node_key = file_module.empty() ? rel : file_module;
    std::ranges::sort(file_deps);
    idx.module_imports.insert_or_assign(node_key, std::move(file_deps));
  }
  return idx;
}

// ---------------------------------------------------------------------------
// Milestone 126: Shadow Worktree Sandbox & Hunk-Level Patch Review Engine
//                (Isolated shadow copy, LCS hunk extraction, selective per-hunk
//                 accept/reject, atomic commit with pre-apply snapshot rollback)
// ---------------------------------------------------------------------------

enum class hunk_decision : std::uint8_t {
  pending = 0,
  accepted = 1,
  rejected = 2,
};

[[nodiscard]] constexpr std::string_view hunk_decision_name(hunk_decision d) noexcept {
  switch (d) {
    case hunk_decision::pending: return "PENDING";
    case hunk_decision::accepted: return "ACCEPTED";
    case hunk_decision::rejected: return "REJECTED";
  }
  return "PENDING";
}

struct review_hunk {
  std::uint32_t id = 0;
  std::string rel_path;
  std::size_t old_start = 1;  // 1-based line start in original file
  std::size_t old_count = 0;
  std::size_t new_start = 1;  // 1-based line start in shadow file
  std::size_t new_count = 0;
  std::vector<std::string> old_lines;
  std::vector<std::string> new_lines;
  hunk_decision decision = hunk_decision::pending;
  bool is_new_file = false;
};

struct review_commit_result {
  bool ok = false;
  std::size_t files_updated = 0;
  std::size_t hunks_applied = 0;
  std::size_t hunks_skipped = 0;
  std::string snapshot_id;
  std::string error;
};

namespace detail {

[[nodiscard]] inline std::vector<std::string> split_review_lines(std::string_view text) {
  std::vector<std::string> lines;
  std::size_t pos = 0;
  while (pos < text.size()) {
    const std::size_t nl = text.find('\n', pos);
    if (nl == std::string_view::npos) {
      std::string s(text.substr(pos));
      if (!s.empty() && s.back() == '\r')
        s.pop_back();
      lines.push_back(std::move(s));
      break;
    }
    std::string s(text.substr(pos, nl - pos));
    if (!s.empty() && s.back() == '\r')
      s.pop_back();
    lines.push_back(std::move(s));
    pos = nl + 1u;
  }
  return lines;
}

[[nodiscard]] inline std::string join_review_lines(const std::vector<std::string> &lines,
                                                   bool trailing_newline = true) {
  std::string out;
  for (std::size_t i = 0; i < lines.size(); ++i) {
    out += lines[i];
    if (trailing_newline || i + 1u < lines.size())
      out.push_back('\n');
  }
  return out;
}

[[nodiscard]] inline std::vector<review_hunk> compute_file_hunks(
    std::string_view rel_path, const std::vector<std::string> &orig,
    const std::vector<std::string> &mod, bool is_new_file, std::uint32_t &next_id) {
  std::vector<review_hunk> hunks;
  const std::size_t n = orig.size();
  const std::size_t m = mod.size();
  if (orig == mod)
    return hunks;

  // Bounded DP LCS matrix (up to 1024x1024); graceful single-hunk fallback for huge files.
  if (n > 1024u || m > 1024u || (n == 0u && m > 0u)) {
    review_hunk h;
    h.id = next_id++;
    h.rel_path = std::string(rel_path);
    h.old_start = n == 0u ? 1u : 1u;
    h.old_count = n;
    h.new_start = 1u;
    h.new_count = m;
    h.old_lines = orig;
    h.new_lines = mod;
    h.is_new_file = is_new_file;
    hunks.push_back(std::move(h));
    return hunks;
  }

  const std::size_t cols = m + 1u;
  std::vector<std::uint32_t> dp((n + 1u) * cols, 0u);
  for (std::size_t i = n; i-- > 0;) {
    for (std::size_t j = m; j-- > 0;) {
      if (orig[i] == mod[j])
        dp[i * cols + j] = dp[(i + 1u) * cols + (j + 1u)] + 1u;
      else
        dp[i * cols + j] = std::max(dp[(i + 1u) * cols + j], dp[i * cols + (j + 1u)]);
    }
  }

  // Extract common anchor pairs (i, j) along the optimal LCS path.
  std::vector<std::pair<std::size_t, std::size_t>> anchors;
  std::size_t i = 0;
  std::size_t j = 0;
  while (i < n && j < m) {
    if (orig[i] == mod[j]) {
      anchors.emplace_back(i, j);
      ++i;
      ++j;
    } else if (dp[(i + 1u) * cols + j] >= dp[i * cols + (j + 1u)]) {
      ++i;
    } else {
      ++j;
    }
  }
  anchors.emplace_back(n, m);

  std::size_t cur_o = 0;
  std::size_t cur_m = 0;
  for (const auto &[ao, am] : anchors) {
    if (ao > cur_o || am > cur_m) {
      review_hunk h;
      h.id = next_id++;
      h.rel_path = std::string(rel_path);
      h.old_start = cur_o + 1u;
      h.old_count = ao - cur_o;
      h.new_start = cur_m + 1u;
      h.new_count = am - cur_m;
      h.old_lines.assign(orig.begin() + static_cast<std::ptrdiff_t>(cur_o),
                         orig.begin() + static_cast<std::ptrdiff_t>(ao));
      h.new_lines.assign(mod.begin() + static_cast<std::ptrdiff_t>(cur_m),
                         mod.begin() + static_cast<std::ptrdiff_t>(am));
      h.is_new_file = is_new_file;
      hunks.push_back(std::move(h));
    }
    cur_o = ao + 1u;
    cur_m = am + 1u;
  }
  return hunks;
}

[[nodiscard]] inline std::vector<std::string> apply_accepted_hunks(
    const std::vector<std::string> &orig, const std::vector<const review_hunk *> &file_hunks) {
  std::vector<std::string> out;
  std::size_t cursor = 0;  // 0-based index into orig
  for (const auto *h : file_hunks) {
    const std::size_t h_start = h->old_start > 0u ? (h->old_start - 1u) : 0u;
    const std::size_t clamped_start = std::min(h_start, orig.size());
    while (cursor < clamped_start)
      out.push_back(orig[cursor++]);
    const std::size_t h_end = std::min(clamped_start + h->old_count, orig.size());
    if (h->decision == hunk_decision::accepted) {
      for (const auto &nl : h->new_lines)
        out.push_back(nl);
      cursor = h_end;
    } else {
      while (cursor < h_end)
        out.push_back(orig[cursor++]);
    }
  }
  while (cursor < orig.size())
    out.push_back(orig[cursor++]);
  return out;
}

[[nodiscard]] inline bool safe_review_rel_path(std::string_view rel) noexcept {
  if (rel.empty() || rel.front() == '/' || rel.front() == '\\')
    return false;
  if (rel.find("..") != std::string_view::npos || rel.find(':') != std::string_view::npos)
    return false;
  return true;
}

}  // namespace detail

class shadow_review_session {
 public:
  ~shadow_review_session() { discard(); }

  bool open(const std::filesystem::path &workspace_root, std::string label = "review") {
    discard();
    if (workspace_root.empty())
      return false;
    std::error_code ec;
    if (!std::filesystem::is_directory(workspace_root, ec))
      return false;

    static std::atomic<std::uint64_t> seq{0};
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    shadow_root_ = std::filesystem::temp_directory_path(ec) /
                   ("pchat_shadow_" + std::to_string(stamp) + "_" +
                    std::to_string(seq.fetch_add(1u, std::memory_order_relaxed) + 1u));
    std::filesystem::remove_all(shadow_root_, ec);
    std::filesystem::create_directories(shadow_root_, ec);
    if (ec)
      return false;

    workspace_root_ = workspace_root;
    label_ = std::move(label);
    active_ = true;
    touched_files_.clear();
    hunks_.clear();
    next_hunk_id_ = 1;

    // Copy workspace files into isolated shadow worktree (excluding .git, build, .pchat_snapshots).
    for (auto it = std::filesystem::recursive_directory_iterator(
             workspace_root_, std::filesystem::directory_options::skip_permission_denied, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
      const auto rel = std::filesystem::relative(it->path(), workspace_root_, ec);
      if (ec)
        continue;
      const std::string rel_s = rel.generic_string();
      if (rel_s.starts_with(".git") || rel_s.starts_with(".pchat_snapshots") ||
          rel_s.starts_with("build")) {
        if (it->is_directory(ec))
          it.disable_recursion_pending();
        continue;
      }
      if (it->is_regular_file(ec)) {
        const auto dst = shadow_root_ / rel;
        if (dst.has_parent_path())
          std::filesystem::create_directories(dst.parent_path(), ec);
        std::filesystem::copy_file(it->path(), dst,
                                   std::filesystem::copy_options::overwrite_existing, ec);
      }
    }
    return true;
  }

  bool stage_write(std::string_view rel_path, std::string_view new_content) {
    if (!active_ || !detail::safe_review_rel_path(rel_path))
      return false;
    std::error_code ec;
    const auto dst = shadow_root_ / std::filesystem::path(rel_path);
    if (dst.has_parent_path())
      std::filesystem::create_directories(dst.parent_path(), ec);
    std::ofstream ofs(dst, std::ios::binary | std::ios::trunc);
    if (!ofs)
      return false;
    ofs.write(new_content.data(), static_cast<std::streamsize>(new_content.size()));
    ofs.flush();
    touched_files_.insert(std::string(rel_path));
    rebuild_hunks();
    return true;
  }

  bool stage_replace(std::string_view rel_path, std::string_view old_text,
                     std::string_view new_text) {
    if (!active_ || !detail::safe_review_rel_path(rel_path) || old_text.empty())
      return false;
    const auto dst = shadow_root_ / std::filesystem::path(rel_path);
    std::ifstream ifs(dst, std::ios::binary);
    if (!ifs)
      return false;
    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    const std::size_t pos = content.find(old_text);
    if (pos == std::string::npos)
      return false;
    content.replace(pos, old_text.size(), new_text);
    return stage_write(rel_path, content);
  }

  bool set_hunk_decision(std::uint32_t hunk_id, hunk_decision d) {
    for (auto &h : hunks_) {
      if (h.id == hunk_id) {
        h.decision = d;
        return true;
      }
    }
    return false;
  }

  void set_all_decisions(hunk_decision d) {
    for (auto &h : hunks_)
      h.decision = d;
  }

  [[nodiscard]] std::string format_unified_diff() const {
    if (!active_)
      return "No active shadow review session.";
    if (hunks_.empty())
      return "Shadow review [" + label_ + "]: no staged changes.";
    std::string out = "Shadow Review [" + label_ + "] (" + std::to_string(hunks_.size()) +
                      " hunk(s), accepted=" + std::to_string(accepted_count()) +
                      ", rejected=" + std::to_string(rejected_count()) + "):\n";
    for (const auto &h : hunks_) {
      out += "=== Hunk #" + std::to_string(h.id) + " [" +
             std::string(hunk_decision_name(h.decision)) + "] " + h.rel_path + " @@ -" +
             std::to_string(h.old_start) + "," + std::to_string(h.old_count) + " +" +
             std::to_string(h.new_start) + "," + std::to_string(h.new_count) + " @@\n";
      for (const auto &l : h.old_lines)
        out += "-" + l + "\n";
      for (const auto &l : h.new_lines)
        out += "+" + l + "\n";
    }
    return out;
  }

  [[nodiscard]] review_commit_result commit_accepted(snapshot_manager *snapshots = nullptr) {
    review_commit_result res;
    if (!active_) {
      res.error = "no active shadow review session";
      return res;
    }
    if (accepted_count() == 0u) {
      res.error = "no accepted hunks to commit (run /review accept <id|all>)";
      return res;
    }

    if (snapshots) {
      const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::system_clock::now().time_since_epoch())
                              .count();
      if (const auto snap = snapshots->create_snapshot(workspace_root_, "pre-review:" + label_, now_ms))
        res.snapshot_id = snap->id;
    }

    std::map<std::string, std::vector<const review_hunk *>, std::less<>> by_file;
    for (const auto &h : hunks_)
      by_file[h.rel_path].push_back(&h);

    std::error_code ec;
    for (const auto &[rel, fh] : by_file) {
      std::size_t file_accepted = 0;
      std::size_t file_skipped = 0;
      for (const auto *h : fh) {
        if (h->decision == hunk_decision::accepted)
          ++file_accepted;
        else
          ++file_skipped;
      }
      res.hunks_skipped += file_skipped;
      if (file_accepted == 0u)
        continue;

      const auto real_path = workspace_root_ / std::filesystem::path(rel);
      std::vector<std::string> orig_lines;
      if (std::filesystem::exists(real_path, ec)) {
        std::ifstream ifs(real_path, std::ios::binary);
        std::string orig_text((std::istreambuf_iterator<char>(ifs)),
                              std::istreambuf_iterator<char>());
        orig_lines = detail::split_review_lines(orig_text);
      }
      const auto merged = detail::apply_accepted_hunks(orig_lines, fh);
      const std::string final_text = detail::join_review_lines(merged, true);
      if (real_path.has_parent_path())
        std::filesystem::create_directories(real_path.parent_path(), ec);
      std::ofstream ofs(real_path, std::ios::binary | std::ios::trunc);
      if (!ofs) {
        res.error = "failed to write committed file: " + rel;
        return res;
      }
      ofs.write(final_text.data(), static_cast<std::streamsize>(final_text.size()));
      ofs.flush();
      ++res.files_updated;
      res.hunks_applied += file_accepted;
    }

    discard();
    res.ok = true;
    return res;
  }

  void discard() {
    if (!shadow_root_.empty()) {
      std::error_code ec;
      std::filesystem::remove_all(shadow_root_, ec);
      shadow_root_.clear();
    }
    active_ = false;
    touched_files_.clear();
    hunks_.clear();
  }

  [[nodiscard]] bool active() const noexcept { return active_; }
  [[nodiscard]] const std::string &label() const noexcept { return label_; }
  [[nodiscard]] const std::filesystem::path &shadow_root() const noexcept { return shadow_root_; }
  [[nodiscard]] const std::vector<review_hunk> &hunks() const noexcept { return hunks_; }

  [[nodiscard]] std::size_t accepted_count() const noexcept {
    std::size_t c = 0;
    for (const auto &h : hunks_)
      if (h.decision == hunk_decision::accepted)
        ++c;
    return c;
  }

  [[nodiscard]] std::size_t rejected_count() const noexcept {
    std::size_t c = 0;
    for (const auto &h : hunks_)
      if (h.decision == hunk_decision::rejected)
        ++c;
    return c;
  }

  [[nodiscard]] std::string serialize_json() const {
    namespace json = pchat::core::json;
    json::object root;
    root.insert_or_assign("active", json::value(active_));
    root.insert_or_assign("label", json::value(label_));
    root.insert_or_assign("files_touched",
                          json::value(static_cast<std::int64_t>(touched_files_.size())));
    root.insert_or_assign("hunks_total", json::value(static_cast<std::int64_t>(hunks_.size())));
    root.insert_or_assign("hunks_accepted",
                          json::value(static_cast<std::int64_t>(accepted_count())));
    root.insert_or_assign("hunks_rejected",
                          json::value(static_cast<std::int64_t>(rejected_count())));
    json::array harr;
    for (const auto &h : hunks_) {
      json::object o;
      o.insert_or_assign("id", json::value(static_cast<std::int64_t>(h.id)));
      o.insert_or_assign("rel_path", json::value(h.rel_path));
      o.insert_or_assign("old_start", json::value(static_cast<std::int64_t>(h.old_start)));
      o.insert_or_assign("old_count", json::value(static_cast<std::int64_t>(h.old_count)));
      o.insert_or_assign("new_start", json::value(static_cast<std::int64_t>(h.new_start)));
      o.insert_or_assign("new_count", json::value(static_cast<std::int64_t>(h.new_count)));
      o.insert_or_assign("decision", json::value(std::string(hunk_decision_name(h.decision))));
      harr.emplace_back(std::move(o));
    }
    root.insert_or_assign("hunks", json::value(std::move(harr)));
    return json::dump_canonical(json::value(std::move(root)));
  }

 private:
  void rebuild_hunks() {
    hunks_.clear();
    next_hunk_id_ = 1;
    std::error_code ec;
    for (const auto &rel : touched_files_) {
      const auto orig_p = workspace_root_ / std::filesystem::path(rel);
      const auto shad_p = shadow_root_ / std::filesystem::path(rel);
      const bool is_new = !std::filesystem::exists(orig_p, ec);
      std::string orig_text;
      if (!is_new) {
        std::ifstream ifs(orig_p, std::ios::binary);
        orig_text.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
      }
      std::string shad_text;
      {
        std::ifstream ifs(shad_p, std::ios::binary);
        shad_text.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
      }
      const auto ol = detail::split_review_lines(orig_text);
      const auto sl = detail::split_review_lines(shad_text);
      auto fh = detail::compute_file_hunks(rel, ol, sl, is_new, next_hunk_id_);
      for (auto &h : fh)
        hunks_.push_back(std::move(h));
    }
  }

  bool active_ = false;
  std::string label_;
  std::filesystem::path workspace_root_;
  std::filesystem::path shadow_root_;
  std::set<std::string, std::less<>> touched_files_;
  std::vector<review_hunk> hunks_;
  std::uint32_t next_hunk_id_ = 1;
};

// ---------------------------------------------------------------------------
// Milestone 165: Pure C++26 Multi-Language Code-Graph AST & Patch Risk Analyzer
//                (C++26, Python, TypeScript/JS, Rust, Go; Callers, Blast Radius,
//                 Dead-Symbol Detection & Weighted Patch Risk Scoring)
// ---------------------------------------------------------------------------

enum class code_language : std::uint8_t {
  unknown = 0,
  cpp = 1,
  python = 2,
  typescript = 3,
  rust = 4,
  go = 5,
};

[[nodiscard]] inline code_language detect_code_language(std::string_view rel_path) noexcept {
  if (rel_path.ends_with(".cc") || rel_path.ends_with(".cpp") || rel_path.ends_with(".h") ||
      rel_path.ends_with(".hpp") || rel_path.ends_with(".cxx") || rel_path.ends_with(".mm")) {
    return code_language::cpp;
  }
  if (rel_path.ends_with(".py"))
    return code_language::python;
  if (rel_path.ends_with(".ts") || rel_path.ends_with(".tsx") || rel_path.ends_with(".js") ||
      rel_path.ends_with(".jsx")) {
    return code_language::typescript;
  }
  if (rel_path.ends_with(".rs"))
    return code_language::rust;
  if (rel_path.ends_with(".go"))
    return code_language::go;
  return code_language::unknown;
}

struct code_symbol_node {
  std::string name;
  std::string kind;  // function, class, struct, module
  std::string file;
  code_language language = code_language::unknown;
  std::uint32_t line = 0;
  std::set<std::string, std::less<>> calls;
};

struct patch_risk_report {
  int score_0_100 = 0;
  std::string level = "LOW";  // LOW, MEDIUM, HIGH, CRITICAL
  std::size_t callers_affected = 0;
  std::size_t dead_symbols_found = 0;
  std::vector<std::string> warnings;
};

class multi_lang_code_graph {
 public:
  void clear() {
    nodes_.clear();
    files_indexed_.clear();
  }

  std::size_t index_source(std::string_view rel_path, std::string_view source) {
    const code_language lang = detect_code_language(rel_path);
    files_indexed_.insert(std::string(rel_path));
    std::size_t added = 0;
    std::string current_fn;
    std::uint32_t line_no = 0;

    auto is_ident = [](char c) noexcept {
      return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    };
    auto grab_word = [&](std::string_view s, std::size_t pos) -> std::string {
      while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t'))
        ++pos;
      const std::size_t start = pos;
      while (pos < s.size() && is_ident(s[pos]))
        ++pos;
      return std::string(s.substr(start, pos - start));
    };

    std::size_t pos = 0;
    while (pos <= source.size()) {
      ++line_no;
      const std::size_t nl = source.find('\n', pos);
      const std::string_view raw_line =
          nl == std::string_view::npos ? source.substr(pos) : source.substr(pos, nl - pos);
      const std::size_t first = raw_line.find_first_not_of(" \t\r");
      const std::string_view line =
          first == std::string_view::npos ? std::string_view{} : raw_line.substr(first);

      if (!line.empty() && !line.starts_with("//") && !line.starts_with('#')) {
        std::string sym_name;
        std::string sym_kind;
        if (lang == code_language::python) {
          if (line.starts_with("def ")) {
            sym_name = grab_word(line, 4);
            sym_kind = "function";
          } else if (line.starts_with("class ")) {
            sym_name = grab_word(line, 6);
            sym_kind = "class";
          }
        } else if (lang == code_language::typescript) {
          if (const auto fpos = line.find("function "); fpos != std::string_view::npos) {
            sym_name = grab_word(line, fpos + 9);
            sym_kind = "function";
          } else if (const auto cpos = line.find("class "); cpos != std::string_view::npos) {
            sym_name = grab_word(line, cpos + 6);
            sym_kind = "class";
          }
        } else if (lang == code_language::rust) {
          if (const auto fpos = line.find("fn "); fpos != std::string_view::npos) {
            sym_name = grab_word(line, fpos + 3);
            sym_kind = "function";
          } else if (const auto spos = line.find("struct "); spos != std::string_view::npos) {
            sym_name = grab_word(line, spos + 7);
            sym_kind = "struct";
          }
        } else if (lang == code_language::go) {
          if (line.starts_with("func ")) {
            sym_name = grab_word(line, 5);
            sym_kind = "function";
          }
        } else {
          // C++26 modules, structs, classes, and free/member functions
          if (line.starts_with("export module ")) {
            const std::size_t sc = line.find(';');
            sym_name = std::string(line.substr(14, sc == std::string_view::npos ? line.size() - 14 : sc - 14));
            sym_kind = "module";
          } else if (line.starts_with("struct ") && line.find(';') == std::string_view::npos) {
            sym_name = grab_word(line, 7);
            sym_kind = "struct";
          } else if (line.starts_with("class ") && line.find(';') == std::string_view::npos) {
            sym_name = grab_word(line, 6);
            sym_kind = "class";
          } else if (const auto lp = line.find('(');
                     lp != std::string_view::npos && line.find('{') != std::string_view::npos &&
                     !line.starts_with("if") && !line.starts_with("for") &&
                     !line.starts_with("while") && !line.starts_with("switch") &&
                     !line.starts_with("return")) {
            std::size_t end = lp;
            while (end > 0 && (line[end - 1] == ' ' || line[end - 1] == '\t'))
              --end;
            std::size_t start = end;
            while (start > 0 && is_ident(line[start - 1]))
              --start;
            if (end > start) {
              sym_name = std::string(line.substr(start, end - start));
              sym_kind = "function";
            }
          }
        }

        if (!sym_name.empty()) {
          code_symbol_node node;
          node.name = sym_name;
          node.kind = sym_kind;
          node.file = std::string(rel_path);
          node.language = lang;
          node.line = line_no;
          nodes_.insert_or_assign(sym_name, std::move(node));
          if (sym_kind == "function")
            current_fn = sym_name;
          ++added;
        } else if (!current_fn.empty()) {
          // Record outgoing `callee(` edges inside current function body
          std::size_t scan = 0;
          while (scan < line.size()) {
            const std::size_t lp = line.find('(', scan);
            if (lp == std::string_view::npos)
              break;
            std::size_t start = lp;
            while (start > 0 && is_ident(line[start - 1]))
              --start;
            if (lp > start) {
              const std::string callee(line.substr(start, lp - start));
              if (callee != current_fn && callee != "if" && callee != "for" && callee != "while" &&
                  callee != "switch" && callee != "return" && callee != "sizeof") {
                nodes_[current_fn].calls.insert(callee);
              }
            }
            scan = lp + 1u;
          }
        }
      }

      if (nl == std::string_view::npos)
        break;
      pos = nl + 1u;
    }
    return added;
  }

  // Transitive BFS callers (blast radius) of `target_symbol`.
  [[nodiscard]] std::vector<std::string> find_callers(std::string_view target_symbol) const {
    std::set<std::string, std::less<>> visited;
    std::vector<std::string> queue;
    queue.emplace_back(target_symbol);
    std::size_t head = 0;
    while (head < queue.size()) {
      const std::string cur = queue[head++];
      for (const auto &[name, node] : nodes_) {
        if (node.calls.contains(cur) && !visited.contains(name) && name != target_symbol) {
          visited.insert(name);
          queue.push_back(name);
        }
      }
    }
    return std::vector<std::string>(visited.begin(), visited.end());
  }

  [[nodiscard]] std::vector<std::string> find_dead_symbols() const {
    std::set<std::string, std::less<>> called;
    for (const auto &[_, node] : nodes_) {
      for (const auto &c : node.calls)
        called.insert(c);
    }
    std::vector<std::string> dead;
    for (const auto &[name, node] : nodes_) {
      if (node.kind != "function")
        continue;
      if (name == "main" || name.starts_with("test_") || name.starts_with("pchat_"))
        continue;
      if (!called.contains(name))
        dead.push_back(name);
    }
    return dead;
  }

  [[nodiscard]] patch_risk_report assess_patch_risk(std::span<const std::string> touched_symbols,
                                                    bool touches_crypto_or_auth = false) const {
    patch_risk_report rep;
    std::set<std::string, std::less<>> impacted;
    for (const auto &sym : touched_symbols) {
      for (const auto &c : find_callers(sym))
        impacted.insert(c);
    }
    rep.callers_affected = impacted.size();
    rep.dead_symbols_found = find_dead_symbols().size();

    int score = static_cast<int>(touched_symbols.size() * 8u + rep.callers_affected * 14u);
    if (touches_crypto_or_auth) {
      score += 35;
      rep.warnings.emplace_back("Modifies cryptographic or authentication boundary");
    }
    if (rep.callers_affected >= 3u)
      rep.warnings.emplace_back("High transitive fan-in across callers");
    rep.score_0_100 = std::clamp(score, 0, 100);
    if (rep.score_0_100 >= 75)
      rep.level = "CRITICAL";
    else if (rep.score_0_100 >= 50)
      rep.level = "HIGH";
    else if (rep.score_0_100 >= 25)
      rep.level = "MEDIUM";
    else
      rep.level = "LOW";
    return rep;
  }

  [[nodiscard]] std::size_t symbol_count() const noexcept { return nodes_.size(); }
  [[nodiscard]] std::size_t file_count() const noexcept { return files_indexed_.size(); }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("files_indexed",
                          core::json::value(static_cast<std::int64_t>(files_indexed_.size())));
    root.insert_or_assign("symbols",
                          core::json::value(static_cast<std::int64_t>(nodes_.size())));
    root.insert_or_assign("dead_symbols",
                          core::json::value(static_cast<std::int64_t>(find_dead_symbols().size())));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  std::map<std::string, code_symbol_node, std::less<>> nodes_;
  std::set<std::string, std::less<>> files_indexed_;
};

// ============================================================================
// M175: Pure C++26 Agentic Memory Knowledge Graph (Entity-Relation Triples,
//       Contradiction Detection, 2-Hop Traversal, 64-D Signed Hash Embeddings
//       & Hybrid Dense+Lexical Reciprocal Rank Fusion)
// ============================================================================

using embedding_vec64 = std::array<double, 64>;

namespace mem_detail {

[[nodiscard]] inline std::uint64_t fnv1a_64(std::string_view sv) noexcept {
  std::uint64_t h = 14695981039346656037ULL;
  for (unsigned char c : sv) {
    h ^= c;
    h *= 1099511628211ULL;
  }
  return h;
}

[[nodiscard]] inline std::string lower_ascii(std::string_view sv) {
  std::string out;
  out.reserve(sv.size());
  for (char c : sv)
    out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  return out;
}

[[nodiscard]] inline std::vector<std::string> tokenize_words(std::string_view sv) {
  std::vector<std::string> toks;
  std::string cur;
  for (char c : sv) {
    const unsigned char uc = static_cast<unsigned char>(c);
    if (std::isalnum(uc) || c == '_' || c == '-') {
      cur.push_back(static_cast<char>(std::tolower(uc)));
    } else if (!cur.empty()) {
      toks.push_back(std::move(cur));
      cur.clear();
    }
  }
  if (!cur.empty())
    toks.push_back(std::move(cur));
  return toks;
}

}  // namespace mem_detail

[[nodiscard]] inline embedding_vec64 embed_text_64d(std::string_view text) {
  embedding_vec64 v{};
  const std::string low = mem_detail::lower_ascii(text);
  // Word-level feature hashing (weight 2.0)
  for (const auto &tok : mem_detail::tokenize_words(low)) {
    const std::uint64_t h = mem_detail::fnv1a_64(tok);
    const std::size_t idx = static_cast<std::size_t>(h & 63ULL);
    const double sign = ((h >> 6) & 1ULL) ? 1.0 : -1.0;
    v[idx] += 2.0 * sign;
  }
  // Char-trigram feature hashing (weight 0.75) for morphological / typo resilience
  if (low.size() >= 3u) {
    for (std::size_t i = 0; i + 3u <= low.size(); ++i) {
      const std::uint64_t h = mem_detail::fnv1a_64(std::string_view(low.data() + i, 3u));
      const std::size_t idx = static_cast<std::size_t>(h & 63ULL);
      const double sign = ((h >> 7) & 1ULL) ? 1.0 : -1.0;
      v[idx] += 0.75 * sign;
    }
  }
  double norm2 = 0.0;
  for (double x : v)
    norm2 += x * x;
  if (norm2 > 1e-12) {
    const double inv = 1.0 / std::sqrt(norm2);
    for (double &x : v)
      x *= inv;
  }
  return v;
}

[[nodiscard]] inline double cosine_similarity(const embedding_vec64 &a,
                                              const embedding_vec64 &b) noexcept {
  double dot = 0.0;
  for (std::size_t i = 0; i < 64u; ++i)
    dot += a[i] * b[i];
  return std::clamp(dot, -1.0, 1.0);
}

struct memory_triple {
  std::uint64_t id = 0;
  std::string subject;
  std::string predicate;
  std::string object;
  std::string source_ref;
  double confidence = 1.0;
  std::int64_t created_ms = 0;
  std::uint32_t access_count = 0;
  bool superseded = false;
  embedding_vec64 embedding{};
};

struct memory_contradiction {
  std::uint64_t existing_id = 0;
  std::uint64_t new_id = 0;
  std::string subject;
  std::string predicate;
  std::string old_object;
  std::string new_object;
};

struct memory_rrf_hit {
  std::uint64_t triple_id = 0;
  std::string subject;
  std::string predicate;
  std::string object;
  double dense_score = 0.0;
  double lexical_score = 0.0;
  double rrf_score = 0.0;
};

class memory_knowledge_graph {
 public:
  std::uint64_t assert_fact(std::string subject, std::string predicate, std::string object,
                            std::string source_ref = {}, double confidence = 1.0,
                            std::int64_t now_ms = 0, bool exclusive_predicate = true) {
    const std::string sub_l = mem_detail::lower_ascii(subject);
    const std::string pred_l = mem_detail::lower_ascii(predicate);
    const std::string obj_l = mem_detail::lower_ascii(object);

    // Check existing active facts for duplicate or contradiction.
    for (auto &t : triples_) {
      if (t.superseded)
        continue;
      if (mem_detail::lower_ascii(t.subject) == sub_l &&
          mem_detail::lower_ascii(t.predicate) == pred_l) {
        if (mem_detail::lower_ascii(t.object) == obj_l) {
          t.confidence = std::clamp(std::max(t.confidence, confidence), 0.05, 1.0);
          ++t.access_count;
          return t.id;
        }
        if (exclusive_predicate) {
          t.superseded = true;
          contradictions_.push_back(
              {t.id, next_id_, subject, predicate, t.object, object});
        }
      }
    }

    memory_triple nt;
    nt.id = next_id_++;
    nt.subject = std::move(subject);
    nt.predicate = std::move(predicate);
    nt.object = std::move(object);
    nt.source_ref = std::move(source_ref);
    nt.confidence = std::clamp(confidence, 0.05, 1.0);
    nt.created_ms = now_ms;
    nt.embedding = embed_text_64d(nt.subject + " " + nt.predicate + " " + nt.object);
    triples_.push_back(std::move(nt));
    return triples_.back().id;
  }

  [[nodiscard]] std::vector<memory_triple> neighbors(std::string_view entity,
                                                     std::size_t max_hops = 2u) const {
    const std::string start = mem_detail::lower_ascii(entity);
    std::set<std::string, std::less<>> visited{start};
    std::vector<std::pair<std::string, std::size_t>> frontier{{start, 0u}};
    std::set<std::uint64_t> collected_ids;
    std::vector<memory_triple> out;

    for (std::size_t qi = 0; qi < frontier.size(); ++qi) {
      const auto [cur, hop] = frontier[qi];
      if (hop >= max_hops)
        continue;
      for (const auto &t : triples_) {
        if (t.superseded)
          continue;
        const std::string sl = mem_detail::lower_ascii(t.subject);
        const std::string ol = mem_detail::lower_ascii(t.object);
        if (sl == cur || ol == cur) {
          if (collected_ids.insert(t.id).second)
            out.push_back(t);
          const std::string &other = (sl == cur) ? ol : sl;
          if (visited.insert(other).second)
            frontier.emplace_back(other, hop + 1u);
        }
      }
    }
    return out;
  }

  [[nodiscard]] std::vector<memory_rrf_hit> query_hybrid_rrf(std::string_view query,
                                                             std::size_t limit = 10u,
                                                             double rrf_k = 60.0) const {
    std::vector<std::size_t> active_indices;
    for (std::size_t i = 0; i < triples_.size(); ++i)
      if (!triples_[i].superseded)
        active_indices.push_back(i);
    if (active_indices.empty())
      return {};

    const embedding_vec64 q_emb = embed_text_64d(query);
    const auto q_toks = mem_detail::tokenize_words(query);
    const std::set<std::string, std::less<>> q_set(q_toks.begin(), q_toks.end());

    struct scored_item {
      std::size_t idx = 0;
      double dense = 0.0;
      double lex = 0.0;
    };
    std::vector<scored_item> items;
    items.reserve(active_indices.size());
    for (std::size_t idx : active_indices) {
      const auto &t = triples_[idx];
      const double dscore = cosine_similarity(q_emb, t.embedding);
      const auto d_toks = mem_detail::tokenize_words(t.subject + " " + t.predicate + " " + t.object);
      double overlap = 0.0;
      for (const auto &dt : d_toks)
        if (q_set.contains(dt))
          overlap += 1.0;
      const double lscore = q_set.empty() ? 0.0 : (overlap / static_cast<double>(q_set.size()));
      items.push_back({idx, dscore, lscore});
    }

    std::vector<std::size_t> dense_order(items.size());
    std::vector<std::size_t> lex_order(items.size());
    for (std::size_t i = 0; i < items.size(); ++i) {
      dense_order[i] = i;
      lex_order[i] = i;
    }
    std::sort(dense_order.begin(), dense_order.end(), [&](std::size_t a, std::size_t b) {
      if (items[a].dense != items[b].dense)
        return items[a].dense > items[b].dense;
      return triples_[items[a].idx].id < triples_[items[b].idx].id;
    });
    std::sort(lex_order.begin(), lex_order.end(), [&](std::size_t a, std::size_t b) {
      if (items[a].lex != items[b].lex)
        return items[a].lex > items[b].lex;
      return triples_[items[a].idx].id < triples_[items[b].idx].id;
    });

    std::vector<std::size_t> dense_rank(items.size(), 0u);
    std::vector<std::size_t> lex_rank(items.size(), 0u);
    for (std::size_t r = 0; r < items.size(); ++r) {
      dense_rank[dense_order[r]] = r + 1u;
      lex_rank[lex_order[r]] = r + 1u;
    }

    std::vector<memory_rrf_hit> hits;
    hits.reserve(items.size());
    for (std::size_t i = 0; i < items.size(); ++i) {
      const auto &t = triples_[items[i].idx];
      const double rrf = ((1.0 / (rrf_k + static_cast<double>(dense_rank[i]))) +
                          (1.0 / (rrf_k + static_cast<double>(lex_rank[i])))) *
                         t.confidence;
      hits.push_back({t.id, t.subject, t.predicate, t.object, items[i].dense, items[i].lex, rrf});
    }
    std::sort(hits.begin(), hits.end(), [](const memory_rrf_hit &a, const memory_rrf_hit &b) {
      if (a.rrf_score != b.rrf_score)
        return a.rrf_score > b.rrf_score;
      return a.triple_id < b.triple_id;
    });
    if (hits.size() > limit)
      hits.resize(limit);
    return hits;
  }

  [[nodiscard]] std::size_t active_count() const noexcept {
    std::size_t c = 0;
    for (const auto &t : triples_)
      if (!t.superseded)
        ++c;
    return c;
  }
  [[nodiscard]] std::size_t total_count() const noexcept { return triples_.size(); }
  [[nodiscard]] std::size_t contradiction_count() const noexcept { return contradictions_.size(); }
  [[nodiscard]] const std::vector<memory_contradiction> &contradictions() const noexcept {
    return contradictions_;
  }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("active_triples",
                          core::json::value(static_cast<std::int64_t>(active_count())));
    root.insert_or_assign("total_triples",
                          core::json::value(static_cast<std::int64_t>(triples_.size())));
    root.insert_or_assign("contradictions",
                          core::json::value(static_cast<std::int64_t>(contradictions_.size())));
    root.insert_or_assign("embedding_dims", core::json::value(static_cast<std::int64_t>(64)));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  std::uint64_t next_id_ = 1;
  std::vector<memory_triple> triples_;
  std::vector<memory_contradiction> contradictions_;
};

// ============================================================================
// M201: Pure C++26 Live Workspace File Explorer Tree (Sandboxed, Expand/Collapse,
//       File Type Badges, Fuzzy Filter & Safe Preview Reader)
// ============================================================================

struct file_tree_entry {
  std::string rel_path;
  std::string name;
  std::string badge;  // "DIR", "C++", "ObjC", "Py", "CMake", "MD", "JSON", "FILE"
  bool is_dir = false;
  bool expanded = true;
  std::uint32_t depth = 0;
  std::uint64_t size_bytes = 0;
};

class workspace_file_tree {
 public:
  void scan(const std::filesystem::path &root, std::size_t max_entries = 256u,
            std::uint32_t max_depth = 4u) {
    root_ = root;
    entries_.clear();
    std::error_code ec;
    if (root.empty() || !std::filesystem::is_directory(root, ec))
      return;
    scan_dir(root, "", 0u, max_entries, max_depth);
  }

  bool toggle_dir(std::string_view rel_path) {
    const std::string key(rel_path);
    if (collapsed_dirs_.contains(key)) {
      collapsed_dirs_.erase(key);
      for (auto &e : entries_)
        if (e.rel_path == key)
          e.expanded = true;
      return true;
    }
    collapsed_dirs_.insert(key);
    for (auto &e : entries_)
      if (e.rel_path == key)
        e.expanded = false;
    return false;
  }

  [[nodiscard]] std::vector<file_tree_entry> visible_entries(
      std::string_view filter = "") const {
    auto lower = [](std::string_view sv) {
      std::string s;
      s.reserve(sv.size());
      for (char c : sv)
        s.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
      return s;
    };
    const std::string fl = lower(filter);
    std::vector<file_tree_entry> out;
    for (const auto &e : entries_) {
      if (fl.empty()) {
        // Hide descendants of any collapsed directory.
        bool hidden = false;
        for (const auto &cd : collapsed_dirs_) {
          if (e.rel_path.size() > cd.size() && e.rel_path.starts_with(cd) &&
              e.rel_path[cd.size()] == '/') {
            hidden = true;
            break;
          }
        }
        if (hidden)
          continue;
      } else {
        if (lower(e.rel_path).find(fl) == std::string::npos)
          continue;
      }
      out.push_back(e);
    }
    return out;
  }

  [[nodiscard]] std::optional<std::string> preview_file(std::string_view rel_path,
                                                        std::size_t max_lines = 40u) const {
    if (root_.empty() || rel_path.empty() || rel_path.find("..") != std::string_view::npos ||
        rel_path.front() == '/' || rel_path.front() == '\\') {
      return std::nullopt;
    }
    const auto full = root_ / std::filesystem::path(rel_path);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(full, ec))
      return std::nullopt;
    std::ifstream ifs(full, std::ios::binary);
    if (!ifs)
      return std::nullopt;
    std::string out;
    std::string line;
    std::size_t n = 0;
    while (n < max_lines && std::getline(ifs, line)) {
      if (n > 0u)
        out.push_back('\n');
      out += line;
      ++n;
    }
    return out;
  }

  [[nodiscard]] std::size_t total_entries() const noexcept { return entries_.size(); }

  [[nodiscard]] std::string serialize_json(std::string_view filter = "",
                                           std::size_t limit = 32u) const {
    const auto vis = visible_entries(filter);
    core::json::object root;
    root.insert_or_assign("total", core::json::value(static_cast<std::int64_t>(entries_.size())));
    root.insert_or_assign("visible", core::json::value(static_cast<std::int64_t>(vis.size())));
    core::json::array arr;
    for (std::size_t i = 0; i < vis.size() && i < limit; ++i) {
      const auto &e = vis[i];
      core::json::object o;
      o.insert_or_assign("path", core::json::value(e.rel_path));
      o.insert_or_assign("name", core::json::value(e.name));
      o.insert_or_assign("badge", core::json::value(e.badge));
      o.insert_or_assign("is_dir", core::json::value(e.is_dir));
      o.insert_or_assign("depth", core::json::value(static_cast<std::int64_t>(e.depth)));
      o.insert_or_assign("bytes", core::json::value(static_cast<std::int64_t>(e.size_bytes)));
      arr.emplace_back(std::move(o));
    }
    root.insert_or_assign("entries", core::json::value(std::move(arr)));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  [[nodiscard]] static std::string badge_for(const std::filesystem::path &p, bool is_dir) {
    if (is_dir)
      return "DIR";
    const std::string ext = p.extension().string();
    const std::string fn = p.filename().string();
    if (fn == "CMakeLists.txt" || ext == ".cmake")
      return "CMake";
    if (ext == ".cc" || ext == ".cpp" || ext == ".h" || ext == ".hpp")
      return "C++";
    if (ext == ".m" || ext == ".mm")
      return "ObjC";
    if (ext == ".py")
      return "Py";
    if (ext == ".md")
      return "MD";
    if (ext == ".json")
      return "JSON";
    return "FILE";
  }

  void scan_dir(const std::filesystem::path &dir, const std::string &rel_prefix,
                std::uint32_t depth, std::size_t max_entries, std::uint32_t max_depth) {
    if (depth > max_depth || entries_.size() >= max_entries)
      return;
    std::error_code ec;
    std::vector<std::filesystem::directory_entry> children;
    for (const auto &de : std::filesystem::directory_iterator(dir, ec)) {
      if (ec)
        break;
      const std::string nm = de.path().filename().string();
      if (nm == ".git" || nm == "build" || nm == "node_modules" || nm == ".cache")
        continue;
      children.push_back(de);
    }
    std::sort(children.begin(), children.end(), [](const auto &a, const auto &b) {
      std::error_code ea, eb;
      const bool da = a.is_directory(ea);
      const bool db = b.is_directory(eb);
      if (da != db)
        return da > db;
      return a.path().filename().string() < b.path().filename().string();
    });
    for (const auto &de : children) {
      if (entries_.size() >= max_entries)
        break;
      std::error_code e2;
      const bool is_d = de.is_directory(e2);
      const std::string nm = de.path().filename().string();
      const std::string rel = rel_prefix.empty() ? nm : (rel_prefix + "/" + nm);
      file_tree_entry item;
      item.rel_path = rel;
      item.name = nm;
      item.badge = badge_for(de.path(), is_d);
      item.is_dir = is_d;
      item.expanded = !collapsed_dirs_.contains(rel);
      item.depth = depth;
      item.size_bytes = is_d ? 0u : static_cast<std::uint64_t>(de.file_size(e2));
      entries_.push_back(std::move(item));
      if (is_d && depth + 1u <= max_depth)
        scan_dir(de.path(), rel, depth + 1u, max_entries, max_depth);
    }
  }

  std::filesystem::path root_;
  std::vector<file_tree_entry> entries_;
  std::set<std::string, std::less<>> collapsed_dirs_;
};

}  // namespace pchat::agent::workspace
