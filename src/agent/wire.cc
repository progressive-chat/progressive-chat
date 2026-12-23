// SPDX-License-Identifier: AGPL-3.0-only
// pchat.agent.wire -- Pure C++26 wire encoders & stream decoders for OpenAI
// Chat/Responses, Anthropic Messages (with ephemeral cache + adaptive thinking),
// AgyRemote Connect-JSON RPCs, and MCP JSON-RPC 2.0.
export module pchat.agent.wire;

import std;
import pchat.core.json;

export namespace pchat::agent::wire {

namespace json = pchat::core::json;

struct chat_turn {
  std::string role;  // system, user, assistant, tool
  std::string text;
};

struct stream_delta {
  std::string text_delta;
  std::string thinking_delta;
  std::string tool_call_id;
  std::string tool_name;
  std::string tool_args_delta;
  bool done = false;
};

// Build OpenAI Chat Completions JSON request.
[[nodiscard]] inline std::string encode_openai_chat_request(
    std::string_view model, std::span<const chat_turn> turns, bool stream = true,
    std::string_view reasoning_effort = {}) {
  json::object body;
  body.insert_or_assign("model", json::value(std::string(model)));
  body.insert_or_assign("stream", json::value(stream));
  if (!reasoning_effort.empty())
    body.insert_or_assign("reasoning_effort", json::value(std::string(reasoning_effort)));
  json::array msgs;
  for (const auto &t : turns) {
    json::object m;
    m.insert_or_assign("role", json::value(t.role));
    m.insert_or_assign("content", json::value(t.text));
    msgs.emplace_back(std::move(m));
  }
  body.insert_or_assign("messages", json::value(std::move(msgs)));
  return json::dump_canonical(json::value(std::move(body)));
}

// Build Anthropic Messages API JSON request with optional adaptive thinking and prompt cache.
[[nodiscard]] inline std::string encode_anthropic_messages_request(
    std::string_view model, std::string_view system_prompt, std::span<const chat_turn> turns,
    std::int64_t max_tokens = 8192, std::int64_t thinking_budget = 0,
    bool cache_system = true) {
  json::object body;
  body.insert_or_assign("model", json::value(std::string(model)));
  body.insert_or_assign("max_tokens", json::value(max_tokens));
  body.insert_or_assign("stream", json::value(true));
  if (!system_prompt.empty()) {
    json::array sys;
    json::object block;
    block.insert_or_assign("type", json::value("text"));
    block.insert_or_assign("text", json::value(std::string(system_prompt)));
    if (cache_system) {
      json::object cc;
      cc.insert_or_assign("type", json::value("ephemeral"));
      block.insert_or_assign("cache_control", json::value(std::move(cc)));
    }
    sys.emplace_back(std::move(block));
    body.insert_or_assign("system", json::value(std::move(sys)));
  }
  if (thinking_budget > 0) {
    json::object th;
    th.insert_or_assign("type", json::value("enabled"));
    th.insert_or_assign("budget_tokens", json::value(thinking_budget));
    body.insert_or_assign("thinking", json::value(std::move(th)));
  }
  json::array msgs;
  for (const auto &t : turns) {
    if (t.role == "system")
      continue;
    json::object m;
    m.insert_or_assign("role", json::value(t.role));
    m.insert_or_assign("content", json::value(t.text));
    msgs.emplace_back(std::move(m));
  }
  body.insert_or_assign("messages", json::value(std::move(msgs)));
  return json::dump_canonical(json::value(std::move(body)));
}

// Build AgyRemote Connect-JSON RPC request for product.v1.AgentService/SpawnAgent.
[[nodiscard]] inline std::string encode_agyremote_spawn_agent(
    std::string_view role, std::string_view prompt, std::string_view model = {}) {
  json::object req;
  req.insert_or_assign("role", json::value(std::string(role)));
  req.insert_or_assign("prompt", json::value(std::string(prompt)));
  if (!model.empty())
    req.insert_or_assign("model", json::value(std::string(model)));
  return json::dump_canonical(json::value(std::move(req)));
}

// Build MCP JSON-RPC 2.0 tools/call envelope.
[[nodiscard]] inline std::string encode_mcp_tool_call(
    std::int64_t request_id, std::string_view tool_name, json::object arguments) {
  json::object params;
  params.insert_or_assign("name", json::value(std::string(tool_name)));
  params.insert_or_assign("arguments", json::value(std::move(arguments)));
  json::object rpc;
  rpc.insert_or_assign("jsonrpc", json::value("2.0"));
  rpc.insert_or_assign("id", json::value(request_id));
  rpc.insert_or_assign("method", json::value("tools/call"));
  rpc.insert_or_assign("params", json::value(std::move(params)));
  return json::dump_canonical(json::value(std::move(rpc)));
}

// Parse one SSE `data: ...` payload line from OpenAI or Anthropic streams.
[[nodiscard]] inline std::optional<stream_delta> parse_sse_data_line(std::string_view line) {
  if (line.starts_with("data:"))
    line.remove_prefix(5);
  while (!line.empty() && line.front() == ' ')
    line.remove_prefix(1);
  if (line.empty())
    return std::nullopt;
  if (line == "[DONE]")
    return stream_delta{.done = true};

  auto parsed = json::parse(line);
  if (!parsed || !parsed->is_object())
    return std::nullopt;

  stream_delta out;
  // Anthropic SSE shape: {"type":"content_block_delta","delta":{"type":"text_delta","text":"..."}}
  const std::string_view etype = parsed->string_at("type", "");
  if (etype == "message_stop") {
    out.done = true;
    return out;
  }
  if (etype == "content_block_start") {
    if (const auto *cb = parsed->find("content_block");
        cb && cb->string_at("type", "") == "tool_use") {
      out.tool_call_id = std::string(cb->string_at("id", ""));
      out.tool_name = std::string(cb->string_at("name", ""));
      return out;
    }
  }
  if (etype == "content_block_delta") {
    if (const auto *delta = parsed->find("delta")) {
      const std::string_view dtype = delta->string_at("type", "");
      if (dtype == "text_delta")
        out.text_delta = std::string(delta->string_at("text", ""));
      else if (dtype == "thinking_delta")
        out.thinking_delta = std::string(delta->string_at("thinking", ""));
      else if (dtype == "input_json_delta")
        out.tool_args_delta = std::string(delta->string_at("partial_json", ""));
    }
    return out;
  }

  // OpenAI & DeepSeek V4/R1 SSE shape (strictly separates reasoning_content, content, and tool_calls).
  if (const auto *choices = parsed->find("choices");
      choices && choices->is_array() && !choices->as_array()->empty()) {
    const auto &first = (*choices->as_array())[0];
    if (const auto *delta = first.find("delta")) {
      out.text_delta = std::string(delta->string_at("content", ""));
      out.thinking_delta = std::string(delta->string_at("reasoning_content", ""));
      if (const auto *tcs = delta->find("tool_calls");
          tcs && tcs->is_array() && !tcs->as_array()->empty()) {
        const auto &tc0 = (*tcs->as_array())[0];
        out.tool_call_id = std::string(tc0.string_at("id", ""));
        if (const auto *fn = tc0.find("function"); fn && fn->is_object()) {
          out.tool_name = std::string(fn->string_at("name", ""));
          out.tool_args_delta = std::string(fn->string_at("arguments", ""));
        }
      }
    }
    if (!first.string_at("finish_reason", "").empty())
      out.done = true;
    return out;
  }
  return std::nullopt;
}

}  // namespace pchat::agent::wire
