// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 143 + Milestone 144 (80th Headless C++26 CTest Suite):
//   * M143: 68-MSC Compliance Matrix (`kImplementedMscs`, `/msc-matrix [json|check]`, server
//           `/_matrix/client/versions` `unstable_features` negotiation, and Voyage UI MSC room
//           badges `v12`/`E2EE`/`MLS`/`UNREAD`/`PREDECESSOR`/`STICKY`/`SUBS`/`BEACON`)
//   * M144: 20-Pillar Release Readiness Gate v3 (`/release-gate v3 [json]`, extending M132's 16
//           pillars with Hydra v12+Profiles, E2EE History+MLS-Matrix, Sticky/RTC/Thread-Subs, and
//           Safety v1.18+Widgets+68-MSC Registry), Sandboxed `/release-report v3 <path>`, `/doctor`,
//           `/` autocomplete, and Native C ABI (`pchat_ios_msc_matrix_json`,
//           `pchat_ios_release_gate_v3_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m143_m144;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.proto.matrix.client;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  const std::filesystem::path ws =
      std::filesystem::temp_directory_path() / "pchat_m143_m144_ws";
  std::error_code ec;
  std::filesystem::remove_all(ws, ec);
  std::filesystem::create_directories(ws, ec);

  // -------------------------------------------------------------------------
  // 1. M143: 68-MSC Registry, Server Negotiation & Voyage MSC Room Badges
  // -------------------------------------------------------------------------
  {
    PCHAT_EXPECT(proto::matrix::kImplementedMscs.size() == 68u);
    std::set<std::string_view> uniq;
    for (const auto &e : proto::matrix::kImplementedMscs) {
      PCHAT_EXPECT(!e.msc.empty() && !e.feature_flag.empty() && !e.summary.empty());
      uniq.insert(e.msc);
    }
    PCHAT_EXPECT(uniq.size() == 68u);

    const std::string server_vers =
        R"({"versions":["v1.15","v1.16","v1.20"],"unstable_features":{"org.matrix.msc4289":true,"org.matrix.msc4354":true,"io.element.msc4268":true,"org.matrix.simplified_msc3575":true}})";
    const auto neg = proto::matrix::negotiate_server_msc_support(server_vers);
    PCHAT_EXPECT(neg.client_implemented == 68u && neg.server_matched == 4u &&
                 neg.highest_server_version == "v1.20");

    core::room_summary rs;
    rs.id = core::room_id{proto::matrix::compute_room_v12_id(R"({"room_version":"12"})")};
    rs.room_version = "12";
    rs.encryption = core::encryption_state::verified;
    rs.marked_unread = true;
    rs.dynamic_predecessor = true;
    const auto badges = proto::matrix::build_msc_room_badges(rs, 2, 3, 1, true);
    PCHAT_EXPECT(badges.size() == 8u);
    PCHAT_EXPECT(badges[0] == "v12" && badges[1] == "E2EE" && badges[2] == "MLS" &&
                 badges[3] == "UNREAD" && badges[4] == "PREDECESSOR" && badges[5] == "STICKY:2" &&
                 badges[6] == "SUBS:3" && badges[7] == "BEACON:1");
  }

  // -------------------------------------------------------------------------
  // 2. M144: /msc-matrix + 20-Pillar /release-gate v3 + /release-report v3 + C ABI
  // -------------------------------------------------------------------------
  core::chat_store store;
  const core::room_id rid{"!hq:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.protocol = core::protocol_kind::matrix;
    rs.name = "Progressive HQ";
    rs.room_version = "12";
    rs.encryption = core::encryption_state::verified;
    rs.marked_unread = true;
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }

  wm::workspace_manager wm_mgr;
  wm_mgr.apply_chat_preset(rid.value);
  runtime::runtime_state rt;
  rt.executor.set_workspace(ws);
  rt.ensure_e2ee_identity();
  rt.ensure_cordis_defaults();
  runtime::live_worker worker;

  const auto mm = runtime::handle_slash_command("/msc-matrix", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(mm.handled && mm.message.find("68 MSCs implemented") != std::string::npos &&
               mm.message.find("[v12]") != std::string::npos &&
               mm.message.find("[UNREAD]") != std::string::npos);

  const auto mm_j =
      runtime::handle_slash_command("/msc-matrix json", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(mm_j.handled && mm_j.message.find("\"implemented_count\":68") != std::string::npos &&
               mm_j.message.find("MSC4289") != std::string::npos &&
               mm_j.message.find("MSC4354") != std::string::npos);

  const auto rg3 =
      runtime::handle_slash_command("/release-gate v3", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(rg3.handled &&
               rg3.message.find("Release Gate v3 (M144): 20/20 pillars READY") !=
                   std::string::npos);
  PCHAT_EXPECT(rg3.message.find("Hydra-v12-Profiles:OK") != std::string::npos);
  PCHAT_EXPECT(rg3.message.find("E2EE-History-MLS:OK") != std::string::npos);
  PCHAT_EXPECT(rg3.message.find("Sticky-RTC-Threads:OK") != std::string::npos);
  PCHAT_EXPECT(rg3.message.find("Safety-Widgets-68MSC:OK") != std::string::npos);

  const auto rg3_j =
      runtime::handle_slash_command("/release-gate v3 json", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(rg3_j.handled &&
               rg3_j.message.find("\"milestone\":144") != std::string::npos &&
               rg3_j.message.find("\"gate_version\":3") != std::string::npos &&
               rg3_j.message.find("\"passed\":20") != std::string::npos &&
               rg3_j.message.find("\"total\":20") != std::string::npos &&
               rg3_j.message.find("\"msc_implemented_count\":68") != std::string::npos &&
               rg3_j.message.find("\"verdict\":\"READY\"") != std::string::npos);

  const auto rr3 = runtime::handle_slash_command(
      "/release-report v3 reports/m144_release_v3.md", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(rr3.handled &&
               rr3.message.find("Exported M144 Release Readiness Report v3") != std::string::npos);
  PCHAT_EXPECT(std::filesystem::exists(ws / "reports" / "m144_release_v3.md", ec));

  const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
  PCHAT_EXPECT(doc.find("\"msc_implemented_count\":68") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"release_gate_v3_passed\":20") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"release_gate_v3_total\":20") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"release_gate_v3_verdict\":\"READY\"") != std::string::npos);

  const auto ac = core::autocomplete::complete_composer_input("/msc-", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac.items.empty() && ac.items.front().insert_text == "/msc-matrix");

  pchat_ios_engine_init();
  const std::string ios_mm = pchat_ios_msc_matrix_json();
  PCHAT_EXPECT(ios_mm.find("\"implemented_count\":68") != std::string::npos);
  const std::string ios_rg3 = pchat_ios_release_gate_v3_json();
  PCHAT_EXPECT(ios_rg3.find("\"milestone\":144") != std::string::npos &&
               ios_rg3.find("\"passed\":20") != std::string::npos &&
               ios_rg3.find("\"verdict\":\"READY\"") != std::string::npos);
  const std::string tab3 = pchat_ios_inspector_tab_text(3);
  PCHAT_EXPECT(tab3.find("Release Gate v3 (M144, 20-Pillar):") != std::string::npos &&
               tab3.find("Matrix MSC Matrix (M143, 68 MSCs):") != std::string::npos);

  std::filesystem::remove_all(ws, ec);
  worker.stop();
  return pchat::test::finish("m143_m144");
}
