// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 179 + Milestone 180 (98th Headless C++26 CTest Suite):
//   * M179: Unified Multi-Protocol Parity Audit v2 (143 Specs: 90 Matrix MSCs + 25 IRCv3 + 28
//           XMPP XEPs + Full Post-Quantum KEM & Hybrid Signature Stack + CRDT ZK Sync + Memory KG)
//   * M180: 32-Pillar Release Readiness Gate v6 (`/release-gate v6 [json]`, sandboxed
//           `/release-report v6 <path.md>`, preserving v1..v5 gates 100% intact, `/doctor`,
//           Native 6-Tab Inspector & C ABI `pchat_ios_release_gate_v6_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m179_m180;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.proto.matrix.client;
import pchat.proto.irc.client;
import pchat.proto.xmpp.client;
import pchat.store.vault;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {

  // 1. Unified 143-Spec Parity Audit v2 check (preserving all legacy counters intact).
  {
    PCHAT_EXPECT(proto::matrix::total_implemented_msc_count() == 80u);
    PCHAT_EXPECT(proto::matrix::total_implemented_msc_count_v2() == 85u);
    PCHAT_EXPECT(proto::matrix::total_implemented_msc_count_v3() == 90u);
    PCHAT_EXPECT(proto::irc::kImplementedIrcV3Specs.size() == 25u);
    PCHAT_EXPECT(proto::xmpp::kImplementedXmppXeps.size() == 28u);
    PCHAT_EXPECT(proto::matrix::total_implemented_msc_count_v3() +
              proto::irc::kImplementedIrcV3Specs.size() +
              proto::xmpp::kImplementedXmppXeps.size() ==
          143u);
  }

  // 2. 32-Pillar Release Readiness Gate v6 (all 32 pillars READY, v1..v5 intact).
  {
    core::chat_store vs;
    wm::workspace_manager wmgr;
    runtime::runtime_state rt;
    runtime::live_worker worker;
    const core::room_id rid{"!gate6:progressive.chat"};

    const auto g6 = runtime::handle_slash_command("/release-gate v6", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(g6.handled);
    PCHAT_EXPECT(g6.message.find("32/32 pillars READY") != std::string::npos);
    PCHAT_EXPECT(g6.message.find("specs_v2=143") != std::string::npos);
    PCHAT_EXPECT(g6.message.find("mscs_v3=90") != std::string::npos);
    PCHAT_EXPECT(g6.message.find("PQ-XMSS-Ed25519-Sig:OK") != std::string::npos);
    PCHAT_EXPECT(g6.message.find("StateResV21-90MSC-BridgeV2:OK") != std::string::npos);
    PCHAT_EXPECT(g6.message.find("CRDT-ZK-AES256GCM:OK") != std::string::npos);
    PCHAT_EXPECT(g6.message.find("MemGraph-Replay-AdBlock-EQ:OK") != std::string::npos);

    const auto g6_json =
        runtime::handle_slash_command("/release-gate v6 json", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(g6_json.handled);
    PCHAT_EXPECT(g6_json.message.find("\"gate_version\":6") != std::string::npos);
    PCHAT_EXPECT(g6_json.message.find("\"passed\":32") != std::string::npos);
    PCHAT_EXPECT(g6_json.message.find("\"total\":32") != std::string::npos);
    PCHAT_EXPECT(g6_json.message.find("\"total_protocol_specs_v2\":143") != std::string::npos);
    PCHAT_EXPECT(g6_json.message.find("\"pq_hybrid_sig\":\"Ed25519+XMSS-SHAKE-128\"") != std::string::npos);

    // Ensure v5 (28 pillars) and v4 (24 pillars) stay 100% intact across gate evolution.
    const auto g5 = runtime::handle_slash_command("/release-gate v5", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(g5.handled);
    PCHAT_EXPECT(g5.message.find("28/28 pillars READY") != std::string::npos);
    const auto g4 = runtime::handle_slash_command("/release-gate v4", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(g4.handled);
    PCHAT_EXPECT(g4.message.find("24/24 pillars READY") != std::string::npos);
    const auto g3 = runtime::handle_slash_command("/release-gate v3", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(g3.handled);
    PCHAT_EXPECT(g3.message.find("20/20 pillars READY") != std::string::npos);
    const auto g2 = runtime::handle_slash_command("/release-gate v2", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(g2.handled);
    PCHAT_EXPECT(g2.message.find("16/16 pillars READY") != std::string::npos);
    const auto g1 = runtime::handle_slash_command("/release-gate", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(g1.handled);
    PCHAT_EXPECT(g1.message.find("12/12 pillars READY") != std::string::npos);

    // Sandboxed `/release-report v6` export + path-escape rejection.
    const auto tmp = std::filesystem::temp_directory_path() / "pchat_m180_gate6_ws";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp, ec);
    rt.executor.set_workspace(tmp);

    const auto esc = runtime::handle_slash_command("/release-report v6 ../escape.md", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(esc.handled);
    PCHAT_EXPECT(esc.message.find("escapes workspace sandbox") != std::string::npos);

    const auto exp =
        runtime::handle_slash_command("/release-report v6 reports/m180_v6.md", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(exp.handled);
    PCHAT_EXPECT(exp.message.find("M180 Release Readiness Report v6") != std::string::npos);
    PCHAT_EXPECT(exp.message.find("32/32 READY") != std::string::npos);
    PCHAT_EXPECT(std::filesystem::exists(tmp / "reports/m180_v6.md"));

    std::ifstream ifs(tmp / "reports/m180_v6.md");
    const std::string content((std::istreambuf_iterator<char>(ifs)),
                              std::istreambuf_iterator<char>());
    PCHAT_EXPECT(content.find("32-Pillar Gate v6") != std::string::npos);
    PCHAT_EXPECT(content.find("XMSS-SHAKE-128") != std::string::npos);
    std::filesystem::remove_all(tmp, ec);

    const std::string doc = rt.run_doctor_diagnostics(vs, &wmgr);
    PCHAT_EXPECT(doc.find("\"release_gate_v6_passed\":32") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"release_gate_v6_total\":32") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"parity_v2_total_protocol_specs\":143") != std::string::npos);
  }

  // 3. Native C ABI `pchat_ios_release_gate_v6_json` & Inspector Tab 3 wiring.
  {
    pchat_ios_engine_init();
    const std::string abi = pchat_ios_release_gate_v6_json();
    PCHAT_EXPECT(abi.find("\"gate_version\":6") != std::string::npos);
    PCHAT_EXPECT(abi.find("\"passed\":32") != std::string::npos);
    PCHAT_EXPECT(abi.find("\"verdict\":\"READY\"") != std::string::npos);
    const std::string tab3 = pchat_ios_inspector_tab_text(3);
    PCHAT_EXPECT(tab3.find("Release Gate v6 (M180, 32-Pillar + 143 Specs") != std::string::npos);
  }

  return pchat::test::finish("m179_m180");
}
