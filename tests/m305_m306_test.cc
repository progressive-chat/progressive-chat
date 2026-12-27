// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 305 + Milestone 306 (161st Headless C++26 CTest Suite):
//   * M305: Pure C++26 RIFF/WAVE PCM16 Voice Synthesizer (`synthesize_pcm16_wav_tone`),
//           Live OS Audio Playback Base64 Bridge (`pchat_ios_voice_audio_base64`), &
//           Extended MatrixRTC Call Window Controls (`toggle_deafen`, `simulcast`, `mic_level`)
//   * M306: Native macOS `NSPanel` Call Window + `AVAudioPlayer`, iOS `AVAudioPlayer`,
//           and Win32 dynamic `winmm.dll` `PlaySoundW` Memory Playback Wiring
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m305_m306;

import std;
import pchat.crypto.primitives;
import pchat.wm.layout;

using namespace pchat;

extern "C++" int main() {
  // 1. M305: Pure C++26 RIFF/WAVE PCM16 synthesizer produces genuine playable audio bytes.
  {
    const auto wav = wm::rich_canvas::synthesize_pcm16_wav_tone(16000u, 500u, 440.0);
    PCHAT_EXPECT(wav.size() == 44u + 16000u);  // 8000 mono 16-bit samples = 16000 bytes
    PCHAT_EXPECT(wav[0] == 'R' && wav[1] == 'I' && wav[2] == 'F' && wav[3] == 'F');
    PCHAT_EXPECT(wav[8] == 'W' && wav[9] == 'A' && wav[10] == 'V' && wav[11] == 'E');
    bool has_nonzero_pcm = false;
    for (std::size_t i = 44u; i < wav.size(); ++i) {
      if (wav[i] != 0u) {
        has_nonzero_pcm = true;
        break;
      }
    }
    PCHAT_EXPECT(has_nonzero_pcm);
  }

  // 2. M305-M306: Voice Record -> Encrypted WAV -> `pchat_ios_voice_audio_base64` Decode.
  {
    pchat_ios_engine_init();
    PCHAT_EXPECT(pchat_ios_voice_record_toggle() == 1);
    PCHAT_EXPECT(pchat_ios_voice_record_toggle() == 0);
    const std::size_t idx = pchat_ios_bubble_count() - 1u;
    const std::string st = pchat_ios_bubble_action(idx, "play_voice");
    PCHAT_EXPECT(st.starts_with("playing:mxc://"));
    const std::string mxc = st.substr(8u);
    const std::string b64 = pchat_ios_voice_audio_base64(mxc.c_str());
    const auto raw = crypto::base64_decode(b64);
    PCHAT_EXPECT(raw.has_value() && raw->size() > 44u);
    PCHAT_EXPECT((*raw)[0] == 'R' && (*raw)[1] == 'I' && (*raw)[2] == 'F' && (*raw)[3] == 'F');
  }

  // 3. M305-M306: Extended MatrixRTC Call Window Controls (Join, Deafen, Simulcast, Mic, Rekey).
  {
    const std::string j1 = pchat_ios_rtc_bar_action("join", "!call306:matrix.org");
    PCHAT_EXPECT(j1.find("\"active\":true") != std::string::npos);
    PCHAT_EXPECT(j1.find("\"simulcast_layer\":\"h\"") != std::string::npos);

    const std::string j2 = pchat_ios_rtc_bar_action("toggle_deafen", "");
    PCHAT_EXPECT(j2.find("\"deafened\":true") != std::string::npos);
    PCHAT_EXPECT(j2.find("\"muted\":true") != std::string::npos);

    const std::string j3 = pchat_ios_rtc_bar_action("simulcast", "f");
    PCHAT_EXPECT(j3.find("\"simulcast_layer\":\"f\"") != std::string::npos);

    const std::string j4 = pchat_ios_rtc_bar_action("mic_level", "87");
    PCHAT_EXPECT(j4.find("\"mic_level_pct\":87") != std::string::npos);

    const std::string j5 = pchat_ios_rtc_bar_action("ratchet", "");
    PCHAT_EXPECT(j5.find("\"sframe_epoch\":2") != std::string::npos);

    const std::string j6 = pchat_ios_rtc_bar_action("leave", "");
    PCHAT_EXPECT(j6.find("\"active\":false") != std::string::npos);
  }

  return pchat::test::finish("m305_m306");
}
