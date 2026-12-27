// SPDX-License-Identifier: AGPL-3.0-only
// pchat.app.requests -- Typed UI-to-controller request queue via spl::variant.
export module pchat.app.requests;

import std;
import splice;
import pchat.core.types;
import pchat.wm.layout;

export namespace pchat::app {

struct select_space {
  std::optional<core::space_id> space;
};

struct select_room {
  core::room_id room;
};

struct send_message {
  core::room_id room;
  std::string text;
};

struct toggle_drawer {};
struct toggle_e2ee_panel {};
struct e2ee_rotate_keys {};
struct e2ee_run_self_test {};
struct cycle_proxy_mode {};
struct cycle_surface_mode {};
struct cycle_accent {};
struct cycle_harness {};

struct wm_split {
  std::uint32_t pane_id = 0;
  wm::split_axis axis = wm::split_axis::horizontal;
  wm::applet_kind kind = wm::applet_kind::agent_session;
};

struct wm_close_pane {
  std::uint32_t pane_id = 0;
};

struct wm_toggle_maximize {
  std::uint32_t pane_id = 0;
};

struct wm_focus_pane {
  std::uint32_t pane_id = 0;
};

struct wm_apply_preset {
  std::uint8_t preset_index = 0;  // 0 = Voyage Chat, 1 = Chat+Agent+Radio, 2 = Single
};

struct wm_equalize {};

struct wm_nudge_split {
  std::uint32_t split_id = 0;
  float delta = 0.0f;
};

struct wm_toggle_radio_pip {};

struct wm_cycle_tab {
  std::uint32_t pane_id = 0;
};

struct wm_add_browser_tab {
  std::uint32_t pane_id = 0;
};

struct wm_add_terminal_tab {
  std::uint32_t pane_id = 0;
};

struct wm_add_diff_tab {
  std::uint32_t pane_id = 0;
};

struct term_run_demo {};
struct term_clear {};
struct term_kill_run {};

struct radio_toggle_play {};
struct radio_next {};
struct radio_prev {};
struct radio_toggle_fav {};
struct radio_toggle_mute {};
struct radio_vol_delta {
  int delta = 0;
};

struct browser_back {};
struct browser_forward {};
struct browser_reload {};
struct browser_toggle_bookmark {};
struct browser_open_url {
  std::string url;
};

struct call_toggle_join {};
struct call_toggle_mute {};
struct call_toggle_video {};

struct approve_pending_tool {
  bool always_allow = false;
};
struct deny_pending_tool {};

struct toggle_reaction {
  core::room_id room;
  core::event_id event;
  std::string key;
};

struct toggle_swarm_panel {};
struct swarm_spawn_demo {};
struct ecosystem_ping_applet {
  std::string applet_id;
};

struct e2ee_start_sas {};
struct e2ee_confirm_sas {
  bool matched = true;
};
struct init_noninvasive_workspace {};
struct dismiss_agents_md_hint {};

struct toggle_rooms_panel {};
struct directory_refresh {};
struct directory_join_room {
  std::string room_id_or_alias;
  std::string display_name;
};
struct directory_create_e2ee_room {
  std::string name;
};
struct worktree_apply {
  std::string worker_name;
};
struct worktree_discard {
  std::string worker_name;
};
struct term_run_toolchain_check {};
struct fetch_media_attachment {
  core::room_id room;
  std::string event_id;
  std::string mxc_url;
  std::string filename;
  std::string mimetype;
  std::string encrypted_file_json;
};
struct toggle_accounts_panel {};
struct toggle_account_room_filter {};
struct switch_account_profile {
  std::string alias;
};
struct add_quick_account_profile {
  core::protocol_kind protocol = core::protocol_kind::matrix;
  bool use_tor = false;
};
struct e2ee_backup_upload {};
struct e2ee_backup_restore {};
struct e2ee_xsign_upload {};
struct e2ee_ssss_upload {};
struct e2ee_ssss_restore {};
struct toggle_search_panel {};
struct search_set_query {
  std::string query;
};
struct export_active_room {
  bool as_text = false;
};
struct accept_invite_req {
  std::string room_id;
};
struct reject_invite_req {
  std::string room_id;
};
struct clear_thread_filter {};
struct select_folder_req {
  std::optional<std::string> folder;
};
struct jump_to_room_req {
  core::room_id room;
};
struct toggle_spoiler_reveal {
  core::room_id room;
  core::event_id event;
};
struct toggle_trace_collapse {
  core::room_id room;
  core::event_id event;
};
struct cycle_syntax_palette {};
struct copy_code_block {
  std::string code;
};
struct toggle_quick_switcher {};
struct quick_switch_query {
  std::string query;
};
struct quick_switch_select {
  std::string kind;
  std::string target_id;
};
struct wm_select_tab {
  std::uint32_t pane_id = 0;
  std::size_t tab_index = 0;
};
struct radio_set_eq_preset {
  std::string preset;
};
struct browser_toggle_adblock {};
struct browser_toggle_reader {};
struct e2ee_run_pq_test {};
struct e2ee_pq_ratchet_rekey {};
struct cycle_keymap_profile {};
struct shadow_hunk_decision {
  std::uint32_t hunk_id = 0;
  bool accept = true;
};
struct shadow_hunk_commit {};
struct voice_toggle_record {};
struct toggle_theme_studio {};
struct set_surface_mode_req {
  std::uint8_t mode = 0;
};
struct set_accent_preset_req {
  std::uint8_t preset = 0;
};
struct begin_reply_req {
  core::room_id room;
  core::event_id target_event;
  std::string sender_preview;
  std::string body_preview;
};
struct begin_edit_req {
  core::room_id room;
  core::event_id target_event;
  std::string original_body;
};
struct cancel_composer_context {};
struct open_thread_req {
  core::room_id room;
  core::event_id root_event;
};
struct toggle_pin_event_req {
  core::room_id room;
  core::event_id event;
};
struct timeline_scroll_req {
  int delta_rows = 0;
};
struct timeline_jump_latest {};
struct toggle_emoji_picker {};
struct select_emoji_category {
  std::string category;
};
struct pick_emoji_req {
  std::string shortcode;
};
struct vote_poll_req {
  core::room_id room;
  core::event_id poll_event;
  std::string answer_id;
};
struct set_agent_mode_req {
  std::string mode;
};
struct create_snapshot_req {
  std::string label;
};
struct workspace_rescan_files {};
struct toggle_voice_play_req {
  core::event_id event;
};
struct toggle_members_panel {};
struct insert_mention_req {
  std::string user_id;
};
struct toggle_attach_tray {};
struct stage_attachment_req {
  std::string filename;
  std::uint64_t size_bytes = 0;
};
struct clear_attachments_req {};
struct toggle_attachment_e2ee {};
struct open_workspace_file_req {
  std::string rel_path;
};
struct call_set_simulcast_req {
  std::string layer;
};
struct open_media_lightbox_req {
  std::string event_id;
};
struct lightbox_zoom_req {
  float delta = 0.25f;
};
struct lightbox_rotate_req {};
struct lightbox_step_req {
  int delta = 1;
};
struct close_media_lightbox_req {};
struct toggle_call_grid_req {};
struct jump_to_event_req {
  std::string event_id;
};
struct toggle_connect_wizard {};
struct connect_wizard_select_tab {
  std::uint8_t tab = 0;
};
struct connect_wizard_apply_preset {
  std::string preset_id;
};
struct agent_run_cancel_req {};
struct toggle_diff_split_mode {};
struct toggle_room_settings {};
struct room_settings_action_req {
  std::string action;
  std::string arg;
};
struct call_ratchet_sframe {};
struct sas_apply_recovery_key_req {
  std::string recovery_key;
};
struct toggle_login_modal {};
struct login_modal_action_req {
  std::string action;
  std::string arg;
};
struct toggle_space_hierarchy {};
struct redact_event_req {
  core::room_id room;
  core::event_id event;
};
struct view_event_source_req {
  core::room_id room;
  core::event_id event;
};
struct send_staged_attachments_req {};
struct toggle_more_tools {};
struct cycle_ui_experience_mode {};
struct bubble_apply_diff_req {
  core::event_id event_id;
  std::string diff_body;
  bool discard = false;
};
struct select_sidebar_filter_req {
  std::string filter;
};
// M372: MSC2545 sticker picker toggle and send action for Voyage Skia.
struct toggle_sticker_picker {};
struct send_sticker_req {
  std::string shortcode;
  std::string label;
};
// M369: per-room composer draft persistence for the Voyage Skia shell.
struct store_composer_draft {
  core::room_id room;
  std::string text;
};

using request = spl::variant<select_space, select_room, send_message, toggle_drawer,
                             toggle_e2ee_panel, e2ee_rotate_keys, e2ee_run_self_test,
                             cycle_proxy_mode, cycle_surface_mode, cycle_accent, cycle_harness,
                             wm_split, wm_close_pane, wm_toggle_maximize, wm_focus_pane,
                             wm_apply_preset, wm_equalize, wm_nudge_split, wm_toggle_radio_pip,
                             wm_cycle_tab, wm_add_browser_tab, wm_add_terminal_tab, wm_add_diff_tab,
                             term_run_demo, term_clear, term_kill_run, radio_toggle_play, radio_next, radio_prev,
                             radio_toggle_fav, radio_toggle_mute, radio_vol_delta, browser_back,
                             browser_forward, browser_reload, browser_toggle_bookmark,
                             browser_open_url, call_toggle_join, call_toggle_mute,
                             call_toggle_video, approve_pending_tool, deny_pending_tool,
                             toggle_reaction, toggle_swarm_panel, swarm_spawn_demo,
                             ecosystem_ping_applet, e2ee_start_sas, e2ee_confirm_sas,
                             init_noninvasive_workspace, dismiss_agents_md_hint,
                             toggle_rooms_panel, directory_refresh, directory_join_room,
                             directory_create_e2ee_room, worktree_apply, worktree_discard,
                             term_run_toolchain_check, fetch_media_attachment,
                             toggle_accounts_panel, toggle_account_room_filter,
                             switch_account_profile,
                             add_quick_account_profile, e2ee_backup_upload, e2ee_backup_restore,
                             e2ee_xsign_upload, e2ee_ssss_upload, e2ee_ssss_restore,
                             toggle_search_panel, search_set_query, export_active_room,
                             accept_invite_req, reject_invite_req, clear_thread_filter,
                             select_folder_req, jump_to_room_req, toggle_spoiler_reveal,
                             toggle_trace_collapse, cycle_syntax_palette, copy_code_block,
                             toggle_quick_switcher, quick_switch_query, quick_switch_select,
                             wm_select_tab, radio_set_eq_preset, browser_toggle_adblock,
                             browser_toggle_reader, e2ee_run_pq_test, e2ee_pq_ratchet_rekey,
                             cycle_keymap_profile, shadow_hunk_decision, shadow_hunk_commit,
                             voice_toggle_record, toggle_theme_studio, set_surface_mode_req,
                             set_accent_preset_req, begin_reply_req, begin_edit_req,
                             cancel_composer_context, open_thread_req, toggle_pin_event_req,
                             timeline_scroll_req, timeline_jump_latest, toggle_emoji_picker,
                             select_emoji_category, pick_emoji_req, vote_poll_req,
                             set_agent_mode_req, create_snapshot_req, workspace_rescan_files,
                             toggle_voice_play_req, toggle_members_panel, insert_mention_req,
                             toggle_attach_tray, stage_attachment_req, clear_attachments_req,
                             toggle_attachment_e2ee, open_workspace_file_req,
                             call_set_simulcast_req, open_media_lightbox_req, lightbox_zoom_req,
                             lightbox_rotate_req, lightbox_step_req, close_media_lightbox_req,
                             toggle_call_grid_req, jump_to_event_req, toggle_connect_wizard,
                             connect_wizard_select_tab, connect_wizard_apply_preset,
                             agent_run_cancel_req, toggle_diff_split_mode,
                             toggle_room_settings, room_settings_action_req,
                             call_ratchet_sframe, sas_apply_recovery_key_req,
                             toggle_login_modal, login_modal_action_req,
                             toggle_space_hierarchy, redact_event_req,
                             view_event_source_req, send_staged_attachments_req,
                             toggle_more_tools, cycle_ui_experience_mode,
                             bubble_apply_diff_req, select_sidebar_filter_req,
                             store_composer_draft, toggle_sticker_picker, send_sticker_req>;

class request_queue {
 public:
  void push(request req) { items_.push_back(std::move(req)); }

  [[nodiscard]] std::vector<request> drain() {
    std::vector<request> out;
    out.swap(items_);
    return out;
  }

  [[nodiscard]] bool empty() const noexcept { return items_.empty(); }

 private:
  std::vector<request> items_;
};

}  // namespace pchat::app
