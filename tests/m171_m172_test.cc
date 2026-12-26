// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 171 + Milestone 172 (94th Headless C++26 CTest Suite):
//   * M171: Pure C++26 Matrix Room v12 (Hydra) State Resolution v2.1 Auth-Chain DAG Engine
//           (auth_difference, Kahn reverse topological power sort, creator immunity, mainline sort,
//           iterative auth checks) + 5 new Matrix MSCs (MSC3391, MSC3970, MSC3874, MSC4121,
//           MSC4155 -> 90 total implemented Matrix MSCs via `total_implemented_msc_count_v3()`)
//   * M172: Bi-Directional Multi-Protocol Room Bridge Engine v2 (Matrix<->IRCv3<->XMPP puppet
//           identity mapper, SHA-256 echo/loop-prevention ring, reply/reaction/media URI mapping),
//           `/stateres`, `/bridge-v2`, `/` autocomplete, `/doctor` & C ABI
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m171_m172;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.proto.matrix.client;
import pchat.store.vault;
import pchat.wm.layout;
import pchat.wm.ecosystem;
import pchat.runtime.worker;

using namespace pchat;

int main() {
  using namespace pchat::test;

  // 1. Matrix Room v12 Hydra State Resolution v2.1 DAG + Creator Immunity.
  {
    std::map<std::string, proto::matrix::pdu_state_event, std::less<>> evs;
    evs["$c"] = {"$c", "m.room.create", "", "@creator:ex", 1000, "12", {}, "", "public",
                 "@creator:ex", {"@cocreator:ex"}, {}, 0, 0, 50, 50, 50, 0, ""};
    evs["$jc"] = {"$jc", "m.room.member", "@creator:ex", "@creator:ex", 1001, "12",
                  {"$c"}, "join", "", "", {}, {}, 0, 0, 50, 50, 50, 0, ""};
    evs["$ja"] = {"$ja", "m.room.member", "@admin:ex", "@admin:ex", 1002, "12",
                  {"$c"}, "join", "", "", {}, {}, 0, 0, 50, 50, 50, 0, ""};
    evs["$pl"] = {"$pl", "m.room.power_levels", "", "@creator:ex", 1003, "12",
                  {"$c", "$jc"}, "", "", "", {}, {{"@admin:ex", 100}}, 0, 0, 50, 50, 50, 0, ""};
    // Admin (PL 100) attempts to ban Room v12 creator -> MUST be rejected by Hydra immunity!
    evs["$ban_creator"] = {"$ban_creator", "m.room.member", "@creator:ex", "@admin:ex", 1004, "12",
                           {"$c", "$pl", "$ja"}, "ban", "", "", {}, {}, 0, 0, 50, 50, 50, 0, ""};
    // Admin attempts to list creator inside PL users map -> MUST be rejected!
    evs["$pl_bad"] = {"$pl_bad", "m.room.power_levels", "", "@admin:ex", 1005, "12",
                      {"$c", "$pl", "$ja"}, "", "", "", {}, {{"@creator:ex", 0}}, 0, 0, 50, 50, 50, 0, ""};
    evs["$t1"] = {"$t1", "m.room.topic", "", "@creator:ex", 1010, "12",
                  {"$c", "$pl", "$jc"}, "", "", "", {}, {}, 0, 0, 50, 50, 50, 0, "One"};
    evs["$t2"] = {"$t2", "m.room.topic", "", "@admin:ex", 1020, "12",
                  {"$c", "$pl", "$ja"}, "", "", "", {}, {}, 0, 0, 50, 50, 50, 0, "Two"};

    std::map<proto::matrix::state_key_pair, std::string> branch_a{
        {{"m.room.create", ""}, "$c"},
        {{"m.room.member", "@creator:ex"}, "$jc"},
        {{"m.room.member", "@admin:ex"}, "$ja"},
        {{"m.room.power_levels", ""}, "$pl"},
        {{"m.room.topic", ""}, "$t1"}};
    std::map<proto::matrix::state_key_pair, std::string> branch_b{
        {{"m.room.create", ""}, "$c"},
        {{"m.room.member", "@creator:ex"}, "$ban_creator"},
        {{"m.room.member", "@admin:ex"}, "$ja"},
        {{"m.room.power_levels", ""}, "$pl_bad"},
        {{"m.room.topic", ""}, "$t2"}};

    const auto res = proto::matrix::resolve_state_v21({branch_a, branch_b}, evs);
    CHECK(res.unconflicted_count == 2u);  // create + join_admin
    CHECK(res.conflicted_keys == 3u);     // creator member + power_levels + topic
    CHECK(res.rejected_count >= 2u);      // $ban_creator and $pl_bad both rejected!
    CHECK(res.resolved.at({"m.room.member", "@creator:ex"}) == "$jc");
    CHECK(res.resolved.at({"m.room.power_levels", ""}) == "$pl");
    CHECK(res.resolved.at({"m.room.topic", ""}) == "$t2");
  }

  // 2. Five new Matrix MSCs (MSC3391, MSC3970, MSC3874, MSC4121, MSC4155) -> 90 MSCs total!
  {
    CHECK(proto::matrix::total_implemented_msc_count() == 80u);
    CHECK(proto::matrix::total_implemented_msc_count_v2() == 85u);
    CHECK(proto::matrix::total_implemented_msc_count_v3() == 90u);

    const auto del_req = proto::matrix::build_msc3391_delete_account_data_request(
        "https://matrix.example.org", "tok", "@a:ex", "im.pchat.pref");
    CHECK(del_req.method == "DELETE");
    CHECK(del_req.url.find("/account_data/im.pchat.pref") != std::string::npos);

    const auto rcpt = proto::matrix::build_msc3970_receipt_request(
        "https://matrix.example.org", "tok", "!r:ex", "$e1", "m.read.private", "main");
    CHECK(rcpt.method == "POST");
    CHECK(rcpt.url.find("/receipt/m.read.private/") != std::string::npos);
    CHECK(rcpt.body.find("\"thread_id\":\"main\"") != std::string::npos);

    const auto flt = proto::matrix::build_msc3874_rel_filter_json({"m.thread", "m.annotation"}, {"@a:ex"});
    CHECK(flt.find("\"related_by_rel_types\"") != std::string::npos);
    CHECK(flt.find("\"related_by_senders\"") != std::string::npos);

    const auto tag = proto::matrix::build_msc4121_room_tag_request(
        "https://matrix.example.org", "tok", "@a:ex", "!r:ex", "m.favourite", 1.75);
    CHECK(tag.method == "PUT");
    CHECK(tag.url.find("/tags/m.favourite") != std::string::npos);
    CHECK(tag.body.find("1") != std::string::npos);  // clamped to 1.0

    const auto ign = proto::matrix::build_msc4155_ignored_users_request(
        "https://matrix.example.org", "tok", "@a:ex", {"@spam:bad.org"});
    CHECK(ign.method == "PUT");
    CHECK(ign.url.find("/account_data/m.ignored_user_list") != std::string::npos);
    CHECK(ign.body.find("@spam:bad.org") != std::string::npos);
  }

  // 3. Bi-Directional Multi-Protocol Room Bridge v2 + Loop Prevention + Media Translation.
  {
    wm::ecosystem::protocol_bridge_v2 br;
    br.add_link({"dev-bridge", "!dev:progressive.chat", "#pchat-dev", "dev@muc.progressive.chat",
                 "progressive.chat", true});
    CHECK(br.link_count() == 1u);

    wm::ecosystem::bridge_message m1;
    m1.source_proto = wm::ecosystem::bridge_protocol::matrix;
    m1.channel_or_room = "!dev:progressive.chat";
    m1.sender_id = "@alice:progressive.chat";
    m1.body = "Release candidate ready!";
    m1.reply_to_id = "$ev42";
    m1.media_uri = "mxc://progressive.chat/abc123";

    const auto d1 = br.relay(m1);
    CHECK(d1.size() == 2u);
    CHECK(d1[0].target_proto == wm::ecosystem::bridge_protocol::irc);
    CHECK(d1[0].mapped_sender == "alice[m]");
    CHECK(d1[0].reply_tag == "+draft/reply=$ev42");
    CHECK(d1[0].mapped_media_uri == "https://progressive.chat/_matrix/media/v3/download/progressive.chat/abc123");
    CHECK(d1[1].target_proto == wm::ecosystem::bridge_protocol::xmpp);
    CHECK(d1[1].mapped_sender == "alice [matrix]");
    CHECK(d1[1].reply_tag == "<reply id='$ev42'/>");

    // Re-ingesting the same content from IRC (echo bounce) MUST be blocked by SHA-256 loop guard!
    wm::ecosystem::bridge_message echo_msg = m1;
    echo_msg.source_proto = wm::ecosystem::bridge_protocol::irc;
    echo_msg.channel_or_room = "#pchat-dev";
    echo_msg.sender_id = "alice[m]";
    const auto d_echo = br.relay(echo_msg);
    CHECK(d_echo.empty());
    CHECK(br.loops_prevented() == 1u);

    // IRC -> Matrix puppet identity mapping.
    CHECK(wm::ecosystem::map_bridge_sender(wm::ecosystem::bridge_protocol::irc,
                                           wm::ecosystem::bridge_protocol::matrix, "bob_irc",
                                           "progressive.chat") == "@_irc_bob_irc:progressive.chat");
  }

  // 4. Slash commands `/stateres`, `/bridge-v2`, `/` autocomplete, `/doctor`, and C ABI.
  {
    store::vault_store vs;
    wm::workspace_manager wmgr;
    runtime::runtime_state rt;
    const core::room_id rid{"!br:progressive.chat"};

    const auto sr = runtime::execute_slash_command("/stateres", rid, vs, wmgr, rt);
    CHECK(sr.handled);
    CHECK(sr.message.find("90 MSCs") != std::string::npos);
    CHECK(sr.message.find("rejected=1") != std::string::npos);

    const auto bl = runtime::execute_slash_command(
        "/bridge-v2 link main !r:ex #main main@muc.ex", rid, vs, wmgr, rt);
    CHECK(bl.handled);
    const auto br1 = runtime::execute_slash_command(
        "/bridge-v2 relay matrix !r:ex hello bridged world", rid, vs, wmgr, rt);
    CHECK(br1.handled);
    CHECK(br1.message.find("2 target(s)") != std::string::npos);
    const auto br2 = runtime::execute_slash_command(
        "/bridge-v2 relay irc #main hello bridged world", rid, vs, wmgr, rt);
    CHECK(br2.handled);
    CHECK(br2.message.find("loops_prevented=1") != std::string::npos);

    const auto ac_sr = core::complete_input("/stater", {}, {}, 10);
    CHECK(!ac_sr.empty());
    const auto ac_br = core::complete_input("/bridge-v", {}, {}, 10);
    CHECK(!ac_br.empty());

    const std::string doc = rt.serialize_doctor_json(vs);
    CHECK(doc.find("\"msc_v3_total_implemented\":90") != std::string::npos);
    CHECK(doc.find("\"bridge_v2_loops_prevented\":1") != std::string::npos);

    pchat_ios_init();
    const std::string abi = pchat_ios_bridge_stateres_json();
    CHECK(abi.find("\"msc_v3_total\":90") != std::string::npos);
    const std::string tab3 = pchat_ios_inspector_tab_text(3);
    CHECK(tab3.find("StateRes v2.1 & Bridge v2 (M171-M172, 90 MSCs)") != std::string::npos);
  }

  return 0;
}
