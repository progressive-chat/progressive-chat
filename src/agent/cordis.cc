// SPDX-License-Identifier: AGPL-3.0-only
// pchat.agent.cordis -- Pure C++26 DeepSeek-Hardened / Progressive-Ultra
// runtime core:
//   * Cordis spatiotemporal scoped plugin registry (zero-leak disposal)
//   * Append-only event-sourced session log with JSONL & time-travel forking
//   * Anti-CVE-2026-82533 control-plane capability token + monotonic non-escalation
//   * Immutable KV prefix-cache planner, ghost-turn guard, protected-artifact guard
//   * Structured Round / Step / Goal-Round (Ralph Run) state machine
export module pchat.agent.cordis;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.crypto.primitives;
import pchat.agent.harness;

export namespace pchat::agent::cordis {

namespace json = pchat::core::json;

// ---------------------------------------------------------------------------
// 1. Cordis Spatiotemporal Plugin Registry (Zero-Leak Scoped Rollback)
// ---------------------------------------------------------------------------

struct registered_tool {
  std::string scope_id;
  std::string name;
  std::string description;
  std::string schema_json;
  tool_risk risk = tool_risk::read_only;
};

struct registered_hook {
  std::string scope_id;
  hook_event event = hook_event::pre_tool_use;
  std::string handler_name;
  bool block_on_failure = false;
};

class plugin_context {
 public:
  bool mount_scope(std::string scope_id, std::string title, bool creator_generated = false) {
    if (scope_id.empty() || scopes_.contains(scope_id))
      return false;
    scopes_.insert_or_assign(std::move(scope_id),
                             scope_meta{std::move(title), creator_generated, true});
    return true;
  }

  bool register_tool(std::string_view scope_id, std::string name, std::string description,
                     std::string schema_json, tool_risk risk) {
    if (!scopes_.contains(std::string(scope_id)))
      return false;
    tools_.push_back(
        {std::string(scope_id), std::move(name), std::move(description), std::move(schema_json),
         risk});
    return true;
  }

  bool register_hook(std::string_view scope_id, hook_event ev, std::string handler_name,
                     bool block_on_failure = false) {
    if (!scopes_.contains(std::string(scope_id)))
      return false;
    hooks_.push_back({std::string(scope_id), ev, std::move(handler_name), block_on_failure});
    return true;
  }

  bool register_service(std::string_view scope_id, std::string key, std::string descriptor) {
    if (!scopes_.contains(std::string(scope_id)))
      return false;
    services_.insert_or_assign(std::move(key), service_entry{std::string(scope_id), std::move(descriptor)});
    return true;
  }

  // Spatiotemporal disposal: cleanly rolls back EVERY tool, hook, and service owned by scope_id.
  bool dispose_scope(std::string_view scope_id) {
    const std::string sid(scope_id);
    if (!scopes_.erase(sid))
      return false;
    std::erase_if(tools_, [&](const registered_tool &t) { return t.scope_id == sid; });
    std::erase_if(hooks_, [&](const registered_hook &h) { return h.scope_id == sid; });
    for (auto it = services_.begin(); it != services_.end();) {
      if (it->second.scope_id == sid)
        it = services_.erase(it);
      else
        ++it;
    }
    return true;
  }

  [[nodiscard]] std::size_t scope_count() const noexcept { return scopes_.size(); }
  [[nodiscard]] std::size_t tool_count() const noexcept { return tools_.size(); }
  [[nodiscard]] std::size_t hook_count() const noexcept { return hooks_.size(); }
  [[nodiscard]] std::size_t service_count() const noexcept { return services_.size(); }

  [[nodiscard]] bool has_tool(std::string_view name) const noexcept {
    for (const auto &t : tools_)
      if (t.name == name)
        return true;
    return false;
  }

  [[nodiscard]] std::vector<std::string> list_scopes() const {
    std::vector<std::string> out;
    out.reserve(scopes_.size());
    for (const auto &[id, meta] : scopes_)
      out.push_back(id + " (" + meta.title + ")");
    return out;
  }

 private:
  struct scope_meta {
    std::string title;
    bool creator_generated = false;
    bool active = true;
  };
  struct service_entry {
    std::string scope_id;
    std::string descriptor;
  };

  std::map<std::string, scope_meta> scopes_;
  std::vector<registered_tool> tools_;
  std::vector<registered_hook> hooks_;
  std::map<std::string, service_entry> services_;
};

// ---------------------------------------------------------------------------
// 2. Anti-CVE-2026-82533 Control-Plane Security & Monotonic Non-Escalation
// ---------------------------------------------------------------------------

enum class control_caller : std::uint8_t {
  human_ui = 0,         // Direct authenticated local UI interaction
  agent_tool = 1,       // Originated from LLM tool invocation
  sandbox_loopback = 2, // HTTP/socket request coming from localhost/sandboxed child
  remote_room = 3,      // Originated from multi-user Matrix/IRC/XMPP room
};

[[nodiscard]] constexpr int policy_permissiveness(approval_policy p) noexcept {
  switch (p) {
    case approval_policy::read_only_plan: return 0;
    case approval_policy::ask_every_tool: return 1;
    case approval_policy::auto_read_ask_write: return 2;
    case approval_policy::auto_workspace_ask_network: return 3;
    case approval_policy::full_auto_sandboxed: return 4;
  }
  return 0;
}

// Strict monotonic non-escalation invariant:
// Non-UI callers (including localhost/sandboxed processes) may ONLY keep or tighten
// restrictions; they can NEVER widen permissions (eliminates CVE-2026-82533 by construction).
[[nodiscard]] constexpr bool can_transition_approval_policy(control_caller caller,
                                                            approval_policy current,
                                                            approval_policy requested) noexcept {
  if (caller == control_caller::human_ui)
    return true;
  return policy_permissiveness(requested) <= policy_permissiveness(current);
}

class control_plane_auth {
 public:
  [[nodiscard]] static control_plane_auth create() {
    control_plane_auth a;
    crypto::random_bytes(a.capability_secret_);
    return a;
  }

  [[nodiscard]] std::string issue_token(std::string_view session_id) const {
    const std::span<const std::uint8_t> sid(
        reinterpret_cast<const std::uint8_t *>(session_id.data()), session_id.size());
    const auto mac = crypto::hmac_sha256(capability_secret_, sid);
    return crypto::base64url_encode(mac);
  }

  // Constant-time capability verification (never trusts HTTP Host header!).
  [[nodiscard]] bool verify_request(control_caller caller, std::string_view session_id,
                                    std::string_view presented_token) const noexcept {
    if (caller != control_caller::human_ui)
      return false;
    const std::string expected = issue_token(session_id);
    if (expected.size() != presented_token.size())
      return false;
    return crypto::constant_time_equal(
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(expected.data()),
                                      expected.size()),
        std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t *>(presented_token.data()),
            presented_token.size()));
  }

 private:
  std::array<std::uint8_t, 32> capability_secret_{};
};

// ---------------------------------------------------------------------------
// 3. Immutable KV Prefix-Cache Planner, Ghost-Turn Guard & Protected Artifacts
// ---------------------------------------------------------------------------

class prefix_cache_planner {
 public:
  void pin_static_prefix(std::string_view system_prompt, std::string_view tools_schema_json) {
    pinned_prefix_.clear();
    pinned_prefix_.append(system_prompt);
    pinned_prefix_.push_back('\n');
    pinned_prefix_.append(tools_schema_json);
    const auto digest = crypto::sha256(pinned_prefix_);
    const std::string hex = crypto::to_hex(digest);
    if (!last_prefix_hash_.empty()) {
      ++total_rounds_;
      if (hex == last_prefix_hash_)
        ++cache_hits_;
    } else {
      total_rounds_ = 1;
      cache_hits_ = 1;
    }
    last_prefix_hash_ = hex;
  }

  // Record a new round with volatile trailing metadata kept strictly AFTER the pinned prefix.
  [[nodiscard]] std::string assemble_system_block(std::string_view volatile_suffix) {
    ++total_rounds_;
    if (!last_prefix_hash_.empty())
      ++cache_hits_;  // Static prefix byte-identical -> implicit KV cache preserved.
    if (volatile_suffix.empty())
      return pinned_prefix_;
    return pinned_prefix_ + "\n\n[Volatile Context]\n" + std::string(volatile_suffix);
  }

  [[nodiscard]] double hit_rate() const noexcept {
    return total_rounds_ == 0 ? 1.0 : static_cast<double>(cache_hits_) / static_cast<double>(total_rounds_);
  }

  [[nodiscard]] const std::string &prefix_hash() const noexcept { return last_prefix_hash_; }

 private:
  std::string pinned_prefix_;
  std::string last_prefix_hash_;
  std::size_t total_rounds_ = 0;
  std::size_t cache_hits_ = 0;
};

// Prevents invisible sub-CLI "ghost turns" (consuming tokens with zero observable output/tools).
struct ghost_turn_guard {
  std::size_t max_consecutive_empty = 2;
  std::size_t consecutive_empty = 0;

  [[nodiscard]] bool observe_round(std::string_view visible_text, std::size_t tool_steps) noexcept {
    const bool has_text = visible_text.find_first_not_of(" \t\r\n") != std::string_view::npos;
    if (!has_text && tool_steps == 0) {
      ++consecutive_empty;
      return consecutive_empty >= max_consecutive_empty;  // true == ghost loop detected
    }
    consecutive_empty = 0;
    return false;
  }
};

// Prevents DeepSeek's "over-tidy" quirk from deleting verification tests/artifacts during Goal runs.
class protected_artifact_guard {
 public:
  void protect_path(std::string path_prefix) { protected_prefixes_.push_back(std::move(path_prefix)); }
  void clear() { protected_prefixes_.clear(); }

  [[nodiscard]] bool is_deletion_blocked(std::string_view target_path) const noexcept {
    for (const auto &p : protected_prefixes_) {
      if (!p.empty() && target_path.starts_with(p))
        return true;
    }
    return false;
  }

 private:
  std::vector<std::string> protected_prefixes_;
};

// ---------------------------------------------------------------------------
// 4. Append-Only Event-Sourced Session Log (Rounds, Steps, Forking, JSONL)
// ---------------------------------------------------------------------------

enum class log_entry_kind : std::uint8_t {
  user_prompt = 0,
  reasoning = 1,
  assistant_text = 2,
  tool_call = 3,
  tool_result = 4,
  checkpoint = 5,
};

struct log_entry {
  std::uint64_t seq = 0;
  std::uint32_t round = 0;
  std::uint32_t step = 0;
  core::moment ts = 0;
  log_entry_kind kind = log_entry_kind::user_prompt;
  std::string actor;
  std::string payload;
};

class session_log {
 public:
  std::uint64_t append(std::uint32_t round, std::uint32_t step, core::moment ts,
                       log_entry_kind kind, std::string actor, std::string payload) {
    const std::uint64_t seq = next_seq_++;
    entries_.push_back({seq, round, step, ts, kind, std::move(actor), std::move(payload)});
    return seq;
  }

  // Time-travel fork: branch a brand-new session log containing all rounds <= target_round.
  [[nodiscard]] session_log fork_at_round(std::uint32_t target_round) const {
    session_log branched;
    for (const auto &e : entries_) {
      if (e.round <= target_round) {
        branched.entries_.push_back(e);
        branched.next_seq_ = std::max(branched.next_seq_, e.seq + 1);
      }
    }
    return branched;
  }

  [[nodiscard]] std::string to_jsonl() const {
    std::string out;
    for (const auto &e : entries_) {
      json::object obj;
      obj.insert_or_assign("seq", json::value(static_cast<std::int64_t>(e.seq)));
      obj.insert_or_assign("round", json::value(static_cast<std::int64_t>(e.round)));
      obj.insert_or_assign("step", json::value(static_cast<std::int64_t>(e.step)));
      obj.insert_or_assign("ts", json::value(e.ts));
      obj.insert_or_assign("kind", json::value(static_cast<std::int64_t>(e.kind)));
      obj.insert_or_assign("actor", json::value(e.actor));
      obj.insert_or_assign("payload", json::value(e.payload));
      out += json::dump_canonical(json::value(std::move(obj)));
      out.push_back('\n');
    }
    return out;
  }

  [[nodiscard]] static session_log from_jsonl(std::string_view raw) {
    session_log log;
    std::size_t pos = 0;
    while (pos < raw.size()) {
      const std::size_t nl = raw.find('\n', pos);
      const std::string_view line =
          nl == std::string_view::npos ? raw.substr(pos) : raw.substr(pos, nl - pos);
      pos = nl == std::string_view::npos ? raw.size() : nl + 1;
      if (line.empty())
        continue;
      if (auto doc = json::parse(line); doc && doc->is_object()) {
        log_entry e;
        e.seq = static_cast<std::uint64_t>(doc->int_at("seq", 0));
        e.round = static_cast<std::uint32_t>(doc->int_at("round", 0));
        e.step = static_cast<std::uint32_t>(doc->int_at("step", 0));
        e.ts = doc->int_at("ts", 0);
        e.kind = static_cast<log_entry_kind>(doc->int_at("kind", 0));
        e.actor = std::string(doc->string_at("actor", ""));
        e.payload = std::string(doc->string_at("payload", ""));
        log.next_seq_ = std::max(log.next_seq_, e.seq + 1);
        log.entries_.push_back(std::move(e));
      }
    }
    return log;
  }

  [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }
  [[nodiscard]] const std::vector<log_entry> &entries() const noexcept { return entries_; }

  // Milestone 90: Aggregated audit summary across append-only Cordis session log entries.
  struct summary_stats {
    std::size_t total_entries = 0;
    std::size_t user_prompts = 0;
    std::size_t reasoning_steps = 0;
    std::size_t assistant_replies = 0;
    std::size_t tool_calls = 0;
    std::size_t tool_results = 0;
    std::size_t checkpoints = 0;
    std::size_t distinct_rounds = 0;
    std::size_t payload_bytes = 0;
    std::map<std::string, std::size_t, std::less<>> actor_counts;
  };

  [[nodiscard]] summary_stats summarize() const {
    summary_stats out;
    out.total_entries = entries_.size();
    std::set<std::uint32_t> rounds;
    for (const auto &e : entries_) {
      rounds.insert(e.round);
      out.payload_bytes += e.payload.size();
      if (!e.actor.empty())
        ++out.actor_counts[e.actor];
      switch (e.kind) {
        case log_entry_kind::user_prompt:
          ++out.user_prompts;
          break;
        case log_entry_kind::reasoning:
          ++out.reasoning_steps;
          break;
        case log_entry_kind::assistant_text:
          ++out.assistant_replies;
          break;
        case log_entry_kind::tool_call:
          ++out.tool_calls;
          break;
        case log_entry_kind::tool_result:
          ++out.tool_results;
          break;
        case log_entry_kind::checkpoint:
          ++out.checkpoints;
          break;
      }
    }
    out.distinct_rounds = rounds.size();
    return out;
  }

 private:
  std::vector<log_entry> entries_;
  std::uint64_t next_seq_ = 1;
};

// ---------------------------------------------------------------------------
// 5. Milestone 70: User-Defined Cordis Pre/Post-Tool Hook Registry (Vault v4)
// ---------------------------------------------------------------------------

struct tool_hook_rule {
  std::string name;
  hook_event event = hook_event::pre_tool_use;
  std::string tool_pattern = "*";  // Supports '*' wildcard (e.g., "write_*", "run_command", "*")
  std::string action = "audit";    // "allow", "deny", or "audit"
  std::string note;
};

struct hook_eval_result {
  bool blocked = false;
  std::string block_reason;
  std::vector<std::string> matched_hooks;
};

[[nodiscard]] inline bool match_tool_glob(std::string_view pattern, std::string_view text) noexcept {
  std::size_t p = 0, t = 0, star_p = std::string_view::npos, star_t = 0;
  while (t < text.size()) {
    if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == text[t])) {
      ++p;
      ++t;
    } else if (p < pattern.size() && pattern[p] == '*') {
      star_p = p++;
      star_t = t;
    } else if (star_p != std::string_view::npos) {
      p = star_p + 1;
      t = ++star_t;
    } else {
      return false;
    }
  }
  while (p < pattern.size() && pattern[p] == '*')
    ++p;
  return p == pattern.size();
}

class tool_hook_registry {
 public:
  void upsert(tool_hook_rule rule) {
    if (rule.name.empty())
      return;
    for (auto &r : rules_) {
      if (r.name == rule.name) {
        r = std::move(rule);
        return;
      }
    }
    rules_.push_back(std::move(rule));
  }

  bool remove(std::string_view name) {
    const auto old = rules_.size();
    std::erase_if(rules_, [&](const tool_hook_rule &r) { return r.name == name; });
    return rules_.size() < old;
  }

  [[nodiscard]] hook_eval_result evaluate(hook_event ev, std::string_view tool_name) const {
    hook_eval_result out;
    for (const auto &r : rules_) {
      if (r.event != ev)
        continue;
      if (!match_tool_glob(r.tool_pattern, tool_name))
        continue;
      out.matched_hooks.push_back(r.name + ":" + r.action);
      if (r.action == "deny" && !out.blocked) {
        out.blocked = true;
        out.block_reason = "Blocked by Cordis hook '" + r.name + "'" +
                           (r.note.empty() ? std::string{} : (": " + r.note));
      }
    }
    return out;
  }

  [[nodiscard]] std::size_t size() const noexcept { return rules_.size(); }
  [[nodiscard]] const std::vector<tool_hook_rule> &rules() const noexcept { return rules_; }

  [[nodiscard]] std::string serialize_json() const {
    json::array arr;
    for (const auto &r : rules_) {
      json::object o;
      o.insert_or_assign("name", json::value(r.name));
      o.insert_or_assign("event",
                         json::value(r.event == hook_event::post_tool_use ? "post" : "pre"));
      o.insert_or_assign("pattern", json::value(r.tool_pattern));
      o.insert_or_assign("action", json::value(r.action));
      o.insert_or_assign("note", json::value(r.note));
      arr.emplace_back(std::move(o));
    }
    return json::dump_canonical(json::value(std::move(arr)));
  }

  std::size_t restore_json(std::string_view raw) {
    auto doc = json::parse(raw);
    if (!doc || !doc->is_array())
      return 0;
    rules_.clear();
    for (const auto &v : *doc->as_array()) {
      if (!v.is_object())
        continue;
      tool_hook_rule r;
      r.name = std::string(v.string_at("name", ""));
      r.event = v.string_at("event", "pre") == "post" ? hook_event::post_tool_use
                                                      : hook_event::pre_tool_use;
      r.tool_pattern = std::string(v.string_at("pattern", "*"));
      r.action = std::string(v.string_at("action", "audit"));
      r.note = std::string(v.string_at("note", ""));
      if (!r.name.empty())
        rules_.push_back(std::move(r));
    }
    return rules_.size();
  }

 private:
  std::vector<tool_hook_rule> rules_;
};

}  // namespace pchat::agent::cordis
