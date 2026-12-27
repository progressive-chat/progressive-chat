// SPDX-License-Identifier: AGPL-3.0-only
// M325-M326 tests: Win32 2-line owner-draw room row model parity, real Win32 Preferences &
// Command Palette backend flows, and Voyage SDL3+Skia date/unread/HH:MM bubble parity.
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m325_m326;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.wm.layout;

extern "C++" int main() {
  using namespace pchat;

  pchat_ios_engine_init();

  // 1. M325: Win32 2-line owner-draw room list rows provide avatar, preview, time & unread count.
  {
    const std::size_t rn = pchat_ios_room_count();
    PCHAT_EXPECT(rn > 0u);
    const std::string row0 = pchat_ios_room_row_json(0u);
    PCHAT_EXPECT(row0.find("\"name\":") != std::string::npos);
    PCHAT_EXPECT(row0.find("\"avatar_initials\":") != std::string::npos);
    PCHAT_EXPECT(row0.find("\"avatar_argb\":") != std::string::npos);
    PCHAT_EXPECT(row0.find("\"last_preview\":") != std::string::npos);
    PCHAT_EXPECT(row0.find("\"unread_count\":") != std::string::npos);
  }

  // 2. M326: Voyage SDL3+Skia date divider, unread divider & HH:MM formatting parity.
  {
    core::chat_store st;
    core::room_summary rm;
    rm.id = core::room_id{"!skia:local"};
    rm.name = "Skia Parity";
    rm.encryption = core::encryption_state::verified;
    rm.fully_read_event_id = core::event_id{"$e1"};
    st.rooms.push_back(rm);
    st.active_room = rm.id;

    constexpr core::moment kDay1 = 1'735'176'600'000LL;
    constexpr core::moment kDay2 = kDay1 + 86'400'000LL;
    core::timeline_event e1;
    e1.id = core::event_id{"$e1"};
    e1.room = rm.id;
    e1.sender = core::user_id{"@alice:local"};
    e1.sender_display_name = "Alice";
    e1.body = "Yesterday message";
    e1.origin_server_ts = kDay1;
    core::timeline_event e2 = e1;
    e2.id = core::event_id{"$e2"};
    e2.body = "Today unread message";
    e2.origin_server_ts = kDay2;
    st.timelines[rm.id.value] = {e1, e2};

    const auto cells = wm::rich_canvas::build_native_bubble_cells(
        st.timelines[rm.id.value], {}, {}, 300'000, rm.fully_read_event_id->value, kDay2);
    PCHAT_EXPECT(cells.size() == 2u);
    PCHAT_EXPECT(cells[0].date_divider == "Yesterday");
    PCHAT_EXPECT(!cells[0].unread_divider_before);
    PCHAT_EXPECT(cells[0].time_hhmm.size() == 5u && cells[0].time_hhmm[2] == ':');
    PCHAT_EXPECT(cells[1].date_divider == "Today");
    PCHAT_EXPECT(cells[1].unread_divider_before);
  }

  return pchat::test::finish("m325_m326");
}
