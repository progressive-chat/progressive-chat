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

 private:
  net::sse_parser sse_;
  std::string text_;
  std::string thinking_;
  std::string tool_args_;
  std::vector<assembled_tool_call> tool_calls_;
  bool finished_ = false;
};

}  // namespace pchat::agent::client
