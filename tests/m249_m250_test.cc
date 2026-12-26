// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 249 + Milestone 250 (133rd Headless C++26 CTest Suite):
//   * M249: Live SOTA Matrix Pipeline wired into `runtime::runtime_state`
//           (`ingest_sync_sota` uniting `e2ee_auto_manager`, `local_echo_reconciler`,
//            `disk_room_index_store` & `disk_authenticated_media_cache`)
//   * M250: Live Slash Commands (`/sota-sync-status`, `/disk-store`, `/media-cache`,
//           `/echo`), `/doctor` telemetry & Shared C ABI (`pchat_ios_sota_pipeline_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m249_m250;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  const auto ws_dir = std::filesystem::temp_directory_path() / "pchat_m249_m250_ws";
  std::error_code ec;
  std::filesystem::remove_all(ws_dir, ec);
  std::filesystem::create_directories(ws_dir, ec);

  {
    core::chat_store chat;
    core::room_summary rm;
    rm.id = core::room_id{"!sota:matrix.org"};
    rm.name = "SOTA Room";
    chat.rooms.push_back(rm);
    chat.active_room = rm.id;

    runtime::runtime_state rt;
    rt.executor.set_workspace(ws_dir);
    runtime::live_worker worker;
    wm::workspace_manager wmm;

    // 1. Open sandboxed disk store & disk media cache via slash commands.
    const auto ds = runtime::handle_slash_command(
        "/disk-store open sota_disk sota_pass_249", rm.id, chat, rt, worker, &wmm);
    PCHAT_EXPECT(ds.handled && ds.message.find("\"open\":true") != std::string::npos);

    const auto mc = runtime::handle_slash_command(
        "/media-cache open sota_media 512", rm.id, chat, rt, worker, &wmm);
    PCHAT_EXPECT(mc.handled && mc.message.find("\"open\":true") != std::string::npos);

    // 2. Enqueue local echo via `/echo send` and reconcile via `ingest_sync_sota`.
    const auto eq = runtime::handle_slash_command(
        "/echo send Hello SOTA pipeline!", rm.id, chat, rt, worker, &wmm);
    PCHAT_EXPECT(eq.handled && eq.message.find("txn=pchat_txn_1") != std::string::npos);
    PCHAT_EXPECT(rt.echo_reconciler.pending_count() == 1u);

    const std::string sync_json =
        R"({"next_batch":"s_sota_2","device_lists":{"changed":["@bob:matrix.org"]},"rooms":{"join":{"!sota:matrix.org":{"timeline":{"prev_batch":"pb_sota_1","events":[{"event_id":"$sota_srv_1","type":"m.room.message","sender":"@me:local","origin_server_ts":1735200001000,"content":{"msgtype":"m.text","body":"Hello SOTA pipeline!"},"unsigned":{"transaction_id":"pchat_txn_1"}}]}}}}})";
    const auto res =
        rt.ingest_sync_sota(chat, core::account_id{"matrix"}, "@me:local", sync_json);
    PCHAT_EXPECT(res.sync.ok && res.device_list_updates == 1u && res.echoes_reconciled == 1u &&
                 res.disk_events_persisted >= 1u);
    PCHAT_EXPECT(rt.echo_reconciler.pending_count() == 0u &&
                 rt.echo_reconciler.reconciled_total() == 1u);
    PCHAT_EXPECT(rt.e2ee_auto.dirty_user_count() == 1u);
    PCHAT_EXPECT(rt.disk_index.sync_next_batch() == "s_sota_2");
    const auto *tl = chat.timeline_of("!sota:matrix.org");
    PCHAT_EXPECT(tl != nullptr && tl->size() == 1u && tl->front().id.value == "$sota_srv_1");

    // 3. `/sota-sync-status` & `/doctor` telemetry.
    const auto st =
        runtime::handle_slash_command("/sota-sync-status", rm.id, chat, rt, worker, &wmm);
    PCHAT_EXPECT(st.handled && st.message.find("\"echo_reconciled\":1") != std::string::npos);
    PCHAT_EXPECT(st.message.find("\"disk_index_open\":true") != std::string::npos);
    PCHAT_EXPECT(st.message.find("\"disk_media_open\":true") != std::string::npos);

    const std::string doc = rt.run_doctor_diagnostics(chat, &wmm);
    PCHAT_EXPECT(doc.find("\"echo_reconciled\":1") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"disk_index_rooms\":1") != std::string::npos);

    // 4. Shared C ABI `pchat_ios_sota_pipeline_json`.
    pchat_ios_engine_init();
    const std::string pj = pchat_ios_sota_pipeline_json();
    PCHAT_EXPECT(pj.find("\"e2ee_tracked_devices\":") != std::string::npos);
    PCHAT_EXPECT(pj.find("\"echo_reconciled\":") != std::string::npos);
  }

  std::filesystem::remove_all(ws_dir, ec);
  return pchat::test::finish("m249_m250");
}
