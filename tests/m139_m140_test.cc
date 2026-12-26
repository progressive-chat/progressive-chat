// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 139 + Milestone 140 (78th Headless C++26 CTest Suite):
//   * M139: MSC2867 Mark Room as Unread (`m.marked_unread` in `/sync` + `/unread`),
//           MSC3030 Jump to Date (`/timestamp_to_event` + local timestamp lookup via `/jump-date`),
//           and MSC3489 Live Location Sharing (`m.beacon_info`, `m.beacon`, RFC 5870 `geo:` URI,
//           TTL expiration & `/beacon`)
//   * M140: Matrix v1.18 Trust & Safety — MSC4380 Invite Blocking (`m.invite_permission_config`),
//           MSC3847 + MSC2313 Policy Room glob invite filtering (`/invite-policy`),
//           MSC4151 + MSC4277 + MSC2414 Harmonized Room/User/Event Reporting (`/report-room`,
//           `/report-user`), and MSC4323 Account Suspension/Locking detection, `/doctor`,
//           `/` autocomplete, and Native C ABI (`pchat_ios_safety_beacons_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m139_m140;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.proto.matrix.client;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // -------------------------------------------------------------------------
  // 1. M139: MSC2867 Mark Unread + MSC3030 Jump to Date + MSC3489 Live Beacons
  // -------------------------------------------------------------------------
  {
    core::chat_store cs;
    const std::string sync_u =
        R"({"next_batch":"u1","rooms":{"join":{"!u:ex":{"account_data":{"events":[{"type":"m.marked_unread","content":{"unread":true}}]}}}}})";
    (void)proto::matrix::ingest_sync_response(cs, core::account_id{"m"}, "@me:ex", sync_u);
    const auto *ur = cs.find_room("!u:ex");
    PCHAT_EXPECT(ur && ur->marked_unread);

    const auto ureq = proto::matrix::build_marked_unread_request(
        "https://matrix.progressive.chat", "tok", "@me:ex", "!u:ex", false);
    PCHAT_EXPECT(ureq.method == "PUT" &&
                 ureq.url.ends_with("/account_data/m.marked_unread") &&
                 ureq.body.find("\"unread\":false") != std::string::npos);

    // MSC3030 Jump to Date
    const auto jreq = proto::matrix::build_timestamp_to_event_request(
        "https://matrix.progressive.chat", "tok", "!u:ex", 1700005000, "b");
    PCHAT_EXPECT(jreq.method == "GET" &&
                 jreq.url.find("/timestamp_to_event?ts=1700005000&dir=b") != std::string::npos);
    const auto jres = proto::matrix::parse_timestamp_to_event_response(
        R"({"event_id":"$ev-date","origin_server_ts":1700004999})");
    PCHAT_EXPECT(jres.ok && jres.event_id == "$ev-date" && jres.origin_server_ts == 1700004999);

    for (int i = 1; i <= 3; ++i) {
      core::timeline_event ev;
      ev.id = core::event_id{"$t" + std::to_string(i)};
      ev.room = core::room_id{"!u:ex"};
      ev.sender = core::user_id{"@me:ex"};
      ev.body = "msg";
      ev.origin_server_ts = i * 1000;
      cs.append_event(std::move(ev));
    }
    const auto loc_f = proto::matrix::find_local_event_near_timestamp(cs, "!u:ex", 1500, true);
    const auto loc_b = proto::matrix::find_local_event_near_timestamp(cs, "!u:ex", 2500, false);
    PCHAT_EXPECT(loc_f.has_value() && loc_f->event_id == "$t2");
    PCHAT_EXPECT(loc_b.has_value() && loc_b->event_id == "$t2");

    // MSC3489 Live Location Sharing
    const std::string guri = proto::matrix::format_geo_uri(52.520008, 13.404954, 12.5);
    const auto parsed_geo = proto::matrix::parse_beacon_geo_uri(guri);
    PCHAT_EXPECT(parsed_geo.has_value() && std::abs(parsed_geo->first - 52.520008) < 1e-4 &&
                 std::abs(parsed_geo->second - 13.404954) < 1e-4);
    PCHAT_EXPECT(!proto::matrix::parse_beacon_geo_uri("geo:999,0").has_value());

    proto::matrix::live_beacon_tracker bt;
    const std::string bid = bt.start_beacon("!u:ex", "@me:ex", "Evening walk", 60'000, 10'000);
    PCHAT_EXPECT(bt.active_count(20'000) == 1u);
    PCHAT_EXPECT(bt.record_ping(bid, 52.52, 13.40, 8.0, 25'000));
    PCHAT_EXPECT(!bt.record_ping(bid, 52.53, 13.41, 8.0, 90'000));  // expired after 70'000!
    PCHAT_EXPECT(bt.find(bid)->track.size() == 1u);
    const std::string binfo = proto::matrix::encode_beacon_info_json(*bt.find(bid));
    const std::string bping = proto::matrix::encode_beacon_ping_json(bid, bt.find(bid)->track[0]);
    PCHAT_EXPECT(binfo.find("\"live\":true") != std::string::npos);
    PCHAT_EXPECT(bping.find("\"geo:52.520000,13.400000") != std::string::npos);
  }

  // -------------------------------------------------------------------------
  // 2. M140: Matrix v1.18 Safety (MSC4380, MSC3847, MSC2313, MSC4151, MSC4277, MSC2414, MSC4323)
  // -------------------------------------------------------------------------
  {
    proto::matrix::invite_permission_config cfg;
    cfg.default_action = proto::matrix::invite_permission_level::block_unknown_senders;
    cfg.trusted_users.insert("@friend:good.org");
    cfg.trusted_servers.insert("progressive.chat");

    const std::vector<core::policy_rule_entry> rules = {
        {"server", "*.spam.evil", "m.ban", "Spam farm"},
        {"user", "@badbot:*", "m.ban", "Abuse bot"},
        {"room", "!phish*:evil.org", "m.ban", "Phishing"},
    };
    std::string reason;
    PCHAT_EXPECT(proto::matrix::should_block_invite(cfg, rules, "@x:sub.spam.evil", "!r:ex", &reason) &&
                 reason.find("MSC3847/MSC2313 server") != std::string::npos);
    PCHAT_EXPECT(proto::matrix::should_block_invite(cfg, rules, "@badbot:progressive.chat", "!r:ex", &reason));
    PCHAT_EXPECT(proto::matrix::should_block_invite(cfg, rules, "@stranger:random.net", "!r:ex", &reason) &&
                 reason.find("MSC4380") != std::string::npos);
    PCHAT_EXPECT(!proto::matrix::should_block_invite(cfg, rules, "@friend:good.org", "!ok:good.org"));
    PCHAT_EXPECT(!proto::matrix::should_block_invite(cfg, rules, "@alice:progressive.chat", "!ok:ex"));

    // MSC4151, MSC4277, MSC2414 harmonized reporting
    const auto rr = proto::matrix::build_report_room_request(
        "https://matrix.progressive.chat", "tok", "!bad:ex", "Spam room");
    const auto ru = proto::matrix::build_report_user_request(
        "https://matrix.progressive.chat", "tok", "@spam:ex", "Harassment");
    const auto re = proto::matrix::build_report_event_v118_request(
        "https://matrix.progressive.chat", "tok", "!bad:ex", "$ev1");
    PCHAT_EXPECT(rr.method == "POST" && rr.url.ends_with("/report"));
    PCHAT_EXPECT(ru.method == "POST" && ru.url.find("/_matrix/client/v3/users/") != std::string::npos);
    PCHAT_EXPECT(re.method == "POST" && re.body == "{}");  // MSC2414 optional reason/score

    // MSC4323 account lock/suspend detection
    PCHAT_EXPECT(proto::matrix::detect_msc4323_account_state(
                     403, R"({"errcode":"M_USER_SUSPENDED","error":"Account suspended"})") ==
                 proto::matrix::account_moderation_state::suspended);
    PCHAT_EXPECT(proto::matrix::detect_msc4323_account_state(
                     403, R"({"errcode":"M_USER_LOCKED","error":"Account locked"})") ==
                 proto::matrix::account_moderation_state::locked);
    PCHAT_EXPECT(proto::matrix::detect_msc4323_account_state(200, R"({"ok":true})") ==
                 proto::matrix::account_moderation_state::active);
  }

  // -------------------------------------------------------------------------
  // 3. Slash Commands, `/doctor`, `/` Autocomplete & Native C ABI
  // -------------------------------------------------------------------------
  core::chat_store store;
  const core::room_id rid{"!hq:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.protocol = core::protocol_kind::matrix;
    rs.name = "HQ";
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
    core::timeline_event ev;
    ev.id = core::event_id{"$ev-139"};
    ev.room = rid;
    ev.sender = core::user_id{"@me:progressive.chat"};
    ev.body = "hello";
    ev.origin_server_ts = 1700001000;
    store.append_event(std::move(ev));
  }

  wm::workspace_manager wm_mgr;
  wm_mgr.apply_chat_preset(rid.value);
  runtime::runtime_state rt;
  runtime::live_worker worker;

  PCHAT_EXPECT(runtime::handle_slash_command("/unread on", rid, store, rt, worker, &wm_mgr)
                   .message.find("UNREAD") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/jump-date 1700000500 f", rid, store, rt, worker, &wm_mgr)
                   .message.find("$ev-139") != std::string::npos);
  const auto bs =
      runtime::handle_slash_command("/beacon start 15 Commute", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(bs.handled && bs.message.find("id=$beacon-1") != std::string::npos);
  PCHAT_EXPECT(
      runtime::handle_slash_command("/beacon ping $beacon-1 48.8566 2.3522", rid, store, rt, worker,
                                    &wm_mgr)
          .message.find("geo:48.856600,2.352200") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/invite-policy block-unknown", rid, store, rt, worker,
                                             &wm_mgr)
                   .message.find("mode=block_unknown_senders") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/invite-policy check @stranger:evil.org", rid, store,
                                             rt, worker, &wm_mgr)
                   .message.find("BLOCKED") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/report-room Spam", rid, store, rt, worker, &wm_mgr)
                   .message.find("MSC4151 room report") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/report-user @bad:ex Abuse", rid, store, rt, worker,
                                             &wm_mgr)
                   .message.find("MSC4277 user report") != std::string::npos);

  const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
  PCHAT_EXPECT(doc.find("\"marked_unread_rooms\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"active_beacons\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"invite_policy_mode\":\"block_unknown_senders\"") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"safety_reports_filed\":2") != std::string::npos);

  const auto ac_u = core::autocomplete::complete_composer_input("/unre", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_u.items.empty() && ac_u.items.front().insert_text == "/unread");
  const auto ac_b = core::autocomplete::complete_composer_input("/beac", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_b.items.empty() && ac_b.items.front().insert_text == "/beacon");

  pchat_ios_engine_init();
  const std::string sb_json = pchat_ios_safety_beacons_json();
  PCHAT_EXPECT(sb_json.find("\"marked_unread_rooms\":") != std::string::npos &&
               sb_json.find("\"invite_policy_mode\":") != std::string::npos);

  worker.stop();
  return pchat::test::finish("m139_m140");
}
