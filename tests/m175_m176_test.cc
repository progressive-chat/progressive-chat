// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 175 + Milestone 176 (96th Headless C++26 CTest Suite):
//   * M175: Pure C++26 Agentic Memory Knowledge Graph (`memory_knowledge_graph`: entity-relation
//           triples, contradiction detection & supersession, 2-hop graph neighborhood traversal,
//           L2-normalized 64-D dense feature-hash embeddings, cosine similarity & hybrid
//           Dense+Lexical Reciprocal Rank Fusion)
//   * M176: Deterministic Agent Tool Execution Record & Replay Sandbox (`tool_replay_sandbox`:
//           zero-side-effect cassette playback, canonical FNV-1a argument drift detection,
//           JSON cassette export/import), `/memgraph`, `/replay`, `/` autocomplete, `/doctor` & C ABI
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m175_m176;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.agent.workspace;
import pchat.agent.harness;
import pchat.store.vault;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {

  // 1. 64-D Embeddings & Cosine Similarity sanity.
  {
    const auto e1 = agent::workspace::embed_text_64d("post-quantum ml-kem-768 encryption");
    const auto e2 = agent::workspace::embed_text_64d("post-quantum ml-kem-768 key exchange");
    const auto e3 = agent::workspace::embed_text_64d("banana smoothie recipe kitchen");
    const double sim_same = agent::workspace::cosine_similarity(e1, e1);
    const double sim_rel = agent::workspace::cosine_similarity(e1, e2);
    const double sim_unrel = agent::workspace::cosine_similarity(e1, e3);
    PCHAT_EXPECT(sim_same > 0.99);
    PCHAT_EXPECT(sim_rel > sim_unrel);
  }

  // 2. Agentic Memory Knowledge Graph: Contradictions, 2-Hop Traversal & Hybrid RRF.
  {
    agent::workspace::memory_knowledge_graph kg;
    (void)kg.assert_fact("progressive-chat", "primary_language", "C++20", "old-doc", 0.8, 1000, true);
    // Contradictory update supersedes old fact!
    (void)kg.assert_fact("progressive-chat", "primary_language", "C++26", "new-doc", 1.0, 2000, true);
    (void)kg.assert_fact("progressive-chat", "uses_kem", "ML-KEM-768", "m159", 1.0, 2001, true);
    (void)kg.assert_fact("ML-KEM-768", "standardized_by", "NIST FIPS 203", "m159", 1.0, 2002, true);
    (void)kg.assert_fact("progressive-radio", "streams", "ICY Shoutcast", "m113", 0.95, 2003, true);

    PCHAT_EXPECT(kg.contradiction_count() == 1u);
    PCHAT_EXPECT(kg.active_count() == 4u);
    PCHAT_EXPECT(kg.contradictions()[0].old_object == "C++20");
    PCHAT_EXPECT(kg.contradictions()[0].new_object == "C++26");

    // 2-hop neighborhood from "progressive-chat" reaches "NIST FIPS 203" via "ML-KEM-768"!
    const auto nb = kg.neighbors("progressive-chat", 2u);
    PCHAT_EXPECT(nb.size() == 3u);
    bool reached_fips = false;
    for (const auto &t : nb)
      if (t.object == "NIST FIPS 203")
        reached_fips = true;
    PCHAT_EXPECT(reached_fips);

    // Hybrid RRF ranks the ML-KEM-768 / FIPS 203 fact first for quantum query!
    const auto hits = kg.query_hybrid_rrf("ML-KEM-768 NIST FIPS 203", 3u);
    PCHAT_EXPECT(!hits.empty());
    PCHAT_EXPECT(hits[0].subject == "ML-KEM-768" || hits[0].object == "ML-KEM-768");
  }

  // 3. Deterministic Tool Replay Sandbox: Record, Export/Import, Playback & Drift Detection.
  {
    agent::tool_replay_sandbox sb;
    sb.begin_record("ci-check-run");
    sb.record_call("read_file", "{\"path\":\"src/main.cc\"}", "int main() { return 0; }", "", 0, 3);
    sb.record_call("run_tests", "{\"suite\":\"m175\"}", "100% passed", "", 0, 12);
    PCHAT_EXPECT(sb.frame_count() == 2u);

    const std::string cassette = sb.export_cassette_json();
    PCHAT_EXPECT(cassette.find("\"cassette\":\"ci-check-run\"") != std::string::npos);

    agent::tool_replay_sandbox player;
    PCHAT_EXPECT(player.import_cassette_json(cassette));
    player.begin_replay(true);

    const auto r1 = player.replay_call("read_file", "{\"path\":\"src/main.cc\"}");
    PCHAT_EXPECT(r1.matched);
    PCHAT_EXPECT(!r1.drift_detected);
    PCHAT_EXPECT(r1.frame.stdout_text == "int main() { return 0; }");

    // Drifted args on 2nd call MUST be detected in strict mode without advancing cursor!
    const auto r_drift = player.replay_call("run_tests", "{\"suite\":\"wrong\"}");
    PCHAT_EXPECT(!r_drift.matched);
    PCHAT_EXPECT(r_drift.drift_detected);
    PCHAT_EXPECT(player.drift_mismatches() == 1u);

    // Exact 2nd call still succeeds!
    const auto r2 = player.replay_call("run_tests", "{\"suite\":\"m175\"}");
    PCHAT_EXPECT(r2.matched);
    PCHAT_EXPECT(r2.frame.stdout_text == "100% passed");
    PCHAT_EXPECT(player.replay_hits() == 2u);
  }

  // 4. Slash commands `/memgraph`, `/replay`, `/` autocomplete, `/doctor`, and C ABI.
  {
    core::chat_store vs;
    wm::workspace_manager wmgr;
    runtime::runtime_state rt;
    runtime::live_worker worker;
    const core::room_id rid{"!kg:ex"};

    PCHAT_EXPECT(runtime::handle_slash_command("/memgraph add pchat license AGPL-3.0-only", rid, vs, rt, worker, &wmgr).handled);
    const auto mq = runtime::handle_slash_command("/memgraph query license AGPL", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(mq.handled);
    PCHAT_EXPECT(mq.message.find("AGPL-3.0-only") != std::string::npos);

    PCHAT_EXPECT(runtime::handle_slash_command("/replay record demo", rid, vs, rt, worker, &wmgr).handled);
    PCHAT_EXPECT(runtime::handle_slash_command("/replay call ls {\"dir\":\".\"}", rid, vs, rt, worker, &wmgr).handled);
    const auto rr = runtime::handle_slash_command("/replay run ls {\"dir\":\".\"}", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(rr.handled);
    PCHAT_EXPECT(rr.message.find("MATCHED") != std::string::npos);

    PCHAT_EXPECT(!core::complete_input("/memg", {}, {}, 10).empty());
    PCHAT_EXPECT(!core::complete_input("/repl", {}, {}, 10).empty());

    const std::string doc = rt.run_doctor_diagnostics(vs, &wmgr);
    PCHAT_EXPECT(doc.find("\"memgraph_active_triples\":1") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"replay_hits\":1") != std::string::npos);

    pchat_ios_engine_init();
    const std::string abi = pchat_ios_memgraph_replay_json();
    PCHAT_EXPECT(abi.find("\"embedding_dims\":64") != std::string::npos);
    const std::string tab3 = pchat_ios_inspector_tab_text(3);
    PCHAT_EXPECT(tab3.find("Memory KG & Tool Replay (M175-M176") != std::string::npos);
  }

  return pchat::test::finish("m175_m176");
}
