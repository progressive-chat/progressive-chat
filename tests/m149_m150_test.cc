// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 149 + Milestone 150 (83rd Headless C++26 CTest Suite):
//   * M149: XEP-0369 MIX (join/leave/setnick), XEP-0421 Anonymous Occupant IDs,
//           XEP-0422 Message Fastening, XEP-0425 Message Moderation, XEP-0461+0428
//           Replies with Fallback Stripping, XEP-0482 Call Invites, and XEP-0392
//           Consistent Color Generation (FIPS 180-4 SHA-1 -> YCbCr -> RGB)
//   * M150: XEP-0388 SASL2 + XEP-0386 Bind 2 + XEP-0484 FAST Token Auth (`HT-SHA-256-NONE`),
//           XEP-0198 Stream Management full lifecycle & unacked stanza replay, XEP-0363 HTTP
//           Upload slot parser, NIST SP 800-38D AES-256-GCM + XEP-0454 `aesgcm://` encrypt/decrypt,
//           28-XEP Compliance Registry, `/xmpp` commands, `/doctor`, and C ABI
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m149_m150;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.proto.xmpp;
import pchat.proto.xmpp.client;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // -------------------------------------------------------------------------
  // 1. Cryptographic Primitives: FIPS 180-4 SHA-1 & NIST SP 800-38D AES-256-GCM
  // -------------------------------------------------------------------------
  {
    const auto h_abc = crypto::sha1("abc");
    PCHAT_EXPECT(crypto::to_hex(h_abc) == "a9993e364706816aba3e25717850c26c9cd0d89d");
    const auto h_empty = crypto::sha1("");
    PCHAT_EXPECT(crypto::to_hex(h_empty) == "da39a3ee5e6b4b0d3255bfef95601890afd80709");

    // NIST SP 800-38D Test Case 13: AES-256-GCM zero key, zero 12B IV, empty AAD/PT
    const std::array<std::uint8_t, 32> zkey{};
    const std::array<std::uint8_t, 12> ziv{};
    const auto tc13 = crypto::aes256_gcm_encrypt(zkey, ziv, {}, {});
    PCHAT_EXPECT(tc13.size() == 16u);
    PCHAT_EXPECT(crypto::to_hex(tc13) == "530f8afbc74536b9a963b4f1c4cb738b");

    // Non-empty plaintext + AAD roundtrip + tamper detection
    const std::string pt = "XEP-0454 OMEMO encrypted media payload in pure C++26!";
    const std::string aad = "aad-header";
    const auto ct = crypto::aes256_gcm_encrypt(
        zkey, ziv,
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(aad.data()), aad.size()),
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(pt.data()), pt.size()));
    const auto dec = crypto::aes256_gcm_decrypt(
        zkey, ziv,
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(aad.data()), aad.size()),
        ct);
    PCHAT_EXPECT(dec.has_value() &&
                 std::string(reinterpret_cast<const char *>(dec->data()), dec->size()) == pt);
    auto tampered = ct;
    tampered[0] ^= 0x01u;
    PCHAT_EXPECT(!crypto::aes256_gcm_decrypt(
                      zkey, ziv,
                      std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(aad.data()),
                                                    aad.size()),
                      tampered)
                      .has_value());
  }

  // -------------------------------------------------------------------------
  // 2. M149: MIX, Occupant-ID, Fastening, Moderation, Replies+Fallback, Call Invites, Color
  // -------------------------------------------------------------------------
  {
    const std::string mix_j =
        proto::xmpp::build_mix_join_iq("mj1", "cpp@mix.progressive.chat", "anton");
    PCHAT_EXPECT(mix_j.find("urn:xmpp:mix:core:1") != std::string::npos &&
                 mix_j.find("urn:xmpp:mix:nodes:messages") != std::string::npos);
    const auto mix_res = proto::xmpp::parse_mix_join_result_iq(
        "<iq type='result' from='cpp@mix.progressive.chat' id='mj1'>"
        "<join xmlns='urn:xmpp:mix:core:1' id='12345'>"
        "<subscribe node='urn:xmpp:mix:nodes:messages'/>"
        "<nick>anton</nick></join></iq>");
    PCHAT_EXPECT(mix_res.has_value() && mix_res->joined && mix_res->participant_id == "12345" &&
                 mix_res->nick == "anton" && mix_res->subscribed_nodes.size() == 1u);

    const std::string rep_xml = proto::xmpp::build_reply_with_fallback_stanza(
        "bob@progressive.chat", "r1", "m0", "bob@progressive.chat", "Quoted line", "Actual reply");
    PCHAT_EXPECT(rep_xml.find("urn:xmpp:reply:0") != std::string::npos &&
                 rep_xml.find("urn:xmpp:fallback:0") != std::string::npos);
    PCHAT_EXPECT(proto::xmpp::strip_xep0428_fallback("> Quoted line\nActual reply", 0, 14) ==
                 "Actual reply");

    const std::string call_inv =
        proto::xmpp::build_call_invite_stanza("bob@progressive.chat", "call-9", "jsid-9", true);
    const auto parsed_call = proto::xmpp::parse_call_invite_stanza(call_inv);
    PCHAT_EXPECT(parsed_call.valid && parsed_call.kind == "invite" &&
                 parsed_call.call_id == "call-9" && parsed_call.jingle_sid == "jsid-9" &&
                 parsed_call.video);

    const auto c1 = proto::xmpp::compute_xep0392_color("romeo@montague.lit");
    const auto c2 = proto::xmpp::compute_xep0392_color("romeo@montague.lit");
    const auto c3 = proto::xmpp::compute_xep0392_color("juliet@capulet.lit");
    PCHAT_EXPECT(c1.argb() == c2.argb() && c1.argb() != c3.argb() && c1.hex().size() == 7u);

    // Live xmpp_session ingestion: Occupant-ID, Fastening, Moderation
    proto::xmpp::xmpp_config cfg;
    cfg.bare_jid = "anton@progressive.chat";
    proto::xmpp::xmpp_session sess(cfg);
    core::chat_store store;

    PCHAT_EXPECT(sess.ingest_xml(
        "<message type='groupchat' from='cpp@conference.progressive.chat/anon1' id='stz-1'>"
        "<occupant-id xmlns='urn:xmpp:occupant-id:0' id='occ-hash-42'/>"
        "<body>Hello anonymous MUC!</body></message>",
        store, 1000));
    PCHAT_EXPECT(sess.occupant_nicks().at("occ-hash-42") == "anon1");

    PCHAT_EXPECT(sess.ingest_xml(
        proto::xmpp::build_fastening_stanza("cpp@conference.progressive.chat", "fast-1", "stz-1",
                                            "<pin xmlns='urn:xmpp:pin:0'/>"),
        store, 1005));
    PCHAT_EXPECT(sess.fastenings().at("stz-1").size() == 1u);

    PCHAT_EXPECT(sess.ingest_xml(
        "<message type='groupchat' from='cpp@conference.progressive.chat' id='mod-ev-1'>"
        "<retract xmlns='urn:xmpp:message-retract:1' id='stz-1'>"
        "<moderated xmlns='urn:xmpp:message-moderate:1' by='mod@progressive.chat'/>"
        "<reason>off-topic spam</reason></retract></message>",
        store, 1010));
    PCHAT_EXPECT(sess.moderated_count() == 1u);
    const auto &tl = store.timelines.at("xmpp:cpp@conference.progressive.chat");
    PCHAT_EXPECT(tl.size() == 1u && tl[0].kind == core::message_kind::redacted &&
                 tl[0].body.find("mod@progressive.chat") != std::string::npos &&
                 tl[0].body.find("off-topic spam") != std::string::npos);
  }

  // -------------------------------------------------------------------------
  // 3. M150: SASL2+Bind2+FAST, XEP-0198 SM Replay, XEP-0363 Upload, XEP-0454 aesgcm://
  // -------------------------------------------------------------------------
  {
    const std::string req_auth =
        proto::xmpp::build_sasl2_fast_request_auth("anton", "pw", "pchat-dev");
    PCHAT_EXPECT(req_auth.find("urn:xmpp:sasl:2") != std::string::npos &&
                 req_auth.find("urn:xmpp:bind:0") != std::string::npos &&
                 req_auth.find("urn:xmpp:fast:0") != std::string::npos);

    const auto succ = proto::xmpp::parse_sasl2_success_xml(
        "<success xmlns='urn:xmpp:sasl:2'>"
        "<authorization-identifier>anton@progressive.chat</authorization-identifier>"
        "<bound xmlns='urn:xmpp:bind:0' jid='anton@progressive.chat/pchat-dev'>"
        "<enabled xmlns='urn:xmpp:sm:3' id='sm-resume-99' resume='true'/></bound>"
        "<token xmlns='urn:xmpp:fast:0' expiry='2027-01-01T00:00:00Z' token='fast-secret-tok'/>"
        "</success>");
    PCHAT_EXPECT(succ.ok && succ.bound_jid == "anton@progressive.chat/pchat-dev" &&
                 succ.sm_resume_id == "sm-resume-99" && succ.fast_token.valid &&
                 succ.fast_token.token == "fast-secret-tok");

    const std::string fast_auth =
        proto::xmpp::build_sasl2_fast_token_auth(succ.fast_token, "pchat-dev", "sm-resume-99", 7);
    PCHAT_EXPECT(fast_auth.find("mechanism='HT-SHA-256-NONE'") != std::string::npos &&
                 fast_auth.find("previd='sm-resume-99'") != std::string::npos);

    // XEP-0198 Stream Management enable/resume/ack/replay
    proto::xmpp::xmpp_config cfg;
    proto::xmpp::xmpp_session sm_sess(cfg);
    core::chat_store sm_store;
    PCHAT_EXPECT(sm_sess.ingest_xml("<enabled xmlns='urn:xmpp:sm:3' id='sm-1' resume='true'/>",
                                    sm_store));
    sm_sess.track_outbound("<message id='m1'><body>one</body></message>");
    sm_sess.track_outbound("<message id='m2'><body>two</body></message>");
    sm_sess.track_outbound("<message id='m3'><body>three</body></message>");
    PCHAT_EXPECT(sm_sess.ingest_xml("<r xmlns='urn:xmpp:sm:3'/>", sm_store));
    PCHAT_EXPECT(sm_sess.sm_ack_requests_received() == 1u);
    const auto to_replay = sm_sess.replay_unacked_stanzas(1);
    PCHAT_EXPECT(to_replay.size() == 2u && to_replay[0].find("m2") != std::string::npos &&
                 to_replay[1].find("m3") != std::string::npos);

    // XEP-0363 HTTP Upload slot parser
    const auto slot = proto::xmpp::parse_http_upload_slot_iq(
        "<iq type='result' id='up-1'><slot xmlns='urn:xmpp:http:upload:0'>"
        "<put url='https://up.progressive.chat/put/1'><header name='Authorization'>Bearer x</header></put>"
        "<get url='https://up.progressive.chat/get/1/photo.jpg'/></slot></iq>");
    PCHAT_EXPECT(slot.valid && slot.put_headers.at("Authorization") == "Bearer x" &&
                 slot.get_url == "https://up.progressive.chat/get/1/photo.jpg");

    // XEP-0454 `aesgcm://` real AES-256-GCM encrypt & decrypt
    const std::array<std::uint8_t, 12> iv = {9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 11, 12};
    std::array<std::uint8_t, 32> key{};
    for (std::size_t i = 0; i < 32; ++i)
      key[i] = static_cast<std::uint8_t>(i * 3u + 1u);
    const std::string blob = "Secret voice note bytes";
    const auto enc = proto::xmpp::encrypt_xep0454_media(
        slot.get_url,
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(blob.data()),
                                      blob.size()),
        iv, key);
    PCHAT_EXPECT(enc.ok && enc.aesgcm_uri.starts_with("aesgcm://up.progressive.chat/"));
    const auto dec = proto::xmpp::decrypt_xep0454_media(enc.aesgcm_uri, enc.ciphertext_and_tag);
    PCHAT_EXPECT(dec.has_value() &&
                 std::string(reinterpret_cast<const char *>(dec->data()), dec->size()) == blob);

    PCHAT_EXPECT(proto::xmpp::kImplementedXmppXeps.size() == 28u);
  }

  // -------------------------------------------------------------------------
  // 4. Slash Commands, `/doctor`, & C ABI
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

  PCHAT_EXPECT(runtime::handle_slash_command("/xmpp mix join dev@mix.progressive.chat anton", rid,
                                             store, rt, worker, &wm_mgr)
                   .message.find("urn:xmpp:mix:core:1") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/xmpp sm enable", rid, store, rt, worker, &wm_mgr)
                   .message.find("urn:xmpp:sm:3") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/xmpp fast request anton secret", rid, store, rt,
                                             worker, &wm_mgr)
                   .message.find("urn:xmpp:fast:0") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/xmpp aesgcm https://files.progressive.chat/a.bin hello world",
                                             rid, store, rt, worker, &wm_mgr)
                   .message.find("VERIFIED") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/xmpp moderate room@muc.ex stz-9 spam", rid, store,
                                             rt, worker, &wm_mgr)
                   .message.find("urn:xmpp:message-moderate:1") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/xmpp color anton@progressive.chat", rid, store, rt,
                                             worker, &wm_mgr)
                   .message.find("#") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/xmpp parity", rid, store, rt, worker, &wm_mgr)
                   .message.find("28 XEPs implemented") != std::string::npos);

  const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
  PCHAT_EXPECT(doc.find("\"xmpp_xeps_implemented\":28") != std::string::npos);

  pchat_ios_engine_init();
  const std::string xj = pchat_ios_xmpp_parity_json();
  PCHAT_EXPECT(xj.find("\"implemented_count\":28") != std::string::npos &&
               xj.find("\"aes256_gcm_xep0454\":true") != std::string::npos);

  worker.stop();
  return pchat::test::finish("m149_m150");
}
