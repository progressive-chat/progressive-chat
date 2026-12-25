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
  std::string tool_call_id;
  std::string tool_name;
};

struct tool_definition {
  std::string name;
  std::string description;
  std::string parameters_schema_json;
};

// Built-in JSON schemas advertised to OpenAI/Anthropic models for sandboxed tool calling.
[[nodiscard]] inline std::vector<tool_definition> default_sandbox_tool_definitions() {
  return {
      {"list_dir", "List files in a workspace-relative directory.",
       R"({"type":"object","properties":{"path":{"type":"string"}},"required":["path"]})"},
      {"read_file", "Read lines from a workspace-relative file.",
       R"({"type":"object","properties":{"path":{"type":"string"},"start_line":{"type":"integer"},"max_lines":{"type":"integer"}},"required":["path"]})"},
      {"search_files", "Search text across files inside the workspace sandbox.",
       R"({"type":"object","properties":{"query":{"type":"string"},"path":{"type":"string"}},"required":["query"]})"},
      {"write_file", "Create or overwrite a workspace-relative file and emit a unified diff.",
       R"({"type":"object","properties":{"path":{"type":"string"},"content":{"type":"string"},"create_dirs":{"type":"boolean"}},"required":["path","content"]})"},
      {"edit_file", "Atomically replace target text inside a workspace file and emit a unified diff.",
       R"({"type":"object","properties":{"path":{"type":"string"},"old_text":{"type":"string"},"new_text":{"type":"string"},"replace_all":{"type":"boolean"}},"required":["path","old_text","new_text"]})"},
      {"apply_patch", "Replace an exact substring in a workspace file and emit a unified diff.",
       R"({"type":"object","properties":{"path":{"type":"string"},"target":{"type":"string"},"replacement":{"type":"string"}},"required":["path","target","replacement"]})"},
      {"git_status", "Inspect git branch and working tree status inside the workspace sandbox.",
       R"({"type":"object","properties":{"path":{"type":"string"}}})"},
      {"git_diff", "Inspect git diff (working tree or staged) inside the workspace sandbox.",
       R"({"type":"object","properties":{"path":{"type":"string"},"staged":{"type":"boolean"}}})"},
      {"git_log", "Inspect recent git commit history inside the workspace sandbox.",
       R"({"type":"object","properties":{"limit":{"type":"integer"},"path":{"type":"string"}}})"},
      {"git_branch", "List local and remote git branches inside the workspace sandbox.",
       R"({"type":"object","properties":{}})"},
      {"run_command", "Execute a sandboxed shell command and capture VT100 terminal output.",
       R"({"type":"object","properties":{"command":{"type":"string"}},"required":["command"]})"},
  };
}

// Merge and deduplicate an MCP server tool schema into an OpenAI/Anthropic tool schema list.
inline bool append_mcp_tool_definition(std::vector<tool_definition> &tools,
                                       std::string_view server_name, std::string_view tool_name,
                                       std::string_view description,
                                       std::string_view input_schema_json) {
  if (server_name.empty() || tool_name.empty())
    return false;
  const std::string full_name =
      "mcp__" + std::string(server_name) + "__" + std::string(tool_name);
  for (const auto &existing : tools) {
    if (existing.name == full_name)
      return false;
  }
  std::string schema = R"({"type":"object"})";
  if (!input_schema_json.empty()) {
    if (auto parsed = json::parse(input_schema_json); parsed && parsed->is_object())
      schema = json::dump_canonical(*parsed);
  }
  tools.push_back({full_name,
                   description.empty() ? ("MCP tool " + std::string(tool_name))
                                       : std::string(description),
                   std::move(schema)});
  return true;
}

struct stream_delta {
  std::string text_delta;
  std::string thinking_delta;
  std::string tool_call_id;
  std::string tool_name;
  std::string tool_args_delta;
  bool done = false;
  std::uint32_t input_tokens = 0;
  std::uint32_t output_tokens = 0;
  std::uint32_t cached_tokens = 0;
};

// Build OpenAI Chat Completions JSON request (with optional function tools).
[[nodiscard]] inline std::string encode_openai_chat_request(
    std::string_view model, std::span<const chat_turn> turns, bool stream = true,
    std::string_view reasoning_effort = {},
    std::span<const tool_definition> tools = {}) {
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
    if (!t.tool_call_id.empty())
      m.insert_or_assign("tool_call_id", json::value(t.tool_call_id));
    if (!t.tool_name.empty())
      m.insert_or_assign("name", json::value(t.tool_name));
    msgs.emplace_back(std::move(m));
  }
  body.insert_or_assign("messages", json::value(std::move(msgs)));
  if (!tools.empty()) {
    json::array tarr;
    for (const auto &td : tools) {
      json::object fn;
      fn.insert_or_assign("name", json::value(td.name));
      fn.insert_or_assign("description", json::value(td.description));
      if (auto sc = json::parse(td.parameters_schema_json))
        fn.insert_or_assign("parameters", std::move(*sc));
      json::object wrap;
      wrap.insert_or_assign("type", json::value("function"));
      wrap.insert_or_assign("function", json::value(std::move(fn)));
      tarr.emplace_back(std::move(wrap));
    }
    body.insert_or_assign("tools", json::value(std::move(tarr)));
  }
  return json::dump_canonical(json::value(std::move(body)));
}

// Build Anthropic Messages API JSON request with optional adaptive thinking, prompt cache, and tools.
[[nodiscard]] inline std::string encode_anthropic_messages_request(
    std::string_view model, std::string_view system_prompt, std::span<const chat_turn> turns,
    std::int64_t max_tokens = 8192, std::int64_t thinking_budget = 0,
    bool cache_system = true, std::span<const tool_definition> tools = {}) {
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
  if (!tools.empty()) {
    json::array tarr;
    for (const auto &td : tools) {
      json::object item;
      item.insert_or_assign("name", json::value(td.name));
      item.insert_or_assign("description", json::value(td.description));
      if (auto sc = json::parse(td.parameters_schema_json))
        item.insert_or_assign("input_schema", std::move(*sc));
      tarr.emplace_back(std::move(item));
    }
    body.insert_or_assign("tools", json::value(std::move(tarr)));
  }
  json::array msgs;
  for (const auto &t : turns) {
    if (t.role == "system")
      continue;
    json::object m;
    m.insert_or_assign("role", json::value(t.role == "tool" ? std::string("user") : t.role));
    m.insert_or_assign("content", json::value(t.text));
    msgs.emplace_back(std::move(m));
  }
  body.insert_or_assign("messages", json::value(std::move(msgs)));
  return json::dump_canonical(json::value(std::move(body)));
}

// Build Google Gemini API generateContent / streamGenerateContent JSON request
// with systemInstruction, functionDeclarations, functionResponse turns, and thinkingConfig.
[[nodiscard]] inline std::string encode_gemini_generate_request(
    std::string_view system_prompt, std::span<const chat_turn> turns,
    std::span<const tool_definition> tools = {}, std::int32_t thinking_budget = 0) {
  json::object body;
  if (!system_prompt.empty()) {
    json::object sp;
    sp.insert_or_assign("text", json::value(std::string(system_prompt)));
    json::array sparts;
    sparts.emplace_back(std::move(sp));
    json::object si;
    si.insert_or_assign("parts", json::value(std::move(sparts)));
    body.insert_or_assign("systemInstruction", json::value(std::move(si)));
  }

  json::array contents;
  for (const auto &t : turns) {
    if (t.role == "system")
      continue;
    json::object msg;
    json::array parts;
    if (t.role == "tool") {
      msg.insert_or_assign("role", json::value("user"));
      json::object resp_obj;
      resp_obj.insert_or_assign("output", json::value(t.text));
      json::object fr;
      fr.insert_or_assign("name",
                          json::value(t.tool_name.empty() ? std::string("tool") : t.tool_name));
      fr.insert_or_assign("response", json::value(std::move(resp_obj)));
      json::object part;
      part.insert_or_assign("functionResponse", json::value(std::move(fr)));
      parts.emplace_back(std::move(part));
    } else {
      msg.insert_or_assign(
          "role", json::value(t.role == "assistant" ? std::string("model") : std::string("user")));
      json::object part;
      part.insert_or_assign("text", json::value(t.text));
      parts.emplace_back(std::move(part));
    }
    msg.insert_or_assign("parts", json::value(std::move(parts)));
    contents.emplace_back(std::move(msg));
  }
  body.insert_or_assign("contents", json::value(std::move(contents)));

  if (!tools.empty()) {
    json::array decls;
    for (const auto &td : tools) {
      json::object fn;
      fn.insert_or_assign("name", json::value(td.name));
      fn.insert_or_assign("description", json::value(td.description));
      if (auto sc = json::parse(td.parameters_schema_json))
        fn.insert_or_assign("parameters", std::move(*sc));
      decls.emplace_back(std::move(fn));
    }
    json::object tgroup;
    tgroup.insert_or_assign("functionDeclarations", json::value(std::move(decls)));
    json::array tarr;
    tarr.emplace_back(std::move(tgroup));
    body.insert_or_assign("tools", json::value(std::move(tarr)));
  }

  if (thinking_budget > 0) {
    json::object tc;
    tc.insert_or_assign("thinkingBudget", json::value(static_cast<std::int64_t>(thinking_budget)));
    tc.insert_or_assign("includeThoughts", json::value(true));
    json::object gc;
    gc.insert_or_assign("thinkingConfig", json::value(std::move(tc)));
    body.insert_or_assign("generationConfig", json::value(std::move(gc)));
  }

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

// Parse one SSE `data: ...` payload line from OpenAI, Anthropic, or Google Gemini streams.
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
  // Anthropic SSE shape: message_start, content_block_start/delta, message_delta, message_stop.
  const std::string_view etype = parsed->string_at("type", "");
  if (etype == "message_stop") {
    out.done = true;
    return out;
  }
  if (etype == "message_start") {
    if (const auto *msg = parsed->find("message"); msg && msg->is_object()) {
      if (const auto *u = msg->find("usage"); u && u->is_object()) {
        out.input_tokens =
            static_cast<std::uint32_t>(std::max<std::int64_t>(0, u->int_at("input_tokens", 0)));
        out.cached_tokens = static_cast<std::uint32_t>(
            std::max<std::int64_t>(0, u->int_at("cache_read_input_tokens", 0)));
        return out;
      }
    }
  }
  if (etype == "message_delta") {
    if (const auto *u = parsed->find("usage"); u && u->is_object()) {
      out.output_tokens =
          static_cast<std::uint32_t>(std::max<std::int64_t>(0, u->int_at("output_tokens", 0)));
      return out;
    }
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

  // Google Gemini SSE shape: candidates[0].content.parts[] (text / thought / functionCall) + usageMetadata.
  const auto *candidates = parsed->find("candidates");
  const auto *usage_meta = parsed->find("usageMetadata");
  if ((candidates && candidates->is_array()) || (usage_meta && usage_meta->is_object())) {
    if (usage_meta && usage_meta->is_object()) {
      out.input_tokens = static_cast<std::uint32_t>(
          std::max<std::int64_t>(0, usage_meta->int_at("promptTokenCount", 0)));
      out.output_tokens = static_cast<std::uint32_t>(
          std::max<std::int64_t>(0, usage_meta->int_at("candidatesTokenCount", 0)));
      out.cached_tokens = static_cast<std::uint32_t>(
          std::max<std::int64_t>(0, usage_meta->int_at("cachedContentTokenCount", 0)));
    }
    if (candidates && candidates->is_array() && !candidates->as_array()->empty()) {
      const auto &first = (*candidates->as_array())[0];
      if (const auto *content = first.find("content"); content && content->is_object()) {
        if (const auto *parts = content->find("parts"); parts && parts->is_array()) {
          for (const auto &part : *parts->as_array()) {
            if (!part.is_object())
              continue;
            if (const auto *txt = part.find("text"); txt && txt->is_string()) {
              if (part.bool_at("thought", false))
                out.thinking_delta += std::string(txt->as_string());
              else
                out.text_delta += std::string(txt->as_string());
            }
            if (const auto *fc = part.find("functionCall"); fc && fc->is_object()) {
              out.tool_name = std::string(fc->string_at("name", ""));
              out.tool_call_id = std::string(fc->string_at(
                  "id", out.tool_name.empty() ? "gemini_fc" : ("gemini_" + out.tool_name)));
              if (const auto *args = fc->find("args"); args && args->is_object())
                out.tool_args_delta = json::dump_canonical(*args);
              else
                out.tool_args_delta = "{}";
            }
          }
        }
      }
      if (!first.string_at("finishReason", "").empty())
        out.done = true;
    }
    return out;
  }

  // OpenAI & DeepSeek V4/R1 SSE shape (strictly separates reasoning_content, content, tool_calls, usage).
  if (const auto *u = parsed->find("usage"); u && u->is_object()) {
    out.input_tokens =
        static_cast<std::uint32_t>(std::max<std::int64_t>(0, u->int_at("prompt_tokens", 0)));
    out.output_tokens =
        static_cast<std::uint32_t>(std::max<std::int64_t>(0, u->int_at("completion_tokens", 0)));
    if (const auto *ptd = u->find("prompt_tokens_details"); ptd && ptd->is_object()) {
      out.cached_tokens = static_cast<std::uint32_t>(
          std::max<std::int64_t>(0, ptd->int_at("cached_tokens", 0)));
    }
  }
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
  if (out.input_tokens > 0 || out.output_tokens > 0 || out.cached_tokens > 0)
    return out;
  return std::nullopt;
}

// ---------------------------------------------------------------------------
// Milestone 35: Agent Session Context Compaction
// ---------------------------------------------------------------------------

struct compaction_result {
  std::vector<chat_turn> turns;
  std::size_t compacted_turns = 0;
  std::size_t chars_before = 0;
  std::size_t chars_after = 0;
  bool did_compact = false;
};

// Compact long agent histories once they exceed max_chars_budget while preserving
// system prompts and the latest keep_recent turns verbatim.
[[nodiscard]] inline compaction_result compact_conversation_turns(
    std::span<const chat_turn> input, std::size_t max_chars_budget,
    std::size_t keep_recent = 4) {
  compaction_result res;
  for (const auto &t : input)
    res.chars_before += t.role.size() + t.text.size();

  std::vector<chat_turn> system_turns;
  std::vector<chat_turn> dialog_turns;
  for (const auto &t : input) {
    if (t.role == "system")
      system_turns.push_back(t);
    else
      dialog_turns.push_back(t);
  }

  if (res.chars_before <= max_chars_budget || dialog_turns.size() <= keep_recent) {
    res.turns.assign(input.begin(), input.end());
    res.chars_after = res.chars_before;
    return res;
  }

  const std::size_t split_at = dialog_turns.size() - keep_recent;
  const std::size_t summary_cap = std::max<std::size_t>(256u, max_chars_budget / 2u);
  std::string summary =
      "[Compacted context summary of " + std::to_string(split_at) + " earlier turn(s)]\n";
  for (std::size_t i = 0; i < split_at; ++i) {
    const auto &t = dialog_turns[i];
    std::string gist = t.text;
    for (char &ch : gist) {
      if (ch == '\r' || ch == '\n')
        ch = ' ';
    }
    if (gist.size() > 140u)
      gist = gist.substr(0, 137u) + "...";
    std::string line = "- " + t.role;
    if (!t.tool_name.empty())
      line += "(" + t.tool_name + ")";
    line += ": " + gist + "\n";
    if (summary.size() + line.size() > summary_cap) {
      summary += "... (" + std::to_string(split_at - i) + " more turn(s) elided)\n";
      break;
    }
    summary += line;
  }

  for (auto &st : system_turns)
    res.turns.push_back(std::move(st));
  res.turns.push_back({"user", std::move(summary), {}, {}});
  for (std::size_t i = split_at; i < dialog_turns.size(); ++i)
    res.turns.push_back(std::move(dialog_turns[i]));

  res.compacted_turns = split_at;
  res.did_compact = true;
  for (const auto &t : res.turns)
    res.chars_after += t.role.size() + t.text.size();
  return res;
}

}  // namespace pchat::agent::wire
