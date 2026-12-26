// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 145 + Milestone 146 (81st Headless C++26 CTest Suite):
//   * M145: MSC3967 (no UIA on first cross-signing upload), MSC3827 (publicRooms room_types
//           filtering via `/public-rooms`), MSC3939 (account lock state), MSC4027 (animated
//           thumbnails), MSC4126 (rich `/context` + thread summary), MSC4142 (member summary)
//   * M146: Matrix v1.17 MSC4190 (Appservice device management) + MSC4326 (device masquerading
//           via `/as-device`), MSC4230 (encrypted event authenticity shield), MSC3903 (QR
//           Rendezvous v2 ECDH-v1), MSC4178 (voice/media transcriptions via `/transcribe`),
//           MSC4193 (knock expiry metadata) -> 80 Matrix MSCs total (`/msc-all`, C ABI)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m145_m146;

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
  // 1. M145: MSC3967, MSC3827, MSC3939, MSC4027, MSC4126, MSC4142
  // -------------------------------------------------------------------------
  {
    const auto r_first = proto::matrix::build_cross_signing_upload_request_msc3967(
        "https://matrix.progressive.chat", "tok", R"({"user_id":"@a:ex"})", true, "sess1");
    const auto r_replace = proto::matrix::build_cross_signing_upload_request_msc3967(
        "https://matrix.progressive.chat", "tok", R"({"user_id":"@a:ex"})", false, "sess1");
    PCHAT_EXPECT(r_first.body.find("\"auth\"") == std::string::npos);
    PCHAT_EXPECT(r_replace.body.find("\"auth\"") != std::string::npos);

    const auto pr = proto::matrix::build_filtered_public_rooms_request(
        "https://matrix.progressive.chat", "tok", {std::string("m.space")}, "cpp");
    PCHAT_EXPECT(pr.method == "POST" && pr.body.find("\"room_types\":[\"m.space\"]") != std::string::npos);

    const auto lk = proto::matrix::parse_msc3939_user_lock_state(
        R"({"user_id":"@spam:ex","locked":true,"deactivated":false})");
    PCHAT_EXPECT(lk.has_value() && lk->locked && !lk->deactivated);

    const auto th = proto::matrix::build_animated_thumbnail_request(
        "https://matrix.progressive.chat", "tok", "progressive.chat", "abc", 128, 128, true);
    PCHAT_EXPECT(th.url.find("animated=true") != std::string::npos);

    const auto ctx = proto::matrix::parse_msc4126_rich_context(
        R"({"event":{"event_id":"$e1","unsigned":{"m.relations":{"m.thread":{"count":7,"current_user_participated":true,"latest_event":{"event_id":"$e8"}}}}},"events_before":[{"event_id":"$e0"}],"events_after":[]})");
    PCHAT_EXPECT(ctx.ok && ctx.target_event_id == "$e1" && ctx.before_count == 1u &&
                 ctx.thread_reply_count == 7u && ctx.thread_participated &&
                 ctx.thread_latest_event_id == "$e8");

    const auto ms = proto::matrix::parse_msc4142_member_summary(
        R"({"m.joined_member_count":42,"m.invited_member_count":3,"org.matrix.msc4142.knocked_member_count":2,"org.matrix.msc4142.banned_member_count":1,"m.heroes":["@a:ex"]})");
    PCHAT_EXPECT(ms.joined == 42u && ms.invited == 3u && ms.knocked == 2u && ms.banned == 1u &&
                 ms.heroes.size() == 1u);
  }

  // -------------------------------------------------------------------------
  // 2. M146: MSC4190, MSC4326, MSC4230, MSC3903, MSC4178, MSC4193 + 80 MSC Catalog
  // -------------------------------------------------------------------------
  {
    auto cd = proto::matrix::build_msc4190_create_device_request(
        "https://matrix.progressive.chat", "as_tok", "@bridge_1:ex", "DEV1", "Bridge");
    proto::matrix::attach_msc4326_device_masquerade(cd, "@bridge_1:ex", "DEV1");
    PCHAT_EXPECT(cd.method == "POST" && cd.url.find("org.matrix.msc4326.device_id=DEV1") != std::string::npos);
    const auto dd = proto::matrix::build_msc4190_delete_device_request(
        "https://matrix.progressive.chat", "as_tok", "@bridge_1:ex", "DEV1");
    PCHAT_EXPECT(dd.method == "DELETE" && dd.url.find("/devices/DEV1?user_id=") != std::string::npos);

    PCHAT_EXPECT(proto::matrix::evaluate_msc4230_shield(true, true, true, false) ==
                 proto::matrix::msc4230_shield_state::verified_green);
    PCHAT_EXPECT(proto::matrix::evaluate_msc4230_shield(true, true, false, false) ==
                 proto::matrix::msc4230_shield_state::tofu_grey);
    PCHAT_EXPECT(proto::matrix::evaluate_msc4230_shield(true, false, false, false) ==
                 proto::matrix::msc4230_shield_state::unverified_warning);
    PCHAT_EXPECT(proto::matrix::evaluate_msc4230_shield(false, true, true, true) ==
                 proto::matrix::msc4230_shield_state::authenticity_broken_red);

    proto::matrix::msc3903_rendezvous_v2 rv2;
    rv2.key_b64 = "x25519pub_demo";
    rv2.transport_url = "https://rz.progressive.chat/ch/1";
    const std::string rv_j = proto::matrix::encode_msc3903_rendezvous_v2_json(rv2);
    const auto prv = proto::matrix::parse_msc3903_rendezvous_v2_json(rv_j);
    PCHAT_EXPECT(prv.has_value() && prv->key_b64 == "x25519pub_demo" &&
                 prv->transport_url == "https://rz.progressive.chat/ch/1");

    proto::matrix::msc4178_transcription tr{"en", "Hello C++26", {{0, 1200, "Hello C++26"}}};
    const auto ptr =
        proto::matrix::parse_msc4178_transcription_json(proto::matrix::encode_msc4178_transcription_json(tr));
    PCHAT_EXPECT(ptr.has_value() && ptr->language == "en" && ptr->full_text == "Hello C++26" &&
                 ptr->segments.size() == 1u);

    const auto km = proto::matrix::parse_msc4193_knock_json(
        "@new:ex", proto::matrix::encode_msc4193_knock_json({"@new:ex", "Let me in", 5000}));
    PCHAT_EXPECT(km.reason == "Let me in" && !km.is_expired(3000) && km.is_expired(6000));

    PCHAT_EXPECT(proto::matrix::total_implemented_msc_count() == 80u);
  }

  // -------------------------------------------------------------------------
  // 3. Slash Commands, `/doctor`, `/` Autocomplete & C ABI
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

  PCHAT_EXPECT(runtime::handle_slash_command("/public-rooms spaces linux", rid, store, rt, worker, &wm_mgr)
                   .message.find("\"m.space\"") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/transcribe en Voice note OK", rid, store, rt, worker, &wm_mgr)
                   .message.find("m.transcription") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/as-device create @b:ex D1", rid, store, rt, worker, &wm_mgr)
                   .message.find("MSC4190+MSC4326") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/msc-all", rid, store, rt, worker, &wm_mgr)
                   .message.find("80 MSCs implemented") != std::string::npos);

  const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
  PCHAT_EXPECT(doc.find("\"msc_total_implemented\":80") != std::string::npos);

  const auto ac = core::autocomplete::complete_composer_input("/msc-a", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac.items.empty() && ac.items.front().insert_text == "/msc-all");

  pchat_ios_engine_init();
  const std::string c80 = pchat_ios_msc80_catalog_json();
  PCHAT_EXPECT(c80.find("\"total_implemented\":80") != std::string::npos);

  worker.stop();
  return pchat::test::finish("m145_m146");
}
