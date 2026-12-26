// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 177 + Milestone 178 (97th Headless C++26 CTest Suite):
//   * M177: Progressive Browser EasyList/uBlock Ad & Tracker Filter Engine (`||domain^`,
//           `@@` exceptions, `$third-party`, `$script`, `$tracker`, `##.cosmetic`) +
//           Structured HTML Table & Fenced Code Reader Extractor
//   * M178: Pure C++26 5-Band Parametric Biquad Audio Equalizer DSP (Audio EQ Cookbook IIR
//           filters verified on synthetic 60Hz vs 3600Hz PCM16 sine waves), `/adblock`, `/eq`,
//           `/` autocomplete, `/doctor` & Native C ABI (`pchat_ios_ecosystem_v2_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m177_m178;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.applets.browser;
import pchat.proto.matrix.rtc;
import pchat.store.vault;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {

  // 1. EasyList/uBlock Ad & Tracker Filter Engine + Exception Precedence + Cosmetic Rules.
  {
    applets::browser::adblock_filter_engine ab;
    ab.load_default_privacy_list();
    PCHAT_EXPECT(ab.rule_count() >= 7u);
    PCHAT_EXPECT(ab.cosmetic_count() >= 2u);

    // Blocked domain anchor
    const auto d1 = ab.evaluate("https://ads.doubleclick.net/pixel.js", "news.example.com", "script");
    PCHAT_EXPECT(d1.blocked);

    // $third-party rule blocks cross-origin but allows first-party
    const auto d_3p =
        ab.evaluate("https://connect.facebook.net/sdk.js", "blog.example.org", "script");
    PCHAT_EXPECT(d_3p.blocked);
    const auto d_1p =
        ab.evaluate("https://connect.facebook.net/sdk.js", "facebook.net", "script");
    PCHAT_EXPECT(!d_1p.blocked);

    // Exception rule (@@) takes precedence!
    const auto d_ex =
        ab.evaluate("https://safe-analytics.progressive.chat/ok.js", "progressive.chat", "script");
    PCHAT_EXPECT(!d_ex.blocked);
    PCHAT_EXPECT(d_ex.matched_exception);

    // Clean URL passes
    const auto d_ok = ab.evaluate("https://spec.matrix.org/v1.16/", "spec.matrix.org", "document");
    PCHAT_EXPECT(!d_ok.blocked);
    PCHAT_EXPECT(ab.requests_blocked() == 2u);
  }

  // 2. Structured HTML Table & Fenced Code Reader Extractor.
  {
    const std::string html =
        "<html><body>"
        "<table><tr><th>Proto</th><th>Specs</th></tr>"
        "<tr><td>Matrix</td><td>90 MSCs</td></tr>"
        "<tr><td>XMPP</td><td>28 XEPs</td></tr></table>"
        "<pre><code>int x = 42;</code></pre>"
        "</body></html>";
    const auto blk = applets::browser::extract_reader_tables_and_code(html);
    PCHAT_EXPECT(blk.markdown_tables.size() == 1u);
    PCHAT_EXPECT(blk.markdown_tables[0].find("| Proto | Specs |") != std::string::npos);
    PCHAT_EXPECT(blk.markdown_tables[0].find("| --- | --- |") != std::string::npos);
    PCHAT_EXPECT(blk.markdown_tables[0].find("| Matrix | 90 MSCs |") != std::string::npos);
    PCHAT_EXPECT(blk.fenced_code_blocks.size() == 1u);
    PCHAT_EXPECT(blk.fenced_code_blocks[0].find("int x = 42;") != std::string::npos);
  }

  // 3. 5-Band Parametric Biquad Audio Equalizer DSP frequency-domain verification!
  {
    auto make_sine = [](double freq_hz, std::size_t n = 4800u) {
      static constexpr double kPi = 3.14159265358979323846;
      std::vector<std::int16_t> pcm(n);
      for (std::size_t i = 0; i < n; ++i) {
        const double v = 0.25 * std::sin(2.0 * kPi * freq_hz * static_cast<double>(i) / 48000.0);
        pcm[i] = static_cast<std::int16_t>(std::llround(v * 32767.0));
      }
      return pcm;
    };

    // Flat EQ preserves signal level within ~0.2 dB.
    proto::matrix::rtc::five_band_eq eq(48000.0);
    auto low_flat = make_sine(60.0);
    const double db_in = proto::matrix::rtc::five_band_eq::compute_rms_dbfs(low_flat);
    eq.process_pcm16_inplace(low_flat);
    const double db_flat = proto::matrix::rtc::five_band_eq::compute_rms_dbfs(low_flat);
    PCHAT_EXPECT(std::fabs(db_flat - db_in) < 0.3);

    // Bass Boost (+8 dB at 60 Hz) genuinely boosts 60 Hz RMS by > +3 dB!
    PCHAT_EXPECT(eq.apply_preset("bass_boost"));
    auto low_boosted = make_sine(60.0);
    eq.process_pcm16_inplace(low_boosted);
    const double db_boost = proto::matrix::rtc::five_band_eq::compute_rms_dbfs(low_boosted);
    PCHAT_EXPECT(db_boost > db_in + 3.0);

    // Voice Clarity (-6 dB @ 60 Hz, +5 dB @ 3600 Hz) cuts 60 Hz AND boosts 3600 Hz!
    PCHAT_EXPECT(eq.apply_preset("voice_clarity"));
    auto low_cut = make_sine(60.0);
    eq.process_pcm16_inplace(low_cut);
    const double db_low_cut = proto::matrix::rtc::five_band_eq::compute_rms_dbfs(low_cut);
    PCHAT_EXPECT(db_low_cut < db_in - 2.0);

    eq.reset_state();
    auto voice_sig = make_sine(3600.0);
    const double db_voice_in = proto::matrix::rtc::five_band_eq::compute_rms_dbfs(voice_sig);
    eq.process_pcm16_inplace(voice_sig);
    const double db_voice_out = proto::matrix::rtc::five_band_eq::compute_rms_dbfs(voice_sig);
    PCHAT_EXPECT(db_voice_out > db_voice_in + 3.0);
  }

  // 4. Slash commands `/adblock`, `/eq`, `/` autocomplete, `/doctor`, and C ABI.
  {
    core::chat_store vs;
    wm::workspace_manager wmgr;
    runtime::runtime_state rt;
    runtime::live_worker worker;
    const core::room_id rid{"!eco:ex"};

    const auto ab_chk = runtime::handle_slash_command(
        "/adblock check https://ads.doubleclick.net/a.js example.com script", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(ab_chk.handled);
    PCHAT_EXPECT(ab_chk.message.find("BLOCKED") != std::string::npos);

    const auto eq_set =
        runtime::handle_slash_command("/eq preset voice_clarity", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(eq_set.handled);
    PCHAT_EXPECT(eq_set.message.find("voice_clarity") != std::string::npos);

    PCHAT_EXPECT(!core::complete_input("/adbl", {}, {}, 10).empty());
    PCHAT_EXPECT(!core::complete_input("/eq", {}, {}, 10).empty());

    const std::string doc = rt.run_doctor_diagnostics(vs, &wmgr);
    PCHAT_EXPECT(doc.find("\"adblock_blocked\":1") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"audio_eq_preset\":\"voice_clarity\"") != std::string::npos);

    pchat_ios_engine_init();
    const std::string abi = pchat_ios_ecosystem_v2_json();
    PCHAT_EXPECT(abi.find("\"audio_eq_preset\":") != std::string::npos);
    const std::string tab4 = pchat_ios_inspector_tab_text(4);
    PCHAT_EXPECT(tab4.find("AdBlock & 5-Band Biquad EQ (M177-M178)") != std::string::npos);
  }

  return pchat::test::finish("m177_m178");
}
