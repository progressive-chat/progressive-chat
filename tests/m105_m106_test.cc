// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 105 + Milestone 106 (61st Headless C++26 CTest Suite):
//   * M105: Matrix Room Security Templates (`/room-template save|list|apply|delete` + Vault v4),
//           Draupnir/Mjolnir Batch Moderation Sweep (`/mod-sweep [dry-run|apply]`), and
//           Spec 11.12.1.2 Megolm Outbound Key Rotation Policy (`/e2ee rotation` + Vault v4)
//   * M106: Unified Agent Execution Profiles (`/profile-agent save|use|list|delete` + Vault v4),
//           Multi-File Word-Bounded Dry-Run Refactor Preview (`/refactor-preview <old> <new>`),
//           `/doctor`, `/` autocomplete, and Native C ABI (`pchat_ios_agent_profiles_json`,
//           `pchat_ios_room_templates_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m105_m106;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.store.vault;
import pchat.agent.harness;
import pchat.agent.executor;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  const std::filesystem::path tmp_ws =
      std::filesystem::temp_directory_path() / "pchat_m105_m106_ws";
  std::error_code ec;
  std::filesystem::remove_all(tmp_ws, ec);
  std::filesystem::create_directories(tmp_ws / "src", ec);
  {
    std::ofstream f(tmp_ws / "src" / "a.cc", std::ios::binary);
    f << "struct LegacyNode {};\nstruct LegacyNodeExtra {};\nLegacyNode make_node();\n";
  }
  {
    std::ofstream f(tmp_ws / "src" / "b.cc", std::ios::binary);
    f << "LegacyNode build() { return LegacyNode{}; }\n";
  }

  core::chat_store store;
  const core::room_id rid{"!ops105:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.name = "Ops Security";
    rs.join_rule = "public";
    rs.history_visibility = "world_readable";
    rs.guest_access = "can_join";
    rs.encryption = core::encryption_state::none;
    rs.members["@alice:progressive.chat"] = "Alice";
    rs.members["@spammer:good.org"] = "Spammer";
    rs.members["@troll:evil.net"] = "Troll";
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }

  runtime::runtime_state rt;
  rt.executor.set_workspace(tmp_ws);
  runtime::live_worker worker;

  // 1. M105: Matrix Room Security Templates (/room-template)
  const auto rt_save = runtime::handle_slash_command(
      "/room-template save sec-ops join=knock vis=invited guest=forbidden e2ee=on retention=30",
      rid, store, rt, worker);
  PCHAT_EXPECT(rt_save.handled &&
               rt_save.message.find("Saved room template 'sec-ops'") != std::string::npos &&
               rt_save.message.find("retention=30d") != std::string::npos);

  const auto rt_list = runtime::handle_slash_command("/room-template list", rid, store, rt, worker);
  PCHAT_EXPECT(rt_list.handled &&
               rt_list.message.find("sec-ops (join=knock, vis=invited, e2ee=on, ret=30d)") !=
                   std::string::npos);

  const auto rt_apply =
      runtime::handle_slash_command("/room-template apply sec-ops", rid, store, rt, worker);
  PCHAT_EXPECT(rt_apply.handled &&
               rt_apply.message.find("Applied room template 'sec-ops' to 'Ops Security'") !=
                   std::string::npos);
  if (const auto *rs = store.find_room(rid.value)) {
    PCHAT_EXPECT(rs->join_rule == "knock");
    PCHAT_EXPECT(rs->history_visibility == "invited");
    PCHAT_EXPECT(rs->guest_access == "forbidden");
    PCHAT_EXPECT(rs->encryption != core::encryption_state::none);
  }

  // 2. M105: Draupnir/Mjolnir Batch Moderation Sweep (/mod-sweep)
  (void)runtime::handle_slash_command("/policy add user @spam* Spam account", rid, store, rt, worker);
  (void)runtime::handle_slash_command("/policy add server evil.net Bad server", rid, store, rt, worker);

  const auto sw_dry = runtime::handle_slash_command("/mod-sweep", rid, store, rt, worker);
  PCHAT_EXPECT(sw_dry.handled &&
               sw_dry.message.find("Moderation Sweep [dry-run]: 2 violation(s) across 3 member(s):") !=
                   std::string::npos);
  PCHAT_EXPECT(sw_dry.message.find("@spammer:good.org") != std::string::npos &&
               sw_dry.message.find("@troll:evil.net") != std::string::npos);
  PCHAT_EXPECT(store.find_room(rid.value)->members.size() == 3u);

  const auto sw_app = runtime::handle_slash_command("/mod-sweep apply", rid, store, rt, worker);
  PCHAT_EXPECT(sw_app.handled &&
               sw_app.message.find("Moderation Sweep [apply]: banned 2 member(s) (3 scanned):") !=
                   std::string::npos);
  PCHAT_EXPECT(store.find_room(rid.value)->members.size() == 1u);
  PCHAT_EXPECT(store.find_room(rid.value)->members.contains("@alice:progressive.chat"));
  PCHAT_EXPECT(store.find_room(rid.value)->banned_users.size() == 2u);

  const auto sw_clean = runtime::handle_slash_command("/mod-sweep", rid, store, rt, worker);
  PCHAT_EXPECT(sw_clean.handled &&
               sw_clean.message.find("0 violations across 1 member(s)") != std::string::npos);

  // 3. M105: Spec 11.12.1.2 Megolm Rotation Policy (/e2ee rotation)
  const auto rot_def = runtime::handle_slash_command("/e2ee rotation", rid, store, rt, worker);
  PCHAT_EXPECT(rot_def.handled &&
               rot_def.message.find("max_msgs=100, max_days=7 (period_ms=604800000)") !=
                   std::string::npos);
  const auto rot_bad =
      runtime::handle_slash_command("/e2ee rotation set 0 7", rid, store, rt, worker);
  PCHAT_EXPECT(rot_bad.handled &&
               rot_bad.message.find("Invalid rotation bounds") != std::string::npos);
  const auto rot_set =
      runtime::handle_slash_command("/e2ee rotation set 50 3", rid, store, rt, worker);
  PCHAT_EXPECT(rot_set.handled &&
               rot_set.message.find("max_msgs=50, max_days=3 (period_ms=259200000)") !=
                   std::string::npos);
  PCHAT_EXPECT(rt.megolm_rotation.should_rotate(50, 0));
  PCHAT_EXPECT(!rt.megolm_rotation.should_rotate(49, 1000));
  PCHAT_EXPECT(rt.megolm_rotation.should_rotate(1, 259'200'000LL));

  // 4. M106: Unified Agent Execution Profiles (/profile-agent) + PCV1 Vault v4 Persistence
  (void)runtime::handle_slash_command("/harness codex", rid, store, rt, worker);
  (void)runtime::handle_slash_command("/mode plan", rid, store, rt, worker);
  (void)runtime::handle_slash_command("/route manual", rid, store, rt, worker);
  (void)runtime::handle_slash_command("/compact-policy threshold 65", rid, store, rt, worker);
  (void)runtime::handle_slash_command("/system Strict C++26 audit", rid, store, rt, worker);

  const auto pa_save =
      runtime::handle_slash_command("/profile-agent save reviewer", rid, store, rt, worker);
  PCHAT_EXPECT(pa_save.handled &&
               pa_save.message.find("Saved agent execution profile 'reviewer'") !=
                   std::string::npos);

  (void)runtime::handle_slash_command("/harness antigravity", rid, store, rt, worker);
  (void)runtime::handle_slash_command("/mode build", rid, store, rt, worker);
  (void)runtime::handle_slash_command("/route auto", rid, store, rt, worker);
  (void)runtime::handle_slash_command("/compact-policy threshold 85", rid, store, rt, worker);
  (void)runtime::handle_slash_command("/system Default", rid, store, rt, worker);

  const auto pa_use =
      runtime::handle_slash_command("/profile-agent use reviewer", rid, store, rt, worker);
  PCHAT_EXPECT(pa_use.handled &&
               pa_use.message.find("Activated agent profile 'reviewer' (harness=Codex, mode=plan, strategy=manual, compact=65%)") !=
                   std::string::npos);
  PCHAT_EXPECT(rt.agent_cfg.profile == agent::harness_profile::codex);
  PCHAT_EXPECT(rt.agent_cfg.mode == agent::agent_mode::plan);
  PCHAT_EXPECT(rt.model_routing.strategy == "manual");
  PCHAT_EXPECT(rt.compaction_policy.trigger_pct == 65u);
  PCHAT_EXPECT(rt.custom_system_prompt == "Strict C++26 audit");

  const std::filesystem::path tmp_vault =
      std::filesystem::temp_directory_path() / "pchat_m105_m106_vault.pcv1";
  std::filesystem::remove(tmp_vault, ec);
  const auto snap_out = rt.capture_snapshot(nullptr, &store);
  PCHAT_EXPECT(store::save_encrypted_vault_file(tmp_vault, snap_out, "m106-pass"));
  const auto snap_in = store::load_encrypted_vault_file(tmp_vault, "m106-pass");
  PCHAT_EXPECT(snap_in.has_value());
  runtime::runtime_state rt_restored;
  rt_restored.apply_snapshot(*snap_in, nullptr, &store);
  PCHAT_EXPECT(rt_restored.room_templates.size() == 1u);
  PCHAT_EXPECT(rt_restored.megolm_rotation.max_messages == 50u &&
               rt_restored.megolm_rotation.max_days == 3u);
  PCHAT_EXPECT(rt_restored.agent_profiles.size() == 1u &&
               rt_restored.agent_profiles.find("reviewer") != nullptr);
  std::filesystem::remove(tmp_vault, ec);

  // 5. M106: Multi-File Word-Bounded Dry-Run Refactor Preview (/refactor-preview)
  const auto rf_same =
      runtime::handle_slash_command("/refactor-preview LegacyNode LegacyNode", rid, store, rt, worker);
  PCHAT_EXPECT(rf_same.handled &&
               rf_same.message.find("identical") != std::string::npos);

  const auto rf_ok =
      runtime::handle_slash_command("/refactor-preview LegacyNode ModernNode", rid, store, rt, worker);
  PCHAT_EXPECT(rf_ok.handled &&
               rf_ok.message.find("Refactor Preview [dry-run, 0 files written]: 'LegacyNode' -> 'ModernNode' | files=2, occurrences=4") !=
                   std::string::npos);
  PCHAT_EXPECT(rf_ok.message.find("src/a.cc(2), src/b.cc(2)") != std::string::npos);
  PCHAT_EXPECT(rf_ok.message.find("+ struct ModernNode {};") != std::string::npos);
  // Verify zero disk mutation.
  {
    std::ifstream ifs(tmp_ws / "src" / "a.cc", std::ios::binary);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    PCHAT_EXPECT(oss.str().find("LegacyNode") != std::string::npos &&
                 oss.str().find("ModernNode") == std::string::npos);
  }

  // 6. M106: /doctor telemetry, `/` autocomplete & Native C ABI
  const std::string doc = rt.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc.find("\"room_templates\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"megolm_max_msgs\":50") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"megolm_max_days\":3") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"agent_profiles\":1") != std::string::npos);

  const auto ac_rt = core::autocomplete::complete_composer_input("/room-t", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_rt.items.empty() && ac_rt.items.front().insert_text == "/room-template");
  const auto ac_ms = core::autocomplete::complete_composer_input("/mod-s", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_ms.items.empty() && ac_ms.items.front().insert_text == "/mod-sweep");
  const auto ac_pa = core::autocomplete::complete_composer_input("/profile-a", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_pa.items.empty() && ac_pa.items.front().insert_text == "/profile-agent");
  const auto ac_rf = core::autocomplete::complete_composer_input("/refactor-p", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_rf.items.empty() && ac_rf.items.front().insert_text == "/refactor-preview");

  pchat_ios_engine_init();
  PCHAT_EXPECT(std::string(pchat_ios_agent_profiles_json()) == "[]");
  pchat_ios_submit_input("/profile-agent save ios-prof");
  PCHAT_EXPECT(std::string(pchat_ios_agent_profiles_json()).find("\"ios-prof\"") !=
               std::string::npos);

  PCHAT_EXPECT(std::string(pchat_ios_room_templates_json()) == "[]");
  pchat_ios_submit_input("/room-template save ios-tpl join=invite");
  PCHAT_EXPECT(std::string(pchat_ios_room_templates_json()).find("\"ios-tpl\"") !=
               std::string::npos);

  worker.stop();
  std::filesystem::remove_all(tmp_ws, ec);
  return pchat::test::finish("m105_m106");
}
