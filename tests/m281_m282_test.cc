// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 281 + Milestone 282 (149th Headless C++26 CTest Suite):
//   * M281: Structured Native Message Bubble Cells (`native_bubble_cell`, MXID avatar colors,
//           Trust Shield levels, 5-min clustering, thread reply counters, media metadata)
//   * M282: Native OS Drag-and-Drop Staging (`drag_drop_staging_model` with traversal guard &
//           MIME detection), Cross-Platform OS Notification & Badge Queue (`native_notification_queue`),
//           and 9 Shared Native GUI Wave 2 C ABI Endpoints
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m281_m282;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.wm.layout;

using namespace pchat;

extern "C++" int main() {
  // 1. M281: Structured Native Bubble Cells (avatars, clustering, shields, threads, media).
  {
    std::vector<core::timeline_event> tl;
    core::timeline_event r1;
    r1.id = core::event_id{"$b1"};
    r1.sender = core::user_id{"@alice:matrix.org"};
    r1.sender_display_name = "Alice Smith";
    r1.body = "Check out this screenshot";
    r1.origin_server_ts = 2'000'000;
    r1.encrypted = true;
    r1.attachment = core::media_attachment{"mxc://matrix.org/img1", "shot.png", "image/png", "",
                                           1280, 720, 42000, 0, {}, true, ""};
    tl.push_back(r1);

    core::timeline_event r2;
    r2.id = core::event_id{"$b2"};
    r2.sender = core::user_id{"@alice:matrix.org"};
    r2.sender_display_name = "Alice Smith";
    r2.body = "Threaded follow-up";
    r2.thread_root = core::thread_id{"$b1"};
    r2.origin_server_ts = 2'020'000;
    r2.encrypted = true;
    tl.push_back(r2);

    core::timeline_event r3;
    r3.id = core::event_id{"$b3"};
    r3.sender = core::user_id{"@mallory:evil"};
    r3.sender_display_name = "Mallory";
    r3.body = "Redacted item";
    r3.kind = core::message_kind::redacted;
    r3.origin_server_ts = 2'030'000;
    r3.encrypted = true;
    tl.push_back(r3);

    const auto cells =
        wm::rich_canvas::build_native_bubble_cells(tl, {"@alice:matrix.org"}, {"@mallory:evil"});
    PCHAT_EXPECT(cells.size() == 3u);
    PCHAT_EXPECT(cells[0].avatar_initials == "AS");
    PCHAT_EXPECT(cells[0].shield_level == 0u && cells[0].shield_badge == "[Verified]");
    PCHAT_EXPECT(cells[0].thread_reply_count == 1u);
    PCHAT_EXPECT(cells[0].media_mxc_url == "mxc://matrix.org/img1");
    PCHAT_EXPECT(!cells[0].compact_continuation);
    PCHAT_EXPECT(cells[1].compact_continuation);
    PCHAT_EXPECT(cells[2].redacted && cells[2].body == "[Message redacted]");
    PCHAT_EXPECT(cells[2].shield_level == 2u && cells[2].shield_badge == "[!KeyMismatch]");
    const std::string j0 = wm::rich_canvas::serialize_native_bubble_cell_json(cells[0]);
    PCHAT_EXPECT(j0.find("\"avatar_initials\":\"AS\"") != std::string::npos);
    PCHAT_EXPECT(j0.find("\"thread_reply_count\":1") != std::string::npos);
  }

  // 2. M282: Drag-and-Drop Staging (file:// stripping, MIME detection, path traversal rejection).
  {
    wm::rich_canvas::drag_drop_staging_model dd;
    PCHAT_EXPECT(dd.drop_file("file:///Users/anton/Desktop/photo.PNG", 81920, true));
    PCHAT_EXPECT(dd.count() == 1u);
    PCHAT_EXPECT(dd.items()[0].filename == "photo.PNG");
    PCHAT_EXPECT(dd.items()[0].mimetype == "image/png" && dd.items()[0].is_image);
    PCHAT_EXPECT(dd.drop_file("C:\\Docs\\voice.opus", 16000, true));
    PCHAT_EXPECT(dd.items()[1].mimetype == "audio/ogg" && !dd.items()[1].is_image);
    // Reject path traversal & oversized payloads!
    PCHAT_EXPECT(!dd.drop_file("../../etc/passwd", 512, true));
    PCHAT_EXPECT(!dd.drop_file("huge.bin", 200u * 1024u * 1024u, true));
    PCHAT_EXPECT(dd.count() == 2u);
    PCHAT_EXPECT(dd.compact_summary().find("2 files") != std::string::npos);
    dd.clear();
    PCHAT_EXPECT(dd.count() == 0u);
  }

  // 3. M282: Native OS Notification & Badge Queue (dedup, DND suppression, ack).
  {
    wm::rich_canvas::native_notification_queue nq;
    PCHAT_EXPECT(nq.push({"n1", "!r1:hs", "$e1", "Matrix", "Ping!", true, false}));
    PCHAT_EXPECT(!nq.push({"n1", "!r1:hs", "$e1", "Matrix", "Dup", true, false}));
    PCHAT_EXPECT(nq.unread_count() == 1u);
    nq.set_dnd(true);
    PCHAT_EXPECT(!nq.push({"n2", "!r1:hs", "$e2", "Matrix", "Muted", false, false}));
    nq.set_dnd(false);
    PCHAT_EXPECT(nq.push({"n2", "!r2:hs", "$e2", "Room 2", "Hello", false, false}));
    PCHAT_EXPECT(nq.unread_count() == 2u);
    PCHAT_EXPECT(nq.acknowledge("n1"));
    PCHAT_EXPECT(nq.unread_count() == 1u);
    nq.acknowledge_room("!r2:hs");
    PCHAT_EXPECT(nq.unread_count() == 0u);
  }

  // 4. Shared C ABI Verification across macOS, iOS, and Win32 shells.
  {
    pchat_ios_engine_init();
    const std::size_t cnt = pchat_ios_bubble_count();
    PCHAT_EXPECT(cnt > 0u);
    const std::string b0 = pchat_ios_bubble_json(0);
    PCHAT_EXPECT(b0.find("\"avatar_initials\"") != std::string::npos);
    PCHAT_EXPECT(b0.find("\"shield_badge\"") != std::string::npos);
    const std::string act_rx = pchat_ios_bubble_action(0, "react_plus1");
    PCHAT_EXPECT(act_rx == "reacted:+1");
    const std::string b0_after = pchat_ios_bubble_json(0);
    PCHAT_EXPECT(b0_after.find("+1 x") != std::string::npos);
    const std::string act_rep = pchat_ios_bubble_action(0, "reply");
    PCHAT_EXPECT(act_rep.starts_with("reply:"));

    PCHAT_EXPECT(pchat_ios_drop_file("file:///tmp/screenshot.png", 44000) == 1);
    PCHAT_EXPECT(pchat_ios_drop_file("../evil.sh", 100) == 0);
    const std::string ddj = pchat_ios_dropped_files_json();
    PCHAT_EXPECT(ddj.find("\"filename\":\"screenshot.png\"") != std::string::npos);
    pchat_ios_clear_dropped_files();
    PCHAT_EXPECT(std::string(pchat_ios_dropped_files_json()).find("\"count\":0") !=
                 std::string::npos);

    const std::string nj = pchat_ios_pending_notifications_json();
    PCHAT_EXPECT(nj.find("\"unread_count\"") != std::string::npos);
    PCHAT_EXPECT(std::string(pchat_ios_media_bytes_base64("mxc://missing/none")).empty());
  }

  return pchat::test::finish("m281_m282");
}
