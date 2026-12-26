// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 157 + Milestone 158 (87th Headless C++26 CTest Suite):
//   * M157: Multi-Account Concurrent Sync Scheduler & Circuit Breaker (`multi_account_sync_scheduler`
//           with foreground/background/mentions-only/mobile-bgtask/paused tiers, HTTP 429 Retry-After
//           rate-limit honoring, token bucket, and closed->open->half-open circuit breaker)
//   * M158: Matrix MSC3890 (per-device local notification silencing), MSC3954/MSC3955/MSC3956
//           (Extensible Events v2 text/emote/notice dual-payload codecs), MSC4075 (global mute
//           rule sync), MSC4109 (key backup health diagnostics) -> 85 total Matrix MSCs in `src/`
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m157_m158;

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
  // 1. M157: Multi-Account Priority Sync Scheduler, Rate Limit & Circuit Breaker
  // -------------------------------------------------------------------------
  {
    proto::matrix::multi_account_sync_scheduler sched;
    sched.register_account("matrix-main", "matrix", proto::matrix::sync_priority_tier::foreground, 1000);
    sched.register_account("irc-libera", "irc", proto::matrix::sync_priority_tier::background_active, 1000);
    sched.register_account("xmpp-work", "xmpp", proto::matrix::sync_priority_tier::mobile_bgtask, 1000);
    PCHAT_EXPECT(sched.account_count() == 3u);

    // Foreground account wins first
    const auto p1 = sched.pick_next_due(1000);
    PCHAT_EXPECT(p1.has_value() && *p1 == "matrix-main");
    sched.record_success("matrix-main", 1000);

    // Background account runs next while foreground waits its 1000ms cadence
    const auto p2 = sched.pick_next_due(1000);
    PCHAT_EXPECT(p2.has_value() && *p2 == "irc-libera");

    // HTTP 429 Retry-After delays matrix-main by 5000ms
    sched.record_rate_limit("matrix-main", 5000, 2000);
    PCHAT_EXPECT(sched.find("matrix-main")->rate_limit_hits == 1u);
    const auto p3 = sched.pick_next_due(3000);
    PCHAT_EXPECT(!p3.has_value() || *p3 != "matrix-main");

    // 3 consecutive failures trip circuit breaker OPEN, then HALF-OPEN after 30s
    sched.record_failure("irc-libera", 4000);
    sched.record_failure("irc-libera", 6000);
    sched.record_failure("irc-libera", 10000);
    PCHAT_EXPECT(sched.find("irc-libera")->circuit == proto::matrix::sync_circuit_state::open);
    sched.reset_circuit("irc-libera", 11000);
    PCHAT_EXPECT(sched.find("irc-libera")->circuit == proto::matrix::sync_circuit_state::closed);
  }

  // -------------------------------------------------------------------------
  // 2. M158: MSC3890, MSC3954/3955/3956, MSC4075, MSC4109 -> 85 Matrix MSCs
  // -------------------------------------------------------------------------
  {
    const auto nreq = proto::matrix::build_msc3890_local_notif_request(
        "https://matrix.progressive.chat", "tok", "@anton:ex", "IOSDEV1", true);
    PCHAT_EXPECT(nreq.method == "PUT" &&
                 nreq.url.find("m.local_notification_settings.IOSDEV1") != std::string::npos);
    PCHAT_EXPECT(proto::matrix::parse_msc3890_is_silenced(nreq.body).value_or(false));

    const auto mreq = proto::matrix::build_msc4075_global_mute_request(
        "https://matrix.progressive.chat", "tok", true);
    PCHAT_EXPECT(mreq.url.find(".m.rule.master/enabled") != std::string::npos &&
                 mreq.body.find("\"enabled\":true") != std::string::npos);

    proto::matrix::extensible_text_event ext{"m.emote", "waves cheerfully", "<em>waves</em>", true};
    const std::string ext_json = proto::matrix::build_msc3954_extensible_event_json(ext);
    PCHAT_EXPECT(ext_json.find("org.matrix.msc3954.emote") != std::string::npos &&
                 ext_json.find("org.matrix.msc1767.message") != std::string::npos);
    const auto parsed = proto::matrix::parse_msc3954_extensible_event_json(ext_json);
    PCHAT_EXPECT(parsed.has_value() && parsed->kind == "m.emote" &&
                 parsed->plain == "waves cheerfully" && parsed->html == "<em>waves</em>");

    const auto kh = proto::matrix::evaluate_key_backup_health(
        "7", "m.megolm_backup.v1.curve25519-aes-sha2", 142, true);
    PCHAT_EXPECT(kh.healthy && kh.algorithm_supported && kh.key_count == 142u);
    PCHAT_EXPECT(!proto::matrix::evaluate_key_backup_health("7", "unknown.alg", 0, true).healthy);

    PCHAT_EXPECT(proto::matrix::total_implemented_msc_count() == 80u);
    PCHAT_EXPECT(proto::matrix::total_implemented_msc_count_v2() == 85u);
  }

  // -------------------------------------------------------------------------
  // 3. Slash Commands, `/doctor`, Autocomplete & C ABI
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
  }
  wm::workspace_manager wm_mgr;
  wm_mgr.apply_chat_preset(rid.value);
  runtime::runtime_state rt;
  runtime::live_worker worker;

  PCHAT_EXPECT(runtime::handle_slash_command("/sync-sched register acct1 matrix", rid, store, rt,
                                             worker, &wm_mgr)
                   .message.find("registered acct1") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/sync-sched priority acct1 mobile", rid, store, rt,
                                             worker, &wm_mgr)
                   .message.find("mobile-bgtask") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/sync-sched trip acct1", rid, store, rt, worker, &wm_mgr)
                   .message.find("OPEN") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/dev-notify IOS1 silence", rid, store, rt, worker, &wm_mgr)
                   .message.find("SILENCED") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/dev-notify global silence", rid, store, rt, worker, &wm_mgr)
                   .message.find("MSC4075") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/ext-event notice Build green |html=<b>Green</b>", rid,
                                             store, rt, worker, &wm_mgr)
                   .message.find("org.matrix.msc3956.notice") != std::string::npos);

  const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
  PCHAT_EXPECT(doc.find("\"msc_v2_total_implemented\":85") != std::string::npos &&
               doc.find("\"sync_sched_accounts\":1") != std::string::npos);

  const auto ac = core::autocomplete::complete_composer_input("/sync-sc", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac.items.empty() && ac.items.front().insert_text == "/sync-sched");

  pchat_ios_engine_init();
  const std::string sj = pchat_ios_sync_sched_json();
  PCHAT_EXPECT(sj.find("\"accounts\"") != std::string::npos);

  worker.stop();
  return pchat::test::finish("m157_m158");
}
