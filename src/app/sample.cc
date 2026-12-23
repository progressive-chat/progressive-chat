// SPDX-License-Identifier: AGPL-3.0-only
// pchat.app.sample -- Built-in offline demonstration store showcasing Matrix
// E2EE, IRCv3, XMPP, unified Agentic AI sessions, and Progressive Radio in
// Progressive Chat's Voyage UI and Quasi-WM.
export module pchat.app.sample;

import std;
import pchat.core.types;
import pchat.core.model;

export namespace pchat::app {

[[nodiscard]] inline core::chat_store build_sample_store() {
  core::chat_store store;
  store.last_list_refresh_ts = 1798050000000LL;

  store.accounts.push_back({
      .id = core::account_id{"acc-matrix"},
      .protocol = core::protocol_kind::matrix,
      .self_user = core::user_id{"@anton:progressive.chat"},
      .display_name = "Anton",
      .homeserver_or_endpoint = "https://progressive.chat",
      .device_id = "PCHAT26CPP",
      .enabled = true,
      .connected = true,
      .proxy_kind = core::transport_proxy_kind::direct,
  });
  store.accounts.push_back({
      .id = core::account_id{"acc-irc"},
      .protocol = core::protocol_kind::irc,
      .self_user = core::user_id{"anton"},
      .display_name = "anton",
      .homeserver_or_endpoint = "irc.libera.chat:6697",
      .enabled = true,
      .connected = true,
  });
  store.accounts.push_back({
      .id = core::account_id{"acc-xmpp"},
      .protocol = core::protocol_kind::xmpp,
      .self_user = core::user_id{"anton@progressive.chat"},
      .display_name = "Anton",
      .homeserver_or_endpoint = "progressive.chat:5222",
      .enabled = true,
      .connected = true,
  });
  store.accounts.push_back({
      .id = core::account_id{"acc-agent"},
      .protocol = core::protocol_kind::agent,
      .self_user = core::user_id{"local:agyremote"},
      .display_name = "AgyRemote",
      .homeserver_or_endpoint = "http://127.0.0.1:24190",
      .enabled = true,
      .connected = true,
  });

  store.spaces.push_back({core::space_id{"sp-all"}, "All Chats", "ALL", std::nullopt, {}, 5, 1});
  store.spaces.push_back(
      {core::space_id{"sp-matrix"}, "Matrix", "MTX", std::nullopt, {core::room_id{"!prog:matrix"}}, 3, 1});
  store.spaces.push_back(
      {core::space_id{"sp-irc"}, "IRC", "IRC", std::nullopt, {core::room_id{"#cpp26@libera"}}, 1, 0});
  store.spaces.push_back(
      {core::space_id{"sp-xmpp"}, "XMPP", "XMP", std::nullopt, {core::room_id{"xmpp:dev@conf"}}, 1, 0});
  store.spaces.push_back(
      {core::space_id{"sp-agents"}, "Agents", "AI", std::nullopt, {core::room_id{"agent:pchat-core"}}, 0, 0});

  // 1. Matrix E2EE room
  core::room_summary mtx_room;
  mtx_room.id = core::room_id{"!prog:matrix"};
  mtx_room.account = core::account_id{"acc-matrix"};
  mtx_room.protocol = core::protocol_kind::matrix;
  mtx_room.kind = core::room_kind::group;
  mtx_room.name = "#community:progressive.chat";
  mtx_room.canonical_alias = "#community:progressive.chat";
  mtx_room.topic_plain = "Pure C++26 cross-platform Matrix, IRCv3, XMPP & Agent workspace";
  mtx_room.unread_count = 3;
  mtx_room.highlight_count = 1;
  mtx_room.pinned = true;
  mtx_room.encryption = core::encryption_state::verified;
  mtx_room.typing_users.push_back("@alice:matrix.org");
  mtx_room.parent_spaces.push_back(core::space_id{"sp-matrix"});
  store.rooms.push_back(mtx_room);

  // 2. Agent session
  core::room_summary agent_room;
  agent_room.id = core::room_id{"agent:pchat-core"};
  agent_room.account = core::account_id{"acc-agent"};
  agent_room.protocol = core::protocol_kind::agent;
  agent_room.kind = core::room_kind::agent_session;
  agent_room.name = "Agent: progressive-chat (AgyRemote)";
  agent_room.topic_plain = "Antigravity + FreeHand + OpenCode + Hermes unified C++26 harness";
  agent_room.pinned = true;
  agent_room.active_model = "claude-sonnet-4-5";
  agent_room.harness_profile = "Antigravity";
  agent_room.context_used_tokens = 24'800;
  agent_room.context_limit_tokens = 200'000;
  agent_room.parent_spaces.push_back(core::space_id{"sp-agents"});
  store.rooms.push_back(agent_room);

  // 3. IRCv3 channel
  core::room_summary irc_room;
  irc_room.id = core::room_id{"#cpp26@libera"};
  irc_room.account = core::account_id{"acc-irc"};
  irc_room.protocol = core::protocol_kind::irc;
  irc_room.kind = core::room_kind::irc_channel;
  irc_room.name = "#cpp26 (Libera.Chat)";
  irc_room.topic_plain = "IRCv3 chathistory, multiline, reply, react & Soju bouncer";
  irc_room.unread_count = 1;
  irc_room.parent_spaces.push_back(core::space_id{"sp-irc"});
  store.rooms.push_back(irc_room);

  // 4. XMPP MUC
  core::room_summary xmpp_room;
  xmpp_room.id = core::room_id{"xmpp:dev@conf"};
  xmpp_room.account = core::account_id{"acc-xmpp"};
  xmpp_room.protocol = core::protocol_kind::xmpp;
  xmpp_room.kind = core::room_kind::xmpp_muc;
  xmpp_room.name = "xmpp-dev@conference.progressive.chat";
  xmpp_room.topic_plain = "OMEMO XEP-0384, MAM XEP-0313, Stream Management XEP-0198";
  xmpp_room.unread_count = 1;
  xmpp_room.encryption = core::encryption_state::verified;
  xmpp_room.parent_spaces.push_back(core::space_id{"sp-xmpp"});
  store.rooms.push_back(xmpp_room);

  // Populate timelines
  store.append_event({
      .id = core::event_id{"$ev1"},
      .room = core::room_id{"!prog:matrix"},
      .sender = core::user_id{"@alice:matrix.org"},
      .sender_display_name = "Alice",
      .kind = core::message_kind::text,
      .body = "Welcome to the rebooted pure C++26 Progressive Chat! Voyage layout + Quasi-WM split panes.",
      .origin_server_ts = 1798049800000LL,
      .encrypted = true,
      .reactions = {core::reaction_group{"+1", {core::user_id{"@anton:progressive.chat"}, core::user_id{"@bob:matrix.org"}}, true}},
  });
  store.append_event({
      .id = core::event_id{"$ev2"},
      .room = core::room_id{"!prog:matrix"},
      .sender = core::user_id{"@anton:progressive.chat"},
      .sender_display_name = "Anton",
      .kind = core::message_kind::text,
      .body = "Pure C++26 modules, 0% Rust E2EE, Progressive Radio & Progressive Browser mounted right inside Quasi-WM.",
      .origin_server_ts = 1798049900000LL,
      .outgoing = true,
      .encrypted = true,
      .reply_to = core::event_id{"$ev1"},
  });
  store.append_event({
      .id = core::event_id{"$ev3"},
      .room = core::room_id{"!prog:matrix"},
      .sender = core::user_id{"@bob:matrix.org"},
      .sender_display_name = "Bob",
      .kind = core::message_kind::text,
      .body = "Try typing s/Voyage/Voyage-C++26/ or /agent summarize to test the composer parser!",
      .origin_server_ts = 1798050000000LL,
      .encrypted = true,
  });

  // Agent session messages
  store.append_event({
      .id = core::event_id{"$ag1"},
      .room = core::room_id{"agent:pchat-core"},
      .sender = core::user_id{"@anton:progressive.chat"},
      .sender_display_name = "Anton",
      .kind = core::message_kind::text,
      .body = "Audit the C++26 module graph and verify zero-Rust E2EE primitives and WM split layout.",
      .origin_server_ts = 1798049850000LL,
      .outgoing = true,
  });
  core::agent_turn_meta meta;
  meta.model_id = "claude-sonnet-4-5";
  meta.harness_profile = "Antigravity";
  meta.thinking_ms = 2400;
  meta.input_tokens = 18'200;
  meta.output_tokens = 6'600;
  meta.thinking_text = "Checked Layer 0..6 module edges: zero UI deps below pchat_ui, SHA-256/HKDF pure C++26.";
  meta.tool_calls.push_back({"tc-1", "read_file", "CMakeLists.txt", "420 lines ok", 18, true});
  meta.tool_calls.push_back({"tc-2", "run_tests", "ctest --output-on-failure", "6/6 suites pass", 410, true});
  store.append_event({
      .id = core::event_id{"$ag2"},
      .room = core::room_id{"agent:pchat-core"},
      .sender = core::user_id{"agent:claude-sonnet-4-5"},
      .sender_display_name = "Agent",
      .kind = core::message_kind::agent_response,
      .body = "All six C++26 layers verified. Pure C++26 SHA-256/HMAC/HKDF, Matrix/IRCv3/XMPP parsers, "
              "multi-harness permission gate, and binary-tree Quasi-WM passed offline tests.",
      .origin_server_ts = 1798049950000LL,
      .agent_meta = std::move(meta),
  });

  // IRCv3 & XMPP sample messages
  store.append_event({
      .id = core::event_id{"irc-1"},
      .room = core::room_id{"#cpp26@libera"},
      .sender = core::user_id{"j4ni"},
      .sender_display_name = "j4ni",
      .kind = core::message_kind::text,
      .body = "IRCv3 CAP 302 + chathistory + draft/multiline ready on the unified C++26 sans-I/O parser.",
      .origin_server_ts = 1798049700000LL,
  });
  store.append_event({
      .id = core::event_id{"xmpp-1"},
      .room = core::room_id{"xmpp:dev@conf"},
      .sender = core::user_id{"daniel@conversations.im"},
      .sender_display_name = "Daniel",
      .kind = core::message_kind::text,
      .body = "XEP-0198 Stream Management, XEP-0280 Carbons, XEP-0444 Reactions & OMEMO XEP-0384 framing online.",
      .origin_server_ts = 1798049600000LL,
      .encrypted = true,
  });

  store.sort_rooms();
  store.active_room = core::room_id{"!prog:matrix"};
  return store;
}

}  // namespace pchat::app
