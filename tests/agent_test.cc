// SPDX-License-Identifier: AGPL-3.0-only
// Unit tests for Layer 3 unified agentic harness and LLM/AgyRemote/MCP wire codecs.
module;
#include "tests.h"

export module pchat.test.agent;

import std;
import pchat.core.json;
import pchat.agent.harness;
import pchat.agent.wire;

int main() {
  using namespace pchat::agent;

  // Permission engine + prompt-injection boundary for multi-user human rooms
  agent_session_config cfg;
  cfg.approvals = approval_policy::full_auto_sandboxed;
  tool_request room_shell{.call_id = "1",
                          .tool_name = "bash",
                          .arguments_json = "{}",
                          .risk = tool_risk::shell_exec,
                          .originates_from_human_room = true};
  PCHAT_EXPECT(evaluate_permission(cfg, room_shell) ==
               permission_verdict::require_user_confirmation);

  cfg.approvals = approval_policy::read_only_plan;
  tool_request write_req{.call_id = "2",
                         .tool_name = "edit_file",
                         .arguments_json = "{}",
                         .risk = tool_risk::workspace_write,
                         .originates_from_human_room = false};
  PCHAT_EXPECT(evaluate_permission(cfg, write_req) == permission_verdict::deny);

  // Context meter compaction & budget cap
  cfg.meter.used_tokens = 170'000;
  cfg.meter.max_tokens = 200'000;
  cfg.meter.budget_cap_usd = 5.0;
  cfg.meter.estimated_cost_usd = 5.1;
  PCHAT_EXPECT(cfg.meter.should_suggest_compaction());
  PCHAT_EXPECT(cfg.meter.budget_exceeded());
  PCHAT_EXPECT(evaluate_permission(cfg, {.risk = tool_risk::read_only}) ==
               permission_verdict::deny);

  // OpenCode doom-loop guard
  doom_loop_guard guard;
  PCHAT_EXPECT(!guard.record_and_check_loop("read_file", "{\"path\":\"a.cc\"}"));
  PCHAT_EXPECT(!guard.record_and_check_loop("read_file", "{\"path\":\"a.cc\"}"));
  PCHAT_EXPECT(guard.record_and_check_loop("read_file", "{\"path\":\"a.cc\"}"));

  // Anthropic + OpenAI + AgyRemote + MCP wire codecs & SSE parsing
  const std::array<wire::chat_turn, 1> turns = {{{"user", "Ping"}}};
  const std::string anth = wire::encode_anthropic_messages_request(
      "claude-sonnet-4-5", "Be concise.", turns, 4096, 1024, true);
  PCHAT_EXPECT(anth.find("ephemeral") != std::string::npos);
  PCHAT_EXPECT(anth.find("budget_tokens") != std::string::npos);

  const auto delta_anth = wire::parse_sse_data_line(
      R"(data: {"type":"content_block_delta","delta":{"type":"thinking_delta","text":"","thinking":"Step 1"}})");
  PCHAT_EXPECT(delta_anth.has_value() && delta_anth->thinking_delta == "Step 1");

  const auto delta_oai = wire::parse_sse_data_line(
      R"(data: {"choices":[{"delta":{"content":"Hello"},"finish_reason":null}]})");
  PCHAT_EXPECT(delta_oai.has_value() && delta_oai->text_delta == "Hello");
  PCHAT_EXPECT(wire::parse_sse_data_line("data: [DONE]")->done);

  const std::string agy = wire::encode_agyremote_spawn_agent("Researcher", "Audit MSCs", "pro");
  PCHAT_EXPECT(agy.find("Researcher") != std::string::npos);

  const std::string mcp = wire::encode_mcp_tool_call(7, "search_docs", {});
  PCHAT_EXPECT(mcp.find("\"jsonrpc\":\"2.0\"") != std::string::npos);

  return pchat::test::finish("pchat-agent-test");
}
