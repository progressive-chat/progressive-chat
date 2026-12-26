// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 277 + Milestone 278 (147th Headless C++26 CTest Suite):
//   * M277: Native macOS AppKit & iOS UIKit 7-Tab Workspace Inspector +
//           Matrix SOTA Controls (SAS/4S Recovery, Room Shield, RTC Call Bar, Login)
//   * M278: Native Windows Win32 7-Tab Inspector & Live SOTA Shortcuts C ABI Parity
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m277_m278;

import std;
import pchat.crypto.curve25519;
import pchat.crypto.verification;

using namespace pchat;

extern "C++" int main() {
  pchat_ios_engine_init();

  // 1. All 7 Workspace Inspector tabs shared across macOS, iOS, and Win32.
  for (int tab = 0; tab < 7; ++tab) {
    const std::string body = pchat_ios_inspector_tab_text(tab);
    PCHAT_EXPECT(!body.empty());
  }
  const std::string tab6 = pchat_ios_inspector_tab_text(6);
  PCHAT_EXPECT(tab6.find("MATRIX SOTA & LIVE NATIVE GUI") != std::string::npos);
  PCHAT_EXPECT(tab6.find("Live Sync Driver") != std::string::npos);
  PCHAT_EXPECT(tab6.find("Space Hierarchy") != std::string::npos);
  PCHAT_EXPECT(tab6.find("Dehydrated & MLS-Matrix") != std::string::npos);
  PCHAT_EXPECT(tab6.find("SAS / 4S Recovery Modal") != std::string::npos);
  PCHAT_EXPECT(tab6.find("Matrix Login Modal") != std::string::npos);

  // 2. macOS / iOS / Win32 Matrix SOTA Sheet C ABI flow: Room Settings + RTC Call + Thread.
  const std::string rs0 = pchat_ios_room_settings_json("!prog:matrix");
  PCHAT_EXPECT(rs0.find("\"room_id\":\"!prog:matrix\"") != std::string::npos);
  const std::string rs1 = pchat_ios_room_settings_action("toggle_enc_state", "");
  PCHAT_EXPECT(rs1.find("\"msc3414_encrypted_state\":true") != std::string::npos);
  const std::string rs2 = pchat_ios_room_settings_action("cycle_join_rule", "");
  PCHAT_EXPECT(rs2.find("\"join_rule\":\"knock\"") != std::string::npos);

  const std::string rtc0 = pchat_ios_rtc_bar_action("join", "!prog:matrix");
  PCHAT_EXPECT(rtc0.find("\"active\":true") != std::string::npos);
  PCHAT_EXPECT(rtc0.find("\"sframe_epoch\":1") != std::string::npos);
  const std::string rtc1 = pchat_ios_rtc_bar_action("ratchet", "");
  PCHAT_EXPECT(rtc1.find("\"sframe_epoch\":2") != std::string::npos);
  const std::string rtc_eng = pchat_ios_rtc_call_status_json();
  PCHAT_EXPECT(rtc_eng.find("\"in_call\":true") != std::string::npos);
  PCHAT_EXPECT(rtc_eng.find("\"sframe_epoch\":1") != std::string::npos);
  const std::string rtc2 = pchat_ios_rtc_bar_action("leave", "");
  PCHAT_EXPECT(rtc2.find("\"active\":false") != std::string::npos);

  // 3. SAS 7-Emoji + 4S Base58 Recovery Key modal C ABI roundtrip.
  const std::string sas0 = pchat_ios_sas_modal_action("open_sas", "@alice:matrix.org");
  PCHAT_EXPECT(sas0.find("\"phase\":\"comparing\"") != std::string::npos);
  const std::string sas1 = pchat_ios_sas_modal_action("confirm_match", "");
  PCHAT_EXPECT(sas1.find("\"phase\":\"verified\"") != std::string::npos);

  crypto::key32 rk{};
  for (std::size_t i = 0; i < 32u; ++i)
    rk[i] = static_cast<std::uint8_t>((i * 23u + 13u) & 0xFFu);
  const std::string valid_key = crypto::e2ee::encode_matrix_recovery_key(rk);
  const std::string rk_ok = pchat_ios_sas_modal_action("apply_recovery_key", valid_key.c_str());
  PCHAT_EXPECT(rk_ok.find("\"phase\":\"recovery_applied\"") != std::string::npos);

  // 4. Native Login Modal C ABI (Password & OIDC PKCE modes, password never echoed).
  (void)pchat_ios_login_modal_action("open", "https://matrix.example");
  (void)pchat_ios_login_modal_action("mode_oidc", "");
  const std::string lm_oidc = pchat_ios_login_modal_json();
  PCHAT_EXPECT(lm_oidc.find("\"mode\":\"oidc_pkce\"") != std::string::npos);
  (void)pchat_ios_login_modal_action("mode_password", "");
  (void)pchat_ios_login_modal_action("set_username", "@dev:matrix.example");
  (void)pchat_ios_login_modal_action("set_password", "SecretNativePass99!");
  const std::string lm_pw = pchat_ios_login_modal_json();
  PCHAT_EXPECT(lm_pw.find("\"has_password\":true") != std::string::npos);
  PCHAT_EXPECT(lm_pw.find("SecretNativePass99!") == std::string::npos);

  // 5. Grouped timeline with E2EE Trust Shield badges & Thread Drawer C ABI.
  const std::string td = pchat_ios_open_thread("!prog:matrix", "$root");
  PCHAT_EXPECT(td.find("\"open\":true") != std::string::npos);
  const std::string grp = pchat_ios_timeline_grouped_json();
  PCHAT_EXPECT(grp.find("\"shield_badge\"") != std::string::npos);

  return pchat::test::finish("m277_m278");
}
