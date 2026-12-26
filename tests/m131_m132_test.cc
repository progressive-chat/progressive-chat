// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 131 + Milestone 132 (74th Headless C++26 CTest Suite):
//   * M131: Deterministic Chaos & Crash-Recovery Harness (`/chaos-test [json]`, 8 scenarios:
//           Matrix Sync truncation/fallback, IRCv3 malformed tags, XMPP/OMEMO 2 tamper/replay/SCE,
//           STUN/SRTP chaos, Ecosystem IPC auth/nonce replay, PWF1 WAL mid-frame power-loss
//           recovery `recover_truncated_tail()`, Push PPW1 + Outbox crash recovery, AI 429/503
//           failover) + `/wal recover` + C ABI `pchat_ios_chaos_report_json`
//   * M132: 16-Pillar Release Readiness Gate v2 (`/release-gate v2 [json]`, extending M120's 12
//           pillars with Live PTY/STUN/SRTP, OMEMO 2/Sliding Sync, DAG/Broker/Skia & Push/WAL/Chaos
//           + Benchmark Baseline Diff), Sandboxed Markdown Exporter (`/release-report v2 <path>`),
//           `/doctor` telemetry, `/` autocomplete, and C ABI `pchat_ios_release_gate_v2_json`
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m131_m132;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.store.vault;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  const std::filesystem::path ws =
      std::filesystem::temp_directory_path() / "pchat_m131_m132_ws";
  std::error_code ec;
  std::filesystem::remove_all(ws, ec);
  std::filesystem::create_directories(ws, ec);

  // -------------------------------------------------------------------------
  // 1. M131 (Part A): Direct PWF1 WAL & Persistent Outbox Mid-Frame Crash Recovery
  // -------------------------------------------------------------------------
  {
    const auto wal_path = ws / "crash_timeline.pwf1";
    store::wal::timeline_wal w;
    PCHAT_EXPECT(w.open(wal_path, "m131-wal-key"));
    for (int i = 1; i <= 3; ++i) {
      core::timeline_event ev;
      ev.id = core::event_id{"$ev-" + std::to_string(i)};
      ev.room = core::room_id{"!hq:progressive.chat"};
      ev.sender = core::user_id{"@alice:progressive.chat"};
      ev.body = "Verified durable frame #" + std::to_string(i);
      ev.origin_server_ts = 1700000 + i;
      PCHAT_EXPECT(w.append_event(ev));
    }
    PCHAT_EXPECT(w.verify_integrity() && w.stats().live_records == 3u);

    // Append 23 corrupted/partial bytes simulating power-loss mid-frame
    {
      std::ofstream ofs(wal_path, std::ios::binary | std::ios::app);
      static constexpr std::array<char, 23> kPartial = {'P', 'W', 'F', '1', 0, 0, 0, 0, 0, 0, 0, 4,
                                                        1,   0,   0,   1,   0, 9, 8, 7, 6, 5, 4};
      ofs.write(kPartial.data(), static_cast<std::streamsize>(kPartial.size()));
    }
    PCHAT_EXPECT(!w.verify_integrity());

    const auto rr = w.recover_truncated_tail();
    PCHAT_EXPECT(rr.recovered && rr.verified_ok && rr.truncated_bytes == 23u &&
                 rr.valid_frames == 3u && rr.live_records == 3u);
    PCHAT_EXPECT(w.verify_integrity());

    // Reopen from disk to prove on-disk WAL is completely clean and durable
    store::wal::timeline_wal w2;
    PCHAT_EXPECT(w2.open(wal_path, "m131-wal-key"));
    PCHAT_EXPECT(w2.stats().verified_ok && w2.stats().live_records == 3u &&
                 w2.live_records()[2].body == "Verified durable frame #3");
  }

  {
    const auto obx_path = ws / "crash_outbox.pwf1";
    store::wal::wal_persistent_outbox ob;
    PCHAT_EXPECT(ob.open(obx_path, "m131-obx-key"));
    PCHAT_EXPECT(ob.enqueue("txn-a", "!hq:ex", "Durable offline A", 101));
    PCHAT_EXPECT(ob.enqueue("txn-b", "!hq:ex", "Durable offline B", 102));
    PCHAT_EXPECT(ob.mark_sent("txn-a"));
    {
      std::ofstream ofs(obx_path, std::ios::binary | std::ios::app);
      const char tail[11] = {'P', 'W', 'F', '1', 1, 2, 3, 4, 5, 6, 7};
      ofs.write(tail, 11);
    }
    const auto rr = ob.recover_truncated_tail();
    PCHAT_EXPECT(rr.recovered && rr.verified_ok && rr.truncated_bytes == 11u);
    PCHAT_EXPECT(ob.pending_count() == 1u && ob.pending()[0].txn_id == "txn-b");
  }

  // -------------------------------------------------------------------------
  // 2. M131 (Part B): Deterministic 8-Scenario Chaos Harness & /wal recover
  // -------------------------------------------------------------------------
  core::chat_store store;
  const core::room_id rid{"!hq:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.protocol = core::protocol_kind::matrix;
    rs.name = "Progressive HQ";
    rs.encryption = core::encryption_state::verified;
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }

  wm::workspace_manager wm_mgr;
  wm_mgr.apply_chat_preset(rid.value);
  runtime::runtime_state rt;
  rt.executor.set_workspace(ws);
  rt.ensure_e2ee_identity();
  rt.ensure_cordis_defaults();
  runtime::live_worker worker;

  const auto ch = runtime::handle_slash_command("/chaos-test", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(ch.handled &&
               ch.message.find("Chaos & Crash-Recovery Harness (M131): 8/8 scenarios RESILIENT") !=
                   std::string::npos);
  PCHAT_EXPECT(ch.message.find("WAL-Crash-Truncate:OK") != std::string::npos);
  PCHAT_EXPECT(ch.message.find("XMPP-OMEMO2-Tamper:OK") != std::string::npos);
  PCHAT_EXPECT(ch.message.find("STUN-SRTP-Chaos:OK") != std::string::npos);
  PCHAT_EXPECT(ch.message.find("AI-429-503-Failover:OK") != std::string::npos);

  const auto ch_json =
      runtime::handle_slash_command("/chaos-test json", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(ch_json.handled &&
               ch_json.message.find("\"milestone\":131") != std::string::npos &&
               ch_json.message.find("\"passed\":8") != std::string::npos &&
               ch_json.message.find("\"verdict\":\"RESILIENT\"") != std::string::npos);

  // /wal recover slash command on corrupted runtime WAL
  PCHAT_EXPECT(runtime::handle_slash_command("/wal open rt_crash.pwf1 k131", rid, store, rt, worker,
                                             &wm_mgr)
                   .message.find("open OK") != std::string::npos);
  PCHAT_EXPECT(
      runtime::handle_slash_command("/wal append Survive crash", rid, store, rt, worker, &wm_mgr)
          .message.find("append OK") != std::string::npos);
  {
    std::ofstream ofs(ws / "rt_crash.pwf1", std::ios::binary | std::ios::app);
    const char corrupt[9] = {'X', 'Y', 'Z', 1, 2, 3, 4, 5, 6};
    ofs.write(corrupt, 9);
  }
  const auto wrec = runtime::handle_slash_command("/wal recover", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(wrec.handled && wrec.message.find("CLEAN") != std::string::npos &&
               wrec.message.find("truncated_bytes=9") != std::string::npos &&
               wrec.message.find("live=1") != std::string::npos);

  // -------------------------------------------------------------------------
  // 3. M132: 16-Pillar Release Readiness Gate v2 + Benchmark Baseline Diff + Report v2
  // -------------------------------------------------------------------------
  const auto rg2 =
      runtime::handle_slash_command("/release-gate v2", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(rg2.handled &&
               rg2.message.find("Release Gate v2 (M132): 16/16 pillars READY") !=
                   std::string::npos);
  PCHAT_EXPECT(rg2.message.find("Live-PTY-STUN-SRTP:OK") != std::string::npos);
  PCHAT_EXPECT(rg2.message.find("OMEMO2-SlidingSync:OK") != std::string::npos);
  PCHAT_EXPECT(rg2.message.find("DAG-Broker-Skia:OK") != std::string::npos);
  PCHAT_EXPECT(rg2.message.find("Push-WAL-Chaos:OK") != std::string::npos);

  const auto rg2_json =
      runtime::handle_slash_command("/release-gate v2 json", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(rg2_json.handled &&
               rg2_json.message.find("\"milestone\":132") != std::string::npos &&
               rg2_json.message.find("\"gate_version\":2") != std::string::npos &&
               rg2_json.message.find("\"passed\":16") != std::string::npos &&
               rg2_json.message.find("\"total\":16") != std::string::npos &&
               rg2_json.message.find("\"benchmark_baseline_diff\":") != std::string::npos &&
               rg2_json.message.find("\"verdict\":\"READY\"") != std::string::npos);

  const auto rr2 = runtime::handle_slash_command(
      "/release-report v2 reports/m132_release_v2.md", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(rr2.handled &&
               rr2.message.find("Exported M132 Release Readiness Report v2") != std::string::npos);
  PCHAT_EXPECT(std::filesystem::exists(ws / "reports" / "m132_release_v2.md", ec));
  {
    std::ifstream ifs(ws / "reports" / "m132_release_v2.md");
    std::string md((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    PCHAT_EXPECT(md.find("# Progressive Chat -- Milestone 132 Release Readiness Report (16-Pillar Gate v2)") !=
                 std::string::npos);
    PCHAT_EXPECT(md.find("## 16-Pillar Release Gate v2") != std::string::npos);
    PCHAT_EXPECT(md.find("Chaos Harness (M131)") != std::string::npos);
  }
  // Sandbox escape must remain blocked for v2 report too
  PCHAT_EXPECT(runtime::handle_slash_command("/release-report v2 ../../escape.md", rid, store, rt,
                                             worker, &wm_mgr)
                   .message.find("escapes workspace sandbox") != std::string::npos);

  // /doctor telemetry, `/` autocomplete & Native C ABI
  const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
  PCHAT_EXPECT(doc.find("\"chaos_passed\":8") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"chaos_total\":8") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"chaos_verdict\":\"RESILIENT\"") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"release_gate_v2_passed\":16") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"release_gate_v2_total\":16") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"release_gate_v2_verdict\":\"READY\"") != std::string::npos);

  const auto ac = core::autocomplete::complete_composer_input("/chao", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac.items.empty() && ac.items.front().insert_text == "/chaos-test");

  pchat_ios_engine_init();
  const std::string ios_ch = pchat_ios_chaos_report_json();
  PCHAT_EXPECT(ios_ch.find("\"milestone\":131") != std::string::npos &&
               ios_ch.find("\"passed\":8") != std::string::npos &&
               ios_ch.find("\"verdict\":\"RESILIENT\"") != std::string::npos);
  const std::string ios_rg2 = pchat_ios_release_gate_v2_json();
  PCHAT_EXPECT(ios_rg2.find("\"milestone\":132") != std::string::npos &&
               ios_rg2.find("\"passed\":16") != std::string::npos &&
               ios_rg2.find("\"verdict\":\"READY\"") != std::string::npos);
  const std::string tab3 = pchat_ios_inspector_tab_text(3);
  PCHAT_EXPECT(tab3.find("Release Gate v2 (M132, 16-Pillar):") != std::string::npos &&
               tab3.find("Chaos Harness (M131):") != std::string::npos);

  std::filesystem::remove_all(ws, ec);
  worker.stop();
  return pchat::test::finish("m131_m132");
}
