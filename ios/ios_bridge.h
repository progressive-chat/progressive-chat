// SPDX-License-Identifier: AGPL-3.0-only
// C ABI bridge for iOS/iPadOS 15+ connecting pure Objective-C UIKit/AVFoundation
// host code to the pure C++26 Progressive Chat modules (zero Apple libc++ ABI mixing).
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct pchat_safe_area {
  float top;
  float bottom;
  float left;
  float right;
} pchat_safe_area;

typedef struct pchat_ios_palette {
  uint32_t canvas;
  uint32_t toolbar;
  uint32_t sidebar;
  uint32_t surface_raised;
  uint32_t accent;
  uint32_t text_primary;
  uint32_t text_secondary;
  uint32_t thought_green;
} pchat_ios_palette;

// Objective-C platform primitives (implemented in ios/ios_bridge.m).
pchat_safe_area pchat_ios_safe_area(void);
void pchat_ios_haptic_light(void);
void pchat_ios_audio_play_url(const char *url, float volume);
void pchat_ios_audio_stop(void);
void pchat_ios_audio_set_volume(float volume);

// Pure C++26 core & live workspace facade (implemented in ios/ios_core_probe.cc).
void pchat_ios_engine_init(void);
const char *pchat_ios_core_version(void);
const char *pchat_ios_run_e2ee_diagnostics(void);
const char *pchat_ios_status_banner(void);
pchat_ios_palette pchat_ios_current_palette(void);
void pchat_ios_cycle_theme(void);
void pchat_ios_cycle_accent(void);

size_t pchat_ios_room_count(void);
const char *pchat_ios_room_label(size_t idx);
size_t pchat_ios_active_room_index(void);
void pchat_ios_select_room(size_t idx);
const char *pchat_ios_active_timeline_text(void);
void pchat_ios_submit_input(const char *text);
int pchat_ios_poll_worker(void);
const char *pchat_ios_cycle_proxy(void);
const char *pchat_ios_run_sas_step(int confirm_match);
const char *pchat_ios_init_agents_workspace(void);
const char *pchat_ios_accounts_summary(void);
const char *pchat_ios_accounts_json(void);
int pchat_ios_select_account(const char *alias);
const char *pchat_ios_active_account_label(void);
const char *pchat_ios_search_timeline_json(const char *query);
const char *pchat_ios_export_active_room(int as_text);
const char *pchat_ios_typing_summary(void);
const char *pchat_ios_notifications_summary(void);
int pchat_ios_save_session(const char *path, const char *passphrase);
int pchat_ios_restore_session(const char *path, const char *passphrase);
const char *pchat_ios_threads_json(void);
const char *pchat_ios_outbox_summary(void);
const char *pchat_ios_browser_reader_markdown(void);
const char *pchat_ios_invites_json(void);
const char *pchat_ios_spaces_json(void);
int pchat_ios_accept_invite(const char *room_id);
int pchat_ios_reject_invite(const char *room_id);
const char *pchat_ios_pinned_events_json(void);
const char *pchat_ios_autocomplete_json(const char *partial_input);
const char *pchat_ios_folders_json(void);
int pchat_ios_select_folder(const char *folder_name);
const char *pchat_ios_doctor_json(void);
const char *pchat_ios_presence_summary(void);
const char *pchat_ios_usage_summary(void);
const char *pchat_ios_devices_json(void);
const char *pchat_ios_presets_json(void);
const char *pchat_ios_budget_status(void);
const char *pchat_ios_room_info_json(void);
const char *pchat_ios_templates_json(void);
const char *pchat_ios_workspace_plan_json(void);
const char *pchat_ios_workflows_json(void);
const char *pchat_ios_wm_presets_json(void);
const char *pchat_ios_memory_json(void);
const char *pchat_ios_dms_json(void);
const char *pchat_ios_subagents_json(void);
const char *pchat_ios_worktree_diff_text(void);
const char *pchat_ios_skills_hooks_json(void);
const char *pchat_ios_quick_switch(const char *query);
const char *pchat_ios_media_summary(void);
const char *pchat_ios_edit_history_json(void);
int pchat_ios_export_megolm_keys(const char *rel_path, const char *passphrase);
const char *pchat_ios_shortcuts_summary(void);
const char *pchat_ios_snapshots_json(void);
const char *pchat_ios_create_snapshot(const char *label);
const char *pchat_ios_rewind_snapshot(const char *snapshot_id);
const char *pchat_ios_checkpoints_snippets_json(void);
const char *pchat_ios_set_room_filter(const char *expr);
const char *pchat_ios_switch_account(const char *alias);
const char *pchat_ios_lsp_mcp_summary(void);
const char *pchat_ios_jump_next_unread(void);
const char *pchat_ios_set_agent_mode(const char *mode);
const char *pchat_ios_agent_mode(void);
const char *pchat_ios_provider_health_json(void);
const char *pchat_ios_reload_project_rules(void);
const char *pchat_ios_privacy_media_json(void);
const char *pchat_ios_cycle_read_mode(void);
const char *pchat_ios_security_posture_json(void);
const char *pchat_ios_routing_cost_json(void);
const char *pchat_ios_cycle_routing_strategy(void);
const char *pchat_ios_tasks_json(void);
const char *pchat_ios_add_task(const char *title);
const char *pchat_ios_toggle_task(unsigned int task_id);
const char *pchat_ios_index_retention_json(void);
const char *pchat_ios_rebuild_code_index(void);
const char *pchat_ios_e2ee_audit_json(void);
const char *pchat_ios_compact_policy_json(void);
const char *pchat_ios_verify_all_json(void);
const char *pchat_ios_relays_json(void);
const char *pchat_ios_tool_stats_json(void);
const char *pchat_ios_playbooks_json(void);
const char *pchat_ios_workspace_health_json(void);
const char *pchat_ios_inbox_json(void);
const char *pchat_ios_agent_profiles_json(void);
const char *pchat_ios_room_templates_json(void);
const char *pchat_ios_bridge_health_json(void);
const char *pchat_ios_patch_history_json(void);
const char *pchat_ios_mls_status_json(void);
const char *pchat_ios_security_fuzz_json(void);
const char *pchat_ios_quick_switch_json(const char *query);
const char *pchat_ios_canvas_status_json(void);
const char *pchat_ios_ipc_status_json(void);
const char *pchat_ios_agent_browse_status_json(void);
const char *pchat_ios_hitl_pending_json(void);
const char *pchat_ios_hitl_decide(int action);
const char *pchat_ios_wal_status_json(void);
const char *pchat_ios_inspector_tab_text(int tab_index);
const char *pchat_ios_call_signaling_json(void);
const char *pchat_ios_media_plane_json(void);
const char *pchat_ios_term_mux_json(void);
const char *pchat_ios_release_gate_json(void);
const char *pchat_ios_omemo2_status_json(void);
const char *pchat_ios_sliding_sync_json(void);
const char *pchat_ios_dag_status_json(void);
const char *pchat_ios_shadow_review_json(void);
const char *pchat_ios_ecosystem_broker_json(void);
const char *pchat_ios_structured_timeline_json(void);
const char *pchat_ios_rich_timeline_text(void);
const char *pchat_ios_vt100_screen_text(void);
const char *pchat_ios_push_outbox_json(void);
const char *pchat_ios_chaos_report_json(void);
const char *pchat_ios_release_gate_v2_json(void);
const char *pchat_ios_hydra_profiles_json(void);
const char *pchat_ios_matrix_e2ee_v2_json(void);
const char *pchat_ios_sticky_threads_json(void);
const char *pchat_ios_safety_beacons_json(void);
const char *pchat_ios_widgets_mod_json(void);
const char *pchat_ios_msc_matrix_json(void);
const char *pchat_ios_release_gate_v3_json(void);
const char *pchat_ios_msc80_catalog_json(void);
const char *pchat_ios_irc_v3_json(void);
const char *pchat_ios_xmpp_parity_json(void);
const char *pchat_ios_audio_io_json(void);
const char *pchat_ios_rich_ui_v2_json(void);
const char *pchat_ios_parity_matrix_json(void);
const char *pchat_ios_release_gate_v4_json(void);
const char *pchat_ios_sync_sched_json(void);
const char *pchat_ios_pq_e2ee_json(void);
const char *pchat_ios_webrtc_data_json(void);
const char *pchat_ios_storage_bm25_json(void);
const char *pchat_ios_svl_codegraph_json(void);
const char *pchat_ios_a11y_keymap_json(void);
const char *pchat_ios_release_gate_v5_json(void);
const char *pchat_ios_pq_sig_json(void);
const char *pchat_ios_bridge_stateres_json(void);
const char *pchat_ios_crdt_sync_json(void);
const char *pchat_ios_memgraph_replay_json(void);
const char *pchat_ios_ecosystem_v2_json(void);
const char *pchat_ios_release_gate_v6_json(void);
const char *pchat_ios_pq_ratchet_json(void);
const char *pchat_ios_release_gate_v7_json(void);
const char *pchat_ios_release_gate_v8_json(void);
const char *pchat_ios_release_gate_v9_json(void);
const char *pchat_ios_release_gate_v10_json(void);
const char *pchat_ios_release_gate_v11_json(void);
const char *pchat_ios_release_gate_v12_json(void);
const char *pchat_ios_release_gate_v13_json(void);
const char *pchat_ios_release_gate_v14_json(void);
const char *pchat_ios_release_gate_v15_json(void);
const char *pchat_ios_release_gate_v16_json(void);
const char *pchat_ios_release_gate_v17_json(void);
const char *pchat_ios_release_gate_v18_json(void);
const char *pchat_ios_release_gate_v19_json(void);
const char *pchat_ios_release_gate_v20_json(void);
const char *pchat_ios_release_gate_v21_json(void);
const char *pchat_ios_release_gate_v22_json(void);
const char *pchat_ios_release_gate_v23_json(void);
const char *pchat_ios_release_gate_v24_json(void);
const char *pchat_ios_release_gate_v25_json(void);
const char *pchat_ios_release_gate_v26_json(void);
const char *pchat_ios_release_gate_v27_json(void);
const char *pchat_ios_release_gate_v28_json(void);
// M358: 10/10 UX Polish Wave 11 Gate v29 (124 pillars, 187 CTests).
const char *pchat_ios_release_gate_v29_json(void);
const char *pchat_ios_release_manifest_json(void);
const char *pchat_ios_dissector_media_json(void);
const char *pchat_ios_import_playlist_json(void);

// Live UI v3 interactive controls shared across iOS/iPadOS, macOS, and Win32 shells (M191-M194).
const char *pchat_ios_eq_cycle_preset(void);
const char *pchat_ios_eq_preset_name(void);
int pchat_ios_adblock_toggle(void);
const char *pchat_ios_adblock_summary(void);
const char *pchat_ios_keymap_cycle(void);
const char *pchat_ios_keymap_label(void);
int pchat_ios_voice_record_toggle(void);
const char *pchat_ios_pq_run_self_test(void);
const char *pchat_ios_autocomplete_candidates_json(const char *prefix);
const char *pchat_ios_spectrum_16_json(void);
void pchat_ios_begin_reply(const char *event_id, const char *sender, const char *preview);
void pchat_ios_cancel_composer_context(void);
const char *pchat_ios_composer_context_json(void);
const char *pchat_ios_timeline_scroll(int delta_up);
const char *pchat_ios_emoji_picker_json(const char *category, const char *query);
const char *pchat_ios_pick_emoji(const char *shortcode);
const char *pchat_ios_workspace_files_json(const char *filter);
const char *pchat_ios_cycle_agent_mode(void);
const char *pchat_ios_room_roster_json(const char *filter);
int pchat_ios_stage_attachment(const char *filename, uint64_t size_bytes, int encrypt_e2ee);
void pchat_ios_clear_attachments(void);
const char *pchat_ios_attachment_tray_json(void);
const char *pchat_ios_markdown_preview_json(const char *draft);
const char *pchat_ios_preview_workspace_file(const char *rel_path);
const char *pchat_ios_space_tree_json(void);
const char *pchat_ios_call_grid_json(void);
int pchat_ios_call_set_simulcast(const char *layer);
int pchat_ios_open_media_lightbox(const char *event_id);
const char *pchat_ios_lightbox_action(const char *action);
const char *pchat_ios_media_lightbox_json(void);
const char *pchat_ios_side_by_side_diff_json(void);
const char *pchat_ios_connect_wizard_json(const char *tab_name);
const char *pchat_ios_connect_wizard_apply(const char *preset_id);
const char *pchat_ios_agent_stepper_json(void);
const char *pchat_ios_agent_stepper_step(const char *phase, const char *detail);
const char *pchat_ios_msc100_summary_json(void);
const char *pchat_ios_ecosystem_v3_ipc(const char *jsonrpc_req, const char *token);
const char *pchat_ios_thread_drawer_json(void);
const char *pchat_ios_open_thread(const char *room_id, const char *root_event_id);
const char *pchat_ios_e2ee_auto_status_json(void);
const char *pchat_ios_sota_pipeline_json(void);
const char *pchat_ios_room_settings_json(const char *room_id);
const char *pchat_ios_room_settings_action(const char *action, const char *arg);
const char *pchat_ios_sync_driver_json(void);
const char *pchat_ios_push_rules_json(void);
const char *pchat_ios_cross_signing_status_json(void);
const char *pchat_ios_rtc_call_status_json(void);
const char *pchat_ios_space_hierarchy_json(void);
const char *pchat_ios_dehydrated_mls_json(void);
const char *pchat_ios_sas_modal_json(void);
const char *pchat_ios_sas_modal_action(const char *action, const char *arg);
const char *pchat_ios_rtc_bar_json(void);
const char *pchat_ios_rtc_bar_action(const char *action, const char *arg);
const char *pchat_ios_login_modal_json(void);
const char *pchat_ios_login_modal_action(const char *action, const char *arg);
const char *pchat_ios_timeline_grouped_json(void);
size_t pchat_ios_bubble_count(void);
const char *pchat_ios_bubble_json(size_t index);
const char *pchat_ios_bubble_action(size_t index, const char *action);
int pchat_ios_drop_file(const char *path_or_name, uint64_t size_bytes);
const char *pchat_ios_dropped_files_json(void);
void pchat_ios_clear_dropped_files(void);
const char *pchat_ios_pending_notifications_json(void);
int pchat_ios_ack_notification(const char *notif_id);
const char *pchat_ios_media_bytes_base64(const char *mxc_url);
const char *pchat_ios_send_staged_files(const char *caption);
size_t pchat_ios_space_count(void);
const char *pchat_ios_space_label(size_t idx);
void pchat_ios_select_space(size_t idx);
const char *pchat_ios_typing_receipts_bar(void);
const char *pchat_ios_create_poll(const char *question, const char *opt1, const char *opt2,
                                  const char *opt3);
const char *pchat_ios_search_global_json(const char *query, int all_rooms);
const char *pchat_ios_pinned_bar_json(void);
const char *pchat_ios_pinned_bar_action(const char *action, const char *event_id);
const char *pchat_ios_member_action(const char *user_id, const char *action);
const char *pchat_ios_sync_pill_label(void);
int pchat_ios_trigger_live_sync_tick(void);
int pchat_ios_auto_restore_session(const char *path, const char *passphrase);
int pchat_ios_jump_to_latest(void);
const char *pchat_ios_voice_audio_base64(const char *mxc_url);
const char *pchat_ios_multi_connect_apply(const char *protocol, const char *endpoint,
                                          const char *identity, const char *secret,
                                          const char *extra);
const char *pchat_ios_multi_connect_json(void);
const char *pchat_ios_preferences_json(void);
const char *pchat_ios_preferences_set(const char *key, const char *value);
const char *pchat_ios_current_language(void);
const char *pchat_ios_cycle_language(void);
int pchat_ios_send_typing(int is_typing);
int pchat_ios_load_older_messages(int limit);
const char *pchat_ios_room_row_json(size_t idx);
const char *pchat_ios_human_summary(const char *panel_kind);
int pchat_ios_stage_clipboard_png_base64(const char *png_b64, const char *filename);
int pchat_ios_send_recorded_voice_wav(const char *wav_path);
int pchat_ios_enqueue_async_sync(void);
const char *pchat_ios_async_sync_status_json(void);
const char *pchat_ios_attachment_preview_strip_json(void);
int pchat_ios_remove_dropped_file(size_t index);
int pchat_ios_send_recorded_pcm16_samples(const int16_t *samples, size_t sample_count,
                                          uint32_t sample_rate);
int pchat_ios_set_workspace_root(const char *dir_path);
const char *pchat_ios_ui_mode(void);
int pchat_ios_set_ui_mode(const char *mode);
const char *pchat_ios_cycle_ui_mode(void);
void pchat_ios_set_sidebar_filter(const char *query);
const char *pchat_ios_sidebar_filter(void);
const char *pchat_ios_active_room_header_json(void);
const char *pchat_ios_agent_workbench_text(const char *tab);
// M358: Coding Agent Studio quick prompts & workspace file chips.
const char *pchat_ios_quick_prompts_json(void);
const char *pchat_ios_workspace_quick_files_json(void);
// M372: MSC2545 sticker catalog + one-tap send.
const char *pchat_ios_sticker_packs_json(void);
const char *pchat_ios_send_sticker(const char *shortcode_or_mxc, const char *desc);
// M359: step through agent patch bubbles (-1 previous, +1 next); returns bubble index or -1.
int pchat_ios_diff_nav(int direction);
// M362: live agent context-window meter {used, limit, pct, available}.
const char *pchat_ios_context_meter_json(void);
// M367: per-room composer drafts (persisted through the session vault).
// M368: human presence badge for the active room ("3 online, 1 away" or empty).
const char *pchat_ios_presence_badge(void);
const char *pchat_ios_active_room_id(void);
const char *pchat_ios_draft_for_room(const char *room_id);
void pchat_ios_store_draft(const char *room_id, const char *text);

// Compiled-in Progressive Radio controls bridged to C++26 pchat.applets.radio.
const char *pchat_ios_radio_station_name(void);
const char *pchat_ios_radio_now_playing(void);
const char *pchat_ios_radio_stream_url(void);
int pchat_ios_radio_is_playing(void);
int pchat_ios_radio_volume_pct(void);
void pchat_ios_radio_toggle_play(void);
void pchat_ios_radio_next(void);
void pchat_ios_radio_prev(void);
void pchat_ios_radio_vol_delta(int delta);
void pchat_ios_radio_apply_icy(const char *raw_icy);

#ifdef __cplusplus
}
#endif
