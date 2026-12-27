// SPDX-License-Identifier: AGPL-3.0-only
// M341-M342 tests: Fast Single-Pass O(N) Release Gate Performance Guard,
// async_gui_sync_scheduler dedup/backoff invariants, zero-JSON human summaries,
// and GitHub Actions CI concurrency hygiene self-check.
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m341_m342;

import std;
import pchat.wm.layout;

extern "C++" int main() {
  using namespace pchat;

  // 1. M341: Fast Single-Pass O(N) Inspector Tab 3 Performance Guard (blocks O(N^2) regressions).
  {
    pchat_ios_engine_init();
    const auto t0 = std::chrono::steady_clock::now();
    const std::string tab3 = pchat_ios_inspector_tab_text(3);
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - t0)
                                .count();
    PCHAT_EXPECT(elapsed_ms < 10000);
    PCHAT_EXPECT(tab3.find("Release Gate (M120): ") != std::string::npos);
    PCHAT_EXPECT(tab3.find("Release Gate v2 ") != std::string::npos);
    PCHAT_EXPECT(tab3.find("Release Gate v14 ") != std::string::npos);
    PCHAT_EXPECT(tab3.find("Release Gate v23 ") != std::string::npos);
    PCHAT_EXPECT(tab3.find("Release Gate v26 ") != std::string::npos);
    PCHAT_EXPECT(tab3.find("\"verdict\":\"READY\"") != std::string::npos);
    PCHAT_EXPECT(tab3.find("\"verdict\":\"BLOCKED\"") == std::string::npos);
  }

  // 2. M341: async_gui_sync_scheduler in-flight deduplication and exponential backoff bounds.
  {
    wm::rich_canvas::async_gui_sync_scheduler sched;
    PCHAT_EXPECT(sched.due_for_tick(1000));
    sched.mark_dispatched(1000);
    PCHAT_EXPECT(sched.in_flight());
    PCHAT_EXPECT(!sched.due_for_tick(999999));

    sched.mark_completed(false, 1200);
    PCHAT_EXPECT(!sched.in_flight());
    PCHAT_EXPECT(sched.backoff_ms() == 2000);
    PCHAT_EXPECT(!sched.due_for_tick(2500));
    PCHAT_EXPECT(sched.due_for_tick(3000));

    sched.mark_dispatched(3000);
    sched.mark_completed(false, 3100);
    PCHAT_EXPECT(sched.backoff_ms() == 4000);

    sched.mark_dispatched(8000);
    sched.mark_completed(false, 8100);
    PCHAT_EXPECT(sched.backoff_ms() == 8000);

    sched.mark_dispatched(17000);
    sched.mark_completed(false, 17100);
    PCHAT_EXPECT(sched.backoff_ms() == 16000);

    sched.mark_dispatched(35000);
    sched.mark_completed(false, 35100);
    PCHAT_EXPECT(sched.backoff_ms() == 30000);

    sched.mark_dispatched(70000);
    sched.mark_completed(true, 70100);
    PCHAT_EXPECT(sched.backoff_ms() == 0);
    PCHAT_EXPECT(sched.completed() == 1u);
    PCHAT_EXPECT(sched.errors() == 5u);
  }

  // 3. M342: Human-readable UI summaries remain JSON-free.
  {
    const std::string s_sync = pchat_ios_human_summary("sync");
    const std::string s_e2ee = pchat_ios_human_summary("e2ee");
    PCHAT_EXPECT(!s_sync.empty() && s_sync.find('{') == std::string::npos);
    PCHAT_EXPECT(!s_e2ee.empty() && s_e2ee.find('{') == std::string::npos);
  }

  // 4. M342: Verify CI workflow concurrency cancellation hygiene when repo root is reachable.
  {
    std::error_code ec;
    std::filesystem::path wf_dir;
    for (const auto &cand : {std::filesystem::path(".github/workflows"),
                             std::filesystem::path("../.github/workflows"),
                             std::filesystem::path("../../.github/workflows")}) {
      if (std::filesystem::is_directory(cand, ec) && !ec) {
        wf_dir = cand;
        break;
      }
    }
    if (!wf_dir.empty()) {
      for (const char *wf_name :
           {"check.yml", "windows.yml", "web.yml", "desktop.yml", "android.yml",
            "matrix-interop.yml"}) {
        const auto p = wf_dir / wf_name;
        if (std::filesystem::exists(p, ec) && !ec) {
          std::ifstream ifs(p, std::ios::binary);
          const std::string body((std::istreambuf_iterator<char>(ifs)),
                                 std::istreambuf_iterator<char>());
          PCHAT_EXPECT(body.find("cancel-in-progress: true") != std::string::npos);
          PCHAT_EXPECT(body.find("cancel-in-progress: false") == std::string::npos);
        }
      }
    }
  }

  return pchat::test::finish("m341_m342");
}
