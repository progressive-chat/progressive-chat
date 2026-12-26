// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 147 + Milestone 148 (82nd Headless C++26 CTest Suite):
//   * M147: IRCv3 Deep Parity -- CHATHISTORY (BEFORE/AFTER/BETWEEN/AROUND/TARGETS),
//           netjoin/netsplit batch collapsing, Soju bouncer (`soju.im/bouncer-networks`),
//           labeled-response tracking, draft/message-redaction & draft/message-edit,
//           extended-join / account-notify / away-notify / chghost / setname / multi-prefix
//           (`~&@%+`), cap-notify (`CAP NEW`/`DEL`), and `MONITOR +/-/L/S` online buddy tracker
//   * M148: Pure C++26 SASL SCRAM-SHA-256 (RFC 5802 / RFC 7677 over PBKDF2-HMAC-SHA256)
//           full mutual-auth handshake + wrong-password & tampered-server-signature rejection +
//           25-Spec IRCv3 Parity Registry, `/irc` subcommands, `/doctor`, and C ABI
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m147_m148;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.crypto.primitives;
import pchat.proto.irc;
import pchat.proto.irc.client;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // -------------------------------------------------------------------------
  // 1. M148: Pure C++26 PBKDF2-HMAC-SHA256 & SASL SCRAM-SHA-256 (RFC 7677)
  // -------------------------------------------------------------------------
  {
    // RFC 7677 Section 3 / PBKDF2-HMAC-SHA256 deterministic check
    const std::string pw = "pencil";
    const auto salt = crypto::base64_decode("W22ZaJ0SNY7soEsUEjb6gQ==");
    PCHAT_EXPECT(salt.has_value());
    const auto dk = crypto::pbkdf2_hmac_sha256(
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(pw.data()), pw.size()),
        *salt, 4096, 32);
    PCHAT_EXPECT(dk.size() == 32u);

    proto::irc::scram_sha256_client cli;
    proto::irc::scram_sha256_server_sim srv("pencil", "W22ZaJ0SNY7soEsUEjb6gQ==", 4096,
                                            "3rfcNHYJY1ZVvWVs7j");
    const std::string c1 = cli.start("user", "pencil", "rOprNGfwEbeRWgbNEkqO");
    PCHAT_EXPECT(c1 == "n,,n=user,r=rOprNGfwEbeRWgbNEkqO");
    const auto s1 = srv.handle_client_first(c1);
    PCHAT_EXPECT(s1.has_value());
    const auto c2 = cli.process_server_first(*s1);
    PCHAT_EXPECT(c2.has_value() && c2->starts_with("c=biws,r=rOprNGfwEbeRWgbNEkqO"));
    const auto s2 = srv.handle_client_final(*c2);
    PCHAT_EXPECT(s2.has_value() && s2->starts_with("v="));
    PCHAT_EXPECT(cli.verify_server_final(*s2));
    PCHAT_EXPECT(cli.is_verified());

    // Tampered server signature must fail verification
    proto::irc::scram_sha256_client cli2;
    const std::string c1b = cli2.start("user", "pencil", "nonce2");
    const auto s1b = srv.handle_client_first(c1b);
    PCHAT_EXPECT(s1b.has_value() && cli2.process_server_first(*s1b).has_value());
    PCHAT_EXPECT(!cli2.verify_server_final("v=AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA="));

    // Wrong password must fail server proof verification
    proto::irc::scram_sha256_client bad_cli;
    const std::string bc1 = bad_cli.start("user", "wrongpass", "nonce3");
    const auto bs1 = srv.handle_client_first(bc1);
    const auto bc2 = bad_cli.process_server_first(*bs1);
    PCHAT_EXPECT(bc2.has_value());
    PCHAT_EXPECT(!srv.handle_client_final(*bc2).has_value());

    // Full IRCv3 session wire-level SCRAM-SHA-256 handshake
    proto::irc::irc_config scfg;
    scfg.nick = "anton";
    scfg.sasl = proto::irc::sasl_mechanism::scram_sha_256;
    scfg.sasl_account = "anton";
    scfg.sasl_password = "super-secret-password";
    scfg.scram_client_nonce = "cli_nonce_42";
    proto::irc::ircv3_session ssess(scfg);
    core::chat_store sstore;
    (void)ssess.on_line(":irc.ergo.chat CAP * LS :sasl=SCRAM-SHA-256,PLAIN message-tags batch", sstore);
    const auto ack_out = ssess.on_line(":irc.ergo.chat CAP * ACK :sasl message-tags batch", sstore);
    PCHAT_EXPECT(ack_out.size() == 1u && ack_out[0] == "AUTHENTICATE SCRAM-SHA-256\r\n");

    const auto cf_lines = ssess.on_line("AUTHENTICATE +", sstore);
    PCHAT_EXPECT(cf_lines.size() == 1u && cf_lines[0].starts_with("AUTHENTICATE "));
    const std::string cf_b64 = cf_lines[0].substr(13, cf_lines[0].size() - 15);
    const auto cf_raw = crypto::base64_decode(cf_b64);
    PCHAT_EXPECT(cf_raw.has_value());

    proto::irc::scram_sha256_server_sim wsrv("super-secret-password", "c2FsdF8xMjM0NTY=", 4096,
                                             "srv_nonce_99");
    const auto ws1 = wsrv.handle_client_first(
        std::string_view(reinterpret_cast<const char *>(cf_raw->data()), cf_raw->size()));
    PCHAT_EXPECT(ws1.has_value());
    const std::string ws1_b64 = crypto::base64_encode(
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(ws1->data()),
                                      ws1->size()),
        true);
    const auto cfin_lines = ssess.on_line("AUTHENTICATE " + ws1_b64, sstore);
    PCHAT_EXPECT(cfin_lines.size() == 1u);
    const auto cfin_raw = crypto::base64_decode(cfin_lines[0].substr(13, cfin_lines[0].size() - 15));
    PCHAT_EXPECT(cfin_raw.has_value());
    const auto ws2 = wsrv.handle_client_final(
        std::string_view(reinterpret_cast<const char *>(cfin_raw->data()), cfin_raw->size()));
    PCHAT_EXPECT(ws2.has_value());
    const std::string ws2_b64 = crypto::base64_encode(
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(ws2->data()),
                                      ws2->size()),
        true);
    const auto fin_ack = ssess.on_line("AUTHENTICATE " + ws2_b64, sstore);
    PCHAT_EXPECT(fin_ack.size() == 1u && fin_ack[0] == "AUTHENTICATE +\r\n");
    PCHAT_EXPECT(ssess.is_scram_verified());
    const auto cap_end = ssess.on_line(":irc.ergo.chat 903 anton :SASL success", sstore);
    PCHAT_EXPECT(ssess.is_sasl_authenticated() && cap_end.size() == 1u &&
                 cap_end[0] == "CAP END\r\n");
  }

  // -------------------------------------------------------------------------
  // 2. M147: CHATHISTORY, Netjoin/Netsplit, Soju, MONITOR, Redact/Edit, Presence
  // -------------------------------------------------------------------------
  {
    PCHAT_EXPECT(proto::irc::ircv3_session::build_chathistory_after("#cpp", "msgid=m1", 25) ==
                 "CHATHISTORY AFTER #cpp msgid=m1 25\r\n");
    PCHAT_EXPECT(proto::irc::ircv3_session::build_chathistory_between("#cpp", "msgid=m1",
                                                                      "msgid=m9", 50) ==
                 "CHATHISTORY BETWEEN #cpp msgid=m1 msgid=m9 50\r\n");
    PCHAT_EXPECT(proto::irc::ircv3_session::build_chathistory_around("#cpp", "msgid=m5", 10) ==
                 "CHATHISTORY AROUND #cpp msgid=m5 10\r\n");
    PCHAT_EXPECT(proto::irc::ircv3_session::build_chathistory_targets(
                     "timestamp=2026-12-01T00:00:00Z", "timestamp=2026-12-26T00:00:00Z", 20) ==
                 "CHATHISTORY TARGETS timestamp=2026-12-01T00:00:00Z "
                 "timestamp=2026-12-26T00:00:00Z 20\r\n");

    const std::string lbl = proto::irc::ircv3_session::build_labeled_line("WHOIS alice", "req-42");
    PCHAT_EXPECT(lbl.find("@label=req-42 WHOIS alice") != std::string::npos);

    proto::irc::irc_config cfg;
    cfg.server_host = "bouncer.progressive.chat";
    cfg.nick = "anton";
    proto::irc::ircv3_session sess(cfg);
    core::chat_store store;

    // ISUPPORT + cap-notify + labeled-response
    (void)sess.on_line(":srv 005 anton MONITOR=100 PREFIX=(qaohv)~&@%+ :are supported", store);
    PCHAT_EXPECT(sess.isupport_monitor_limit() == 100u);
    const auto cap_new = sess.on_line(":srv CAP anton NEW :draft/message-redaction", store);
    PCHAT_EXPECT(cap_new.size() == 1u && cap_new[0].find("draft/message-redaction") != std::string::npos);

    sess.register_label("lbl-1", "WHOIS");
    (void)sess.on_line("@label=lbl-1 :srv ACK", store);
    PCHAT_EXPECT(sess.labeled_responses_matched() == 1u);

    // Soju bouncer networks
    (void)sess.on_line("BOUNCER NETWORK 1 name=Libera;host=irc.libera.chat;port=6697;tls=1;nick=anton;state=connected",
                       store);
    PCHAT_EXPECT(sess.bouncer_networks().size() == 1u);
    PCHAT_EXPECT(sess.bouncer_networks().at("1").host == "irc.libera.chat");

    // MONITOR online/offline buddy tracker
    (void)sess.on_line(":srv 730 anton :alice!a@h,bob!b@h", store);
    (void)sess.on_line(":srv 731 anton :charlie", store);
    PCHAT_EXPECT(sess.monitored_online().contains("alice") && sess.monitored_online().contains("bob"));
    PCHAT_EXPECT(sess.monitored_offline().contains("charlie"));

    // CHATHISTORY TARGETS batch
    (void)sess.on_line(":srv BATCH +t1 draft/chathistory-targets", store);
    (void)sess.on_line("@batch=t1 :srv CHATHISTORY TARGETS #cpp 2026-12-26T10:00:00Z", store);
    (void)sess.on_line(":srv BATCH -t1", store);
    PCHAT_EXPECT(sess.chathistory_targets().size() == 1u &&
                 sess.chathistory_targets()[0].target == "#cpp");

    // Netjoin & Netsplit collapsing
    (void)sess.on_line(":srv BATCH +nj1 netjoin a.irc b.irc", store);
    (void)sess.on_line("@batch=nj1 :alice!a@h JOIN #cpp", store);
    (void)sess.on_line("@batch=nj1 :bob!b@h JOIN #cpp", store);
    (void)sess.on_line(":srv BATCH -nj1", store);
    (void)sess.on_line(":srv BATCH +ns1 netsplit a.irc b.irc", store);
    (void)sess.on_line("@batch=ns1 :alice!a@h QUIT :a.irc b.irc", store);
    (void)sess.on_line(":srv BATCH -ns1", store);
    PCHAT_EXPECT(sess.netjoin_batches_collapsed() == 1u &&
                 sess.netsplit_batches_collapsed() == 1u);

    // multi-prefix, extended-join, account-notify, away-notify, chghost, setname
    (void)sess.on_line(":srv 353 anton = #cpp :~@alice +bob charlie", store);
    PCHAT_EXPECT(sess.channel_members().at("#cpp").at("alice") == "~@");
    PCHAT_EXPECT(sess.channel_members().at("#cpp").at("bob") == "+");
    (void)sess.on_line(":dana!d@old JOIN #cpp dana_acct :Dana Real", store);
    (void)sess.on_line(":dana!d@old ACCOUNT dana_new", store);
    (void)sess.on_line(":dana!d@old AWAY :grabbing coffee", store);
    (void)sess.on_line(":dana!d@old CHGHOST d2 new.host", store);
    (void)sess.on_line(":dana!d2@new.host SETNAME :Dana Updated", store);
    const auto &dm = sess.members().at("dana");
    PCHAT_EXPECT(dm.account == "dana_new" && dm.away && dm.away_reason == "grabbing coffee" &&
                 dm.user == "d2" && dm.host == "new.host" && dm.realname == "Dana Updated");

    // draft/message-edit & draft/message-redaction
    (void)sess.on_line("@msgid=msg1;time=2026-12-26T12:00:00.000Z :alice!a@h PRIVMSG #cpp :v1 text",
                       store);
    (void)sess.on_line(
        "@+draft/edit=msg1;msgid=msg2;time=2026-12-26T12:01:00.000Z :alice!a@h PRIVMSG #cpp :v2 text",
        store);
    (void)sess.on_line("@msgid=msg3 :bob!b@h PRIVMSG #cpp :to be deleted", store);
    (void)sess.on_line(":bob!b@h REDACT #cpp msg3 :oops", store);
    PCHAT_EXPECT(sess.edited_count() == 1u && sess.redacted_count() == 1u);

    const auto &tl = store.timelines.at("irc:bouncer.progressive.chat/#cpp");
    bool saw_edited = false;
    bool saw_redacted = false;
    for (const auto &ev : tl) {
      if (ev.id.value == "msg1" && ev.body == "v2 text" && ev.edit_history.size() == 1u &&
          ev.edit_history[0].body == "v1 text") {
        saw_edited = true;
      }
      if (ev.id.value == "msg3" && ev.kind == core::message_kind::redacted &&
          ev.body.find("oops") != std::string::npos) {
        saw_redacted = true;
      }
    }
    PCHAT_EXPECT(saw_edited && saw_redacted);
    PCHAT_EXPECT(proto::irc::kImplementedIrcV3Specs.size() == 25u);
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

  PCHAT_EXPECT(runtime::handle_slash_command("/irc scram anton secret26", rid, store, rt, worker,
                                             &wm_mgr)
                   .message.find("VERIFIED") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/irc networks add Libera irc.libera.chat 6697 anton",
                                             rid, store, rt, worker, &wm_mgr)
                   .message.find("ADDNETWORK") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/irc monitor add alice bob", rid, store, rt, worker,
                                             &wm_mgr)
                   .message.find("MONITOR + alice,bob") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/irc redact #cpp msg9 typo", rid, store, rt, worker,
                                             &wm_mgr)
                   .message.find("REDACT #cpp msg9 :typo") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/irc history #cpp around msgid=m5 20", rid, store, rt,
                                             worker, &wm_mgr)
                   .message.find("CHATHISTORY AROUND #cpp msgid=m5 20") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/irc parity", rid, store, rt, worker, &wm_mgr)
                   .message.find("25 specs implemented") != std::string::npos);

  const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
  PCHAT_EXPECT(doc.find("\"ircv3_specs_implemented\":25") != std::string::npos);

  pchat_ios_engine_init();
  const std::string irc_j = pchat_ios_irc_v3_json();
  PCHAT_EXPECT(irc_j.find("\"implemented_count\":25") != std::string::npos &&
               irc_j.find("\"sasl_scram_sha256\":true") != std::string::npos);

  worker.stop();
  return pchat::test::finish("m147_m148");
}
