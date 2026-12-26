// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 183 + Milestone 184 (100th CENTENNIAL Headless C++26 CTest Suite!!):
//   * M183: Pure C++26 Multi-Node Chaos Federation & Convergence Simulator
//           (`run_federation_chaos_sim`: 3-HS Room v12 Hydra StateRes v2.1 split-brain +
//            5-msg shuffled PQ Double Ratchet + replay attack + ML-KEM-768 rekey +
//            3-Device CRDT AES-256-GCM Zero-Knowledge Gossip + Bridge v2 Echo Storm)
//   * M184: Centennial 100-CTest Audit & 36-Pillar Release Readiness Gate v7
//           (`/chaos-federation`, `/release-gate v7 [json]`, `/release-report v7 <path.md>`,
//            `/` autocomplete, `/doctor`, Native 6-Tab Inspector & `pchat_ios_release_gate_v7_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m183_m184;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.store.vault;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

int main() {
  using namespace pchat::test;

  // 1. M183 Multi-Node Chaos Federation & Convergence Simulator.
  {
    store::vault_store vs;
    wm::workspace_manager wmgr;
    runtime::runtime_state rt;
    const core::room_id rid{"!centennial:progressive.chat"};

    const auto c_txt = runtime::execute_slash_command("/chaos-federation", rid, vs, wmgr, rt);
    CHECK(c_txt.handled);
    CHECK(c_txt.message.find("CONVERGED") != std::string::npos);
    CHECK(c_txt.message.find("stateres=OK") != std::string::npos);
    CHECK(c_txt.message.find("pq_dr=5/5(replays_blocked=1)") != std::string::npos);
    CHECK(c_txt.message.find("crdt_zk=OK") != std::string::npos);
    CHECK(c_txt.message.find("bridge_loops_blocked=2") != std::string::npos);

    const auto c_json = runtime::execute_slash_command("/chaos-federation json", rid, vs, wmgr, rt);
    CHECK(c_json.handled);
    CHECK(c_json.message.find("\"all_passed\":true") != std::string::npos);
    CHECK(!core::complete_input("/chaos-fed", {}, {}, 10).empty());

    // 2. M184 Centennial 36-Pillar Release Readiness Gate v7 (v1..v6 preserved intact).
    const auto g7 = runtime::execute_slash_command("/release-gate v7", rid, vs, wmgr, rt);
    CHECK(g7.handled);
    CHECK(g7.message.find("36/36 pillars READY") != std::string::npos);
    CHECK(g7.message.find("ctests=100") != std::string::npos);
    CHECK(g7.message.find("specs=143") != std::string::npos);
    CHECK(g7.message.find("PQ-Double-Ratchet-SPQR:OK") != std::string::npos);
    CHECK(g7.message.find("Chaos-Federation-Convergence:OK") != std::string::npos);
    CHECK(g7.message.find("Full-Stack-ZeroRust-ZeroJVM:OK") != std::string::npos);
    CHECK(g7.message.find("Centennial-100-CTest-Milestone:OK") != std::string::npos);

    const auto g7_json =
        runtime::execute_slash_command("/release-gate v7 json", rid, vs, wmgr, rt);
    CHECK(g7_json.handled);
    CHECK(g7_json.message.find("\"gate_version\":7") != std::string::npos);
    CHECK(g7_json.message.find("\"passed\":36") != std::string::npos);
    CHECK(g7_json.message.find("\"total\":36") != std::string::npos);
    CHECK(g7_json.message.find("\"ctest_suites\":100") != std::string::npos);
    CHECK(g7_json.message.find("\"pq_stack\":\"ML-KEM-768+XMSS+PQDR\"") != std::string::npos);

    // Ensure v6 (32 pillars) remains 100% intact.
    const auto g6 = runtime::execute_slash_command("/release-gate v6", rid, vs, wmgr, rt);
    CHECK(g6.handled);
    CHECK(g6.message.find("32/32 pillars READY") != std::string::npos);

    // Sandboxed `/release-report v7` export & path traversal guard.
    const auto tmp = std::filesystem::temp_directory_path() / "pchat_m184_centennial_ws";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp, ec);
    rt.executor.set_workspace(tmp);

    const auto esc =
        runtime::execute_slash_command("/release-report v7 ../../escape.md", rid, vs, wmgr, rt);
    CHECK(esc.handled);
    CHECK(esc.message.find("escapes workspace sandbox") != std::string::npos);

    const auto exp =
        runtime::execute_slash_command("/release-report v7 reports/centennial_v7.md", rid, vs, wmgr, rt);
    CHECK(exp.handled);
    CHECK(exp.message.find("M184 Centennial Release Report v7") != std::string::npos);
    CHECK(exp.message.find("36/36 READY") != std::string::npos);
    CHECK(std::filesystem::exists(tmp / "reports/centennial_v7.md"));
    std::filesystem::remove_all(tmp, ec);

    // `/doctor` Centennial telemetry.
    const std::string doc = rt.serialize_doctor_json(vs);
    CHECK(doc.find("\"release_gate_v7_passed\":36") != std::string::npos);
    CHECK(doc.find("\"release_gate_v7_total\":36") != std::string::npos);
    CHECK(doc.find("\"chaos_federation_runs\":2") != std::string::npos);
  }

  // 3. Native C ABI `pchat_ios_release_gate_v7_json` & Inspector Tab 3 wiring.
  {
    pchat_ios_init();
    const std::string abi = pchat_ios_release_gate_v7_json();
    CHECK(abi.find("\"gate_version\":7") != std::string::npos);
    CHECK(abi.find("\"passed\":36") != std::string::npos);
    CHECK(abi.find("\"ctest_suites\":100") != std::string::npos);
    CHECK(abi.find("\"verdict\":\"READY\"") != std::string::npos);
    const std::string tab3 = pchat_ios_inspector_tab_text(3);
    CHECK(tab3.find("Release Gate v7 (M184 Centennial, 100 CTests, 36-Pillar)") != std::string::npos);
  }

  return 0;
}
