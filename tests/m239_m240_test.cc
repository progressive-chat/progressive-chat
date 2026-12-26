// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 239 + Milestone 240 (128th Headless C++26 CTest Suite):
//   * M239: Reproducible Cross-Platform Release Packaging Manifest & SHA-256 Attestation
//           (`release_manifest_builder`: all 8 CI targets, real SHA-256 verification, tamper
//           rejection, GNU `SHA256SUMS` formatter, `/release-manifest [sha256sums]`, C ABI)
//   * M240: 64-Pillar Centennial 100-MSC & 120K+ LOC Release Readiness Gate v14
//           (`/release-gate v14 [json]`, `/release-report v14`, `/doctor`, C ABI)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m239_m240;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.wm.layout;
import pchat.wm.ecosystem;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // 1. M239: Reproducible Release Manifest & SHA-256 Attestation.
  {
    wm::ecosystem::release_manifest_builder mb;
    mb.set_release_tag("v0.9.0-beta");
    mb.set_git_commit("abc1234");
    mb.add_artifact("linux-x86_64", "progressive-chat-linux.tar.gz", "pure-cpp26-payload");
    PCHAT_EXPECT(mb.artifact_count() == 1u);
    PCHAT_EXPECT(mb.verify_artifact("progressive-chat-linux.tar.gz", "pure-cpp26-payload"));
    PCHAT_EXPECT(!mb.verify_artifact("progressive-chat-linux.tar.gz", "tampered-payload"));

    const std::string sums = mb.format_sha256sums();
    PCHAT_EXPECT(sums.find("  progressive-chat-linux.tar.gz\n") != std::string::npos);
    PCHAT_EXPECT(sums.size() >= 64u);

    // 8-target default skeleton covers Linux x64/arm64, Win64, macOS, iOS, Android arm64/armv7, Web.
    mb.add_default_8_target_skeleton();
    PCHAT_EXPECT(mb.artifact_count() == 8u);
    const std::string mj = mb.serialize_json();
    PCHAT_EXPECT(mj.find("\"schema\":\"pchat.release_manifest.v1\"") != std::string::npos);
    PCHAT_EXPECT(mj.find("\"target_count\":8") != std::string::npos);
    PCHAT_EXPECT(mj.find("\"zero_rust\":true") != std::string::npos);
    PCHAT_EXPECT(mj.find("\"zero_jvm_ui\":true") != std::string::npos);
    PCHAT_EXPECT(mj.find("ProgressiveChat-0.9.0-ios-arm64.ipa") != std::string::npos);
    PCHAT_EXPECT(mj.find("progressive-chat-0.9.0-android-arm64-v8a.apk") != std::string::npos);
  }

  // 2. M240: 64-Pillar Release Readiness Gate v14 + `/release-manifest` + `/release-report v14`.
  {
    core::chat_store chat;
    runtime::live_runtime rt;
    runtime::async_worker worker;
    wm::workspace_manager wmm;
    const core::room_id rid{"!m240:progressive.chat"};

    const auto man = runtime::handle_slash_command("/release-manifest", rid, chat, rt, worker, &wmm);
    PCHAT_EXPECT(man.handled && man.message.find("\"target_count\":8") != std::string::npos);
    PCHAT_EXPECT(man.message.find("\"matrix_mscs\":100") != std::string::npos);
    PCHAT_EXPECT(man.message.find("\"total_protocol_specs\":153") != std::string::npos);

    const auto sums_cmd =
        runtime::handle_slash_command("/release-manifest sha256sums", rid, chat, rt, worker, &wmm);
    PCHAT_EXPECT(sums_cmd.handled &&
                 sums_cmd.message.find("progressive-chat-0.9.0-web-wasm.tar.gz") !=
                     std::string::npos);

    const auto g14 = runtime::handle_slash_command("/release-gate v14", rid, chat, rt, worker, &wmm);
    PCHAT_EXPECT(g14.handled && g14.message.find("64/64 pillars READY") != std::string::npos);
    PCHAT_EXPECT(g14.message.find("Centennial-100-Matrix-MSCs:OK") != std::string::npos);
    PCHAT_EXPECT(g14.message.find("Ecosystem-IPC-v2-Browser-Radio:OK") != std::string::npos);
    PCHAT_EXPECT(g14.message.find("Release-Manifest-Gate14-120K-LOC:OK") != std::string::npos);

    const auto g14_json =
        runtime::handle_slash_command("/release-gate v14 json", rid, chat, rt, worker, &wmm);
    PCHAT_EXPECT(g14_json.handled &&
                 g14_json.message.find("\"milestone\":240") != std::string::npos);
    PCHAT_EXPECT(g14_json.message.find("\"gate_version\":14") != std::string::npos);
    PCHAT_EXPECT(g14_json.message.find("\"passed\":64") != std::string::npos);
    PCHAT_EXPECT(g14_json.message.find("\"total\":64") != std::string::npos);
    PCHAT_EXPECT(g14_json.message.find("\"ctest_suites\":128") != std::string::npos);
    PCHAT_EXPECT(g14_json.message.find("\"matrix_mscs\":100") != std::string::npos);
    PCHAT_EXPECT(g14_json.message.find("\"total_protocol_specs\":153") != std::string::npos);
    PCHAT_EXPECT(g14_json.message.find("\"verdict\":\"READY\"") != std::string::npos);

    const std::string doc = rt.run_doctor_diagnostics(chat, &wmm);
    PCHAT_EXPECT(doc.find("\"msc_v4_total_implemented\":100") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"parity_v3_total_protocol_specs\":153") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"release_gate_v14_passed\":64") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"release_gate_v14_total\":64") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"release_gate_v14_verdict\":\"READY\"") != std::string::npos);

    const std::string md = rt.format_release_report_v14_markdown(chat, &wmm);
    PCHAT_EXPECT(md.find("Milestone 240 Centennial 100-MSC & 120K+ LOC") != std::string::npos);
    PCHAT_EXPECT(md.find("## Reproducible 8-Target SHA256SUMS") != std::string::npos);
  }

  // 3. Shared C ABI (`pchat_ios_release_manifest_json` + `pchat_ios_release_gate_v14_json`).
  {
    pchat_ios_engine_init();
    const std::string mj = pchat_ios_release_manifest_json();
    PCHAT_EXPECT(mj.find("\"schema\":\"pchat.release_manifest.v1\"") != std::string::npos);
    PCHAT_EXPECT(mj.find("\"target_count\":8") != std::string::npos);
    const std::string gj = pchat_ios_release_gate_v14_json();
    PCHAT_EXPECT(gj.find("\"gate_version\":14") != std::string::npos);
    PCHAT_EXPECT(gj.find("\"passed\":64") != std::string::npos);
    PCHAT_EXPECT(gj.find("\"verdict\":\"READY\"") != std::string::npos);
  }

  return pchat::test::finish("m239_m240");
}
