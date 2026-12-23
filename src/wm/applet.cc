// SPDX-License-Identifier: AGPL-3.0-only
// pchat.wm.applet -- Hybrid WorkspaceApplet registration contract for built-in
// panes, compiled-in Progressive ecosystem C++26 modules (Progressive Radio,
// future Progressive Browser), and desktop external IPC surfaces.
export module pchat.wm.applet;

import std;
import pchat.wm.layout;

export namespace pchat::wm {

enum class mount_mode : std::uint8_t {
  builtin_skiff = 0,          // Native first-party skiff node tree
  compiled_module_skiff = 1,  // Linked Progressive ecosystem C++26 module (e.g. pradio_ui)
  desktop_ipc_surface = 2,    // External desktop process via shared surface / IPC
};

struct applet_descriptor {
  std::string id;
  applet_kind kind = applet_kind::chat_timeline;
  mount_mode mode = mount_mode::builtin_skiff;
  std::string display_name;
  std::string version;
  std::string license_spdx = "AGPL-3.0-only";
  bool supports_mobile = true;
  bool supports_web = true;
  bool supports_pip = false;
};

class applet_registry {
 public:
  void register_defaults() {
    entries_.clear();
    entries_.push_back({"pchat.rooms", applet_kind::room_list, mount_mode::builtin_skiff,
                        "Rooms & Spaces", "0.1.0", "AGPL-3.0-only", true, true, false});
    entries_.push_back({"pchat.chat", applet_kind::chat_timeline, mount_mode::builtin_skiff,
                        "Chat Timeline", "0.1.0", "AGPL-3.0-only", true, true, false});
    entries_.push_back({"pchat.agent", applet_kind::agent_session, mount_mode::builtin_skiff,
                        "Agent Workspace", "0.1.0", "AGPL-3.0-only", true, true, false});
    entries_.push_back({"pchat.terminal", applet_kind::terminal_pty, mount_mode::builtin_skiff,
                        "Terminal PTY", "0.1.0", "AGPL-3.0-only", true, true, true});
    entries_.push_back({"pchat.diff", applet_kind::code_diff, mount_mode::builtin_skiff,
                        "Diff Viewer", "0.1.0", "AGPL-3.0-only", true, true, false});
    entries_.push_back({"progressive.radio", applet_kind::progressive_radio,
                        mount_mode::compiled_module_skiff, "Progressive Radio", "0.1.0",
                        "AGPL-3.0-only", true, true, true});
    entries_.push_back({"progressive.browser", applet_kind::progressive_browser,
                        mount_mode::compiled_module_skiff, "Progressive Browser", "planned",
                        "AGPL-3.0-only", true, false, true});
    entries_.push_back({"pchat.external", applet_kind::external_ipc_surface,
                        mount_mode::desktop_ipc_surface, "External IPC Surface", "0.1.0",
                        "AGPL-3.0-only", false, false, true});
  }

  [[nodiscard]] const applet_descriptor *find(std::string_view id) const noexcept {
    for (const auto &e : entries_)
      if (e.id == id)
        return &e;
    return nullptr;
  }

  [[nodiscard]] const std::vector<applet_descriptor> &all() const noexcept { return entries_; }

 private:
  std::vector<applet_descriptor> entries_;
};

}  // namespace pchat::wm
