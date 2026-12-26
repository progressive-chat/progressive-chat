// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 119 + Milestone 120 (68th Headless C++26 CTest Suite):
//   * M119: End-to-End Multi-Protocol + Multi-Agent Integration Scenario Suite unifying
//           Matrix + IRCv3 + XMPP -> Bridge Relay -> MLS RFC 9420 + Megolm -> Binary WAL +
//           Trigram FTS -> Agent Playbook + Cordis `/apply-patch` + `/rewind` -> Voyage Rich
//           Canvas + Interactive Quasi-WM + 4-Index Quick-Switcher -> Live OS Local IPC +
//           MatrixRTC/Jingle A/V + VT100 Terminal Mux -> Workspace Health Score
//   * M120: 12-Pillar Release Readiness Gate (`/release-gate [json]` with benchmark regression
//           budget) + Sandboxed Markdown Release Readiness Report Exporter (`/release-report`),
//           `/doctor` telemetry, `/` autocomplete, and Native C ABI (`pchat_ios_release_gate_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m119_m120;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.agent.harness;
import pchat.wm.layout;
import pchat.wm.ecosystem;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // 1. M119: End-to-End Multi-Protocol + Multi-Agent Scenario Setup
  const std::filesystem::path ws =
      std::filesystem::temp_directory_path() / "pchat_m119_m120_e2e_ws";
  std::error_code ec;
  std::filesystem::remove_all(ws, ec);
  std::filesystem::create_directories(ws / "src", ec);
  {
    std::ofstream ofs(ws / "src" / "app.cc", std::ios::binary | std::ios::trunc);
    ofs << "// SPDX-License-Identifier: AGPL-3.0-only\n"
           "export module demo.app;\n"
           "export int release_version() { return 119; }\n";
  }

  core::chat_store store;
  auto add_room = [&](std::string id, core::protocol_kind proto, std::string name,
                      std::uint32_t unread, std::uint32_t mentions) {
    core::room_summary rs;
    rs.id = core::room_id{id};
    rs.protocol = proto;
    rs.name = std::move(name);
    rs.unread_count = unread;
    rs.highlight_count = mentions;
    if (proto == core::protocol_kind::matrix || proto == core::protocol_kind::xmpp)
      rs.encryption = core::encryption_state::verified;
    store.rooms.push_back(std::move(rs));
  };
  const core::room_id matrix_rid{"!hq:progressive.chat"};
  const core::room_id irc_rid{"irc:#cpp-dev"};
  const core::room_id xmpp_rid{"xmpp:ops@conference.progressive.chat"};
  const core::room_id agent_rid{"agent:pchat-core"};
  add_room(matrix_rid.value, core::protocol_kind::matrix, "Progressive HQ", 2, 1);
  add_room(irc_rid.value, core::protocol_kind::irc, "#cpp-dev", 1, 0);
  add_room(xmpp_rid.value, core::protocol_kind::xmpp, "Ops MUC", 0, 0);
  add_room(agent_rid.value, core::protocol_kind::agent, "Agent Workspace", 0, 0);
  store.active_room = matrix_rid;

  wm::workspace_manager wm_mgr;
  wm_mgr.apply_chat_agent_radio_preset(matrix_rid.value, agent_rid.value);
  runtime::runtime_state rt;
  rt.executor.set_workspace(ws);
  rt.ensure_e2ee_identity();
  rt.ensure_cordis_defaults();
  runtime::live_worker worker;

  // Stage A: Multi-Protocol Bridge Relay + Cross-Account Inbox
  const auto r_add = runtime::handle_slash_command(
      "/relay add !hq:progressive.chat irc:#cpp-dev [bridge]", matrix_rid, store, rt, worker,
      &wm_mgr);
  PCHAT_EXPECT(r_add.handled && r_add.message.find("Added cross-protocol relay") != std::string::npos);
  const auto r_bh =
      runtime::handle_slash_command("/bridge-health", matrix_rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(r_bh.handled && r_bh.message.find("HEALTHY") != std::string::npos);
  const auto r_inb =
      runtime::handle_slash_command("/inbox", matrix_rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(r_inb.handled && r_inb.message.find("unread=3") != std::string::npos);

  // Stage B: MLS RFC 9420 Group E2EE + Megolm Rotation Policy
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/mls init !hq:progressive.chat", matrix_rid, store, rt, worker, &wm_mgr)
                   .handled);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/mls add @bob:progressive.chat", matrix_rid, store, rt, worker, &wm_mgr)
                   .handled);
  const auto mls_c =
      runtime::handle_slash_command("/mls commit", matrix_rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(mls_c.handled && mls_c.message.find("epoch=1, members=2") != std::string::npos);
  const auto mls_e = runtime::handle_slash_command(
      "/mls encrypt E2E Milestone 120", matrix_rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(mls_e.handled && mls_e.message.find("VERIFIED") != std::string::npos);

  // Stage C: Binary WAL Storage + Trigram FTS + Compaction
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/wal open e2e_history.pwf1 m120-key", matrix_rid, store, rt, worker, &wm_mgr)
                   .handled);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/wal append Matrix IRC XMPP unified milestone120 payload", matrix_rid, store,
                   rt, worker, &wm_mgr)
                   .handled);
  const auto w_q = runtime::handle_slash_command(
      "/wal search milestone120", matrix_rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(w_q.handled && w_q.message.find("1 hit(s)") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/wal verify", matrix_rid, store, rt, worker, &wm_mgr)
                   .message.find("CLEAN") != std::string::npos);

  // Stage D: Code Index + Atomic Cordis-Guarded /apply-patch + /rewind Rollback + Playbook
  const auto idx_res =
      runtime::handle_slash_command("/index build", agent_rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(idx_res.handled && rt.code_index.symbols.size() >= 1u);
  const auto ap_hitl = runtime::handle_slash_command(
      "/apply-patch src/app.cc return 119;|return 120;", agent_rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(ap_hitl.handled &&
               ap_hitl.message.find("requires confirmation") != std::string::npos);
  rt.agent_cfg.approvals = agent::approval_policy::auto_workspace_ask_network;
  const auto ap_res = runtime::handle_slash_command(
      "/apply-patch src/app.cc return 119;|return 120;", agent_rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(ap_res.handled && ap_res.message.find("Applied atomic patch") != std::string::npos);
  {
    std::ifstream ifs(ws / "src" / "app.cc");
    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    PCHAT_EXPECT(content.find("return 120;") != std::string::npos);
  }
  PCHAT_EXPECT(rt.patch_history.size() == 1u);
  if (!rt.patch_history.empty()) {
    const auto rw_res = runtime::handle_slash_command(
        "/rewind " + rt.patch_history.front().snapshot_id, agent_rid, store, rt, worker, &wm_mgr);
    PCHAT_EXPECT(rw_res.handled);
  }
  {
    std::ifstream ifs(ws / "src" / "app.cc");
    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    PCHAT_EXPECT(content.find("return 119;") != std::string::npos);
  }

  // Stage E: Voyage Rich Canvas + 4-Index Quick-Switcher + Live Local IPC + Call + VT100 Mux
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/canvas palette nord", agent_rid, store, rt, worker, &wm_mgr)
                   .message.find("Nord") != std::string::npos);
  const auto qs_res = runtime::handle_slash_command(
      "/quick-switch release", agent_rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(qs_res.handled &&
               qs_res.message.find("Quick-Switcher (M120") == std::string::npos &&
               qs_res.message.find("Quick-Switcher (M112, 4 indexes)") != std::string::npos);

  const std::string ep =
      (std::filesystem::temp_directory_path() / "pchat_m119_e2e.sock").string();
  PCHAT_EXPECT(runtime::handle_slash_command("/ipc start " + ep, agent_rid, store, rt, worker, &wm_mgr)
                   .message.find("listening on") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/ipc ping", agent_rid, store, rt, worker, &wm_mgr)
                   .message.find("PONG") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/ipc stop", agent_rid, store, rt, worker, &wm_mgr)
                   .handled);

  PCHAT_EXPECT(runtime::handle_slash_command("/call offer video", matrix_rid, store, rt, worker, &wm_mgr)
                   .message.find("MatrixRTC/SDP offer created") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/call answer", matrix_rid, store, rt, worker, &wm_mgr)
                   .message.find("phase=Connected") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/term new rel local", agent_rid, store, rt, worker, &wm_mgr)
                   .message.find("Created VT100 terminal session 'rel'") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/term send echo M120", agent_rid, store, rt, worker, &wm_mgr)
                   .handled);

  // Stage F: M120 12-Pillar /release-gate + Sandboxed /release-report Markdown Exporter
  const auto rg =
      runtime::handle_slash_command("/release-gate", matrix_rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(rg.handled &&
               rg.message.find("Release Gate (M120): 12/12 pillars READY") != std::string::npos);
  PCHAT_EXPECT(rg.message.find("Crypto/Megolm:OK") != std::string::npos);
  PCHAT_EXPECT(rg.message.find("MLS-RFC9420:OK") != std::string::npos);
  PCHAT_EXPECT(rg.message.find("Binary-WAL-FTS:OK") != std::string::npos);
  PCHAT_EXPECT(rg.message.find("8-Parser-Fuzz:OK") != std::string::npos);
  PCHAT_EXPECT(rg.message.find("RTC-Jingle:OK") != std::string::npos);
  PCHAT_EXPECT(rg.message.find("VT100-Bench:OK") != std::string::npos);

  const auto rg_json =
      runtime::handle_slash_command("/release-gate json", matrix_rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(rg_json.handled &&
               rg_json.message.find("\"milestone\":120") != std::string::npos &&
               rg_json.message.find("\"passed\":12") != std::string::npos &&
               rg_json.message.find("\"verdict\":\"READY\"") != std::string::npos);

  const auto rr = runtime::handle_slash_command(
      "/release-report reports/m120_release.md", matrix_rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(rr.handled &&
               rr.message.find("Exported M120 Release Readiness Report") != std::string::npos);
  PCHAT_EXPECT(std::filesystem::exists(ws / "reports" / "m120_release.md", ec));
  {
    std::ifstream ifs(ws / "reports" / "m120_release.md");
    std::string md((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    PCHAT_EXPECT(md.find("# Progressive Chat -- Milestone 120 Release Readiness Report") !=
                 std::string::npos);
    PCHAT_EXPECT(md.find("## 12-Pillar Release Gate") != std::string::npos);
    PCHAT_EXPECT(md.find("**READY**") != std::string::npos);
  }
  // Sandbox escape must be blocked
  const auto rr_esc = runtime::handle_slash_command(
      "/release-report ../../escape.md", matrix_rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(rr_esc.handled && rr_esc.message.find("escapes workspace sandbox") != std::string::npos);

  // /doctor telemetry, `/` autocomplete & Native C ABI
  const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
  PCHAT_EXPECT(doc.find("\"release_gate_passed\":12") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"release_gate_total\":12") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"release_gate_verdict\":\"READY\"") != std::string::npos);

  const auto ac_rg = core::autocomplete::complete_composer_input("/release-g", store, &matrix_rid, {}, 8);
  PCHAT_EXPECT(!ac_rg.items.empty() && ac_rg.items.front().insert_text == "/release-gate");
  const auto ac_rr = core::autocomplete::complete_composer_input("/release-r", store, &matrix_rid, {}, 8);
  PCHAT_EXPECT(!ac_rr.items.empty() && ac_rr.items.front().insert_text == "/release-report");

  pchat_ios_engine_init();
  const std::string ios_rg = pchat_ios_release_gate_json();
  PCHAT_EXPECT(ios_rg.find("\"milestone\":120") != std::string::npos &&
               ios_rg.find("\"passed\":12") != std::string::npos &&
               ios_rg.find("\"verdict\":\"READY\"") != std::string::npos);

  std::filesystem::remove_all(ws, ec);
  worker.stop();
  return pchat::test::finish("m119_m120");
}
