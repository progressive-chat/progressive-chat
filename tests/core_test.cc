// SPDX-License-Identifier: AGPL-3.0-only
// Unit tests for Layer 0 core modules: types, JSON, XML, model, and markdown/sed/mentions.
module;
#include "tests.h"

export module pchat.test.core;

import std;
import pchat.version;
import pchat.core.types;
import pchat.core.json;
import pchat.core.xml;
import pchat.core.model;
import pchat.core.markdown;

int main() {
  using namespace pchat;
  using namespace pchat::core;

  // Version & license
  PCHAT_EXPECT(!version_string().empty());
  PCHAT_EXPECT(license_id() == "AGPL-3.0-only");

  // JSON parse + canonical key-sorted serialization
  auto parsed = json::parse(R"({"z":1,"a":[true,false,null,"hi\n"],"m":{"b":2,"a":3}})");
  PCHAT_EXPECT(parsed.has_value());
  PCHAT_EXPECT(parsed->int_at("z") == 1);
  const std::string canonical = json::dump_canonical(*parsed);
  PCHAT_EXPECT(canonical == R"({"a":[true,false,null,"hi\n"],"m":{"a":3,"b":2},"z":1})");
  PCHAT_EXPECT(!json::parse("{bad").has_value());

  // XML parse & roundtrip
  auto el = xml::parse(R"(<message to="bob@example.org" type="chat"><body>Hi &amp; bye</body></message>)");
  PCHAT_EXPECT(el.has_value());
  PCHAT_EXPECT(el->attr("to") == "bob@example.org");
  PCHAT_EXPECT(el->child("body") != nullptr);
  PCHAT_EXPECT(el->child("body")->text == "Hi & bye");
  PCHAT_EXPECT(xml::serialize(*el) ==
               R"(<message to="bob@example.org" type="chat"><body>Hi &amp; bye</body></message>)");

  // Slash commands, sed substitutions, and MSC3952 intentional mentions
  auto cmd = markdown::parse_slash_command("/Agent summarize #room");
  PCHAT_EXPECT(cmd.has_value() && cmd->name == "agent" && cmd->args == "summarize #room");
  PCHAT_EXPECT(!markdown::parse_slash_command("//escaped").has_value());

  auto sed = markdown::parse_sed("s/typo/fixed/gi");
  PCHAT_EXPECT(sed.has_value() && sed->global && sed->case_insensitive);
  auto edited = markdown::apply_sed("A TYPO and another typo", *sed);
  PCHAT_EXPECT(edited.has_value() && *edited == "A fixed and another fixed");

  auto mentions = markdown::extract_mentions("Hello @alice:matrix.org and @room see #dev:progressive.chat!");
  PCHAT_EXPECT(mentions.room_mention);
  PCHAT_EXPECT(mentions.user_ids.size() == 1 && mentions.user_ids[0] == "@alice:matrix.org");
  PCHAT_EXPECT(mentions.room_aliases.size() == 1 && mentions.room_aliases[0] == "#dev:progressive.chat");

  // Chat store room sort & offline outbox
  chat_store store;
  store.rooms.push_back({.id = room_id{"r1"}, .name = "Normal", .last_activity_ts = 100});
  store.rooms.push_back({.id = room_id{"r2"}, .name = "Pinned", .last_activity_ts = 50, .pinned = true});
  store.sort_rooms();
  PCHAT_EXPECT(store.rooms[0].id.value == "r2");
  store.append_event({.id = event_id{"e1"},
                      .room = room_id{"r2"},
                      .body = "Queued offline",
                      .origin_server_ts = 200,
                      .delivery = delivery_state::offline_queued});
  PCHAT_EXPECT(store.offline_outbox.size() == 1);

  return pchat::test::finish("pchat-core-test");
}
