// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 223 + Milestone 224 (120th Headless C++26 CTest Suite):
//   * M223: Pure C++26 Side-by-Side Unified Diff Alignment Engine (`build_side_by_side_diff`:
//           hunk header line-number parsing, paired removed/added -> `modified` rows, canonical JSON)
//   * M224: 56-Pillar Live UI v7 Release Readiness Gate v12 (`/release-gate v12 [json]`,
//           `/release-report v12`, `/doctor`, Shared C ABI `pchat_ios_release_gate_v12_json` &
//           `pchat_ios_side_by_side_diff_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m223_m224;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.runtime.worker;
import pchat.wm.layout;

using namespace pchat;

extern "C++" int main() {
  // 1. M223: Unified -> Side-by-Side Diff Alignment Engine.
  {
    const std::string diff =
        "--- a/src/demo.cc\n"
        "+++ b/src/demo.cc\n"
        "@@ -42,4 +42,5 @@\n"
        " int main() {\n"
        "-  return 1;\n"
        "+  const int ok = 0;\n"
        "+  return ok;\n"
        " }\n";
    const auto sbs = wm::rich_canvas::build_side_by_side_diff(diff);
    PCHAT_EXPECT(sbs.hunk_count == 1u);
    PCHAT_EXPECT(sbs.removed_count == 1u);
    PCHAT_EXPECT(sbs.added_count == 2u);
    PCHAT_EXPECT(sbs.rows.size() == 5u);
    PCHAT_EXPECT(sbs.rows[0].kind == wm::rich_canvas::diff_row_kind::hunk);
    PCHAT_EXPECT(sbs.rows[1].kind == wm::rich_canvas::diff_row_kind::context &&
                 sbs.rows[1].left_line == 42u && sbs.rows[1].right_line == 42u);
    PCHAT_EXPECT(sbs.rows[2].kind == wm::rich_canvas::diff_row_kind::modified &&
                 sbs.rows[2].left_line == 43u && sbs.rows[2].right_line == 43u);
    PCHAT_EXPECT(sbs.rows[3].kind == wm::rich_canvas::diff_row_kind::added &&
                 sbs.rows[3].right_line == 44u);
    PCHAT_EXPECT(sbs.rows[4].kind == wm::rich_canvas::diff_row_kind::context &&
                 sbs.rows[4].left_line == 44u && sbs.rows[4].right_line == 45u);
    const std::string dj = sbs.serialize_json();
    PCHAT_EXPECT(dj.find("\"added\":2") != std::string::npos);
    PCHAT_EXPECT(dj.find("\"kind\":\"modified\"") != std::string::npos);
  }

  // 2. M224: 56-Pillar Live UI v7 Release Readiness Gate v12 (120 CTest Suites).
  {
    core::chat_store store;
    core::room_summary rm;
    rm.id = core::room_id{"!v7:progressive.chat"};
    rm.name = "Live UI v7";
    store.rooms.push_back(rm);
    store.active_room = rm.id;

    runtime::runtime_state rt;
    runtime::live_worker worker;
    wm::workspace_manager wmm;

    const auto g12 = runtime::handle_slash_command("/release-gate v12", rm.id, store, rt, worker, &wmm);
    PCHAT_EXPECT(g12.handled);
    PCHAT_EXPECT(g12.message.find("56/56 pillars READY") != std::string::npos);
    PCHAT_EXPECT(g12.message.find("ctests=120") != std::string::npos);

    const auto g12j =
        runtime::handle_slash_command("/release-gate v12 json", rm.id, store, rt, worker, &wmm);
    PCHAT_EXPECT(g12j.handled);
    PCHAT_EXPECT(g12j.message.find("\"gate_version\":12") != std::string::npos);
    PCHAT_EXPECT(g12j.message.find("\"milestone\":224") != std::string::npos);
    PCHAT_EXPECT(g12j.message.find("\"passed\":56") != std::string::npos);
    PCHAT_EXPECT(g12j.message.find("\"total\":56") != std::string::npos);
    PCHAT_EXPECT(g12j.message.find("\"ctest_suites\":120") != std::string::npos);
    PCHAT_EXPECT(g12j.message.find("\"verdict\":\"READY\"") != std::string::npos);

    const std::string doc = rt.run_doctor_diagnostics(store, &wmm);
    PCHAT_EXPECT(doc.find("\"release_gate_v12_passed\":56") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"release_gate_v12_total\":56") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"release_gate_v12_verdict\":\"READY\"") != std::string::npos);

    const std::string md = rt.format_release_report_v12_markdown(store, &wmm);
    PCHAT_EXPECT(md.find("Milestone 224") != std::string::npos);
    PCHAT_EXPECT(md.find("56-Pillar Release Gate v12") != std::string::npos);
    PCHAT_EXPECT(md.find("Side-by-Side-Diff-Gate12") != std::string::npos);

    worker.stop();
  }

  // 3. Shared C ABI verification (`pchat_ios_side_by_side_diff_json` & `pchat_ios_release_gate_v12_json`).
  {
    pchat_ios_engine_init();
    const std::string dj = pchat_ios_side_by_side_diff_json();
    PCHAT_EXPECT(dj.find("\"hunks\":1") != std::string::npos);
    PCHAT_EXPECT(dj.find("\"kind\":\"modified\"") != std::string::npos);

    const std::string v12 = pchat_ios_release_gate_v12_json();
    PCHAT_EXPECT(v12.find("\"gate_version\":12") != std::string::npos);
    PCHAT_EXPECT(v12.find("\"passed\":56") != std::string::npos);
    PCHAT_EXPECT(v12.find("\"verdict\":\"READY\"") != std::string::npos);
  }

  return pchat::test::finish("m223_m224");
}
