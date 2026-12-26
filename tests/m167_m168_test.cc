// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 167 + Milestone 168 (92nd Headless C++26 CTest Suite):
//   * M167: Voyage Accessibility Semantic Tree (`build_a11y_tree`, VoiceOver/TalkBack/AT-SPI)
//           & Customizable Modal Keymap Engine (`keymap_engine`: Default / Vim / Emacs profiles,
//           multi-key chord resolution, context precedence & conflict detection, `/keymap`, `/a11y`)
//   * M168: 28-Pillar Release Readiness Gate v5 (`/release-gate v5 [json]`, sandboxed
//           `/release-report v5 <path.md>`, preserving v1..v4 gates 100% intact, `/doctor`,
//           Native 6-Tab Inspector & C ABI `pchat_ios_a11y_keymap_json` +
//           `pchat_ios_release_gate_v5_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m167_m168;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // -------------------------------------------------------------------------
  // 1. M167: Voyage Accessibility Tree & Vim/Emacs Modal Keymap Engine
  // -------------------------------------------------------------------------
  {
    wm::workspace_manager wmm;
    wmm.apply_chat_agent_radio_preset("!hq:progressive.chat");
    const auto lay = wmm.compute({0.0f, 0.0f, 1280.0f, 800.0f});
    const auto nodes = wm::rich_canvas::build_a11y_tree(lay, "HQ", true);
    PCHAT_EXPECT(nodes.size() >= 5u && nodes[0].role == wm::rich_canvas::a11y_role::window);
    const std::string a11y_json = wm::rich_canvas::serialize_a11y_tree_json(nodes);
    PCHAT_EXPECT(a11y_json.find("\"dialog\"") != std::string::npos &&
                 a11y_json.find("\"text-input\"") != std::string::npos);

    wm::rich_canvas::keymap_engine km;
    PCHAT_EXPECT(km.resolve("Ctrl+K").value_or("") == "quick_switch");
    km.load_profile(wm::rich_canvas::keymap_profile::vim_modal);
    PCHAT_EXPECT(km.resolve("g g", "normal").value_or("") == "scroll_top");
    PCHAT_EXPECT(km.resolve("Ctrl+W v", "normal").value_or("") == "split_vertical");
    PCHAT_EXPECT(km.detect_conflicts().empty());
    km.bind("g g", "custom_jump", "normal");
    PCHAT_EXPECT(km.detect_conflicts().size() == 1u);
    PCHAT_EXPECT(km.resolve("g g", "normal").value_or("") == "custom_jump");

    km.load_profile(wm::rich_canvas::keymap_profile::emacs_chords);
    PCHAT_EXPECT(km.resolve("C-x 3").value_or("") == "split_vertical");
    PCHAT_EXPECT(km.resolve("M-x").value_or("") == "quick_switch");
  }

  // -------------------------------------------------------------------------
  // 2. M168: 28-Pillar Release Readiness Gate v5 & Sandboxed Report Export
  // -------------------------------------------------------------------------
  core::chat_store store;
  const core::room_id rid{"!hq:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.protocol = core::protocol_kind::matrix;
    rs.name = "HQ";
    rs.encryption = core::encryption_state::verified;
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }
  wm::workspace_manager wm_mgr;
  wm_mgr.apply_chat_preset(rid.value);
  runtime::runtime_state rt;
  runtime::live_worker worker;

  const std::filesystem::path tmp_ws =
      std::filesystem::temp_directory_path() / "pchat_m167_m168_gate_v5_ws";
  std::error_code ec;
  std::filesystem::remove_all(tmp_ws, ec);
  std::filesystem::create_directories(tmp_ws, ec);
  rt.executor.set_workspace(tmp_ws);

  const auto g5 = rt.run_release_gate_v5(store);
  PCHAT_EXPECT(g5.total == 28u && g5.passed == 28u && g5.verdict == "READY" &&
               g5.msc_v2_count == 85u);

  const auto r_g5 = runtime::handle_slash_command("/release-gate v5", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(r_g5.message.find("28/28 pillars READY") != std::string::npos &&
               r_g5.message.find("SyncSched-85MSC:OK") != std::string::npos &&
               r_g5.message.find("PQ-MLKEM768-FIPS203:OK") != std::string::npos &&
               r_g5.message.find("WebRTC-SCTP-BM25-GC:OK") != std::string::npos &&
               r_g5.message.find("CodeGraph-SVL-A11y:OK") != std::string::npos);

  const auto r_g5_j =
      runtime::handle_slash_command("/release-gate v5 json", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(r_g5_j.message.find("\"gate_version\":5") != std::string::npos &&
               r_g5_j.message.find("\"passed\":28") != std::string::npos &&
               r_g5_j.message.find("\"pq_hybrid_kem\":\"X25519+ML-KEM-768\"") != std::string::npos);

  PCHAT_EXPECT(runtime::handle_slash_command("/keymap profile vim", rid, store, rt, worker, &wm_mgr)
                   .message.find("-> vim") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/a11y", rid, store, rt, worker, &wm_mgr)
                   .message.find("semantic node(s)") != std::string::npos);

  const auto rep_ok = runtime::handle_slash_command(
      "/release-report v5 reports/gate_v5_pq.md", rid, store, rt, worker, &wm_mgr);
  PCHAT_EXPECT(rep_ok.message.find("M168 Release Readiness Report v5") != std::string::npos &&
               rep_ok.message.find("28/28 READY") != std::string::npos);
  PCHAT_EXPECT(std::filesystem::exists(tmp_ws / "reports/gate_v5_pq.md"));

  // Ensure v1..v4 remain 100% backwards-compatible
  PCHAT_EXPECT(runtime::handle_slash_command("/release-gate v4", rid, store, rt, worker, &wm_mgr)
                   .message.find("24/24 pillars READY") != std::string::npos);

  // -------------------------------------------------------------------------
  // 3. `/doctor`, `/` Autocomplete & Native C ABI / 6-Tab Inspector
  // -------------------------------------------------------------------------
  const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
  PCHAT_EXPECT(doc.find("\"release_gate_v5_passed\":28") != std::string::npos &&
               doc.find("\"release_gate_v5_total\":28") != std::string::npos &&
               doc.find("\"keymap_profile\":\"vim\"") != std::string::npos);

  const auto ac = core::autocomplete::complete_composer_input("/keym", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac.items.empty() && ac.items.front().insert_text == "/keymap");

  pchat_ios_engine_init();
  const std::string akj = pchat_ios_a11y_keymap_json();
  const std::string gv5 = pchat_ios_release_gate_v5_json();
  const std::string tab3 = pchat_ios_inspector_tab_text(3);
  PCHAT_EXPECT(akj.find("\"a11y_nodes\"") != std::string::npos);
  PCHAT_EXPECT(gv5.find("\"passed\":28") != std::string::npos &&
               gv5.find("\"verdict\":\"READY\"") != std::string::npos);
  PCHAT_EXPECT(tab3.find("Release Gate v5 (M168, 28-Pillar + PQ ML-KEM-768)") != std::string::npos);

  std::filesystem::remove_all(tmp_ws, ec);
  worker.stop();
  return pchat::test::finish("m167_m168");
}
