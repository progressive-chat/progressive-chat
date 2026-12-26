// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 187 + Milestone 188 (102nd Headless C++26 CTest Suite -- 110K+ LOC!!):
//   * M187: Progressive Radio Extended M3U (#EXTM3U/#EXTINF) & Shoutcast PLS ([playlist])
//           Playlist Parser & Exporter (`parse_m3u_playlist`, `parse_pls_playlist`,
//           `export_m3u_playlist`)
//   * M188: Multi-Platform Chat History Migration Importer (`import_external_chat_json`:
//           Slack JSON, Discord JSON & Telegram Desktop JSON including rich-text entity arrays),
//           `/radio-playlist`, `/import-chat`, `/` autocomplete, `/doctor` & C ABI
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m187_m188;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.applets.radio;
import pchat.store.vault;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

int main() {
  using namespace pchat::test;

  // 1. Progressive Radio M3U & PLS Playlist Parser + Exporter round-trip.
  {
    const std::string m3u =
        "#EXTM3U\n"
        "#EXTINF:-1,SomaFM Drone Zone\n"
        "https://ice1.somafm.com/dronezone-128-mp3\n"
        "#EXTINF:180,Nightride FM\n"
        "https://stream.nightride.fm/nightride.m4a\n";
    const auto entries = applets::radio::parse_m3u_playlist(m3u);
    CHECK(entries.size() == 2u);
    CHECK(entries[0].title == "SomaFM Drone Zone");
    CHECK(entries[0].duration_sec == -1);
    CHECK(entries[1].title == "Nightride FM");
    CHECK(entries[1].duration_sec == 180);

    const std::string exported = applets::radio::export_m3u_playlist(entries);
    const auto reparsed = applets::radio::parse_m3u_playlist(exported);
    CHECK(reparsed.size() == 2u);
    CHECK(reparsed[0].url == entries[0].url);
    CHECK(reparsed[1].title == entries[1].title);

    const std::string pls =
        "[playlist]\n"
        "NumberOfEntries=2\n"
        "File2=https://radio2.example.org/stream\n"
        "Title2=Channel Two\n"
        "Length2=-1\n"
        "File1=https://radio1.example.org/stream\n"
        "Title1=Channel One\n"
        "Length1=-1\n";
    const auto pls_entries = applets::radio::parse_pls_playlist(pls);
    CHECK(pls_entries.size() == 2u);
    CHECK(pls_entries[0].title == "Channel One");
    CHECK(pls_entries[1].title == "Channel Two");
  }

  // 2. Multi-Platform Chat History Migration Importer (Slack, Discord, Telegram).
  {
    const std::string slack =
        "[{\"type\":\"message\",\"user\":\"U123\",\"text\":\"Deploy green!\",\"ts\":\"1700000100.000200\"},"
        "{\"type\":\"channel_join\",\"user\":\"U999\",\"text\":\"joined\"}]";
    const auto r_slack = store::migrate::import_external_chat_json(slack, "!mig:ex");
    CHECK(r_slack.source_format == "slack");
    CHECK(r_slack.imported_count == 1u);
    CHECK(r_slack.skipped_count == 1u);
    CHECK(r_slack.events[0].body == "Deploy green!");
    CHECK(r_slack.events[0].origin_server_ts == 1700000100000LL);

    const std::string discord =
        "{\"messages\":[{\"id\":\"9001\",\"author\":{\"name\":\"Anton\"},\"content\":\"Pure C++26\"}]}";
    const auto r_disc = store::migrate::import_external_chat_json(discord, "!mig:ex");
    CHECK(r_disc.source_format == "discord");
    CHECK(r_disc.imported_count == 1u);
    CHECK(r_disc.events[0].sender_display_name == "Anton");
    CHECK(r_disc.events[0].body == "Pure C++26");

    const std::string tg =
        "{\"name\":\"Chat\",\"messages\":[{\"id\":7,\"from\":\"Elena\",\"date_unixtime\":1700000200,"
        "\"text\":[\"Check \",{\"type\":\"link\",\"text\":\"https://progressive.chat\"}]}]}";
    const auto r_tg = store::migrate::import_external_chat_json(tg, "!mig:ex");
    CHECK(r_tg.source_format == "telegram");
    CHECK(r_tg.imported_count == 1u);
    CHECK(r_tg.events[0].body == "Check https://progressive.chat");
    CHECK(r_tg.events[0].origin_server_ts == 1700000200000LL);
  }

  // 3. Slash commands `/radio-playlist`, `/import-chat`, `/` autocomplete, `/doctor`, and C ABI.
  {
    store::vault_store vs;
    wm::workspace_manager wmgr;
    runtime::runtime_state rt;
    const core::room_id rid{"!imp:ex"};

    const auto rp = runtime::execute_slash_command("/radio-playlist demo", rid, vs, wmgr, rt);
    CHECK(rp.handled);
    CHECK(rp.message.find("2 station(s)") != std::string::npos);

    const auto ic = runtime::execute_slash_command("/import-chat demo", rid, vs, wmgr, rt);
    CHECK(ic.handled);
    CHECK(ic.message.find("imported=2") != std::string::npos);

    CHECK(!core::complete_input("/radio-pl", {}, {}, 10).empty());
    CHECK(!core::complete_input("/import-c", {}, {}, 10).empty());

    const std::string doc = rt.serialize_doctor_json(vs);
    CHECK(doc.find("\"radio_playlists_parsed\":1") != std::string::npos);
    CHECK(doc.find("\"external_messages_imported\":2") != std::string::npos);

    pchat_ios_init();
    const std::string abi = pchat_ios_import_playlist_json();
    CHECK(abi.find("\"formats\":\"M3U,PLS,Slack,Discord,Telegram\"") != std::string::npos);
    const std::string tab4 = pchat_ios_inspector_tab_text(4);
    CHECK(tab4.find("Radio Playlists & Chat Importer (M187-M188)") != std::string::npos);
  }

  return 0;
}
