// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 275 + Milestone 276 (146th Headless C++26 CTest Suite):
//   * M275: Voyage SDL3+Skia Live Room Settings & E2EE Device Shield Drawer +
//           Right-Docked Thread Drawer + Per-Message Trust Shield Clustering
//   * M276: Live Call Bar SFrame Forward-Secrecy Ratchet (`Rekey #N`) +
//           Interactive SAS 7-Emoji / 4S Base58 Recovery Key Application
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m275_m276;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.crypto.curve25519;
import pchat.crypto.verification;
import pchat.proto.matrix.rtc;
import pchat.wm.layout;

using namespace pchat;

extern "C++" int main() {
  // 1. M275: Room Settings & E2EE Device Shield Drawer model getters + transitions.
  {
    wm::rich_canvas::room_settings_drawer_model rs;
    rs.open_for_room("!voyage:matrix.org", "Voyage HQ", "Pure C++26", true, false);
    rs.add_device({"@alice:matrix.org", "ALICEDEV", "verified"});
    rs.add_device({"@bob:matrix.org", "BOBDEV", "unverified"});
    PCHAT_EXPECT(rs.is_open());
    PCHAT_EXPECT(rs.room_id() == "!voyage:matrix.org");
    PCHAT_EXPECT(rs.name() == "Voyage HQ");
    PCHAT_EXPECT(rs.rich_topic() == "Pure C++26");
    PCHAT_EXPECT(rs.e2ee_enabled());
    PCHAT_EXPECT(rs.devices().size() == 2u);
    PCHAT_EXPECT(rs.apply_action("toggle_enc_state"));
    PCHAT_EXPECT(rs.encrypted_state());
    PCHAT_EXPECT(rs.apply_action("cycle_join_rule"));
    PCHAT_EXPECT(rs.join_rule() == "knock");
    PCHAT_EXPECT(rs.apply_action("cycle_history_vis"));
    PCHAT_EXPECT(rs.history_vis() == "invited");
    PCHAT_EXPECT(rs.apply_action("set_retention_days", "30"));
    PCHAT_EXPECT(rs.retention_days() == 30u);
    PCHAT_EXPECT(rs.apply_action("verify_device", "BOBDEV"));
    PCHAT_EXPECT(rs.devices()[1].shield == "verified");
    PCHAT_EXPECT(rs.apply_action("blacklist_device", "BOBDEV"));
    PCHAT_EXPECT(rs.devices()[1].shield == "blacklisted");
  }

  // 2. M275: Right-Docked Thread Drawer populated directly from core::chat_store.
  {
    core::chat_store store;
    const core::room_id rid{"!thr:matrix.org"};
    core::room_summary room;
    room.id = rid;
    room.name = "Threads";
    store.rooms.push_back(room);

    core::timeline_event root;
    root.id = core::event_id{"$root1"};
    root.room = rid;
    root.sender = core::user_id{"@alice:matrix.org"};
    root.sender_display_name = "Alice";
    root.body = "Thread root message";
    root.origin_server_ts = 1000;
    store.append_event(root);

    core::timeline_event rep1;
    rep1.id = core::event_id{"$rep1"};
    rep1.room = rid;
    rep1.sender = core::user_id{"@bob:matrix.org"};
    rep1.sender_display_name = "Bob";
    rep1.body = "First threaded reply";
    rep1.thread_root = core::thread_id{"$root1"};
    rep1.origin_server_ts = 2000;
    store.append_event(rep1);

    wm::rich_canvas::thread_drawer_model td;
    td.open_from_store(store, rid.value, "$root1");
    PCHAT_EXPECT(td.is_open());
    PCHAT_EXPECT(td.root_sender() == "Alice");
    PCHAT_EXPECT(td.root_body() == "Thread root message");
    PCHAT_EXPECT(td.reply_count() == 1u);
    PCHAT_EXPECT(td.replies().size() == 1u && td.replies()[0].body == "First threaded reply");
    td.close();
    PCHAT_EXPECT(!td.is_open());
  }

  // 3. M276: Live Call Bar + SFrame Forward-Secrecy Ratchet + C ABI roundtrip.
  {
    proto::matrix::rtc::matrix_rtc_call_engine eng;
    std::array<std::uint8_t, 32> key{};
    key[0] = 0x5Au;
    eng.join_call("!rtc:matrix.org", "@alice:matrix.org", "DEV1", "c1", key);
    PCHAT_EXPECT(eng.sframe_epoch() == 0u);
    eng.ratchet_tx_and_peer();
    PCHAT_EXPECT(eng.sframe_epoch() == 1u);

    pchat_ios_engine_init();
    const std::string rs1 = pchat_ios_room_settings_json("!prog:matrix");
    PCHAT_EXPECT(rs1.find("\"open\":true") != std::string::npos);
    const std::string rs2 = pchat_ios_room_settings_action("toggle_enc_state", "");
    PCHAT_EXPECT(rs2.find("\"msc3414_encrypted_state\":true") != std::string::npos);

    const std::string td1 = pchat_ios_open_thread("!prog:matrix", "$root-demo");
    PCHAT_EXPECT(td1.find("\"open\":true") != std::string::npos);
  }

  return pchat::test::finish("m275_m276");
}
