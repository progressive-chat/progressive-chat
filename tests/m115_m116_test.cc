// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 115 + Milestone 116 (66th Headless C++26 CTest Suite):
//   * M115: Multi-Tabbed Native Workspace Inspector C ABI (`pchat_ios_inspector_tab_text(0..4)`
//           covering Inbox, E2EE/MLS, Agent/HITL, Bridge/WAL, Radio/Web) + Native HITL approval
//           controls (`pchat_ios_hitl_pending_json`, `pchat_ios_hitl_decide`) powering the
//           5-tab UIKit/AppKit/Win32 native shells
//   * M116: Pure C++26 Binary Append-Only WAL Storage (`pchat::store::wal::timeline_wal`: PWF1
//           IEEE CRC32 + HMAC-SHA256 authenticated frames, incremental timeline append, tombstone
//           deletion, atomic compaction, bit-flip corruption detection, Trigram FTS inverted
//           index, replay into `chat_store`, `/wal` slash commands, `/doctor`, `/` autocomplete,
//           and `pchat_ios_wal_status_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m115_m116;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.store.vault;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // 1. M116: IEEE CRC32 standard test vector ("123456789" -> 0xCBF43926)
  {
    const std::string_view vec = "123456789";
    const std::span<const std::uint8_t> sp(reinterpret_cast<const std::uint8_t *>(vec.data()),
                                           vec.size());
    PCHAT_EXPECT(store::wal::crc32_ieee(sp) == 0xCBF43926u);
  }

  // 2. M116: Binary Append-Only WAL lifecycle (append, tombstone, compact, reopen, tamper detect, FTS)
  {
    const std::filesystem::path wal_path =
        std::filesystem::temp_directory_path() / "pchat_m116_wal_test.pwf1";
    std::error_code ec;
    std::filesystem::remove(wal_path, ec);

    store::wal::timeline_wal wal;
    PCHAT_EXPECT(wal.open(wal_path, "wal-secret-pass"));
    PCHAT_EXPECT(wal.stats().open && wal.stats().total_frames == 0u);

    auto make_ev = [](std::string id, std::string room, std::string sender, std::string body,
                      core::moment ts) {
      core::timeline_event ev;
      ev.id = core::event_id{std::move(id)};
      ev.room = core::room_id{std::move(room)};
      ev.sender = core::user_id{std::move(sender)};
      ev.body = std::move(body);
      ev.origin_server_ts = ts;
      return ev;
    };

    PCHAT_EXPECT(wal.append_event(
        make_ev("$e1", "!r1:ex", "@alice:ex", "Quantum cryptography MLS group ready", 1001)));
    PCHAT_EXPECT(wal.append_event(
        make_ev("$e2", "!r1:ex", "@bob:ex", "Temporary draft message to delete", 1002)));
    PCHAT_EXPECT(wal.append_event(
        make_ev("$e3", "!r2:ex", "@carol:ex", "Progressive Browser local IPC socket works", 1003)));
    PCHAT_EXPECT(wal.stats().total_frames == 3u && wal.stats().live_records == 3u);
    PCHAT_EXPECT(wal.stats().trigram_terms > 20u);

    // Trigram FTS queries
    const auto h1 = wal.search_fts("cryptography");
    PCHAT_EXPECT(h1.size() == 1u && h1.front().event_id == "$e1");
    const auto h2 = wal.search_fts("socket");
    PCHAT_EXPECT(h2.size() == 1u && h2.front().event_id == "$e3");
    PCHAT_EXPECT(wal.search_fts("nonexistent-xyz").empty());

    // Tombstone delete + compaction reclaims bytes & drops tombstones
    PCHAT_EXPECT(wal.append_tombstone("!r1:ex", "$e2"));
    PCHAT_EXPECT(wal.stats().live_records == 2u && wal.stats().tombstones == 1u);
    PCHAT_EXPECT(wal.search_fts("Temporary draft").empty());
    const std::uint64_t bytes_before = wal.stats().bytes_on_disk;
    PCHAT_EXPECT(wal.compact());
    PCHAT_EXPECT(wal.stats().total_frames == 2u && wal.stats().tombstones == 0u);
    PCHAT_EXPECT(wal.stats().bytes_on_disk < bytes_before);
    PCHAT_EXPECT(wal.verify_integrity());

    // Reopen with same passphrase -> replays cleanly into a fresh chat_store
    store::wal::timeline_wal wal2;
    PCHAT_EXPECT(wal2.open(wal_path, "wal-secret-pass"));
    PCHAT_EXPECT(wal2.stats().live_records == 2u && wal2.stats().verified_ok);
    core::chat_store replayed;
    PCHAT_EXPECT(wal2.replay_into_store(replayed) == 2u);
    PCHAT_EXPECT(wal2.replay_into_store(replayed) == 0u);  // Deduplicated replay

    // Wrong passphrase must fail HMAC-SHA256 verification
    store::wal::timeline_wal wal_wrong;
    PCHAT_EXPECT(!wal_wrong.open(wal_path, "wrong-passphrase"));
    PCHAT_EXPECT(!wal_wrong.stats().verified_ok && wal_wrong.stats().corrupted_frames >= 1u);

    // Bit-flip on disk must fail CRC32/HMAC verification
    {
      std::fstream fs(wal_path, std::ios::binary | std::ios::in | std::ios::out);
      PCHAT_EXPECT(fs.good());
      fs.seekg(25);
      char ch = 0;
      fs.get(ch);
      fs.seekp(25);
      ch ^= 0x01;
      fs.put(ch);
      fs.flush();
    }
    PCHAT_EXPECT(!wal2.verify_integrity());
    PCHAT_EXPECT(!wal2.stats().verified_ok && wal2.stats().corrupted_frames >= 1u);
    std::filesystem::remove(wal_path, ec);
  }

  // 3. M116: Slash commands (/wal), /doctor & `/` autocomplete
  core::chat_store store;
  const core::room_id rid{"!wal-room:ex"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.name = "WAL Room";
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }

  runtime::runtime_state rt;
  runtime::live_worker worker;
  const std::filesystem::path ws_wal =
      std::filesystem::temp_directory_path() / "pchat_m116_cmd_ws";
  std::error_code ec;
  std::filesystem::create_directories(ws_wal, ec);
  rt.executor.set_workspace(ws_wal);

  const auto w_open =
      runtime::handle_slash_command("/wal open timeline.pwf1 testpass", rid, store, rt, worker);
  PCHAT_EXPECT(w_open.handled && w_open.message.find("open OK") != std::string::npos);

  const auto w_a1 = runtime::handle_slash_command(
      "/wal append Pure C++26 binary WAL frame verified", rid, store, rt, worker);
  PCHAT_EXPECT(w_a1.handled && w_a1.message.find("WAL append OK") != std::string::npos);

  const auto w_fts = runtime::handle_slash_command("/wal search binary", rid, store, rt, worker);
  PCHAT_EXPECT(w_fts.handled && w_fts.message.find("1 hit(s)") != std::string::npos);

  const auto w_ver = runtime::handle_slash_command("/wal verify", rid, store, rt, worker);
  PCHAT_EXPECT(w_ver.handled && w_ver.message.find("CLEAN") != std::string::npos);

  const auto w_cmp = runtime::handle_slash_command("/wal compact", rid, store, rt, worker);
  PCHAT_EXPECT(w_cmp.handled && w_cmp.message.find("WAL compact OK") != std::string::npos);

  const std::string doc = rt.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc.find("\"wal_open\":true") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"wal_live_records\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"wal_verified\":true") != std::string::npos);

  const auto ac_wal = core::autocomplete::complete_composer_input("/wa", store, &rid, {}, 8);
  bool found_wal = false;
  for (const auto &it : ac_wal.items)
    if (it.insert_text == "/wal")
      found_wal = true;
  PCHAT_EXPECT(found_wal);

  std::filesystem::remove_all(ws_wal, ec);

  // 4. M115: Multi-Tabbed Native Workspace Inspector & HITL C ABI (all 5 tabs)
  pchat_ios_engine_init();
  const std::string tab0 = pchat_ios_inspector_tab_text(0);
  const std::string tab1 = pchat_ios_inspector_tab_text(1);
  const std::string tab2 = pchat_ios_inspector_tab_text(2);
  const std::string tab3 = pchat_ios_inspector_tab_text(3);
  const std::string tab4 = pchat_ios_inspector_tab_text(4);
  PCHAT_EXPECT(tab0.find("=== INBOX & MESSAGES") != std::string::npos);
  PCHAT_EXPECT(tab1.find("=== E2EE & MLS RFC 9420") != std::string::npos);
  PCHAT_EXPECT(tab2.find("=== AGENT WORKSPACE & HITL") != std::string::npos);
  PCHAT_EXPECT(tab3.find("=== BRIDGE, SYNC & BINARY WAL") != std::string::npos);
  PCHAT_EXPECT(tab4.find("=== RADIO, BROWSER & LOCAL IPC") != std::string::npos);

  const std::string hitl_json = pchat_ios_hitl_pending_json();
  PCHAT_EXPECT(hitl_json.find("\"active\":false") != std::string::npos);
  const std::string hitl_res = pchat_ios_hitl_decide(1);
  PCHAT_EXPECT(hitl_res.find("No pending HITL") != std::string::npos);

  const std::string wal_json = pchat_ios_wal_status_json();
  PCHAT_EXPECT(wal_json.find("\"verified_ok\":true") != std::string::npos);

  worker.stop();
  return pchat::test::finish("m115_m116");
}
