// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 217 + Milestone 218 (117th Headless C++26 CTest Suite):
//   * M217: Live UI v6 Multi-Shell Parity across iOS/iPadOS 15+ (`ios/ios_app.m`),
//           macOS 14+ (`macos/macos_app.m`), and Win32 (`win32/win32_app.cc`) —
//           E2EE Attachment Staging Tray (`+` / Cmd+U / Ctrl+U), Real-Time Secret-Leak
//           Draft Linter, Nested MSC1772 Space Tree & MatrixRTC Simulcast Q/H/F (Cmd+G / Ctrl+G)
//   * M218: End-to-End Shared C ABI Live UI v6 Parity & Gate v11 Contract Verification
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m217_m218;

import std;

extern "C++" int main() {
  pchat_ios_engine_init();

  // 1. E2EE Attachment Staging Tray round-trip (used by iOS/macOS/Win32 `+` / Cmd+U / Ctrl+U).
  pchat_ios_clear_attachments();
  PCHAT_EXPECT(pchat_ios_stage_attachment("photo_ios.png", 64000u, 1) == 1);
  PCHAT_EXPECT(pchat_ios_stage_attachment("voice_macos.ogg", 21000u, 1) == 1);
  const std::string tray = pchat_ios_attachment_tray_json();
  PCHAT_EXPECT(tray.find("\"count\":2") != std::string::npos);
  PCHAT_EXPECT(tray.find("\"photo_ios.png\"") != std::string::npos);
  PCHAT_EXPECT(tray.find("\"audio/ogg\"") != std::string::npos);
  pchat_ios_clear_attachments();
  PCHAT_EXPECT(std::string(pchat_ios_attachment_tray_json()).find("\"count\":0") !=
               std::string::npos);

  // 2. Real-Time Markdown & Secret-Leak Linter (iOS autocomplete chip & Win32 send guard).
  const std::string safe_md = pchat_ios_markdown_preview_json("See `src/wm/layout.cc` and $$E=mc^2$$");
  PCHAT_EXPECT(safe_md.find("\"has_code\":true") != std::string::npos);
  PCHAT_EXPECT(safe_md.find("\"has_math\":true") != std::string::npos);
  PCHAT_EXPECT(safe_md.find("\"secret_warning\":false") != std::string::npos);

  const std::string leak_md = pchat_ios_markdown_preview_json("ghp_1234567890abcdef");
  PCHAT_EXPECT(leak_md.find("\"secret_warning\":true") != std::string::npos);
  PCHAT_EXPECT(leak_md.find("[!SECRET]") != std::string::npos);

  // 3. Nested MSC1772 Space Tree + MatrixRTC Simulcast Q/H/F Call Grid (Cmd+G / Ctrl+G).
  const std::string sp = pchat_ios_space_tree_json();
  PCHAT_EXPECT(sp.find("\"total_spaces\":") != std::string::npos);
  PCHAT_EXPECT(pchat_ios_call_set_simulcast("f") == 1);
  const std::string cg = pchat_ios_call_grid_json();
  PCHAT_EXPECT(cg.find("\"simulcast_layer\":\"f\"") != std::string::npos);
  PCHAT_EXPECT(cg.find("\"simulcast_label\":\"F 720p\"") != std::string::npos);

  // 4. 6-Index Command Palette v2 & 52-Pillar Gate v11 C ABI contract.
  const std::string qs = pchat_ios_quick_switch_json("ide");
  PCHAT_EXPECT(qs.find("\"v2_indexes\":6") != std::string::npos);
  PCHAT_EXPECT(qs.find("\"preset:ide\"") != std::string::npos);

  const std::string g11 = pchat_ios_release_gate_v11_json();
  PCHAT_EXPECT(g11.find("\"passed\":52") != std::string::npos);
  PCHAT_EXPECT(g11.find("\"verdict\":\"READY\"") != std::string::npos);

  return pchat::test::finish("m217_m218");
}
