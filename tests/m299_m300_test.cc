// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 299 + Milestone 300 (158th Headless C++26 CTest Suite -- Crossing M300!):
//   * M299: Live Multi-Room Ranked Search (`live_search_model`: keywords, sender:,
//           has:media/e2ee/poll/code, jump-to-bubble index), Clickable Pinned Messages Bar
//           (`pinned_messages_bar_model`: cycle/unpin/banner), & Room Members Moderation
//           (`apply_room_member_action` with MSC4289 creator immutability enforcement)
//   * M300: Native macOS (`Cmd+F`/`Cmd+I`), iOS (Search & Jump + Pinned/Members Sheet),
//           and Win32 (`Ctrl+F`/`Ctrl+P`) Wiring + 4 Shared Wave 4 C ABI Endpoints
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m299_m300;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.wm.layout;

using namespace pchat;

extern "C++" int main() {
  // 1. M299: Direct `live_search_model` + `pinned_messages_bar_model` + `apply_room_member_action`.
  {
    core::chat_store store;
    core::room_summary rm;
    rm.id = core::room_id{"!m300:matrix.org"};
    rm.name = "Milestone 300 Room";
    rm.members["@creator:matrix.org"] = "Creator";
    rm.members["@admin:matrix.org"] = "Admin";
    rm.members["@bob:matrix.org"] = "Bob";
    rm.member_count = 3;
    rm.powers.privileged_creators.insert("@creator:matrix.org");
    rm.powers.users["@admin:matrix.org"] = 100;
    rm.powers.users["@bob:matrix.org"] = 0;
    store.rooms.push_back(rm);

    core::timeline_event e1;
    e1.id = core::event_id{"$e300-1"};
    e1.room = rm.id;
    e1.sender = core::user_id{"@bob:matrix.org"};
    e1.sender_display_name = "Bob";
    e1.body = "Pure C++26 search hit ```cpp\nreturn 300;\n```";
    e1.encrypted = true;
    store.append_event(e1);

    // Search filters: keyword + sender: + has:code + has:e2ee
    wm::rich_canvas::live_search_model sm;
    sm.run_query(store, rm.id.value, "sender:bob has:code has:e2ee search", false);
    PCHAT_EXPECT(sm.hits().size() == 1u);
    PCHAT_EXPECT(sm.hits()[0].event_id == "$e300-1");
    PCHAT_EXPECT(sm.hits()[0].bubble_index == 0u);

    // Pinned bar rebuild, cycle, unpin
    store.find_room(rm.id.value)->pinned_events.push_back(e1.id);
    wm::rich_canvas::pinned_messages_bar_model pb;
    pb.rebuild(store, rm.id.value);
    PCHAT_EXPECT(pb.count() == 1u);
    PCHAT_EXPECT(pb.banner_text().find("Pinned (1/1)") != std::string::npos);
    PCHAT_EXPECT(pb.unpin(store, rm.id.value, "$e300-1"));
    PCHAT_EXPECT(pb.count() == 0u);

    // MSC4289 creator immutability enforcement vs regular member moderation
    const auto fail_creator = wm::rich_canvas::apply_room_member_action(
        store, rm.id.value, "@admin:matrix.org", "@creator:matrix.org", "kick");
    PCHAT_EXPECT(!fail_creator.ok && fail_creator.detail.find("MSC4289") != std::string::npos);

    const auto prom = wm::rich_canvas::apply_room_member_action(
        store, rm.id.value, "@admin:matrix.org", "@bob:matrix.org", "promote");
    PCHAT_EXPECT(prom.ok && prom.new_power_level == 50);

    const auto dem = wm::rich_canvas::apply_room_member_action(
        store, rm.id.value, "@admin:matrix.org", "@bob:matrix.org", "demote");
    PCHAT_EXPECT(dem.ok && dem.new_power_level == 0);

    const auto dm = wm::rich_canvas::apply_room_member_action(
        store, rm.id.value, "@admin:matrix.org", "@bob:matrix.org", "start_dm");
    PCHAT_EXPECT(dm.ok && dm.dm_room_id == "!dm-@bob:matrix.org");

    const auto ban = wm::rich_canvas::apply_room_member_action(
        store, rm.id.value, "@admin:matrix.org", "@bob:matrix.org", "ban");
    PCHAT_EXPECT(ban.ok);
    PCHAT_EXPECT(store.find_room(rm.id.value)->banned_users.contains("@bob:matrix.org"));
  }

  // 2. M300: Shared Cross-Platform C ABI (`pchat_ios_search_global_json`,
  //          `pchat_ios_pinned_bar_*`, `pchat_ios_member_action`).
  {
    pchat_ios_engine_init();
    pchat_ios_submit_input("Milestone300 unique searchable keyword");
    const std::size_t idx = pchat_ios_bubble_count() - 1u;

    const std::string sr = pchat_ios_search_global_json("Milestone300", 0);
    PCHAT_EXPECT(sr.find("\"count\":1") != std::string::npos);
    PCHAT_EXPECT(sr.find("\"bubble_index\":" + std::to_string(idx)) != std::string::npos);

    // Pin -> inspect pinned bar -> cycle -> unpin
    PCHAT_EXPECT(std::string(pchat_ios_bubble_action(idx, "pin")).starts_with("pinned:"));
    const std::string p1 = pchat_ios_pinned_bar_json();
    PCHAT_EXPECT(p1.find("Pinned (1/") != std::string::npos);
    const std::string p2 = pchat_ios_pinned_bar_action("unpin", "");
    PCHAT_EXPECT(p2.find("\"count\":") != std::string::npos);

    // Member action via C ABI (`verify_sas` opens SAS modal + `start_dm` opens DM)
    const std::string vs = pchat_ios_member_action("@alice:matrix.org", "verify_sas");
    PCHAT_EXPECT(vs.find("\"ok\":true") != std::string::npos);
    PCHAT_EXPECT(std::string(pchat_ios_sas_modal_json()).find("@alice:matrix.org") !=
                 std::string::npos);
  }

  return pchat::test::finish("m299_m300");
}
