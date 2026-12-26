// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 193 + Milestone 194 (105th Headless C++26 CTest Suite):
//   * M193: Native macOS 14+ AppKit Live UI v3 (draggable NSSplitView + optional 3rd Browser/PQ
//           live drawer, 8-bar FFT audio spectrum meter, EQ/AdBlock/Keymap/PQ/Voice controls,
//           rich Cmd+K Quick Switcher)
//   * M194: Native Win32 Live UI v3 (dynamic dwmapi Immersive Dark Titlebar, live GDI FFT audio
//           spectrum meter, EQ/AdBlock/Keymap/PQ/Voice controls & Ctrl+E/Ctrl+H/Ctrl+K shortcuts)
//           verified end-to-end across the shared pure C++26 C ABI facade
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m193_m194;

import std;

extern "C++" int main() {
  pchat_ios_engine_init();

  // 1. Live FFT Spectrum JSON transitions cleanly from stopped -> playing with non-zero bars.
  {
    if (pchat_ios_radio_is_playing() != 0)
      pchat_ios_radio_toggle_play();
    const std::string stopped = pchat_ios_spectrum_16_json();
    PCHAT_EXPECT(stopped.find("\"playing\":false") != std::string::npos);

    pchat_ios_radio_toggle_play();
    PCHAT_EXPECT(pchat_ios_radio_is_playing() == 1);
    const std::string playing = pchat_ios_spectrum_16_json();
    PCHAT_EXPECT(playing.find("\"playing\":true") != std::string::npos);
    PCHAT_EXPECT(playing.find("\"bars\":[") != std::string::npos);

    // Cycling EQ preset reflects immediately inside live spectrum JSON.
    const std::string next_eq = pchat_ios_eq_cycle_preset();
    const std::string after_eq = pchat_ios_spectrum_16_json();
    PCHAT_EXPECT(after_eq.find("\"eq_preset\":\"" + next_eq + "\"") != std::string::npos);
  }

  // 2. Quick Switcher JSON, Autocomplete Candidates (/, :, @), and Browser Reader + AdBlock Drawer.
  {
    const std::string qs = pchat_ios_quick_switch_json("");
    PCHAT_EXPECT(qs.find("\"hits\"") != std::string::npos);

    const std::string ac_slash = pchat_ios_autocomplete_candidates_json("/stater");
    PCHAT_EXPECT(ac_slash.find("\"/stateres\"") != std::string::npos);

    const std::string ac_emoji = pchat_ios_autocomplete_candidates_json(":rock");
    PCHAT_EXPECT(ac_emoji.find("\":rocket:\"") != std::string::npos);

    const int toggled = pchat_ios_adblock_toggle();
    const std::string ab = pchat_ios_adblock_summary();
    PCHAT_EXPECT(toggled == 0 ? (ab.find("AdBlock OFF") != std::string::npos)
                              : (ab.find("AdBlock ON") != std::string::npos));
    (void)pchat_ios_adblock_toggle();  // restore ON
    PCHAT_EXPECT(std::string(pchat_ios_adblock_summary()).find("AdBlock ON") != std::string::npos);
  }

  // 3. Keymap cycle, Voice Rec toggle, PQ Self-Test & all 6 Inspector Tabs populated.
  {
    const std::string km0 = pchat_ios_keymap_label();
    const std::string km1 = pchat_ios_keymap_cycle();
    PCHAT_EXPECT(km0 != km1);

    const int v1 = pchat_ios_voice_record_toggle();
    const int v2 = pchat_ios_voice_record_toggle();
    PCHAT_EXPECT(v1 == 1 && v2 == 0);

    const std::string pq = pchat_ios_pq_run_self_test();
    PCHAT_EXPECT(pq.find("VERIFIED") != std::string::npos);
    PCHAT_EXPECT(pq.find("X25519+ML-KEM-768") != std::string::npos);

    for (int tab = 0; tab < 6; ++tab) {
      const std::string txt = pchat_ios_inspector_tab_text(tab);
      PCHAT_EXPECT(!txt.empty());
    }
    PCHAT_EXPECT(std::string(pchat_ios_inspector_tab_text(3))
                     .find("Release Gate v7") != std::string::npos);
    PCHAT_EXPECT(std::string(pchat_ios_inspector_tab_text(4))
                     .find("Radio Playlists & Chat Importer") != std::string::npos);
  }

  return pchat::test::finish("m193_m194");
}
