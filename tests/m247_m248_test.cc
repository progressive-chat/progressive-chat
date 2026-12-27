// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 247 + Milestone 248 (132nd Headless C++26 CTest Suite):
//   * M247: Live Matrix Homeserver Interop Runner (activates automatically when
//           `PCHAT_MATRIX_INTEROP_URL` is set in `.github/workflows/matrix-interop.yml`
//           against a real Tuwunel/Conduit/Synapse Docker homeserver: real `/versions`,
//           2-user registration, `/keys/upload`, E2EE `/createRoom` + `/join`,
//           `e2ee_auto_manager` `/keys/query` -> `/keys/claim` -> Olm `/sendToDevice` ->
//           Megolm `/send/m.room.encrypted`, live `/sync` Olm+Megolm decryption, and
//           MSC3916 AES-256-CTR encrypted media upload/download)
//   * M248: 68-Pillar SOTA Matrix Release Readiness Gate v15
//           (`/release-gate v15 [json]`, `/release-report v15`, `/doctor`, C ABI)
module;
#include <cstdlib>
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m247_m248;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.crypto.curve25519;
import pchat.crypto.olm;
import pchat.crypto.verification;
import pchat.net.url;
import pchat.net.http;
import pchat.net.transport;
import pchat.proto.matrix.client;
import pchat.proto.matrix.media;
import pchat.proto.matrix.rtc;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

namespace {

std::optional<std::pair<std::string, std::string>> register_interop_user(
    std::string_view hs, std::string_view username, std::string_view password,
    std::string_view device_id, std::string &out_user_id) {
  core::json::object auth;
  auth.insert_or_assign("type", core::json::value("m.login.dummy"));
  core::json::object body;
  body.insert_or_assign("username", core::json::value(std::string(username)));
  body.insert_or_assign("password", core::json::value(std::string(password)));
  body.insert_or_assign("device_id", core::json::value(std::string(device_id)));
  body.insert_or_assign("auth", core::json::value(std::move(auth)));

  net::http_request req;
  req.method = "POST";
  req.url = std::string(hs) + "/_matrix/client/v3/register";
  req.headers.push_back({"Content-Type", "application/json"});
  req.body = core::json::dump_canonical(core::json::value(std::move(body)));
  const auto resp = net::perform_http(req);
  if (!resp.ok())
    return std::nullopt;
  const auto doc = core::json::parse(resp.body);
  if (!doc || !doc->is_object())
    return std::nullopt;
  out_user_id = std::string(doc->string_at("user_id", ""));
  const std::string tok(doc->string_at("access_token", ""));
  const std::string did(doc->string_at("device_id", device_id));
  if (out_user_id.empty() || tok.empty())
    return std::nullopt;
  return std::pair{tok, did};
}

void run_live_homeserver_interop(std::string_view raw_hs) {
  std::string hs(raw_hs);
  while (!hs.empty() && hs.back() == '/')
    hs.pop_back();

  // 1. Verify live homeserver `/_matrix/client/versions`.
  net::http_request vreq;
  vreq.method = "GET";
  vreq.url = hs + "/_matrix/client/versions";
  const auto vresp = net::perform_http(vreq);
  PCHAT_EXPECT(vresp.ok() && vresp.body.find("\"versions\"") != std::string::npos);

  // 2. Register two real Matrix users (Alice & Bob) with unique suffix.
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  std::string alice_uid, bob_uid;
  const auto alice_auth =
      register_interop_user(hs, "alice_" + std::to_string(stamp % 100000), "pchat_pw_1",
                            "ALICE_PCHAT", alice_uid);
  const auto bob_auth =
      register_interop_user(hs, "bob_" + std::to_string(stamp % 100000), "pchat_pw_2",
                            "BOB_PCHAT", bob_uid);
  PCHAT_EXPECT(alice_auth.has_value() && bob_auth.has_value());

  // 3. Upload real Curve25519 + Ed25519 + signed One-Time Keys for both users.
  auto alice_olm = crypto::olm::olm_account::create();
  auto bob_olm = crypto::olm::olm_account::create();
  const auto a_otks = alice_olm.generate_one_time_keys(5u);
  const auto b_otks = bob_olm.generate_one_time_keys(5u);
  PCHAT_EXPECT(net::perform_http(proto::matrix::build_keys_upload_request(
                                     hs, alice_auth->first, alice_uid, alice_auth->second,
                                     alice_olm, a_otks))
                   .ok());
  PCHAT_EXPECT(net::perform_http(proto::matrix::build_keys_upload_request(
                                     hs, bob_auth->first, bob_uid, bob_auth->second, bob_olm, b_otks))
                   .ok());

  // 4. Alice creates an E2EE room inviting Bob; Bob joins!
  net::http_request cr;
  cr.method = "POST";
  cr.url = hs + "/_matrix/client/v3/createRoom";
  cr.headers.push_back({"Authorization", "Bearer " + alice_auth->first});
  cr.headers.push_back({"Content-Type", "application/json"});
  cr.body = R"({"preset":"private_chat","invite":[")" + bob_uid +
            R"("],"initial_state":[{"type":"m.room.encryption","state_key":"","content":{"algorithm":"m.megolm.v1.aes-sha2"}}]})";
  const auto cresp = net::perform_http(cr);
  PCHAT_EXPECT(cresp.ok());
  const auto cdoc = core::json::parse(cresp.body);
  const std::string rid = cdoc ? std::string(cdoc->string_at("room_id", "")) : std::string{};
  PCHAT_EXPECT(!rid.empty());

  net::http_request jr;
  jr.method = "POST";
  jr.url = hs + "/_matrix/client/v3/rooms/" + net::url_encode(rid) + "/join";
  jr.headers.push_back({"Authorization", "Bearer " + bob_auth->first});
  jr.headers.push_back({"Content-Type", "application/json"});
  jr.body = "{}";
  PCHAT_EXPECT(net::perform_http(jr).ok());

  // 5. Alice runs `e2ee_auto_manager` against real homeserver: query -> claim -> Olm -> Megolm!
  proto::matrix::e2ee_auto_manager amgr;
  amgr.configure(hs, alice_auth->first, alice_uid, alice_auth->second);
  const std::vector<std::string> members = {alice_uid, bob_uid};
  amgr.set_room_members(rid, members);
  proto::matrix::megolm_keyring akr;

  const auto s1 = amgr.prepare_encrypted_send(rid, "interop_t1", "Live Homeserver E2EE OK!",
                                              alice_olm, akr);
  PCHAT_EXPECT(s1.needs_keys_query && s1.keys_query_req.has_value());
  const auto qh = net::perform_http(*s1.keys_query_req);
  PCHAT_EXPECT(qh.ok() && amgr.ingest_keys_query(qh.body) >= 1u);

  const auto s2 = amgr.prepare_encrypted_send(rid, "interop_t1", "Live Homeserver E2EE OK!",
                                              alice_olm, akr);
  PCHAT_EXPECT(s2.needs_keys_claim && s2.keys_claim_req.has_value());
  const auto ch = net::perform_http(*s2.keys_claim_req);
  PCHAT_EXPECT(ch.ok() && amgr.ingest_keys_claim(ch.body) >= 1u);

  const auto s3 = amgr.prepare_encrypted_send(rid, "interop_t1", "Live Homeserver E2EE OK!",
                                              alice_olm, akr);
  PCHAT_EXPECT(s3.key_share_to_device_req.has_value() && s3.send_event_req.has_value());
  PCHAT_EXPECT(net::perform_http(*s3.key_share_to_device_req).ok());
  PCHAT_EXPECT(net::perform_http(*s3.send_event_req).ok());

  // 6. Bob runs real `/sync`, decrypts Alice's Olm `m.room_key` & Megolm message!
  core::chat_store bob_store;
  proto::matrix::megolm_keyring bkr;
  const auto bsync_http = net::perform_http(
      proto::matrix::build_sync_request(hs, bob_auth->first, "", 3000));
  PCHAT_EXPECT(bsync_http.ok());
  const auto bout = proto::matrix::ingest_sync_response(
      bob_store, core::account_id{"interop"}, bob_uid, bsync_http.body, nullptr, &bkr, &bob_olm);
  PCHAT_EXPECT(bout.ok && bout.decrypted_events >= 1u);

  // 7. Encrypted attachment upload & MSC3916 authenticated download + SHA-256/AES-256-CTR decrypt!
  const std::string payload = "Live Homeserver MSC3916 Encrypted Media!";
  const auto enc = proto::matrix::media::encrypt_matrix_attachment(
      std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(payload.data()),
                                    payload.size()),
      "text/plain");
  const auto up = net::perform_http(proto::matrix::media::build_media_upload_request(
      hs, alice_auth->first, "interop.enc", "application/octet-stream", enc.ciphertext));
  const auto mxc = proto::matrix::media::parse_media_upload_response(up);
  PCHAT_EXPECT(mxc.has_value());
  auto dl = net::perform_http(*proto::matrix::media::build_authenticated_media_download_request(
      hs, bob_auth->first, *mxc));
  if (dl.status == 404) {
    dl = net::perform_http(
        *proto::matrix::media::build_legacy_media_download_request(hs, bob_auth->first, *mxc));
  }
  PCHAT_EXPECT(dl.ok());
  const auto plain = proto::matrix::media::decrypt_matrix_attachment(
      std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(dl.body.data()),
                                    dl.body.size()),
      enc.info);
  PCHAT_EXPECT(plain.has_value() &&
               std::string(reinterpret_cast<const char *>(plain->data()), plain->size()) ==
                   payload);

  // 8. Live Server Key Backup v1 (`m.megolm_backup.v1.curve25519-aes-sha2` + 4S Base58 Recovery Key) on real homeserver!
  {
    crypto::key32 rec_secret{};
    crypto::random_bytes(rec_secret);
    const std::string rec_b58 = crypto::e2ee::encode_matrix_recovery_key(rec_secret);
    const auto backup_kp = crypto::e2ee::megolm_backup_keypair_from_secret(rec_secret);
    const std::string bpub = crypto::base64_encode(backup_kp.public_key, false);

    const auto ver_http = net::perform_http(proto::matrix::build_room_keys_version_create_request(
        hs, alice_auth->first, bpub));
    PCHAT_EXPECT(ver_http.ok());
    const auto ver_doc = core::json::parse(ver_http.body);
    const std::string ver = ver_doc ? std::string(ver_doc->string_at("version", "")) : std::string{};
    PCHAT_EXPECT(!ver.empty());

    const auto put_http = net::perform_http(proto::matrix::build_room_keys_put_request(
        hs, alice_auth->first, ver, backup_kp.public_key, akr.exported_inbound_keys(),
        alice_olm.curve25519_b64()));
    PCHAT_EXPECT(put_http.ok());

    const auto dec_rec = crypto::e2ee::decode_matrix_recovery_key(rec_b58);
    PCHAT_EXPECT(dec_rec.has_value());
    const auto get_http =
        net::perform_http(proto::matrix::build_room_keys_get_request(hs, alice_auth->first, ver));
    PCHAT_EXPECT(get_http.ok());
    proto::matrix::megolm_keyring recovered_kr;
    const auto res =
        proto::matrix::parse_and_decrypt_room_keys_backup(get_http.body, *dec_rec, &recovered_kr);
    PCHAT_EXPECT(res.ok && res.keys_restored >= 1u && res.keys_failed == 0u);
  }

  // 9. M263 Wave 3 Live Interop: Edit (m.replace), Reaction (m.annotation), Reply, Typing,
  //    Read Markers & Room v11 Redaction verified end-to-end on real Tuwunel!
  {
    const auto m1 = net::perform_http(proto::matrix::build_send_message_request(
        hs, alice_auth->first, rid, "w3_m1", "Tuwunel original text"));
    const auto eid1 = proto::matrix::parse_send_event_id(m1);
    PCHAT_EXPECT(eid1.has_value());

    PCHAT_EXPECT(net::perform_http(proto::matrix::build_edit_message_request(
                                       hs, alice_auth->first, rid, "w3_ed1", *eid1,
                                       "Tuwunel edited text"))
                     .ok());
    PCHAT_EXPECT(net::perform_http(proto::matrix::build_reaction_request(
                                       hs, bob_auth->first, rid, "w3_rx1", *eid1, "+1"))
                     .ok());
    const auto rep = net::perform_http(proto::matrix::build_reply_message_request(
        hs, bob_auth->first, rid, "w3_rep1", *eid1, "Tuwunel reply ok", alice_uid,
        "Tuwunel edited text"));
    const auto eid_rep = proto::matrix::parse_send_event_id(rep);
    PCHAT_EXPECT(eid_rep.has_value());
    PCHAT_EXPECT(net::perform_http(proto::matrix::build_typing_request(
                                       hs, alice_auth->first, rid, alice_uid, true, 5000))
                     .ok());
    PCHAT_EXPECT(net::perform_http(proto::matrix::build_read_markers_request(
                                       hs, bob_auth->first, rid, *eid_rep, *eid_rep))
                     .ok());

    const auto m_del = net::perform_http(proto::matrix::build_send_message_request(
        hs, alice_auth->first, rid, "w3_del1", "To be redacted on Tuwunel"));
    const auto eid_del = proto::matrix::parse_send_event_id(m_del);
    PCHAT_EXPECT(eid_del.has_value());
    PCHAT_EXPECT(net::perform_http(proto::matrix::build_redact_request(
                                       hs, alice_auth->first, rid, *eid_del, "w3_red1",
                                       "interop cleanup"))
                     .ok());

    // Bob syncs fresh from real Tuwunel and verifies edit, reaction & Room v11 redaction!
    core::chat_store w3_store;
    const auto w3_sync = net::perform_http(
        proto::matrix::build_sync_request(hs, bob_auth->first, "", 2000));
    PCHAT_EXPECT(w3_sync.ok());
    const auto w3_out = proto::matrix::ingest_sync_response(
        w3_store, core::account_id{"interop"}, bob_uid, w3_sync.body);
    PCHAT_EXPECT(w3_out.ok);
    const auto *tl = w3_store.timeline_of(rid);
    PCHAT_EXPECT(tl != nullptr);
    bool found_edited_with_rx = false;
    bool found_redacted = false;
    if (tl) {
      for (const auto &ev : *tl) {
        if (ev.id.value == *eid1 && ev.body == "Tuwunel edited text" && !ev.reactions.empty())
          found_edited_with_rx = true;
        if (ev.id.value == *eid_del && ev.kind == core::message_kind::redacted)
          found_redacted = true;
      }
    }
    PCHAT_EXPECT(found_edited_with_rx && found_redacted);
  }

  // 10. M263 Wave 3 Live Interop: Cross-Signing Upload (with UIA fallback) + SSK Device Signature!
  {
    const auto xs = crypto::e2ee::cross_signing_bundle::create(alice_uid);
    auto up_req = proto::matrix::build_device_signing_upload_request(
        hs, alice_auth->first, alice_uid, xs, &alice_olm, alice_auth->second, true);
    auto up_resp = net::perform_http(up_req);
    if (up_resp.status == 401) {
      // Standard Matrix UIA challenge: satisfy m.login.password stage with returned session ID.
      const auto udoc = core::json::parse(up_resp.body);
      const std::string sess = udoc ? std::string(udoc->string_at("session", "")) : std::string{};
      auto bdoc = core::json::parse(up_req.body);
      if (bdoc && bdoc->is_object()) {
        core::json::object ident;
        ident.insert_or_assign("type", core::json::value("m.id.user"));
        ident.insert_or_assign("user", core::json::value(alice_uid));
        core::json::object auth;
        auth.insert_or_assign("type", core::json::value("m.login.password"));
        auth.insert_or_assign("identifier", core::json::value(std::move(ident)));
        auth.insert_or_assign("password", core::json::value("pchat_pw_1"));
        if (!sess.empty())
          auth.insert_or_assign("session", core::json::value(sess));
        bdoc->as_object()->insert_or_assign("auth", core::json::value(std::move(auth)));
        up_req.body = core::json::dump_canonical(*bdoc);
        up_resp = net::perform_http(up_req);
      }
    }
    PCHAT_EXPECT(up_resp.ok());

    const auto sig_req = proto::matrix::build_signatures_upload_request(
        hs, alice_auth->first, alice_uid, alice_auth->second, alice_olm, xs);
    PCHAT_EXPECT(net::perform_http(sig_req).ok());
  }

  // 11. M263 Wave 3 Live Interop: Autonomous `runtime::live_matrix_sync_driver` on real Tuwunel!
  {
    core::chat_store drv_chat;
    runtime::runtime_state drv_rt;
    drv_rt.e2ee_auto.configure(hs, alice_auth->first, alice_uid, alice_auth->second);
    drv_rt.e2ee_auto.set_room_members(rid, members);
    runtime::live_sync_driver_config dcfg;
    dcfg.homeserver = hs;
    dcfg.access_token = alice_auth->first;
    dcfg.user_id = alice_uid;
    dcfg.device_id = alice_auth->second;
    dcfg.sync_timeout_ms = 2000;
    drv_rt.sync_driver.configure(dcfg);

    const auto sent = drv_rt.sync_driver.send_message_live(
        rid, "Live Tuwunel Sync Driver E2EE!", true, drv_chat, drv_rt.e2ee_auto, drv_rt.megolm,
        drv_rt.echo_reconciler, nullptr, &alice_olm);
    PCHAT_EXPECT(sent.ok && !sent.server_event_id.empty());

    const auto tick = drv_rt.sync_driver.tick_once(
        drv_chat, drv_rt.e2ee_auto, drv_rt.megolm, drv_rt.echo_reconciler, nullptr,
        &drv_rt.sync_stats, &alice_olm);
    PCHAT_EXPECT(tick.ok && drv_rt.sync_driver.sync_cycles() == 1u &&
                 drv_rt.sync_driver.e2ee_sends_completed() == 1u);
  }

  // 12. M271 Wave 4 Live Interop: MSC1772 Space Creation + `m.space.child` + `m.space.parent` +
  //     Live `GET /_matrix/client/v1/rooms/{spaceId}/hierarchy` on real Tuwunel!
  {
    const auto sp_http = net::perform_http(proto::matrix::build_create_space_request(
        hs, alice_auth->first, "Tuwunel SOTA Space", "Live MSC1772 Space", true));
    PCHAT_EXPECT(sp_http.ok());
    const auto sp_doc = core::json::parse(sp_http.body);
    const std::string space_id = sp_doc ? std::string(sp_doc->string_at("room_id", "")) : std::string{};
    PCHAT_EXPECT(!space_id.empty());

    PCHAT_EXPECT(net::perform_http(proto::matrix::build_add_space_child_request(
                                       hs, alice_auth->first, space_id, rid, "interop.local", true))
                     .ok());
    PCHAT_EXPECT(net::perform_http(proto::matrix::build_set_space_parent_request(
                                       hs, alice_auth->first, rid, space_id, "interop.local", true))
                     .ok());

    const auto hier_http = net::perform_http(
        proto::matrix::build_space_hierarchy_request(hs, alice_auth->first, space_id, 20, 2));
    PCHAT_EXPECT(hier_http.ok());
    proto::matrix::space_hierarchy_manager sh;
    PCHAT_EXPECT(sh.ingest_hierarchy_json(space_id, hier_http.body) >= 2u);
    const auto *sp_node = sh.find_node(space_id);
    PCHAT_EXPECT(sp_node != nullptr && !sp_node->child_room_ids.empty());
  }

  // 13. M271 Wave 4 Live Interop: MSC4143 MatrixRTC `m.call.member` Join / Sync / Leave on real Tuwunel!
  {
    proto::matrix::rtc::call_membership cm;
    cm.user_id = alice_uid;
    cm.device_id = alice_auth->second;
    cm.call_id = "tuwunel_rtc_1";
    cm.created_ts = 1735200000000;
    cm.expires_ts = 9999999999999;
    cm.foci_preferred.push_back({"livekit", "https://livekit.interop.local", rid});
    const std::string skey = "_" + alice_uid + "_" + alice_auth->second;

    PCHAT_EXPECT(net::perform_http(proto::matrix::rtc::build_call_member_join_request(
                                       hs, alice_auth->first, rid, skey, cm))
                     .ok());

    const auto rtc_sync = net::perform_http(
        proto::matrix::build_sync_request(hs, bob_auth->first, "", 2000));
    PCHAT_EXPECT(rtc_sync.ok());
    const auto active =
        proto::matrix::rtc::parse_call_member_state_events(rtc_sync.body, rid, 0);
    PCHAT_EXPECT(!active.empty() && active[0].device_id == alice_auth->second);

    PCHAT_EXPECT(net::perform_http(proto::matrix::rtc::build_call_member_leave_request(
                                       hs, alice_auth->first, rid, skey))
                     .ok());
  }

  // 14. M337 Wave 9 Live Interop: Two-User GUI Wire Ops (React, Edit, Typing, Private Receipt)
  //     via runtime::runtime_state::dispatch_gui_bubble_wire_op against real Tuwunel!
  {
    runtime::runtime_state alice_rt;
    alice_rt.matrix.connected = true;
    alice_rt.matrix.homeserver = hs;
    alice_rt.matrix.access_token = alice_auth->first;
    alice_rt.matrix.user = core::user_id{alice_uid};
    alice_rt.matrix.device_id = alice_auth->second;
    alice_rt.read_receipt_mode = "private";

    const auto m_w9 = net::perform_http(proto::matrix::build_send_message_request(
        hs, alice_auth->first, rid, "w9_gui_m1", "Wave9 Tuwunel wire op base"));
    const auto eid_w9 = proto::matrix::parse_send_event_id(m_w9);
    PCHAT_EXPECT(eid_w9.has_value());

    const auto op_rx = alice_rt.dispatch_gui_bubble_wire_op(rid, *eid_w9, "react", "+1");
    const auto op_ed =
        alice_rt.dispatch_gui_bubble_wire_op(rid, *eid_w9, "edit", "Wave9 Tuwunel edited live");
    const auto op_tp = alice_rt.dispatch_gui_bubble_wire_op(rid, "", "typing", "1");
    const auto op_rr = alice_rt.dispatch_gui_bubble_wire_op(rid, *eid_w9, "receipt");
    PCHAT_EXPECT(op_rx.dispatched && op_rx.ok);
    PCHAT_EXPECT(op_ed.dispatched && op_ed.ok);
    PCHAT_EXPECT(op_tp.dispatched && op_tp.ok);
    PCHAT_EXPECT(op_rr.dispatched && op_rr.ok);
  }

  // 15. M337 Wave 9 Live Interop: Alice EXIF-Stripped AES-256-CTR PNG & PCM16 Voice Upload ->
  //     Independent Bob MSC3916 Authenticated Media Download & Byte-Exact Decryption on Tuwunel!
  {
    core::chat_store alice_store;
    runtime::runtime_state alice_rt;
    alice_rt.matrix.connected = true;
    alice_rt.matrix.homeserver = hs;
    alice_rt.matrix.access_token = alice_auth->first;
    alice_rt.matrix.user = core::user_id{alice_uid};
    alice_rt.matrix.device_id = alice_auth->second;
    alice_rt.strip_media_exif = true;

    runtime::runtime_state bob_rt;
    bob_rt.matrix.connected = true;
    bob_rt.matrix.homeserver = hs;
    bob_rt.matrix.access_token = bob_auth->first;
    bob_rt.matrix.user = core::user_id{bob_uid};
    bob_rt.matrix.device_id = bob_auth->second;

    static constexpr std::array<std::uint8_t, 69> kPngBase = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48,
        0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x02, 0x00, 0x00,
        0x00, 0x90, 0x77, 0x53, 0xDE, 0x00, 0x00, 0x00, 0x0C, 0x49, 0x44, 0x41, 0x54, 0x78,
        0x9C, 0x63, 0x60, 0xD8, 0x73, 0x05, 0x00, 0x02, 0x50, 0x01, 0x91, 0xDD, 0x57, 0x0E,
        0x45, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};
    const std::string meta = std::string("Comment") + '\0' + "GPS=48.85,2.35;TuwunelCam";
    const std::uint32_t mlen = static_cast<std::uint32_t>(meta.size());
    std::vector<std::uint8_t> png_meta(kPngBase.begin(), kPngBase.begin() + 33);
    png_meta.push_back(static_cast<std::uint8_t>((mlen >> 24) & 0xFFu));
    png_meta.push_back(static_cast<std::uint8_t>((mlen >> 16) & 0xFFu));
    png_meta.push_back(static_cast<std::uint8_t>((mlen >> 8) & 0xFFu));
    png_meta.push_back(static_cast<std::uint8_t>(mlen & 0xFFu));
    png_meta.insert(png_meta.end(), {'t', 'E', 'X', 't'});
    png_meta.insert(png_meta.end(), meta.begin(), meta.end());
    png_meta.insert(png_meta.end(), {0x11u, 0x22u, 0x33u, 0x44u});
    png_meta.insert(png_meta.end(), kPngBase.begin() + 33, kPngBase.end());

    const auto up_img = alice_rt.upload_staged_attachment_live(
        alice_store, core::room_id{rid}, "tuwunel_photo.png", "image/png", png_meta, true,
        "Wave9 EXIF-stripped photo");
    PCHAT_EXPECT(up_img.ok && up_img.encrypted && up_img.exif_stripped &&
                 !up_img.mxc_url.empty() && !up_img.encrypted_file_json.empty());

    const auto bob_img = bob_rt.fetch_and_cache_mxc_live(
        up_img.mxc_url, "tuwunel_photo.png", "image/png", up_img.encrypted_file_json);
    PCHAT_EXPECT(bob_img.ok && bob_img.decrypted && bob_img.bytes.size() == kPngBase.size());
    if (bob_img.bytes.size() == kPngBase.size()) {
      PCHAT_EXPECT(std::equal(bob_img.bytes.begin(), bob_img.bytes.end(), kPngBase.begin()));
    }

    const auto up_voice =
        alice_rt.send_recorded_voice_wav_live(alice_store, core::room_id{rid}, {}, 500u, true);
    PCHAT_EXPECT(up_voice.ok && !up_voice.mxc_url.empty() && !up_voice.encrypted_file_json.empty());
    const auto bob_voice = bob_rt.fetch_and_cache_mxc_live(
        up_voice.mxc_url, "voice_note.ogg", "audio/ogg", up_voice.encrypted_file_json);
    PCHAT_EXPECT(bob_voice.ok && bob_voice.decrypted && bob_voice.bytes.size() > 44u &&
                 bob_voice.bytes[0] == 'R' && bob_voice.bytes[1] == 'I' &&
                 bob_voice.bytes[8] == 'W' && bob_voice.bytes[9] == 'A');
  }

  // 16. M338 Wave 9 Live Interop: Independent Bob Backward History Pagination (/messages?dir=b)!
  {
    core::chat_store bob_store;
    runtime::runtime_state bob_rt;
    bob_rt.matrix.connected = true;
    bob_rt.matrix.homeserver = hs;
    bob_rt.matrix.access_token = bob_auth->first;
    bob_rt.matrix.user = core::user_id{bob_uid};
    bob_rt.matrix.device_id = bob_auth->second;

    const auto pag = bob_rt.paginate_room_history_live(bob_store, core::room_id{rid}, 20);
    PCHAT_EXPECT(pag.ok && pag.events_added > 0u);
  }
}

}  // namespace

extern "C++" int main() {
  // 1. M248: 68-Pillar SOTA Matrix Release Readiness Gate v15 + `/release-report v15` + `/doctor`.
  {
    core::chat_store chat;
    runtime::runtime_state rt;
    runtime::live_worker worker;
    wm::workspace_manager wmm;
    const core::room_id rid{"!m248:progressive.chat"};

    const auto g15 = runtime::handle_slash_command("/release-gate v15", rid, chat, rt, worker, &wmm);
    PCHAT_EXPECT(g15.handled && g15.message.find("68/68 pillars READY") != std::string::npos);
    PCHAT_EXPECT(g15.message.find("Invisible-Crypto-E2EE-Auto-Manager:OK") != std::string::npos);
    PCHAT_EXPECT(g15.message.find("Encrypted-Disk-Room-Index-Local-Echo:OK") != std::string::npos);
    PCHAT_EXPECT(g15.message.find("Authenticated-AES256CTR-Media-Thread-UX:OK") != std::string::npos);
    PCHAT_EXPECT(g15.message.find("Live-Homeserver-Interop-Gate15:OK") != std::string::npos);

    const auto g15_json =
        runtime::handle_slash_command("/release-gate v15 json", rid, chat, rt, worker, &wmm);
    PCHAT_EXPECT(g15_json.handled &&
                 g15_json.message.find("\"milestone\":248") != std::string::npos);
    PCHAT_EXPECT(g15_json.message.find("\"gate_version\":15") != std::string::npos);
    PCHAT_EXPECT(g15_json.message.find("\"passed\":68") != std::string::npos);
    PCHAT_EXPECT(g15_json.message.find("\"total\":68") != std::string::npos);
    PCHAT_EXPECT(g15_json.message.find("\"ctest_suites\":132") != std::string::npos);
    PCHAT_EXPECT(g15_json.message.find("\"matrix_mscs\":100") != std::string::npos);
    PCHAT_EXPECT(g15_json.message.find("\"total_protocol_specs\":153") != std::string::npos);
    PCHAT_EXPECT(g15_json.message.find("\"verdict\":\"READY\"") != std::string::npos);

    const std::string doc = rt.run_doctor_diagnostics(chat, &wmm);
    PCHAT_EXPECT(doc.find("\"release_gate_v15_passed\":68") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"release_gate_v15_total\":68") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"release_gate_v15_verdict\":\"READY\"") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"sota_matrix_e2ee_auto\":true") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"sota_matrix_disk_index\":true") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"sota_matrix_auth_media_lru\":true") != std::string::npos);

    const std::string md = rt.format_release_report_v15_markdown(chat, &wmm);
    PCHAT_EXPECT(md.find("Milestone 248 SOTA Matrix Release Report (132 CTests, 68-Pillar Gate v15)") !=
                 std::string::npos);
  }

  // 2. Shared C ABI (`pchat_ios_release_gate_v15_json`).
  {
    pchat_ios_engine_init();
    const std::string gj = pchat_ios_release_gate_v15_json();
    PCHAT_EXPECT(gj.find("\"gate_version\":15") != std::string::npos);
    PCHAT_EXPECT(gj.find("\"passed\":68") != std::string::npos);
    PCHAT_EXPECT(gj.find("\"verdict\":\"READY\"") != std::string::npos);
  }

  // 3. M247: Optional Live Real-Homeserver Interop Execution (when `PCHAT_MATRIX_INTEROP_URL` is set).
  if (const char *env_url = std::getenv("PCHAT_MATRIX_INTEROP_URL"); env_url && *env_url) {
    run_live_homeserver_interop(env_url);
  }

  return pchat::test::finish("m247_m248");
}
