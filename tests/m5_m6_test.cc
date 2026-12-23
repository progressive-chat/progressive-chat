// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 5 + Milestone 6/7 + DeepSeek-Hardened Harness test suite:
//   * Voyage rich text (tables, greentext, spoilers, Misskey colors, 18 syntax palettes)
//   * Blurhash RGBA8888 decoding + Lossless JPEG/PNG EXIF/GPS metadata stripping
//   * Matrix MSC3381 Polls, MSC3488 geo URIs, Draupnir policy globs
//   * DeepSeek-Hardened Cordis scoped plugins (zero-leak disposal)
//   * Anti-CVE-2026-82533 monotonic non-escalation & 256-bit capability auth
//   * DeepSeek V4 tri-channel SSE (reasoning_content + tool_calls), KV prefix cache,
//     ghost-turn guard, over-tidy artifact protection, session log fork/JSONL
//   * MCP JSON-RPC 2.0, LSP Content-Length framing & diagnostics, Hermes memory, VT100 PTY
module;
#include "tests.h"

export module pchat.test.m5_m6;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.core.rich_text;
import pchat.core.media;
import pchat.proto.matrix;
import pchat.agent.harness;
import pchat.agent.wire;
import pchat.agent.cordis;
import pchat.agent.protocols;
import pchat.runtime.worker;

int main() {
  using namespace pchat;

  // 1. Voyage rich text parser + 18-palette syntax highlighter
  {
    PCHAT_EXPECT(core::rich_text::kVoyageSyntaxPalettes.size() == 18);
    const auto &dracula = core::rich_text::palette_for(core::rich_text::syntax_palette_id::dracula);
    PCHAT_EXPECT(dracula.name == "Dracula");

    const auto toks = core::rich_text::highlight_code(
        "cpp", "constexpr int x = 42; // comment\n\"str\"");
    bool saw_kw = false, saw_num = false, saw_cmt = false, saw_str = false;
    for (const auto &t : toks) {
      if (t.kind == core::rich_text::token_kind::keyword && t.text == "constexpr")
        saw_kw = true;
      if (t.kind == core::rich_text::token_kind::number_lit && t.text == "42")
        saw_num = true;
      if (t.kind == core::rich_text::token_kind::comment)
        saw_cmt = true;
      if (t.kind == core::rich_text::token_kind::string_lit && t.text == "\"str\"")
        saw_str = true;
    }
    PCHAT_EXPECT(saw_kw && saw_num && saw_cmt && saw_str);

    const std::string doc =
        ">greentext line\n"
        "> normal quote\n"
        "<<<\nmulti green\n>>>\n"
        "| Col1 | Col2 |\n"
        "| --- | --- |\n"
        "| A | B |\n"
        "```cpp\nreturn 0;\n```\n"
        "Hello ||secret|| and $[fg.color=#00BCD4 cyan] and ~~old~~";
    const auto blocks = core::rich_text::parse_rich_message(doc);
    PCHAT_EXPECT(blocks.size() == 6);
    PCHAT_EXPECT(blocks[0].kind == core::rich_text::block_kind::greentext);
    PCHAT_EXPECT(blocks[1].kind == core::rich_text::block_kind::blockquote);
    PCHAT_EXPECT(blocks[2].kind == core::rich_text::block_kind::greentext);
    PCHAT_EXPECT(blocks[3].kind == core::rich_text::block_kind::table &&
                 blocks[3].table_rows.size() == 2);
    PCHAT_EXPECT(blocks[4].kind == core::rich_text::block_kind::code_block &&
                 blocks[4].language == "cpp");
    bool saw_spoiler = false, saw_misskey_cyan = false, saw_strike = false;
    for (const auto &sp : blocks[5].spans) {
      if (sp.spoiler && sp.text == "secret")
        saw_spoiler = true;
      if (sp.fg_color && *sp.fg_color == 0xFF00BCD4u && sp.text == "cyan")
        saw_misskey_cyan = true;
      if (sp.strikethrough && sp.text == "old")
        saw_strike = true;
    }
    PCHAT_EXPECT(saw_spoiler && saw_misskey_cyan && saw_strike);
  }

  // 2. Blurhash RGBA8888 decoding + Lossless JPEG & PNG EXIF/GPS stripping
  {
    const auto img = core::media::decode_blurhash("LEHV6nWB2yk8pyo0adR*.7kCMdnj", 8, 8);
    PCHAT_EXPECT(img.has_value() && img->width == 8 && img->height == 8 &&
                 img->pixels.size() == 8u * 8u * 4u);
    PCHAT_EXPECT(img->pixels[3] == 0xFFu);

    // Synthetic JPEG: SOI + APP0 (keep) + APP1 EXIF/GPS (strip) + COM (strip) + SOS + payload + EOI
    std::vector<std::uint8_t> jpeg = {
        0xFF, 0xD8,                                           // SOI
        0xFF, 0xE0, 0x00, 0x07, 'J', 'F', 'I', 'F', 0x00,     // APP0 (len 7)
        0xFF, 0xE1, 0x00, 0x0A, 'G', 'P', 'S', '_', 'L', 'A', 'T', '1',  // APP1 (len 10)
        0xFF, 0xFE, 0x00, 0x06, 'C', 'O', 'M', 'M',           // COM (len 6)
        0xFF, 0xDA, 0x00, 0x04, 0x11, 0x22, 0xAA, 0xBB,       // SOS + scan data
        0xFF, 0xD9                                            // EOI
    };
    const auto clean_jpg = core::media::strip_jpeg_metadata(jpeg);
    PCHAT_EXPECT(clean_jpg.has_value());
    const std::string jpg_str(reinterpret_cast<const char *>(clean_jpg->data()), clean_jpg->size());
    PCHAT_EXPECT(jpg_str.find("JFIF") != std::string::npos);
    PCHAT_EXPECT(jpg_str.find("GPS_LAT1") == std::string::npos);
    PCHAT_EXPECT(jpg_str.find("COMM") == std::string::npos);

    // Synthetic PNG: sig + IHDR + tEXt (strip) + eXIf (strip) + IDAT (keep) + IEND (keep)
    auto append_png_chunk = [](std::vector<std::uint8_t> &dst, std::string_view type,
                               std::string_view data) {
      const std::uint32_t len = static_cast<std::uint32_t>(data.size());
      dst.push_back(static_cast<std::uint8_t>((len >> 24) & 0xFFu));
      dst.push_back(static_cast<std::uint8_t>((len >> 16) & 0xFFu));
      dst.push_back(static_cast<std::uint8_t>((len >> 8) & 0xFFu));
      dst.push_back(static_cast<std::uint8_t>(len & 0xFFu));
      dst.insert(dst.end(), type.begin(), type.end());
      dst.insert(dst.end(), data.begin(), data.end());
      dst.insert(dst.end(), {0, 0, 0, 0});  // placeholder CRC
    };
    std::vector<std::uint8_t> png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    append_png_chunk(png, "IHDR", "1234567890123");
    append_png_chunk(png, "tEXt", "Author=SecretGPS");
    append_png_chunk(png, "eXIf", "EXIFDATA");
    append_png_chunk(png, "IDAT", "PIXELS");
    append_png_chunk(png, "IEND", "");
    const auto clean_png = core::media::strip_png_metadata(png);
    PCHAT_EXPECT(clean_png.has_value());
    const std::string png_str(reinterpret_cast<const char *>(clean_png->data()), clean_png->size());
    PCHAT_EXPECT(png_str.find("IHDR") != std::string::npos &&
                 png_str.find("IDAT") != std::string::npos);
    PCHAT_EXPECT(png_str.find("SecretGPS") == std::string::npos &&
                 png_str.find("EXIFDATA") == std::string::npos);
  }

  // 3. Matrix MSC3381 Polls, MSC3488 geo URI, and Draupnir policy glob
  {
    const auto poll_ev = core::json::parse(
        R"({"type":"m.poll.start","event_id":"$p1","content":{"m.poll":{"question":{"m.text":"Best stack?"},"max_selections":1,"answers":[{"id":"a1","m.text":"Pure C++26"},{"id":"a2","m.text":"Other"}]}}})");
    PCHAT_EXPECT(poll_ev.has_value());
    auto poll = proto::matrix::parse_poll_start(*poll_ev);
    PCHAT_EXPECT(poll.has_value() && poll->answers.size() == 2);
    poll->record_vote("@alice:m", 100, {"a2"});
    poll->record_vote("@alice:m", 200, {"a1"});  // Changed vote overrides older vote
    poll->record_vote("@bob:m", 150, {"a1"});
    auto t = poll->tally();
    PCHAT_EXPECT(t["a1"] == 2 && t["a2"] == 0);
    poll->retract_vote("@bob:m");
    PCHAT_EXPECT(poll->tally()["a1"] == 1);

    const auto geo = proto::matrix::parse_geo_uri("geo:52.5200,13.4050;u=15.5");
    PCHAT_EXPECT(geo.valid && geo.latitude > 52.5 && geo.longitude > 13.4 &&
                 geo.uncertainty_meters > 15.0);
    PCHAT_EXPECT(proto::matrix::policy_glob_match("@spam*:evil.org", "@spammer99:evil.org"));
    PCHAT_EXPECT(!proto::matrix::policy_glob_match("@spam*:evil.org", "@anton:progressive.chat"));
  }

  // 4. DeepSeek-Hardened Cordis Scoped Plugins + Anti-CVE-2026-82533 + Prefix Cache + Forking
  {
    agent::cordis::plugin_context ctx;
    PCHAT_EXPECT(ctx.mount_scope("creator.weather", "Creator Weather Plugin", true));
    PCHAT_EXPECT(ctx.register_tool("creator.weather", "get_weather", "Weather lookup", "{}",
                                   agent::tool_risk::network_egress));
    PCHAT_EXPECT(ctx.register_hook("creator.weather", agent::hook_event::pre_tool_use, "audit_http"));
    PCHAT_EXPECT(ctx.register_service("creator.weather", "weather.svc", "v1"));
    PCHAT_EXPECT(ctx.has_tool("get_weather") && ctx.hook_count() == 1 && ctx.service_count() == 1);
    // Spatiotemporal disposal must remove EVERY registration with zero leakage!
    PCHAT_EXPECT(ctx.dispose_scope("creator.weather"));
    PCHAT_EXPECT(!ctx.has_tool("get_weather") && ctx.scope_count() == 0 && ctx.tool_count() == 0 &&
                 ctx.hook_count() == 0 && ctx.service_count() == 0);

    // CVE-2026-82533 regression: sandbox/loopback/agent CANNOT escalate permissions!
    PCHAT_EXPECT(!agent::cordis::can_transition_approval_policy(
        agent::cordis::control_caller::sandbox_loopback, agent::approval_policy::ask_every_tool,
        agent::approval_policy::full_auto_sandboxed));
    PCHAT_EXPECT(!agent::cordis::can_transition_approval_policy(
        agent::cordis::control_caller::agent_tool, agent::approval_policy::auto_read_ask_write,
        agent::approval_policy::full_auto_sandboxed));
    PCHAT_EXPECT(agent::cordis::can_transition_approval_policy(
        agent::cordis::control_caller::sandbox_loopback, agent::approval_policy::auto_read_ask_write,
        agent::approval_policy::read_only_plan));
    PCHAT_EXPECT(agent::cordis::can_transition_approval_policy(
        agent::cordis::control_caller::human_ui, agent::approval_policy::ask_every_tool,
        agent::approval_policy::full_auto_sandboxed));

    const auto auth = agent::cordis::control_plane_auth::create();
    const std::string tok = auth.issue_token("sess-42");
    PCHAT_EXPECT(auth.verify_request(agent::cordis::control_caller::human_ui, "sess-42", tok));
    PCHAT_EXPECT(!auth.verify_request(agent::cordis::control_caller::sandbox_loopback, "sess-42", tok));
    PCHAT_EXPECT(!auth.verify_request(agent::cordis::control_caller::human_ui, "sess-42", "spoofed"));

    // DeepSeek V4 tri-channel SSE (interleaved reasoning_content + tool_calls)
    const auto d_reason = agent::wire::parse_sse_data_line(
        R"(data: {"choices":[{"delta":{"reasoning_content":"Checking CVE"}}]})");
    const auto d_tool = agent::wire::parse_sse_data_line(
        R"(data: {"choices":[{"delta":{"tool_calls":[{"id":"tc_1","function":{"name":"read_file","arguments":"{\"path\":\"CMakeLists.txt\"}"}}]}}]})");
    PCHAT_EXPECT(d_reason && d_reason->thinking_delta == "Checking CVE" && d_reason->text_delta.empty());
    PCHAT_EXPECT(d_tool && d_tool->tool_call_id == "tc_1" && d_tool->tool_name == "read_file" &&
                 d_tool->tool_args_delta.find("CMakeLists.txt") != std::string::npos);

    // Prefix cache planner, ghost turn guard, protected artifact guard
    agent::cordis::prefix_cache_planner cache;
    cache.pin_static_prefix("IMMUTABLE SYSTEM PROMPT", "[tools]");
    const std::string r1 = cache.assemble_system_block("time=1");
    const std::string r2 = cache.assemble_system_block("time=2");
    PCHAT_EXPECT(r1.starts_with("IMMUTABLE SYSTEM PROMPT") &&
                 r2.starts_with("IMMUTABLE SYSTEM PROMPT") && cache.hit_rate() == 1.0);

    agent::cordis::ghost_turn_guard ghost;
    PCHAT_EXPECT(!ghost.observe_round("   ", 0));
    PCHAT_EXPECT(ghost.observe_round("", 0));  // 2nd consecutive empty round flagged!
    PCHAT_EXPECT(!ghost.observe_round("Visible answer", 0));

    agent::cordis::protected_artifact_guard prot;
    prot.protect_path("tests/verify_");
    PCHAT_EXPECT(prot.is_deletion_blocked("tests/verify_e2ee.py"));
    PCHAT_EXPECT(!prot.is_deletion_blocked("tmp/scratch.txt"));

    // Append-only session log JSONL roundtrip & time-travel fork
    agent::cordis::session_log log;
    (void)log.append(1, 0, 1000, agent::cordis::log_entry_kind::user_prompt, "user", "Build E2EE");
    (void)log.append(1, 1, 1001, agent::cordis::log_entry_kind::reasoning, "agent", "Using X25519");
    (void)log.append(2, 0, 2000, agent::cordis::log_entry_kind::assistant_text, "agent", "Round 2");
    const auto reloaded = agent::cordis::session_log::from_jsonl(log.to_jsonl());
    PCHAT_EXPECT(reloaded.size() == 3);
    const auto forked = reloaded.fork_at_round(1);
    PCHAT_EXPECT(forked.size() == 2);
  }

  // 5. MCP, LSP Content-Length Framing, Hermes Persistent Memory, VT100 PTY, Slash Commands
  {
    const std::string mcp_init = agent::protocols::build_mcp_initialize(1);
    PCHAT_EXPECT(mcp_init.find("2025-03-26") != std::string::npos);
    const auto mcp_tools = agent::protocols::parse_mcp_tools_list_response(
        R"({"jsonrpc":"2.0","id":2,"result":{"tools":[{"name":"search_docs","description":"Search","inputSchema":{"type":"object"}}]}})");
    PCHAT_EXPECT(mcp_tools.size() == 1 && mcp_tools[0].name == "search_docs");

    const std::string lsp_req = agent::protocols::build_lsp_definition(7, "file:///a.cc", 10, 4);
    agent::protocols::jsonrpc_frame_decoder dec;
    const auto f1 = dec.feed(lsp_req.substr(0, 12));
    PCHAT_EXPECT(f1.empty());
    const auto f2 = dec.feed(lsp_req.substr(12));
    PCHAT_EXPECT(f2.size() == 1 && f2[0].find("textDocument/definition") != std::string::npos);

    const auto diags = agent::protocols::parse_lsp_publish_diagnostics(
        R"({"jsonrpc":"2.0","method":"textDocument/publishDiagnostics","params":{"uri":"file:///a.cc","diagnostics":[{"severity":1,"message":"missing import","range":{"start":{"line":4,"character":2}}}]}})");
    PCHAT_EXPECT(diags.size() == 1 && diags[0].line == 4 && diags[0].message == "missing import");

    agent::protocols::hermes_memory_store mem;
    mem.upsert("workspace", "ci_policy", "Always build on GitHub Actions", 100);
    mem.register_skill({"e2ee-audit", "Verify Olm/Megolm vectors", "skills/e2ee.md", true});
    const auto hits = mem.recall("GitHub");
    PCHAT_EXPECT(hits.size() == 1 && hits[0]->recall_count == 1 && mem.skill_count() == 1);

    agent::protocols::terminal_buffer term(100);
    term.feed("\x1b[32mPASS\x1b[0m\r\nhelloX\b!");
    PCHAT_EXPECT(term.lines().size() == 2 && term.lines()[0] == "PASS" &&
                 term.lines()[1] == "hello!");

    core::chat_store chat;
    runtime::runtime_state rt;
    runtime::live_worker worker;
    const core::room_id rid{"!core:progressive.chat"};
    PCHAT_EXPECT(runtime::handle_slash_command("/harness deepseek", rid, chat, rt, worker).handled &&
                 rt.agent_cfg.profile == agent::harness_profile::deepseek);
    PCHAT_EXPECT(runtime::handle_slash_command("/harness ultra", rid, chat, rt, worker).handled &&
                 rt.agent_cfg.profile == agent::harness_profile::progressive_ultra);
    PCHAT_EXPECT(runtime::handle_slash_command("/devtools", rid, chat, rt, worker).handled);
    PCHAT_EXPECT(runtime::handle_slash_command("/plugins", rid, chat, rt, worker).handled);
    PCHAT_EXPECT(runtime::handle_slash_command("/memory save key1 hello world", rid, chat, rt, worker).handled);
    const auto mem_rep = runtime::handle_slash_command("/memory recall hello", rid, chat, rt, worker);
    PCHAT_EXPECT(mem_rep.handled && mem_rep.message.find("key1=hello world") != std::string::npos);
    PCHAT_EXPECT(runtime::handle_slash_command("/checkpoint", rid, chat, rt, worker).handled);
    PCHAT_EXPECT(runtime::handle_slash_command("/fork 1", rid, chat, rt, worker).handled);
    PCHAT_EXPECT(runtime::handle_slash_command("/poll Best? | C++26 | Other", rid, chat, rt, worker).handled);
    PCHAT_EXPECT(runtime::handle_slash_command("/highlight cpp constexpr int x = 1;", rid, chat, rt, worker).handled);
  }

  return pchat::test::finish("pchat-m5-m6-test");
}
