// SPDX-License-Identifier: AGPL-3.0-only
// pchat.agent.client -- Live HTTP/SSE & Connect-JSON client adapters for
// AgyRemote (antigravity-remote-server), OpenAI Chat/Responses, Anthropic
// Messages, and per-agent egress audit telemetry.
export module pchat.agent.client;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.agent.harness;
import pchat.agent.wire;
import pchat.net.http;

export namespace pchat::agent::client {

namespace json = pchat::core::json;

struct egress_audit_entry {
  std::string timestamp;
  std::string agent_id;
  std::string method;
  std::string url;
  int status = 0;
  std::int64_t latency_ms = 0;
  std::string source;  // tunnel, direct, cache, blocked
};

// Build AgyRemote Connect-JSON RPC request (Connect-Protocol-Version: 1 + CSRF token).
[[nodiscard]] inline net::http_request build_agyremote_rpc(std::string_view server_base,
                                                           std::string_view service_method,
                                                           std::string_view csrf_token,
                                                           std::string_view json_body) {
  std::string base(server_base);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "POST";
  req.url = base + "/" + std::string(service_method);
  req.headers.push_back({"Content-Type", "application/json"});
  req.headers.push_back({"Connect-Protocol-Version", "1"});
  if (!csrf_token.empty())
    req.headers.push_back({"x-antigravity-csrf-token", std::string(csrf_token)});
  req.body = std::string(json_body);
  return req;
}

// Parse AgyRemote /api/egress/log JSON array for the live per-agent network audit pane.
[[nodiscard]] inline std::vector<egress_audit_entry> parse_egress_audit_log(
    std::string_view raw_json) {
  std::vector<egress_audit_entry> out;
  auto doc = json::parse(raw_json);
  if (!doc)
    return out;
  const json::array *arr = doc->as_array();
  if (!arr && doc->is_object()) {
    if (const json::value *entries = doc->find("entries"))
      arr = entries->as_array();
  }
  if (!arr)
    return out;
  for (const auto &item : *arr) {
    if (!item.is_object())
      continue;
    out.push_back({
        .timestamp = std::string(item.string_at("timestamp", "")),
        .agent_id = std::string(item.string_at("agent_id", item.string_at("agent", ""))),
        .method = std::string(item.string_at("method", "GET")),
        .url = std::string(item.string_at("url", "")),
        .status = static_cast<int>(item.int_at("status", 0)),
        .latency_ms = item.int_at("latency_ms", 0),
        .source = std::string(item.string_at("source", "direct")),
    });
  }
  return out;
}

// Build OpenAI-compatible HTTP request with Bearer token and optional tools schema.
[[nodiscard]] inline net::http_request build_openai_http(
    std::string_view base_url, std::string_view api_key, std::string_view model,
    std::span<const wire::chat_turn> turns, std::string_view reasoning_effort = {},
    std::span<const wire::tool_definition> tools = {}) {
  std::string base(base_url);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "POST";
  req.url = base + "/v1/chat/completions";
  req.headers.push_back({"Content-Type", "application/json"});
  if (!api_key.empty())
    req.headers.push_back({"Authorization", "Bearer " + std::string(api_key)});
  req.body = wire::encode_openai_chat_request(model, turns, true, reasoning_effort, tools);
  return req;
}

// Build Anthropic Messages HTTP request with x-api-key, anthropic-version, and optional tools.
[[nodiscard]] inline net::http_request build_anthropic_http(
    std::string_view base_url, std::string_view api_key, std::string_view model,
    std::string_view system_prompt, std::span<const wire::chat_turn> turns,
    std::int64_t max_tokens = 8192, std::int64_t thinking_budget = 0,
    std::span<const wire::tool_definition> tools = {}) {
  std::string base(base_url);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "POST";
  req.url = base + "/v1/messages";
  req.headers.push_back({"Content-Type", "application/json"});
  req.headers.push_back({"anthropic-version", "2023-06-01"});
  if (!api_key.empty())
    req.headers.push_back({"x-api-key", std::string(api_key)});
  req.body = wire::encode_anthropic_messages_request(model, system_prompt, turns, max_tokens,
                                                     thinking_budget, true, tools);
  return req;
}

// Build Google Gemini API SSE HTTP request (`:streamGenerateContent?alt=sse` + x-goog-api-key).
[[nodiscard]] inline net::http_request build_gemini_http(
    std::string_view base_url, std::string_view api_key, std::string_view model,
    std::string_view system_prompt, std::span<const wire::chat_turn> turns,
    std::span<const wire::tool_definition> tools = {}, std::int32_t thinking_budget = 0) {
  std::string base = (base_url.empty() || base_url == "default")
                         ? std::string("https://generativelanguage.googleapis.com")
                         : std::string(base_url);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  std::string_view m = model.empty() ? std::string_view("gemini-2.5-flash") : model;
  if (m.starts_with("models/"))
    m.remove_prefix(7);
  net::http_request req;
  req.method = "POST";
  req.url = base + "/v1beta/models/" + std::string(m) + ":streamGenerateContent?alt=sse";
  req.headers.push_back({"Content-Type", "application/json"});
  if (!api_key.empty())
    req.headers.push_back({"x-goog-api-key", std::string(api_key)});
  req.body = wire::encode_gemini_generate_request(system_prompt, turns, tools, thinking_budget);
  return req;
}

// Local LLM auto-discovery (OpenAI /v1/models and Ollama /api/tags).
[[nodiscard]] inline net::http_request build_openai_models_request(std::string_view base_url,
                                                                   std::string_view api_key = {}) {
  std::string base(base_url);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/v1/models";
  req.timeout_ms = 5'000;
  if (!api_key.empty())
    req.headers.push_back({"Authorization", "Bearer " + std::string(api_key)});
  return req;
}

[[nodiscard]] inline net::http_request build_ollama_tags_request(std::string_view base_url) {
  std::string base(base_url);
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  net::http_request req;
  req.method = "GET";
  req.url = base + "/api/tags";
  req.timeout_ms = 5'000;
  return req;
}

[[nodiscard]] inline std::vector<std::string> parse_discovered_models(std::string_view raw_json) {
  std::vector<std::string> out;
  auto doc = json::parse(raw_json);
  if (!doc || !doc->is_object())
    return out;
  if (const json::value *data = doc->find("data"); data && data->is_array()) {
    for (const auto &item : *data->as_array()) {
      const auto id = item.string_at("id", "");
      if (!id.empty())
        out.emplace_back(id);
    }
  }
  if (const json::value *models = doc->find("models"); models && models->is_array()) {
    for (const auto &item : *models->as_array()) {
      const auto name = item.string_at("name", item.string_at("model", ""));
      if (!name.empty())
        out.emplace_back(name);
    }
  }
  return out;
}

struct assembled_tool_call {
  std::string id;
  std::string name;
  std::string arguments_json;
};

// Incremental SSE stream accumulator merging raw SSE chunks into text, thinking, and tool calls.
class stream_accumulator {
 public:
  void feed_bytes(std::string_view chunk) {
    for (const auto &ev : sse_.feed(chunk)) {
      if (const auto delta = wire::parse_sse_data_line(ev.data)) {
        text_ += delta->text_delta;
        thinking_ += delta->thinking_delta;
        if (!delta->tool_call_id.empty() || !delta->tool_name.empty()) {
          if (tool_calls_.empty() ||
              (!delta->tool_call_id.empty() && tool_calls_.back().id != delta->tool_call_id)) {
            tool_calls_.push_back({delta->tool_call_id, delta->tool_name, {}});
          } else {
            if (tool_calls_.back().id.empty())
              tool_calls_.back().id = delta->tool_call_id;
            if (tool_calls_.back().name.empty())
              tool_calls_.back().name = delta->tool_name;
          }
        }
        if (!delta->tool_args_delta.empty()) {
          tool_args_ += delta->tool_args_delta;
          if (tool_calls_.empty())
            tool_calls_.push_back({"call_0", "", {}});
          tool_calls_.back().arguments_json += delta->tool_args_delta;
        }
        if (delta->done)
          finished_ = true;
        input_tokens_ = std::max(input_tokens_, delta->input_tokens);
        output_tokens_ = std::max(output_tokens_, delta->output_tokens);
        cached_tokens_ = std::max(cached_tokens_, delta->cached_tokens);
      }
    }
  }

  [[nodiscard]] const std::string &text() const noexcept { return text_; }
  [[nodiscard]] const std::string &thinking() const noexcept { return thinking_; }
  [[nodiscard]] const std::string &tool_args() const noexcept { return tool_args_; }
  [[nodiscard]] const std::vector<assembled_tool_call> &tool_calls() const noexcept {
    return tool_calls_;
  }
  [[nodiscard]] bool finished() const noexcept { return finished_; }
  [[nodiscard]] std::uint32_t input_tokens() const noexcept { return input_tokens_; }
  [[nodiscard]] std::uint32_t output_tokens() const noexcept { return output_tokens_; }
  [[nodiscard]] std::uint32_t cached_tokens() const noexcept { return cached_tokens_; }

 private:
  net::sse_parser sse_;
  std::string text_;
  std::string thinking_;
  std::string tool_args_;
  std::vector<assembled_tool_call> tool_calls_;
  bool finished_ = false;
  std::uint32_t input_tokens_ = 0;
  std::uint32_t output_tokens_ = 0;
  std::uint32_t cached_tokens_ = 0;
};

// Milestone 52: Cross-provider token & cost usage accounting ledger.
struct token_usage_ledger {
  std::uint64_t requests = 0;
  std::uint64_t input_tokens = 0;
  std::uint64_t output_tokens = 0;
  std::uint64_t cached_tokens = 0;
  double budget_cap_usd = 0.0;  // 0 = uncapped

  void set_budget_usd(double cap) noexcept { budget_cap_usd = cap > 0.0 ? cap : 0.0; }

  [[nodiscard]] bool budget_exceeded(std::string_view model_id) const noexcept {
    return budget_cap_usd > 0.0 && estimated_cost_usd(model_id) >= budget_cap_usd;
  }

  [[nodiscard]] std::string budget_status(std::string_view model_id) const {
    auto fmt_usd = [](double v) {
      const std::uint64_t micro = static_cast<std::uint64_t>(std::max(0.0, v) * 10000.0 + 0.5);
      std::string frac = std::to_string(micro % 10000u);
      while (frac.size() < 4u)
        frac.insert(frac.begin(), '0');
      return "$" + std::to_string(micro / 10000u) + "." + frac;
    };
    const double spent = estimated_cost_usd(model_id);
    if (budget_cap_usd <= 0.0)
      return "Budget [" + fmt_usd(spent) + " / uncapped]";
    return "Budget [" + fmt_usd(spent) + " / " + fmt_usd(budget_cap_usd) +
           (spent >= budget_cap_usd ? " | EXCEEDED]" : " | OK]");
  }

  void record(std::uint64_t in_tok, std::uint64_t out_tok, std::uint64_t cached_tok = 0) noexcept {
    ++requests;
    input_tokens += in_tok;
    output_tokens += out_tok;
    cached_tokens += std::min(cached_tok, in_tok);
  }

  void reset() noexcept {
    requests = 0;
    input_tokens = 0;
    output_tokens = 0;
    cached_tokens = 0;
  }

  [[nodiscard]] std::uint64_t total_tokens() const noexcept { return input_tokens + output_tokens; }

  [[nodiscard]] double estimated_cost_usd(std::string_view model_id) const noexcept {
    double in_per_m = 2.50;
    double out_per_m = 10.00;
    if (model_id.find("flash") != std::string_view::npos) {
      in_per_m = 0.30;
      out_per_m = 2.50;
    } else if (model_id.find("gemini") != std::string_view::npos) {
      in_per_m = 1.25;
      out_per_m = 10.00;
    } else if (model_id.find("deepseek") != std::string_view::npos) {
      in_per_m = 0.27;
      out_per_m = 1.10;
    } else if (model_id.find("opus") != std::string_view::npos) {
      in_per_m = 15.00;
      out_per_m = 75.00;
    } else if (model_id.find("sonnet") != std::string_view::npos) {
      in_per_m = 3.00;
      out_per_m = 15.00;
    } else if (model_id.find("haiku") != std::string_view::npos ||
               model_id.find("mini") != std::string_view::npos) {
      in_per_m = 0.80;
      out_per_m = 4.00;
    }
    const std::uint64_t uncached = input_tokens > cached_tokens ? (input_tokens - cached_tokens) : 0u;
    return (static_cast<double>(uncached) * in_per_m +
            static_cast<double>(cached_tokens) * (in_per_m * 0.25) +
            static_cast<double>(output_tokens) * out_per_m) /
           1'000'000.0;
  }

  [[nodiscard]] std::string summary(std::string_view model_id) const {
    const double cost = estimated_cost_usd(model_id);
    const std::uint64_t micro = static_cast<std::uint64_t>(cost * 10000.0 + 0.5);
    const std::uint64_t whole = micro / 10000u;
    const std::uint64_t frac = micro % 10000u;
    std::string frac_str = std::to_string(frac);
    while (frac_str.size() < 4u)
      frac_str.insert(frac_str.begin(), '0');
    return "Usage [model=" + std::string(model_id) + ", reqs=" + std::to_string(requests) +
           ", in=" + std::to_string(input_tokens) + ", out=" + std::to_string(output_tokens) +
           ", cached=" + std::to_string(cached_tokens) + ", est=$" + std::to_string(whole) + "." +
           frac_str + "]";
  }

  [[nodiscard]] std::string serialize_json() const {
    json::object o;
    o.insert_or_assign("requests", json::value(static_cast<std::int64_t>(requests)));
    o.insert_or_assign("input_tokens", json::value(static_cast<std::int64_t>(input_tokens)));
    o.insert_or_assign("output_tokens", json::value(static_cast<std::int64_t>(output_tokens)));
    o.insert_or_assign("cached_tokens", json::value(static_cast<std::int64_t>(cached_tokens)));
    o.insert_or_assign("budget_cap_usd", json::value(budget_cap_usd));
    return json::dump_canonical(json::value(std::move(o)));
  }

  bool restore_json(std::string_view raw) {
    auto doc = json::parse(raw);
    if (!doc || !doc->is_object())
      return false;
    requests = static_cast<std::uint64_t>(std::max<std::int64_t>(0, doc->int_at("requests", 0)));
    input_tokens =
        static_cast<std::uint64_t>(std::max<std::int64_t>(0, doc->int_at("input_tokens", 0)));
    output_tokens =
        static_cast<std::uint64_t>(std::max<std::int64_t>(0, doc->int_at("output_tokens", 0)));
    cached_tokens =
        static_cast<std::uint64_t>(std::max<std::int64_t>(0, doc->int_at("cached_tokens", 0)));
    if (const auto *b = doc->find("budget_cap_usd"); b && b->is_number())
      budget_cap_usd = std::max(0.0, b->as_double(0.0));
    return true;
  }
};

// Milestone 54: Named AI provider presets & ordered failover chain.
struct provider_preset {
  std::string name;
  std::string provider_kind;  // openai, anthropic, gemini, agyremote
  std::string base_url;
  std::string secret;
  std::string model_id;
};

class provider_preset_registry {
 public:
  void upsert(provider_preset p) {
    if (p.name.empty())
      return;
    const std::string key = p.name;
    presets_.insert_or_assign(key, std::move(p));
  }

  bool remove(std::string_view name) {
    const bool erased = presets_.erase(std::string(name)) > 0;
    if (active_name_ == name)
      active_name_.clear();
    std::erase_if(failover_chain_, [&](const std::string &s) { return s == name; });
    return erased;
  }

  [[nodiscard]] const provider_preset *find(std::string_view name) const noexcept {
    if (auto it = presets_.find(name); it != presets_.end())
      return &it->second;
    return nullptr;
  }

  bool set_active(std::string_view name) {
    if (!presets_.contains(name))
      return false;
    active_name_ = std::string(name);
    return true;
  }

  void set_failover_chain(std::vector<std::string> chain) {
    failover_chain_.clear();
    for (auto &n : chain) {
      if (presets_.contains(n) &&
          std::ranges::find(failover_chain_, n) == failover_chain_.end()) {
        failover_chain_.push_back(std::move(n));
      }
    }
  }

  [[nodiscard]] const std::map<std::string, provider_preset, std::less<>> &entries()
      const noexcept {
    return presets_;
  }
  [[nodiscard]] const std::vector<std::string> &failover_chain() const noexcept {
    return failover_chain_;
  }
  [[nodiscard]] const std::string &active_name() const noexcept { return active_name_; }
  [[nodiscard]] std::size_t size() const noexcept { return presets_.size(); }

  [[nodiscard]] std::string summary() const {
    if (presets_.empty())
      return "AI presets: 0 saved. Use /preset save <name> | /preset use <name> | /preset failover <p1> [p2...]";
    std::string out = "AI presets (" + std::to_string(presets_.size()) + "):";
    for (const auto &[k, p] : presets_) {
      out += " " + std::string(k == active_name_ ? "*" : "") + k + "[" + p.provider_kind + ":" +
             p.model_id + "]";
    }
    if (!failover_chain_.empty()) {
      out += " | failover=";
      for (std::size_t i = 0; i < failover_chain_.size(); ++i) {
        if (i > 0)
          out += "->";
        out += failover_chain_[i];
      }
    }
    return out;
  }

  [[nodiscard]] std::string serialize_json() const {
    json::object root;
    root.insert_or_assign("active", json::value(active_name_));
    json::array farr;
    for (const auto &f : failover_chain_)
      farr.emplace_back(f);
    root.insert_or_assign("failover", json::value(std::move(farr)));
    json::array parr;
    for (const auto &[_, p] : presets_) {
      json::object o;
      o.insert_or_assign("name", json::value(p.name));
      o.insert_or_assign("kind", json::value(p.provider_kind));
      o.insert_or_assign("base_url", json::value(p.base_url));
      o.insert_or_assign("secret", json::value(p.secret));
      o.insert_or_assign("model_id", json::value(p.model_id));
      parr.emplace_back(std::move(o));
    }
    root.insert_or_assign("presets", json::value(std::move(parr)));
    return json::dump_canonical(json::value(std::move(root)));
  }

  std::size_t restore_json(std::string_view raw) {
    auto doc = json::parse(raw);
    if (!doc || !doc->is_object())
      return 0;
    presets_.clear();
    failover_chain_.clear();
    active_name_.clear();
    std::size_t count = 0;
    if (const auto *parr = doc->find("presets"); parr && parr->is_array()) {
      for (const auto &v : *parr->as_array()) {
        if (!v.is_object())
          continue;
        provider_preset p;
        p.name = std::string(v.string_at("name", ""));
        p.provider_kind = std::string(v.string_at("kind", ""));
        p.base_url = std::string(v.string_at("base_url", ""));
        p.secret = std::string(v.string_at("secret", ""));
        p.model_id = std::string(v.string_at("model_id", ""));
        if (!p.name.empty() && !p.provider_kind.empty()) {
          upsert(std::move(p));
          ++count;
        }
      }
    }
    const auto act = doc->string_at("active", "");
    if (!act.empty() && presets_.contains(act))
      active_name_ = std::string(act);
    if (const auto *farr = doc->find("failover"); farr && farr->is_array()) {
      std::vector<std::string> chain;
      for (const auto &v : *farr->as_array())
        if (v.is_string() && !v.as_string().empty())
          chain.emplace_back(v.as_string());
      set_failover_chain(std::move(chain));
    }
    return count;
  }

 private:
  std::map<std::string, provider_preset, std::less<>> presets_;
  std::vector<std::string> failover_chain_;
  std::string active_name_;
};

// ---------------------------------------------------------------------------
// Milestone 58: Reusable Agent Prompt Templates with {{input}} Substitution
// ---------------------------------------------------------------------------

struct prompt_template {
  std::string name;
  std::string body;
};

class prompt_template_registry {
 public:
  void upsert(std::string name, std::string body) {
    if (name.empty() || body.empty())
      return;
    templates_.insert_or_assign(name, prompt_template{name, std::move(body)});
  }

  bool remove(std::string_view name) {
    return templates_.erase(std::string(name)) > 0;
  }

  [[nodiscard]] const prompt_template *find(std::string_view name) const noexcept {
    if (auto it = templates_.find(name); it != templates_.end())
      return &it->second;
    return nullptr;
  }

  [[nodiscard]] std::optional<std::string> render(std::string_view name,
                                                  std::string_view input = {}) const {
    const auto *tpl = find(name);
    if (!tpl)
      return std::nullopt;
    static constexpr std::string_view kPlaceholder = "{{input}}";
    std::string out;
    out.reserve(tpl->body.size() + input.size() + 8);
    std::size_t pos = 0;
    bool replaced = false;
    while (pos < tpl->body.size()) {
      const std::size_t hit = tpl->body.find(kPlaceholder, pos);
      if (hit == std::string::npos) {
        out.append(tpl->body, pos, std::string::npos);
        break;
      }
      out.append(tpl->body, pos, hit - pos);
      out.append(input);
      pos = hit + kPlaceholder.size();
      replaced = true;
    }
    if (!replaced && !input.empty()) {
      out += "\n";
      out.append(input);
    }
    return out;
  }

  [[nodiscard]] const std::map<std::string, prompt_template, std::less<>> &entries()
      const noexcept {
    return templates_;
  }
  [[nodiscard]] std::size_t size() const noexcept { return templates_.size(); }

  [[nodiscard]] std::string summary() const {
    if (templates_.empty()) {
      return "Prompt templates: 0 saved. Use /template save <name> <body...> | "
             "/template run <name> [input...] | /template delete <name>";
    }
    std::string out = "Prompt templates (" + std::to_string(templates_.size()) + "):";
    for (const auto &[k, t] : templates_) {
      std::string preview = t.body.size() > 36u ? (t.body.substr(0, 33u) + "...") : t.body;
      out += " " + k + "=\"" + preview + "\"";
    }
    return out;
  }

  [[nodiscard]] std::string serialize_json() const {
    json::object root;
    json::array arr;
    for (const auto &[_, t] : templates_) {
      json::object o;
      o.insert_or_assign("name", json::value(t.name));
      o.insert_or_assign("body", json::value(t.body));
      arr.emplace_back(std::move(o));
    }
    root.insert_or_assign("count", json::value(static_cast<std::int64_t>(templates_.size())));
    root.insert_or_assign("templates", json::value(std::move(arr)));
    return json::dump_canonical(json::value(std::move(root)));
  }

  std::size_t restore_json(std::string_view raw) {
    auto doc = json::parse(raw);
    if (!doc || !doc->is_object())
      return 0;
    templates_.clear();
    std::size_t count = 0;
    if (const auto *arr = doc->find("templates"); arr && arr->is_array()) {
      for (const auto &v : *arr->as_array()) {
        if (!v.is_object())
          continue;
        std::string name(v.string_at("name", ""));
        std::string body(v.string_at("body", ""));
        if (!name.empty() && !body.empty()) {
          upsert(std::move(name), std::move(body));
          ++count;
        }
      }
    }
    return count;
  }

 private:
  std::map<std::string, prompt_template, std::less<>> templates_;
};

// ---------------------------------------------------------------------------
// Milestone 62: Reusable Multi-Step Agent & Slash Command Workflows (/workflow)
// ---------------------------------------------------------------------------

struct workflow_macro {
  std::string name;
  std::vector<std::string> steps;
};

class workflow_registry {
 public:
  void upsert(std::string name, std::vector<std::string> steps) {
    if (name.empty() || steps.empty())
      return;
    workflows_.insert_or_assign(name, workflow_macro{name, std::move(steps)});
  }

  bool remove(std::string_view name) {
    return workflows_.erase(std::string(name)) > 0;
  }

  [[nodiscard]] const workflow_macro *find(std::string_view name) const noexcept {
    if (auto it = workflows_.find(name); it != workflows_.end())
      return &it->second;
    return nullptr;
  }

  [[nodiscard]] const std::map<std::string, workflow_macro, std::less<>> &entries() const noexcept {
    return workflows_;
  }
  [[nodiscard]] std::size_t size() const noexcept { return workflows_.size(); }

  [[nodiscard]] std::string summary() const {
    if (workflows_.empty()) {
      return "Workflows: 0 saved. Use /workflow save <name> <step1> ;; <step2> | "
             "/workflow run <name> | /workflow delete <name>";
    }
    std::string out = "Workflows (" + std::to_string(workflows_.size()) + "):";
    for (const auto &[k, w] : workflows_)
      out += " " + k + "(" + std::to_string(w.steps.size()) + " step(s))";
    return out;
  }

  [[nodiscard]] std::string serialize_json() const {
    json::object root;
    json::array arr;
    for (const auto &[_, w] : workflows_) {
      json::object o;
      o.insert_or_assign("name", json::value(w.name));
      json::array sarr;
      for (const auto &st : w.steps)
        sarr.emplace_back(st);
      o.insert_or_assign("steps", json::value(std::move(sarr)));
      arr.emplace_back(std::move(o));
    }
    root.insert_or_assign("count", json::value(static_cast<std::int64_t>(workflows_.size())));
    root.insert_or_assign("workflows", json::value(std::move(arr)));
    return json::dump_canonical(json::value(std::move(root)));
  }

  std::size_t restore_json(std::string_view raw) {
    auto doc = json::parse(raw);
    if (!doc || !doc->is_object())
      return 0;
    workflows_.clear();
    std::size_t count = 0;
    if (const auto *arr = doc->find("workflows"); arr && arr->is_array()) {
      for (const auto &v : *arr->as_array()) {
        if (!v.is_object())
          continue;
        std::string name(v.string_at("name", ""));
        std::vector<std::string> steps;
        if (const auto *sarr = v.find("steps"); sarr && sarr->is_array()) {
          for (const auto &sv : *sarr->as_array())
            if (sv.is_string() && !sv.as_string().empty())
              steps.emplace_back(sv.as_string());
        }
        if (!name.empty() && !steps.empty()) {
          upsert(std::move(name), std::move(steps));
          ++count;
        }
      }
    }
    return count;
  }

 private:
  std::map<std::string, workflow_macro, std::less<>> workflows_;
};

}  // namespace pchat::agent::client
