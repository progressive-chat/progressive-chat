// SPDX-License-Identifier: AGPL-3.0-only
// M357-M358 tests: 10/10 UX Polish Wave 11 Gate v29 (124 pillars, 187 CTests),
// /release-gate v29, /release-report v29, /doctor v29 telemetry, Coding Agent quick
// prompts ABI and workspace @file chips.
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m357_m358;

import std;

namespace {

std::string read_all(const std::filesystem::path &p) {
  std::ifstream ifs(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

}  // namespace

extern "C++" int main() {
  pchat_ios_engine_init();

  // 1. Direct C ABI 124-Pillar Wave 11 Gate v29 verification.
  {
    const char *raw = pchat_ios_release_gate_v29_json();
    PCHAT_EXPECT(raw != nullptr);
    const std::string j(raw ? raw : "");
    PCHAT_EXPECT(j.find("\"milestone\":358") != std::string::npos);
    PCHAT_EXPECT(j.find("\"gate_version\":29") != std::string::npos);
    PCHAT_EXPECT(j.find("\"passed\":124") != std::string::npos);
    PCHAT_EXPECT(j.find("\"total\":124") != std::string::npos);
    PCHAT_EXPECT(j.find("\"ctest_suites\":187") != std::string::npos);
    PCHAT_EXPECT(j.find("\"matrix_mscs\":100") != std::string::npos);
    PCHAT_EXPECT(j.find("\"total_protocol_specs\":153") != std::string::npos);
    PCHAT_EXPECT(j.find("\"edition\":\"ten-out-of-ten-ux-wave11\"") != std::string::npos);
    PCHAT_EXPECT(j.find("\"verdict\":\"READY\"") != std::string::npos);
    PCHAT_EXPECT(j.find("Zero-RAW-JSON-Human-Panels") != std::string::npos);
    PCHAT_EXPECT(j.find("Sidebar-Quick-Filters-Clean-Chrome") != std::string::npos);
    PCHAT_EXPECT(j.find("Hover-Pills-Win32-Autocomplete-iOS-Inline-Actions") != std::string::npos);
    PCHAT_EXPECT(j.find("Ten-Out-Of-Ten-UX-Wave11-Gate29") != std::string::npos);
  }

  // 2. Slash command /release-gate v29 via the single-pass inspector tab + /doctor telemetry.
  {
    pchat_ios_submit_input("/release-gate v29");
    const char *tab3 = pchat_ios_inspector_tab_text(3);
    PCHAT_EXPECT(tab3 != nullptr);
    const std::string t3(tab3 ? tab3 : "");
    PCHAT_EXPECT(t3.find("Release Gate v29") != std::string::npos);
    PCHAT_EXPECT(t3.find("\"passed\":124") != std::string::npos);

    const char *doc = pchat_ios_doctor_json();
    PCHAT_EXPECT(doc != nullptr);
    const std::string dj(doc ? doc : "");
    PCHAT_EXPECT(dj.find("\"release_gate_v29_total\":124") != std::string::npos);
    PCHAT_EXPECT(dj.find("\"ten_out_of_ten_ux_wave11_complete\":true") != std::string::npos);
  }

  // 3. M358: coding agent quick prompts and workspace @file chips.
  {
    const char *prompts = pchat_ios_quick_prompts_json();
    PCHAT_EXPECT(prompts != nullptr);
    const std::string pj(prompts ? prompts : "");
    for (const char *label : {"Fix Bug", "Write Tests", "Explain Diff", "Review PR", "Refactor"})
      PCHAT_EXPECT(pj.find(label) != std::string::npos);

    const char *meter = pchat_ios_context_meter_json();
    PCHAT_EXPECT(meter != nullptr);
    const std::string mj(meter ? meter : "");
    PCHAT_EXPECT(mj.find("\"available\":") != std::string::npos);
    PCHAT_EXPECT(mj.find("\"pct\":") != std::string::npos);

    const char *agent_tab = pchat_ios_agent_workbench_text("agent");
    PCHAT_EXPECT(agent_tab != nullptr);
    PCHAT_EXPECT(std::string(agent_tab ? agent_tab : "").find("Context Meter:") != std::string::npos);

    std::error_code ec;
    const auto tag = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto ws = std::filesystem::temp_directory_path(ec) / ("pchat_w11_" + tag);
    std::filesystem::create_directories(ws / "src", ec);
    {
      std::ofstream ofs(ws / "src" / "wave11.cc", std::ios::binary | std::ios::trunc);
      ofs << "int main() { return 11; }\n";
    }
    PCHAT_EXPECT(pchat_ios_set_workspace_root(ws.string().c_str()) == 1);
    const char *files = pchat_ios_workspace_quick_files_json();
    PCHAT_EXPECT(files != nullptr);
    const std::string fj(files ? files : "");
    PCHAT_EXPECT(fj.find("wave11.cc") != std::string::npos);
    std::filesystem::remove_all(ws, ec);
  }

  // 4. M359: patch navigation across agent diff bubbles + shell preview/header invariants.
  {
    pchat_ios_submit_input("Navigation anchor message");
    pchat_ios_submit_input("--- a/src/ui.cc\n+++ b/src/ui.cc\n@@ -1 +1 @@\n-old\n+new\n");
    const int first = pchat_ios_diff_nav(1);
    PCHAT_EXPECT(first >= 0);
    const int again = pchat_ios_diff_nav(1);
    PCHAT_EXPECT(again == first);
    const int back = pchat_ios_diff_nav(-1);
    PCHAT_EXPECT(back == first);

    std::error_code ec2;
    for (const auto &cand : {std::filesystem::path("."), std::filesystem::path(".."),
                             std::filesystem::path("../..")}) {
      if (!std::filesystem::exists(cand / "macos" / "macos_app.m", ec2) || ec2)
        continue;
      const std::string ios = read_all(cand / "ios" / "ios_app.m");
      PCHAT_EXPECT(ios.find("attachPreviewStack") != std::string::npos);
      PCHAT_EXPECT(ios.find("onRemoveStagedAttachment:") != std::string::npos);
      PCHAT_EXPECT(ios.find("refreshAttachmentPreviewStrip") != std::string::npos);
      PCHAT_EXPECT(ios.find("ctxBar") != std::string::npos);
      PCHAT_EXPECT(ios.find("PHPickerViewController") != std::string::npos);
      PCHAT_EXPECT(ios.find("Pick Photos from Library") != std::string::npos);
      PCHAT_EXPECT(ios.find("applicationIconBadgeNumber") != std::string::npos);
      const std::string win = read_all(cand / "win32" / "win32_app.cc");
      PCHAT_EXPECT(win.find("kWbPrevPatchBtn") != std::string::npos);
      PCHAT_EXPECT(win.find("BS_OWNERDRAW") != std::string::npos);
      PCHAT_EXPECT(win.find("themed_btn") != std::string::npos);
      PCHAT_EXPECT(win.find("FlashWindowEx") != std::string::npos);
      PCHAT_EXPECT(win.find("Draft: ") != std::string::npos);
      PCHAT_EXPECT(win.find("has_draft") != std::string::npos);
      const std::string apple_wf = read_all(cand / ".github" / "workflows" / "apple.yml");
      PCHAT_EXPECT(apple_wf.find("-framework PhotosUI") != std::string::npos);
      PCHAT_EXPECT(apple_wf.find("-framework UniformTypeIdentifiers") != std::string::npos);
      PCHAT_EXPECT(apple_wf.find("-framework UserNotifications") != std::string::npos);
      const std::string mac = read_all(cand / "macos" / "macos_app.m");
      PCHAT_EXPECT(mac.find("jumpToPatchBubble") != std::string::npos);
      PCHAT_EXPECT(mac.find("pchat_ios_diff_nav") != std::string::npos);
      PCHAT_EXPECT(mac.find("ctxProgress") != std::string::npos);
      PCHAT_EXPECT(mac.find("requestUserAttention") != std::string::npos);
      PCHAT_EXPECT(mac.find("UNMutableNotificationContent") != std::string::npos);
      PCHAT_EXPECT(mac.find("requestAuthorizationWithOptions") != std::string::npos);
      PCHAT_EXPECT(ios.find("UNMutableNotificationContent") != std::string::npos);
      PCHAT_EXPECT(ios.find("userNotificationCenter:") != std::string::npos);
      PCHAT_EXPECT(win.find("pchat_ios_diff_nav") != std::string::npos);
      PCHAT_EXPECT(ios.find("Next Patch") != std::string::npos);
      const std::string desktop_wf = read_all(cand / ".github" / "workflows" / "desktop.yml");
      PCHAT_EXPECT(desktop_wf.find("'ios/**'") != std::string::npos);
      const std::string skia = read_all(cand / "src" / "ui" / "window.cc");
      PCHAT_EXPECT(skia.find("room_avatar") != std::string::npos);
      PCHAT_EXPECT(skia.find("hdr_older_btn") != std::string::npos);
      PCHAT_EXPECT(skia.find("hdr_info_btn") != std::string::npos);
      PCHAT_EXPECT(skia.find("hdr_search_btn") != std::string::npos);
      PCHAT_EXPECT(skia.find("store_composer_draft") != std::string::npos);
      const std::string prog_src = read_all(cand / "src" / "app" / "program.cc");
      PCHAT_EXPECT(prog_src.find("composer_drafts_") != std::string::npos);
      PCHAT_EXPECT(skia.find("sticker_picker_overlay") != std::string::npos);
      PCHAT_EXPECT(prog_src.find("stk_view") != std::string::npos);
      break;
    }
  }

  // 5. M367: per-room composer drafts round-trip through the engine and room rows.
  {
    const char *rid = pchat_ios_active_room_id();
    PCHAT_EXPECT(rid != nullptr && *rid);
    pchat_ios_store_draft(rid, "half-written reply");
    PCHAT_EXPECT(std::string(pchat_ios_draft_for_room(rid)) == "half-written reply");
    const std::string row = pchat_ios_room_row_json(0u);
    PCHAT_EXPECT(row.find("\"has_draft\":") != std::string::npos);
    pchat_ios_store_draft(rid, "");
    PCHAT_EXPECT(std::string(pchat_ios_draft_for_room(rid)).empty());
  }

  // 6. M368: presence badge for the active room is human text (empty or "N online").
  {
    const char *pres = pchat_ios_presence_badge();
    PCHAT_EXPECT(pres != nullptr);
    const std::string pb(pres ? pres : "");
    PCHAT_EXPECT(pb.empty() || pb.find("online") != std::string::npos);
    PCHAT_EXPECT(pb.find('{') == std::string::npos);
  }

  // 7. M371: queued outbound retry/discard round-trip through the bubble action ABI.
  {
    pchat_ios_submit_input("/outbox queue ping from the train");
    PCHAT_EXPECT(pchat_ios_bubble_count() > 0u);
    // The slash reply appends a System notice after the queued echo, so locate the
    // outgoing bubble that carries the queued text instead of assuming it is last.
    std::size_t idx = pchat_ios_bubble_count() - 1u;
    bool found = false;
    for (std::size_t i = pchat_ios_bubble_count(); i-- > 0;) {
      const std::string cand = pchat_ios_bubble_json(i);
      if (cand.find("ping from the train") != std::string::npos &&
          cand.find("\"outgoing\":true") != std::string::npos) {
        idx = i;
        found = true;
        break;
      }
    }
    PCHAT_EXPECT(found);
    const std::string bj = pchat_ios_bubble_json(idx);
    PCHAT_EXPECT(bj.find("\"can_retry\":true") != std::string::npos);
    PCHAT_EXPECT(bj.find("\"delivery_state\":1") != std::string::npos);

    const std::string ret = pchat_ios_bubble_action(idx, "retry_send");
    PCHAT_EXPECT(ret.find("send:retrying:") == 0u);

    const std::string disc = pchat_ios_bubble_action(idx, "discard_send");
    PCHAT_EXPECT(disc == "send:discarded");
  }

  // 8. M372: MSC2545 sticker catalog and one-tap send produce a real sticker bubble.
  {
    const char *raw = pchat_ios_sticker_packs_json();
    PCHAT_EXPECT(raw != nullptr);
    const std::string sj(raw ? raw : "");
    PCHAT_EXPECT(sj.find("Progressive Starter") != std::string::npos);
    PCHAT_EXPECT(sj.find("\"shortcode\":\"party\"") != std::string::npos);
    PCHAT_EXPECT(sj.find("\"mxc\":\"mxc://") != std::string::npos);

    const std::string sent = pchat_ios_send_sticker("party", "Party");
    PCHAT_EXPECT(sent == "sticker:sent:Party");
    PCHAT_EXPECT(pchat_ios_bubble_count() > 0u);
    const std::string last = pchat_ios_bubble_json(pchat_ios_bubble_count() - 1u);
    PCHAT_EXPECT(last.find("[Sticker] Party") != std::string::npos);
    PCHAT_EXPECT(last.find("stickers/party.png") != std::string::npos);

    // Slash command resolves the same built-in shortcode (the reply notice is
    // appended after the sticker bubble, so scan backward for the sticker itself).
    pchat_ios_submit_input("/sticker rocket Launch");
    bool found_slash = false;
    for (std::size_t i = pchat_ios_bubble_count(); i-- > 0;) {
      const std::string cand = pchat_ios_bubble_json(i);
      if (cand.find("[Sticker] Launch") != std::string::npos &&
          cand.find("stickers/rocket.png") != std::string::npos) {
        found_slash = true;
        break;
      }
    }
    PCHAT_EXPECT(found_slash);
  }

  // 9. FOSS-first UnifiedPush & 5-locale (maureranton.com: en/de/ru/es/fr) repo invariants.
  {
    std::error_code ec3;
    for (const auto &cand : {std::filesystem::path("."), std::filesystem::path(".."),
                             std::filesystem::path("../..")}) {
      if (!std::filesystem::exists(cand / "l10n" / "ui" / "en.json", ec3) || ec3)
        continue;
      for (const char *code : {"en", "de", "ru", "es", "fr"}) {
        const std::string loc = read_all(cand / "l10n" / "ui" / (std::string(code) + ".json"));
        PCHAT_EXPECT(loc.find("\"app.title\"") != std::string::npos);
        PCHAT_EXPECT(loc.find("\"btn.lang\"") != std::string::npos);
        PCHAT_EXPECT(loc.find("\"push.unifiedpush\"") != std::string::npos);
      }
      const std::string manifest = read_all(cand / "android" / "AndroidManifest.xml");
      PCHAT_EXPECT(manifest.find("org.unifiedpush.android.distributor.REGISTER") != std::string::npos);
      PCHAT_EXPECT(manifest.find("com.google.android.gms") == std::string::npos);
      const std::string sw = read_all(cand / "web" / "worker.js");
      PCHAT_EXPECT(sw.find("addEventListener('push'") != std::string::npos);
      const std::string pkg = read_all(cand / "tools" / "package_web.py");
      PCHAT_EXPECT(pkg.find("'l10n'") != std::string::npos);
      const std::string mac = read_all(cand / "macos" / "macos_app.m");
      PCHAT_EXPECT(mac.find("pchat_ios_cycle_language") != std::string::npos);
      PCHAT_EXPECT(mac.find("allow_nonfree_push") != std::string::npos);
      const std::string win = read_all(cand / "win32" / "win32_app.cc");
      PCHAT_EXPECT(win.find("pchat_ios_cycle_language") != std::string::npos);
      PCHAT_EXPECT(win.find("allow_nonfree_push") != std::string::npos);
      const std::string ios = read_all(cand / "ios" / "ios_app.m");
      PCHAT_EXPECT(ios.find("allow_nonfree_push") != std::string::npos);
      PCHAT_EXPECT(ios.find("@\"DE\"") != std::string::npos &&
                   ios.find("@\"ES\"") != std::string::npos &&
                   ios.find("@\"FR\"") != std::string::npos);
      break;
    }
  }

  return pchat::test::finish("m357_m358");
}
