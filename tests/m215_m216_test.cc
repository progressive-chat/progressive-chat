// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 215 + Milestone 216 (116th Headless C++26 CTest Suite):
//   * M215: 6-Index Command Palette v2 (Rooms, Slash Commands, Code Symbols,
//           Browser Tabs, Workspace Files, Instant Quasi-WM Workspace Presets)
//   * M216: 52-Pillar Live UI v6 Release Readiness Gate v11 (`/release-gate v11`,
//           `/release-report v11`, `/doctor` & Shared C ABI `pchat_ios_release_gate_v11_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m215_m216;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.runtime.worker;
import pchat.wm.layout;

using namespace pchat;

extern "C++" int main() {
  core::chat_store store;
  core::room_summary rm;
  rm.id = core::room_id{"!ide:progressive.chat"};
  rm.name = "IDE Core Room";
  rm.protocol = core::protocol_kind::matrix;
  store.rooms.push_back(rm);
  store.active_room = rm.id;

  runtime::runtime_state rt;
  runtime::live_worker worker;
  wm::workspace_manager wmm;
  rt.code_index.symbols.push_back({"func", "apply_ide_workspace_preset", "src/wm/layout.cc", 164});
  rt.code_index.files_scanned = 1;
  (void)rt.browser.begin_navigate("https://docs.progressive.chat/ide");

  // 1. M215: 6-Index Command Palette v2 (Rooms + Commands + Symbols + Browser + Files + Presets).
  {
    const auto qrep = rt.quick_switch_search(store, "ide", 32);
    PCHAT_EXPECT(qrep.rooms_hits >= 1u);
    PCHAT_EXPECT(qrep.symbols_hits >= 1u);
    PCHAT_EXPECT(qrep.browser_hits >= 1u);
    PCHAT_EXPECT(qrep.presets_hits >= 1u);

    const auto qfile = rt.quick_switch_search(store, "layout.cc", 16);
    PCHAT_EXPECT(qfile.files_hits >= 1u);

    const std::string qjson = rt.serialize_quick_switch_json(store, "ide", 16);
    PCHAT_EXPECT(qjson.find("\"indexes\":4") != std::string::npos);
    PCHAT_EXPECT(qjson.find("\"v2_indexes\":6") != std::string::npos);
    PCHAT_EXPECT(qjson.find("\"presets_hits\":") != std::string::npos);
    PCHAT_EXPECT(qjson.find("\"files_hits\":") != std::string::npos);
    PCHAT_EXPECT(qjson.find("\"preset:ide\"") != std::string::npos);
  }

  // 2. M216: 52-Pillar Release Readiness Gate v11 + Slash Commands + /doctor.
  {
    const auto g_cmd = runtime::handle_slash_command("/release-gate v11", rm.id, store, rt, worker, &wmm);
    PCHAT_EXPECT(g_cmd.handled);
    PCHAT_EXPECT(g_cmd.message.find("52/52 pillars READY") != std::string::npos);
    PCHAT_EXPECT(g_cmd.message.find("ctests=116") != std::string::npos);

    const auto g_json =
        runtime::handle_slash_command("/release-gate v11 json", rm.id, store, rt, worker, &wmm);
    PCHAT_EXPECT(g_json.handled);
    PCHAT_EXPECT(g_json.message.find("\"gate_version\":11") != std::string::npos);
    PCHAT_EXPECT(g_json.message.find("\"milestone\":216") != std::string::npos);
    PCHAT_EXPECT(g_json.message.find("\"passed\":52") != std::string::npos);
    PCHAT_EXPECT(g_json.message.find("\"total\":52") != std::string::npos);
    PCHAT_EXPECT(g_json.message.find("\"ctest_suites\":116") != std::string::npos);
    PCHAT_EXPECT(g_json.message.find("\"verdict\":\"READY\"") != std::string::npos);

    const std::string doc = rt.run_doctor_diagnostics(store, &wmm);
    PCHAT_EXPECT(doc.find("\"quick_switch_indexes\":4") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"quick_switch_v2_indexes\":6") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"release_gate_v11_passed\":52") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"release_gate_v11_total\":52") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"release_gate_v11_verdict\":\"READY\"") != std::string::npos);

    // Markdown report generation check.
    const std::string md = rt.format_release_report_v11_markdown(store, &wmm);
    PCHAT_EXPECT(md.find("Milestone 216") != std::string::npos);
    PCHAT_EXPECT(md.find("52-Pillar Release Gate v11") != std::string::npos);
    PCHAT_EXPECT(md.find("Command-Palette-v2-Gate11") != std::string::npos);
  }

  // 3. Shared C ABI `pchat_ios_release_gate_v11_json` verification.
  {
    pchat_ios_engine_init();
    const std::string v11 = pchat_ios_release_gate_v11_json();
    PCHAT_EXPECT(v11.find("\"gate_version\":11") != std::string::npos);
    PCHAT_EXPECT(v11.find("\"passed\":52") != std::string::npos);
    PCHAT_EXPECT(v11.find("\"verdict\":\"READY\"") != std::string::npos);
  }

  worker.stop();
  return pchat::test::finish("m215_m216");
}
