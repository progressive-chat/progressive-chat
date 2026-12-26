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

extern "C++" int main() {

  // 1. Progressive Radio M3U & PLS Playlist Parser + Exporter round-trip.
  {
    const std::string m3u =
        "#EXTM3U\n"
        "#EXTINF:-1,SomaFM Drone Zone\n"
        "https://ice1.somafm.com/dronezone-128-mp3\n"
        "#EXTINF:180,Nightride FM\n"
        "https://stream.nightride.fm/nightride.m4a\n";
    const auto entries = applets::radio::parse_m3u_playlist(m3u);
    PCHAT_EXPECT(entries.size() == 2u);
    PCHAT_EXPECT(entries[0].title == "SomaFM Drone Zone");
    PCHAT_EXPECT(entries[0].duration_sec == -1);
    PCHAT_EXPECT(entries[1].title == "Nightride FM");
    PCHAT_EXPECT(entries[1].duration_sec == 180);

    const std::string exported = applets::radio::export_m3u_playlist(entries);
    const auto reparsed = applets::radio::parse_m3u_playlist(exported);
    PCHAT_EXPECT(reparsed.size() == 2u);
    PCHAT_EXPECT(reparsed[0].url == entries[0].url);
    PCHAT_EXPECT(reparsed[1].title == entries[1].title);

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
    PCHAT_EXPECT(pls_entries.size() == 2u);
    PCHAT_EXPECT(pls_entries[0].title == "Channel One");
    PCHAT_EXPECT(pls_entries[1].title == "Channel Two");
  }

  // 2. Multi-Platform Chat History Migration Importer (Slack, Discord, Telegram).
  {
    const std::string slack =
        "[{\"type\":\"message\",\"user\":\"U123\",\"text\":\"Deploy green!\",\"ts\":\"1700000100.000200\"},"
        "{\"type\":\"channel_join\",\"user\":\"U999\",\"text\":\"joined\"}]";
    const auto r_slack = store::migrate::import_external_chat_json(slack, "!mig:ex");
    PCHAT_EXPECT(r_slack.source_format == "slack");
    PCHAT_EXPECT(r_slack.imported_count == 1u);
    PCHAT_EXPECT(r_slack.skipped_count == 1u);
    PCHAT_EXPECT(r_slack.events[0].body == "Deploy green!");
    PCHAT_EXPECT(r_slack.events[0].origin_server_ts == 1700000100000LL);

    const std::string discord =
        "{\"messages\":[{\"id\":\"9001\",\"author\":{\"name\":\"Anton\"},\"content\":\"Pure C++26\"}]}";
    const auto r_disc = store::migrate::import_external_chat_json(discord, "!mig:ex");
    PCHAT_EXPECT(r_disc.source_format == "discord");
    PCHAT_EXPECT(r_disc.imported_count == 1u);
    PCHAT_EXPECT(r_disc.events[0].sender_display_name == "Anton");
    PCHAT_EXPECT(r_disc.events[0].body == "Pure C++26");

    const std::string tg =
        "{\"name\":\"Chat\",\"messages\":[{\"id\":7,\"from\":\"Elena\",\"date_unixtime\":1700000200,"
        "\"text\":[\"Check \",{\"type\":\"link\",\"text\":\"https://progressive.chat\"}]}]}";
    const auto r_tg = store::migrate::import_external_chat_json(tg, "!mig:ex");
    PCHAT_EXPECT(r_tg.source_format == "telegram");
    PCHAT_EXPECT(r_tg.imported_count == 1u);
    PCHAT_EXPECT(r_tg.events[0].body == "Check https://progressive.chat");
    PCHAT_EXPECT(r_tg.events[0].origin_server_ts == 1700000200000LL);
  }

  // 3. Slash commands `/radio-playlist`, `/import-chat`, `/` autocomplete, `/doctor`, and C ABI.
  {
    core::chat_store vs;
    wm::workspace_manager wmgr;
    runtime::runtime_state rt;
    runtime::live_worker worker;
    const core::room_id rid{"!imp:ex"};

    const auto rp = runtime::handle_slash_command("/radio-playlist demo", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(rp.handled);
    PCHAT_EXPECT(rp.message.find("2 station(s)") != std::string::npos);

    const auto ic = runtime::handle_slash_command("/import-chat demo", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(ic.handled);
    PCHAT_EXPECT(ic.message.find("imported=2") != std::string::npos);

    PCHAT_EXPECT(!core::complete_input("/radio-pl", {}, {}, 10).empty());
    PCHAT_EXPECT(!core::complete_input("/import-c", {}, {}, 10).empty());

    const std::string doc = rt.run_doctor_diagnostics(vs, &wmgr);
    PCHAT_EXPECT(doc.find("\"radio_playlists_parsed\":1") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"external_messages_imported\":2") != std::string::npos);

    pchat_ios_engine_init();
    const std::string abi = pchat_ios_import_playlist_json();
    PCHAT_EXPECT(abi.find("\"formats\":\"M3U,PLS,Slack,Discord,Telegram\"") != std::string::npos);
    const std::string tab4 = pchat_ios_inspector_tab_text(4);
    PCHAT_EXPECT(tab4.find("Radio Playlists & Chat Importer (M187-M188)") != std::string::npos);
  }

  return pchat::test::finish("m187_m188");
}
