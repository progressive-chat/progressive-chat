// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 107 + Milestone 108 (62nd Headless C++26 CTest Suite):
//   * M107: MSC3440 Sandboxed Thread Markdown Export (`/thread-export` with bidi sanitization),
//           Batch Mark-All-Read (`/mark-all-read [scope]`), and Cross-Protocol Bridge Health
//           Inspector (`/bridge-health` with IDLE/HEALTHY/DEGRADED orphan detection)
//   * M108: Pre-Send Agentic Context Budget & Compaction Simulator (`/context-plan`),
//           Atomic Patch Rollback History (`/patch-history` linked to pre-apply snapshots),
//           `/doctor`, `/` autocomplete, and Native C ABI (`pchat_ios_bridge_health_json`,
//           `pchat_ios_patch_history_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m107_m108;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.agent.harness;
import pchat.agent.executor;
import pchat.agent.workspace;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  const std::filesystem::path tmp_ws =
      std::filesystem::temp_directory_path() / "pchat_m107_m108_ws";
  std::error_code ec;
  std::filesystem::remove_all(tmp_ws, ec);
  std::filesystem::create_directories(tmp_ws, ec);
  {
    std::ofstream f(tmp_ws / "AGENTS.md", std::ios::binary);
    f << "# Project Rules\nUse pure C++26 modules and AGPL-3.0-only everywhere.\n";
  }
  {
    std::ofstream f(tmp_ws / "mod.cc", std::ios::binary);
    f << "int x = 1;\n";
  }

  core::chat_store store;
  const core::room_id rid_mx{"!th107:ex"};
  const core::room_id rid_irc{"#irc107:net"};
  {
    core::room_summary rs1;
    rs1.id = rid_mx;
    rs1.account = core::account_id{"personal"};
    rs1.protocol = core::protocol_kind::matrix;
    rs1.name = "Thread Room";
    rs1.unread_count = 4;
    rs1.highlight_count = 2;
    rs1.context_limit_tokens = 1000;
    store.rooms.push_back(std::move(rs1));

    core::room_summary rs2;
    rs2.id = rid_irc;
    rs2.account = core::account_id{"work"};
    rs2.protocol = core::protocol_kind::irc;
    rs2.name = "#irc107";
    rs2.unread_count = 6;
    rs2.highlight_count = 1;
    store.rooms.push_back(std::move(rs2));
    store.active_room = rid_mx;

    core::timeline_event root_ev;
    root_ev.id = core::event_id{"$root1"};
    root_ev.room = rid_mx;
    root_ev.sender = core::user_id{"@anton:ex"};
    root_ev.sender_display_name = "Anton";
    root_ev.body = "Design review thread root";
    store.append_event(std::move(root_ev));

    core::timeline_event rep1;
    rep1.id = core::event_id{"$rep1"};
    rep1.room = rid_mx;
    rep1.sender = core::user_id{"@bob:ex"};
    rep1.sender_display_name = "Bob";
    rep1.thread_root = core::thread_id{"$root1"};
    rep1.body = "Looks solid!";
    store.append_event(std::move(rep1));

    core::timeline_event rep2;
    rep2.id = core::event_id{"$rep2"};
    rep2.room = rid_mx;
    rep2.sender = core::user_id{"@eve:ex"};
    rep2.sender_display_name = "Eve";
    rep2.thread_root = core::thread_id{"$root1"};
    rep2.body = std::string("Safe ") + "\xE2\x80\xAE" + "file.txt";
    store.append_event(std::move(rep2));
  }

  runtime::runtime_state rt;
  rt.executor.set_workspace(tmp_ws);
  runtime::live_worker worker;

  // 1. M107: MSC3440 Sandboxed Thread Markdown Export (/thread-export)
  const auto te_bad = runtime::handle_slash_command(
      "/thread-export $root1 ../escape.md", rid_mx, store, rt, worker);
  PCHAT_EXPECT(te_bad.handled &&
               te_bad.message.find("escapes workspace sandbox") != std::string::npos);

  const auto te_miss = runtime::handle_slash_command(
      "/thread-export $missing exports/t.md", rid_mx, store, rt, worker);
  PCHAT_EXPECT(te_miss.handled &&
               te_miss.message.find("Thread not found in active room") != std::string::npos);

  const auto te_ok = runtime::handle_slash_command(
      "/thread-export $root1 exports/thread107.md", rid_mx, store, rt, worker);
  PCHAT_EXPECT(te_ok.handled &&
               te_ok.message.find("Exported thread $root1 (3 message(s),") != std::string::npos);
  const std::filesystem::path th_path = tmp_ws / "exports" / "thread107.md";
  PCHAT_EXPECT(std::filesystem::exists(th_path));
  {
    std::ifstream ifs(th_path, std::ios::binary);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    const std::string md = oss.str();
    PCHAT_EXPECT(md.find("# Thread Export: Thread Room ($root1)") != std::string::npos);
    PCHAT_EXPECT(md.find("Design review thread root") != std::string::npos);
    PCHAT_EXPECT(md.find("Looks solid!") != std::string::npos);
    PCHAT_EXPECT(md.find("\xE2\x80\xAE") == std::string::npos);
  }

  // 2. M107: Batch Mark-All-Read (/mark-all-read)
  const auto mar_irc =
      runtime::handle_slash_command("/mark-all-read irc", rid_mx, store, rt, worker);
  PCHAT_EXPECT(mar_irc.handled &&
               mar_irc.message.find("Marked 1 room(s) read (cleared 6 unread, 1 mentions") !=
                   std::string::npos);
  PCHAT_EXPECT(store.find_room(rid_irc.value)->unread_count == 0u);
  PCHAT_EXPECT(store.find_room(rid_mx.value)->unread_count == 4u);

  const auto mar_all =
      runtime::handle_slash_command("/mark-all-read all", rid_mx, store, rt, worker);
  PCHAT_EXPECT(mar_all.handled &&
               mar_all.message.find("Marked 1 room(s) read (cleared 4 unread, 2 mentions") !=
                   std::string::npos);
  const auto inb_zero = runtime::handle_slash_command("/inbox", rid_mx, store, rt, worker);
  PCHAT_EXPECT(inb_zero.handled &&
               inb_zero.message.find("all caught up (0 unread") != std::string::npos);

  // 3. M107: Cross-Protocol Bridge Health Inspector (/bridge-health)
  const auto bh_idle = runtime::handle_slash_command("/bridge-health", rid_mx, store, rt, worker);
  PCHAT_EXPECT(bh_idle.handled &&
               bh_idle.message.find("Bridge Health [IDLE]: rules=0 (orphans=0)") !=
                   std::string::npos);

  (void)runtime::handle_slash_command("/relay add !th107:ex #irc107:net [b]", rid_mx, store, rt,
                                      worker);
  const auto bh_ok = runtime::handle_slash_command("/bridge-health", rid_mx, store, rt, worker);
  PCHAT_EXPECT(bh_ok.handled &&
               bh_ok.message.find("Bridge Health [HEALTHY]: rules=1 (orphans=0)") !=
                   std::string::npos);

  (void)runtime::handle_slash_command("/relay add !th107:ex !ghost:missing [b]", rid_mx, store, rt,
                                      worker);
  const auto bh_deg = runtime::handle_slash_command("/bridge-health", rid_mx, store, rt, worker);
  PCHAT_EXPECT(bh_deg.handled &&
               bh_deg.message.find("Bridge Health [DEGRADED]: rules=2 (orphans=1)") !=
                   std::string::npos);

  // 4. M108: Pre-Send Agentic Context Budget & Compaction Simulator (/context-plan)
  (void)runtime::handle_slash_command("/rules reload", rid_mx, store, rt, worker);
  (void)runtime::handle_slash_command("/memory save p1 Use pure C++26 modules", rid_mx, store, rt,
                                      worker);
  (void)runtime::handle_slash_command("/memory pin p1", rid_mx, store, rt, worker);
  (void)runtime::handle_slash_command("/compact-policy threshold 50", rid_mx, store, rt, worker);

  const auto cp_small =
      runtime::handle_slash_command("/context-plan Short prompt", rid_mx, store, rt, worker);
  PCHAT_EXPECT(cp_small.handled &&
               cp_small.message.find("limit=1000]") != std::string::npos &&
               cp_small.message.find("compact=NO") != std::string::npos &&
               cp_small.message.find("est_cost=$") != std::string::npos);

  const std::string big_prompt(2400, 'A');
  const auto cp_big = runtime::handle_slash_command(
      "/context-plan " + big_prompt, rid_mx, store, rt, worker);
  PCHAT_EXPECT(cp_big.handled && cp_big.message.find("compact=YES") != std::string::npos);

  // 5. M108: Atomic Patch Rollback History (/patch-history)
  const auto ph0 = runtime::handle_slash_command("/patch-history", rid_mx, store, rt, worker);
  PCHAT_EXPECT(ph0.handled && ph0.message.find("0 patches applied") != std::string::npos);

  rt.agent_cfg.approvals = agent::approval_policy::auto_workspace_ask_network;
  const auto p1 =
      runtime::handle_slash_command("/apply-patch mod.cc 1|2", rid_mx, store, rt, worker);
  const auto p2 =
      runtime::handle_slash_command("/apply-patch mod.cc 2|3", rid_mx, store, rt, worker);
  PCHAT_EXPECT(p1.handled && p1.message.find("Applied atomic patch") != std::string::npos);
  PCHAT_EXPECT(p2.handled && p2.message.find("Applied atomic patch") != std::string::npos);

  const auto ph2 = runtime::handle_slash_command("/patch-history", rid_mx, store, rt, worker);
  PCHAT_EXPECT(ph2.handled &&
               ph2.message.find("Patch Rollback History (2):") != std::string::npos &&
               ph2.message.find("#1 mod.cc (rewind: /rewind ") != std::string::npos &&
               ph2.message.find("#2 mod.cc (rewind: /rewind ") != std::string::npos);

  // 6. M108: /doctor telemetry, `/` autocomplete & Native C ABI
  const std::string doc = rt.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc.find("\"bridge_status\":\"DEGRADED\"") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"bridge_orphans\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"patch_history_count\":2") != std::string::npos);

  const auto ac_te = core::autocomplete::complete_composer_input("/thread-e", store, &rid_mx, {}, 8);
  PCHAT_EXPECT(!ac_te.items.empty() && ac_te.items.front().insert_text == "/thread-export");
  const auto ac_mr = core::autocomplete::complete_composer_input("/mark-all", store, &rid_mx, {}, 8);
  PCHAT_EXPECT(!ac_mr.items.empty() && ac_mr.items.front().insert_text == "/mark-all-read");
  const auto ac_bh = core::autocomplete::complete_composer_input("/bridge-h", store, &rid_mx, {}, 8);
  PCHAT_EXPECT(!ac_bh.items.empty() && ac_bh.items.front().insert_text == "/bridge-health");
  const auto ac_cp =
      core::autocomplete::complete_composer_input("/context-p", store, &rid_mx, {}, 8);
  PCHAT_EXPECT(!ac_cp.items.empty() && ac_cp.items.front().insert_text == "/context-plan");
  const auto ac_ph = core::autocomplete::complete_composer_input("/patch-h", store, &rid_mx, {}, 8);
  PCHAT_EXPECT(!ac_ph.items.empty() && ac_ph.items.front().insert_text == "/patch-history");

  pchat_ios_engine_init();
  const std::string bh_json = pchat_ios_bridge_health_json();
  PCHAT_EXPECT(bh_json.find("\"status\":\"IDLE\"") != std::string::npos &&
               bh_json.find("\"orphan_rules\":0") != std::string::npos);
  const std::string ph_json = pchat_ios_patch_history_json();
  PCHAT_EXPECT(ph_json == "[]");

  worker.stop();
  std::filesystem::remove_all(tmp_ws, ec);
  return pchat::test::finish("m107_m108");
}
