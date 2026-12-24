// SPDX-License-Identifier: AGPL-3.0-only
// pchat.agent.swarm -- Pure C++26 Multi-Agent Swarm & Subagent Orchestrator
// (shared message board, @mention wakeups, per-worker & swarm-wide token budget
// enforcement, monotonic anti-escalation approval inheritance, and JSON state).
export module pchat.agent.swarm;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.agent.harness;
import pchat.agent.cordis;

export namespace pchat::agent::swarm {

namespace json = pchat::core::json;

enum class swarm_role : std::uint8_t {
  coordinator = 0,
  researcher = 1,
  coder = 2,
  reviewer = 3,
  verifier = 4,
  custom = 5,
};

[[nodiscard]] constexpr std::string_view role_name(swarm_role r) noexcept {
  switch (r) {
    case swarm_role::coordinator: return "coordinator";
    case swarm_role::researcher: return "researcher";
    case swarm_role::coder: return "coder";
    case swarm_role::reviewer: return "reviewer";
    case swarm_role::verifier: return "verifier";
    case swarm_role::custom: return "custom";
  }
  return "custom";
}

[[nodiscard]] inline swarm_role parse_role(std::string_view s) noexcept {
  if (s == "coordinator") return swarm_role::coordinator;
  if (s == "researcher") return swarm_role::researcher;
  if (s == "coder") return swarm_role::coder;
  if (s == "reviewer") return swarm_role::reviewer;
  if (s == "verifier") return swarm_role::verifier;
  return swarm_role::custom;
}

enum class worker_state : std::uint8_t {
  waiting = 0,
  working = 1,
  blocked = 2,
  done = 3,
  killed = 4,
};

[[nodiscard]] constexpr std::string_view worker_state_name(worker_state st) noexcept {
  switch (st) {
    case worker_state::waiting: return "waiting";
    case worker_state::working: return "working";
    case worker_state::blocked: return "blocked";
    case worker_state::done: return "done";
    case worker_state::killed: return "killed";
  }
  return "waiting";
}

struct swarm_member {
  std::string name;
  swarm_role role = swarm_role::coder;
  harness_profile profile = harness_profile::progressive_ultra;
  approval_policy approvals = approval_policy::auto_read_ask_write;
  std::string model_id = "claude-sonnet-4-5";
  std::string workspace_mode = "share";  // inherit, share, branch
  worker_state state = worker_state::waiting;
  std::uint64_t token_budget = 200'000;
  std::uint64_t tokens_used = 0;
  std::string brief;
  std::string completion_summary;
};

struct board_message {
  std::uint64_t seq = 0;
  core::moment timestamp_ms = 0;
  std::string from;
  std::vector<std::string> mentions;
  std::string body;
};

// Extract lowercase @mentions from a swarm message board post.
[[nodiscard]] inline std::vector<std::string> extract_board_mentions(std::string_view text) {
  std::vector<std::string> out;
  std::size_t i = 0;
  while (i < text.size()) {
    if (text[i] == '@' && (i == 0 || !std::isalnum(static_cast<unsigned char>(text[i - 1])))) {
      std::size_t j = i + 1;
      while (j < text.size() &&
             (std::isalnum(static_cast<unsigned char>(text[j])) || text[j] == '-' ||
              text[j] == '_')) {
        ++j;
      }
      if (j > i + 1)
        out.emplace_back(text.substr(i + 1, j - (i + 1)));
      i = j;
      continue;
    }
    ++i;
  }
  return out;
}

class swarm_orchestrator {
 public:
  explicit swarm_orchestrator(std::string title = "Progressive Swarm",
                              approval_policy parent_policy = approval_policy::auto_read_ask_write,
                              std::uint64_t total_token_budget = 2'000'000)
      : title_(std::move(title)),
        parent_policy_(parent_policy),
        total_token_budget_(total_token_budget) {}

  void set_parent_policy(approval_policy p) noexcept { parent_policy_ = p; }
  [[nodiscard]] const std::string &title() const noexcept { return title_; }
  void set_title(std::string t) { title_ = std::move(t); }

  // Spawn a named worker enforcing unique names and strict monotonic non-escalation
  // (a child worker can NEVER receive a more permissive approval_policy than the parent).
  [[nodiscard]] bool spawn_worker(std::string name, swarm_role role, harness_profile profile,
                                  approval_policy requested_policy, std::string model_id,
                                  std::string workspace_mode, std::uint64_t token_budget,
                                  std::string brief, core::moment now_ms = 0) {
    if (name.empty() || name == "all" || name == "coordinator" || members_.contains(name))
      return false;
    // Clamp policy monotonically to parent_policy_ (anti-escalation invariant).
    const approval_policy effective_policy =
        cordis::can_transition_approval_policy(cordis::control_caller::agent_tool, parent_policy_,
                                               requested_policy)
            ? requested_policy
            : parent_policy_;

    swarm_member m;
    m.name = name;
    m.role = role;
    m.profile = profile;
    m.approvals = effective_policy;
    m.model_id = std::move(model_id);
    m.workspace_mode = std::move(workspace_mode);
    m.state = worker_state::working;
    m.token_budget = token_budget > 0 ? token_budget : 200'000u;
    m.brief = brief;
    members_.insert_or_assign(name, std::move(m));

    (void)post_message("coordinator", "@" + name + " " + brief, now_ms);
    return true;
  }

  // Post a public message to the swarm board, waking any @mentioned waiting workers.
  std::uint64_t post_message(std::string from, std::string body, core::moment now_ms = 0) {
    auto mentions = extract_board_mentions(body);
    const bool wake_all =
        std::ranges::find(mentions, std::string("all")) != mentions.end();
    for (auto &[mname, m] : members_) {
      if (m.state == worker_state::killed || m.state == worker_state::done)
        continue;
      if (wake_all || std::ranges::find(mentions, mname) != mentions.end()) {
        if (m.state == worker_state::waiting && m.tokens_used < m.token_budget &&
            total_tokens_used_ < total_token_budget_) {
          m.state = worker_state::working;
        }
      }
    }
    const std::uint64_t seq = next_seq_++;
    board_.push_back({seq, now_ms, std::move(from), std::move(mentions), std::move(body)});
    return seq;
  }

  // Record token usage; returns false and pauses worker if per-worker or swarm cap exceeded.
  [[nodiscard]] bool record_token_usage(std::string_view name, std::uint64_t delta_tokens) {
    auto it = members_.find(std::string(name));
    if (it == members_.end() || it->second.state == worker_state::killed)
      return false;
    it->second.tokens_used += delta_tokens;
    total_tokens_used_ += delta_tokens;
    if (it->second.tokens_used >= it->second.token_budget ||
        total_tokens_used_ >= total_token_budget_) {
      it->second.state = worker_state::blocked;
      return false;
    }
    return true;
  }

  bool set_worker_waiting(std::string_view name) {
    auto it = members_.find(std::string(name));
    if (it == members_.end() || it->second.state == worker_state::killed)
      return false;
    it->second.state = worker_state::waiting;
    return true;
  }

  bool complete_worker(std::string_view name, std::string summary, core::moment now_ms = 0) {
    auto it = members_.find(std::string(name));
    if (it == members_.end() || it->second.state == worker_state::killed)
      return false;
    it->second.state = worker_state::done;
    it->second.completion_summary = summary;
    (void)post_message(std::string(name), "@coordinator DONE: " + summary, now_ms);
    return true;
  }

  bool kill_worker(std::string_view name) {
    auto it = members_.find(std::string(name));
    if (it == members_.end())
      return false;
    it->second.state = worker_state::killed;
    return true;
  }

  [[nodiscard]] const swarm_member *find_member(std::string_view name) const noexcept {
    auto it = members_.find(std::string(name));
    return it == members_.end() ? nullptr : &it->second;
  }

  [[nodiscard]] std::size_t member_count() const noexcept { return members_.size(); }
  [[nodiscard]] std::size_t active_worker_count() const noexcept {
    std::size_t n = 0;
    for (const auto &[_, m] : members_)
      if (m.state == worker_state::working || m.state == worker_state::waiting)
        ++n;
    return n;
  }
  [[nodiscard]] std::uint64_t total_tokens_used() const noexcept { return total_tokens_used_; }
  [[nodiscard]] const std::vector<board_message> &board() const noexcept { return board_; }

  [[nodiscard]] std::string status_summary() const {
    std::string out = "Swarm \"" + title_ + "\" (" + std::to_string(members_.size()) +
                      " member(s), " + std::to_string(board_.size()) + " board msg(s), tokens=" +
                      std::to_string(total_tokens_used_) + "/" +
                      std::to_string(total_token_budget_) + ")";
    for (const auto &[_, m] : members_) {
      out += " | " + m.name + "[" + std::string(role_name(m.role)) + ":" +
             std::string(worker_state_name(m.state)) + "]";
    }
    return out;
  }

  [[nodiscard]] std::string to_json() const {
    json::object root;
    root.insert_or_assign("title", json::value(title_));
    root.insert_or_assign("total_tokens_used",
                          json::value(static_cast<std::int64_t>(total_tokens_used_)));
    root.insert_or_assign("total_token_budget",
                          json::value(static_cast<std::int64_t>(total_token_budget_)));
    json::array marr;
    for (const auto &[_, m] : members_) {
      json::object mo;
      mo.insert_or_assign("name", json::value(m.name));
      mo.insert_or_assign("role", json::value(std::string(role_name(m.role))));
      mo.insert_or_assign("state", json::value(static_cast<std::int64_t>(m.state)));
      mo.insert_or_assign("tokens_used", json::value(static_cast<std::int64_t>(m.tokens_used)));
      mo.insert_or_assign("token_budget", json::value(static_cast<std::int64_t>(m.token_budget)));
      mo.insert_or_assign("brief", json::value(m.brief));
      marr.emplace_back(std::move(mo));
    }
    root.insert_or_assign("members", json::value(std::move(marr)));
    return json::dump_canonical(json::value(std::move(root)));
  }

  std::size_t restore_json(std::string_view raw) {
    auto doc = json::parse(raw);
    if (!doc || !doc->is_object())
      return 0;
    title_ = std::string(doc->string_at("title", "Progressive Swarm"));
    total_tokens_used_ =
        static_cast<std::uint64_t>(std::max<std::int64_t>(0, doc->int_at("total_tokens_used", 0)));
    const std::int64_t cap = doc->int_at("total_token_budget", 2'000'000);
    if (cap > 0)
      total_token_budget_ = static_cast<std::uint64_t>(cap);
    members_.clear();
    std::size_t loaded = 0;
    if (const auto *marr = doc->find("members"); marr && marr->is_array()) {
      for (const auto &mv : *marr->as_array()) {
        if (!mv.is_object())
          continue;
        swarm_member m;
        m.name = std::string(mv.string_at("name", ""));
        if (m.name.empty())
          continue;
        m.role = parse_role(mv.string_at("role", "coder"));
        m.state = static_cast<worker_state>(
            std::clamp<std::int64_t>(mv.int_at("state", 0), 0, 4));
        m.tokens_used =
            static_cast<std::uint64_t>(std::max<std::int64_t>(0, mv.int_at("tokens_used", 0)));
        m.token_budget = static_cast<std::uint64_t>(
            std::max<std::int64_t>(1, mv.int_at("token_budget", 200'000)));
        m.brief = std::string(mv.string_at("brief", ""));
        const std::string key = m.name;
        members_.insert_or_assign(key, std::move(m));
        ++loaded;
      }
    }
    return loaded;
  }

 private:
  std::string title_;
  approval_policy parent_policy_ = approval_policy::auto_read_ask_write;
  std::uint64_t total_token_budget_ = 2'000'000;
  std::uint64_t total_tokens_used_ = 0;
  std::uint64_t next_seq_ = 1;
  std::map<std::string, swarm_member, std::less<>> members_;
  std::vector<board_message> board_;
};

}  // namespace pchat::agent::swarm
