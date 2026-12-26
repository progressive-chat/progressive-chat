// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 129 + Milestone 130 (73rd Headless C++26 CTest Suite):
//   * M129: Native Rich Timeline C ABI (`pchat_ios_structured_timeline_json`,
//           `pchat_ios_rich_timeline_text`), Live VT100 Screen C ABI (`pchat_ios_vt100_screen_text`),
//           and 6-Tab Workspace Inspector (`Inbox`, `E2EE/MLS`, `Agent/HITL`, `Bridge/WAL`,
//           `Radio/Web`, `VT100`) wired into iOS/iPadOS, macOS & Win32 native shells
//   * M130: Pure C++26 UnifiedPush/APNs/WebPush `PPW1` Payload Encryptor & Decryptor
//           (X25519 + HKDF-SHA256 + CTR + 16B HMAC-SHA256), Quiet Hours (overnight window),
//           DND & LRU `event_id` deduplication (`/quiet-hours`, `/push-decrypt`), and
//           Crash-Safe WAL-Backed Persistent Offline Outbox (`wal_persistent_outbox` over
//           `PWF1` with `txn_id` dedup & restart recovery via `/outbox wal-*`), `/doctor`,
//           `/` autocomplete, and C ABI (`pchat_ios_push_outbox_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m129_m130;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.store.vault;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // -------------------------------------------------------------------------
  // 1. M130 (Part A): UnifiedPush / APNs PPW1 Payload Decryptor + Quiet Hours + Dedup
  // -------------------------------------------------------------------------
  {
    const auto recv_keys = store::push::push_receiver_keys::generate();
    const auto other_keys = store::push::push_receiver_keys::generate();
    const std::string payload =
        R"({"event_id":"$push-1","room_id":"!hq:ex","sender":"@alice:ex","preview":"Meet at 10","unread":2,"is_mention":false})";
    const auto wire = store::push::encrypt_push_envelope(recv_keys.dh.public_key,
                                                         recv_keys.auth_secret, payload);
    PCHAT_EXPECT(wire.has_value() && wire->size() > 68u);

    const auto dec = store::push::decrypt_push_envelope(recv_keys, *wire);
    PCHAT_EXPECT(dec.has_value() && dec->event_id == "$push-1" && dec->room_id == "!hq:ex" &&
                 dec->sender == "@alice:ex" && dec->preview == "Meet at 10" &&
                 dec->unread_count == 2u && !dec->is_mention);

    // Wrong receiver key must fail authentication
    PCHAT_EXPECT(!store::push::decrypt_push_envelope(other_keys, *wire).has_value());

    // Tampered ciphertext byte must fail HMAC-SHA256 verification
    auto bad_wire = *wire;
    bad_wire[54] ^= 0x80u;
    PCHAT_EXPECT(!store::push::decrypt_push_envelope(recv_keys, bad_wire).has_value());

    // Quiet hours (overnight 22:00..07:00), mention override, DND, and event_id deduplication
    store::push::push_policy_engine pe;
    pe.set_quiet_hours(true, 22, 7, true);
    PCHAT_EXPECT(pe.is_quiet_hour(23) && pe.is_quiet_hour(2) && !pe.is_quiet_hour(14));

    store::push::decrypted_push_notification n1{"$ev-a", "!r", "@a", "hi", 1, false};
    PCHAT_EXPECT(pe.evaluate(n1, 23) == store::push::push_delivery_decision::suppressed_quiet_hours);
    // Same event_id delivered again -> suppressed as duplicate
    PCHAT_EXPECT(pe.evaluate(n1, 14) == store::push::push_delivery_decision::suppressed_duplicate);

    // Mention bypasses quiet hours when allow_mentions=true
    store::push::decrypted_push_notification n2{"$ev-b", "!r", "@a", "@me ping", 1, true};
    PCHAT_EXPECT(pe.evaluate(n2, 2) == store::push::push_delivery_decision::deliver);

    // Daytime normal message delivers cleanly
    store::push::decrypted_push_notification n3{"$ev-c", "!r", "@a", "day", 1, false};
    PCHAT_EXPECT(pe.evaluate(n3, 14) == store::push::push_delivery_decision::deliver);

    // DND overrides everything
    pe.set_dnd(true);
    store::push::decrypted_push_notification n4{"$ev-d", "!r", "@a", "@me urgent", 1, true};
    PCHAT_EXPECT(pe.evaluate(n4, 14) == store::push::push_delivery_decision::suppressed_dnd);
  }

  // -------------------------------------------------------------------------
  // 2. M130 (Part B): WAL-Backed Persistent Offline Outbox over PWF1 (Restart Recovery)
  // -------------------------------------------------------------------------
  const std::filesystem::path ws =
      std::filesystem::temp_directory_path() / "pchat_m129_m130_ws";
  std::error_code ec;
  std::filesystem::remove_all(ws, ec);
  std::filesystem::create_directories(ws, ec);
  const std::filesystem::path outbox_wal = ws / "outbox.pwf1";

  {
    store::wal::wal_persistent_outbox ob1;
    PCHAT_EXPECT(ob1.open(outbox_wal, "obx-pass-130"));
    PCHAT_EXPECT(ob1.enqueue("txn-1", "!hq:ex", "Offline message 1", 1001));
    PCHAT_EXPECT(!ob1.enqueue("txn-1", "!hq:ex", "Duplicate txn-1", 1002));  // dedup!
    PCHAT_EXPECT(ob1.enqueue("txn-2", "!hq:ex", "Offline message 2", 1003));
    PCHAT_EXPECT(ob1.pending_count() == 2u);
    PCHAT_EXPECT(ob1.mark_sent("txn-1"));
    PCHAT_EXPECT(ob1.pending_count() == 1u && ob1.acked_total() == 1u);
  }
  // Simulate full app restart: reopen WAL and verify ONLY unacked txn-2 survives!
  {
    store::wal::wal_persistent_outbox ob2;
    PCHAT_EXPECT(ob2.open(outbox_wal, "obx-pass-130"));
    PCHAT_EXPECT(ob2.pending_count() == 1u);
    PCHAT_EXPECT(ob2.pending()[0].txn_id == "txn-2" &&
                 ob2.pending()[0].body == "Offline message 2");
    PCHAT_EXPECT(ob2.compact() && ob2.pending_count() == 1u);
    PCHAT_EXPECT(ob2.mark_sent("txn-2") && ob2.pending_count() == 0u);
  }

  // -------------------------------------------------------------------------
  // 3. Slash Commands (`/quiet-hours`, `/push-decrypt`, `/outbox wal-*`), `/doctor`, Autocomplete & M129 C ABI
  // -------------------------------------------------------------------------
  core::chat_store store;
  const core::room_id rid{"!hq:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.protocol = core::protocol_kind::matrix;
    rs.name = "HQ";
    rs.encryption = core::encryption_state::verified;
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }

  wm::workspace_manager wm_mgr;
  wm_mgr.apply_chat_preset(rid.value);
  runtime::runtime_state rt;
  rt.executor.set_workspace(ws);
  runtime::live_worker worker;

  PCHAT_EXPECT(runtime::handle_slash_command("/quiet-hours on 22 7", rid, store, rt, worker, &wm_mgr)
                   .message.find("Quiet hours enabled (22:00-7:00") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/push-decrypt test", rid, store, rt, worker, &wm_mgr)
                   .message.find("VERIFIED") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/outbox wal-open runtime_outbox.pwf1 m130-k", rid, store, rt, worker, &wm_mgr)
                   .message.find("open OK") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/outbox wal-enqueue txn-rt-1 Persistent payload", rid, store, rt, worker, &wm_mgr)
                   .message.find("enqueued txn=txn-rt-1") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/outbox wal-ack txn-rt-1", rid, store, rt, worker, &wm_mgr)
                   .message.find("acked txn=txn-rt-1") != std::string::npos);

  const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
  PCHAT_EXPECT(doc.find("\"push_decrypted\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"quiet_hours_enabled\":true") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"wal_outbox_pending\":0") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"wal_outbox_acked\":1") != std::string::npos);

  const auto ac_q = core::autocomplete::complete_composer_input("/quiet", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_q.items.empty() && ac_q.items.front().insert_text == "/quiet-hours");
  const auto ac_p = core::autocomplete::complete_composer_input("/push-d", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_p.items.empty() && ac_p.items.front().insert_text == "/push-decrypt");

  // M129: Structured Timeline JSON, Rich Timeline Text, Live VT100 Screen & 6-Tab Inspector C ABI
  pchat_ios_engine_init();
  const std::string st_json = pchat_ios_structured_timeline_json();
  PCHAT_EXPECT(st_json.find("\"room_id\":") != std::string::npos &&
               st_json.find("\"events\":") != std::string::npos);
  const std::string rt_txt = pchat_ios_rich_timeline_text();
  PCHAT_EXPECT(!rt_txt.empty());
  const std::string vt_txt = pchat_ios_vt100_screen_text();
  PCHAT_EXPECT(vt_txt.find("VT100 [") != std::string::npos);
  const std::string po_json = pchat_ios_push_outbox_json();
  PCHAT_EXPECT(po_json.find("\"quiet_enabled\":") != std::string::npos &&
               po_json.find("\"wal_outbox_pending\":") != std::string::npos);
  const std::string tab0 = pchat_ios_inspector_tab_text(0);
  const std::string tab5 = pchat_ios_inspector_tab_text(5);
  PCHAT_EXPECT(tab0.find("Push/Quiet-Hours & WAL Outbox (M130):") != std::string::npos);
  PCHAT_EXPECT(tab5.find("LIVE VT100 / PTY TERMINAL") != std::string::npos);

  std::filesystem::remove_all(ws, ec);
  worker.stop();
  return pchat::test::finish("m129_m130");
}
