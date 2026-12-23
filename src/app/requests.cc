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

using request = spl::variant<select_space, select_room, send_message, toggle_drawer,
                             toggle_e2ee_panel, e2ee_rotate_keys, e2ee_run_self_test,
                             cycle_proxy_mode, cycle_surface_mode, cycle_accent, cycle_harness,
                             wm_split, wm_close_pane, wm_toggle_maximize, wm_focus_pane,
                             wm_apply_preset>;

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
