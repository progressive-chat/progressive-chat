// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 137 + Milestone 138 (77th Headless C++26 CTest Suite):
//   * M137: Matrix v1.20 MSC4354 Sticky Events (`sticky_event_store` with 1ms..1h spec TTL
//           clamping, per-sender/key upsert, expiration & pruning, `/sticky`), MSC4310 MatrixRTC
//           `m.rtc.notify` / `m.rtc.decline` over sticky events (`/call notify|decline`), and
//           MSC4222 `state_after` `/sync` ingestion preserving Room v12 privileged creators
//   * M138: MSC4306 + MSC4308 Thread Subscriptions (manual/automatic subscriptions, PUT/DELETE
//           builders, Sliding Sync `extensions.thread_subscriptions` request & delta ingestion) +
//           MSC3771 + MSC3773 + MSC4103 Threaded Read Receipts (`m.read` / `m.read.private` with
//           `thread_id`) and independent per-thread unread counters (`/thread sub|unsub|subs|read`),
//           `/doctor`, `/` autocomplete, and Native C ABI (`pchat_ios_sticky_threads_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m137_m138;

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
  // 1. M137: MSC4354 Sticky Events + MSC4310 MatrixRTC Notify + MSC4222 state_after
  // -------------------------------------------------------------------------
  {
    PCHAT_EXPECT(proto::matrix::clamp_sticky_duration_ms(0) == proto::matrix::kStickyMinDurationMs);
    PCHAT_EXPECT(proto::matrix::clamp_sticky_duration_ms(9'999'999) ==
                 proto::matrix::kStickyMaxDurationMs);

    proto::matrix::sticky_event_store st;
    const std::string ev_json =
        R"({"event_id":"$st1","type":"m.rtc.member","sender":"@alice:ex","origin_server_ts":10000,"msc4354_sticky":{"duration_ms":30000},"content":{"sticky_key":"dev1","active":true}})";
    PCHAT_EXPECT(st.ingest_event_json("!hq:ex", ev_json, 10000));
    PCHAT_EXPECT(st.active_count(20000) == 1u);
    PCHAT_EXPECT(st.active_for_room("!hq:ex", 20000).size() == 1u);
    // After 10000 + 30000 = 40000ms, sticky event must expire cleanly!
    PCHAT_EXPECT(st.active_count(45000) == 0u);
    PCHAT_EXPECT(st.prune_expired(45000) == 1u);

    // MSC4310 MatrixRTC notify + decline over MSC4354 sticky transport
    proto::matrix::rtc_notify_event nev;
    nev.call_id = "call-137";
    nev.room_id = "!hq:ex";
    nev.sender = "@alice:ex";
    nev.intent = proto::matrix::rtc_notify_intent::ring;
    nev.mentioned_users = {"@bob:ex"};
    const auto nreq = proto::matrix::build_rtc_notify_sticky_request(
        "https://matrix.progressive.chat", "tok", nev, "tx-n1");
    PCHAT_EXPECT(nreq.method == "PUT" && nreq.url.find("/send/m.rtc.notify/tx-n1") != std::string::npos);
    PCHAT_EXPECT(nreq.body.find("\"msc4354_sticky\"") != std::string::npos);
    const auto parsed_n = proto::matrix::parse_rtc_notify_event_json(nreq.body);
    PCHAT_EXPECT(parsed_n.has_value() && parsed_n->call_id == "call-137" &&
                 parsed_n->intent == proto::matrix::rtc_notify_intent::ring &&
                 parsed_n->mentioned_users.size() == 1u);

    nev.intent = proto::matrix::rtc_notify_intent::decline;
    const auto dreq = proto::matrix::build_rtc_notify_sticky_request(
        "https://matrix.progressive.chat", "tok", nev, "tx-d1");
    PCHAT_EXPECT(dreq.url.find("/send/m.rtc.decline/tx-d1") != std::string::npos);

    // MSC4222 state_after in /sync
    const auto sreq =
        proto::matrix::build_sync_request_msc4222("https://matrix.progressive.chat", "tok", "b1");
    PCHAT_EXPECT(sreq.url.find("use_state_after=true") != std::string::npos);
    core::chat_store cs;
    const std::string sync_sa =
        R"({"next_batch":"b2","rooms":{"join":{"!sa:ex":{"state":{"events":[{"type":"m.room.create","state_key":"","sender":"@founder:ex","content":{"room_version":"12"}},{"type":"m.room.name","state_key":"","content":{"name":"Before"}}]},"state_after":{"events":[{"type":"m.room.name","state_key":"","content":{"name":"After-MSC4222"}},{"type":"m.room.power_levels","state_key":"","content":{"users":{"@admin:ex":100}}}]}}}}})";
    (void)proto::matrix::ingest_sync_response(cs, core::account_id{"m"}, "@founder:ex", sync_sa);
    const auto *sar = cs.find_room("!sa:ex");
    PCHAT_EXPECT(sar && sar->name == "After-MSC4222" &&
                 sar->powers.is_privileged_creator("@founder:ex") &&
                 sar->powers.level_of("@admin:ex") == 100);
  }

  // -------------------------------------------------------------------------
  // 2. M138: MSC4306 + MSC4308 Thread Subscriptions & MSC3771/3773/4103 Threaded Receipts
  // -------------------------------------------------------------------------
  {
    proto::matrix::multi_list_sliding_sync_controller ctrl;
    const auto req = ctrl.build_request("https://matrix.progressive.chat", "tok");
    PCHAT_EXPECT(req.body.find("\"thread_subscriptions\"") != std::string::npos);

    const auto sreq = proto::matrix::build_thread_subscribe_request(
        "https://matrix.progressive.chat", "tok", "!hq:ex", "$root1", "$ev2");
    const auto ureq = proto::matrix::build_thread_unsubscribe_request(
        "https://matrix.progressive.chat", "tok", "!hq:ex", "$root1");
    PCHAT_EXPECT(sreq.method == "PUT" && sreq.url.find("/thread/%24root1/subscription") != std::string::npos &&
                 sreq.body.find("\"automatic\":\"$ev2\"") != std::string::npos);
    PCHAT_EXPECT(ureq.method == "DELETE");

    proto::matrix::thread_subscription_store tss;
    const std::string ext_json =
        R"({"subscribed":{"!hq:ex":{"$t1":{"automatic":false},"$t2":{"automatic":true}}},"unsubscribed":{"!hq:ex":{"$t3":{}}}})";
    PCHAT_EXPECT(tss.ingest_msc4308_extension_json(ext_json, 5000) == 3u);
    PCHAT_EXPECT(tss.total_subscribed() == 2u);
    PCHAT_EXPECT(tss.state_of("!hq:ex", "$t1") == proto::matrix::thread_sub_state::subscribed_manual);
    PCHAT_EXPECT(tss.state_of("!hq:ex", "$t2") == proto::matrix::thread_sub_state::subscribed_automatic);
    PCHAT_EXPECT(!tss.is_subscribed("!hq:ex", "$t3"));

    // MSC3771 + MSC3773 + MSC4103 Threaded Read Receipts & independent unread counts
    proto::matrix::threaded_receipt_tracker trt;
    trt.record_thread_message("!hq:ex", "$t1", false);
    trt.record_thread_message("!hq:ex", "$t1", true);
    trt.record_thread_message("!hq:ex", "$t2", false);
    PCHAT_EXPECT(trt.unread_for_thread("!hq:ex", "$t1") == 2u);
    PCHAT_EXPECT(trt.unread_for_thread("!hq:ex", "$t2") == 1u);
    PCHAT_EXPECT(trt.total_unreads_in_room("!hq:ex") == 3u);
    trt.mark_thread_read("!hq:ex", "$t1", "$e99", true);
    PCHAT_EXPECT(trt.unread_for_thread("!hq:ex", "$t1") == 0u);
    PCHAT_EXPECT(trt.unread_for_thread("!hq:ex", "$t2") == 1u);
    const auto rreq = proto::matrix::build_threaded_receipt_request(
        "https://matrix.progressive.chat", "tok", "!hq:ex", "$e99", "$t1", true);
    PCHAT_EXPECT(rreq.method == "POST" && rreq.url.find("/receipt/m.read.private/") != std::string::npos &&
                 rreq.body.find("\"thread_id\":\"$t1\"") != std::string::npos);
  }

  // -------------------------------------------------------------------------
  // 3. Slash Commands (`/sticky`, `/call notify|decline`, `/thread sub|unsub|subs|read`),
  //    `/doctor`, `/` Autocomplete & Native C ABI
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

  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/sticky set m.rtc.member 120 {\"active\":true}", rid, store, rt, worker, &wm_mgr)
                   .message.find("MSC4354 sticky event set") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/call notify ring @bob:progressive.chat", rid, store, rt, worker, &wm_mgr)
                   .message.find("MSC4310 MatrixRTC ring sent") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/call decline call-137", rid, store, rt, worker, &wm_mgr)
                   .message.find("MSC4310 MatrixRTC decline sent") != std::string::npos);

  PCHAT_EXPECT(runtime::handle_slash_command("/thread sub $root-138", rid, store, rt, worker, &wm_mgr)
                   .message.find("MSC4306 subscribed") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/thread subs", rid, store, rt, worker, &wm_mgr)
                   .message.find("\"total_subscribed\":1") != std::string::npos);
  rt.thread_receipts.record_thread_message(rid.value, "$root-138", true);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/thread read $root-138 $ev-last private", rid, store, rt, worker, &wm_mgr)
                   .message.find("m.read.private") != std::string::npos);
  PCHAT_EXPECT(rt.thread_receipts.unread_for_thread(rid.value, "$root-138") == 0u);

  const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
  PCHAT_EXPECT(doc.find("\"sticky_events_active\":3") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"thread_subscriptions\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"rtc_notifications_sent\":2") != std::string::npos);

  const auto ac = core::autocomplete::complete_composer_input("/sticky", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac.items.empty() && ac.items.front().insert_text == "/sticky");

  pchat_ios_engine_init();
  const std::string st_json = pchat_ios_sticky_threads_json();
  PCHAT_EXPECT(st_json.find("\"sticky_events_active\":") != std::string::npos &&
               st_json.find("\"thread_subscriptions\":") != std::string::npos);

  worker.stop();
  return pchat::test::finish("m137_m138");
}
