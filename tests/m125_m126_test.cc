// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 125 + Milestone 126 (71st Headless C++26 CTest Suite):
//   * M125: Pure C++26 Multi-Agent DAG Scheduler (`dag_scheduler`: Kahn layered topological
//           wave planning, cycle & missing-dependency detection, retry semantics, upstream
//           failure skip propagation, token budget guardrails, ASCII graph & `/dag` CLI)
//   * M126: Shadow Worktree Sandbox & Hunk-Level Patch Review (`shadow_review_session`:
//           isolated shadow copy, LCS hunk extraction, selective per-hunk accept/reject,
//           Cordis-guarded atomic commit with pre-apply snapshot for `/rewind`, `/review` CLI),
//           `/doctor`, `/` autocomplete, and Native C ABI (`pchat_ios_dag_status_json`,
//           `pchat_ios_shadow_review_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m125_m126;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.agent.harness;
import pchat.agent.swarm;
import pchat.agent.workspace;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // -------------------------------------------------------------------------
  // 1. M125: Multi-Agent DAG Scheduler (Waves, Cycles, Retries, Failure Skip, Budgets)
  // -------------------------------------------------------------------------
  {
    agent::swarm::dag_scheduler dag;
    dag.create("release-dag", 10'000);
    PCHAT_EXPECT(dag.add_node({"plan", agent::swarm::swarm_role::coordinator, {}, "Design plan"}));
    PCHAT_EXPECT(dag.add_node({"impl_a", agent::swarm::swarm_role::coder, {"plan"}, "Code module A"}));
    PCHAT_EXPECT(dag.add_node({"impl_b", agent::swarm::swarm_role::researcher, {"plan"}, "Audit B"}));
    PCHAT_EXPECT(
        dag.add_node({"verify", agent::swarm::swarm_role::verifier, {"impl_a", "impl_b"}, "Verify"}));

    const auto plan = dag.compute_wave_plan();
    PCHAT_EXPECT(plan.valid && !plan.has_cycle && plan.waves.size() == 3u);
    PCHAT_EXPECT(plan.waves[0].size() == 1u && plan.waves[0][0] == "plan");
    PCHAT_EXPECT(plan.waves[1].size() == 2u && plan.waves[1][0] == "impl_a" &&
                 plan.waves[1][1] == "impl_b");
    PCHAT_EXPECT(plan.waves[2].size() == 1u && plan.waves[2][0] == "verify");

    // Retry transient failure on impl_a once, then succeed
    int impl_a_calls = 0;
    const auto r1 = dag.run([&](const agent::swarm::dag_node &n) {
      agent::swarm::dag_node_exec_outcome out;
      out.tokens_used = 250;
      if (n.id == "impl_a" && ++impl_a_calls == 1) {
        out.ok = false;
        out.error = "transient 429";
        return out;
      }
      out.ok = true;
      out.output = "ok:" + n.id;
      return out;
    });
    PCHAT_EXPECT(r1.ok && r1.waves_executed == 3u && r1.succeeded == 4u && r1.failed == 0u &&
                 r1.total_tokens_used == 1250u);
    PCHAT_EXPECT(dag.find_node("impl_a")->attempts == 2u);
    PCHAT_EXPECT(dag.render_ascii_graph().find("Wave 1:") != std::string::npos);

    // Upstream failure must skip downstream dependents without running them
    bool verify_ran = false;
    const auto r2 = dag.run([&](const agent::swarm::dag_node &n) {
      agent::swarm::dag_node_exec_outcome out;
      out.tokens_used = 100;
      if (n.id == "impl_b") {
        out.ok = false;
        out.error = "audit failed";
        return out;
      }
      if (n.id == "verify")
        verify_ran = true;
      out.ok = true;
      out.output = "ok";
      return out;
    });
    PCHAT_EXPECT(!r2.ok && r2.failed == 1u && r2.skipped == 1u && !verify_ran);
    PCHAT_EXPECT(dag.find_node("verify")->status == agent::swarm::dag_node_status::skipped);

    // Cycle detection must reject cyclic graphs cleanly
    agent::swarm::dag_scheduler cyc;
    cyc.create("cycle-dag", 10'000);
    PCHAT_EXPECT(cyc.add_node({"a", agent::swarm::swarm_role::coder, {"b"}, "A"}));
    PCHAT_EXPECT(cyc.add_node({"b", agent::swarm::swarm_role::coder, {"a"}, "B"}));
    const auto cplan = cyc.compute_wave_plan();
    PCHAT_EXPECT(!cplan.valid && cplan.has_cycle);
    const auto crun = cyc.run({});
    PCHAT_EXPECT(!crun.ok && crun.error.find("cycle") != std::string::npos);

    // Token budget exhaustion blocks remaining nodes
    agent::swarm::dag_scheduler bdag;
    bdag.create("tight-budget", 300);
    PCHAT_EXPECT(bdag.add_node({"n1", agent::swarm::swarm_role::coder, {}, "First"}));
    PCHAT_EXPECT(bdag.add_node({"n2", agent::swarm::swarm_role::coder, {"n1"}, "Second"}));
    const auto brun = bdag.run([](const agent::swarm::dag_node &) {
      return agent::swarm::dag_node_exec_outcome{true, 250, "ok", {}};
    });
    PCHAT_EXPECT(!brun.ok && brun.succeeded == 1u && brun.budget_blocked == 1u);
  }

  // -------------------------------------------------------------------------
  // 2. M126: Shadow Worktree Sandbox & Selective Hunk-Level Patch Review
  // -------------------------------------------------------------------------
  const std::filesystem::path ws =
      std::filesystem::temp_directory_path() / "pchat_m125_m126_ws";
  std::error_code ec;
  std::filesystem::remove_all(ws, ec);
  std::filesystem::create_directories(ws / "src", ec);
  {
    std::ofstream ofs(ws / "src" / "demo.cc", std::ios::binary | std::ios::trunc);
    ofs << "// line 1\n"
           "int alpha() { return 1; }\n"
           "// unchanged middle 1\n"
           "// unchanged middle 2\n"
           "int beta() { return 2; }\n"
           "// end\n";
  }

  {
    agent::workspace::shadow_review_session rev;
    PCHAT_EXPECT(rev.open(ws, "feature-x"));
    PCHAT_EXPECT(rev.active());
    // Stage two separate hunks in shadow copy (alpha -> 10, beta -> 20)
    PCHAT_EXPECT(rev.stage_replace("src/demo.cc", "return 1;", "return 10;"));
    PCHAT_EXPECT(rev.stage_replace("src/demo.cc", "return 2;", "return 20;"));
    // Path traversal must be rejected
    PCHAT_EXPECT(!rev.stage_write("../escape.cc", "bad"));
    PCHAT_EXPECT(rev.hunks().size() == 2u);

    // Real workspace file MUST still be untouched while changes live in shadow!
    {
      std::ifstream ifs(ws / "src" / "demo.cc");
      std::string orig((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
      PCHAT_EXPECT(orig.find("return 1;") != std::string::npos &&
                   orig.find("return 2;") != std::string::npos);
    }

    // Accept ONLY Hunk #1 (alpha -> 10) and REJECT Hunk #2 (keep beta -> 2)!
    PCHAT_EXPECT(rev.set_hunk_decision(1u, agent::workspace::hunk_decision::accepted));
    PCHAT_EXPECT(rev.set_hunk_decision(2u, agent::workspace::hunk_decision::rejected));
    PCHAT_EXPECT(rev.accepted_count() == 1u && rev.rejected_count() == 1u);
    PCHAT_EXPECT(rev.format_unified_diff().find("Hunk #1 [ACCEPTED]") != std::string::npos &&
                 rev.format_unified_diff().find("Hunk #2 [REJECTED]") != std::string::npos);

    agent::workspace::workspace_snapshot_store snaps;
    const auto cres = rev.commit_accepted(&snaps);
    PCHAT_EXPECT(cres.ok && cres.files_updated == 1u && cres.hunks_applied == 1u &&
                 cres.hunks_skipped == 1u && !cres.snapshot_id.empty());
    PCHAT_EXPECT(!rev.active());

    // Verify selective hunk merge: alpha updated to 10, beta KEPT at 2!
    {
      std::ifstream ifs(ws / "src" / "demo.cc");
      std::string merged((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
      PCHAT_EXPECT(merged.find("return 10;") != std::string::npos);
      PCHAT_EXPECT(merged.find("return 2;") != std::string::npos);
      PCHAT_EXPECT(merged.find("return 20;") == std::string::npos);
    }
  }

  // -------------------------------------------------------------------------
  // 3. Slash Commands (`/dag`, `/review` + Cordis HITL + `/rewind`), `/doctor`, Autocomplete & C ABI
  // -------------------------------------------------------------------------
  core::chat_store store;
  const core::room_id rid{"agent:pchat-core"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.protocol = core::protocol_kind::agent;
    rs.name = "Agent Core";
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }

  wm::workspace_manager wm_mgr;
  wm_mgr.apply_chat_preset(rid.value);
  runtime::runtime_state rt;
  rt.executor.set_workspace(ws);
  rt.ensure_cordis_defaults();
  runtime::live_worker worker;

  PCHAT_EXPECT(runtime::handle_slash_command("/dag create m125-pipe 50000", rid, store, rt, worker, &wm_mgr)
                   .message.find("Created Multi-Agent DAG 'm125-pipe'") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/dag add spec researcher - Read specs", rid, store, rt, worker, &wm_mgr)
                   .message.find("Added DAG node 'spec'") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/dag add code coder spec Implement module", rid, store, rt, worker, &wm_mgr)
                   .message.find("Added DAG node 'code'") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/dag plan", rid, store, rt, worker, &wm_mgr)
                   .message.find("Wave 0:") != std::string::npos);
  const auto dr = runtime::handle_slash_command("/dag run", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(dr.handled && dr.message.find("COMPLETED") != std::string::npos &&
               dr.message.find("waves=2 ok=2") != std::string::npos);

  PCHAT_EXPECT(runtime::handle_slash_command("/review start beta-fix", rid, store, rt, worker, &wm_mgr)
                   .message.find("Opened isolated Shadow Worktree Review") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/review stage src/demo.cc return 2;|return 222;", rid, store, rt, worker, &wm_mgr)
                   .message.find("1 hunk(s) ready") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/review accept 1", rid, store, rt, worker, &wm_mgr)
                   .message.find("ACCEPTED") != std::string::npos);

  // Cordis default policy requires HITL confirmation before committing review into workspace
  const auto rc_hitl = runtime::handle_slash_command("/review commit", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(rc_hitl.handled && rc_hitl.message.find("requires confirmation") != std::string::npos);

  rt.agent_cfg.approvals = agent::approval_policy::auto_workspace_ask_network;
  const auto rc_ok = runtime::handle_slash_command("/review commit", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(rc_ok.handled && rc_ok.message.find("1 hunk(s) applied") != std::string::npos);
  {
    std::ifstream ifs(ws / "src" / "demo.cc");
    std::string after((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    PCHAT_EXPECT(after.find("return 222;") != std::string::npos);
  }
  // Automatic pre-review snapshot allows instant /rewind back to return 2;
  PCHAT_EXPECT(!rt.patch_history.empty());
  if (!rt.patch_history.empty()) {
    PCHAT_EXPECT(runtime::handle_slash_command(
                     "/rewind " + rt.patch_history.back().snapshot_id, rid, store, rt, worker, &wm_mgr)
                     .handled);
    std::ifstream ifs(ws / "src" / "demo.cc");
    std::string rewound((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    PCHAT_EXPECT(rewound.find("return 2;") != std::string::npos &&
                 rewound.find("return 222;") == std::string::npos);
  }

  // /doctor telemetry, `/` autocomplete & Native C ABI
  const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
  PCHAT_EXPECT(doc.find("\"dag_nodes\":2") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"dag_completed\":2") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"review_active\":false") != std::string::npos);

  const auto ac_dag = core::autocomplete::complete_composer_input("/da", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_dag.items.empty() && ac_dag.items.front().insert_text == "/dag");
  const auto ac_rev = core::autocomplete::complete_composer_input("/rev", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_rev.items.empty() && ac_rev.items.front().insert_text == "/review");

  pchat_ios_engine_init();
  const std::string dj = pchat_ios_dag_status_json();
  PCHAT_EXPECT(dj.find("\"nodes_count\":") != std::string::npos &&
               dj.find("\"token_budget\":") != std::string::npos);
  const std::string rj = pchat_ios_shadow_review_json();
  PCHAT_EXPECT(rj.find("\"active\":") != std::string::npos &&
               rj.find("\"hunks_total\":") != std::string::npos);
  const std::string tab2 = pchat_ios_inspector_tab_text(2);
  PCHAT_EXPECT(tab2.find("Agent DAG (M125):") != std::string::npos &&
               tab2.find("Shadow Review (M126):") != std::string::npos);

  std::filesystem::remove_all(ws, ec);
  worker.stop();
  return pchat::test::finish("m125_m126");
}
