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
