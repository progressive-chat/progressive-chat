// SPDX-License-Identifier: AGPL-3.0-only
// pchat.agent.harness -- Unified pure C++26 agentic harness engine synthesizing
// FreeHand (Bitter Lesson), OpenCode (LSP/Plan/Build/Doom-Loop), Claude Code
// (Hooks/Permissions/CLAUDE.md), Hermes (Persistent Memory/Skills/Cron),
// Codex (Approval Policies/apply_patch), and Antigravity (Subagents/Swarms/AgyRemote).
export module pchat.agent.harness;

import std;
import pchat.core.types;
import pchat.core.json;

export namespace pchat::agent {

enum class harness_profile : std::uint8_t {
  freehand = 0,          // Bitter Lesson: single shell tool, minimal prompt, model-managed context
  structured = 1,        // Claude Code style: typed tools, hooks, permissions, worktrees
  opencode = 2,          // Plan/Build/Explore modes, LSP-aware, git snapshots, doom-loop guard
  hermes = 3,            // Cross-session episodic/semantic memory, self-evolving skills, cron
  antigravity = 4,       // Multi-agent subagents, swarms, artifacts, agyremote/custom-models
  codex = 5,             // Sandboxed exec, apply_patch diffs, approval tiers, Responses API
  deepseek = 6,          // Cordis scoped plugins, append-only log, Rounds/Steps, immutable prefix cache
  progressive_ultra = 7, // Zero-flaw synthesis of all harnesses (Cordis + anti-CVE + LSP/MCP + Hermes)
};

inline constexpr std::uint8_t kHarnessProfileCount = 8;

[[nodiscard]] constexpr std::string_view harness_name(harness_profile p) noexcept {
  switch (p) {
    case harness_profile::freehand:
      return "FreeHand";
    case harness_profile::structured:
      return "Claude-Style";
    case harness_profile::opencode:
      return "OpenCode";
    case harness_profile::hermes:
      return "Hermes";
    case harness_profile::antigravity:
      return "Antigravity";
    case harness_profile::codex:
      return "Codex";
    case harness_profile::deepseek:
      return "DeepSeek-Hardened";
    case harness_profile::progressive_ultra:
      return "Progressive-Ultra";
  }
  return "Unknown";
}

enum class execution_backend : std::uint8_t {
  api_only = 0,       // Direct OpenAI / Anthropic / Gemini / OpenRouter API
  agyremote = 1,      // Self-hosted AGPLv3 Antigravity Remote Server (Connect-JSON + egress tunnel)
  code_server = 2,    // Remote code-server / VS Code workspace bridge
  ssh_pty = 3,        // Native SSH / SFTP / persistent remote PTY/tmux
  local_pty = 4,      // Local POSIX PTY / Windows ConPTY sandboxed execution
  embedded_llama = 5, // Local on-device llama.cpp GGUF inference
};

enum class approval_policy : std::uint8_t {
  ask_every_tool = 0,
  auto_read_ask_write = 1,
  auto_workspace_ask_network = 2,
  full_auto_sandboxed = 3,
  read_only_plan = 4,
};

enum class hook_event : std::uint8_t {
  session_start = 0,
  pre_tool_use = 1,
  post_tool_use = 2,
  pre_compact = 3,
  stop = 4,
  notification = 5,
};

enum class tool_risk : std::uint8_t {
  read_only = 0,
  workspace_write = 1,
  shell_exec = 2,
  network_egress = 3,
  chat_send = 4,  // Used when agent participates in human Matrix/IRC/XMPP rooms
};

struct tool_request {
  std::string call_id;
  std::string tool_name;
  std::string arguments_json;
  tool_risk risk = tool_risk::read_only;
  bool originates_from_human_room = false;
};

enum class permission_verdict : std::uint8_t {
  allow = 0,
  require_user_confirmation = 1,
  deny = 2,
};

struct context_meter {
  std::uint32_t used_tokens = 0;
  std::uint32_t max_tokens = 200'000;
  std::uint32_t cached_tokens = 0;
  double estimated_cost_usd = 0.0;
  double budget_cap_usd = 0.0;  // 0 = uncapped

  [[nodiscard]] float fill_ratio() const noexcept {
    if (max_tokens == 0)
      return 0.0f;
    return std::clamp(static_cast<float>(used_tokens) / static_cast<float>(max_tokens), 0.0f, 1.0f);
  }

  [[nodiscard]] bool should_suggest_compaction(float threshold = 0.80f) const noexcept {
    return fill_ratio() >= threshold;
  }

  [[nodiscard]] bool budget_exceeded() const noexcept {
    return budget_cap_usd > 0.0 && estimated_cost_usd >= budget_cap_usd;
  }
};

// OpenCode-inspired doom-loop detector: breaks repetitive identical failing tool loops.
struct doom_loop_guard {
  std::size_t max_identical_calls = 3;
  std::vector<std::string> recent_signatures;

  [[nodiscard]] bool record_and_check_loop(std::string_view tool_name,
                                           std::string_view args_json) {
    std::string sig;
    sig.reserve(tool_name.size() + 1 + args_json.size());
    sig += tool_name;
    sig.push_back('\x1f');
    sig += args_json;
    recent_signatures.push_back(std::move(sig));
    if (recent_signatures.size() < max_identical_calls)
      return false;
    const std::string &tail = recent_signatures.back();
    std::size_t consecutive = 0;
    for (auto it = recent_signatures.rbegin(); it != recent_signatures.rend(); ++it) {
      if (*it == tail)
        ++consecutive;
      else
        break;
    }
    return consecutive >= max_identical_calls;
  }

  void reset() noexcept { recent_signatures.clear(); }
};

struct memory_entry {
  std::string id;
  std::string scope;  // global, workspace, room, session
  std::string key;
  std::string content;
  core::moment updated_at = 0;
  std::uint32_t recall_count = 0;
  bool pinned = false;
};

struct skill_descriptor {
  std::string name;
  std::string description;
  std::string source_path;
  bool self_evolved = false;  // Hermes-style agent-refined skill
  std::string instructions;   // Prompt/procedure template (supports {{input}})
  std::uint32_t usage_count = 0;
};

enum class agent_mode : std::uint8_t {
  build = 0,
  plan = 1,
  explore = 2,
};

[[nodiscard]] constexpr std::string_view agent_mode_name(agent_mode m) noexcept {
  switch (m) {
    case agent_mode::build: return "build";
    case agent_mode::plan: return "plan";
    case agent_mode::explore: return "explore";
  }
  return "build";
}

[[nodiscard]] inline std::optional<agent_mode> parse_agent_mode(std::string_view s) noexcept {
  if (s == "build")
    return agent_mode::build;
  if (s == "plan")
    return agent_mode::plan;
  if (s == "explore")
    return agent_mode::explore;
  return std::nullopt;
}

struct agent_session_config {
  core::session_id id;
  harness_profile profile = harness_profile::antigravity;
  execution_backend backend = execution_backend::agyremote;
  approval_policy approvals = approval_policy::auto_read_ask_write;
  agent_mode mode = agent_mode::build;
  std::string model_id = "claude-sonnet-4-5";
  std::string endpoint_url = "http://127.0.0.1:24190";
  std::string workspace_path;
  bool allow_subagents = true;
  bool allow_swarm = true;
  bool enable_lsp = true;
  bool enable_mcp = true;
  bool enable_cron = false;
  context_meter meter;
};

// Pure deterministic permission gate (enforces strict prompt-injection boundary
// when an agent runs inside a multi-user Matrix/IRC/XMPP room).
[[nodiscard]] inline permission_verdict evaluate_permission(const agent_session_config &cfg,
                                                            const tool_request &req) noexcept {
  if (cfg.meter.budget_exceeded())
    return permission_verdict::deny;

  // OpenCode/Claude Code mode guardrail: plan and explore are strictly read-only.
  if ((cfg.mode == agent_mode::plan || cfg.mode == agent_mode::explore) &&
      req.risk != tool_risk::read_only) {
    return permission_verdict::deny;
  }

  // Multi-user human room boundary: never silently execute shell/write/send from untrusted room text.
  if (req.originates_from_human_room) {
    if (req.risk == tool_risk::read_only)
      return permission_verdict::allow;
    return permission_verdict::require_user_confirmation;
  }

  switch (cfg.approvals) {
    case approval_policy::read_only_plan:
      return req.risk == tool_risk::read_only ? permission_verdict::allow
                                              : permission_verdict::deny;
    case approval_policy::ask_every_tool:
      return permission_verdict::require_user_confirmation;
    case approval_policy::auto_read_ask_write:
      return req.risk == tool_risk::read_only ? permission_verdict::allow
                                              : permission_verdict::require_user_confirmation;
    case approval_policy::auto_workspace_ask_network:
      if (req.risk == tool_risk::read_only || req.risk == tool_risk::workspace_write)
        return permission_verdict::allow;
      return permission_verdict::require_user_confirmation;
    case approval_policy::full_auto_sandboxed:
      return req.risk == tool_risk::chat_send ? permission_verdict::require_user_confirmation
                                              : permission_verdict::allow;
  }
  return permission_verdict::require_user_confirmation;
}

// Build system prompt prefix tailored to the active harness philosophy.
[[nodiscard]] inline std::string build_harness_preamble(const agent_session_config &cfg) {
  std::string base;
  switch (cfg.profile) {
    case harness_profile::freehand:
      base = "You operate in FreeHand mode. You have a single shell tool and a context meter. "
             "Manage your own working memory, inspect files directly, and keep outputs concise.";
      break;
    case harness_profile::opencode:
      base = "You operate in OpenCode mode with LSP code navigation, explicit Plan/Build phases, "
             "and automatic git checkpoints before destructive edits.";
      break;
    case harness_profile::hermes:
      base = "You operate in Hermes mode with persistent cross-session memory, reusable skills, "
             "and optional scheduled autonomy.";
      break;
    case harness_profile::antigravity:
      base = "You operate in Antigravity mode with subagent delegation, structured artifacts, "
             "skill workflows, and AgyRemote workspace/egress tunneling.";
      break;
    case harness_profile::codex:
      base = "You operate in Codex mode using structured diffs (apply_patch), sandboxed execution, "
             "and explicit approval tiers.";
      break;
    case harness_profile::structured:
      base = "You operate in Structured Coding mode with PreToolUse/PostToolUse hooks, "
             "hierarchical project instructions, and verified test loops.";
      break;
    case harness_profile::deepseek:
      base = "You operate in Hardened DeepSeek mode: Cordis-scoped plugins, append-only session "
             "log, Round/Step Goal execution, pinned KV prefix cache, monotonic sandbox security, "
             "and protected verification artifacts.";
      break;
    case harness_profile::progressive_ultra:
      base = "You operate in Progressive-Ultra mode combining Cordis scoped plugins, append-only "
             "forkable session logs, immutable prefix caching, monotonic anti-escalation sandbox, "
             "LSP/MCP tooling, Hermes persistent memory, and multi-agent swarm delegation.";
      break;
  }
  if (cfg.mode == agent_mode::plan)
    base += " [MODE: PLAN -- strictly read-only analysis and planning; do not mutate files.]";
  else if (cfg.mode == agent_mode::explore)
    base += " [MODE: EXPLORE -- fast read-only codebase reconnaissance and search.]";
  return base;
}

// ---------------------------------------------------------------------------
// Milestone 90: Smart Multi-Tier Agent Model Routing Policy (Vault v4)
// ---------------------------------------------------------------------------

enum class model_tier : std::uint8_t {
  fast = 0,
  balanced = 1,
  reasoning = 2,
};

[[nodiscard]] constexpr std::string_view model_tier_name(model_tier t) noexcept {
  switch (t) {
    case model_tier::fast:
      return "fast";
    case model_tier::balanced:
      return "balanced";
    case model_tier::reasoning:
      return "reasoning";
  }
  return "balanced";
}

[[nodiscard]] inline std::optional<model_tier> parse_model_tier(std::string_view s) noexcept {
  if (s == "fast" || s == "flash" || s == "haiku" || s == "mini")
    return model_tier::fast;
  if (s == "balanced" || s == "default" || s == "sonnet" || s == "build")
    return model_tier::balanced;
  if (s == "reasoning" || s == "reason" || s == "pro" || s == "opus" || s == "deep")
    return model_tier::reasoning;
  return std::nullopt;
}

struct model_routing_policy {
  // "manual" (respect explicit /model), "tier" (force active_tier), or "auto" (route by agent_mode).
  std::string strategy = "manual";
  model_tier active_tier = model_tier::balanced;
  std::string fast_model = "gemini-2.5-flash";
  std::string balanced_model = "claude-sonnet-4-6";
  std::string reasoning_model = "deepseek-reasoner";

  [[nodiscard]] const std::string &model_for_tier(model_tier t) const noexcept {
    switch (t) {
      case model_tier::fast:
        return fast_model;
      case model_tier::balanced:
        return balanced_model;
      case model_tier::reasoning:
        return reasoning_model;
    }
    return balanced_model;
  }

  void set_tier_model(model_tier t, std::string model) {
    switch (t) {
      case model_tier::fast:
        fast_model = std::move(model);
        break;
      case model_tier::balanced:
        balanced_model = std::move(model);
        break;
      case model_tier::reasoning:
        reasoning_model = std::move(model);
        break;
    }
  }

  [[nodiscard]] model_tier effective_tier(agent_mode mode) const noexcept {
    if (strategy == "auto") {
      if (mode == agent_mode::explore)
        return model_tier::fast;
      if (mode == agent_mode::plan)
        return model_tier::reasoning;
      return model_tier::balanced;
    }
    return active_tier;
  }

  [[nodiscard]] std::string resolve_model(agent_mode mode, std::string_view fallback_model) const {
    if (strategy == "manual")
      return std::string(fallback_model);
    const std::string &picked = model_for_tier(effective_tier(mode));
    return picked.empty() ? std::string(fallback_model) : picked;
  }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object o;
    o.insert_or_assign("strategy", core::json::value(strategy));
    o.insert_or_assign("active_tier", core::json::value(std::string(model_tier_name(active_tier))));
    o.insert_or_assign("fast_model", core::json::value(fast_model));
    o.insert_or_assign("balanced_model", core::json::value(balanced_model));
    o.insert_or_assign("reasoning_model", core::json::value(reasoning_model));
    return core::json::dump_canonical(core::json::value(std::move(o)));
  }

  bool restore_json(std::string_view raw) {
    const auto doc = core::json::parse(raw);
    if (!doc || !doc->is_object())
      return false;
    const std::string_view st = doc->string_at("strategy", "manual");
    if (st == "manual" || st == "tier" || st == "auto")
      strategy = std::string(st);
    if (const auto t = parse_model_tier(doc->string_at("active_tier", "balanced")))
      active_tier = *t;
    if (const auto fm = doc->string_at("fast_model", ""); !fm.empty())
      fast_model = std::string(fm);
    if (const auto bm = doc->string_at("balanced_model", ""); !bm.empty())
      balanced_model = std::string(bm);
    if (const auto rm = doc->string_at("reasoning_model", ""); !rm.empty())
      reasoning_model = std::string(rm);
    return true;
  }
};

}  // namespace pchat::agent
