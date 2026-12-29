// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 14 + Milestone 15 test suite:
//   * Sandboxed workspace path confinement (rejects ../ and absolute paths)
//   * Pure C++26 unified diff generator & apply_patch tool
//   * Protected artifact guard blocking deletion of tests/ files
//   * Live sandboxed tool_executor (list_dir, read_file, search_files, apply_patch,
//     delete_file, and real run_command feeding VT100 terminal_buffer)
//   * Cordis-governed multi-step run_tool_loop with approval gate, doom-loop
//     detection, and append-only session_log recording
//   * Pure C++26 i18n catalog loading isolated l10n/ui/{en,de,ru,es,fr}.json
//   * Live /tool, /term, /diff, and /lang slash commands
module;
#include "tests.h"

export module pchat.test.m14_m15;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.i18n;
import pchat.agent.harness;
import pchat.agent.cordis;
import pchat.agent.protocols;
import pchat.agent.executor;
import pchat.runtime.worker;

extern "C++" int main() {
  using namespace pchat;

  // -------------------------------------------------------------------------
  // 1. Sandboxed workspace path confinement + unified diff + tool_executor
  // -------------------------------------------------------------------------
  {
    const std::filesystem::path sandbox =
        std::filesystem::temp_directory_path() / "pchat_m14_sandbox";
    std::error_code ec;
    std::filesystem::remove_all(sandbox, ec);
    std::filesystem::create_directories(sandbox / "src", ec);
    std::filesystem::create_directories(sandbox / "tests", ec);

    {
      std::ofstream f(sandbox / "src" / "hello.cc", std::ios::binary);
      f << "// sample\nint answer() {\n  return 41;\n}\n";
    }
    {
      std::ofstream f(sandbox / "tests" / "keep_test.cc", std::ios::binary);
      f << "int main() { return 0; }\n";
    }
    {
      std::ofstream f(sandbox / "scratch.txt", std::ios::binary);
      f << "temporary\n";
    }

    // Path traversal & absolute path escape must be strictly rejected
    PCHAT_EXPECT(!agent::exec::resolve_sandboxed_path(sandbox, "../escape.txt").has_value());
    PCHAT_EXPECT(!agent::exec::resolve_sandboxed_path(sandbox, "/etc/passwd").has_value());
    PCHAT_EXPECT(agent::exec::resolve_sandboxed_path(sandbox, "src/hello.cc").has_value());

    agent::exec::tool_executor exec(sandbox);
    agent::agent_session_config cfg;
    cfg.profile = agent::harness_profile::progressive_ultra;
    cfg.approvals = agent::approval_policy::full_auto_sandboxed;

    // list_dir
    const auto ls = exec.execute(cfg, {"c1", "list_dir", R"({"path":"src"})",
                                       agent::tool_risk::read_only, false});
    PCHAT_EXPECT(ls.ok);
    PCHAT_EXPECT(ls.output.find("hello.cc") != std::string::npos);

    // read_file
    const auto rd = exec.execute(cfg, {"c2", "read_file", R"({"path":"src/hello.cc"})",
                                       agent::tool_risk::read_only, false});
    PCHAT_EXPECT(rd.ok);
    PCHAT_EXPECT(rd.output.find("return 41;") != std::string::npos);

    // search_files
    const auto sr = exec.execute(cfg, {"c3", "search_files", R"({"query":"return 41"})",
                                       agent::tool_risk::read_only, false});
    PCHAT_EXPECT(sr.ok);
    PCHAT_EXPECT(sr.output.find("src/hello.cc:3:") != std::string::npos);

    // apply_patch + unified diff generation
    const auto pt = exec.execute(
        cfg,
        {"c4", "apply_patch",
         R"({"path":"src/hello.cc","target":"return 41;","replacement":"return 42;"})",
         agent::tool_risk::workspace_write, false});
    PCHAT_EXPECT(pt.ok);
    PCHAT_EXPECT(pt.diff_text.find("--- a/src/hello.cc") != std::string::npos);
    PCHAT_EXPECT(pt.diff_text.find("-  return 41;") != std::string::npos);
    PCHAT_EXPECT(pt.diff_text.find("+  return 42;") != std::string::npos);
    PCHAT_EXPECT(exec.last_diff_path() == "src/hello.cc");

    // Protected artifact guard blocks deleting tests/keep_test.cc
    const auto del_prot = exec.execute(cfg, {"c5", "delete_file",
                                             R"({"path":"tests/keep_test.cc"})",
                                             agent::tool_risk::workspace_write, false});
    PCHAT_EXPECT(!del_prot.ok);
    PCHAT_EXPECT(del_prot.verdict == agent::permission_verdict::deny);
    PCHAT_EXPECT(std::filesystem::exists(sandbox / "tests" / "keep_test.cc"));

    // Non-protected scratch file deletion succeeds
    const auto del_ok = exec.execute(cfg, {"c6", "delete_file", R"({"path":"scratch.txt"})",
                                           agent::tool_risk::workspace_write, false});
    PCHAT_EXPECT(del_ok.ok);
    PCHAT_EXPECT(!std::filesystem::exists(sandbox / "scratch.txt"));

    // Real run_command feeds VT100 terminal_buffer cleanly across Linux/macOS/Windows
    const auto sh = exec.execute(cfg, {"c7", "run_command", R"({"command":"echo PCHAT_M14_OK"})",
                                       agent::tool_risk::shell_exec, false});
    PCHAT_EXPECT(sh.ok);
    PCHAT_EXPECT(sh.output.find("PCHAT_M14_OK") != std::string::npos);
    PCHAT_EXPECT(exec.terminal().text().find("PCHAT_M14_OK") != std::string::npos);

    // Multi-step tool_loop_runner: enforces approval gate & doom-loop guard & logs every step
    agent::cordis::session_log slog;
    agent::doom_loop_guard doom;
    std::vector<agent::tool_request> seq = {
        {"l1", "list_dir", R"({"path":"."})", agent::tool_risk::read_only, false},
        {"l2", "list_dir", R"({"path":"."})", agent::tool_risk::read_only, false},
        {"l3", "list_dir", R"({"path":"."})", agent::tool_risk::read_only, false},
    };
    const auto loop_res = agent::exec::run_tool_loop(cfg, seq, exec, slog, doom, 1, 1000);
    PCHAT_EXPECT(loop_res.executed == 2u);
    PCHAT_EXPECT(loop_res.doom_loop_tripped);
    PCHAT_EXPECT(slog.size() >= 5u);

    // Multi-user human room boundary blocks shell_exec even under full_auto_sandboxed
    doom.reset();
    std::vector<agent::tool_request> untrusted = {
        {"u1", "run_command", R"({"command":"echo nope"})", agent::tool_risk::shell_exec, true},
    };
    const auto blocked_res = agent::exec::run_tool_loop(cfg, untrusted, exec, slog, doom, 2, 2000);
    PCHAT_EXPECT(blocked_res.executed == 0u);
    PCHAT_EXPECT(blocked_res.blocked == 1u);

    std::filesystem::remove_all(sandbox, ec);
  }

  // -------------------------------------------------------------------------
  // 2. Pure C++26 i18n catalog & isolated l10n/ui/*.json loading
  // -------------------------------------------------------------------------
  {
    core::i18n::catalog i18n;
    PCHAT_EXPECT(i18n.language() == "en");
    PCHAT_EXPECT(i18n.tr("app.title") == "Progressive Chat");
    PCHAT_EXPECT(i18n.tr("missing.key", "Fallback") == "Fallback");

    // Inline localized JSON load + fallback verification
    PCHAT_EXPECT(i18n.load_json("de", R"({"app.title":"Progressive Chat DE","btn.call":"Anruf"})"));
    PCHAT_EXPECT(i18n.language() == "de");
    PCHAT_EXPECT(i18n.tr("btn.call") == "Anruf");
    PCHAT_EXPECT(i18n.tr("btn.e2ee") == "E2EE");  // Falls back cleanly to English default!

    // Load all five repository locales (en, de, ru, es, fr) matching maureranton.com
    std::filesystem::path l10n_root;
    for (const auto &cand : {std::filesystem::path("l10n/ui"), std::filesystem::path("../l10n/ui"),
                             std::filesystem::path("../../l10n/ui")}) {
      if (std::filesystem::exists(cand / "en.json")) {
        l10n_root = cand;
        break;
      }
    }
    if (!l10n_root.empty()) {
      for (const auto code : core::i18n::catalog::supported_languages()) {
        PCHAT_EXPECT(i18n.load_file(code, l10n_root / (std::string(code) + ".json")));
        PCHAT_EXPECT(i18n.language() == code);
        PCHAT_EXPECT(i18n.entry_count() >= 18u);
        PCHAT_EXPECT(!i18n.tr("btn.call").empty());
        PCHAT_EXPECT(!i18n.tr("btn.lang").empty());
        PCHAT_EXPECT(i18n.tr("push.unifiedpush") == "UnifiedPush");
      }
    }

    // Built-in pure-ASCII fallback also supports all five locales without disk files
    for (const auto code : core::i18n::catalog::supported_languages()) {
      PCHAT_EXPECT(i18n.load_builtin(code));
      PCHAT_EXPECT(i18n.language() == code);
      PCHAT_EXPECT(i18n.entry_count() >= 18u);
    }
    PCHAT_EXPECT(i18n.load_language("de-DE") && i18n.language() == "de" &&
                 i18n.tr("btn.call") == "Anruf");
    PCHAT_EXPECT(i18n.load_language("es_ES") && i18n.language() == "es" &&
                 i18n.tr("btn.call") == "Llamar");
    PCHAT_EXPECT(i18n.load_language("fr-FR") && i18n.language() == "fr" &&
                 i18n.tr("btn.call") == "Appeler");
    PCHAT_EXPECT(i18n.load_language("ru") && i18n.language() == "ru" &&
                 i18n.tr("btn.call") != "Call");
    PCHAT_EXPECT(i18n.load_language("en") && i18n.language() == "en");
  }

  // -------------------------------------------------------------------------
  // 3. Live /tool, /term, /diff, and /lang slash commands
  // -------------------------------------------------------------------------
  {
    core::chat_store chat;
    runtime::runtime_state rt;
    runtime::live_worker worker;
    const core::room_id room{"!prog:matrix"};

    const auto t_demo = runtime::handle_slash_command("/term demo", room, chat, rt, worker);
    PCHAT_EXPECT(t_demo.handled);
    PCHAT_EXPECT(rt.executor.terminal().lines().size() >= 2u);

    const auto d_empty = runtime::handle_slash_command("/diff", room, chat, rt, worker);
    PCHAT_EXPECT(d_empty.handled);

    const auto l_en = runtime::handle_slash_command("/lang en", room, chat, rt, worker);
    PCHAT_EXPECT(l_en.handled);
    PCHAT_EXPECT(l_en.message.find("en") != std::string::npos);

    const auto l_list = runtime::handle_slash_command("/lang list", room, chat, rt, worker);
    PCHAT_EXPECT(l_list.handled && l_list.message.find("de") != std::string::npos &&
                 l_list.message.find("ru") != std::string::npos &&
                 l_list.message.find("es") != std::string::npos &&
                 l_list.message.find("fr") != std::string::npos);

    // Bare `/lang` cycles through all five bundled locales: en -> de -> ru -> es -> fr -> en
    for (const char *expected : {"de", "ru", "es", "fr", "en"}) {
      const auto cyc = runtime::handle_slash_command("/lang", room, chat, rt, worker);
      PCHAT_EXPECT(cyc.handled && rt.i18n.language() == expected);
    }

    const auto tl_list = runtime::handle_slash_command("/tool list .", room, chat, rt, worker);
    PCHAT_EXPECT(tl_list.handled);
    PCHAT_EXPECT(tl_list.message.find("OK") != std::string::npos);
  }

  return pchat::test::finish("pchat-m14-m15");
}
