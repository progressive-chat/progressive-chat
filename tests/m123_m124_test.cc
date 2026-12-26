// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 123 + Milestone 124 (70th Headless C++26 CTest Suite):
//   * M123: Pure C++26 XMPP OMEMO 2 (XEP-0384 Stateful Double Ratchet + X3DH + Ed25519 SPK
//           verification + Skipped Out-Of-Order Keys + Replay Defense) + XEP-0420 SCE
//           (<envelope xmlns='urn:xmpp:sce:1'> with anti-spoofing affix checks) + BTBV/TOFU
//           Trust Store (`/xmpp omemo init|fingerprint|encrypt|trust|untrust|status`)
//   * M124: Matrix MSC4186 Multi-List Simplified Sliding Sync (`invites`, `dms`, `all_rooms`
//           differential SYNC/INSERT/DELETE/INVALIDATE ops, monotonic `txn_id`, `M_UNKNOWN_POS`
//           cursor reset, automatic HTTP 404/`M_UNRECOGNIZED` -> `/v3/sync` fallback via
//           `/sync-mode`), `/doctor`, `/` autocomplete, and Native C ABI
//           (`pchat_ios_omemo2_status_json`, `pchat_ios_sliding_sync_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m123_m124;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.proto.xmpp.client;
import pchat.proto.matrix.client;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // -------------------------------------------------------------------------
  // 1. M123: XEP-0420 SCE Anti-Spoofing + XEP-0384 OMEMO 2 Double Ratchet + BTBV Trust
  // -------------------------------------------------------------------------
  {
    const std::string sce = proto::xmpp::build_sce_envelope_xml(
        "Hello OMEMO 2 & SCE!", "alice@progressive.chat", "bob@progressive.chat",
        "2026-12-26T13:00:00Z", 24);
    const auto ok_sce = proto::xmpp::parse_and_verify_sce_envelope(
        sce, "alice@progressive.chat", "bob@progressive.chat");
    PCHAT_EXPECT(ok_sce.has_value() && ok_sce->body == "Hello OMEMO 2 & SCE!" &&
                 ok_sce->from_jid == "alice@progressive.chat" &&
                 ok_sce->to_jid == "bob@progressive.chat" && ok_sce->rpad_bytes >= 16u);
    // Spoofed sender or recipient must be rejected per XEP-0420 Section 4.2
    PCHAT_EXPECT(!proto::xmpp::parse_and_verify_sce_envelope(
                      sce, "mallory@evil.example", "bob@progressive.chat")
                      .has_value());
    PCHAT_EXPECT(!proto::xmpp::parse_and_verify_sce_envelope(
                      sce, "alice@progressive.chat", "charlie@progressive.chat")
                      .has_value());
  }

  {
    const auto alice = proto::xmpp::omemo2_identity::generate("alice@progressive.chat", 1001, 4);
    const auto bob = proto::xmpp::omemo2_identity::generate("bob@progressive.chat", 2002, 4);
    auto bob_bundle = bob.public_bundle(1);
    PCHAT_EXPECT(proto::xmpp::verify_omemo2_bundle(bob_bundle));
    PCHAT_EXPECT(alice.fingerprint_hex().size() == 64u &&
                 alice.fingerprint_hex() != bob.fingerprint_hex());

    // Tampered Ed25519 SPK signature must be rejected by X3DH initiation
    auto bad_bundle = bob_bundle;
    bad_bundle.spk_sig[0] ^= 0x55u;
    PCHAT_EXPECT(!proto::xmpp::verify_omemo2_bundle(bad_bundle));
    PCHAT_EXPECT(!proto::xmpp::omemo2_ratchet_session::initiate_x3dh(alice, bad_bundle).has_value());

    // Valid X3DH handshake + multi-turn Double Ratchet + out-of-order skipped keys + replay defense
    auto a_sess = proto::xmpp::omemo2_ratchet_session::initiate_x3dh(alice, bob_bundle);
    PCHAT_EXPECT(a_sess.has_value());
    const auto m0 = a_sess->encrypt("msg-0");
    const auto m1 = a_sess->encrypt("msg-1-out-of-order");
    const auto m2 = a_sess->encrypt("msg-2");
    PCHAT_EXPECT(m0 && m1 && m2 && m0->is_prekey && !m1->is_prekey && m0->used_opk_id == 1u);

    auto b_sess = proto::xmpp::omemo2_ratchet_session::respond_x3dh(
        bob, alice.bare_jid, alice.device_id, m0->initiator_ik_pub, m0->initiator_ek_pub,
        m0->used_opk_id);
    PCHAT_EXPECT(b_sess.has_value());

    // Deliver #0, then #2 before #1 (skipped key cached), then #1, then replay #1 (must fail!)
    PCHAT_EXPECT(b_sess->decrypt(*m0).value_or("") == "msg-0");
    PCHAT_EXPECT(b_sess->decrypt(*m2).value_or("") == "msg-2");
    PCHAT_EXPECT(b_sess->skipped_key_count() == 1u);
    PCHAT_EXPECT(b_sess->decrypt(*m1).value_or("") == "msg-1-out-of-order");
    PCHAT_EXPECT(b_sess->skipped_key_count() == 0u);
    PCHAT_EXPECT(!b_sess->decrypt(*m1).has_value());  // Replay blocked!

    // Tampered ciphertext must fail HMAC authentication
    auto bad_m = *a_sess->encrypt("tamper-check");
    bad_m.ciphertext[0] ^= 0x01u;
    PCHAT_EXPECT(!b_sess->decrypt(bad_m).has_value());

    // Reverse turn (Bob -> Alice) triggers DH ratchet step on Alice, then Alice -> Bob back again
    const auto reply_xml = b_sess->encrypt_sce_stanza(
        bob.bare_jid, alice.bare_jid, bob.device_id, "st-b1", "Bob ratchet reply!");
    PCHAT_EXPECT(reply_xml.has_value() &&
                 reply_xml->find("urn:xmpp:omemo:2") != std::string::npos);
    const auto dec_reply =
        a_sess->decrypt_sce_stanza(*reply_xml, bob.bare_jid, alice.bare_jid);
    PCHAT_EXPECT(dec_reply.has_value() && dec_reply->body == "Bob ratchet reply!");
    PCHAT_EXPECT(a_sess->dh_ratchet_steps() >= 1u && b_sess->dh_ratchet_steps() >= 1u);

    const auto a_back = a_sess->encrypt_sce_stanza(
        alice.bare_jid, bob.bare_jid, alice.device_id, "st-a2", "Post-compromise secure!");
    PCHAT_EXPECT(a_back.has_value());
    const auto dec_back = b_sess->decrypt_sce_stanza(*a_back, alice.bare_jid, bob.bare_jid);
    PCHAT_EXPECT(dec_back.has_value() && dec_back->body == "Post-compromise secure!");

    // BTBV / TOFU Trust Store + Identity Key Change Alarm
    proto::xmpp::omemo2_trust_store ts;
    PCHAT_EXPECT(ts.observe_device(bob.bare_jid, bob.device_id, bob_bundle.fingerprint_hex()) ==
                 proto::xmpp::omemo2_trust_level::tofu_blind_trusted);
    PCHAT_EXPECT(ts.can_encrypt_to(bob.bare_jid, bob.device_id));
    PCHAT_EXPECT(ts.set_trust(bob.bare_jid, bob.device_id, proto::xmpp::omemo2_trust_level::verified));
    PCHAT_EXPECT(ts.trust_of(bob.bare_jid, bob.device_id) == proto::xmpp::omemo2_trust_level::verified);
    // MITM key change must immediately flip trust to IDENTITY_CHANGED and block encryption
    PCHAT_EXPECT(ts.observe_device(bob.bare_jid, bob.device_id, "deadbeef0000") ==
                 proto::xmpp::omemo2_trust_level::identity_changed);
    PCHAT_EXPECT(!ts.can_encrypt_to(bob.bare_jid, bob.device_id));
  }

  // -------------------------------------------------------------------------
  // 2. M124: Matrix MSC4186 Multi-List Sliding Sync + M_UNKNOWN_POS + Auto-Fallback
  // -------------------------------------------------------------------------
  {
    proto::matrix::multi_list_sliding_sync_controller ctrl;
    PCHAT_EXPECT(ctrl.mode() == proto::matrix::sync_transport_mode::sliding_msc4186);
    PCHAT_EXPECT(ctrl.list_count() == 3u);
    PCHAT_EXPECT(ctrl.set_list_ranges("dms", {{0, 9}, {10, 19}}));

    const std::vector<std::string> subs = {"!hq:ex"};
    const auto req = ctrl.build_request("https://matrix.progressive.chat/", "tok123", subs, 15000);
    PCHAT_EXPECT(req.method == "POST");
    PCHAT_EXPECT(req.url.find("org.matrix.simplified_msc3575/sync") != std::string::npos);
    PCHAT_EXPECT(req.body.find("\"invites\"") != std::string::npos &&
                 req.body.find("\"dms\"") != std::string::npos &&
                 req.body.find("\"all_rooms\"") != std::string::npos &&
                 req.body.find("\"txn_id\":\"ss-1\"") != std::string::npos &&
                 req.body.find("\"room_subscriptions\"") != std::string::npos);

    core::chat_store cs;
    const std::string delta1 =
        R"({"pos":"pos-1","txn_id":"ss-1","lists":{"invites":{"count":1,"ops":[{"op":"SYNC","range":[0,0],"room_ids":["!inv1:ex"]}]},"dms":{"count":2,"ops":[{"op":"SYNC","range":[0,1],"room_ids":["!dm1:ex","!dm2:ex"]}]},"all_rooms":{"count":3,"ops":[{"op":"SYNC","range":[0,1],"room_ids":["!hq:ex","!dev:ex"]},{"op":"INSERT","index":0,"room_id":"!urgent:ex"}]}},"rooms":{"!hq:ex":{"name":"Progressive HQ","notification_count":3,"highlight_count":1,"timeline":[{"event_id":"$e124","type":"m.room.message","sender":"@alice:ex","origin_server_ts":1700001,"content":{"body":"Multi-list delta OK"}}]}}})";
    const auto out1 = ctrl.ingest_multi_list(cs, core::account_id{"m1"}, "@me:ex", delta1);
    PCHAT_EXPECT(out1.ok && out1.pos == "pos-1" && out1.lists_updated == 3u &&
                 out1.ops_applied == 4u && out1.rooms_updated == 1u && out1.events_added == 1u);
    const auto *all_v = ctrl.view_of("all_rooms");
    PCHAT_EXPECT(all_v && all_v->ordered_rooms.size() == 3u &&
                 all_v->ordered_rooms[0] == "!urgent:ex" && all_v->ordered_rooms[1] == "!hq:ex");
    const auto *hq = cs.find_room("!hq:ex");
    PCHAT_EXPECT(hq && hq->name == "Progressive HQ" && hq->unread_count == 3u &&
                 hq->highlight_count == 1u);

    // DELETE + INVALIDATE ops on delta2
    const std::string delta2 =
        R"({"pos":"pos-2","lists":{"all_rooms":{"count":2,"ops":[{"op":"DELETE","index":0},{"op":"INVALIDATE","range":[1,1]}]}}})";
    const auto out2 = ctrl.ingest_multi_list(cs, core::account_id{"m1"}, "@me:ex", delta2);
    PCHAT_EXPECT(out2.ok && out2.pos == "pos-2" && out2.ops_applied == 2u);
    PCHAT_EXPECT(all_v->ordered_rooms.size() == 2u && all_v->ordered_rooms[0] == "!hq:ex" &&
                 all_v->ordered_rooms[1].empty());

    // M_UNKNOWN_POS resets cursor without leaving sliding sync
    const auto a1 = ctrl.on_http_error(400, "M_UNKNOWN_POS");
    PCHAT_EXPECT(a1 == proto::matrix::multi_list_sliding_sync_controller::error_action::reset_pos_retry_sliding);
    PCHAT_EXPECT(ctrl.pos().empty() && ctrl.pos_reset_count() == 1u &&
                 ctrl.mode() == proto::matrix::sync_transport_mode::sliding_msc4186);

    // HTTP 404 / M_UNRECOGNIZED triggers automatic fallback to classic /v3/sync
    const auto a2 = ctrl.on_http_error(404, "M_UNRECOGNIZED");
    PCHAT_EXPECT(a2 == proto::matrix::multi_list_sliding_sync_controller::error_action::fallback_to_classic_v3);
    PCHAT_EXPECT(ctrl.mode() == proto::matrix::sync_transport_mode::classic_v3 &&
                 ctrl.fallback_count() == 1u);
  }

  // -------------------------------------------------------------------------
  // 3. Slash Commands (`/xmpp omemo`, `/sync-mode`), `/doctor`, Autocomplete & C ABI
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
                   "/xmpp omemo init anton@progressive.chat", rid, store, rt, worker, &wm_mgr)
                   .message.find("OMEMO 2 (XEP-0384/0420) identity ready") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/xmpp omemo fingerprint", rid, store, rt, worker, &wm_mgr)
                   .message.find("OMEMO 2 Fingerprint") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/xmpp omemo encrypt M123 SCE Live", rid, store, rt, worker, &wm_mgr)
                   .message.find("VERIFIED") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/xmpp omemo trust bob@progressive.chat 4242", rid, store, rt, worker, &wm_mgr)
                   .message.find("VERIFIED") != std::string::npos);

  PCHAT_EXPECT(runtime::handle_slash_command("/sync-mode test", rid, store, rt, worker, &wm_mgr)
                   .message.find("VERIFIED") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/sync-mode lists", rid, store, rt, worker, &wm_mgr)
                   .message.find("\"all_rooms\"") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/sync-mode fallback", rid, store, rt, worker, &wm_mgr)
                   .message.find("mode=classic_v3") != std::string::npos);
  PCHAT_EXPECT(!rt.prefer_sliding_sync);
  PCHAT_EXPECT(runtime::handle_slash_command("/sync-mode sliding", rid, store, rt, worker, &wm_mgr)
                   .message.find("sliding_msc4186") != std::string::npos);
  PCHAT_EXPECT(rt.prefer_sliding_sync);

  const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
  PCHAT_EXPECT(doc.find("\"omemo2_sessions\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"omemo2_sce_verified\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"sliding_sync_mode\":\"sliding_msc4186\"") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"sliding_sync_lists\":3") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"sliding_sync_fallbacks\":1") != std::string::npos);

  const auto ac = core::autocomplete::complete_composer_input("/sync-m", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac.items.empty() && ac.items.front().insert_text == "/sync-mode");

  pchat_ios_engine_init();
  const std::string om_json = pchat_ios_omemo2_status_json();
  PCHAT_EXPECT(om_json.find("\"initialized\":true") != std::string::npos &&
               om_json.find("\"fingerprint\":") != std::string::npos);
  const std::string ss_json = pchat_ios_sliding_sync_json();
  PCHAT_EXPECT(ss_json.find("\"mode\":\"sliding_msc4186\"") != std::string::npos &&
               ss_json.find("\"list_count\":3") != std::string::npos);
  const std::string tab1 = pchat_ios_inspector_tab_text(1);
  const std::string tab3 = pchat_ios_inspector_tab_text(3);
  PCHAT_EXPECT(tab1.find("XMPP OMEMO 2 (XEP-0384/0420):") != std::string::npos);
  PCHAT_EXPECT(tab3.find("MSC4186 Sliding Sync:") != std::string::npos);

  worker.stop();
  return pchat::test::finish("m123_m124");
}
