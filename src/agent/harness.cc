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

// ---------------------------------------------------------------------------
// Milestone 92: Persistent Multi-Step Agentic Task Board (Vault v4) &
//               Pre-Send Prompt Secret / Bidi Security Linter
// ---------------------------------------------------------------------------

enum class agent_task_status : std::uint8_t {
  pending = 0,
  in_progress = 1,
  done = 2,
  failed = 3,
};

[[nodiscard]] constexpr std::string_view agent_task_status_name(agent_task_status s) noexcept {
  switch (s) {
    case agent_task_status::pending:
      return "pending";
    case agent_task_status::in_progress:
      return "in_progress";
    case agent_task_status::done:
      return "done";
    case agent_task_status::failed:
      return "failed";
  }
  return "pending";
}

[[nodiscard]] inline std::optional<agent_task_status> parse_agent_task_status(
    std::string_view s) noexcept {
  if (s == "pending" || s == "todo")
    return agent_task_status::pending;
  if (s == "in_progress" || s == "start" || s == "active")
    return agent_task_status::in_progress;
  if (s == "done" || s == "completed" || s == "ok")
    return agent_task_status::done;
  if (s == "failed" || s == "fail" || s == "error")
    return agent_task_status::failed;
  return std::nullopt;
}

struct agent_task_item {
  std::uint32_t id = 0;
  std::string title;
  agent_task_status status = agent_task_status::pending;
  std::string owner;
};

class agent_task_board {
 public:
  std::uint32_t add(std::string title, std::string owner = {}) {
    const std::uint32_t id = next_id_++;
    items_.push_back({id, std::move(title), agent_task_status::pending, std::move(owner)});
    return id;
  }

  bool set_status(std::uint32_t id, agent_task_status st) noexcept {
    for (auto &it : items_) {
      if (it.id == id) {
        it.status = st;
        return true;
      }
    }
    return false;
  }

  bool toggle_done(std::uint32_t id) noexcept {
    for (auto &it : items_) {
      if (it.id == id) {
        it.status = (it.status == agent_task_status::done) ? agent_task_status::pending
                                                           : agent_task_status::done;
        return true;
      }
    }
    return false;
  }

  bool remove(std::uint32_t id) {
    const auto old = items_.size();
    std::erase_if(items_, [&](const agent_task_item &t) { return t.id == id; });
    return items_.size() < old;
  }

  void clear() { items_.clear(); }

  [[nodiscard]] std::size_t size() const noexcept { return items_.size(); }
  [[nodiscard]] const std::vector<agent_task_item> &items() const noexcept { return items_; }

  [[nodiscard]] std::size_t count_status(agent_task_status st) const noexcept {
    std::size_t n = 0;
    for (const auto &it : items_)
      if (it.status == st)
        ++n;
    return n;
  }

  [[nodiscard]] std::string serialize_json() const {
    core::json::array arr;
    for (const auto &it : items_) {
      core::json::object o;
      o.insert_or_assign("id", core::json::value(static_cast<std::int64_t>(it.id)));
      o.insert_or_assign("title", core::json::value(it.title));
      o.insert_or_assign("status", core::json::value(std::string(agent_task_status_name(it.status))));
      if (!it.owner.empty())
        o.insert_or_assign("owner", core::json::value(it.owner));
      arr.emplace_back(std::move(o));
    }
    return core::json::dump_canonical(core::json::value(std::move(arr)));
  }

  std::size_t restore_json(std::string_view raw) {
    const auto doc = core::json::parse(raw);
    if (!doc || !doc->is_array())
      return 0;
    items_.clear();
    next_id_ = 1;
    for (const auto &v : *doc->as_array()) {
      if (!v.is_object())
        continue;
      agent_task_item it;
      it.id = static_cast<std::uint32_t>(std::max<std::int64_t>(1, v.int_at("id", next_id_)));
      it.title = std::string(v.string_at("title", ""));
      if (it.title.empty())
        continue;
      if (const auto st = parse_agent_task_status(v.string_at("status", "pending")))
        it.status = *st;
      it.owner = std::string(v.string_at("owner", ""));
      next_id_ = std::max(next_id_, it.id + 1u);
      items_.push_back(std::move(it));
    }
    return items_.size();
  }

 private:
  std::vector<agent_task_item> items_;
  std::uint32_t next_id_ = 1;
};

struct prompt_lint_finding {
  std::string severity;  // "HIGH" or "WARN"
  std::string kind;
  std::string detail;
};

struct prompt_lint_report {
  bool safe = true;
  std::size_t est_tokens = 0;
  bool has_bidi = false;
  std::vector<prompt_lint_finding> findings;
};

[[nodiscard]] inline prompt_lint_report lint_prompt_text(std::string_view text) {
  prompt_lint_report rep;
  rep.est_tokens = (text.size() + 3u) / 4u;

  auto is_tok_char = [](unsigned char c) noexcept {
    return std::isalnum(c) != 0 || c == '_' || c == '-' || c == '.';
  };
  auto has_prefixed_token = [&](std::string_view prefix, std::size_t min_tail) -> bool {
    std::size_t pos = 0;
    while ((pos = text.find(prefix, pos)) != std::string_view::npos) {
      const bool boundary_ok =
          (pos == 0) || !is_tok_char(static_cast<unsigned char>(text[pos - 1]));
      if (boundary_ok) {
        std::size_t tail = 0;
        for (std::size_t i = pos + prefix.size(); i < text.size(); ++i) {
          if (!is_tok_char(static_cast<unsigned char>(text[i])))
            break;
          ++tail;
        }
        if (tail >= min_tail)
          return true;
      }
      pos += prefix.size();
    }
    return false;
  };

  if (has_prefixed_token("sk-ant-", 16)) {
    rep.findings.push_back({"HIGH", "anthropic_api_key", "Detected Anthropic sk-ant-* credential"});
  } else if (has_prefixed_token("sk-proj-", 16) || has_prefixed_token("sk-", 20)) {
    rep.findings.push_back({"HIGH", "openai_api_key", "Detected OpenAI-style sk-* API key"});
  }
  if (has_prefixed_token("ghp_", 16) || has_prefixed_token("gho_", 16) ||
      has_prefixed_token("github_pat_", 16)) {
    rep.findings.push_back({"HIGH", "github_token", "Detected GitHub personal access token"});
  }
  if (has_prefixed_token("syt_", 12)) {
    rep.findings.push_back({"HIGH", "matrix_access_token", "Detected Matrix Synapse syt_* token"});
  }
  if (has_prefixed_token("AKIA", 16)) {
    rep.findings.push_back({"HIGH", "aws_access_key", "Detected AWS AKIA* access key ID"});
  }
  if (text.find("-----BEGIN ") != std::string_view::npos &&
      text.find("PRIVATE KEY-----") != std::string_view::npos) {
    rep.findings.push_back({"HIGH", "private_key_pem", "Detected PEM private key block"});
  }
  if (const auto bp = text.find("Bearer "); bp != std::string_view::npos) {
    std::size_t tail = 0;
    for (std::size_t i = bp + 7; i < text.size(); ++i) {
      if (!is_tok_char(static_cast<unsigned char>(text[i])))
        break;
      ++tail;
    }
    if (tail >= 20)
      rep.findings.push_back({"HIGH", "bearer_token", "Detected inline Authorization Bearer token"});
  }

  for (std::size_t i = 0; i + 2 < text.size(); ++i) {
    const unsigned char b0 = static_cast<unsigned char>(text[i]);
    const unsigned char b1 = static_cast<unsigned char>(text[i + 1]);
    const unsigned char b2 = static_cast<unsigned char>(text[i + 2]);
    if (b0 == 0xE2u &&
        ((b1 == 0x80u && b2 >= 0xAAu && b2 <= 0xAEu) ||
         (b1 == 0x81u && b2 >= 0xA6u && b2 <= 0xA9u))) {
      rep.has_bidi = true;
      rep.findings.push_back({"WARN", "bidi_override", "Contains Unicode RLO/bidi override characters"});
      break;
    }
  }

  for (const auto &f : rep.findings)
    if (f.severity == "HIGH")
      rep.safe = false;
  return rep;
}

// ---------------------------------------------------------------------------
// Milestone 98: Smart Context Compaction Policy (PCV1 Vault v4)
// ---------------------------------------------------------------------------

struct context_compaction_policy {
  bool auto_compact = true;
  std::uint8_t trigger_pct = 80;
  std::uint32_t keep_recent_turns = 6;
  bool pin_project_rules = true;
  bool pin_hermes_memory = true;

  [[nodiscard]] bool should_compact(std::size_t used_tokens,
                                    std::size_t limit_tokens) const noexcept {
    if (!auto_compact || limit_tokens == 0)
      return false;
    return (used_tokens * 100u) >= (limit_tokens * static_cast<std::size_t>(trigger_pct));
  }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object o;
    o.insert_or_assign("auto_compact", core::json::value(auto_compact));
    o.insert_or_assign("trigger_pct", core::json::value(static_cast<std::int64_t>(trigger_pct)));
    o.insert_or_assign("keep_recent_turns",
                       core::json::value(static_cast<std::int64_t>(keep_recent_turns)));
    o.insert_or_assign("pin_project_rules", core::json::value(pin_project_rules));
    o.insert_or_assign("pin_hermes_memory", core::json::value(pin_hermes_memory));
    return core::json::dump_canonical(core::json::value(std::move(o)));
  }

  bool restore_json(std::string_view raw) {
    const auto doc = core::json::parse(raw);
    if (!doc || !doc->is_object())
      return false;
    auto_compact = doc->bool_at("auto_compact", true);
    trigger_pct = static_cast<std::uint8_t>(
        std::clamp<std::int64_t>(doc->int_at("trigger_pct", 80), 30, 95));
    keep_recent_turns = static_cast<std::uint32_t>(
        std::clamp<std::int64_t>(doc->int_at("keep_recent_turns", 6), 1, 50));
    pin_project_rules = doc->bool_at("pin_project_rules", true);
    pin_hermes_memory = doc->bool_at("pin_hermes_memory", true);
    return true;
  }
};

// ---------------------------------------------------------------------------
// Milestone 166: Solve-Verify-Loop (SVL) Multi-Pass Critic & Consensus Harness
//                (Weighted Rubric Scoring, Monotonic Regression Guard &
//                 Deterministic Convergence Control)
// ---------------------------------------------------------------------------

enum class svl_phase : std::uint8_t {
  idle = 0,
  plan = 1,
  solve = 2,
  critique = 3,
  verify = 4,
  converged = 5,
  aborted = 6,
};

[[nodiscard]] constexpr std::string_view svl_phase_name(svl_phase p) noexcept {
  switch (p) {
    case svl_phase::idle:
      return "idle";
    case svl_phase::plan:
      return "plan";
    case svl_phase::solve:
      return "solve";
    case svl_phase::critique:
      return "critique";
    case svl_phase::verify:
      return "verify";
    case svl_phase::converged:
      return "converged";
    case svl_phase::aborted:
      return "aborted";
  }
  return "idle";
}

struct svl_rubric_criterion {
  std::string name;
  int weight = 1;
  bool passed = false;
  std::string note;
};

struct svl_iteration_record {
  std::uint32_t round = 0;
  std::string proposal_summary;
  int rubric_score_pct = 0;
  bool tests_passed = false;
  bool regression_detected = false;
  std::vector<svl_rubric_criterion> criteria;
};

class svl_consensus_engine {
 public:
  void start_task(std::string goal, int target_score_pct = 90, std::uint32_t max_rounds = 4) {
    goal_ = std::move(goal);
    target_score_pct_ = std::clamp(target_score_pct, 50, 100);
    max_rounds_ = std::max<std::uint32_t>(1u, max_rounds);
    best_score_pct_ = 0;
    history_.clear();
    phase_ = svl_phase::solve;
  }

  svl_iteration_record submit_iteration(std::string proposal_summary,
                                        std::vector<svl_rubric_criterion> criteria,
                                        bool tests_passed) {
    svl_iteration_record rec;
    rec.round = static_cast<std::uint32_t>(history_.size() + 1u);
    rec.proposal_summary = std::move(proposal_summary);
    rec.tests_passed = tests_passed;

    int total_w = 0;
    int pass_w = 0;
    for (const auto &c : criteria) {
      const int w = std::max(1, c.weight);
      total_w += w;
      if (c.passed)
        pass_w += w;
    }
    rec.rubric_score_pct = total_w > 0 ? ((pass_w * 100) / total_w) : 0;
    rec.regression_detected = (!history_.empty() && rec.rubric_score_pct < best_score_pct_);
    if (rec.rubric_score_pct > best_score_pct_)
      best_score_pct_ = rec.rubric_score_pct;
    rec.criteria = std::move(criteria);

    if (rec.tests_passed && rec.rubric_score_pct >= target_score_pct_) {
      phase_ = svl_phase::converged;
    } else if (rec.round >= max_rounds_) {
      phase_ = svl_phase::aborted;
    } else {
      phase_ = svl_phase::critique;
    }
    history_.push_back(rec);
    return rec;
  }

  [[nodiscard]] svl_phase phase() const noexcept { return phase_; }
  [[nodiscard]] const std::string &goal() const noexcept { return goal_; }
  [[nodiscard]] int best_score_pct() const noexcept { return best_score_pct_; }
  [[nodiscard]] std::size_t rounds_run() const noexcept { return history_.size(); }
  [[nodiscard]] const std::vector<svl_iteration_record> &history() const noexcept {
    return history_;
  }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("goal", core::json::value(goal_));
    root.insert_or_assign("phase", core::json::value(std::string(svl_phase_name(phase_))));
    root.insert_or_assign("target_score_pct",
                          core::json::value(static_cast<std::int64_t>(target_score_pct_)));
    root.insert_or_assign("best_score_pct",
                          core::json::value(static_cast<std::int64_t>(best_score_pct_)));
    root.insert_or_assign("rounds_run",
                          core::json::value(static_cast<std::int64_t>(history_.size())));
    root.insert_or_assign("max_rounds",
                          core::json::value(static_cast<std::int64_t>(max_rounds_)));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  std::string goal_;
  int target_score_pct_ = 90;
  std::uint32_t max_rounds_ = 4;
  int best_score_pct_ = 0;
  svl_phase phase_ = svl_phase::idle;
  std::vector<svl_iteration_record> history_;
};

// ============================================================================
// M176: Deterministic Agent Tool Execution Record & Replay Sandbox
//       (Zero-side-effect offline cassette playback + strict argument drift
//        detection via canonical FNV-1a 64-bit hashing + JSON serialization)
// ============================================================================

struct tool_replay_frame {
  std::uint32_t seq = 0;
  std::string tool_name;
  std::string canonical_args;
  std::string args_hash_hex;
  std::string stdout_text;
  std::string stderr_text;
  int exit_code = 0;
  std::int64_t duration_ms = 0;
};

struct replay_call_result {
  bool matched = false;
  bool drift_detected = false;
  tool_replay_frame frame{};
  std::string reason;
};

class tool_replay_sandbox {
 public:
  [[nodiscard]] static std::string hash_args_hex(std::string_view args) {
    std::uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : args) {
      h ^= c;
      h *= 1099511628211ULL;
    }
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(16u, '0');
    for (int i = 15; i >= 0; --i) {
      out[static_cast<std::size_t>(i)] = kHex[h & 0xFULL];
      h >>= 4;
    }
    return out;
  }

  void begin_record(std::string cassette_name) {
    cassette_name_ = std::move(cassette_name);
    recording_ = true;
    replaying_ = false;
    frames_.clear();
    cursor_ = 0;
    hits_ = 0;
    drifts_ = 0;
  }

  void record_call(std::string tool_name, std::string canonical_args, std::string stdout_text,
                   std::string stderr_text = {}, int exit_code = 0, std::int64_t duration_ms = 1) {
    if (!recording_)
      begin_record("default-cassette");
    tool_replay_frame f;
    f.seq = static_cast<std::uint32_t>(frames_.size() + 1u);
    f.tool_name = std::move(tool_name);
    f.args_hash_hex = hash_args_hex(canonical_args);
    f.canonical_args = std::move(canonical_args);
    f.stdout_text = std::move(stdout_text);
    f.stderr_text = std::move(stderr_text);
    f.exit_code = exit_code;
    f.duration_ms = duration_ms;
    frames_.push_back(std::move(f));
  }

  void begin_replay(bool strict_args = true) {
    recording_ = false;
    replaying_ = true;
    strict_args_ = strict_args;
    cursor_ = 0;
  }

  [[nodiscard]] replay_call_result replay_call(std::string_view tool_name,
                                               std::string_view canonical_args) {
    replay_call_result res;
    if (!replaying_ || cursor_ >= frames_.size()) {
      res.drift_detected = true;
      res.reason = "cassette exhausted or replay mode inactive";
      ++drifts_;
      return res;
    }
    const auto &expected = frames_[cursor_];
    const std::string got_hash = hash_args_hex(canonical_args);
    if (expected.tool_name != tool_name) {
      res.drift_detected = true;
      res.reason = "tool name drift: expected '" + expected.tool_name + "', got '" +
                   std::string(tool_name) + "'";
      ++drifts_;
      return res;
    }
    if (strict_args_ && expected.args_hash_hex != got_hash) {
      res.drift_detected = true;
      res.reason = "args hash drift on tool '" + expected.tool_name + "'";
      ++drifts_;
      return res;
    }
    ++cursor_;
    ++hits_;
    res.matched = true;
    res.frame = expected;
    return res;
  }

  [[nodiscard]] std::string export_cassette_json() const {
    core::json::object root;
    root.insert_or_assign("cassette", core::json::value(cassette_name_));
    root.insert_or_assign("frame_count",
                          core::json::value(static_cast<std::int64_t>(frames_.size())));
    core::json::array arr;
    for (const auto &f : frames_) {
      core::json::object o;
      o.insert_or_assign("seq", core::json::value(static_cast<std::int64_t>(f.seq)));
      o.insert_or_assign("tool", core::json::value(f.tool_name));
      o.insert_or_assign("args", core::json::value(f.canonical_args));
      o.insert_or_assign("args_hash", core::json::value(f.args_hash_hex));
      o.insert_or_assign("stdout", core::json::value(f.stdout_text));
      o.insert_or_assign("stderr", core::json::value(f.stderr_text));
      o.insert_or_assign("exit_code", core::json::value(static_cast<std::int64_t>(f.exit_code)));
      o.insert_or_assign("duration_ms", core::json::value(f.duration_ms));
      arr.emplace_back(std::move(o));
    }
    root.insert_or_assign("frames", core::json::value(std::move(arr)));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

  [[nodiscard]] bool import_cassette_json(std::string_view raw_json) {
    const auto doc = core::json::parse(raw_json);
    if (!doc || !doc->is_object())
      return false;
    const auto *arr = doc->find("frames");
    if (!arr || !arr->is_array())
      return false;
    cassette_name_ = std::string(doc->string_at("cassette", "imported"));
    frames_.clear();
    cursor_ = 0;
    recording_ = false;
    replaying_ = false;
    for (const auto &item : *arr->as_array()) {
      if (!item.is_object())
        continue;
      tool_replay_frame f;
      f.seq = static_cast<std::uint32_t>(item.int_at("seq", static_cast<std::int64_t>(frames_.size() + 1u)));
      f.tool_name = std::string(item.string_at("tool", ""));
      f.canonical_args = std::string(item.string_at("args", ""));
      f.args_hash_hex = std::string(item.string_at("args_hash", hash_args_hex(f.canonical_args)));
      f.stdout_text = std::string(item.string_at("stdout", ""));
      f.stderr_text = std::string(item.string_at("stderr", ""));
      f.exit_code = static_cast<int>(item.int_at("exit_code", 0));
      f.duration_ms = item.int_at("duration_ms", 0);
      frames_.push_back(std::move(f));
    }
    return true;
  }

  [[nodiscard]] std::size_t frame_count() const noexcept { return frames_.size(); }
  [[nodiscard]] std::uint64_t replay_hits() const noexcept { return hits_; }
  [[nodiscard]] std::uint64_t drift_mismatches() const noexcept { return drifts_; }
  [[nodiscard]] const std::string &cassette_name() const noexcept { return cassette_name_; }

  [[nodiscard]] std::string serialize_status_json() const {
    core::json::object root;
    root.insert_or_assign("cassette", core::json::value(cassette_name_));
    root.insert_or_assign("frames", core::json::value(static_cast<std::int64_t>(frames_.size())));
    root.insert_or_assign("replay_hits", core::json::value(static_cast<std::int64_t>(hits_)));
    root.insert_or_assign("drift_mismatches",
                          core::json::value(static_cast<std::int64_t>(drifts_)));
    root.insert_or_assign("replaying", core::json::value(replaying_));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  std::string cassette_name_ = "none";
  bool recording_ = false;
  bool replaying_ = false;
  bool strict_args_ = true;
  std::size_t cursor_ = 0;
  std::uint64_t hits_ = 0;
  std::uint64_t drifts_ = 0;
  std::vector<tool_replay_frame> frames_;
};

}  // namespace pchat::agent
