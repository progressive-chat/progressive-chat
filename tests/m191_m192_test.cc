// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 191 + Milestone 192 (104th Headless C++26 CTest Suite):
//   * M191: Shared Live UI v3 Native C ABI Controls (5-Band EQ preset cycle, AdBlock shield
//           toggle & summary, Modal Keymap cycle DEFAULT/VIM/EMACS, Voice Record toggle,
//           Post-Quantum ML-KEM-768+XMSS+PQDR Self-Test, Live Autocomplete JSON & 16-Bar FFT JSON)
//   * M192: Native iOS/iPadOS 15+ UIKit Live UI v3 integration (tappable composer autocomplete
//           chip strip, live 8-bar audio spectrum meter, EQ dock button, Hub & Voice Rec controls)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m191_m192;

import std;

extern "C++" int main() {

  pchat_ios_engine_init();

  // 1. Live 5-Band EQ preset cycle across all 5 presets.
  {
    PCHAT_EXPECT(std::string(pchat_ios_eq_preset_name()) == "flat");
    PCHAT_EXPECT(std::string(pchat_ios_eq_cycle_preset()) == "voice_clarity");
    PCHAT_EXPECT(std::string(pchat_ios_eq_cycle_preset()) == "bass_boost");
    PCHAT_EXPECT(std::string(pchat_ios_eq_cycle_preset()) == "radio_warm");
    PCHAT_EXPECT(std::string(pchat_ios_eq_cycle_preset()) == "podcast");
    PCHAT_EXPECT(std::string(pchat_ios_eq_cycle_preset()) == "flat");
  }

  // 2. Live AdBlock Privacy Shield toggle & rule summary.
  {
    const std::string s0 = pchat_ios_adblock_summary();
    PCHAT_EXPECT(s0.find("AdBlock ON") != std::string::npos);
    PCHAT_EXPECT(pchat_ios_adblock_toggle() == 0);
    const std::string s1 = pchat_ios_adblock_summary();
    PCHAT_EXPECT(s1.find("AdBlock OFF") != std::string::npos);
    PCHAT_EXPECT(pchat_ios_adblock_toggle() == 1);
  }

  // 3. Live Modal Keymap cycle (DEFAULT -> VIM -> EMACS -> DEFAULT).
  {
    PCHAT_EXPECT(std::string(pchat_ios_keymap_label()) == "DEFAULT");
    PCHAT_EXPECT(std::string(pchat_ios_keymap_cycle()) == "VIM");
    PCHAT_EXPECT(std::string(pchat_ios_keymap_cycle()) == "EMACS");
    PCHAT_EXPECT(std::string(pchat_ios_keymap_cycle()) == "DEFAULT");
  }

  // 4. Live Voice Record toggle, PQ Self-Test, Autocomplete JSON & 16-Bar FFT Spectrum JSON.
  {
    PCHAT_EXPECT(pchat_ios_voice_record_toggle() == 1);
    PCHAT_EXPECT(pchat_ios_voice_record_toggle() == 0);

    const std::string pq = pchat_ios_pq_run_self_test();
    PCHAT_EXPECT(pq.find("VERIFIED") != std::string::npos);
    PCHAT_EXPECT(pq.find("Ed25519+XMSS-SHAKE-128") != std::string::npos);
    PCHAT_EXPECT(pq.find("PQ Double Ratchet") != std::string::npos);

    const std::string ac = pchat_ios_autocomplete_candidates_json("/e2");
    PCHAT_EXPECT(ac.find("\"/e2ee\"") != std::string::npos);

    pchat_ios_radio_toggle_play();
    const std::string sp = pchat_ios_spectrum_16_json();
    PCHAT_EXPECT(sp.find("\"bars\":[") != std::string::npos);
    PCHAT_EXPECT(sp.find("\"eq_preset\":\"flat\"") != std::string::npos);
  }

  return pchat::test::finish("m191_m192");
}
