// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 103 + Milestone 104 (60th Headless C++26 CTest Suite):
//   * M103: Full Room Backup & Deduplicated Restore (`/room-backup` -> `/room-restore` with
//           sandbox enforcement), Cross-Account Priority Unread & Mentions Inbox (`/inbox`),
//           and Automatic Live Relay Sweep (`auto_relay_new_events` with anti-loop & idempotency)
//   * M104: Atomic Cordis-Guarded `/apply-patch` with automatic pre-apply workspace snapshot
//           and `/rewind` rollback, Unified 6-Pillar Workspace Health Score (`/workspace-health`),
//           `/doctor`, `/` autocomplete, and Native C ABI (`pchat_ios_workspace_health_json`,
//           `pchat_ios_inbox_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m103_m104;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.store.vault;
import pchat.proto.matrix.client;
import pchat.agent.harness;
import pchat.agent.executor;
import pchat.agent.workspace;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  const std::filesystem::path tmp_ws =
      std::filesystem::temp_directory_path() / "pchat_m103_m104_ws";
  std::error_code ec;
  std::filesystem::remove_all(tmp_ws, ec);
  std::filesystem::create_directories(tmp_ws, ec);
  {
    std::ofstream f(tmp_ws / "app.cc", std::ios::binary);
    f << "int version = 103;\n";
  }

  core::chat_store store;
  const core::room_id arch_rid{"!arch103:ex"};
  {
    core::room_summary rs;
    rs.id = arch_rid;
    rs.account = core::account_id{"personal"};
    rs.name = "Archive HQ";
    rs.canonical_alias = "#arch:ex";
    rs.protocol = core::protocol_kind::matrix;
    rs.encryption = core::encryption_state::verified;
    rs.members["@anton:ex"] = "Anton";
    rs.pinned_events.push_back(core::event_id{"$e1"});
    store.rooms.push_back(std::move(rs));
    store.active_room = arch_rid;

    core::timeline_event e1;
    e1.id = core::event_id{"$e1"};
    e1.room = arch_rid;
    e1.sender = core::user_id{"@anton:ex"};
    e1.sender_display_name = "Anton";
    e1.origin_server_ts = 1700000103001;
    e1.encrypted = true;
    e1.body = "First archived message";
    store.append_event(std::move(e1));

    core::timeline_event e2;
    e2.id = core::event_id{"$e2"};
    e2.room = arch_rid;
    e2.sender = core::user_id{"@bob:ex"};
    e2.sender_display_name = "Bob";
    e2.origin_server_ts = 1700000103002;
    e2.body = "Second archived message";
    store.append_event(std::move(e2));
  }

  runtime::runtime_state rt;
  rt.executor.set_workspace(tmp_ws);
  runtime::live_worker worker;

  // 1. M103: Room Backup -> Deduplicated Restore into fresh chat_store
  const auto bk_cmd =
      runtime::handle_slash_command("/room-backup backups/arch103.json", arch_rid, store, rt, worker);
  PCHAT_EXPECT(bk_cmd.handled &&
               bk_cmd.message.find("Exported room backup for 'Archive HQ'") != std::string::npos);

  core::chat_store restored_store;
  const auto rst_bad = runtime::handle_slash_command(
      "/room-restore ../escape.json", arch_rid, restored_store, rt, worker);
  PCHAT_EXPECT(rst_bad.handled &&
               rst_bad.message.find("escapes workspace sandbox") != std::string::npos);

  const auto rst_1 = runtime::handle_slash_command(
      "/room-restore backups/arch103.json", arch_rid, restored_store, rt, worker);
  PCHAT_EXPECT(rst_1.handled &&
               rst_1.message.find(
                   "Restored room 'Archive HQ' (!arch103:ex): 2 event(s) imported, 0 duplicate(s) skipped.") !=
                   std::string::npos);

  const auto *rest_rs = restored_store.find_room(arch_rid.value);
  PCHAT_EXPECT(rest_rs != nullptr);
  if (rest_rs) {
    PCHAT_EXPECT(rest_rs->canonical_alias == "#arch:ex");
    PCHAT_EXPECT(rest_rs->encryption == core::encryption_state::verified);
    PCHAT_EXPECT(rest_rs->members.contains("@anton:ex") && rest_rs->members.at("@anton:ex") == "Anton");
    PCHAT_EXPECT(rest_rs->pinned_events.size() == 1u && rest_rs->pinned_events[0].value == "$e1");
  }
  const auto *rest_tl = restored_store.timeline_of(arch_rid.value);
  PCHAT_EXPECT(rest_tl != nullptr && rest_tl->size() == 2u);

  // Re-importing the exact same backup must deduplicate all 2 events.
  const auto rst_2 = runtime::handle_slash_command(
      "/room-restore backups/arch103.json", arch_rid, restored_store, rt, worker);
  PCHAT_EXPECT(rst_2.handled &&
               rst_2.message.find("0 event(s) imported, 2 duplicate(s) skipped.") !=
                   std::string::npos);

  // 2. M103: Cross-Account Priority Inbox (/inbox)
  {
    core::room_summary r_irc;
    r_irc.id = core::room_id{"#ops:irc"};
    r_irc.account = core::account_id{"work"};
    r_irc.protocol = core::protocol_kind::irc;
    r_irc.name = "#ops";
    r_irc.unread_count = 5;
    r_irc.highlight_count = 0;
    store.rooms.push_back(std::move(r_irc));

    core::room_summary r_mx;
    r_mx.id = core::room_id{"!vip:ex"};
    r_mx.account = core::account_id{"personal"};
    r_mx.protocol = core::protocol_kind::matrix;
    r_mx.name = "VIP Room";
    r_mx.unread_count = 2;
    r_mx.highlight_count = 3;
    store.rooms.push_back(std::move(r_mx));

    core::room_summary r_xmpp;
    r_xmpp.id = core::room_id{"muc@xmpp.ex"};
    r_xmpp.account = core::account_id{"work"};
    r_xmpp.protocol = core::protocol_kind::xmpp;
    r_xmpp.name = "XMPP Lounge";
    r_xmpp.unread_count = 0;
    r_xmpp.highlight_count = 0;
    store.rooms.push_back(std::move(r_xmpp));
  }

  const auto inb_all = runtime::handle_slash_command("/inbox", arch_rid, store, rt, worker);
  PCHAT_EXPECT(inb_all.handled &&
               inb_all.message.find("Cross-Account Inbox (2 room(s), unread=7, mentions=3):") !=
                   std::string::npos);
  const auto pos_vip = inb_all.message.find("VIP Room");
  const auto pos_ops = inb_all.message.find("#ops");
  PCHAT_EXPECT(pos_vip != std::string::npos && pos_ops != std::string::npos && pos_vip < pos_ops);

  const auto inb_men =
      runtime::handle_slash_command("/inbox mentions", arch_rid, store, rt, worker);
  PCHAT_EXPECT(inb_men.handled &&
               inb_men.message.find("1 room(s), unread=2, mentions=3") != std::string::npos &&
               inb_men.message.find("VIP Room") != std::string::npos);

  const auto inb_work = runtime::handle_slash_command("/inbox work", arch_rid, store, rt, worker);
  PCHAT_EXPECT(inb_work.handled &&
               inb_work.message.find("1 room(s), unread=5, mentions=0") != std::string::npos &&
               inb_work.message.find("#ops") != std::string::npos);

  // 3. M103: Automatic Live Relay Sweep (auto_relay_new_events) with anti-loop & idempotency
  const core::room_id src103{"!src103:ex"};
  const core::room_id dst103{"!dst103:ex"};
  {
    core::room_summary s_rs;
    s_rs.id = src103;
    s_rs.name = "Src103";
    store.rooms.push_back(std::move(s_rs));
    core::room_summary d_rs;
    d_rs.id = dst103;
    d_rs.name = "Dst103";
    store.rooms.push_back(std::move(d_rs));
  }
  (void)runtime::handle_slash_command("/relay add !src103:ex !dst103:ex [auto]", arch_rid, store, rt,
                                      worker);
  {
    core::timeline_event in1;
    in1.id = core::event_id{"$in1"};
    in1.room = src103;
    in1.sender = core::user_id{"@alice:ex"};
    in1.body = "fresh update";
    in1.outgoing = false;
    store.append_event(std::move(in1));

    core::timeline_event in2;
    in2.id = core::event_id{"$in2"};
    in2.room = src103;
    in2.sender = core::user_id{"@bridge:ex"};
    in2.body = "[auto] echo loop";
    in2.outgoing = false;
    store.append_event(std::move(in2));
  }
  const std::size_t auto_n1 = rt.auto_relay_new_events(store, worker);
  PCHAT_EXPECT(auto_n1 == 1u);
  PCHAT_EXPECT(rt.relays.forwarded_count() == 1u && rt.relays.loop_blocked_count() == 1u);
  const auto *dst103_tl = store.timeline_of(dst103.value);
  PCHAT_EXPECT(dst103_tl != nullptr && dst103_tl->size() == 1u &&
               dst103_tl->front().body.find("[auto] fresh update") != std::string::npos);
  // Idempotency: second sweep must forward 0 duplicates.
  PCHAT_EXPECT(rt.auto_relay_new_events(store, worker) == 0u);

  // 4. M104: Atomic /apply-patch with Cordis mode check, auto-snapshot & /rewind rollback
  (void)runtime::handle_slash_command("/mode plan", arch_rid, store, rt, worker);
  const auto ap_deny =
      runtime::handle_slash_command("/apply-patch app.cc 103|104", arch_rid, store, rt, worker);
  PCHAT_EXPECT(ap_deny.handled &&
               ap_deny.message.find("denied by Cordis policy/mode (plan)") != std::string::npos);
  PCHAT_EXPECT(rt.tool_telemetry.total_blocks() == 1u);

  (void)runtime::handle_slash_command("/mode build", arch_rid, store, rt, worker);
  rt.agent_cfg.approvals = agent::approval_policy::auto_workspace_ask_network;
  const auto ap_ok =
      runtime::handle_slash_command("/apply-patch app.cc 103|104", arch_rid, store, rt, worker);
  PCHAT_EXPECT(ap_ok.handled &&
               ap_ok.message.find("Applied atomic patch to app.cc (pre-snapshot ") !=
                   std::string::npos &&
               ap_ok.message.find("for /rewind)") != std::string::npos);
  PCHAT_EXPECT(rt.snapshots.size() == 1u);
  {
    std::ifstream ifs(tmp_ws / "app.cc", std::ios::binary);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    PCHAT_EXPECT(oss.str().find("104") != std::string::npos);
  }
  const std::string snap_id = rt.snapshots.entries().front().id;
  const auto rw_cmd =
      runtime::handle_slash_command("/rewind " + snap_id, arch_rid, store, rt, worker);
  PCHAT_EXPECT(rw_cmd.handled &&
               rw_cmd.message.find("Rewound workspace to " + snap_id) != std::string::npos);
  {
    std::ifstream ifs(tmp_ws / "app.cc", std::ios::binary);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    PCHAT_EXPECT(oss.str().find("103") != std::string::npos);
  }

  // 5. M104: Unified 6-Pillar Workspace Health Score (/workspace-health), /doctor, autocomplete & C ABI
  const auto wh_before = rt.evaluate_workspace_health(store, arch_rid);
  const auto wh_cmd =
      runtime::handle_slash_command("/workspace-health", arch_rid, store, rt, worker);
  PCHAT_EXPECT(wh_cmd.handled &&
               wh_cmd.message.find("Workspace Health: Grade ") != std::string::npos &&
               wh_cmd.message.find("verify=8/8") != std::string::npos &&
               wh_cmd.message.find("sync_consec_err=0") != std::string::npos);

  rt.sync_stats.record_error();
  rt.sync_stats.record_error();
  const auto wh_after = rt.evaluate_workspace_health(store, arch_rid);
  PCHAT_EXPECT(wh_after.score == wh_before.score - 10);

  const std::string doc = rt.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc.find("\"workspace_health_score\":") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"workspace_health_grade\":\"") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"inbox_unread_total\":7") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"inbox_mentions_total\":3") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"auto_relayed_events\":2") != std::string::npos);

  const auto ac_rr = core::autocomplete::complete_composer_input("/room-r", store, &arch_rid, {}, 8);
  PCHAT_EXPECT(!ac_rr.items.empty() && ac_rr.items.front().insert_text == "/room-restore");
  const auto ac_in = core::autocomplete::complete_composer_input("/inb", store, &arch_rid, {}, 8);
  PCHAT_EXPECT(!ac_in.items.empty() && ac_in.items.front().insert_text == "/inbox");
  const auto ac_ap = core::autocomplete::complete_composer_input("/apply-p", store, &arch_rid, {}, 8);
  PCHAT_EXPECT(!ac_ap.items.empty() && ac_ap.items.front().insert_text == "/apply-patch");
  const auto ac_wh =
      core::autocomplete::complete_composer_input("/workspace-h", store, &arch_rid, {}, 8);
  PCHAT_EXPECT(!ac_wh.items.empty() && ac_wh.items.front().insert_text == "/workspace-health");

  pchat_ios_engine_init();
  const std::string wh_json = pchat_ios_workspace_health_json();
  PCHAT_EXPECT(wh_json.find("\"score\":") != std::string::npos &&
               wh_json.find("\"grade\":\"") != std::string::npos &&
               wh_json.find("\"verify_passed\":8") != std::string::npos &&
               wh_json.find("\"verify_total\":8") != std::string::npos);
  const std::string inb_json = pchat_ios_inbox_json();
  PCHAT_EXPECT(inb_json.find("\"total_unread\":") != std::string::npos &&
               inb_json.find("\"total_mentions\":") != std::string::npos &&
               inb_json.find("\"rooms\":[") != std::string::npos);

  worker.stop();
  std::filesystem::remove_all(tmp_ws, ec);
  return pchat::test::finish("m103_m104");
}
