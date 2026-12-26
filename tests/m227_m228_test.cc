// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 227 + Milestone 228 (122nd Headless C++26 CTest Suite):
//   * M227: Live Agentic Run Stepper & Token/Cost/Latency Live HUD (`agent_run_stepper_model`:
//           Thinking -> Tool Call -> Shadow Diff -> Verifying -> Done/Cancelled lifecycle)
//   * M228: Voyage Skia Live Agent Stepper Bar (`agent_run_stepper_bar`) & Shared Native C ABI
//           (`pchat_ios_agent_stepper_json`, `pchat_ios_agent_stepper_step`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m227_m228;

import std;
import pchat.wm.layout;

using namespace pchat;

extern "C++" int main() {
  // 1. M227: Full Multi-Step Agentic Run Lifecycle + Token/Cost HUD Accounting.
  {
    wm::rich_canvas::agent_run_stepper_model st;
    PCHAT_EXPECT(!st.active());
    st.begin_run("DeepSeek", "deepseek-reasoner", "Verify C++26 modules");
    PCHAT_EXPECT(st.active() && st.phase() == wm::rich_canvas::agent_run_phase::thinking);

    st.advance(wm::rich_canvas::agent_run_phase::tool_call, "read_file src/wm/layout.cc", 310);
    st.advance(wm::rich_canvas::agent_run_phase::shadow_diff, "Stage 2 hunks", 640);
    st.advance(wm::rich_canvas::agent_run_phase::verifying, "Run policy & unit checks", 980);
    st.record_usage(12000u, 2000u, 4000u, 1120);
    PCHAT_EXPECT(st.active() && st.steps().size() == 4u);

    const std::string hud = st.compact_hud();
    PCHAT_EXPECT(hud.find("[Verifying #4]") != std::string::npos);
    PCHAT_EXPECT(hud.find("deepseek-reasoner") != std::string::npos);
    PCHAT_EXPECT(hud.find("14000 tok") != std::string::npos);
    PCHAT_EXPECT(hud.find("1120ms") != std::string::npos);

    st.complete("All checks passed");
    PCHAT_EXPECT(!st.active() && st.phase() == wm::rich_canvas::agent_run_phase::completed);
    const std::string sj = st.serialize_json();
    PCHAT_EXPECT(sj.find("\"phase_name\":\"Done\"") != std::string::npos);
    PCHAT_EXPECT(sj.find("\"steps_count\":5") != std::string::npos);
  }

  // 2. M228: Shared Native C ABI Stepper transitions + cancel.
  {
    pchat_ios_engine_init();
    const std::string s1 = pchat_ios_agent_stepper_step("thinking", "Inspecting layout");
    PCHAT_EXPECT(s1.find("\"active\":true") != std::string::npos);
    const std::string s2 = pchat_ios_agent_stepper_step("tool_call", "apply_patch");
    PCHAT_EXPECT(s2.find("\"phase_name\":\"Tool Call\"") != std::string::npos);
    const std::string s3 = pchat_ios_agent_stepper_step("cancel", "User clicked Stop");
    PCHAT_EXPECT(s3.find("\"active\":false") != std::string::npos);
    PCHAT_EXPECT(s3.find("\"phase_name\":\"Cancelled\"") != std::string::npos);
  }

  return pchat::test::finish("m227_m228");
}
