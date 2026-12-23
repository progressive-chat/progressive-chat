// SPDX-License-Identifier: AGPL-3.0-only
// Unit tests for Layer 2 sans-I/O Matrix, IRCv3, and XMPP protocol modules.
module;
#include "tests.h"

export module pchat.test.proto;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.xml;
import pchat.core.model;
import pchat.proto.matrix;
import pchat.proto.irc;
import pchat.proto.xmpp;

int main() {
  using namespace pchat;

  // Matrix MSC3952 + MSC4095 + m.thread parsing
  const auto raw_mtx = core::json::parse(R"({
    "type": "m.room.message",
    "event_id": "$evt42",
    "sender": "@alice:matrix.org",
    "origin_server_ts": 1798050000000,
    "content": {
      "msgtype": "m.text",
      "body": "Check https://progressive.chat",
      "m.mentions": {"user_ids": ["@anton:progressive.chat"], "room": false},
      "m.relates_to": {"rel_type": "m.thread", "event_id": "$root1", "m.in_reply_to": {"event_id": "$prev1"}},
      "org.matrix.msc4095.url_previews": [{"og:url": "https://progressive.chat", "og:title": "Progressive Chat"}]
    }
  })");
  PCHAT_EXPECT(raw_mtx.has_value());
  const auto ev = proto::matrix::parse_message_event(core::room_id{"!r:matrix"}, *raw_mtx);
  PCHAT_EXPECT(ev.has_value());
  PCHAT_EXPECT(ev->thread_root && ev->thread_root->value == "$root1");
  PCHAT_EXPECT(ev->reply_to && ev->reply_to->value == "$prev1");
  PCHAT_EXPECT(ev->intentional_mentions.size() == 1);
  PCHAT_EXPECT(ev->previews.size() == 1 && ev->previews[0].embedded_encrypted);

  // Matrix MSC3765 rich topic & power levels
  core::room_summary room;
  const auto topic_json = core::json::parse(
      R"({"topic":"Plain","m.topic":[{"mimetype":"text/html","body":"<b>Rich</b>"}]})");
  proto::matrix::apply_rich_topic(room, *topic_json);
  PCHAT_EXPECT(room.topic_plain == "Plain" && room.topic_html == "<b>Rich</b>");

  const auto pl_json = core::json::parse(R"({"users":{"@mod:srv":50},"kick":50,"ban":75})");
  const auto pl = proto::matrix::parse_power_levels(*pl_json);
  PCHAT_EXPECT(pl.can_kick("@mod:srv") && !pl.can_ban("@mod:srv"));

  // IRCv3 tags, escaping, prefix, and roundtrip serialization
  const auto irc_msg = proto::irc::parse_line(
      R"(@time=2026-12-23T19:00:00Z;+draft/reply=abc\:1\s2 :alice!u@host PRIVMSG #cpp26 :Hello IRCv3!)");
  PCHAT_EXPECT(irc_msg.has_value());
  PCHAT_EXPECT(irc_msg->tag("+draft/reply") == "abc;1 2");
  PCHAT_EXPECT(irc_msg->source.nick_or_server == "alice");
  PCHAT_EXPECT(irc_msg->command == "PRIVMSG");
  PCHAT_EXPECT(irc_msg->param(0) == "#cpp26" && irc_msg->param(1) == "Hello IRCv3!");
  const auto wire = proto::irc::serialize_line(*irc_msg);
  const auto irc_rt = proto::irc::parse_line(wire);
  PCHAT_EXPECT(irc_rt.has_value() && *irc_rt == *irc_msg);

  // XMPP JID, XEP-0280 Carbon unwrap, XEP-0461 Reply, XEP-0384 OMEMO, XEP-0198 SM
  const auto parsed_jid = proto::xmpp::jid::parse("anton@progressive.chat/ipad");
  PCHAT_EXPECT(parsed_jid.has_value() && parsed_jid->bare() == "anton@progressive.chat" &&
               parsed_jid->resource == "ipad");

  const std::string stanza = proto::xmpp::build_chat_stanza("bob@example.org", "m1", "Hello XMPP",
                                                            "chat", "orig-0");
  const auto xmpp_el = core::xml::parse(stanza);
  PCHAT_EXPECT(xmpp_el.has_value());
  const auto xmpp_msg = proto::xmpp::parse_message_stanza(*xmpp_el);
  PCHAT_EXPECT(xmpp_msg.has_value() && xmpp_msg->body == "Hello XMPP" &&
               xmpp_msg->reply_to_id == "orig-0");

  proto::xmpp::stream_management_state sm;
  sm.on_outbound_stanza();
  sm.on_outbound_stanza();
  sm.on_server_ack(1);
  PCHAT_EXPECT(sm.unacked_count() == 1);

  return pchat::test::finish("pchat-proto-test");
}
