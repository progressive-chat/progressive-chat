// SPDX-License-Identifier: AGPL-3.0-only
// M273-M274: Live Native GUI State Models & Shared Cross-Platform C ABI
//   - M273: sas_verification_modal_model (7-Emoji SAS + 4S Base58 Recovery Key)
//           & rtc_call_bar_model (top-of-room MatrixRTC Call Bar + SFrame ratchet)
//   - M274: matrix_login_modal_model (Password/OIDC PKCE + zero password leak)
//           & timeline_bubble_grouper (5-min clusters + E2EE Trust Shield badges)
//           + Shared C ABI endpoints & Inspector Tab 6 ("Matrix SOTA").
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m273_m274;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.crypto.curve25519;
import pchat.crypto.verification;
import pchat.wm.layout;

using namespace pchat;

extern "C++" int main() {
  // 1. M273: SAS 7-Emoji & 4S Recovery Key Modal Model
  {
    wm::rich_canvas::sas_verification_modal_model modal;
    PCHAT_EXPECT(!modal.is_open());
    modal.open_sas("@bob:matrix.org", "BOBDEV42",
                   {"Dog", "Horse", "Rooster", "Octopus", "Rocket", "Lock", "Key"},
                   {1111u, 2222u, 3333u});
    PCHAT_EXPECT(modal.is_open());
    PCHAT_EXPECT(modal.phase() == wm::rich_canvas::sas_modal_phase::comparing);
    PCHAT_EXPECT(modal.emojis().size() == 7u);
    const std::string j1 = modal.serialize_json();
    PCHAT_EXPECT(j1.find("\"phase\":\"comparing\"") != std::string::npos);
    PCHAT_EXPECT(j1.find("\"BOBDEV42\"") != std::string::npos);
    PCHAT_EXPECT(modal.confirm_match());
    PCHAT_EXPECT(modal.phase() == wm::rich_canvas::sas_modal_phase::verified);
    modal.open_recovery_key("EsTR...");
    PCHAT_EXPECT(modal.tab() == wm::rich_canvas::sas_modal_tab::recovery_key);
    PCHAT_EXPECT(!modal.set_recovery_key_result(false, "Bad checksum"));
    PCHAT_EXPECT(modal.phase() == wm::rich_canvas::sas_modal_phase::recovery_error);
    PCHAT_EXPECT(modal.set_recovery_key_result(true, "Restored"));
    PCHAT_EXPECT(modal.phase() == wm::rich_canvas::sas_modal_phase::recovery_applied);
    modal.close();
    PCHAT_EXPECT(!modal.is_open());
  }

  // 2. M273: MatrixRTC Call Bar Model (auto SFrame epoch ratchet on participant leave)
  {
    wm::rich_canvas::rtc_call_bar_model bar;
    PCHAT_EXPECT(!bar.active());
    bar.join_call("!team:matrix.org", "call-1", 1u);
    PCHAT_EXPECT(bar.active());
    PCHAT_EXPECT(bar.sframe_epoch() == 1u);
    bar.add_participant({"@alice:matrix.org", "ALICEDEV", false, true});
    bar.add_participant({"@bob:matrix.org", "BOBDEV", true, false});
    PCHAT_EXPECT(bar.participants().size() == 3u);
    bar.toggle_mute();
    bar.toggle_camera();
    bar.toggle_screen_share();
    PCHAT_EXPECT(bar.muted() && bar.camera_on() && bar.screen_sharing());
    PCHAT_EXPECT(bar.compact_banner().find("SFrame #1") != std::string::npos);
    PCHAT_EXPECT(bar.compact_banner().find("Mic MUTED") != std::string::npos);
    PCHAT_EXPECT(bar.compact_banner().find("Screen ON") != std::string::npos);
    // Removing a participant MUST automatically advance SFrame epoch for forward secrecy.
    PCHAT_EXPECT(bar.remove_participant("@bob:matrix.org"));
    PCHAT_EXPECT(bar.sframe_epoch() == 2u);
    PCHAT_EXPECT(bar.ratchet_sframe_epoch() == 3u);
    const std::string bj = bar.serialize_json();
    PCHAT_EXPECT(bj.find("\"sframe_epoch\":3") != std::string::npos);
    bar.leave_call();
    PCHAT_EXPECT(!bar.active());
    PCHAT_EXPECT(bar.participants().empty());
  }

  // 3. M274: Matrix Login Modal Model (Password + OIDC PKCE + zero password serialization)
  {
    wm::rich_canvas::matrix_login_modal_model lm;
    lm.open("https://homeserver.example");
    PCHAT_EXPECT(lm.is_open());
    lm.set_credentials("@alice:homeserver.example", "SuperSecretPassphrase!42");
    const std::string j_edit = lm.serialize_json();
    PCHAT_EXPECT(j_edit.find("\"has_password\":true") != std::string::npos);
    PCHAT_EXPECT(j_edit.find("SuperSecretPassphrase!42") == std::string::npos);
    lm.mark_connected("@alice:homeserver.example", "PCHATDEV99", true);
    PCHAT_EXPECT(lm.password().empty());
    const std::string j_conn = lm.serialize_json();
    PCHAT_EXPECT(j_conn.find("\"phase\":\"connected\"") != std::string::npos);
    PCHAT_EXPECT(j_conn.find("\"sync_driver_running\":true") != std::string::npos);
    PCHAT_EXPECT(lm.apply_action("mode_oidc"));
    PCHAT_EXPECT(lm.mode() == wm::rich_canvas::login_auth_mode::oidc_pkce);
  }

  // 4. M274: Voyage Timeline Bubble Grouper & Per-Message E2EE Trust Shield Badges
  {
    std::vector<core::timeline_event> tl;
    core::timeline_event e1;
    e1.id = core::event_id{"$e1"};
    e1.sender = core::user_id{"@alice:hs"};
    e1.sender_display_name = "Alice";
    e1.body = "First message";
    e1.origin_server_ts = 1'000'000;
    e1.encrypted = true;
    e1.reactions.push_back({"+1", {core::user_id{"@bob:hs"}, core::user_id{"@carol:hs"}}, false});
    tl.push_back(e1);

    core::timeline_event e2 = e1;
    e2.id = core::event_id{"$e2"};
    e2.body = "Follow-up 30s later";
    e2.origin_server_ts = 1'030'000;
    e2.reactions.clear();
    e2.edit_history.push_back({core::event_id{"$e2_v1"}, "Follow-up typo", 1'029'000});
    tl.push_back(e2);

    core::timeline_event e3 = e1;
    e3.id = core::event_id{"$e3"};
    e3.body = "Much later message (10 min)";
    e3.origin_server_ts = 1'630'000;
    e3.reactions.clear();
    tl.push_back(e3);

    core::timeline_event e4;
    e4.id = core::event_id{"$e4"};
    e4.sender = core::user_id{"@mallory:hs"};
    e4.sender_display_name = "Mallory";
    e4.body = "Suspicious encrypted msg";
    e4.origin_server_ts = 1'635'000;
    e4.encrypted = true;
    tl.push_back(e4);

    core::timeline_event e5;
    e5.id = core::event_id{"$e5"};
    e5.sender = core::user_id{"@dave:hs"};
    e5.sender_display_name = "Dave";
    e5.body = "Unable to decrypt: waiting for room key";
    e5.origin_server_ts = 1'640'000;
    e5.encrypted = true;
    tl.push_back(e5);

    const std::set<std::string, std::less<>> verified{"@alice:hs"};
    const std::set<std::string, std::less<>> mismatched{"@mallory:hs"};
    const auto rows = wm::rich_canvas::build_grouped_timeline(tl, verified, mismatched);
    PCHAT_EXPECT(rows.size() == 5u);
    PCHAT_EXPECT(!rows[0].compact_continuation);
    PCHAT_EXPECT(rows[0].shield == wm::rich_canvas::message_trust_shield::verified);
    PCHAT_EXPECT(rows[0].shield_badge == "[Verified]");
    PCHAT_EXPECT(rows[0].reaction_pills.size() == 1u && rows[0].reaction_pills[0] == "+1 x2");
    PCHAT_EXPECT(rows[1].compact_continuation);
    PCHAT_EXPECT(rows[1].edited);
    PCHAT_EXPECT(!rows[2].compact_continuation);  // > 5 min gap breaks cluster
    PCHAT_EXPECT(rows[3].shield == wm::rich_canvas::message_trust_shield::key_mismatch);
    PCHAT_EXPECT(rows[3].shield_badge == "[!KeyMismatch]");
    PCHAT_EXPECT(rows[4].shield == wm::rich_canvas::message_trust_shield::recovering);
    PCHAT_EXPECT(rows[4].shield_badge == "[Recovering]");

    const std::string tj = wm::rich_canvas::serialize_grouped_timeline_json(rows);
    PCHAT_EXPECT(tj.find("\"compact_continuations\":1") != std::string::npos);
    PCHAT_EXPECT(tj.find("\"mismatch_count\":1") != std::string::npos);
  }

  // 5. Shared C ABI Verification across macOS, iOS, and Win32 shells
  {
    pchat_ios_engine_init();
    const std::string sas1 = pchat_ios_sas_modal_action("open_sas", "@bob:matrix.org");
    PCHAT_EXPECT(sas1.find("\"open\":true") != std::string::npos);
    PCHAT_EXPECT(sas1.find("\"phase\":\"comparing\"") != std::string::npos);

    // Real cryptographic Matrix 4S Base58 recovery key validation via C ABI!
    crypto::key32 raw_k{};
    for (std::size_t i = 0; i < 32u; ++i)
      raw_k[i] = static_cast<std::uint8_t>((i * 11u + 5u) & 0xFFu);
    const std::string valid_4s = crypto::e2ee::encode_matrix_recovery_key(raw_k);
    const std::string ok_4s = pchat_ios_sas_modal_action("apply_recovery_key", valid_4s.c_str());
    PCHAT_EXPECT(ok_4s.find("\"phase\":\"recovery_applied\"") != std::string::npos);
    const std::string bad_4s = pchat_ios_sas_modal_action("apply_recovery_key", "EsINVALIDKEY");
    PCHAT_EXPECT(bad_4s.find("\"phase\":\"recovery_error\"") != std::string::npos);

    const std::string rtc1 = pchat_ios_rtc_bar_action("join", "!sota:matrix.org");
    PCHAT_EXPECT(rtc1.find("\"active\":true") != std::string::npos);
    const std::string rtc2 = pchat_ios_rtc_bar_action("ratchet", "");
    PCHAT_EXPECT(rtc2.find("\"sframe_epoch\":2") != std::string::npos);
    const std::string rtc3 = pchat_ios_rtc_bar_action("leave", "");
    PCHAT_EXPECT(rtc3.find("\"active\":false") != std::string::npos);

    const std::string lm1 = pchat_ios_login_modal_action("open", "https://matrix.org");
    PCHAT_EXPECT(lm1.find("\"open\":true") != std::string::npos);
    (void)pchat_ios_login_modal_action("set_password", "DoNotLeakMe!");
    const std::string lm2 = pchat_ios_login_modal_json();
    PCHAT_EXPECT(lm2.find("\"has_password\":true") != std::string::npos);
    PCHAT_EXPECT(lm2.find("DoNotLeakMe!") == std::string::npos);

    const std::string grp = pchat_ios_timeline_grouped_json();
    PCHAT_EXPECT(grp.find("\"rows\":[") != std::string::npos);

    // Inspector Tab 6 ("Matrix SOTA & Live Native GUI")
    const std::string tab6 = pchat_ios_inspector_tab_text(6);
    PCHAT_EXPECT(tab6.find("MATRIX SOTA & LIVE NATIVE GUI") != std::string::npos);
    PCHAT_EXPECT(tab6.find("Live Sync Driver") != std::string::npos);
    PCHAT_EXPECT(tab6.find("MatrixRTC Call Bar") != std::string::npos);
  }

  return pchat::test::finish("m273_m274");
}
