// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 135 + Milestone 136 (76th Headless C++26 CTest Suite):
//   * M135: Matrix v1.19 MSC4268 Encrypted Room History Sharing (`m.room_key_bundle` seal,
//           SHA-256 tamper defense, anti-cross-room injection defense, `history_visibility == "joined"`
//           forbid guard, and round-trip decryption/import into target `megolm_keyring`) +
//           MSC4153 Invisible Crypto (filtering non-cross-signed & blacklisted devices from
//           Megolm distribution via `/e2ee share-history` and `/e2ee invisible-crypto`)
//   * M136: MSC4244 MLS (RFC 9420) over Matrix room event codecs (`m.mls.key_package`,
//           `m.mls.welcome`, `m.mls.commit`, `m.mls.application` + `/mls matrix-bind`),
//           Matrix v1.17 MSC4312 `m.oauth` UIA challenge parser & auth builder, and
//           MSC3881 remote pusher `enabled` toggle (`/pushers toggle`), `/doctor`, and C ABI
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m135_m136;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.crypto.verification;
import pchat.proto.matrix.client;
import pchat.store.vault;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // -------------------------------------------------------------------------
  // 1. M135: MSC4268 Encrypted Room History Sharing & MSC4153 Invisible Crypto
  // -------------------------------------------------------------------------
  {
    proto::matrix::megolm_keyring alice_kr;
    auto &out_s = alice_kr.ensure_outbound("!hq:ex");
    const std::string ct = out_s.encrypt_text("Historical secret before Bob joined");

    // Privacy invariant: history_visibility == "joined" MUST forbid history sharing!
    PCHAT_EXPECT(!proto::matrix::history_visibility_allows_sharing("joined"));
    PCHAT_EXPECT(proto::matrix::history_visibility_allows_sharing("shared"));
    PCHAT_EXPECT(
        !proto::matrix::collect_room_history_bundle(alice_kr, "!hq:ex", "joined").has_value());

    const auto bundle =
        proto::matrix::collect_room_history_bundle(alice_kr, "!hq:ex", "shared", "alice-c25519");
    PCHAT_EXPECT(bundle.has_value() && bundle->sessions.size() == 1u);

    const auto sealed = proto::matrix::seal_room_key_bundle(
        *bundle, "@bob:ex", "BOB_DEV1", "mxc://ex/bundle135");
    PCHAT_EXPECT(sealed.session_count == 1u && !sealed.ciphertext_b64.empty());
    const std::string td_json = proto::matrix::build_room_key_bundle_todevice_json(sealed);
    PCHAT_EXPECT(td_json.find("\"type\":\"m.room_key_bundle\"") != std::string::npos &&
                 td_json.find("io.element.msc4268.room_key_bundle") != std::string::npos);

    // Tampered ciphertext MUST fail SHA-256 verification
    auto tampered = sealed;
    tampered.ciphertext_b64[0] = (tampered.ciphertext_b64[0] == 'A' ? 'B' : 'A');
    proto::matrix::megolm_keyring bad_kr;
    PCHAT_EXPECT(
        !proto::matrix::open_and_import_room_key_bundle(tampered, "!hq:ex", bad_kr).has_value());

    // Wrong target room_id MUST be rejected (anti-cross-room key injection!)
    PCHAT_EXPECT(
        !proto::matrix::open_and_import_room_key_bundle(sealed, "!other:ex", bad_kr).has_value());

    // Valid recipient decrypts bundle, imports Megolm key, and decrypts past message!
    proto::matrix::megolm_keyring bob_kr;
    const auto imported = proto::matrix::open_and_import_room_key_bundle(sealed, "!hq:ex", bob_kr);
    PCHAT_EXPECT(imported.has_value() && *imported == 1u && bob_kr.inbound_count() == 1u);
    const auto *bob_in = bob_kr.find_inbound(out_s.session_id());
    PCHAT_EXPECT(bob_in != nullptr);
    if (bob_in) {
      const auto pt = bob_in->decrypt(ct);
      PCHAT_EXPECT(pt.has_value() &&
                   std::string(pt->plaintext.begin(), pt->plaintext.end()) ==
                       "Historical secret before Bob joined");
    }

    // MSC4153 Invisible Crypto recipient filter
    const std::vector<proto::matrix::megolm_recipient_device> cands = {
        {"@bob:ex", "GOOD_XS", true, true, false, true},
        {"@bob:ex", "ROGUE_NO_XS", false, false, false, true},
        {"@mallory:ex", "BANNED", true, false, true, true},
        {"@legacy:ex", "NO_OWNER_XS", false, false, false, false},
    };
    proto::matrix::invisible_crypto_policy pol;
    pol.enabled = true;
    pol.exclude_non_cross_signed = true;
    const auto res = proto::matrix::filter_megolm_recipients(cands, pol);
    PCHAT_EXPECT(res.allowed.size() == 2u && res.excluded_non_cross_signed.size() == 1u &&
                 res.excluded_non_cross_signed[0].device_id == "ROGUE_NO_XS" &&
                 res.excluded_blacklisted.size() == 1u);
  }

  // -------------------------------------------------------------------------
  // 2. M136: MSC4244 MLS over Matrix + MSC4312 OAuth UIA + MSC3881 Push Toggle
  // -------------------------------------------------------------------------
  {
    const auto alice = crypto::mls::mls_identity::generate("@alice:ex");
    const auto bob = crypto::mls::mls_identity::generate("@bob:ex");
    const auto bob_kp = bob.make_key_package();
    const std::string kp_json = proto::matrix::encode_mls_key_package_event_json(bob_kp);
    const auto dec_kp = proto::matrix::decode_mls_key_package_event_json(kp_json);
    PCHAT_EXPECT(dec_kp.has_value() && dec_kp->credential_id == "@bob:ex" && dec_kp->verify());

    auto ga = crypto::mls::mls_group::create("!mls136:ex", alice);
    PCHAT_EXPECT(ga.stage_add(*dec_kp));
    const auto cr = ga.commit();
    PCHAT_EXPECT(cr.ok && cr.welcomes.size() == 1u);
    const std::string cm_json = proto::matrix::encode_mls_commit_event_json(cr);
    PCHAT_EXPECT(cm_json.find("\"new_epoch\":1") != std::string::npos);

    const std::string w_json = proto::matrix::encode_mls_welcome_event_json(cr.welcomes[0]);
    const auto dec_w = proto::matrix::decode_mls_welcome_event_json(w_json);
    PCHAT_EXPECT(dec_w.has_value());
    auto gb = crypto::mls::mls_group::join_from_welcome(*dec_w, bob, ga.tree());
    PCHAT_EXPECT(gb.has_value() && gb->confirmation_tag_hex() == ga.confirmation_tag_hex());

    const auto app_ct = ga.encrypt_application("MSC4244 Matrix MLS Payload");
    const std::string app_json = proto::matrix::encode_mls_application_event_json(app_ct);
    const auto dec_app_ct = proto::matrix::decode_mls_application_event_json(app_json);
    PCHAT_EXPECT(dec_app_ct.has_value() &&
                 gb->decrypt_application(*dec_app_ct).value_or("") == "MSC4244 Matrix MLS Payload");
    const auto req = proto::matrix::build_mls_room_send_request(
        "https://matrix.progressive.chat", "tok", "!mls136:ex", "m.mls.application", "tx1",
        app_json);
    PCHAT_EXPECT(req.method == "PUT" &&
                 req.url.find("/send/m.mls.application/tx1") != std::string::npos);

    // MSC4312 OAuth UIA (Matrix v1.17)
    const std::string uia_401 =
        R"({"session":"uia-sess-136","flows":[{"stages":["m.oauth"]}],"params":{"m.oauth":{"url":"https://auth.progressive.chat/uia?s=1"}}})";
    const auto ch = proto::matrix::parse_uia_oauth_challenge(uia_401);
    PCHAT_EXPECT(ch.has_value() && ch->supports_m_oauth && ch->session == "uia-sess-136" &&
                 ch->oauth_url == "https://auth.progressive.chat/uia?s=1");
    const std::string auth_body = proto::matrix::build_uia_oauth_auth_dict(ch->session);
    PCHAT_EXPECT(auth_body.find("\"type\":\"m.oauth\"") != std::string::npos &&
                 auth_body.find("\"session\":\"uia-sess-136\"") != std::string::npos);

    // MSC3881 Remote Pusher Enabled Toggle
    const std::string pushers_resp =
        R"({"pushers":[{"app_id":"chat.progressive.ios","pushkey":"apns-1","kind":"http","enabled":false,"data":{"url":"https://push.ex/_matrix/push/v1/notify"}}]})";
    const auto parsed_p = proto::matrix::parse_pushers_response(pushers_resp);
    PCHAT_EXPECT(parsed_p.size() == 1u && !parsed_p[0].enabled);
    const auto treq = proto::matrix::build_toggle_pusher_request(
        "https://matrix.progressive.chat", "tok", parsed_p[0], true);
    PCHAT_EXPECT(treq.method == "POST" && treq.url.ends_with("/_matrix/client/v3/pushers/set") &&
                 treq.body.find("\"enabled\":true") != std::string::npos &&
                 treq.body.find("\"org.matrix.msc3881.enabled\":true") != std::string::npos);
  }

  // -------------------------------------------------------------------------
  // 3. Slash Commands (`/e2ee share-history|invisible-crypto`, `/mls matrix-bind`,
  //    `/pushers toggle`), `/doctor`, & Native C ABI
  // -------------------------------------------------------------------------
  core::chat_store store;
  const core::room_id shared_rid{"!shared:progressive.chat"};
  const core::room_id joined_rid{"!joined:progressive.chat"};
  {
    core::room_summary r1;
    r1.id = shared_rid;
    r1.protocol = core::protocol_kind::matrix;
    r1.name = "Shared Room";
    r1.history_visibility = "shared";
    r1.encryption = core::encryption_state::verified;
    store.rooms.push_back(std::move(r1));

    core::room_summary r2;
    r2.id = joined_rid;
    r2.protocol = core::protocol_kind::matrix;
    r2.name = "Joined Only Room";
    r2.history_visibility = "joined";
    r2.encryption = core::encryption_state::verified;
    store.rooms.push_back(std::move(r2));
    store.active_room = shared_rid;
  }

  wm::workspace_manager wm_mgr;
  wm_mgr.apply_chat_preset(shared_rid.value);
  runtime::runtime_state rt;
  (void)rt.device_trust.observe_device("@bob:ex", "DEV_UNXS", "ed1", "c1", 100);
  (void)rt.device_trust.observe_device("@bob:ex", "DEV_XS", "ed2", "c2", 100);
  (void)rt.device_trust.mark_verified("@bob:ex", "DEV_XS", true, 101);
  runtime::live_worker worker;

  // history_visibility == "joined" MUST block /e2ee share-history
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/e2ee share-history @bob:ex", joined_rid, store, rt, worker, &wm_mgr)
                   .message.find("MSC4268 blocked") != std::string::npos);
  // history_visibility == "shared" succeeds!
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/e2ee share-history @bob:ex DEV_XS", shared_rid, store, rt, worker, &wm_mgr)
                   .message.find("MSC4268 Encrypted History Shared") != std::string::npos);

  const auto ic = runtime::handle_slash_command(
      "/e2ee invisible-crypto status", shared_rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(ic.handled && ic.message.find("ENABLED") != std::string::npos &&
               ic.message.find("allowed=1") != std::string::npos &&
               ic.message.find("excluded_non_cross_signed=1") != std::string::npos);

  const auto mb = runtime::handle_slash_command(
      "/mls matrix-bind !shared:progressive.chat", shared_rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(mb.handled && mb.message.find("MSC4244 MLS-over-Matrix bind") != std::string::npos &&
               mb.message.find("VERIFIED") != std::string::npos);

  const auto pt = runtime::handle_slash_command(
      "/pushers toggle chat.progressive.ios apns-1 off", shared_rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(pt.handled && pt.message.find("MSC3881 pusher toggle") != std::string::npos &&
               pt.message.find("enabled=false") != std::string::npos);

  const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
  PCHAT_EXPECT(doc.find("\"invisible_crypto_enabled\":true") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"msc4268_bundles_shared\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"mls_matrix_bound_rooms\":1") != std::string::npos);

  pchat_ios_engine_init();
  const std::string e2_json = pchat_ios_matrix_e2ee_v2_json();
  PCHAT_EXPECT(e2_json.find("\"invisible_crypto_enabled\":true") != std::string::npos &&
               e2_json.find("\"msc4268_bundles_shared\":") != std::string::npos &&
               e2_json.find("\"mls_matrix_bound_rooms\":") != std::string::npos);

  worker.stop();
  return pchat::test::finish("m135_m136");
}
