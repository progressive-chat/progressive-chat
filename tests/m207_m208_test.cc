// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 207 + Milestone 208 (112th Headless C++26 CTest Suite!!):
//   * M207: Power-Level Sorted Room Members Roster & Presence Overlay (`build_room_roster`,
//           `serialize_room_roster_json`, `members_roster_overlay` with Creator/Admin/Mod/User
//           role badges, presence indicators & 1-click Unpin)
//   * M208: 48-Pillar Live UI v5 Release Readiness Gate v10 (`/release-gate v10 [json]`,
//           sandboxed `/release-report v10 <path.md>`, preserving v1..v9 intact, `/doctor`,
//           Native 6-Tab Inspector & C ABI `pchat_ios_release_gate_v10_json`,
//           `pchat_ios_room_roster_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m207_m208;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // 1. M207: Power-Level Sorted Room Roster & Presence Filtering.
  {
    core::room_summary rs;
    rs.id = core::room_id{"!roster:progressive.chat"};
    rs.name = "Core Eng";
    rs.members = {{"@zoe:ex", "Zoe"}, {"@mod:ex", "Bob"}, {"@admin:ex", "Clara"}, {"@hydra:ex", "Anton"}};
    rs.powers.privileged_creators.insert("@hydra:ex");
    rs.powers.users.insert_or_assign("@admin:ex", 100);
    rs.powers.users.insert_or_assign("@mod:ex", 50);
    std::map<std::string, core::user_presence, std::less<>> pres;
    pres["@hydra:ex"].status = core::presence_kind::online;
    pres["@mod:ex"].status = core::presence_kind::away;

    const auto r = wm::rich_canvas::build_room_roster(rs, pres);
    PCHAT_EXPECT(r.size() == 4u);
    PCHAT_EXPECT(r[0].user_id == "@hydra:ex" && r[0].role_badge == "CREATOR" &&
                 r[0].presence_badge == "ON");
    PCHAT_EXPECT(r[1].user_id == "@admin:ex" && r[1].role_badge == "ADMIN");
    PCHAT_EXPECT(r[2].user_id == "@mod:ex" && r[2].role_badge == "MOD" &&
                 r[2].presence_badge == "AWAY");
    PCHAT_EXPECT(r[3].user_id == "@zoe:ex" && r[3].role_badge == "USER");

    const auto filtered = wm::rich_canvas::build_room_roster(rs, pres, "clara");
    PCHAT_EXPECT(filtered.size() == 1u && filtered[0].user_id == "@admin:ex");

    const std::string js = wm::rich_canvas::serialize_room_roster_json(rs, pres);
    PCHAT_EXPECT(js.find("\"role\":\"CREATOR\"") != std::string::npos);
  }

  // 2. M208: 48-Pillar Live UI v5 Release Readiness Gate v10 + Sandboxed Report Export.
  {
    core::chat_store chat;
    wm::workspace_manager wmgr;
    runtime::runtime_state rt;
    runtime::live_worker worker;
    const core::room_id rid{"!m208:progressive.chat"};

    const auto g10 =
        runtime::handle_slash_command("/release-gate v10", rid, chat, rt, worker, &wmgr);
    PCHAT_EXPECT(g10.handled);
    PCHAT_EXPECT(g10.message.find("48/48 pillars READY") != std::string::npos);
    PCHAT_EXPECT(g10.message.find("ctests=112") != std::string::npos);
    PCHAT_EXPECT(g10.message.find("Workspace-File-Tree-Explorer:OK") != std::string::npos);
    PCHAT_EXPECT(g10.message.find("Multi-Shell-LiveUI-v4-Parity:OK") != std::string::npos);
    PCHAT_EXPECT(g10.message.find("Rich-Math-Table-Voice-Cards:OK") != std::string::npos);
    PCHAT_EXPECT(g10.message.find("Room-Roster-PowerLevels-Gate10:OK") != std::string::npos);

    const auto g10_j =
        runtime::handle_slash_command("/release-gate v10 json", rid, chat, rt, worker, &wmgr);
    PCHAT_EXPECT(g10_j.handled);
    PCHAT_EXPECT(g10_j.message.find("\"gate_version\":10") != std::string::npos);
    PCHAT_EXPECT(g10_j.message.find("\"passed\":48") != std::string::npos);
    PCHAT_EXPECT(g10_j.message.find("\"ctest_suites\":112") != std::string::npos);

    const auto tmp = std::filesystem::temp_directory_path() / "pchat_m208_gate10_ws";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp, ec);
    rt.executor.set_workspace(tmp);

    const auto exp = runtime::handle_slash_command("/release-report v10 reports/m208_v10.md", rid,
                                                   chat, rt, worker, &wmgr);
    PCHAT_EXPECT(exp.handled);
    PCHAT_EXPECT(exp.message.find("M208 Live UI v5 Release Report v10") != std::string::npos);
    PCHAT_EXPECT(exp.message.find("48/48 READY") != std::string::npos);
    PCHAT_EXPECT(std::filesystem::exists(tmp / "reports/m208_v10.md"));
    std::filesystem::remove_all(tmp, ec);

    const std::string doc = rt.run_doctor_diagnostics(chat, &wmgr);
    PCHAT_EXPECT(doc.find("\"release_gate_v10_passed\":48") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"release_gate_v10_total\":48") != std::string::npos);
  }

  // 3. Shared Native C ABI `pchat_ios_room_roster_json` & `pchat_ios_release_gate_v10_json`.
  {
    pchat_ios_engine_init();
    const std::string roster_js = pchat_ios_room_roster_json("");
    PCHAT_EXPECT(roster_js.find("\"members\":[") != std::string::npos);
    const std::string gv10 = pchat_ios_release_gate_v10_json();
    PCHAT_EXPECT(gv10.find("\"gate_version\":10") != std::string::npos);
    PCHAT_EXPECT(gv10.find("\"passed\":48") != std::string::npos);
    PCHAT_EXPECT(gv10.find("\"verdict\":\"READY\"") != std::string::npos);
    const std::string tab3 = pchat_ios_inspector_tab_text(3);
    PCHAT_EXPECT(tab3.find("Release Gate v10 (M208 Live UI v5, 112 CTests, 48-Pillar)") !=
                 std::string::npos);
  }

  return pchat::test::finish("m207_m208");
}
