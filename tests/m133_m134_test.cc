// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 133 + Milestone 134 (75th Headless C++26 CTest Suite):
//   * M133: Matrix v1.16 Project Hydra — Room Version 12 (MSC4289 Privileged Creators with
//           infinite power level & power_levels rejection guard, MSC4291 SHA-256 hash room IDs
//           without `:server.name`) + MSC3946 Dynamic Predecessors (`m.room.predecessor` &
//           cycle-safe predecessor chain resolution), wired into `/sync` and `/room-v12`,
//           `/creators`, `/predecessor`
//   * M134: MSC4133 Extensible User Profiles (`GET/PUT/DELETE /profile/{userId}/{key}` &
//           `extensible_profile_store`), MSC4426 Standardized User Status (`m.status`/`m.call`
//           with TTL expiration & pruning), and Matrix v1.19 MSC2666 Mutual Rooms Lookup
//           (`/v1/mutual_rooms` + offline local fallback), wired into `/profile-field`,
//           `/user-status`, `/mutual-rooms`, `/doctor`, `/` autocomplete & Native C ABI
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m133_m134;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.proto.matrix.client;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // -------------------------------------------------------------------------
  // 1. M133: Room Version 12 Project Hydra (MSC4289 + MSC4291) & MSC3946 Predecessors
  // -------------------------------------------------------------------------
  {
    const std::string create_req_body =
        R"({"creation_content":{"additional_creators":["@co:ex"]},"name":"Hydra","room_version":"12"})";
    const std::string v12_id = proto::matrix::compute_room_v12_id(create_req_body);
    PCHAT_EXPECT(v12_id.size() == 44u && v12_id[0] == '!' &&
                 v12_id.find(':') == std::string::npos);
    PCHAT_EXPECT(proto::matrix::is_room_v12_hash_id(v12_id));
    PCHAT_EXPECT(!proto::matrix::is_room_v12_hash_id("!legacy:matrix.org"));
    PCHAT_EXPECT(!proto::matrix::is_room_v12_hash_id("!short"));

    const auto creq = proto::matrix::build_create_room_v12_request(
        "https://matrix.progressive.chat/", "tok", "Hydra HQ", "v12 room", {"@co:ex"}, true);
    PCHAT_EXPECT(creq.method == "POST" && creq.url.ends_with("/_matrix/client/v3/createRoom"));
    PCHAT_EXPECT(creq.body.find("\"room_version\":\"12\"") != std::string::npos &&
                 creq.body.find("\"additional_creators\":[\"@co:ex\"]") != std::string::npos);

    core::room_summary room;
    room.id = core::room_id{v12_id};
    const std::string create_ev =
        R"({"type":"m.room.create","sender":"@founder:ex","content":{"room_version":"12","additional_creators":["@co:ex"],"predecessor":{"room_id":"!old1:ex","event_id":"$e1"}}})";
    PCHAT_EXPECT(proto::matrix::apply_room_v12_create_event(room, create_ev));
    PCHAT_EXPECT(room.room_version == "12");
    PCHAT_EXPECT(room.powers.is_privileged_creator("@founder:ex"));
    PCHAT_EXPECT(room.powers.is_privileged_creator("@co:ex"));
    PCHAT_EXPECT(!room.powers.is_privileged_creator("@admin:ex"));

    // MSC4289: Creators hold infinite power (> finite admin PL 100 or PL 999999)
    room.powers.users["@admin:ex"] = 100;
    room.powers.users["@mod:ex"] = 50;
    PCHAT_EXPECT(room.powers.level_of("@founder:ex") == core::power_levels::kCreatorInfinitePower);
    PCHAT_EXPECT(room.powers.level_of("@founder:ex") > room.powers.level_of("@admin:ex"));
    PCHAT_EXPECT(room.powers.can_tombstone("@founder:ex"));
    PCHAT_EXPECT(!room.powers.can_tombstone("@admin:ex"));
    // Admin CANNOT demote or touch a privileged creator
    PCHAT_EXPECT(!room.powers.can_modify_user_power("@admin:ex", "@founder:ex", 0));
    PCHAT_EXPECT(!room.powers.can_modify_user_power("@admin:ex", "@co:ex", 50));
    // Creator CAN promote/demote regular users; admin CAN demote lower mod
    PCHAT_EXPECT(room.powers.can_modify_user_power("@founder:ex", "@admin:ex", 50));
    PCHAT_EXPECT(room.powers.can_modify_user_power("@admin:ex", "@mod:ex", 10));

    // MSC4289: m.room.power_levels MUST NOT list privileged creators in `users`
    std::string pl_err;
    PCHAT_EXPECT(!proto::matrix::validate_v12_power_levels_event(
        room, R"({"users":{"@founder:ex":100,"@admin:ex":100}})", &pl_err));
    PCHAT_EXPECT(pl_err.find("MSC4289 violation") != std::string::npos);
    PCHAT_EXPECT(proto::matrix::validate_v12_power_levels_event(
        room, R"({"users":{"@admin:ex":100}})", &pl_err));

    // MSC3946 Dynamic Predecessor & cycle-safe chain resolution
    PCHAT_EXPECT(room.predecessor_room && room.predecessor_room->value == "!old1:ex" &&
                 !room.dynamic_predecessor);
    PCHAT_EXPECT(proto::matrix::apply_dynamic_predecessor_event(
        room, R"({"room_id":"!old2:ex","last_known_event_id":"$e99"})"));
    PCHAT_EXPECT(room.dynamic_predecessor && room.predecessor_room->value == "!old2:ex" &&
                 room.predecessor_event->value == "$e99");
    const auto preq = proto::matrix::build_dynamic_predecessor_request(
        "https://matrix.progressive.chat", "tok", v12_id, "!old2:ex", "$e99");
    PCHAT_EXPECT(preq.method == "PUT" &&
                 preq.url.find("/state/m.room.predecessor/") != std::string::npos);

    core::chat_store chain_cs;
    core::room_summary r_old2;
    r_old2.id = core::room_id{"!old2:ex"};
    r_old2.predecessor_room = core::room_id{"!genesis:ex"};
    core::room_summary r_gen;
    r_gen.id = core::room_id{"!genesis:ex"};
    r_gen.predecessor_room = core::room_id{v12_id};  // deliberate cycle to test cycle defense
    chain_cs.rooms.push_back(room);
    chain_cs.rooms.push_back(std::move(r_old2));
    chain_cs.rooms.push_back(std::move(r_gen));
    const auto chain = proto::matrix::resolve_predecessor_chain(chain_cs, v12_id);
    PCHAT_EXPECT(chain.size() == 3u && chain[0] == v12_id && chain[1] == "!old2:ex" &&
                 chain[2] == "!genesis:ex");

    // Verify /sync ingestion handles both m.room.create (v12) and m.room.predecessor (MSC3946)
    core::chat_store sync_cs;
    const std::string sync_json =
        std::string(R"({"next_batch":"s133","rooms":{"join":{")") + v12_id +
        R"(":{"state":{"events":[{"type":"m.room.create","state_key":"","sender":"@founder:ex","content":{"room_version":"12","additional_creators":["@co:ex"]}},{"type":"m.room.predecessor","state_key":"","sender":"@founder:ex","content":{"room_id":"!prev:ex","last_known_event_id":"$ep"}}]}}}}} )";
    (void)proto::matrix::ingest_sync_response(sync_cs, core::account_id{"m"}, "@founder:ex",
                                              sync_json);
    const auto *synced_r = sync_cs.find_room(v12_id);
    PCHAT_EXPECT(synced_r && synced_r->room_version == "12" &&
                 synced_r->powers.is_privileged_creator("@founder:ex") &&
                 synced_r->powers.is_privileged_creator("@co:ex") &&
                 synced_r->dynamic_predecessor &&
                 synced_r->predecessor_room->value == "!prev:ex");
  }

  // -------------------------------------------------------------------------
  // 2. M134: MSC4133 Extensible Profiles + MSC4426 User Status + MSC2666 Mutual Rooms
  // -------------------------------------------------------------------------
  {
    const auto get_r = proto::matrix::build_get_profile_field_request(
        "https://matrix.progressive.chat", "tok", "@alice:ex", "m.pronouns");
    const auto put_r = proto::matrix::build_set_profile_field_request(
        "https://matrix.progressive.chat", "tok", "@alice:ex", "m.bio", "C++26 Systems");
    const auto del_r = proto::matrix::build_delete_profile_field_request(
        "https://matrix.progressive.chat", "tok", "@alice:ex", "m.bio");
    PCHAT_EXPECT(get_r.method == "GET" && get_r.url.find("/_matrix/client/v3/profile/") != std::string::npos);
    PCHAT_EXPECT(put_r.method == "PUT" && put_r.body.find("\"m.bio\":\"C++26 Systems\"") != std::string::npos);
    PCHAT_EXPECT(del_r.method == "DELETE");

    proto::matrix::extensible_profile_store ps;
    PCHAT_EXPECT(ps.ingest_profile_json(
        "@alice:ex",
        R"({"displayname":"Alice","m.pronouns":"she/her","org.progressive.role":"maintainer"})"));
    PCHAT_EXPECT(ps.get_field("@alice:ex", "displayname").value_or("") == "Alice");
    PCHAT_EXPECT(ps.get_field("@alice:ex", "m.pronouns").value_or("") == "she/her");
    PCHAT_EXPECT(ps.get_field("@alice:ex", "org.progressive.role").value_or("") == "maintainer");
    PCHAT_EXPECT(ps.delete_field("@alice:ex", "m.pronouns"));
    PCHAT_EXPECT(!ps.get_field("@alice:ex", "m.pronouns").has_value());

    // MSC4426 User Status with TTL expiration & m.call
    proto::matrix::user_status_record st;
    st.text = "Deep coding session";
    st.emoji = ":laptop:";
    st.availability = proto::matrix::user_availability::in_call;
    st.updated_at_ms = 1000;
    st.expires_at_ms = 5000;
    st.in_call_room_id = "!hq:ex";
    const auto sreq = proto::matrix::build_set_user_status_request(
        "https://matrix.progressive.chat", "tok", "@alice:ex", st);
    PCHAT_EXPECT(sreq.method == "PUT" && sreq.url.ends_with("/m.status") &&
                 sreq.body.find("\"m.call\"") != std::string::npos);
    const auto parsed_st = proto::matrix::parse_user_status_json(sreq.body);
    PCHAT_EXPECT(parsed_st.has_value() && parsed_st->text == "Deep coding session" &&
                 parsed_st->availability == proto::matrix::user_availability::in_call &&
                 parsed_st->in_call_room_id == "!hq:ex" && parsed_st->expires_at_ms == 5000);

    proto::matrix::user_status_store ss;
    ss.set("@alice:ex", st);
    PCHAT_EXPECT(ss.active_of("@alice:ex", 3000).has_value() && ss.active_count(3000) == 1u);
    PCHAT_EXPECT(!ss.active_of("@alice:ex", 6000).has_value() && ss.active_count(6000) == 0u);
    PCHAT_EXPECT(ss.prune_expired(6000) == 1u);

    // MSC2666 Mutual Rooms (Matrix v1.19)
    const auto mreq = proto::matrix::build_mutual_rooms_request(
        "https://matrix.progressive.chat", "tok", "@bob:ex", "batch-2");
    PCHAT_EXPECT(mreq.method == "GET" &&
                 mreq.url.find("/_matrix/client/v1/mutual_rooms?user_id=") != std::string::npos &&
                 mreq.url.find("&from=batch-2") != std::string::npos);
    const auto mres = proto::matrix::parse_mutual_rooms_response(
        R"({"joined":["!hq:ex","!dev:ex"],"next_batch":"batch-3"})");
    PCHAT_EXPECT(mres.ok && mres.joined_rooms.size() == 2u && mres.next_batch == "batch-3");
  }

  // -------------------------------------------------------------------------
  // 3. Slash Commands, /doctor, `/` Autocomplete & Native C ABI
  // -------------------------------------------------------------------------
  core::chat_store store;
  const core::room_id rid{"!hq:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.protocol = core::protocol_kind::matrix;
    rs.name = "HQ";
    rs.room_version = "12";
    rs.powers.privileged_creators.insert("@me:progressive.chat");
    rs.powers.users["@admin:progressive.chat"] = 100;
    rs.members["@bob:progressive.chat"] = "Bob";
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }

  wm::workspace_manager wm_mgr;
  wm_mgr.apply_chat_preset(rid.value);
  runtime::runtime_state rt;
  runtime::live_worker worker;

  const auto r_v12 = runtime::handle_slash_command(
      "/room-v12 create HydraLab @co:progressive.chat", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(r_v12.handled && r_v12.message.find("Created Room v12") != std::string::npos &&
               r_v12.message.find("creators=2") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/creators check @me:progressive.chat", rid, store, rt, worker, &wm_mgr)
                   .message.find("YES (PL=INF)") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/creators test-guard @admin:progressive.chat @me:progressive.chat", rid, store,
                   rt, worker, &wm_mgr)
                   .message.find("BLOCKED") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/predecessor set !legacy-hq:progressive.chat $ev-last", rid, store, rt, worker,
                   &wm_mgr)
                   .message.find("MSC3946 dynamic predecessor") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/predecessor chain", rid, store, rt, worker, &wm_mgr)
                   .message.find("!legacy-hq:progressive.chat") != std::string::npos);

  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/profile-field set m.bio Pure C++26", rid, store, rt, worker, &wm_mgr)
                   .message.find("MSC4133 profile field set") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/profile-field get @me:progressive.chat m.bio", rid, store, rt, worker, &wm_mgr)
                   .message.find("Pure C++26") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/user-status set busy 30 Building MSC Wave", rid, store, rt, worker, &wm_mgr)
                   .message.find("MSC4426 user status set [busy") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/mutual-rooms @bob:progressive.chat", rid, store, rt, worker, &wm_mgr)
                   .message.find("1 local") != std::string::npos);

  const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
  PCHAT_EXPECT(doc.find("\"room_v12_count\":2") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"extensible_profiles\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"active_user_statuses\":1") != std::string::npos);

  const auto ac_v12 = core::autocomplete::complete_composer_input("/room-v", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_v12.items.empty() && ac_v12.items.front().insert_text == "/room-v12");
  const auto ac_pf = core::autocomplete::complete_composer_input("/profile-f", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_pf.items.empty() && ac_pf.items.front().insert_text == "/profile-field");
  const auto ac_mr = core::autocomplete::complete_composer_input("/mutual-", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_mr.items.empty() && ac_mr.items.front().insert_text == "/mutual-rooms");

  pchat_ios_engine_init();
  const std::string hp_json = pchat_ios_hydra_profiles_json();
  PCHAT_EXPECT(hp_json.find("\"room_v12_count\":") != std::string::npos &&
               hp_json.find("\"extensible_profiles\":") != std::string::npos);

  worker.stop();
  return pchat::test::finish("m133_m134");
}
