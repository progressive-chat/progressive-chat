// SPDX-License-Identifier: AGPL-3.0-only
// pchat.agent.swarm -- Pure C++26 Multi-Agent Swarm, Subagent Orchestrator &
// M125 Multi-Agent DAG Scheduler (shared message board, @mention wakeups,
// Kahn layered topological wave planning, cycle detection, retries, per-node &
// graph-wide token budgets, and monotonic anti-escalation approval inheritance).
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

// ---------------------------------------------------------------------------
// Milestone 125: Pure C++26 Multi-Agent DAG Scheduler (Kahn Layered Waves,
//                Cycle Detection, Retries, Upstream Failure Propagation & Budgets)
// ---------------------------------------------------------------------------

enum class dag_node_status : std::uint8_t {
  pending = 0,
  running = 1,
  done = 2,
  failed = 3,
  skipped = 4,
  cancelled = 5,
  budget_blocked = 6,
};

[[nodiscard]] constexpr std::string_view dag_node_status_name(dag_node_status st) noexcept {
  switch (st) {
    case dag_node_status::pending: return "pending";
    case dag_node_status::running: return "running";
    case dag_node_status::done: return "done";
    case dag_node_status::failed: return "failed";
    case dag_node_status::skipped: return "skipped";
    case dag_node_status::cancelled: return "cancelled";
    case dag_node_status::budget_blocked: return "budget_blocked";
  }
  return "pending";
}

struct dag_node {
  std::string id;
  swarm_role role = swarm_role::coder;
  std::vector<std::string> depends_on;
  std::string prompt;
  std::uint64_t token_budget = 50'000;
  std::uint64_t tokens_used = 0;
  std::uint32_t max_retries = 1;
  std::uint32_t attempts = 0;
  dag_node_status status = dag_node_status::pending;
  std::string output;
  std::string error;
  std::size_t wave_index = 0;
};

struct dag_wave_plan {
  bool valid = false;
  bool has_cycle = false;
  std::string error;
  std::vector<std::vector<std::string>> waves;
};

struct dag_node_exec_outcome {
  bool ok = false;
  std::uint64_t tokens_used = 0;
  std::string output;
  std::string error;
};

struct dag_run_result {
  bool ok = false;
  std::size_t waves_executed = 0;
  std::size_t succeeded = 0;
  std::size_t failed = 0;
  std::size_t skipped = 0;
  std::size_t cancelled = 0;
  std::size_t budget_blocked = 0;
  std::uint64_t total_tokens_used = 0;
  std::string error;
};

class dag_scheduler {
 public:
  void create(std::string name, std::uint64_t total_token_budget = 500'000) {
    name_ = name.empty() ? std::string("default-dag") : std::move(name);
    total_token_budget_ = std::max<std::uint64_t>(total_token_budget, 100u);
    total_tokens_used_ = 0;
    cancelled_ = false;
    nodes_.clear();
  }

  void clear() {
    nodes_.clear();
    total_tokens_used_ = 0;
    cancelled_ = false;
  }

  bool add_node(dag_node node) {
    if (node.id.empty() || nodes_.contains(node.id))
      return false;
    if (node.token_budget == 0)
      node.token_budget = 50'000;
    const std::string key = node.id;
    nodes_.insert_or_assign(key, std::move(node));
    return true;
  }

  void cancel() noexcept {
    cancelled_ = true;
    for (auto &[_, n] : nodes_) {
      if (n.status == dag_node_status::pending || n.status == dag_node_status::running)
        n.status = dag_node_status::cancelled;
    }
  }

  // Kahn's layered topological sort: returns parallelizable execution waves or detects cycles / missing deps.
  [[nodiscard]] dag_wave_plan compute_wave_plan() const {
    dag_wave_plan plan;
    if (nodes_.empty()) {
      plan.valid = true;
      return plan;
    }

    std::map<std::string, std::size_t, std::less<>> in_degree;
    std::map<std::string, std::vector<std::string>, std::less<>> adj;
    for (const auto &[id, _] : nodes_)
      in_degree[id] = 0;

    for (const auto &[id, node] : nodes_) {
      for (const auto &dep : node.depends_on) {
        if (dep == id) {
          plan.has_cycle = true;
          plan.error = "self-dependency cycle on node '" + id + "'";
          return plan;
        }
        if (!nodes_.contains(dep)) {
          plan.error = "node '" + id + "' depends on unknown node '" + dep + "'";
          return plan;
        }
        adj[dep].push_back(id);
        ++in_degree[id];
      }
    }

    std::vector<std::string> current_wave;
    for (const auto &[id, deg] : in_degree) {
      if (deg == 0)
        current_wave.push_back(id);
    }

    std::size_t visited = 0;
    while (!current_wave.empty()) {
      std::ranges::sort(current_wave);
      plan.waves.push_back(current_wave);
      visited += current_wave.size();
      std::vector<std::string> next_wave;
      for (const auto &u : current_wave) {
        if (const auto it = adj.find(u); it != adj.end()) {
          for (const auto &v : it->second) {
            if (--in_degree[v] == 0)
              next_wave.push_back(v);
          }
        }
      }
      current_wave = std::move(next_wave);
    }

    if (visited != nodes_.size()) {
      plan.has_cycle = true;
      plan.error = "dependency cycle detected across " +
                   std::to_string(nodes_.size() - visited) + " node(s)";
      plan.waves.clear();
      return plan;
    }
    plan.valid = true;
    return plan;
  }

  // Execute all DAG waves deterministically with budget caps, retries, and upstream failure propagation.
  [[nodiscard]] dag_run_result run(
      const std::function<dag_node_exec_outcome(const dag_node &)> &runner) {
    dag_run_result res;
    const auto plan = compute_wave_plan();
    if (!plan.valid) {
      res.error = plan.error;
      return res;
    }
    cancelled_ = false;
    total_tokens_used_ = 0;
    for (auto &[_, n] : nodes_) {
      n.status = dag_node_status::pending;
      n.attempts = 0;
      n.tokens_used = 0;
      n.output.clear();
      n.error.clear();
    }

    for (std::size_t w = 0; w < plan.waves.size(); ++w) {
      ++res.waves_executed;
      for (const auto &id : plan.waves[w]) {
        auto &node = nodes_.at(id);
        node.wave_index = w;
        if (cancelled_) {
          node.status = dag_node_status::cancelled;
          ++res.cancelled;
          continue;
        }
        bool upstream_ok = true;
        for (const auto &dep : node.depends_on) {
          if (nodes_.at(dep).status != dag_node_status::done) {
            upstream_ok = false;
            break;
          }
        }
        if (!upstream_ok) {
          node.status = dag_node_status::skipped;
          node.error = "skipped due to failed/blocked upstream dependency";
          ++res.skipped;
          continue;
        }
        if (total_tokens_used_ >= total_token_budget_) {
          node.status = dag_node_status::budget_blocked;
          node.error = "DAG total token budget exhausted";
          ++res.budget_blocked;
          continue;
        }

        node.status = dag_node_status::running;
        const std::uint32_t max_attempts = node.max_retries + 1u;
        bool node_done = false;
        for (std::uint32_t att = 1; att <= max_attempts; ++att) {
          node.attempts = att;
          dag_node_exec_outcome out;
          if (runner) {
            out = runner(node);
          } else {
            out.ok = true;
            out.tokens_used = std::min<std::uint64_t>(
                node.token_budget, 120u + static_cast<std::uint64_t>(node.prompt.size()) * 2u);
            out.output = "[" + std::string(role_name(node.role)) + "] completed: " + node.prompt;
          }
          if (node.tokens_used + out.tokens_used > node.token_budget ||
              total_tokens_used_ + out.tokens_used > total_token_budget_) {
            node.status = dag_node_status::budget_blocked;
            node.error = "node/DAG token budget exceeded";
            ++res.budget_blocked;
            node_done = false;
            break;
          }
          node.tokens_used += out.tokens_used;
          total_tokens_used_ += out.tokens_used;
          if (out.ok) {
            node.output = std::move(out.output);
            node.error.clear();
            node.status = dag_node_status::done;
            ++res.succeeded;
            node_done = true;
            break;
          }
          node.error = out.error.empty() ? std::string("runner reported failure") : std::move(out.error);
        }
        if (!node_done && node.status == dag_node_status::running) {
          node.status = dag_node_status::failed;
          ++res.failed;
        }
      }
    }

    res.total_tokens_used = total_tokens_used_;
    res.ok = (res.failed == 0 && res.budget_blocked == 0 && res.cancelled == 0 &&
              res.succeeded == nodes_.size());
    return res;
  }

  [[nodiscard]] std::string render_ascii_graph() const {
    const auto plan = compute_wave_plan();
    if (!plan.valid)
      return "DAG [" + name_ + "] INVALID: " + plan.error;
    std::string out = "DAG [" + name_ + "] (" + std::to_string(nodes_.size()) + " nodes, " +
                      std::to_string(plan.waves.size()) + " waves, tokens=" +
                      std::to_string(total_tokens_used_) + "/" +
                      std::to_string(total_token_budget_) + "):";
    for (std::size_t w = 0; w < plan.waves.size(); ++w) {
      out += "\n  Wave " + std::to_string(w) + ":";
      for (const auto &id : plan.waves[w]) {
        const auto &n = nodes_.at(id);
        out += " [" + id + "(" + std::string(role_name(n.role)) + "):" +
               std::string(dag_node_status_name(n.status)) + "]";
      }
    }
    return out;
  }

  [[nodiscard]] const std::string &name() const noexcept { return name_; }
  [[nodiscard]] std::size_t node_count() const noexcept { return nodes_.size(); }
  [[nodiscard]] std::uint64_t total_tokens_used() const noexcept { return total_tokens_used_; }
  [[nodiscard]] std::uint64_t total_token_budget() const noexcept { return total_token_budget_; }

  [[nodiscard]] std::size_t completed_count() const noexcept {
    std::size_t c = 0;
    for (const auto &[_, n] : nodes_)
      if (n.status == dag_node_status::done)
        ++c;
    return c;
  }

  [[nodiscard]] const dag_node *find_node(std::string_view id) const noexcept {
    const auto it = nodes_.find(id);
    return it == nodes_.end() ? nullptr : &it->second;
  }

  [[nodiscard]] std::string serialize_json() const {
    const auto plan = compute_wave_plan();
    json::object root;
    root.insert_or_assign("name", json::value(name_));
    root.insert_or_assign("valid", json::value(plan.valid));
    root.insert_or_assign("has_cycle", json::value(plan.has_cycle));
    root.insert_or_assign("waves", json::value(static_cast<std::int64_t>(plan.waves.size())));
    root.insert_or_assign("nodes_count", json::value(static_cast<std::int64_t>(nodes_.size())));
    root.insert_or_assign("completed", json::value(static_cast<std::int64_t>(completed_count())));
    root.insert_or_assign("tokens_used", json::value(static_cast<std::int64_t>(total_tokens_used_)));
    root.insert_or_assign("token_budget",
                          json::value(static_cast<std::int64_t>(total_token_budget_)));
    json::array narr;
    for (const auto &[_, n] : nodes_) {
      json::object o;
      o.insert_or_assign("id", json::value(n.id));
      o.insert_or_assign("role", json::value(std::string(role_name(n.role))));
      o.insert_or_assign("status", json::value(std::string(dag_node_status_name(n.status))));
      o.insert_or_assign("wave", json::value(static_cast<std::int64_t>(n.wave_index)));
      o.insert_or_assign("attempts", json::value(static_cast<std::int64_t>(n.attempts)));
      o.insert_or_assign("tokens_used", json::value(static_cast<std::int64_t>(n.tokens_used)));
      narr.emplace_back(std::move(o));
    }
    root.insert_or_assign("nodes", json::value(std::move(narr)));
    return json::dump_canonical(json::value(std::move(root)));
  }

 private:
  std::string name_ = "default-dag";
  std::uint64_t total_token_budget_ = 500'000;
  std::uint64_t total_tokens_used_ = 0;
  bool cancelled_ = false;
  std::map<std::string, dag_node, std::less<>> nodes_;
};

}  // namespace pchat::agent::swarm
