// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 165 + Milestone 166 (91st Headless C++26 CTest Suite):
//   * M165: Pure C++26 Multi-Language Code-Graph AST Intelligence (`multi_lang_code_graph`
//           across C++26, Python, TypeScript/JS, Rust, Go; transitive BFS caller blast-radius,
//           dead-symbol detector & weighted patch risk scoring)
//   * M166: Solve-Verify-Loop (SVL) Multi-Pass Critic & Consensus Harness (`svl_consensus_engine`
//           with weighted rubric scoring, monotonic regression guard, convergence & abort states),
//           `/codegraph`, `/svl`, `/doctor`, `/` autocomplete & Native C ABI
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m165_m166;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.agent.workspace;
import pchat.agent.harness;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // -------------------------------------------------------------------------
  // 1. M165: Multi-Language Code-Graph, Transitive Blast Radius & Patch Risk
  // -------------------------------------------------------------------------
  {
    agent::workspace::multi_lang_code_graph cg;
    (void)cg.index_source(
        "src/core/crypto.cc",
        "export module pchat.demo;\n"
        "int leaf_verify() {\n"
        "  return 1;\n"
        "}\n"
        "int mid_decrypt() {\n"
        "  return leaf_verify();\n"
        "}\n"
        "int top_sync() {\n"
        "  return mid_decrypt();\n"
        "}\n"
        "int orphan_helper() {\n"
        "  return 0;\n"
        "}\n");
    (void)cg.index_source(
        "tools/check.py",
        "def run_check():\n"
        "    return top_sync()\n");
    PCHAT_EXPECT(cg.file_count() == 2u && cg.symbol_count() >= 5u);

    // Transitive callers of leaf_verify: mid_decrypt, top_sync, run_check
    const auto callers = cg.find_callers("leaf_verify");
    PCHAT_EXPECT(callers.size() == 3u);

    const auto dead = cg.find_dead_symbols();
    PCHAT_EXPECT(std::ranges::find(dead, "orphan_helper") != dead.end());

    const std::vector<std::string> touched = {"leaf_verify"};
    const auto risk = cg.assess_patch_risk(touched, true);
    PCHAT_EXPECT(risk.callers_affected == 3u && risk.score_0_100 >= 75 && risk.level == "CRITICAL");
  }

  // -------------------------------------------------------------------------
  // 2. M166: Solve-Verify-Loop (SVL) Critic & Consensus Harness
  // -------------------------------------------------------------------------
  {
    agent::svl_consensus_engine svl;
    svl.start_task("Harden PQ KEM decapsulation", 90, 3);
    PCHAT_EXPECT(svl.phase() == agent::svl_phase::solve);

    const auto r1 = svl.submit_iteration(
        "Draft 1", {{"correctness", 50, true, "ok"}, {"constant-time", 50, false, "branch"}}, false);
    PCHAT_EXPECT(r1.rubric_score_pct == 50 && !r1.regression_detected &&
                 svl.phase() == agent::svl_phase::critique);

    // Regression detection when score drops below best_score_pct (50 -> 25)
    const auto r2 = svl.submit_iteration(
        "Draft 2 regressed", {{"correctness", 25, true, "ok"}, {"constant-time", 75, false, "bad"}},
        false);
    PCHAT_EXPECT(r2.rubric_score_pct == 25 && r2.regression_detected);

    // Final round converges when score >= 90% AND tests pass
    const auto r3 = svl.submit_iteration(
        "Draft 3 converged", {{"correctness", 50, true, "ok"}, {"constant-time", 50, true, "mask"}},
        true);
    PCHAT_EXPECT(r3.rubric_score_pct == 100 && svl.phase() == agent::svl_phase::converged &&
                 svl.best_score_pct() == 100);
  }

  // -------------------------------------------------------------------------
  // 3. Slash Commands, `/doctor`, Autocomplete & C ABI
  // -------------------------------------------------------------------------
  core::chat_store store;
  const core::room_id rid{"!agent:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.name = "Agent Lab";
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }
  wm::workspace_manager wm_mgr;
  wm_mgr.apply_chat_preset(rid.value);
  runtime::runtime_state rt;
  runtime::live_worker worker;

  PCHAT_EXPECT(runtime::handle_slash_command("/svl start Ship M168", rid, store, rt, worker, &wm_mgr)
                   .message.find("Ship M168") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/svl verify", rid, store, rt, worker, &wm_mgr)
                   .message.find("phase=converged") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/codegraph risk demo_sym", rid, store, rt, worker,
                                             &wm_mgr)
                   .message.find("Patch Risk:") != std::string::npos);

  const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
  PCHAT_EXPECT(doc.find("\"svl_phase\":\"converged\"") != std::string::npos &&
               doc.find("\"svl_best_score\":100") != std::string::npos);

  const auto ac = core::autocomplete::complete_composer_input("/codeg", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac.items.empty() && ac.items.front().insert_text == "/codegraph");

  pchat_ios_engine_init();
  const std::string sj = pchat_ios_svl_codegraph_json();
  PCHAT_EXPECT(sj.find("\"svl_phase\"") != std::string::npos);

  worker.stop();
  return pchat::test::finish("m165_m166");
}
