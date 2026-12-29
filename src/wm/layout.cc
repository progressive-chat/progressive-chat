// SPDX-License-Identifier: AGPL-3.0-only
// pchat.wm.layout -- In-app quasi-multi-window tiling & floating window manager
// (OS-independent across iPadOS, iOS, Android, Linux, macOS, Windows, Web).
export module pchat.wm.layout;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.core.rich_text;

export namespace pchat::wm {

enum class split_axis : std::uint8_t {
  horizontal = 0,  // Left | Right
  vertical = 1,    // Top / Bottom
};

enum class applet_kind : std::uint8_t {
  room_list = 0,
  chat_timeline = 1,
  agent_session = 2,
  terminal_pty = 3,
  code_diff = 4,
  file_tree = 5,
  progressive_radio = 6,   // Mounted MaurerAnton/progressive-radio C++26 skiff applet
  progressive_browser = 7, // Future Progressive Browser embedded applet
  settings = 8,
  external_ipc_surface = 9, // Desktop IPC/offscreen-surface host applet
};

[[nodiscard]] constexpr std::string_view applet_kind_name(applet_kind kind) noexcept {
  switch (kind) {
    case applet_kind::room_list:
      return "Rooms";
    case applet_kind::chat_timeline:
      return "Chat";
    case applet_kind::agent_session:
      return "Agent";
    case applet_kind::terminal_pty:
      return "Terminal";
    case applet_kind::code_diff:
      return "Diff";
    case applet_kind::file_tree:
      return "Files";
    case applet_kind::progressive_radio:
      return "Progressive Radio";
    case applet_kind::progressive_browser:
      return "Progressive Browser";
    case applet_kind::settings:
      return "Settings";
    case applet_kind::external_ipc_surface:
      return "External Surface";
  }
  return "Applet";
}

struct rect {
  float x = 0.0f;
  float y = 0.0f;
  float w = 0.0f;
  float h = 0.0f;

  [[nodiscard]] bool contains(float px, float py) const noexcept {
    return px >= x && px <= x + w && py >= y && py <= y + h;
  }
};

struct pane_tab {
  core::applet_id id;
  applet_kind kind = applet_kind::chat_timeline;
  std::string title;
  std::string target_ref;  // Room ID, agent session ID, radio station UUID, or URL
  bool closable = true;
};

struct leaf_pane {
  std::uint32_t id = 0;
  std::vector<pane_tab> tabs;
  std::size_t active_tab = 0;

  [[nodiscard]] const pane_tab *current_tab() const noexcept {
    if (tabs.empty())
      return nullptr;
    return &tabs[std::min(active_tab, tabs.size() - 1)];
  }
};

struct floating_pane {
  std::uint32_t id = 0;
  pane_tab tab;
  rect bounds;
  bool pinned_pip = false;
  bool visible = true;
};

struct layout_node {
  std::uint32_t id = 0;
  bool is_split = false;
  split_axis axis = split_axis::horizontal;
  float ratio = 0.5f;  // Clamped in [0.15, 0.85]
  leaf_pane leaf;
  std::unique_ptr<layout_node> first;
  std::unique_ptr<layout_node> second;
};

struct computed_pane_rect {
  std::uint32_t pane_id = 0;
  rect bounds;
  bool focused = false;
  bool maximized = false;
  const leaf_pane *leaf = nullptr;
};

struct computed_divider_rect {
  std::uint32_t split_node_id = 0;
  split_axis axis = split_axis::horizontal;
  rect bounds;
};

struct computed_layout {
  std::vector<computed_pane_rect> panes;
  std::vector<computed_divider_rect> dividers;
};

// Binary-tree tiling + floating workspace window manager.
class workspace_manager {
 public:
  workspace_manager() { reset_single(applet_kind::chat_timeline, "Chat", {}); }

  void reset_single(applet_kind kind, std::string title, std::string target_ref) {
    next_id_ = 1;
    maximized_pane_.reset();
    floating_.clear();
    root_ = make_leaf(kind, std::move(title), std::move(target_ref));
    focused_pane_ = root_->id;
  }

  // Preset: Voyage room list on left + chat on right (classic tablet/desktop).
  void apply_chat_preset(std::string active_room_ref = {}) {
    reset_single(applet_kind::room_list, "Chats", {});
    const std::uint32_t list_id = root_->id;
    const auto chat_id =
        split_pane(list_id, split_axis::horizontal, 0.28f, applet_kind::chat_timeline, "Room",
                   std::move(active_room_ref));
    if (chat_id)
      focused_pane_ = *chat_id;
  }

  // Preset: Chat + Agent Workspace + Progressive Radio mini-pane (ecosystem showcase).
  void apply_chat_agent_radio_preset(std::string room_ref = {}, std::string agent_ref = {}) {
    reset_single(applet_kind::chat_timeline, "Room", std::move(room_ref));
    const std::uint32_t left_id = root_->id;
    const auto right_id = split_pane(left_id, split_axis::horizontal, 0.52f,
                                     applet_kind::agent_session, "Agent", std::move(agent_ref));
    if (right_id) {
      (void)split_pane(*right_id, split_axis::vertical, 0.68f, applet_kind::progressive_radio,
                       "Progressive Radio", "radio://now-playing");
      focused_pane_ = *right_id;
    }
  }

  // M211: Live Split-IDE Workspace Preset (Chat | Code/File Viewer + VT100 Terminal).
  void apply_ide_workspace_preset(std::string room_ref = {}) {
    reset_single(applet_kind::chat_timeline, "Room", std::move(room_ref));
    const std::uint32_t left_id = root_->id;
    const auto right_id = split_pane(left_id, split_axis::horizontal, 0.46f,
                                     applet_kind::code_diff, "Code / Files", "workspace://files");
    if (right_id) {
      (void)add_tab(*right_id, applet_kind::file_tree, "Explorer", "workspace://tree");
      (void)select_tab(*right_id, 0u);
      (void)split_pane(*right_id, split_axis::vertical, 0.62f, applet_kind::terminal_pty,
                       "VT100 Terminal", "term://local");
      focused_pane_ = *right_id;
    }
  }

  [[nodiscard]] std::optional<std::uint32_t> split_pane(std::uint32_t target_pane_id,
                                                        split_axis axis, float ratio,
                                                        applet_kind new_kind,
                                                        std::string new_title,
                                                        std::string new_ref = {}) {
    layout_node *node = find_node(root_.get(), target_pane_id);
    if (!node || node->is_split)
      return std::nullopt;

    auto old_leaf = std::make_unique<layout_node>();
    old_leaf->id = node->id;
    old_leaf->is_split = false;
    old_leaf->leaf = std::move(node->leaf);

    auto new_leaf = make_leaf(new_kind, std::move(new_title), std::move(new_ref));
    const std::uint32_t new_id = new_leaf->id;

    node->id = next_id_++;
    node->is_split = true;
    node->axis = axis;
    node->ratio = std::clamp(ratio, 0.15f, 0.85f);
    node->first = std::move(old_leaf);
    node->second = std::move(new_leaf);
    focused_pane_ = new_id;
    return new_id;
  }

  bool add_tab(std::uint32_t target_pane_id, applet_kind kind, std::string title,
               std::string target_ref = {}) {
    layout_node *node = find_node(root_.get(), target_pane_id);
    if (!node || node->is_split)
      return false;
    pane_tab tab;
    tab.id = core::applet_id{"tab-" + std::to_string(next_id_++)};
    tab.kind = kind;
    tab.title = std::move(title);
    tab.target_ref = std::move(target_ref);
    node->leaf.tabs.push_back(std::move(tab));
    node->leaf.active_tab = node->leaf.tabs.size() - 1;
    focused_pane_ = target_pane_id;
    return true;
  }

  bool select_tab(std::uint32_t target_pane_id, std::size_t tab_index) noexcept {
    layout_node *node = find_node(root_.get(), target_pane_id);
    if (!node || node->is_split || tab_index >= node->leaf.tabs.size())
      return false;
    node->leaf.active_tab = tab_index;
    focused_pane_ = target_pane_id;
    return true;
  }

  bool cycle_tab(std::uint32_t target_pane_id) noexcept {
    layout_node *node = find_node(root_.get(), target_pane_id);
    if (!node || node->is_split || node->leaf.tabs.empty())
      return false;
    node->leaf.active_tab = (node->leaf.active_tab + 1u) % node->leaf.tabs.size();
    focused_pane_ = target_pane_id;
    return true;
  }

  bool set_split_ratio(std::uint32_t split_node_id, float ratio) noexcept {
    layout_node *node = find_node(root_.get(), split_node_id);
    if (!node || !node->is_split)
      return false;
    node->ratio = std::clamp(ratio, 0.15f, 0.85f);
    return true;
  }

  bool nudge_split_ratio(std::uint32_t split_node_id, float delta) noexcept {
    layout_node *node = find_node(root_.get(), split_node_id);
    if (!node || !node->is_split)
      return false;
    node->ratio = std::clamp(node->ratio + delta, 0.15f, 0.85f);
    return true;
  }

  void equalize_splits() noexcept { equalize_recursive(root_.get()); }

  // Hit-test a divider bar with enlarged touch hit-slop (default 10px for iPad/phone touch).
  [[nodiscard]] static std::optional<std::uint32_t> hit_test_divider(
      const computed_layout &layout, float px, float py, float slop_px = 10.0f) noexcept {
    for (const auto &d : layout.dividers) {
      const rect hit{d.bounds.x - slop_px, d.bounds.y - slop_px, d.bounds.w + 2.0f * slop_px,
                     d.bounds.h + 2.0f * slop_px};
      if (hit.contains(px, py))
        return d.split_node_id;
    }
    return std::nullopt;
  }

  // Update a split node's ratio live from pointer coordinates within its parent bounds.
  bool drag_divider_to(std::uint32_t split_node_id, rect viewport, float px, float py) noexcept {
    rect parent_bounds{};
    if (!find_node_bounds(root_.get(), split_node_id, viewport, 4.0f, parent_bounds))
      return false;
    layout_node *node = find_node(root_.get(), split_node_id);
    if (!node || !node->is_split)
      return false;
    const float r = (node->axis == split_axis::horizontal)
                        ? ((px - parent_bounds.x) / std::max(parent_bounds.w, 1.0f))
                        : ((py - parent_bounds.y) / std::max(parent_bounds.h, 1.0f));
    node->ratio = std::clamp(r, 0.15f, 0.85f);
    return true;
  }

  bool close_floating(std::uint32_t id) {
    const auto old = floating_.size();
    std::erase_if(floating_, [&](const floating_pane &f) { return f.id == id; });
    return floating_.size() < old;
  }

  bool toggle_floating_visible(std::uint32_t id) noexcept {
    for (auto &f : floating_) {
      if (f.id == id) {
        f.visible = !f.visible;
        return true;
      }
    }
    return false;
  }

  // Serialize entire Quasi-WM layout tree + floating PiP panes to canonical JSON.
  [[nodiscard]] std::string save_layout_json() const {
    core::json::object obj;
    obj.insert_or_assign("focused_pane", core::json::value(static_cast<std::int64_t>(focused_pane_)));
    if (root_)
      obj.insert_or_assign("root", serialize_node(*root_));
    core::json::array flts;
    for (const auto &f : floating_) {
      core::json::object fo;
      fo.insert_or_assign("id", core::json::value(static_cast<std::int64_t>(f.id)));
      fo.insert_or_assign("kind", core::json::value(static_cast<std::int64_t>(f.tab.kind)));
      fo.insert_or_assign("title", core::json::value(f.tab.title));
      fo.insert_or_assign("ref", core::json::value(f.tab.target_ref));
      fo.insert_or_assign("pip", core::json::value(f.pinned_pip));
      fo.insert_or_assign("visible", core::json::value(f.visible));
      fo.insert_or_assign("x", core::json::value(static_cast<std::int64_t>(f.bounds.x)));
      fo.insert_or_assign("y", core::json::value(static_cast<std::int64_t>(f.bounds.y)));
      fo.insert_or_assign("w", core::json::value(static_cast<std::int64_t>(f.bounds.w)));
      fo.insert_or_assign("h", core::json::value(static_cast<std::int64_t>(f.bounds.h)));
      flts.emplace_back(std::move(fo));
    }
    obj.insert_or_assign("floating", core::json::value(std::move(flts)));
    return core::json::dump_canonical(core::json::value(std::move(obj)));
  }

  // Restore saved Quasi-WM split tree and floating PiP panes from JSON.
  bool load_layout_json(std::string_view raw) {
    auto doc = core::json::parse(raw);
    if (!doc || !doc->is_object())
      return false;
    const auto *root_val = doc->find("root");
    if (!root_val || !root_val->is_object())
      return false;
    auto rebuilt = deserialize_node(*root_val);
    if (!rebuilt)
      return false;
    root_ = std::move(rebuilt);
    maximized_pane_.reset();
    floating_.clear();
    if (const auto *flts = doc->find("floating"); flts && flts->is_array()) {
      for (const auto &fv : *flts->as_array()) {
        if (!fv.is_object())
          continue;
        floating_pane fp;
        fp.id = static_cast<std::uint32_t>(fv.int_at("id", next_id_++));
        next_id_ = std::max(next_id_, fp.id + 1);
        fp.tab.id = core::applet_id{"flt-" + std::to_string(fp.id)};
        fp.tab.kind = static_cast<applet_kind>(fv.int_at("kind", 6));
        fp.tab.title = std::string(fv.string_at("title", "Floating"));
        fp.tab.target_ref = std::string(fv.string_at("ref", ""));
        fp.pinned_pip = fv.bool_at("pip", true);
        fp.visible = fv.bool_at("visible", true);
        fp.bounds = {static_cast<float>(fv.int_at("x", 24)),
                     static_cast<float>(fv.int_at("y", 64)),
                     static_cast<float>(fv.int_at("w", 320)),
                     static_cast<float>(fv.int_at("h", 160))};
        floating_.push_back(std::move(fp));
      }
    }
    focused_pane_ = static_cast<std::uint32_t>(doc->int_at("focused_pane", first_leaf_id(root_.get())));
    if (!find_node(root_.get(), focused_pane_))
      focused_pane_ = first_leaf_id(root_.get());
    return true;
  }

  // Milestone 64: Named Quasi-WM workspace layout presets.
  void save_preset(std::string name) {
    if (name.empty())
      return;
    presets_.insert_or_assign(std::move(name), save_layout_json());
  }

  bool load_preset(std::string_view name) {
    auto it = presets_.find(name);
    if (it == presets_.end())
      return false;
    return load_layout_json(it->second);
  }

  bool remove_preset(std::string_view name) {
    return presets_.erase(std::string(name)) > 0;
  }

  [[nodiscard]] const std::map<std::string, std::string, std::less<>> &presets() const noexcept {
    return presets_;
  }

  [[nodiscard]] std::string serialize_presets_json() const {
    core::json::object root;
    core::json::object pmap;
    for (const auto &[k, v] : presets_)
      pmap.insert_or_assign(k, core::json::value(v));
    root.insert_or_assign("count", core::json::value(static_cast<std::int64_t>(presets_.size())));
    root.insert_or_assign("presets", core::json::value(std::move(pmap)));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

  std::size_t restore_presets_json(std::string_view raw) {
    auto doc = core::json::parse(raw);
    if (!doc || !doc->is_object())
      return 0;
    presets_.clear();
    std::size_t n = 0;
    if (const auto *pmap = doc->find("presets"); pmap && pmap->is_object()) {
      for (const auto &[k, v] : *pmap->as_object()) {
        if (!k.empty() && v.is_string() && !v.as_string().empty()) {
          presets_.insert_or_assign(k, std::string(v.as_string()));
          ++n;
        }
      }
    }
    return n;
  }

  bool close_pane(std::uint32_t target_pane_id) {
    if (!root_ || (!root_->is_split && root_->id == target_pane_id))
      return false;  // Keep at least one pane alive.
    if (maximized_pane_ && *maximized_pane_ == target_pane_id)
      maximized_pane_.reset();
    if (!close_recursive(root_, target_pane_id))
      return false;
    if (focused_pane_ == target_pane_id)
      focused_pane_ = first_leaf_id(root_.get());
    return true;
  }

  void toggle_maximize(std::uint32_t pane_id) noexcept {
    if (maximized_pane_ && *maximized_pane_ == pane_id)
      maximized_pane_.reset();
    else if (find_node(root_.get(), pane_id) != nullptr)
      maximized_pane_ = pane_id;
  }

  std::uint32_t open_floating(applet_kind kind, std::string title, std::string target_ref,
                              rect bounds, bool pinned_pip = true) {
    floating_pane fp;
    fp.id = next_id_++;
    fp.tab.id = core::applet_id{"flt-" + std::to_string(fp.id)};
    fp.tab.kind = kind;
    fp.tab.title = std::move(title);
    fp.tab.target_ref = std::move(target_ref);
    fp.bounds = bounds;
    fp.pinned_pip = pinned_pip;
    floating_.push_back(std::move(fp));
    return floating_.back().id;
  }

  void focus_pane(std::uint32_t pane_id) noexcept {
    if (find_node(root_.get(), pane_id) != nullptr)
      focused_pane_ = pane_id;
  }

  [[nodiscard]] std::uint32_t focused_pane() const noexcept { return focused_pane_; }
  [[nodiscard]] std::optional<std::uint32_t> maximized_pane() const noexcept {
    return maximized_pane_;
  }
  [[nodiscard]] const std::vector<floating_pane> &floating_panes() const noexcept {
    return floating_;
  }

  [[nodiscard]] std::size_t leaf_count() const noexcept { return count_leaves(root_.get()); }

  [[nodiscard]] computed_layout compute(rect viewport, float divider_px = 4.0f,
                                        float narrow_collapse_px = 0.0f) const {
    computed_layout out;
    if (!root_)
      return out;
    // Adaptive narrow phone mode: collapse split tree to focused pane while preserving tree topology.
    if (narrow_collapse_px > 0.0f && viewport.w < narrow_collapse_px) {
      if (const layout_node *foc = find_node(root_.get(), focused_pane_); foc && !foc->is_split) {
        out.panes.push_back(computed_pane_rect{
            .pane_id = foc->id,
            .bounds = viewport,
            .focused = true,
            .maximized = false,
            .leaf = &foc->leaf,
        });
        return out;
      }
    }
    if (maximized_pane_) {
      if (const layout_node *max_node = find_node(root_.get(), *maximized_pane_);
          max_node && !max_node->is_split) {
        out.panes.push_back(computed_pane_rect{
            .pane_id = max_node->id,
            .bounds = viewport,
            .focused = (max_node->id == focused_pane_),
            .maximized = true,
            .leaf = &max_node->leaf,
        });
        return out;
      }
    }
    compute_recursive(root_.get(), viewport, divider_px, out);
    return out;
  }

  // Milestone 112: Interactive drag-resize dividers, tab hit-test/close, double-click zoom & drop-to-split.
  struct divider_drag_session {
    bool active = false;
    std::uint32_t split_node_id = 0;
    float start_ratio = 0.5f;
  };

  enum class drop_zone : std::uint8_t {
    none = 0,
    left = 1,
    right = 2,
    top = 3,
    bottom = 4,
    center_tab = 5,
  };

  bool begin_divider_drag(rect viewport, float px, float py, float slop_px = 10.0f) noexcept {
    const computed_layout layout = compute(viewport, 4.0f, 0.0f);
    const auto hit = hit_test_divider(layout, px, py, slop_px);
    if (!hit) {
      drag_ = {};
      return false;
    }
    const layout_node *node = find_node(root_.get(), *hit);
    if (!node || !node->is_split) {
      drag_ = {};
      return false;
    }
    drag_ = {true, *hit, node->ratio};
    return true;
  }

  bool update_divider_drag(rect viewport, float px, float py) noexcept {
    if (!drag_.active)
      return false;
    return drag_divider_to(drag_.split_node_id, viewport, px, py);
  }

  void end_divider_drag() noexcept { drag_.active = false; }

  [[nodiscard]] const divider_drag_session &active_drag() const noexcept { return drag_; }

  [[nodiscard]] static std::optional<std::uint32_t> hit_test_pane(
      const computed_layout &layout, float px, float py) noexcept {
    for (const auto &p : layout.panes) {
      if (p.bounds.contains(px, py))
        return p.pane_id;
    }
    return std::nullopt;
  }

  [[nodiscard]] static std::optional<std::size_t> hit_test_pane_tab(
      const computed_pane_rect &pane, float px, float py, float header_h = 34.0f) noexcept {
    if (!pane.leaf || pane.leaf->tabs.empty())
      return std::nullopt;
    if (py < pane.bounds.y || py > pane.bounds.y + header_h)
      return std::nullopt;
    const std::size_t count = std::min<std::size_t>(pane.leaf->tabs.size(), 6u);
    const float strip_x = pane.bounds.x + 8.0f;
    const float tab_w = std::clamp((pane.bounds.w * 0.55f) / static_cast<float>(count), 48.0f, 110.0f);
    for (std::size_t i = 0; i < count; ++i) {
      const float tx = strip_x + static_cast<float>(i) * (tab_w + 4.0f);
      if (px >= tx && px <= tx + tab_w)
        return i;
    }
    return std::nullopt;
  }

  bool close_tab(std::uint32_t target_pane_id, std::size_t tab_index) {
    layout_node *node = find_node(root_.get(), target_pane_id);
    if (!node || node->is_split || tab_index >= node->leaf.tabs.size())
      return false;
    if (node->leaf.tabs.size() <= 1u)
      return close_pane(target_pane_id);
    node->leaf.tabs.erase(node->leaf.tabs.begin() + static_cast<std::ptrdiff_t>(tab_index));
    if (node->leaf.active_tab >= node->leaf.tabs.size())
      node->leaf.active_tab = node->leaf.tabs.size() - 1u;
    return true;
  }

  void double_click_zoom(std::uint32_t pane_id) noexcept {
    if (find_node(root_.get(), pane_id) == nullptr)
      return;
    focused_pane_ = pane_id;
    toggle_maximize(pane_id);
  }

  [[nodiscard]] static drop_zone compute_drop_zone(rect pane_bounds, float px, float py) noexcept {
    if (!pane_bounds.contains(px, py) || pane_bounds.w <= 1.0f || pane_bounds.h <= 1.0f)
      return drop_zone::none;
    const float rx = (px - pane_bounds.x) / pane_bounds.w;
    const float ry = (py - pane_bounds.y) / pane_bounds.h;
    if (rx < 0.25f)
      return drop_zone::left;
    if (rx > 0.75f)
      return drop_zone::right;
    if (ry < 0.25f)
      return drop_zone::top;
    if (ry > 0.75f)
      return drop_zone::bottom;
    return drop_zone::center_tab;
  }

  [[nodiscard]] std::optional<std::uint32_t> drop_applet_into_pane(
      std::uint32_t target_pane_id, drop_zone zone, applet_kind kind, std::string title,
      std::string target_ref = {}) {
    if (zone == drop_zone::none)
      return std::nullopt;
    if (zone == drop_zone::center_tab) {
      if (add_tab(target_pane_id, kind, std::move(title), std::move(target_ref)))
        return target_pane_id;
      return std::nullopt;
    }
    const split_axis axis =
        (zone == drop_zone::left || zone == drop_zone::right) ? split_axis::horizontal
                                                              : split_axis::vertical;
    const auto new_id = split_pane(target_pane_id, axis, 0.5f, kind, std::move(title),
                                   std::move(target_ref));
    if (!new_id)
      return std::nullopt;
    if (zone == drop_zone::left || zone == drop_zone::top) {
      if (layout_node *parent = find_parent_of(root_.get(), *new_id); parent && parent->is_split) {
        std::swap(parent->first, parent->second);
      }
    }
    return new_id;
  }

 private:
  std::uint32_t next_id_ = 1;
  std::unique_ptr<layout_node> root_;
  std::uint32_t focused_pane_ = 0;
  std::optional<std::uint32_t> maximized_pane_;
  std::vector<floating_pane> floating_;
  std::map<std::string, std::string, std::less<>> presets_;
  divider_drag_session drag_{};

  static layout_node *find_parent_of(layout_node *node, std::uint32_t child_id) noexcept {
    if (!node || !node->is_split)
      return nullptr;
    if ((node->first && node->first->id == child_id) ||
        (node->second && node->second->id == child_id)) {
      return node;
    }
    if (auto *p = find_parent_of(node->first.get(), child_id))
      return p;
    return find_parent_of(node->second.get(), child_id);
  }

  std::unique_ptr<layout_node> make_leaf(applet_kind kind, std::string title,
                                         std::string target_ref) {
    auto node = std::make_unique<layout_node>();
    node->id = next_id_++;
    node->is_split = false;
    node->leaf.id = node->id;
    pane_tab tab;
    tab.id = core::applet_id{"tab-" + std::to_string(next_id_++)};
    tab.kind = kind;
    tab.title = std::move(title);
    tab.target_ref = std::move(target_ref);
    node->leaf.tabs.push_back(std::move(tab));
    node->leaf.active_tab = 0;
    return node;
  }

  static void equalize_recursive(layout_node *node) noexcept {
    if (!node || !node->is_split)
      return;
    node->ratio = 0.5f;
    equalize_recursive(node->first.get());
    equalize_recursive(node->second.get());
  }

  static bool find_node_bounds(const layout_node *node, std::uint32_t target_id, rect area,
                               float divider_px, rect &out_bounds) noexcept {
    if (!node)
      return false;
    if (node->id == target_id) {
      out_bounds = area;
      return true;
    }
    if (!node->is_split)
      return false;
    if (node->axis == split_axis::horizontal) {
      const float usable = std::max(area.w - divider_px, 0.0f);
      const float w1 = std::floor(usable * node->ratio);
      const float w2 = std::max(usable - w1, 0.0f);
      return find_node_bounds(node->first.get(), target_id, {area.x, area.y, w1, area.h},
                              divider_px, out_bounds) ||
             find_node_bounds(node->second.get(), target_id,
                              {area.x + w1 + divider_px, area.y, w2, area.h}, divider_px,
                              out_bounds);
    }
    const float usable = std::max(area.h - divider_px, 0.0f);
    const float h1 = std::floor(usable * node->ratio);
    const float h2 = std::max(usable - h1, 0.0f);
    return find_node_bounds(node->first.get(), target_id, {area.x, area.y, area.w, h1}, divider_px,
                            out_bounds) ||
           find_node_bounds(node->second.get(), target_id,
                            {area.x, area.y + h1 + divider_px, area.w, h2}, divider_px, out_bounds);
  }

  static core::json::value serialize_node(const layout_node &node) {
    core::json::object o;
    o.insert_or_assign("id", core::json::value(static_cast<std::int64_t>(node.id)));
    o.insert_or_assign("split", core::json::value(node.is_split));
    if (node.is_split) {
      o.insert_or_assign("axis", core::json::value(static_cast<std::int64_t>(node.axis)));
      o.insert_or_assign("ratio_bp", core::json::value(static_cast<std::int64_t>(node.ratio * 10000.0f)));
      if (node.first)
        o.insert_or_assign("first", serialize_node(*node.first));
      if (node.second)
        o.insert_or_assign("second", serialize_node(*node.second));
    } else {
      core::json::array tabs;
      for (const auto &t : node.leaf.tabs) {
        core::json::object to;
        to.insert_or_assign("kind", core::json::value(static_cast<std::int64_t>(t.kind)));
        to.insert_or_assign("title", core::json::value(t.title));
        to.insert_or_assign("ref", core::json::value(t.target_ref));
        tabs.emplace_back(std::move(to));
      }
      o.insert_or_assign("tabs", core::json::value(std::move(tabs)));
    }
    return core::json::value(std::move(o));
  }

  std::unique_ptr<layout_node> deserialize_node(const core::json::value &v) {
    auto node = std::make_unique<layout_node>();
    node->id = static_cast<std::uint32_t>(v.int_at("id", next_id_++));
    next_id_ = std::max(next_id_, node->id + 1);
    node->is_split = v.bool_at("split", false);
    if (node->is_split) {
      node->axis = static_cast<split_axis>(v.int_at("axis", 0));
      node->ratio = std::clamp(static_cast<float>(v.int_at("ratio_bp", 5000)) / 10000.0f, 0.15f, 0.85f);
      const auto *f = v.find("first");
      const auto *s = v.find("second");
      if (!f || !s)
        return nullptr;
      node->first = deserialize_node(*f);
      node->second = deserialize_node(*s);
      if (!node->first || !node->second)
        return nullptr;
    } else {
      node->leaf.id = node->id;
      if (const auto *tabs = v.find("tabs"); tabs && tabs->is_array()) {
        for (const auto &tv : *tabs->as_array()) {
          pane_tab tab;
          tab.id = core::applet_id{"tab-" + std::to_string(next_id_++)};
          tab.kind = static_cast<applet_kind>(tv.int_at("kind", 1));
          tab.title = std::string(tv.string_at("title", "Pane"));
          tab.target_ref = std::string(tv.string_at("ref", ""));
          node->leaf.tabs.push_back(std::move(tab));
        }
      }
    }
    return node;
  }

  static layout_node *find_node(layout_node *node, std::uint32_t id) noexcept {
    if (!node)
      return nullptr;
    if (node->id == id)
      return node;
    if (!node->is_split)
      return nullptr;
    if (auto *found = find_node(node->first.get(), id))
      return found;
    return find_node(node->second.get(), id);
  }

  static const layout_node *find_node(const layout_node *node, std::uint32_t id) noexcept {
    if (!node)
      return nullptr;
    if (node->id == id)
      return node;
    if (!node->is_split)
      return nullptr;
    if (const auto *found = find_node(node->first.get(), id))
      return found;
    return find_node(node->second.get(), id);
  }

  static std::uint32_t first_leaf_id(const layout_node *node) noexcept {
    if (!node)
      return 0;
    if (!node->is_split)
      return node->id;
    return first_leaf_id(node->first.get());
  }

  static std::size_t count_leaves(const layout_node *node) noexcept {
    if (!node)
      return 0;
    if (!node->is_split)
      return 1;
    return count_leaves(node->first.get()) + count_leaves(node->second.get());
  }

  static bool close_recursive(std::unique_ptr<layout_node> &slot, std::uint32_t target_id) {
    if (!slot || !slot->is_split)
      return false;
    if (!slot->first->is_split && slot->first->id == target_id) {
      slot = std::move(slot->second);
      return true;
    }
    if (!slot->second->is_split && slot->second->id == target_id) {
      slot = std::move(slot->first);
      return true;
    }
    return close_recursive(slot->first, target_id) || close_recursive(slot->second, target_id);
  }

  void compute_recursive(const layout_node *node, rect area, float divider_px,
                         computed_layout &out) const {
    if (!node)
      return;
    if (!node->is_split) {
      out.panes.push_back(computed_pane_rect{
          .pane_id = node->id,
          .bounds = area,
          .focused = (node->id == focused_pane_),
          .maximized = false,
          .leaf = &node->leaf,
      });
      return;
    }
    if (node->axis == split_axis::horizontal) {
      const float usable = std::max(area.w - divider_px, 0.0f);
      const float w1 = std::floor(usable * node->ratio);
      const float w2 = std::max(usable - w1, 0.0f);
      const rect r1{area.x, area.y, w1, area.h};
      const rect div{area.x + w1, area.y, divider_px, area.h};
      const rect r2{area.x + w1 + divider_px, area.y, w2, area.h};
      out.dividers.push_back(computed_divider_rect{node->id, node->axis, div});
      compute_recursive(node->first.get(), r1, divider_px, out);
      compute_recursive(node->second.get(), r2, divider_px, out);
    } else {
      const float usable = std::max(area.h - divider_px, 0.0f);
      const float h1 = std::floor(usable * node->ratio);
      const float h2 = std::max(usable - h1, 0.0f);
      const rect r1{area.x, area.y, area.w, h1};
      const rect div{area.x, area.y + h1, area.w, divider_px};
      const rect r2{area.x, area.y + h1 + divider_px, area.w, h2};
      out.dividers.push_back(computed_divider_rect{node->id, node->axis, div});
      compute_recursive(node->first.get(), r1, divider_px, out);
      compute_recursive(node->second.get(), r2, divider_px, out);
    }
  }
};

}  // namespace pchat::wm

// Milestone 111: Pure C++26 headless Voyage Rich Canvas render & interaction models
// (collapsible Agent Thinking & Tool-Call Trace Cards with clickable HITL actions,
// 18-palette line-numbered Code Blocks, and Context Window Ring Meter).
export namespace pchat::wm::rich_canvas {

enum class trace_card_action : std::uint8_t {
  none = 0,
  toggle_collapse = 1,
  approve = 2,
  always_allow = 3,
  deny = 4,
};

struct thinking_trace_card {
  std::string event_id;
  std::string header_summary;
  std::string thinking_excerpt;
  std::vector<std::string> tool_lines;
  bool collapsed = true;
  bool has_pending_hitl = false;
  std::string pending_tool_name;
  std::string pending_risk_label;
  rect card_rect{};
  rect toggle_hit{};
  rect approve_hit{};
  rect always_hit{};
  rect deny_hit{};

  [[nodiscard]] trace_card_action hit_test(float px, float py) const noexcept {
    if (toggle_hit.contains(px, py))
      return trace_card_action::toggle_collapse;
    if (has_pending_hitl) {
      if (approve_hit.contains(px, py))
        return trace_card_action::approve;
      if (always_hit.contains(px, py))
        return trace_card_action::always_allow;
      if (deny_hit.contains(px, py))
        return trace_card_action::deny;
    }
    return trace_card_action::none;
  }
};

[[nodiscard]] inline thinking_trace_card build_thinking_card(
    const core::timeline_event &ev, bool collapsed, bool has_pending_hitl,
    std::string_view pending_tool, std::string_view pending_risk, rect area) {
  thinking_trace_card card;
  card.event_id = ev.id.value;
  card.collapsed = collapsed;
  card.has_pending_hitl = has_pending_hitl;
  card.pending_tool_name = std::string(pending_tool);
  card.pending_risk_label = std::string(pending_risk);
  card.card_rect = area;

  if (ev.agent_meta) {
    const auto &meta = *ev.agent_meta;
    const std::int64_t tenths = (meta.thinking_ms / 100);
    card.header_summary = "Thought " + std::to_string(tenths / 10) + "." +
                          std::to_string(tenths % 10) + "s | " +
                          std::to_string(meta.tool_calls.size()) + " tool(s) | " +
                          meta.harness_profile + " (" + meta.model_id + ")";
    card.thinking_excerpt = meta.thinking_text;
    if (card.thinking_excerpt.size() > 140u)
      card.thinking_excerpt = card.thinking_excerpt.substr(0, 137u) + "...";
    for (const auto &tc : meta.tool_calls) {
      std::string line = std::string(tc.succeeded ? "[OK] " : "[ERR] ") + tc.tool_name;
      if (!tc.arguments_summary.empty())
        line += "(" + tc.arguments_summary + ")";
      if (!tc.result_summary.empty())
        line += " -> " + tc.result_summary;
      if (tc.duration_ms > 0)
        line += " [" + std::to_string(tc.duration_ms) + "ms]";
      card.tool_lines.push_back(std::move(line));
    }
  } else {
    card.header_summary = "Agent Trace";
  }

  const float btn_h = 20.0f;
  card.toggle_hit = {area.x + std::max(area.w - 66.0f, 8.0f), area.y + 4.0f, 58.0f, btn_h};
  if (has_pending_hitl) {
    const float bar_y = area.y + std::max(area.h - 26.0f, 24.0f);
    card.approve_hit = {area.x + 8.0f, bar_y, 64.0f, 22.0f};
    card.always_hit = {area.x + 78.0f, bar_y, 64.0f, 22.0f};
    card.deny_hit = {area.x + 148.0f, bar_y, 56.0f, 22.0f};
  }
  return card;
}

struct code_span_view {
  std::string text;
  std::uint32_t color_argb = 0xFFE6E6E6u;
  core::rich_text::token_kind kind = core::rich_text::token_kind::plain;
};

struct code_line_view {
  std::uint32_t line_number = 1;
  std::string plain_text;
  std::vector<code_span_view> spans;
};

struct code_block_card {
  std::string language;
  std::string palette_name;
  std::uint32_t bg_argb = 0xFF1E1E1Eu;
  std::vector<code_line_view> lines;
  std::string raw_code;
  rect copy_hit{};

  [[nodiscard]] std::string format_numbered_preview(std::size_t max_lines = 4) const {
    std::string out;
    const std::size_t n = std::min(lines.size(), max_lines);
    for (std::size_t i = 0; i < n; ++i) {
      if (i > 0)
        out += " | ";
      out += std::to_string(lines[i].line_number) + ": " + lines[i].plain_text;
    }
    if (lines.size() > n)
      out += " (+" + std::to_string(lines.size() - n) + " more)";
    return out;
  }
};

[[nodiscard]] inline std::optional<code_block_card> build_code_block_card(
    std::string_view markdown_body, core::rich_text::syntax_palette_id palette_id,
    float width = 480.0f) {
  const std::size_t fence = markdown_body.find("```");
  if (fence == std::string_view::npos)
    return std::nullopt;
  const std::size_t nl = markdown_body.find('\n', fence + 3u);
  if (nl == std::string_view::npos)
    return std::nullopt;
  std::string lang(markdown_body.substr(fence + 3u, nl - (fence + 3u)));
  while (!lang.empty() && (lang.back() == '\r' || lang.back() == ' '))
    lang.pop_back();
  if (lang.empty())
    lang = "text";
  const std::size_t end_f = markdown_body.find("```", nl + 1u);
  const std::string_view body =
      end_f == std::string_view::npos ? markdown_body.substr(nl + 1u)
                                      : markdown_body.substr(nl + 1u, end_f - (nl + 1u));

  const auto &pal = core::rich_text::palette_for(palette_id);
  code_block_card card;
  card.language = std::move(lang);
  card.palette_name = std::string(pal.name);
  card.bg_argb = pal.bg;
  card.raw_code = std::string(body);
  card.copy_hit = {std::max(width - 68.0f, 16.0f), 4.0f, 54.0f, 18.0f};

  std::size_t pos = 0;
  std::uint32_t ln = 1;
  while (pos <= body.size() && ln <= 64u) {
    const std::size_t next_nl = body.find('\n', pos);
    std::string_view line_sv =
        next_nl == std::string_view::npos ? body.substr(pos) : body.substr(pos, next_nl - pos);
    if (!line_sv.empty() && line_sv.back() == '\r')
      line_sv.remove_suffix(1u);
    if (next_nl == std::string_view::npos && line_sv.empty() && ln > 1u)
      break;
    code_line_view cl;
    cl.line_number = ln++;
    cl.plain_text = std::string(line_sv);
    const auto toks = core::rich_text::highlight_code(card.language, line_sv);
    cl.spans.reserve(toks.size());
    for (const auto &t : toks) {
      cl.spans.push_back({t.text, core::rich_text::token_color(pal, t.kind), t.kind});
    }
    card.lines.push_back(std::move(cl));
    if (next_nl == std::string_view::npos)
      break;
    pos = next_nl + 1u;
  }
  return card;
}

enum class context_severity : std::uint8_t {
  ok = 0,
  warn = 1,
  critical = 2,
};

struct context_meter_view {
  std::uint32_t used_tokens = 0;
  std::uint32_t limit_tokens = 128000;
  float fill_ratio = 0.0f;
  int percent = 0;
  context_severity severity = context_severity::ok;
  bool compaction_recommended = false;
  std::string harness_name;
  std::string model_id;
  double estimated_cost_usd = 0.0;
  std::string compact_label;
};

[[nodiscard]] inline context_meter_view compute_context_meter(
    std::uint32_t used_tokens, std::uint32_t limit_tokens, std::string_view harness_name,
    std::string_view model_id, double estimated_cost_usd) {
  context_meter_view v;
  v.used_tokens = used_tokens;
  v.limit_tokens = std::max<std::uint32_t>(limit_tokens, 1u);
  v.fill_ratio =
      std::clamp(static_cast<float>(used_tokens) / static_cast<float>(v.limit_tokens), 0.0f, 1.0f);
  v.percent = static_cast<int>(std::lround(v.fill_ratio * 100.0f));
  if (v.percent >= 90)
    v.severity = context_severity::critical;
  else if (v.percent >= 70)
    v.severity = context_severity::warn;
  else
    v.severity = context_severity::ok;
  v.compaction_recommended = (v.percent >= 80);
  v.harness_name = std::string(harness_name);
  v.model_id = std::string(model_id);
  v.estimated_cost_usd = estimated_cost_usd;

  auto fmt_k = [](std::uint32_t n) -> std::string {
    if (n >= 1000u)
      return std::to_string(n / 1000u) + "k";
    return std::to_string(n);
  };
  const int cents = static_cast<int>(std::lround(std::max(0.0, estimated_cost_usd) * 100.0));
  const std::string cost_str = "$" + std::to_string(cents / 100) + "." +
                               (cents % 100 < 10 ? "0" : "") + std::to_string(cents % 100);
  v.compact_label = std::to_string(v.percent) + "% (" + fmt_k(v.used_tokens) + "/" +
                    fmt_k(v.limit_tokens) + ") | " + v.harness_name + " | " + cost_str;
  if (v.compaction_recommended)
    v.compact_label += " [Compact!]";
  return v;
}

class rich_canvas_state {
 public:
  bool toggle_card(std::string_view event_id, bool default_expanded = false) {
    const bool cur = is_expanded(event_id, default_expanded);
    const bool next = !cur;
    expanded_cards_.insert_or_assign(std::string(event_id), next);
    return next;
  }

  [[nodiscard]] bool is_expanded(std::string_view event_id,
                                 bool default_expanded = false) const noexcept {
    if (const auto it = expanded_cards_.find(event_id); it != expanded_cards_.end())
      return it->second;
    return default_expanded;
  }

  void set_palette(core::rich_text::syntax_palette_id id) noexcept { palette_id_ = id; }

  bool set_palette_by_name(std::string_view name) noexcept {
    std::string needle(name);
    for (char &c : needle)
      c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (std::size_t i = 0; i < core::rich_text::kVoyageSyntaxPalettes.size(); ++i) {
      std::string cand(core::rich_text::kVoyageSyntaxPalettes[i].name);
      for (char &c : cand)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      std::string slug = cand;
      for (char &c : slug)
        if (c == ' ')
          c = '_';
      if (cand == needle || slug == needle || std::to_string(i) == needle) {
        palette_id_ = static_cast<core::rich_text::syntax_palette_id>(i);
        return true;
      }
    }
    return false;
  }

  core::rich_text::syntax_palette_id cycle_palette() noexcept {
    const std::size_t next =
        (static_cast<std::size_t>(palette_id_) + 1u) % core::rich_text::kVoyageSyntaxPalettes.size();
    palette_id_ = static_cast<core::rich_text::syntax_palette_id>(next);
    return palette_id_;
  }

  [[nodiscard]] core::rich_text::syntax_palette_id palette_id() const noexcept {
    return palette_id_;
  }

  [[nodiscard]] std::string_view palette_name() const noexcept {
    return core::rich_text::palette_for(palette_id_).name;
  }

  void record_copy(std::string code) { last_copied_code_ = std::move(code); }
  [[nodiscard]] const std::string &last_copied_code() const noexcept { return last_copied_code_; }

  [[nodiscard]] std::size_t expanded_count() const noexcept {
    std::size_t n = 0;
    for (const auto &[_, exp] : expanded_cards_)
      if (exp)
        ++n;
    return n;
  }

 private:
  std::map<std::string, bool, std::less<>> expanded_cards_;
  core::rich_text::syntax_palette_id palette_id_ =
      core::rich_text::syntax_palette_id::tokyo_night;
  std::string last_copied_code_;
};

// ---------------------------------------------------------------------------
// Milestone 128: Live Skia Voyage GUI Surface Models & Hit-Testing
//                (VT100 ANSI-16 Pane, MatrixRTC/Jingle Call PiP Floating Card,
//                 and Cmd/Ctrl+K 4-Index Quick-Switcher Interactive Overlay)
// ---------------------------------------------------------------------------

[[nodiscard]] constexpr std::uint32_t ansi16_to_argb(std::uint8_t idx, bool bright = false) noexcept {
  const std::uint8_t c = static_cast<std::uint8_t>((idx & 0x0Fu) | (bright && idx < 8u ? 8u : 0u));
  switch (c) {
    case 0: return 0xFF1A1B26u;   // Black
    case 1: return 0xFFF7768Eu;   // Red
    case 2: return 0xFF9ECE6Au;   // Green
    case 3: return 0xFFE0AF68u;   // Yellow
    case 4: return 0xFF7AA2F7u;   // Blue
    case 5: return 0xFFBB9AF7u;   // Magenta
    case 6: return 0xFF7DCFFFu;   // Cyan
    case 7: return 0xFFC0CAF5u;   // White
    case 8: return 0xFF565F89u;   // Bright Black
    case 9: return 0xFFFF9E64u;   // Bright Red
    case 10: return 0xFFB9F27Cu;  // Bright Green
    case 11: return 0xFFFFD580u;  // Bright Yellow
    case 12: return 0xFF89DDFFu;  // Bright Blue
    case 13: return 0xFFD0A9F5u;  // Bright Magenta
    case 14: return 0xFFA4FFFFu;  // Bright Cyan
    default: return 0xFFFFFFFFu;  // Bright White
  }
}

struct vt100_pane_view_model {
  std::string session_name;
  std::string backend_label;
  std::string status_strip;
  std::size_t cols = 80;
  std::size_t rows = 24;
  std::vector<std::string> visible_lines;
  std::vector<std::uint32_t> line_colors;
};

[[nodiscard]] inline vt100_pane_view_model build_vt100_pane_view(
    std::string_view session_name, std::string_view backend_label, std::size_t cols,
    std::size_t rows, std::span<const std::string> raw_lines, std::size_t max_visible = 16) {
  vt100_pane_view_model out;
  out.session_name = session_name.empty() ? std::string("default") : std::string(session_name);
  out.backend_label = backend_label.empty() ? std::string("vt100") : std::string(backend_label);
  out.cols = cols;
  out.rows = rows;
  out.status_strip = "VT100 [" + out.session_name + " | " + out.backend_label + " | " +
                     std::to_string(cols) + "x" + std::to_string(rows) + "]";
  const std::size_t start =
      raw_lines.size() > max_visible ? (raw_lines.size() - max_visible) : 0u;
  for (std::size_t i = start; i < raw_lines.size(); ++i) {
    const auto &ln = raw_lines[i];
    out.visible_lines.push_back(ln);
    if (ln.starts_with("$") || ln.find("]$") != std::string::npos)
      out.line_colors.push_back(ansi16_to_argb(6, true));
    else if (ln.find("ERR") != std::string::npos || ln.find("FAIL") != std::string::npos)
      out.line_colors.push_back(ansi16_to_argb(1, true));
    else
      out.line_colors.push_back(ansi16_to_argb(2, false));
  }
  return out;
}

struct call_pip_view_model {
  bool visible = false;
  rect bounds{};
  std::string title;
  std::string metrics_line;
  rect mute_hit{};
  rect video_hit{};
  rect end_hit{};
};

[[nodiscard]] inline call_pip_view_model build_call_pip_view(
    rect viewport, bool active, std::string_view phase_label, std::size_t participants,
    std::uint32_t e2ee_epoch, bool stun_ok, std::uint32_t rtt_ms, bool muted, bool video_on) {
  call_pip_view_model m;
  m.visible = active;
  if (!active)
    return m;
  const float pw = std::min(286.0f, std::max(200.0f, viewport.w - 32.0f));
  const float ph = 92.0f;
  m.bounds = {viewport.x + viewport.w - pw - 16.0f, viewport.y + viewport.h - ph - 66.0f, pw, ph};
  m.title = "Call PiP [" + std::string(phase_label) + "] " + std::to_string(participants) + " peer(s)";
  m.metrics_line = "E2EE #" + std::to_string(e2ee_epoch) + " | STUN:" +
                   std::string(stun_ok ? "OK" : "IDLE") + " | " + std::to_string(rtt_ms) + "ms" +
                   (muted ? " | MUTED" : "") + (video_on ? " | CAM" : "");
  const float by = m.bounds.y + 56.0f;
  m.mute_hit = {m.bounds.x + 12.0f, by, 72.0f, 24.0f};
  m.video_hit = {m.bounds.x + 92.0f, by, 72.0f, 24.0f};
  m.end_hit = {m.bounds.x + 172.0f, by, 76.0f, 24.0f};
  return m;
}

[[nodiscard]] inline std::string_view hit_test_call_pip(const call_pip_view_model &m, float px,
                                                        float py) noexcept {
  if (!m.visible || !m.bounds.contains(px, py))
    return {};
  if (m.mute_hit.contains(px, py))
    return "mute";
  if (m.video_hit.contains(px, py))
    return "video";
  if (m.end_hit.contains(px, py))
    return "end";
  return "card";
}

struct quick_switch_overlay_model {
  bool visible = false;
  rect panel_bounds{};
  std::size_t selected_index = 0;
  std::vector<rect> row_hits;
};

[[nodiscard]] inline quick_switch_overlay_model layout_quick_switch_overlay(
    rect viewport, bool visible, std::size_t hit_count, std::size_t selected_index) {
  quick_switch_overlay_model m;
  m.visible = visible;
  if (!visible)
    return m;
  const std::size_t shown = std::min<std::size_t>(hit_count, 8u);
  m.selected_index = shown > 0u ? std::min(selected_index, shown - 1u) : 0u;
  const float pw = std::min(560.0f, std::max(280.0f, viewport.w - 48.0f));
  const float ph = 78.0f + static_cast<float>(shown) * 34.0f;
  m.panel_bounds = {viewport.x + (viewport.w - pw) * 0.5f, viewport.y + 68.0f, pw, ph};
  m.row_hits.reserve(shown);
  for (std::size_t i = 0; i < shown; ++i) {
    m.row_hits.push_back(
        {m.panel_bounds.x + 12.0f, m.panel_bounds.y + 62.0f + static_cast<float>(i) * 34.0f,
         pw - 24.0f, 30.0f});
  }
  return m;
}

[[nodiscard]] inline std::size_t move_quick_switch_selection(std::size_t current, int delta,
                                                             std::size_t count) noexcept {
  if (count == 0u)
    return 0u;
  const std::int64_t n = static_cast<std::int64_t>(count);
  const std::int64_t next = ((static_cast<std::int64_t>(current) + delta) % n + n) % n;
  return static_cast<std::size_t>(next);
}

[[nodiscard]] inline std::optional<std::size_t> hit_test_quick_switch(
    const quick_switch_overlay_model &m, float px, float py) noexcept {
  if (!m.visible || !m.panel_bounds.contains(px, py))
    return std::nullopt;
  for (std::size_t i = 0; i < m.row_hits.size(); ++i) {
    if (m.row_hits[i].contains(px, py))
      return i;
  }
  return std::nullopt;
}

// ---------------------------------------------------------------------------
// Milestone 153: Voyage Rich Message Card Layout Model & Hit-Testing
//                (Markdown headings/quotes/tables/code, MSC2191 LaTeX Math,
//                 Clickable Spoilers, Reply Quotes, Reaction Pills,
//                 MSC3246 Waveform Scrubber, MSC4289 Crown & MSC3489 Beacon)
// Milestone 154: Interactive E2EE SAS 7-Emoji Verification Overlay Model &
//                pchat.wm Split-Divider Drag Cursor / Drop-Zone Highlight
// ---------------------------------------------------------------------------

enum class rich_block_kind : std::uint8_t {
  plain_text = 0,
  heading = 1,
  blockquote = 2,
  table_row = 3,
  code_fence = 4,
  latex_math = 5,
};

struct rich_card_block {
  rich_block_kind kind = rich_block_kind::plain_text;
  std::string text;
  rect bounds{};
};

struct reaction_pill_hit {
  std::string key;
  std::size_t count = 0;
  bool self_reacted = false;
  rect bounds{};
};

struct rich_card_hit_result {
  std::string kind;       // "", "card", "reply", "spoiler", "reaction", "waveform"
  std::string target_id;  // reaction key or reply event_id
  float value = 0.0f;     // normalized waveform scrub position [0..1]
};

struct rich_message_card_model {
  std::string event_id;
  std::string sender_display;
  std::uint32_t sender_color_argb = 0xFF00BCD4u;
  std::vector<std::string> header_badges;  // CROWN, BEACON, SHIELD:OK, EDITED, E2EE
  rect card_bounds{};

  bool has_reply = false;
  std::string reply_to_id;
  std::string reply_preview;
  rect reply_rect{};

  bool is_spoiler = false;
  bool spoiler_revealed = false;
  std::string spoiler_reason;
  rect spoiler_rect{};

  std::vector<rich_card_block> blocks;

  bool has_waveform = false;
  std::uint32_t audio_duration_ms = 0;
  std::vector<std::uint16_t> waveform_bars;
  float scrub_progress = 0.0f;
  rect waveform_rect{};

  std::vector<reaction_pill_hit> reactions;
};

[[nodiscard]] inline rich_message_card_model build_rich_message_card(
    const core::timeline_event &ev, float max_width, float origin_y, bool is_v12_creator = false,
    bool has_live_beacon = false, std::uint32_t sender_argb = 0xFF00BCD4u) {
  rich_message_card_model card;
  card.event_id = ev.id.value;
  card.sender_display =
      ev.sender_display_name.empty() ? ev.sender.value : ev.sender_display_name;
  card.sender_color_argb = sender_argb;

  if (is_v12_creator)
    card.header_badges.emplace_back("CROWN");
  if (has_live_beacon)
    card.header_badges.emplace_back("BEACON");
  if (ev.encrypted)
    card.header_badges.emplace_back("E2EE");
  if (!ev.edit_history.empty())
    card.header_badges.emplace_back("EDITED");

  const float w = std::max(240.0f, max_width);
  const float pad_x = 12.0f;
  const float inner_w = w - pad_x * 2.0f;
  float cursor_y = origin_y + 28.0f;  // Header row (sender + badges + timestamp)

  // Reply quote strip
  if (ev.reply_to && !ev.reply_to->value.empty()) {
    card.has_reply = true;
    card.reply_to_id = ev.reply_to->value;
    card.reply_preview = "Replying to " + ev.reply_to->value;
    card.reply_rect = {pad_x, cursor_y, inner_w, 24.0f};
    cursor_y += 28.0f;
  }

  // Clickable spoiler shield
  if (ev.spoiler) {
    card.is_spoiler = true;
    card.spoiler_revealed = ev.spoiler_revealed;
    card.spoiler_reason = ev.spoiler_reason.empty() ? "Spoiler (click to reveal)" : ev.spoiler_reason;
    card.spoiler_rect = {pad_x, cursor_y, inner_w, 26.0f};
    cursor_y += 30.0f;
  }

  // Parse body lines into rich blocks (heading, quote, table, code fence, MSC2191 math, plain)
  if (!card.is_spoiler || card.spoiler_revealed) {
    std::size_t pos = 0;
    bool in_code = false;
    while (pos <= ev.body.size()) {
      const std::size_t nl = ev.body.find('\n', pos);
      const std::string_view line =
          nl == std::string::npos ? std::string_view(ev.body).substr(pos)
                                  : std::string_view(ev.body).substr(pos, nl - pos);
      rich_card_block blk;
      if (line.starts_with("```")) {
        in_code = !in_code;
        blk.kind = rich_block_kind::code_fence;
        blk.text = std::string(line);
        blk.bounds = {pad_x, cursor_y, inner_w, 20.0f};
        cursor_y += 22.0f;
      } else if (in_code) {
        blk.kind = rich_block_kind::code_fence;
        blk.text = std::string(line);
        blk.bounds = {pad_x, cursor_y, inner_w, 18.0f};
        cursor_y += 20.0f;
      } else if (line.starts_with("$$") || line.find("data-mx-maths") != std::string_view::npos) {
        blk.kind = rich_block_kind::latex_math;
        blk.text = std::string(line);
        blk.bounds = {pad_x, cursor_y, inner_w, 28.0f};
        cursor_y += 32.0f;
      } else if (line.starts_with("# ") || line.starts_with("## ") || line.starts_with("### ")) {
        blk.kind = rich_block_kind::heading;
        blk.text = std::string(line);
        blk.bounds = {pad_x, cursor_y, inner_w, 26.0f};
        cursor_y += 28.0f;
      } else if (line.starts_with("> ")) {
        blk.kind = rich_block_kind::blockquote;
        blk.text = std::string(line.substr(2));
        blk.bounds = {pad_x + 8.0f, cursor_y, inner_w - 8.0f, 22.0f};
        cursor_y += 24.0f;
      } else if (line.size() >= 3u && line.front() == '|' && line.back() == '|') {
        blk.kind = rich_block_kind::table_row;
        blk.text = std::string(line);
        blk.bounds = {pad_x, cursor_y, inner_w, 22.0f};
        cursor_y += 24.0f;
      } else {
        blk.kind = rich_block_kind::plain_text;
        blk.text = std::string(line);
        blk.bounds = {pad_x, cursor_y, inner_w, 20.0f};
        cursor_y += 22.0f;
      }
      card.blocks.push_back(std::move(blk));
      if (nl == std::string::npos)
        break;
      pos = nl + 1u;
    }
  }

  // MSC3246 voice note waveform scrubber bar
  if (ev.attachment && !ev.attachment->waveform.empty()) {
    card.has_waveform = true;
    card.audio_duration_ms = ev.attachment->duration_ms;
    card.waveform_bars = ev.attachment->waveform;
    card.waveform_rect = {pad_x, cursor_y, std::min(320.0f, inner_w), 34.0f};
    cursor_y += 40.0f;
  }

  // Reaction pills row with exact per-pill hit-test boxes
  if (!ev.reactions.empty()) {
    float rx = pad_x;
    for (const auto &rg : ev.reactions) {
      const float pill_w =
          std::max(44.0f, static_cast<float>(rg.key.size()) * 7.5f + 26.0f);
      if (rx + pill_w > w - pad_x && rx > pad_x) {
        rx = pad_x;
        cursor_y += 26.0f;
      }
      card.reactions.push_back(
          {rg.key, rg.senders.size(), rg.self_reacted, {rx, cursor_y, pill_w, 22.0f}});
      rx += pill_w + 6.0f;
    }
    cursor_y += 28.0f;
  }

  card.card_bounds = {0.0f, origin_y, w, std::max(48.0f, cursor_y - origin_y + 8.0f)};
  return card;
}

[[nodiscard]] inline rich_card_hit_result hit_test_rich_message_card(
    const rich_message_card_model &card, float px, float py) noexcept {
  if (!card.card_bounds.contains(px, py))
    return {};
  if (card.has_reply && card.reply_rect.contains(px, py))
    return {"reply", card.reply_to_id, 0.0f};
  if (card.is_spoiler && card.spoiler_rect.contains(px, py))
    return {"spoiler", card.event_id, card.spoiler_revealed ? 0.0f : 1.0f};
  if (card.has_waveform && card.waveform_rect.contains(px, py)) {
    const float prog =
        card.waveform_rect.w > 1.0f
            ? std::clamp((px - card.waveform_rect.x) / card.waveform_rect.w, 0.0f, 1.0f)
            : 0.0f;
    return {"waveform", card.event_id, prog};
  }
  for (const auto &pill : card.reactions) {
    if (pill.bounds.contains(px, py))
      return {"reaction", pill.key, static_cast<float>(pill.count)};
  }
  return {"card", card.event_id, 0.0f};
}

// Milestone 154: Interactive E2EE SAS 7-Emoji Verification Modal View Model.
struct sas_emoji_tile {
  std::string label;
  rect bounds{};
};

struct sas_modal_view_model {
  bool visible = false;
  rect panel_bounds{};
  std::string title;
  std::string peer_subtitle;
  std::string status_text;
  std::vector<sas_emoji_tile> tiles;  // Up to 7 SAS emoji verification tiles (4+3 grid)
  rect match_btn{};
  rect mismatch_btn{};
  rect cancel_btn{};
};

[[nodiscard]] inline std::vector<std::string> split_sas_emoji_tokens(std::string_view preview) {
  std::vector<std::string> out;
  std::size_t pos = 0;
  while (pos < preview.size() && out.size() < 7u) {
    while (pos < preview.size() && (preview[pos] == ' ' || preview[pos] == '|' || preview[pos] == ','))
      ++pos;
    if (pos >= preview.size())
      break;
    std::size_t end = preview.find_first_of("|,", pos);
    if (end == std::string_view::npos) {
      // Fallback: whitespace-separated tokens when no '|' separator is present
      end = preview.find(' ', pos);
      if (end == std::string_view::npos)
        end = preview.size();
    }
    std::string tok(preview.substr(pos, end - pos));
    while (!tok.empty() && tok.back() == ' ')
      tok.pop_back();
    if (!tok.empty())
      out.push_back(std::move(tok));
    pos = end + 1u;
  }
  return out;
}

[[nodiscard]] inline sas_modal_view_model build_sas_modal_view(
    rect viewport, bool active, std::string_view peer_user, std::string_view peer_device,
    std::span<const std::string> seven_emojis, std::string_view status_text = {}) {
  sas_modal_view_model m;
  m.visible = active;
  if (!active)
    return m;
  const float pw = std::min(520.0f, std::max(320.0f, viewport.w - 36.0f));
  const float ph = 264.0f;
  m.panel_bounds = {viewport.x + (viewport.w - pw) * 0.5f,
                    viewport.y + std::max(48.0f, (viewport.h - ph) * 0.35f), pw, ph};
  m.title = "Verify Device (SAS v1 -- 7 Symbols)";
  m.peer_subtitle = std::string(peer_user.empty() ? "@peer:matrix" : peer_user) + " [" +
                    std::string(peer_device.empty() ? "DEVICE" : peer_device) + "]";
  m.status_text = status_text.empty() ? "Confirm all 7 symbols match on both devices"
                                      : std::string(status_text);

  const std::size_t count = std::min<std::size_t>(seven_emojis.size(), 7u);
  const float tile_w = (pw - 56.0f) / 4.0f;
  const float tile_h = 44.0f;
  for (std::size_t i = 0; i < count; ++i) {
    const std::size_t row = i < 4u ? 0u : 1u;
    const std::size_t col = i < 4u ? i : (i - 4u);
    const float row_offset = (row == 1u) ? (tile_w * 0.5f) : 0.0f;
    m.tiles.push_back({seven_emojis[i],
                       {m.panel_bounds.x + 16.0f + row_offset + static_cast<float>(col) * (tile_w + 8.0f),
                        m.panel_bounds.y + 78.0f + static_cast<float>(row) * (tile_h + 10.0f),
                        tile_w, tile_h}});
  }

  const float by = m.panel_bounds.y + ph - 44.0f;
  m.match_btn = {m.panel_bounds.x + 16.0f, by, 148.0f, 30.0f};
  m.mismatch_btn = {m.panel_bounds.x + 174.0f, by, 128.0f, 30.0f};
  m.cancel_btn = {m.panel_bounds.x + pw - 92.0f, by, 76.0f, 30.0f};
  return m;
}

[[nodiscard]] inline std::string_view hit_test_sas_modal(const sas_modal_view_model &m, float px,
                                                         float py) noexcept {
  if (!m.visible || !m.panel_bounds.contains(px, py))
    return {};
  if (m.match_btn.contains(px, py))
    return "match";
  if (m.mismatch_btn.contains(px, py))
    return "mismatch";
  if (m.cancel_btn.contains(px, py))
    return "cancel";
  for (const auto &t : m.tiles) {
    if (t.bounds.contains(px, py))
      return "tile";
  }
  return "card";
}

// Milestone 154: Quasi-WM Split-Divider Drag Cursor & Live Drop-Zone Highlight Model.
enum class wm_cursor_kind : std::uint8_t {
  arrow = 0,
  resize_ew = 1,
  resize_ns = 2,
  grab_split = 3,
};

[[nodiscard]] constexpr std::string_view wm_cursor_name(wm_cursor_kind c) noexcept {
  switch (c) {
    case wm_cursor_kind::arrow:
      return "arrow";
    case wm_cursor_kind::resize_ew:
      return "resize-ew";
    case wm_cursor_kind::resize_ns:
      return "resize-ns";
    case wm_cursor_kind::grab_split:
      return "grab-split";
  }
  return "arrow";
}

struct wm_drag_visual_model {
  wm_cursor_kind cursor = wm_cursor_kind::arrow;
  std::uint32_t hovered_divider_id = 0;
  rect divider_highlight{};
  bool drop_zone_active = false;
  std::uint32_t drop_target_pane_id = 0;
  std::string drop_quadrant;  // left, right, top, bottom, center
  rect drop_zone_rect{};
};

[[nodiscard]] inline wm_drag_visual_model compute_wm_drag_visual(
    const wm::computed_layout &layout, float px, float py, bool dragging_pane,
    float divider_hit_slop = 4.0f) {
  wm_drag_visual_model out;
  for (const auto &d : layout.dividers) {
    const rect expanded{d.bounds.x - divider_hit_slop, d.bounds.y - divider_hit_slop,
                        d.bounds.w + divider_hit_slop * 2.0f, d.bounds.h + divider_hit_slop * 2.0f};
    if (expanded.contains(px, py)) {
      out.hovered_divider_id = d.split_node_id;
      out.divider_highlight = d.bounds;
      out.cursor = (d.axis == wm::split_axis::horizontal) ? wm_cursor_kind::resize_ew
                                                          : wm_cursor_kind::resize_ns;
      return out;
    }
  }
  if (!dragging_pane)
    return out;

  out.cursor = wm_cursor_kind::grab_split;
  for (const auto &p : layout.panes) {
    if (!p.bounds.contains(px, py))
      continue;
    out.drop_zone_active = true;
    out.drop_target_pane_id = p.pane_id;
    const float rx = (p.bounds.w > 1.0f) ? ((px - p.bounds.x) / p.bounds.w) : 0.5f;
    const float ry = (p.bounds.h > 1.0f) ? ((py - p.bounds.y) / p.bounds.h) : 0.5f;
    if (rx < 0.25f) {
      out.drop_quadrant = "left";
      out.drop_zone_rect = {p.bounds.x, p.bounds.y, p.bounds.w * 0.5f, p.bounds.h};
    } else if (rx > 0.75f) {
      out.drop_quadrant = "right";
      out.drop_zone_rect = {p.bounds.x + p.bounds.w * 0.5f, p.bounds.y, p.bounds.w * 0.5f, p.bounds.h};
    } else if (ry < 0.25f) {
      out.drop_quadrant = "top";
      out.drop_zone_rect = {p.bounds.x, p.bounds.y, p.bounds.w, p.bounds.h * 0.5f};
    } else if (ry > 0.75f) {
      out.drop_quadrant = "bottom";
      out.drop_zone_rect = {p.bounds.x, p.bounds.y + p.bounds.h * 0.5f, p.bounds.w, p.bounds.h * 0.5f};
    } else {
      out.drop_quadrant = "center";
      out.drop_zone_rect = p.bounds;
    }
    break;
  }
  return out;
}

[[nodiscard]] inline std::string serialize_rich_ui_v2_json(
    const rich_message_card_model &card, const sas_modal_view_model &sas,
    const wm_drag_visual_model &drag) {
  core::json::object root;
  root.insert_or_assign("voyage_rich_ui_v2", core::json::value(true));
  root.insert_or_assign("card_blocks",
                        core::json::value(static_cast<std::int64_t>(card.blocks.size())));
  root.insert_or_assign("card_badges",
                        core::json::value(static_cast<std::int64_t>(card.header_badges.size())));
  root.insert_or_assign("card_reactions",
                        core::json::value(static_cast<std::int64_t>(card.reactions.size())));
  root.insert_or_assign("card_has_waveform", core::json::value(card.has_waveform));
  root.insert_or_assign("card_is_spoiler", core::json::value(card.is_spoiler));
  root.insert_or_assign("sas_modal_visible", core::json::value(sas.visible));
  root.insert_or_assign("sas_emoji_tiles",
                        core::json::value(static_cast<std::int64_t>(sas.tiles.size())));
  root.insert_or_assign("wm_cursor", core::json::value(std::string(wm_cursor_name(drag.cursor))));
  root.insert_or_assign("wm_drop_zone_active", core::json::value(drag.drop_zone_active));
  root.insert_or_assign("wm_drop_quadrant", core::json::value(drag.drop_quadrant));
  return core::json::dump_canonical(core::json::value(std::move(root)));
}

// ---------------------------------------------------------------------------
// Milestone 167: Voyage Accessibility Semantic Tree (ARIA/VoiceOver/TalkBack)
//                & Customizable Modal Keymap Engine (Default / Vim / Emacs)
// ---------------------------------------------------------------------------

enum class a11y_role : std::uint8_t {
  window = 0,
  navigation = 1,
  list = 2,
  list_item = 3,
  region = 4,
  button = 5,
  text_input = 6,
  dialog = 7,
  alert = 8,
};

[[nodiscard]] constexpr std::string_view a11y_role_name(a11y_role r) noexcept {
  switch (r) {
    case a11y_role::window:
      return "window";
    case a11y_role::navigation:
      return "navigation";
    case a11y_role::list:
      return "list";
    case a11y_role::list_item:
      return "list-item";
    case a11y_role::region:
      return "region";
    case a11y_role::button:
      return "button";
    case a11y_role::text_input:
      return "text-input";
    case a11y_role::dialog:
      return "dialog";
    case a11y_role::alert:
      return "alert";
  }
  return "region";
}

struct a11y_node {
  std::uint32_t id = 0;
  a11y_role role = a11y_role::region;
  std::string label;
  std::string hint;
  rect bounds{};
  bool focusable = false;
  bool focused = false;
  std::vector<std::uint32_t> children;
};

[[nodiscard]] inline std::vector<a11y_node> build_a11y_tree(
    const wm::computed_layout &layout, std::string_view active_room_name,
    bool sas_modal_open = false) {
  std::vector<a11y_node> nodes;
  a11y_node root;
  root.id = 1;
  root.role = a11y_role::window;
  root.label = "Progressive Chat (" +
               std::string(active_room_name.empty() ? "Workspace" : active_room_name) + ")";
  root.bounds = {0.0f, 0.0f, 1280.0f, 800.0f};

  std::uint32_t next_id = 2;
  for (const auto &p : layout.panes) {
    a11y_node pn;
    pn.id = next_id++;
    pn.role = a11y_role::region;
    pn.label = (p.leaf && p.leaf->current_tab()) ? p.leaf->current_tab()->title
                                                 : ("Pane " + std::to_string(p.pane_id));
    pn.hint = "Focusable workspace pane";
    pn.bounds = p.bounds;
    pn.focusable = true;
    pn.focused = p.focused;
    root.children.push_back(pn.id);
    nodes.push_back(std::move(pn));
  }

  a11y_node composer;
  composer.id = next_id++;
  composer.role = a11y_role::text_input;
  composer.label = "Message Composer";
  composer.hint = "Type message or / command";
  composer.focusable = true;
  root.children.push_back(composer.id);
  nodes.push_back(std::move(composer));

  if (sas_modal_open) {
    a11y_node dlg;
    dlg.id = next_id++;
    dlg.role = a11y_role::dialog;
    dlg.label = "SAS 7-Emoji Device Verification";
    dlg.hint = "Compare 7 symbols and choose Match or Mismatch";
    dlg.focusable = true;
    dlg.focused = true;
    root.children.push_back(dlg.id);
    nodes.push_back(std::move(dlg));
  }

  nodes.insert(nodes.begin(), std::move(root));
  return nodes;
}

[[nodiscard]] inline std::string serialize_a11y_tree_json(std::span<const a11y_node> nodes) {
  core::json::object root;
  root.insert_or_assign("node_count", core::json::value(static_cast<std::int64_t>(nodes.size())));
  core::json::array arr;
  for (const auto &n : nodes) {
    core::json::object o;
    o.insert_or_assign("id", core::json::value(static_cast<std::int64_t>(n.id)));
    o.insert_or_assign("role", core::json::value(std::string(a11y_role_name(n.role))));
    o.insert_or_assign("label", core::json::value(n.label));
    o.insert_or_assign("focusable", core::json::value(n.focusable));
    o.insert_or_assign("focused", core::json::value(n.focused));
    arr.emplace_back(std::move(o));
  }
  root.insert_or_assign("nodes", core::json::value(std::move(arr)));
  return core::json::dump_canonical(core::json::value(std::move(root)));
}

enum class keymap_profile : std::uint8_t {
  voyage_default = 0,
  vim_modal = 1,
  emacs_chords = 2,
};

[[nodiscard]] constexpr std::string_view keymap_profile_name(keymap_profile p) noexcept {
  switch (p) {
    case keymap_profile::voyage_default:
      return "default";
    case keymap_profile::vim_modal:
      return "vim";
    case keymap_profile::emacs_chords:
      return "emacs";
  }
  return "default";
}

struct key_binding {
  std::string chord;
  std::string action;
  std::string context = "global";  // global, normal, insert, timeline
};

class keymap_engine {
 public:
  keymap_engine() { load_profile(keymap_profile::voyage_default); }

  void load_profile(keymap_profile p) {
    profile_ = p;
    bindings_.clear();
    // Shared core shortcuts
    bind("Ctrl+K", "quick_switch", "global");
    bind("Ctrl+Shift+H", "workspace_hub", "global");
    bind("Ctrl+T", "new_pane_tab", "global");
    bind("Alt+1", "focus_pane_1", "global");
    bind("Alt+2", "focus_pane_2", "global");
    bind("Ctrl+F", "search_bm25", "global");

    if (p == keymap_profile::vim_modal) {
      bind("g g", "scroll_top", "normal");
      bind("G", "scroll_bottom", "normal");
      bind("j", "next_message", "normal");
      bind("k", "prev_message", "normal");
      bind("i", "enter_insert_composer", "normal");
      bind("Ctrl+W v", "split_vertical", "normal");
      bind("Ctrl+W s", "split_horizontal", "normal");
    } else if (p == keymap_profile::emacs_chords) {
      bind("C-x 3", "split_vertical", "global");
      bind("C-x 2", "split_horizontal", "global");
      bind("M-x", "quick_switch", "global");
      bind("C-s", "search_bm25", "global");
      bind("C-n", "next_message", "global");
      bind("C-p", "prev_message", "global");
    } else {
      bind("Ctrl+\\", "split_vertical", "global");
      bind("Ctrl+Shift+\\", "split_horizontal", "global");
      bind("Alt+Down", "next_unread", "global");
    }
  }

  void bind(std::string chord, std::string action, std::string context = "global") {
    bindings_.push_back({std::move(chord), std::move(action), std::move(context)});
  }

  [[nodiscard]] std::optional<std::string> resolve(std::string_view chord,
                                                   std::string_view context = "global") const {
    // Prefer context-specific match, then fall back to global
    for (auto it = bindings_.rbegin(); it != bindings_.rend(); ++it) {
      if (it->chord == chord && it->context == context)
        return it->action;
    }
    if (context != "global") {
      for (auto it = bindings_.rbegin(); it != bindings_.rend(); ++it) {
        if (it->chord == chord && it->context == "global")
          return it->action;
      }
    }
    return std::nullopt;
  }

  [[nodiscard]] std::vector<std::string> detect_conflicts() const {
    std::map<std::string, std::size_t, std::less<>> counts;
    for (const auto &b : bindings_)
      ++counts[b.context + "::" + b.chord];
    std::vector<std::string> conflicts;
    for (const auto &[k, n] : counts) {
      if (n > 1u)
        conflicts.push_back(k);
    }
    return conflicts;
  }

  [[nodiscard]] keymap_profile profile() const noexcept { return profile_; }
  [[nodiscard]] std::size_t binding_count() const noexcept { return bindings_.size(); }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("profile", core::json::value(std::string(keymap_profile_name(profile_))));
    root.insert_or_assign("bindings",
                          core::json::value(static_cast<std::int64_t>(bindings_.size())));
    root.insert_or_assign("conflicts",
                          core::json::value(static_cast<std::int64_t>(detect_conflicts().size())));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  keymap_profile profile_ = keymap_profile::voyage_default;
  std::vector<key_binding> bindings_;
};

// ============================================================================
// M197-M198: Live Timeline Scroll Viewport & Voyage Compact Reply/Edit Context
// ============================================================================

struct timeline_viewport_state {
  std::size_t scroll_offset_from_bottom = 0;
  std::size_t page_size = 12;
  std::size_t unread_below = 0;

  void scroll_by(int delta_up, std::size_t total_events) noexcept {
    const std::size_t max_off = (total_events > page_size) ? (total_events - page_size) : 0u;
    if (delta_up > 0) {
      const std::size_t add = static_cast<std::size_t>(delta_up);
      scroll_offset_from_bottom =
          (scroll_offset_from_bottom + add > max_off) ? max_off : (scroll_offset_from_bottom + add);
    } else if (delta_up < 0) {
      const std::size_t sub = static_cast<std::size_t>(-delta_up);
      scroll_offset_from_bottom =
          (sub >= scroll_offset_from_bottom) ? 0u : (scroll_offset_from_bottom - sub);
    }
    if (scroll_offset_from_bottom == 0u)
      unread_below = 0u;
  }

  void on_new_events(std::size_t count) noexcept {
    if (count == 0u)
      return;
    if (scroll_offset_from_bottom > 0u) {
      scroll_offset_from_bottom += count;
      unread_below += count;
    }
  }

  void jump_to_latest() noexcept {
    scroll_offset_from_bottom = 0u;
    unread_below = 0u;
  }

  [[nodiscard]] bool is_scrolled_up() const noexcept { return scroll_offset_from_bottom > 0u; }

  [[nodiscard]] std::pair<std::size_t, std::size_t> visible_range(
      std::size_t total_events, std::size_t window_cap) const noexcept {
    if (total_events == 0u || window_cap == 0u)
      return {0u, 0u};
    const std::size_t eff_off =
        std::min(scroll_offset_from_bottom, total_events > 1u ? total_events - 1u : 0u);
    const std::size_t end = total_events - eff_off;
    const std::size_t start = (end > window_cap) ? (end - window_cap) : 0u;
    return {start, end};
  }

  [[nodiscard]] std::string serialize_json(std::size_t total_events) const {
    const auto [start, end] = visible_range(total_events, page_size);
    core::json::object root;
    root.insert_or_assign("total_events",
                          core::json::value(static_cast<std::int64_t>(total_events)));
    root.insert_or_assign(
        "scroll_offset", core::json::value(static_cast<std::int64_t>(scroll_offset_from_bottom)));
    root.insert_or_assign("unread_below",
                          core::json::value(static_cast<std::int64_t>(unread_below)));
    root.insert_or_assign("scrolled_up", core::json::value(is_scrolled_up()));
    root.insert_or_assign("visible_start", core::json::value(static_cast<std::int64_t>(start)));
    root.insert_or_assign("visible_end", core::json::value(static_cast<std::int64_t>(end)));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }
};

enum class composer_context_mode : std::uint8_t {
  none = 0,
  reply = 1,
  edit = 2,
  thread_reply = 3,
};

struct composer_context_state {
  composer_context_mode mode = composer_context_mode::none;
  std::string room_id;
  std::string target_event_id;
  std::string sender_preview;
  std::string body_preview;

  void begin_reply(std::string rid, std::string eid, std::string sender, std::string preview,
                   bool as_thread = false) {
    mode = as_thread ? composer_context_mode::thread_reply : composer_context_mode::reply;
    room_id = std::move(rid);
    target_event_id = std::move(eid);
    sender_preview = std::move(sender);
    body_preview = std::move(preview);
  }

  void begin_edit(std::string rid, std::string eid, std::string original_body) {
    mode = composer_context_mode::edit;
    room_id = std::move(rid);
    target_event_id = std::move(eid);
    sender_preview = "You";
    body_preview = std::move(original_body);
  }

  void clear() {
    mode = composer_context_mode::none;
    room_id.clear();
    target_event_id.clear();
    sender_preview.clear();
    body_preview.clear();
  }

  [[nodiscard]] bool active() const noexcept { return mode != composer_context_mode::none; }

  [[nodiscard]] std::string summary_banner() const {
    if (!active())
      return {};
    std::string snippet = body_preview;
    for (char &c : snippet)
      if (c == '\n' || c == '\r')
        c = ' ';
    if (snippet.size() > 64u)
      snippet = snippet.substr(0, 61u) + "...";
    if (mode == composer_context_mode::edit)
      return "Editing " + target_event_id + ": " + snippet;
    if (mode == composer_context_mode::thread_reply)
      return "Thread reply to " + sender_preview + ": " + snippet;
    return "Replying to " + sender_preview + ": " + snippet;
  }

  [[nodiscard]] std::string serialize_json() const {
    const char *mname = (mode == composer_context_mode::reply)          ? "reply"
                        : (mode == composer_context_mode::edit)         ? "edit"
                        : (mode == composer_context_mode::thread_reply) ? "thread_reply"
                                                                        : "none";
    core::json::object root;
    root.insert_or_assign("active", core::json::value(active()));
    root.insert_or_assign("mode", core::json::value(std::string(mname)));
    root.insert_or_assign("room_id", core::json::value(room_id));
    root.insert_or_assign("target_event_id", core::json::value(target_event_id));
    root.insert_or_assign("sender", core::json::value(sender_preview));
    root.insert_or_assign("banner", core::json::value(summary_banner()));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }
};

// ============================================================================
// M199: Categorized Voyage Emoji & MSC2545 Custom Emote Picker Model with MRU
// ============================================================================

struct emoji_picker_item {
  std::string shortcode;
  std::string label;
  std::string category;
};

class emoji_picker_model {
 public:
  emoji_picker_model() {
    items_ = {
        {":+1:", "+1", "Reactions"},         {":heart:", "Heart", "Reactions"},
        {":fire:", "Fire", "Reactions"},     {":eyes:", "Eyes", "Reactions"},
        {":tada:", "Tada", "Reactions"},     {":100:", "100", "Reactions"},
        {":rocket:", "Rocket", "Dev/AI"},    {":brain:", "Brain", "Dev/AI"},
        {":robot:", "Agent", "Dev/AI"},      {":bug:", "Bug", "Dev/AI"},
        {":wrench:", "Tool", "Dev/AI"},      {":zap:", "Fast", "Dev/AI"},
        {":check:", "OK", "Status"},         {":warn:", "Warn", "Status"},
        {":lock:", "E2EE", "Status"},        {":shield:", "PQ", "Status"},
        {":radio:", "Radio", "Matrix"},      {":globe:", "Web", "Matrix"},
        {":star:", "Pin", "Matrix"},         {":wave:", "Wave", "Matrix"},
    };
  }

  void add_custom_emote(std::string shortcode, std::string label) {
    if (shortcode.empty())
      return;
    for (auto &it : items_) {
      if (it.shortcode == shortcode) {
        it.label = std::move(label);
        return;
      }
    }
    items_.push_back({std::move(shortcode), std::move(label), "Matrix"});
  }

  void record_use(std::string_view shortcode) {
    if (shortcode.empty())
      return;
    std::string sc(shortcode);
    recent_.erase(std::remove(recent_.begin(), recent_.end(), sc), recent_.end());
    recent_.insert(recent_.begin(), std::move(sc));
    if (recent_.size() > 8u)
      recent_.resize(8u);
  }

  [[nodiscard]] std::vector<emoji_picker_item> query(std::string_view category = "",
                                                     std::string_view filter_text = "",
                                                     std::size_t limit = 12u) const {
    auto lower = [](std::string_view sv) {
      std::string s;
      s.reserve(sv.size());
      for (char c : sv)
        s.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
      return s;
    };
    const std::string cat_l = lower(category);
    const std::string q_l = lower(filter_text);
    std::vector<emoji_picker_item> out;
    if (cat_l == "recent") {
      for (const auto &rc : recent_) {
        for (const auto &it : items_) {
          if (it.shortcode == rc) {
            if (q_l.empty() || lower(it.shortcode).find(q_l) != std::string::npos ||
                lower(it.label).find(q_l) != std::string::npos) {
              out.push_back(it);
            }
            break;
          }
        }
        if (out.size() >= limit)
          break;
      }
      return out;
    }
    for (const auto &it : items_) {
      if (!cat_l.empty() && cat_l != "all" && lower(it.category) != cat_l)
        continue;
      if (!q_l.empty() && lower(it.shortcode).find(q_l) == std::string::npos &&
          lower(it.label).find(q_l) == std::string::npos) {
        continue;
      }
      out.push_back(it);
      if (out.size() >= limit)
        break;
    }
    return out;
  }

  [[nodiscard]] const std::vector<std::string> &recent() const noexcept { return recent_; }

  [[nodiscard]] std::string serialize_json(std::string_view category = "",
                                           std::string_view filter_text = "") const {
    const auto matched = query(category, filter_text, 16u);
    core::json::object root;
    root.insert_or_assign("category", core::json::value(std::string(category)));
    root.insert_or_assign("recent_count",
                          core::json::value(static_cast<std::int64_t>(recent_.size())));
    root.insert_or_assign("count", core::json::value(static_cast<std::int64_t>(matched.size())));
    core::json::array arr;
    for (const auto &it : matched) {
      core::json::object o;
      o.insert_or_assign("shortcode", core::json::value(it.shortcode));
      o.insert_or_assign("label", core::json::value(it.label));
      o.insert_or_assign("category", core::json::value(it.category));
      arr.emplace_back(std::move(o));
    }
    root.insert_or_assign("items", core::json::value(std::move(arr)));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  std::vector<emoji_picker_item> items_;
  std::vector<std::string> recent_;
};

// ============================================================================
// M205-M206: Live Inline Rich Cards (MSC2191 LaTeX Math, Markdown Pipe Tables
//            & Interactive MSC3246 12-Bar Voice Note Waveform Scrubber)
// ============================================================================

enum class rich_inline_card_kind : std::uint8_t {
  none = 0,
  latex_math = 1,
  markdown_table = 2,
  voice_waveform = 3,
};

struct inline_rich_card_view {
  rich_inline_card_kind kind = rich_inline_card_kind::none;
  std::string header;
  std::vector<std::string> lines;
  std::array<float, 12> waveform_12{};
  std::uint32_t duration_ms = 0;
  bool playing = false;
  float playhead = 0.0f;
};

[[nodiscard]] inline std::array<float, 12> downsample_msc3246_waveform_12(
    const std::vector<std::uint16_t> &raw, std::string_view fallback_seed) noexcept {
  std::array<float, 12> out{};
  if (!raw.empty()) {
    for (std::size_t b = 0; b < 12u; ++b) {
      const std::size_t s0 = (b * raw.size()) / 12u;
      const std::size_t s1 = std::max(s0 + 1u, ((b + 1u) * raw.size()) / 12u);
      std::uint32_t acc = 0;
      std::size_t cnt = 0;
      for (std::size_t k = s0; k < s1 && k < raw.size(); ++k) {
        acc += raw[k];
        ++cnt;
      }
      const float avg = cnt > 0u ? (static_cast<float>(acc) / static_cast<float>(cnt * 1024u)) : 0.2f;
      out[b] = std::clamp(avg, 0.12f, 1.0f);
    }
    return out;
  }
  std::uint32_t h = 2166136261u;
  for (unsigned char c : fallback_seed)
    h = (h ^ c) * 16777619u;
  for (std::size_t b = 0; b < 12u; ++b) {
    h = h * 1664525u + 1013904223u;
    const float v = 0.18f + 0.78f * static_cast<float>((h >> 16) & 0xFFu) / 255.0f;
    out[b] = std::clamp(v, 0.15f, 0.98f);
  }
  return out;
}

[[nodiscard]] inline inline_rich_card_view build_inline_rich_card(
    const core::timeline_event &ev, std::string_view playing_voice_id = {},
    float playhead = 0.0f) {
  inline_rich_card_view out;
  if (ev.kind == core::message_kind::redacted)
    return out;

  // 1. MSC3246 Voice Note Waveform Card
  const bool is_audio_att =
      ev.attachment && (ev.attachment->mimetype.starts_with("audio/") ||
                        !ev.attachment->waveform.empty());
  const bool is_voice_text = ev.body.starts_with("[Voice");
  if (is_audio_att || is_voice_text) {
    out.kind = rich_inline_card_kind::voice_waveform;
    out.duration_ms = ev.attachment ? ev.attachment->duration_ms : 4200u;
    if (out.duration_ms == 0u)
      out.duration_ms = 4000u;
    out.waveform_12 = downsample_msc3246_waveform_12(
        ev.attachment ? ev.attachment->waveform : std::vector<std::uint16_t>{}, ev.id.value);
    out.playing = (!playing_voice_id.empty() && playing_voice_id == ev.id.value);
    out.playhead = out.playing ? std::clamp(playhead, 0.0f, 1.0f) : 0.0f;
    const std::uint32_t secs = out.duration_ms / 1000u;
    out.header = "MSC3246 Voice Note (" + std::to_string(secs / 60u) + ":" +
                 (secs % 60u < 10u ? "0" : "") + std::to_string(secs % 60u) + ")";
    return out;
  }

  // 2. MSC2191 LaTeX / Math Block Card ($$...$$ or inline $...$ with TeX operator)
  if (const auto d0 = ev.body.find("$$"); d0 != std::string::npos) {
    if (const auto d1 = ev.body.find("$$", d0 + 2u); d1 != std::string::npos && d1 > d0 + 2u) {
      out.kind = rich_inline_card_kind::latex_math;
      out.header = "MSC2191 LaTeX Display Math";
      std::string expr = ev.body.substr(d0 + 2u, d1 - d0 - 2u);
      for (char &c : expr)
        if (c == '\n' || c == '\r')
          c = ' ';
      out.lines.push_back(std::move(expr));
      return out;
    }
  }
  if (const auto s0 = ev.body.find('$'); s0 != std::string::npos) {
    if (const auto s1 = ev.body.find('$', s0 + 1u); s1 != std::string::npos && s1 > s0 + 2u) {
      const std::string expr = ev.body.substr(s0 + 1u, s1 - s0 - 1u);
      if (expr.find('\\') != std::string::npos || expr.find('^') != std::string::npos ||
          expr.find('_') != std::string::npos) {
        out.kind = rich_inline_card_kind::latex_math;
        out.header = "MSC2191 LaTeX Math";
        out.lines.push_back(expr);
        return out;
      }
    }
  }

  // 3. Markdown Pipe Table Card (| Col1 | Col2 |\n| --- | --- |)
  if (ev.body.find('|') != std::string::npos && ev.body.find("---") != std::string::npos) {
    std::vector<std::string> raw_rows;
    std::size_t pos = 0;
    while (pos <= ev.body.size()) {
      const auto nl = ev.body.find('\n', pos);
      std::string ln =
          (nl == std::string::npos) ? ev.body.substr(pos) : ev.body.substr(pos, nl - pos);
      while (!ln.empty() && (ln.front() == ' ' || ln.front() == '\r'))
        ln.erase(ln.begin());
      while (!ln.empty() && (ln.back() == ' ' || ln.back() == '\r'))
        ln.pop_back();
      if (ln.size() >= 3u && ln.front() == '|' && ln.back() == '|')
        raw_rows.push_back(std::move(ln));
      if (nl == std::string::npos)
        break;
      pos = nl + 1u;
    }
    if (raw_rows.size() >= 3u && raw_rows[1].find("---") != std::string::npos) {
      out.kind = rich_inline_card_kind::markdown_table;
      out.header = "Markdown Table (" + std::to_string(raw_rows.size() - 2u) + " row(s))";
      out.lines.push_back(raw_rows[0]);
      out.lines.push_back(raw_rows[2]);
      return out;
    }
  }

  return out;
}

// ============================================================================
// M207: Power-Level Sorted Room Members Roster & Presence View Model
// ============================================================================

struct room_roster_entry {
  std::string user_id;
  std::string display_name;
  std::int32_t power_level = 0;
  bool is_creator = false;
  std::string role_badge;      // "CREATOR", "ADMIN", "MOD", "USER"
  std::string presence_badge;  // "ON", "AWAY", "BUSY", "OFF"
};

[[nodiscard]] inline std::vector<room_roster_entry> build_room_roster(
    const core::room_summary &room,
    const std::map<std::string, core::user_presence, std::less<>> &presences,
    std::string_view filter = "", std::size_t limit = 32u) {
  auto lower = [](std::string_view sv) {
    std::string s;
    s.reserve(sv.size());
    for (char c : sv)
      s.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return s;
  };
  const std::string fl = lower(filter);
  std::vector<room_roster_entry> out;
  out.reserve(room.members.size());
  for (const auto &[uid, dname] : room.members) {
    if (!fl.empty() && lower(uid).find(fl) == std::string::npos &&
        lower(dname).find(fl) == std::string::npos) {
      continue;
    }
    room_roster_entry e;
    e.user_id = uid;
    e.display_name = dname.empty() ? uid : dname;
    e.is_creator = room.powers.is_privileged_creator(uid);
    e.power_level = room.powers.level_of(uid);
    if (e.is_creator)
      e.role_badge = "CREATOR";
    else if (e.power_level >= 100)
      e.role_badge = "ADMIN";
    else if (e.power_level >= 50)
      e.role_badge = "MOD";
    else
      e.role_badge = "USER";
    e.presence_badge = "OFF";
    if (const auto pit = presences.find(uid); pit != presences.end()) {
      switch (pit->second.status) {
        case core::presence_kind::online:
          e.presence_badge = "ON";
          break;
        case core::presence_kind::away:
          e.presence_badge = "AWAY";
          break;
        case core::presence_kind::busy:
          e.presence_badge = "BUSY";
          break;
        default:
          e.presence_badge = "OFF";
          break;
      }
    }
    out.push_back(std::move(e));
  }
  std::sort(out.begin(), out.end(), [](const room_roster_entry &a, const room_roster_entry &b) {
    if (a.is_creator != b.is_creator)
      return a.is_creator > b.is_creator;
    if (a.power_level != b.power_level)
      return a.power_level > b.power_level;
    return a.display_name < b.display_name;
  });
  if (out.size() > limit)
    out.resize(limit);
  return out;
}

[[nodiscard]] inline std::string serialize_room_roster_json(
    const core::room_summary &room,
    const std::map<std::string, core::user_presence, std::less<>> &presences,
    std::string_view filter = "", std::size_t limit = 32u) {
  const auto roster = build_room_roster(room, presences, filter, limit);
  core::json::object root;
  root.insert_or_assign("room_id", core::json::value(room.id.value));
  root.insert_or_assign("room_name", core::json::value(room.name));
  root.insert_or_assign("pinned_count",
                        core::json::value(static_cast<std::int64_t>(room.pinned_events.size())));
  root.insert_or_assign("count", core::json::value(static_cast<std::int64_t>(roster.size())));
  core::json::array arr;
  for (const auto &m : roster) {
    core::json::object o;
    o.insert_or_assign("user_id", core::json::value(m.user_id));
    o.insert_or_assign("name", core::json::value(m.display_name));
    o.insert_or_assign("power_level", core::json::value(static_cast<std::int64_t>(m.power_level)));
    o.insert_or_assign("role", core::json::value(m.role_badge));
    o.insert_or_assign("presence", core::json::value(m.presence_badge));
    arr.emplace_back(std::move(o));
  }
  root.insert_or_assign("members", core::json::value(std::move(arr)));
  return core::json::dump_canonical(core::json::value(std::move(root)));
}

// ============================================================================
// M209-M210: Live Composer Attachment Staging Tray (BlurHash + E2EE) &
//            Real-Time Markdown / Secret / Bidi Composer Draft Preview
// ============================================================================

struct staged_attachment {
  std::string id;
  std::string filename;
  std::string mimetype;
  std::uint64_t size_bytes = 0;
  std::string blurhash_dc_hex = "00BCD4";
  bool encrypt_e2ee = true;
};

class composer_attachment_tray {
 public:
  [[nodiscard]] static std::string infer_mimetype(std::string_view filename) {
    auto ends = [&](std::string_view ext) {
      return filename.size() >= ext.size() &&
             filename.substr(filename.size() - ext.size()) == ext;
    };
    if (ends(".png")) return "image/png";
    if (ends(".jpg") || ends(".jpeg")) return "image/jpeg";
    if (ends(".webp")) return "image/webp";
    if (ends(".ogg") || ends(".opus")) return "audio/ogg";
    if (ends(".mp3")) return "audio/mpeg";
    if (ends(".mp4")) return "video/mp4";
    if (ends(".pdf")) return "application/pdf";
    if (ends(".cc") || ends(".h") || ends(".md") || ends(".txt")) return "text/plain";
    return "application/octet-stream";
  }

  bool stage(std::string filename, std::uint64_t size_bytes, bool encrypt_e2ee = true,
             std::string blurhash_dc = "00BCD4") {
    if (filename.empty() || items_.size() >= 4u)
      return false;
    staged_attachment a;
    a.id = "att-" + std::to_string(++next_id_);
    a.filename = std::move(filename);
    a.mimetype = infer_mimetype(a.filename);
    a.size_bytes = size_bytes;
    a.blurhash_dc_hex = std::move(blurhash_dc);
    a.encrypt_e2ee = encrypt_e2ee;
    items_.push_back(std::move(a));
    return true;
  }

  bool remove(std::string_view id) {
    const auto old = items_.size();
    std::erase_if(items_, [&](const staged_attachment &a) { return a.id == id; });
    return items_.size() < old;
  }

  void toggle_all_e2ee() {
    default_e2ee_ = !default_e2ee_;
    for (auto &a : items_)
      a.encrypt_e2ee = default_e2ee_;
  }

  void clear() { items_.clear(); }

  [[nodiscard]] bool default_e2ee() const noexcept { return default_e2ee_; }
  [[nodiscard]] const std::vector<staged_attachment> &items() const noexcept { return items_; }
  [[nodiscard]] bool empty() const noexcept { return items_.empty(); }

  [[nodiscard]] std::string compact_summary() const {
    if (items_.empty())
      return {};
    std::string out = "Staged (" + std::to_string(items_.size()) +
                      (default_e2ee_ ? " E2EE): " : " Plain): ");
    for (std::size_t i = 0; i < items_.size(); ++i) {
      if (i > 0u)
        out += ", ";
      out += items_[i].filename;
    }
    return out;
  }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("count", core::json::value(static_cast<std::int64_t>(items_.size())));
    root.insert_or_assign("default_e2ee", core::json::value(default_e2ee_));
    core::json::array arr;
    for (const auto &a : items_) {
      core::json::object o;
      o.insert_or_assign("id", core::json::value(a.id));
      o.insert_or_assign("filename", core::json::value(a.filename));
      o.insert_or_assign("mimetype", core::json::value(a.mimetype));
      o.insert_or_assign("size_bytes", core::json::value(static_cast<std::int64_t>(a.size_bytes)));
      o.insert_or_assign("blurhash_dc", core::json::value(a.blurhash_dc_hex));
      o.insert_or_assign("e2ee", core::json::value(a.encrypt_e2ee));
      arr.emplace_back(std::move(o));
    }
    root.insert_or_assign("items", core::json::value(std::move(arr)));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  std::uint64_t next_id_ = 0;
  bool default_e2ee_ = true;
  std::vector<staged_attachment> items_;
};

struct markdown_draft_preview {
  std::size_t char_count = 0;
  std::size_t est_tokens = 0;
  bool has_code = false;
  bool has_math = false;
  bool has_table = false;
  bool has_quote = false;
  bool has_mention = false;
  bool has_secret_warning = false;
  std::string badge_strip;

  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("chars", core::json::value(static_cast<std::int64_t>(char_count)));
    root.insert_or_assign("est_tokens", core::json::value(static_cast<std::int64_t>(est_tokens)));
    root.insert_or_assign("has_code", core::json::value(has_code));
    root.insert_or_assign("has_math", core::json::value(has_math));
    root.insert_or_assign("has_table", core::json::value(has_table));
    root.insert_or_assign("has_quote", core::json::value(has_quote));
    root.insert_or_assign("has_mention", core::json::value(has_mention));
    root.insert_or_assign("secret_warning", core::json::value(has_secret_warning));
    root.insert_or_assign("badges", core::json::value(badge_strip));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }
};

[[nodiscard]] inline markdown_draft_preview analyze_markdown_draft(std::string_view draft) {
  markdown_draft_preview p;
  p.char_count = draft.size();
  p.est_tokens = (draft.size() + 3u) / 4u;
  p.has_code = (draft.find("```") != std::string_view::npos ||
                draft.find('`') != std::string_view::npos);
  p.has_math = (draft.find("$$") != std::string_view::npos ||
                (draft.find('$') != std::string_view::npos &&
                 draft.find('\\') != std::string_view::npos));
  p.has_table = (draft.find('|') != std::string_view::npos &&
                 draft.find("---") != std::string_view::npos);
  p.has_quote = (draft.starts_with("> ") || draft.find("\n> ") != std::string_view::npos);
  p.has_mention = (draft.find('@') != std::string_view::npos);
  p.has_secret_warning =
      (draft.find("sk-") != std::string_view::npos ||
       draft.find("ghp_") != std::string_view::npos ||
       draft.find("BEGIN PRIVATE KEY") != std::string_view::npos);

  auto add = [&](std::string_view b) {
    if (!p.badge_strip.empty())
      p.badge_strip += " ";
    p.badge_strip += b;
  };
  if (p.has_code) add("[CODE]");
  if (p.has_math) add("[MATH]");
  if (p.has_table) add("[TABLE]");
  if (p.has_quote) add("[QUOTE]");
  if (p.has_mention) add("[@]");
  if (p.has_secret_warning) add("[!SECRET]");
  if (p.badge_strip.empty() && !draft.empty())
    p.badge_strip = std::to_string(p.char_count) + "c / ~" + std::to_string(p.est_tokens) + "tok";
  return p;
}

// ============================================================================
// M213-M214: Hierarchical MSC1772 Nested Space Tree (Cascading Unreads + Reorder)
//            & Interactive MatrixRTC/WebRTC Live Call Grid (VAD + Simulcast Q/H/F)
// ============================================================================

struct space_tree_item {
  std::string id;
  std::string name;
  std::string icon_label;
  std::string parent_id;
  std::uint32_t depth = 0;
  bool has_children = false;
  bool expanded = true;
  std::size_t direct_room_count = 0;
  std::uint32_t total_unread = 0;
  std::uint32_t total_highlights = 0;
};

class space_tree_model {
 public:
  void rebuild(const core::chat_store &store) {
    // Preserve custom drag-reorder order for existing spaces and append any new ones.
    std::vector<std::string> next_order;
    std::set<std::string, std::less<>> present;
    for (const auto &sp : store.spaces)
      present.insert(sp.id.value);
    for (const auto &id : order_) {
      if (present.contains(id))
        next_order.push_back(id);
    }
    for (const auto &sp : store.spaces) {
      if (std::find(next_order.begin(), next_order.end(), sp.id.value) == next_order.end())
        next_order.push_back(sp.id.value);
    }
    order_ = std::move(next_order);

    std::map<std::string, const core::space_node *, std::less<>> by_id;
    for (const auto &sp : store.spaces)
      by_id.insert_or_assign(sp.id.value, &sp);

    // Direct room & unread aggregation per space.
    struct agg {
      std::size_t direct_rooms = 0;
      std::uint32_t unread = 0;
      std::uint32_t highlights = 0;
      std::vector<std::string> children;
    };
    std::map<std::string, agg, std::less<>> aggs;
    for (const auto &sp : store.spaces) {
      auto &a = aggs[sp.id.value];
      a.unread += sp.unread_count;
      a.highlights += sp.highlight_count;
    }
    for (const auto &rm : store.rooms) {
      std::set<std::string, std::less<>> parents;
      for (const auto &ps : rm.parent_spaces)
        parents.insert(ps.value);
      for (const auto &sp : store.spaces) {
        if (std::find(sp.child_rooms.begin(), sp.child_rooms.end(), rm.id) != sp.child_rooms.end())
          parents.insert(sp.id.value);
      }
      for (const auto &pid : parents) {
        if (auto it = aggs.find(pid); it != aggs.end()) {
          ++it->second.direct_rooms;
          it->second.unread += rm.unread_count;
          it->second.highlights += rm.highlight_count;
        }
      }
    }

    std::vector<std::string> roots;
    for (const auto &id : order_) {
      const auto *sp = by_id.at(id);
      if (sp->parent && !sp->parent->value.empty() && by_id.contains(sp->parent->value) &&
          sp->parent->value != id) {
        aggs[sp->parent->value].children.push_back(id);
      } else {
        roots.push_back(id);
      }
    }

    items_.clear();
    std::set<std::string, std::less<>> visited;
    auto dfs = [&](auto &self, const std::string &id, std::uint32_t depth,
                   bool ancestor_collapsed) -> std::pair<std::uint32_t, std::uint32_t> {
      if (visited.contains(id))
        return {0u, 0u};
      visited.insert(id);
      const auto *sp = by_id.at(id);
      const auto &a = aggs.at(id);
      const bool exp = !collapsed_.contains(id);

      const std::size_t idx = items_.size();
      if (!ancestor_collapsed) {
        space_tree_item it;
        it.id = sp->id.value;
        it.name = sp->name;
        it.icon_label = sp->icon_label;
        it.parent_id = sp->parent ? sp->parent->value : std::string{};
        it.depth = depth;
        it.has_children = !a.children.empty();
        it.expanded = exp;
        it.direct_room_count = a.direct_rooms;
        it.total_unread = a.unread;
        it.total_highlights = a.highlights;
        items_.push_back(std::move(it));
      }

      std::uint32_t sum_u = a.unread;
      std::uint32_t sum_h = a.highlights;
      for (const auto &cid : a.children) {
        const auto [cu, ch] = self(self, cid, depth + 1u, ancestor_collapsed || !exp);
        sum_u += cu;
        sum_h += ch;
      }
      if (!ancestor_collapsed) {
        items_[idx].total_unread = sum_u;
        items_[idx].total_highlights = sum_h;
      }
      return {sum_u, sum_h};
    };

    for (const auto &rid : roots)
      (void)dfs(dfs, rid, 0u, false);
  }

  bool toggle_expand(std::string_view space_id) {
    const std::string key(space_id);
    if (collapsed_.contains(key)) {
      collapsed_.erase(key);
      return true;
    }
    collapsed_.insert(key);
    return false;
  }

  bool move_space(std::size_t from_idx, std::size_t to_idx) {
    if (from_idx >= order_.size() || to_idx >= order_.size() || from_idx == to_idx)
      return false;
    std::string moved = std::move(order_[from_idx]);
    order_.erase(order_.begin() + static_cast<std::ptrdiff_t>(from_idx));
    order_.insert(order_.begin() + static_cast<std::ptrdiff_t>(to_idx), std::move(moved));
    return true;
  }

  [[nodiscard]] const std::vector<space_tree_item> &visible_items() const noexcept { return items_; }
  [[nodiscard]] const std::vector<std::string> &order() const noexcept { return order_; }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("total_spaces",
                          core::json::value(static_cast<std::int64_t>(order_.size())));
    root.insert_or_assign("visible_count",
                          core::json::value(static_cast<std::int64_t>(items_.size())));
    core::json::array arr;
    for (const auto &it : items_) {
      core::json::object o;
      o.insert_or_assign("id", core::json::value(it.id));
      o.insert_or_assign("name", core::json::value(it.name));
      o.insert_or_assign("icon", core::json::value(it.icon_label));
      o.insert_or_assign("parent", core::json::value(it.parent_id));
      o.insert_or_assign("depth", core::json::value(static_cast<std::int64_t>(it.depth)));
      o.insert_or_assign("has_children", core::json::value(it.has_children));
      o.insert_or_assign("expanded", core::json::value(it.expanded));
      o.insert_or_assign("direct_rooms",
                         core::json::value(static_cast<std::int64_t>(it.direct_room_count)));
      o.insert_or_assign("total_unread",
                         core::json::value(static_cast<std::int64_t>(it.total_unread)));
      o.insert_or_assign("total_highlights",
                         core::json::value(static_cast<std::int64_t>(it.total_highlights)));
      arr.emplace_back(std::move(o));
    }
    root.insert_or_assign("items", core::json::value(std::move(arr)));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  std::vector<std::string> order_;
  std::set<std::string, std::less<>> collapsed_;
  std::vector<space_tree_item> items_;
};

struct call_grid_participant {
  std::string user_id;
  std::string display_name;
  bool muted = false;
  bool video_on = false;
  bool screen_sharing = false;
  float speaking_db = -60.0f;  // > -35 dBFS when unmuted => VAD active speaker
};

struct call_grid_tile {
  std::string user_id;
  std::string display_name;
  rect bounds{};
  bool active_speaker = false;
  bool muted = false;
  bool video_on = false;
  bool screen_sharing = false;
  float speaking_db = -60.0f;
};

class call_grid_model {
 public:
  bool set_simulcast_layer(std::string_view layer) {
    if (layer == "q" || layer == "Q") {
      simulcast_layer_ = "q";
      return true;
    }
    if (layer == "h" || layer == "H") {
      simulcast_layer_ = "h";
      return true;
    }
    if (layer == "f" || layer == "F") {
      simulcast_layer_ = "f";
      return true;
    }
    return false;
  }

  [[nodiscard]] const std::string &simulcast_layer() const noexcept { return simulcast_layer_; }

  [[nodiscard]] std::string simulcast_label() const {
    if (simulcast_layer_ == "q") return "Q 180p";
    if (simulcast_layer_ == "f") return "F 720p";
    return "H 360p";
  }

  [[nodiscard]] std::vector<call_grid_tile> compute_layout(
      const std::vector<call_grid_participant> &peers, rect area, float gap = 8.0f) const {
    std::vector<call_grid_tile> tiles;
    const std::size_t n = std::min<std::size_t>(peers.size(), 9u);
    if (n == 0u)
      return tiles;

    std::size_t cols = 1u;
    std::size_t rows = 1u;
    if (n == 1u) {
      cols = 1u;
      rows = 1u;
    } else if (n == 2u) {
      cols = 2u;
      rows = 1u;
    } else if (n <= 4u) {
      cols = 2u;
      rows = 2u;
    } else if (n <= 6u) {
      cols = 3u;
      rows = 2u;
    } else {
      cols = 3u;
      rows = 3u;
    }

    // Identify single loudest unmuted VAD active speaker (> -35.0 dBFS).
    std::size_t speaker_idx = n;
    float best_db = -35.0f;
    for (std::size_t i = 0; i < n; ++i) {
      if (!peers[i].muted && peers[i].speaking_db > best_db) {
        best_db = peers[i].speaking_db;
        speaker_idx = i;
      }
    }

    const float cell_w =
        std::max(1.0f, (area.w - gap * static_cast<float>(cols + 1u)) / static_cast<float>(cols));
    const float cell_h =
        std::max(1.0f, (area.h - gap * static_cast<float>(rows + 1u)) / static_cast<float>(rows));

    tiles.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
      const std::size_t c = i % cols;
      const std::size_t r = i / cols;
      call_grid_tile t;
      t.user_id = peers[i].user_id;
      t.display_name = peers[i].display_name.empty() ? peers[i].user_id : peers[i].display_name;
      t.bounds = {area.x + gap + static_cast<float>(c) * (cell_w + gap),
                  area.y + gap + static_cast<float>(r) * (cell_h + gap), cell_w, cell_h};
      t.active_speaker = (i == speaker_idx);
      t.muted = peers[i].muted;
      t.video_on = peers[i].video_on;
      t.screen_sharing = peers[i].screen_sharing;
      t.speaking_db = peers[i].speaking_db;
      tiles.push_back(std::move(t));
    }
    return tiles;
  }

  [[nodiscard]] std::string serialize_json(
      const std::vector<call_grid_participant> &peers,
      rect area = {0.0f, 0.0f, 960.0f, 540.0f}) const {
    const auto tiles = compute_layout(peers, area);
    std::string active_spk;
    for (const auto &t : tiles) {
      if (t.active_speaker) {
        active_spk = t.user_id;
        break;
      }
    }
    core::json::object root;
    root.insert_or_assign("simulcast_layer", core::json::value(simulcast_layer_));
    root.insert_or_assign("simulcast_label", core::json::value(simulcast_label()));
    root.insert_or_assign("active_speaker", core::json::value(active_spk));
    root.insert_or_assign("tile_count",
                          core::json::value(static_cast<std::int64_t>(tiles.size())));
    core::json::array arr;
    for (const auto &t : tiles) {
      core::json::object o;
      o.insert_or_assign("user_id", core::json::value(t.user_id));
      o.insert_or_assign("name", core::json::value(t.display_name));
      o.insert_or_assign("x", core::json::value(static_cast<std::int64_t>(t.bounds.x)));
      o.insert_or_assign("y", core::json::value(static_cast<std::int64_t>(t.bounds.y)));
      o.insert_or_assign("w", core::json::value(static_cast<std::int64_t>(t.bounds.w)));
      o.insert_or_assign("h", core::json::value(static_cast<std::int64_t>(t.bounds.h)));
      o.insert_or_assign("active_speaker", core::json::value(t.active_speaker));
      o.insert_or_assign("muted", core::json::value(t.muted));
      o.insert_or_assign("video", core::json::value(t.video_on));
      o.insert_or_assign("screen", core::json::value(t.screen_sharing));
      arr.emplace_back(std::move(o));
    }
    root.insert_or_assign("tiles", core::json::value(std::move(arr)));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  std::string simulcast_layer_ = "h";
};

// ============================================================================
// M219-M220: Interactive Rich Media Lightbox (Gallery/Zoom/Rotate/BlurHash/E2EE)
//            & MSC4095 Encrypted OpenGraph Link Preview Card Builder (Bidi-Safe)
// ============================================================================

struct media_gallery_item {
  std::string event_id;
  std::string mxc_url;
  std::string filename;
  std::string mimetype;
  std::string blurhash;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint64_t size_bytes = 0;
  bool encrypted = false;
  bool exif_stripped = true;
};

class media_lightbox_model {
 public:
  bool open_from_timeline(const std::vector<core::timeline_event> &tl,
                          std::string_view event_id = "") {
    gallery_.clear();
    for (const auto &ev : tl) {
      if (!ev.attachment)
        continue;
      const auto &att = *ev.attachment;
      media_gallery_item it;
      it.event_id = ev.id.value;
      it.mxc_url = att.mxc_url;
      it.filename = att.filename.empty() ? "attachment" : att.filename;
      it.mimetype = att.mimetype.empty() ? "application/octet-stream" : att.mimetype;
      it.blurhash = att.blurhash;
      it.width = att.width;
      it.height = att.height;
      it.size_bytes = att.size_bytes;
      it.encrypted = att.encrypted;
      it.exif_stripped = true;
      gallery_.push_back(std::move(it));
    }
    if (gallery_.empty()) {
      open_ = false;
      return false;
    }
    index_ = gallery_.size() - 1u;
    if (!event_id.empty()) {
      for (std::size_t i = 0; i < gallery_.size(); ++i) {
        if (gallery_[i].event_id == event_id) {
          index_ = i;
          break;
        }
      }
    }
    zoom_ = 1.0f;
    rotation_deg_ = 0;
    open_ = true;
    return true;
  }

  void open_single(media_gallery_item item) {
    gallery_.clear();
    gallery_.push_back(std::move(item));
    index_ = 0u;
    zoom_ = 1.0f;
    rotation_deg_ = 0;
    open_ = true;
  }

  void close() noexcept { open_ = false; }

  void zoom_by(float delta) noexcept { zoom_ = std::clamp(zoom_ + delta, 0.5f, 4.0f); }
  void zoom_in() noexcept { zoom_by(0.25f); }
  void zoom_out() noexcept { zoom_by(-0.25f); }
  void rotate_cw() noexcept { rotation_deg_ = (rotation_deg_ + 90) % 360; }

  void step(int delta) noexcept {
    if (gallery_.empty())
      return;
    const std::size_t n = gallery_.size();
    if (delta >= 0) {
      index_ = (index_ + static_cast<std::size_t>(delta)) % n;
    } else {
      const std::size_t back = static_cast<std::size_t>(-delta) % n;
      index_ = (index_ + n - back) % n;
    }
    zoom_ = 1.0f;
    rotation_deg_ = 0;
  }

  [[nodiscard]] bool is_open() const noexcept { return open_ && !gallery_.empty(); }
  [[nodiscard]] float zoom() const noexcept { return zoom_; }
  [[nodiscard]] int rotation_deg() const noexcept { return rotation_deg_; }
  [[nodiscard]] std::size_t index() const noexcept { return index_; }
  [[nodiscard]] std::size_t total() const noexcept { return gallery_.size(); }

  [[nodiscard]] const media_gallery_item *current() const noexcept {
    if (!is_open())
      return nullptr;
    return &gallery_[std::min(index_, gallery_.size() - 1u)];
  }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("open", core::json::value(is_open()));
    root.insert_or_assign("index", core::json::value(static_cast<std::int64_t>(index_)));
    root.insert_or_assign("total", core::json::value(static_cast<std::int64_t>(gallery_.size())));
    root.insert_or_assign("zoom_pct",
                          core::json::value(static_cast<std::int64_t>(zoom_ * 100.0f + 0.5f)));
    root.insert_or_assign("rotation_deg",
                          core::json::value(static_cast<std::int64_t>(rotation_deg_)));
    if (const auto *cur = current()) {
      root.insert_or_assign("event_id", core::json::value(cur->event_id));
      root.insert_or_assign("mxc_url", core::json::value(cur->mxc_url));
      root.insert_or_assign("filename", core::json::value(cur->filename));
      root.insert_or_assign("mimetype", core::json::value(cur->mimetype));
      root.insert_or_assign("blurhash", core::json::value(cur->blurhash));
      root.insert_or_assign("encrypted", core::json::value(cur->encrypted));
      root.insert_or_assign("exif_stripped", core::json::value(cur->exif_stripped));
      root.insert_or_assign("dimensions",
                            core::json::value(std::to_string(cur->width) + "x" +
                                              std::to_string(cur->height)));
    }
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  bool open_ = false;
  std::size_t index_ = 0;
  float zoom_ = 1.0f;
  int rotation_deg_ = 0;
  std::vector<media_gallery_item> gallery_;
};

struct link_preview_card_view {
  bool valid = false;
  std::string url;
  std::string host;
  std::string title;
  std::string description;
  std::string site_name;
  std::string badge;  // "[E2EE Preview]" or "[OpenGraph]"
  bool embedded_encrypted = false;

  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("valid", core::json::value(valid));
    root.insert_or_assign("url", core::json::value(url));
    root.insert_or_assign("host", core::json::value(host));
    root.insert_or_assign("title", core::json::value(title));
    root.insert_or_assign("description", core::json::value(description));
    root.insert_or_assign("site_name", core::json::value(site_name));
    root.insert_or_assign("badge", core::json::value(badge));
    root.insert_or_assign("embedded_encrypted", core::json::value(embedded_encrypted));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }
};

[[nodiscard]] inline link_preview_card_view build_link_preview_card(
    const core::timeline_event &ev) {
  auto strip_bidi = [](std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (std::size_t i = 0; i < sv.size(); ++i) {
      const unsigned char c = static_cast<unsigned char>(sv[i]);
      // Strip UTF-8 bidi override sequences (E2 80 AA..AE, E2 81 A6..A9).
      if (i + 2u < sv.size() && c == 0xE2u) {
        const unsigned char b1 = static_cast<unsigned char>(sv[i + 1u]);
        const unsigned char b2 = static_cast<unsigned char>(sv[i + 2u]);
        if ((b1 == 0x80u && b2 >= 0xAAu && b2 <= 0xAEu) ||
            (b1 == 0x81u && b2 >= 0xA6u && b2 <= 0xA9u)) {
          i += 2u;
          continue;
        }
      }
      out.push_back(sv[i]);
    }
    return out;
  };
  auto extract_host = [](std::string_view u) {
    const auto scheme = u.find("://");
    const std::size_t start = (scheme == std::string_view::npos) ? 0u : (scheme + 3u);
    std::size_t end = u.find_first_of("/?#", start);
    if (end == std::string_view::npos)
      end = u.size();
    return std::string(u.substr(start, end - start));
  };

  link_preview_card_view card;
  if (!ev.previews.empty()) {
    const auto &pv = ev.previews.front();
    card.valid = !pv.url.empty();
    card.url = strip_bidi(pv.url);
    card.host = extract_host(card.url);
    card.title = strip_bidi(pv.title.empty() ? card.host : pv.title);
    card.description = strip_bidi(pv.description);
    card.site_name = strip_bidi(pv.site_name.empty() ? card.host : pv.site_name);
    card.embedded_encrypted = pv.embedded_encrypted;
    card.badge = pv.embedded_encrypted ? "[E2EE Preview]" : "[OpenGraph]";
  } else {
    const auto pos = ev.body.find("https://");
    if (pos != std::string::npos) {
      std::size_t end = pos;
      while (end < ev.body.size() && !std::isspace(static_cast<unsigned char>(ev.body[end])) &&
             ev.body[end] != ')' && ev.body[end] != '>' && ev.body[end] != '"') {
        ++end;
      }
      card.url = strip_bidi(std::string_view(ev.body).substr(pos, end - pos));
      card.host = extract_host(card.url);
      if (!card.host.empty()) {
        card.valid = true;
        card.title = card.host;
        card.site_name = card.host;
        card.description = card.url;
        card.embedded_encrypted = ev.encrypted;
        card.badge = ev.encrypted ? "[E2EE Preview]" : "[OpenGraph]";
      }
    }
  }
  if (card.title.size() > 72u)
    card.title = card.title.substr(0, 69u) + "...";
  if (card.description.size() > 110u)
    card.description = card.description.substr(0, 107u) + "...";
  return card;
}

// M222: Compute clamped timeline scroll_offset_from_bottom to jump directly to a target event.
[[nodiscard]] inline std::optional<std::size_t> compute_event_scroll_offset(
    const std::vector<core::timeline_event> &tl, std::string_view event_id,
    std::size_t visible_rows = 8u) noexcept {
  for (std::size_t i = 0; i < tl.size(); ++i) {
    if (tl[i].id.value == event_id) {
      const std::size_t from_end = tl.size() - 1u - i;
      const std::size_t max_off = (tl.size() > visible_rows) ? (tl.size() - visible_rows) : 0u;
      return std::min(from_end, max_off);
    }
  }
  return std::nullopt;
}

// ============================================================================
// M223: Pure C++26 Side-by-Side Unified Diff Alignment Engine (Code Review)
// ============================================================================

enum class diff_row_kind : std::uint8_t {
  hunk = 0,
  context = 1,
  removed = 2,
  added = 3,
  modified = 4,
};

struct side_by_side_diff_row {
  diff_row_kind kind = diff_row_kind::context;
  std::uint32_t left_line = 0;
  std::string left_text;
  std::uint32_t right_line = 0;
  std::string right_text;
};

struct side_by_side_diff_view {
  std::size_t added_count = 0;
  std::size_t removed_count = 0;
  std::size_t hunk_count = 0;
  std::vector<side_by_side_diff_row> rows;

  [[nodiscard]] std::string serialize_json(std::size_t limit = 64u) const {
    auto kind_str = [](diff_row_kind k) -> std::string {
      switch (k) {
        case diff_row_kind::hunk: return "hunk";
        case diff_row_kind::context: return "context";
        case diff_row_kind::removed: return "removed";
        case diff_row_kind::added: return "added";
        case diff_row_kind::modified: return "modified";
      }
      return "context";
    };
    core::json::object root;
    root.insert_or_assign("added", core::json::value(static_cast<std::int64_t>(added_count)));
    root.insert_or_assign("removed", core::json::value(static_cast<std::int64_t>(removed_count)));
    root.insert_or_assign("hunks", core::json::value(static_cast<std::int64_t>(hunk_count)));
    root.insert_or_assign("row_count", core::json::value(static_cast<std::int64_t>(rows.size())));
    core::json::array arr;
    for (std::size_t i = 0; i < rows.size() && i < limit; ++i) {
      const auto &r = rows[i];
      core::json::object o;
      o.insert_or_assign("kind", core::json::value(kind_str(r.kind)));
      o.insert_or_assign("lno", core::json::value(static_cast<std::int64_t>(r.left_line)));
      o.insert_or_assign("left", core::json::value(r.left_text));
      o.insert_or_assign("rno", core::json::value(static_cast<std::int64_t>(r.right_line)));
      o.insert_or_assign("right", core::json::value(r.right_text));
      arr.emplace_back(std::move(o));
    }
    root.insert_or_assign("rows", core::json::value(std::move(arr)));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }
};

[[nodiscard]] inline side_by_side_diff_view build_side_by_side_diff(std::string_view unified_diff) {
  side_by_side_diff_view out;
  std::vector<std::string_view> lines;
  std::size_t pos = 0;
  while (pos < unified_diff.size()) {
    const std::size_t nl = unified_diff.find('\n', pos);
    std::string_view ln = (nl == std::string_view::npos) ? unified_diff.substr(pos)
                                                         : unified_diff.substr(pos, nl - pos);
    if (!ln.empty() && ln.back() == '\r')
      ln.remove_suffix(1u);
    lines.push_back(ln);
    pos = (nl == std::string_view::npos) ? unified_diff.size() : (nl + 1u);
  }

  std::uint32_t lno = 1u;
  std::uint32_t rno = 1u;
  std::vector<std::pair<std::uint32_t, std::string>> pending_rem;
  std::vector<std::pair<std::uint32_t, std::string>> pending_add;

  auto flush_changes = [&]() {
    const std::size_t n = std::max(pending_rem.size(), pending_add.size());
    for (std::size_t i = 0; i < n; ++i) {
      side_by_side_diff_row row;
      const bool has_l = i < pending_rem.size();
      const bool has_r = i < pending_add.size();
      if (has_l && has_r) {
        row.kind = diff_row_kind::modified;
        row.left_line = pending_rem[i].first;
        row.left_text = std::move(pending_rem[i].second);
        row.right_line = pending_add[i].first;
        row.right_text = std::move(pending_add[i].second);
      } else if (has_l) {
        row.kind = diff_row_kind::removed;
        row.left_line = pending_rem[i].first;
        row.left_text = std::move(pending_rem[i].second);
      } else {
        row.kind = diff_row_kind::added;
        row.right_line = pending_add[i].first;
        row.right_text = std::move(pending_add[i].second);
      }
      out.rows.push_back(std::move(row));
    }
    pending_rem.clear();
    pending_add.clear();
  };

  for (const auto ln : lines) {
    if (ln.starts_with("---") || ln.starts_with("+++"))
      continue;
    if (ln.starts_with("@@")) {
      flush_changes();
      ++out.hunk_count;
      // Parse `@@ -L,... +R,... @@` starting line numbers when present.
      const auto minus = ln.find('-');
      const auto plus = ln.find('+');
      if (minus != std::string_view::npos) {
        std::uint32_t v = 0;
        if (std::from_chars(ln.data() + minus + 1, ln.data() + ln.size(), v).ec == std::errc{})
          lno = v;
      }
      if (plus != std::string_view::npos) {
        std::uint32_t v = 0;
        if (std::from_chars(ln.data() + plus + 1, ln.data() + ln.size(), v).ec == std::errc{})
          rno = v;
      }
      out.rows.push_back({diff_row_kind::hunk, 0u, std::string(ln), 0u, std::string(ln)});
    } else if (ln.starts_with('-')) {
      ++out.removed_count;
      pending_rem.emplace_back(lno++, std::string(ln.substr(1u)));
    } else if (ln.starts_with('+')) {
      ++out.added_count;
      pending_add.emplace_back(rno++, std::string(ln.substr(1u)));
    } else {
      flush_changes();
      const std::string_view txt = (!ln.empty() && ln.front() == ' ') ? ln.substr(1u) : ln;
      out.rows.push_back({diff_row_kind::context, lno++, std::string(txt), rno++, std::string(txt)});
    }
  }
  flush_changes();
  return out;
}

// ============================================================================
// M225-M226: Interactive Multi-Protocol & AI Connect Wizard Engine
//            (Matrix OIDC/Password/QR MSC4108, IRCv3 TLS+SASL, XMPP OMEMO 2,
//             Direct AI Providers OpenAI/Anthropic/Gemini/DeepSeek/Ollama,
//             and Transport Privacy Proxy Direct/Tor/I2P/Yggdrasil)
// ============================================================================

enum class connect_wizard_tab : std::uint8_t {
  matrix = 0,
  irc = 1,
  xmpp = 2,
  ai = 3,
  proxy = 4,
};

[[nodiscard]] constexpr std::string_view connect_wizard_tab_name(connect_wizard_tab t) noexcept {
  switch (t) {
    case connect_wizard_tab::matrix: return "Matrix";
    case connect_wizard_tab::irc: return "IRCv3";
    case connect_wizard_tab::xmpp: return "XMPP";
    case connect_wizard_tab::ai: return "AI";
    case connect_wizard_tab::proxy: return "Proxy";
  }
  return "Matrix";
}

struct connect_wizard_preset {
  std::string id;
  connect_wizard_tab tab = connect_wizard_tab::matrix;
  std::string label;
  std::string endpoint;
  std::string auth_mode;
  std::string slash_command;
  std::string security_note;
};

class connect_wizard_model {
 public:
  connect_wizard_model() {
    presets_ = {
        // Matrix (MSC3861 OIDC PKCE, MSC4108 QR Rendezvous, Room v12 + PQ E2EE)
        {"matrix_oidc", connect_wizard_tab::matrix, "Matrix.org (OIDC PKCE)", "https://matrix.org",
         "oidc", "/oidc https://matrix.org", "MSC3861 OIDC + Olm/Megolm + PQ"},
        {"matrix_qr", connect_wizard_tab::matrix, "Matrix QR Sign-In (MSC4108)",
         "https://matrix.org", "qr_msc4108", "/login-qr generate https://matrix.org",
         "Scan QR from verified device"},
        {"matrix_fed", connect_wizard_tab::matrix, "Check Federation & .well-known",
         "https://matrix.org", "discovery", "/federation-check matrix.org",
         "Verify MatrixRTC + Sliding Sync"},

        // IRCv3 (TLS 1.3 + SASL + STS + CHATHISTORY)
        {"irc_libera", connect_wizard_tab::irc, "Libera.Chat (IRCv3 TLS 6697)",
         "irc.libera.chat:6697", "sasl_tls", "/irc connect irc.libera.chat 6697 pchat_user",
         "TLS 1.3 + CAP 302 + SASL"},
        {"irc_oftc", connect_wizard_tab::irc, "OFTC (IRCv3 TLS 6697)", "irc.oftc.net:6697",
         "sasl_tls", "/irc connect irc.oftc.net 6697 pchat_user", "TLS 1.3 + message-tags"},
        {"irc_ergo", connect_wizard_tab::irc, "Ergo / Soju Bouncer (Local)", "127.0.0.1:6697",
         "bouncer", "/irc connect 127.0.0.1 6697 pchat_user", "CHATHISTORY + draft/reply"},

        // XMPP (RFC 6120/6121 + OMEMO 2 + MAM + Carbons)
        {"xmpp_conv", connect_wizard_tab::xmpp, "Conversations.im (OMEMO 2)", "conversations.im",
         "omemo2", "/xmpp connect conversations.im pchat@conversations.im",
         "SASL2 + XEP-0384 OMEMO 2"},
        {"xmpp_jabber", connect_wizard_tab::xmpp, "Jabber.org (XMPP TLS)", "jabber.org",
         "sasl2_tls", "/xmpp connect jabber.org pchat@jabber.org", "XEP-0198 SM + XEP-0313 MAM"},
        {"xmpp_local", connect_wizard_tab::xmpp, "Local Prosody / ejabberd", "localhost",
         "local_tls", "/xmpp connect localhost pchat@localhost", "MUC + Jingle A/V"},

        // Direct AI Providers & Harnesses (Zero-Telemetry Direct API)
        {"ai_anthropic", connect_wizard_tab::ai, "Anthropic Claude (Prompt Cache)",
         "api.anthropic.com", "api_key", "/provider set anthropic claude-sonnet-4-6",
         "Adaptive thinking + Cordis HITL"},
        {"ai_deepseek", connect_wizard_tab::ai, "DeepSeek Reasoner (Harness)",
         "api.deepseek.com", "api_key", "/provider set deepseek deepseek-reasoner",
         "Streaming CoT + shadow diff"},
        {"ai_gemini", connect_wizard_tab::ai, "Google Gemini / Local Ollama",
         "generativelanguage.googleapis.com", "api_key", "/provider set gemini gemini-2.5-pro",
         "1M context + /mode build|plan"},

        // Transport Privacy Proxy (Per-Account Tor / I2P / Yggdrasil / Direct)
        {"proxy_tor", connect_wizard_tab::proxy, "Tor SOCKS5h (127.0.0.1:9050)",
         "socks5h://127.0.0.1:9050", "tor_socks5", "/proxy tor 127.0.0.1 9050",
         "Remote DNS + .onion routing"},
        {"proxy_i2p", connect_wizard_tab::proxy, "I2P HTTP Tunnel (127.0.0.1:4444)",
         "http://127.0.0.1:4444", "i2p_http", "/proxy i2p 127.0.0.1 4444",
         "Garlic-routed .i2p endpoints"},
        {"proxy_direct", connect_wizard_tab::proxy, "Direct Native TLS 1.3", "direct://tls13",
         "direct", "/proxy direct", "OpenSSL 3 native ALPN + TLS 1.3"},
    };
  }

  void set_tab(connect_wizard_tab t) noexcept { active_tab_ = t; }

  bool set_tab_by_name(std::string_view name) noexcept {
    if (name == "matrix" || name == "Matrix") {
      active_tab_ = connect_wizard_tab::matrix;
      return true;
    }
    if (name == "irc" || name == "IRCv3" || name == "ircv3") {
      active_tab_ = connect_wizard_tab::irc;
      return true;
    }
    if (name == "xmpp" || name == "XMPP") {
      active_tab_ = connect_wizard_tab::xmpp;
      return true;
    }
    if (name == "ai" || name == "AI" || name == "provider") {
      active_tab_ = connect_wizard_tab::ai;
      return true;
    }
    if (name == "proxy" || name == "Proxy" || name == "tor") {
      active_tab_ = connect_wizard_tab::proxy;
      return true;
    }
    return false;
  }

  [[nodiscard]] connect_wizard_tab active_tab() const noexcept { return active_tab_; }

  [[nodiscard]] std::vector<connect_wizard_preset> presets_for_active_tab() const {
    std::vector<connect_wizard_preset> out;
    for (const auto &p : presets_)
      if (p.tab == active_tab_)
        out.push_back(p);
    return out;
  }

  [[nodiscard]] const connect_wizard_preset *find_preset(std::string_view id) const noexcept {
    for (const auto &p : presets_)
      if (p.id == id)
        return &p;
    return nullptr;
  }

  [[nodiscard]] static std::optional<std::string> build_custom_command(
      connect_wizard_tab tab, std::string_view host_or_provider, std::string_view user_or_model,
      std::string_view auth_mode = "") {
    auto safe = [](std::string_view sv) {
      if (sv.empty() || sv.size() > 160u)
        return false;
      for (char c : sv) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u < 0x21u || u == 0x7Fu)
          return false;
      }
      return true;
    };
    if (!safe(host_or_provider))
      return std::nullopt;
    switch (tab) {
      case connect_wizard_tab::matrix:
        if (auth_mode == "oidc")
          return "/oidc " + std::string(host_or_provider);
        if (auth_mode == "qr_msc4108")
          return "/login-qr generate " + std::string(host_or_provider);
        if (!safe(user_or_model))
          return std::nullopt;
        return "/login " + std::string(host_or_provider) + " " + std::string(user_or_model);
      case connect_wizard_tab::irc:
        if (!safe(user_or_model))
          return std::nullopt;
        return "/irc connect " + std::string(host_or_provider) + " 6697 " +
               std::string(user_or_model);
      case connect_wizard_tab::xmpp:
        if (!safe(user_or_model))
          return std::nullopt;
        return "/xmpp connect " + std::string(host_or_provider) + " " + std::string(user_or_model);
      case connect_wizard_tab::ai:
        if (!safe(user_or_model))
          return std::nullopt;
        return "/provider set " + std::string(host_or_provider) + " " + std::string(user_or_model);
      case connect_wizard_tab::proxy:
        if (host_or_provider == "direct")
          return std::string("/proxy direct");
        if (!safe(user_or_model))
          return "/proxy " + std::string(host_or_provider);
        return "/proxy " + std::string(host_or_provider) + " " + std::string(user_or_model);
    }
    return std::nullopt;
  }

  void record_attempt(std::string_view preset_id, std::string status_msg) {
    last_preset_id_ = std::string(preset_id);
    last_status_ = std::move(status_msg);
  }

  [[nodiscard]] const std::string &last_status() const noexcept { return last_status_; }

  [[nodiscard]] std::string serialize_json() const {
    const auto list = presets_for_active_tab();
    core::json::object root;
    root.insert_or_assign("tab", core::json::value(static_cast<std::int64_t>(active_tab_)));
    root.insert_or_assign("tab_name",
                          core::json::value(std::string(connect_wizard_tab_name(active_tab_))));
    root.insert_or_assign("total_presets",
                          core::json::value(static_cast<std::int64_t>(presets_.size())));
    root.insert_or_assign("last_preset", core::json::value(last_preset_id_));
    root.insert_or_assign("last_status", core::json::value(last_status_));
    core::json::array arr;
    for (const auto &p : list) {
      core::json::object o;
      o.insert_or_assign("id", core::json::value(p.id));
      o.insert_or_assign("label", core::json::value(p.label));
      o.insert_or_assign("endpoint", core::json::value(p.endpoint));
      o.insert_or_assign("auth_mode", core::json::value(p.auth_mode));
      o.insert_or_assign("command", core::json::value(p.slash_command));
      o.insert_or_assign("security_note", core::json::value(p.security_note));
      arr.emplace_back(std::move(o));
    }
    root.insert_or_assign("presets", core::json::value(std::move(arr)));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  connect_wizard_tab active_tab_ = connect_wizard_tab::matrix;
  std::vector<connect_wizard_preset> presets_;
  std::string last_preset_id_;
  std::string last_status_ = "Choose a protocol tab and click a preset to connect.";
};

// ============================================================================
// M227-M228: Live Agentic Run Stepper & Token/Cost/Latency Live HUD Model
// ============================================================================

enum class agent_run_phase : std::uint8_t {
  idle = 0,
  thinking = 1,
  tool_call = 2,
  shadow_diff = 3,
  verifying = 4,
  completed = 5,
  cancelled = 6,
};

[[nodiscard]] constexpr std::string_view agent_run_phase_name(agent_run_phase ph) noexcept {
  switch (ph) {
    case agent_run_phase::idle: return "Idle";
    case agent_run_phase::thinking: return "Thinking";
    case agent_run_phase::tool_call: return "Tool Call";
    case agent_run_phase::shadow_diff: return "Shadow Diff";
    case agent_run_phase::verifying: return "Verifying";
    case agent_run_phase::completed: return "Done";
    case agent_run_phase::cancelled: return "Cancelled";
  }
  return "Idle";
}

struct agent_run_step {
  agent_run_phase phase = agent_run_phase::thinking;
  std::string detail;
  std::int64_t elapsed_ms = 0;
};

class agent_run_stepper_model {
 public:
  void begin_run(std::string harness, std::string model, std::string goal) {
    harness_ = std::move(harness);
    model_ = std::move(model);
    goal_ = std::move(goal);
    phase_ = agent_run_phase::thinking;
    in_tokens_ = 0u;
    out_tokens_ = 0u;
    cached_tokens_ = 0u;
    cost_usd_milli_ = 0;
    elapsed_ms_ = 0;
    steps_.clear();
    steps_.push_back({agent_run_phase::thinking, "Analyzing prompt & workspace context", 0});
  }

  void advance(agent_run_phase phase, std::string detail, std::int64_t elapsed_ms = 0) {
    phase_ = phase;
    elapsed_ms_ = std::max(elapsed_ms_, elapsed_ms);
    steps_.push_back({phase, std::move(detail), elapsed_ms_});
  }

  bool advance_by_name(std::string_view phase_name, std::string detail,
                       std::int64_t elapsed_ms = 0) {
    if (phase_name == "thinking") {
      advance(agent_run_phase::thinking, std::move(detail), elapsed_ms);
      return true;
    }
    if (phase_name == "tool_call" || phase_name == "tool") {
      advance(agent_run_phase::tool_call, std::move(detail), elapsed_ms);
      return true;
    }
    if (phase_name == "shadow_diff" || phase_name == "diff") {
      advance(agent_run_phase::shadow_diff, std::move(detail), elapsed_ms);
      return true;
    }
    if (phase_name == "verifying" || phase_name == "verify") {
      advance(agent_run_phase::verifying, std::move(detail), elapsed_ms);
      return true;
    }
    if (phase_name == "completed" || phase_name == "done") {
      complete(std::move(detail));
      return true;
    }
    if (phase_name == "cancelled" || phase_name == "cancel" || phase_name == "stop") {
      cancel(std::move(detail));
      return true;
    }
    return false;
  }

  void record_usage(std::uint32_t in_tok, std::uint32_t out_tok, std::uint32_t cached_tok = 0u,
                    std::int64_t elapsed_ms = 0) noexcept {
    in_tokens_ += in_tok;
    out_tokens_ += out_tok;
    cached_tokens_ += cached_tok;
    if (elapsed_ms > elapsed_ms_)
      elapsed_ms_ = elapsed_ms;
    // Deterministic conservative micro-cost estimate (in milli-USD = $0.001 units).
    const std::uint64_t billable_in = (in_tokens_ > cached_tokens_) ? (in_tokens_ - cached_tokens_) : 0u;
    cost_usd_milli_ = static_cast<std::int64_t>((billable_in * 3u + cached_tokens_ + out_tokens_ * 15u) / 1000u);
  }

  void complete(std::string summary = "Verified") {
    phase_ = agent_run_phase::completed;
    steps_.push_back({agent_run_phase::completed, std::move(summary), elapsed_ms_});
  }

  void cancel(std::string reason = "Cancelled by user") {
    phase_ = agent_run_phase::cancelled;
    steps_.push_back({agent_run_phase::cancelled, std::move(reason), elapsed_ms_});
  }

  [[nodiscard]] bool active() const noexcept {
    return phase_ == agent_run_phase::thinking || phase_ == agent_run_phase::tool_call ||
           phase_ == agent_run_phase::shadow_diff || phase_ == agent_run_phase::verifying;
  }

  [[nodiscard]] agent_run_phase phase() const noexcept { return phase_; }
  [[nodiscard]] const std::vector<agent_run_step> &steps() const noexcept { return steps_; }

  [[nodiscard]] std::string compact_hud() const {
    const std::uint32_t total_tok = in_tokens_ + out_tokens_;
    const std::int64_t cents = cost_usd_milli_ / 10;
    std::string out = "[" + std::string(agent_run_phase_name(phase_)) + " #" +
                      std::to_string(steps_.size()) + "] " +
                      (model_.empty() ? std::string("agent") : model_) + " | " +
                      std::to_string(total_tok) + " tok | $" + std::to_string(cents / 100) + "." +
                      (cents % 100 < 10 ? "0" : "") + std::to_string(cents % 100);
    if (elapsed_ms_ > 0)
      out += " | " + std::to_string(elapsed_ms_) + "ms";
    return out;
  }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("active", core::json::value(active()));
    root.insert_or_assign("phase", core::json::value(static_cast<std::int64_t>(phase_)));
    root.insert_or_assign("phase_name",
                          core::json::value(std::string(agent_run_phase_name(phase_))));
    root.insert_or_assign("harness", core::json::value(harness_));
    root.insert_or_assign("model", core::json::value(model_));
    root.insert_or_assign("goal", core::json::value(goal_));
    root.insert_or_assign("in_tokens", core::json::value(static_cast<std::int64_t>(in_tokens_)));
    root.insert_or_assign("out_tokens", core::json::value(static_cast<std::int64_t>(out_tokens_)));
    root.insert_or_assign("cached_tokens",
                          core::json::value(static_cast<std::int64_t>(cached_tokens_)));
    root.insert_or_assign("cost_usd_milli", core::json::value(cost_usd_milli_));
    root.insert_or_assign("elapsed_ms", core::json::value(elapsed_ms_));
    root.insert_or_assign("steps_count",
                          core::json::value(static_cast<std::int64_t>(steps_.size())));
    root.insert_or_assign("hud", core::json::value(compact_hud()));
    core::json::array arr;
    for (const auto &s : steps_) {
      core::json::object o;
      o.insert_or_assign("phase", core::json::value(std::string(agent_run_phase_name(s.phase))));
      o.insert_or_assign("detail", core::json::value(s.detail));
      o.insert_or_assign("elapsed_ms", core::json::value(s.elapsed_ms));
      arr.emplace_back(std::move(o));
    }
    root.insert_or_assign("steps", core::json::value(std::move(arr)));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  agent_run_phase phase_ = agent_run_phase::idle;
  std::string harness_;
  std::string model_;
  std::string goal_;
  std::uint32_t in_tokens_ = 0;
  std::uint32_t out_tokens_ = 0;
  std::uint32_t cached_tokens_ = 0;
  std::int64_t cost_usd_milli_ = 0;
  std::int64_t elapsed_ms_ = 0;
  std::vector<agent_run_step> steps_;
};

// ============================================================================
// M246: Live MSC3440/MSC4180 Thread Drawer Model & Room Typing/Receipt/Delivery
//       Status Model for SOTA Matrix UX across Voyage Skia & Native Shells
// ============================================================================

struct thread_reply_item {
  std::string event_id;
  std::string sender;
  std::string body;
  bool encrypted = false;
};

class thread_drawer_model {
 public:
  void open_thread(std::string room_id, std::string root_event_id, std::string root_sender,
                   std::string root_body, std::uint32_t unread_count = 0u,
                   std::uint32_t highlight_count = 0u) {
    open_ = true;
    room_id_ = std::move(room_id);
    root_event_id_ = std::move(root_event_id);
    root_sender_ = std::move(root_sender);
    root_body_ = std::move(root_body);
    unread_count_ = unread_count;
    highlight_count_ = highlight_count;
    replies_.clear();
  }

  void open_from_store(const core::chat_store &store, std::string_view room_id,
                       std::string_view root_event_id, std::uint32_t unread_count = 0u,
                       std::uint32_t highlight_count = 0u) {
    const auto evs = store.thread_events(room_id, root_event_id);
    if (evs.empty()) {
      open_thread(std::string(room_id), std::string(root_event_id), "thread", "(empty thread)",
                  unread_count, highlight_count);
      return;
    }
    const auto *root = evs.front();
    open_thread(std::string(room_id), std::string(root_event_id),
                root->sender_display_name.empty() ? root->sender.value : root->sender_display_name,
                root->body, unread_count, highlight_count);
    for (std::size_t i = 1u; i < evs.size(); ++i) {
      const auto *r = evs[i];
      replies_.push_back({r->id.value,
                          r->sender_display_name.empty() ? r->sender.value : r->sender_display_name,
                          r->body, r->encrypted});
    }
  }

  void append_reply(thread_reply_item item) { replies_.push_back(std::move(item)); }
  void mark_read() noexcept {
    unread_count_ = 0u;
    highlight_count_ = 0u;
  }
  void close() noexcept { open_ = false; }

  [[nodiscard]] bool is_open() const noexcept { return open_; }
  [[nodiscard]] const std::string &room_id() const noexcept { return room_id_; }
  [[nodiscard]] const std::string &root_event_id() const noexcept { return root_event_id_; }
  [[nodiscard]] const std::string &root_sender() const noexcept { return root_sender_; }
  [[nodiscard]] const std::string &root_body() const noexcept { return root_body_; }
  [[nodiscard]] const std::vector<thread_reply_item> &replies() const noexcept { return replies_; }
  [[nodiscard]] std::size_t reply_count() const noexcept { return replies_.size(); }
  [[nodiscard]] std::uint32_t unread_count() const noexcept { return unread_count_; }
  [[nodiscard]] std::uint32_t highlight_count() const noexcept { return highlight_count_; }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("open", core::json::value(open_));
    root.insert_or_assign("room_id", core::json::value(room_id_));
    root.insert_or_assign("root_event_id", core::json::value(root_event_id_));
    root.insert_or_assign("root_sender", core::json::value(root_sender_));
    root.insert_or_assign("root_body", core::json::value(root_body_));
    root.insert_or_assign("reply_count", core::json::value(static_cast<std::int64_t>(replies_.size())));
    root.insert_or_assign("unread_count", core::json::value(static_cast<std::int64_t>(unread_count_)));
    root.insert_or_assign("highlight_count",
                          core::json::value(static_cast<std::int64_t>(highlight_count_)));
    core::json::array arr;
    for (const auto &r : replies_) {
      core::json::object o;
      o.insert_or_assign("event_id", core::json::value(r.event_id));
      o.insert_or_assign("sender", core::json::value(r.sender));
      o.insert_or_assign("body", core::json::value(r.body));
      o.insert_or_assign("encrypted", core::json::value(r.encrypted));
      arr.emplace_back(std::move(o));
    }
    root.insert_or_assign("replies", core::json::value(std::move(arr)));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  bool open_ = false;
  std::string room_id_;
  std::string root_event_id_;
  std::string root_sender_;
  std::string root_body_;
  std::uint32_t unread_count_ = 0u;
  std::uint32_t highlight_count_ = 0u;
  std::vector<thread_reply_item> replies_;
};

[[nodiscard]] constexpr std::string_view format_delivery_badge(core::delivery_state st,
                                                               bool outgoing) noexcept {
  switch (st) {
    case core::delivery_state::local_echo:
      return "[Sending...]";
    case core::delivery_state::offline_queued:
      return "[Offline queued]";
    case core::delivery_state::retrying:
      return "[Retrying...]";
    case core::delivery_state::failed:
      return "[!Failed]";
    case core::delivery_state::synced:
      return outgoing ? "[Sent]" : "";
  }
  return "";
}

class room_live_status_model {
 public:
  void set_typing_users(std::vector<std::string> users) { typing_users_ = std::move(users); }

  void record_read_receipt(std::string_view event_id, std::string user_id) {
    if (!event_id.empty() && !user_id.empty())
      read_receipts_[std::string(event_id)].insert(std::move(user_id));
  }

  [[nodiscard]] std::size_t read_by_count(std::string_view event_id) const noexcept {
    const auto it = read_receipts_.find(event_id);
    return it == read_receipts_.end() ? 0u : it->second.size();
  }

  [[nodiscard]] std::string format_typing_banner() const {
    if (typing_users_.empty())
      return {};
    if (typing_users_.size() == 1u)
      return typing_users_[0] + " is typing...";
    if (typing_users_.size() == 2u)
      return typing_users_[0] + " and " + typing_users_[1] + " are typing...";
    return typing_users_[0] + ", " + typing_users_[1] + " and " +
           std::to_string(typing_users_.size() - 2u) + " more are typing...";
  }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("typing_count",
                          core::json::value(static_cast<std::int64_t>(typing_users_.size())));
    root.insert_or_assign("typing_banner", core::json::value(format_typing_banner()));
    root.insert_or_assign("tracked_receipt_events",
                          core::json::value(static_cast<std::int64_t>(read_receipts_.size())));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  std::vector<std::string> typing_users_;
  std::map<std::string, std::set<std::string, std::less<>>, std::less<>> read_receipts_;
};

// ============================================================================
// M254: Interactive Room Settings & E2EE Shield Drawer Model
//       (Rich Topic MSC3765, Join Rules, History Visibility, MSC3414/MSC4362
//        Encrypted State Toggle, Retention Days & Per-Room Device Trust Shield)
// ============================================================================

struct room_settings_device {
  std::string user_id;
  std::string device_id;
  std::string shield = "unverified";  // verified | unverified | blacklisted
};

class room_settings_drawer_model {
 public:
  void open_for_room(std::string room_id, std::string name, std::string rich_topic,
                     bool e2ee_enabled = true, bool encrypted_state = false) {
    open_ = true;
    room_id_ = std::move(room_id);
    name_ = std::move(name);
    rich_topic_ = std::move(rich_topic);
    e2ee_enabled_ = e2ee_enabled;
    encrypted_state_ = encrypted_state;
  }

  void add_device(room_settings_device dev) { devices_.push_back(std::move(dev)); }

  bool apply_action(std::string_view action, std::string_view arg = {}) {
    if (action == "close") {
      open_ = false;
      return true;
    }
    if (action == "toggle_enc_state") {
      encrypted_state_ = !encrypted_state_;
      return true;
    }
    if (action == "cycle_join_rule") {
      if (join_rule_ == "invite") join_rule_ = "knock";
      else if (join_rule_ == "knock") join_rule_ = "restricted";
      else if (join_rule_ == "restricted") join_rule_ = "public";
      else join_rule_ = "invite";
      return true;
    }
    if (action == "cycle_history_vis") {
      if (history_vis_ == "shared") history_vis_ = "invited";
      else if (history_vis_ == "invited") history_vis_ = "joined";
      else history_vis_ = "shared";
      return true;
    }
    if (action == "set_topic") {
      rich_topic_ = std::string(arg);
      return true;
    }
    if (action == "set_retention_days") {
      std::uint32_t d = 0;
      const auto r = std::from_chars(arg.data(), arg.data() + arg.size(), d);
      if (r.ec == std::errc{}) {
        retention_days_ = std::min<std::uint32_t>(d, 3650u);
        return true;
      }
      return false;
    }
    if (action == "verify_device" || action == "blacklist_device") {
      for (auto &d : devices_) {
        if (d.device_id == arg) {
          d.shield = (action == "verify_device") ? "verified" : "blacklisted";
          return true;
        }
      }
      return false;
    }
    return false;
  }

  [[nodiscard]] bool is_open() const noexcept { return open_; }
  [[nodiscard]] const std::string &room_id() const noexcept { return room_id_; }
  [[nodiscard]] const std::string &name() const noexcept { return name_; }
  [[nodiscard]] const std::string &rich_topic() const noexcept { return rich_topic_; }
  [[nodiscard]] bool e2ee_enabled() const noexcept { return e2ee_enabled_; }
  [[nodiscard]] bool encrypted_state() const noexcept { return encrypted_state_; }
  [[nodiscard]] const std::string &join_rule() const noexcept { return join_rule_; }
  [[nodiscard]] const std::string &history_vis() const noexcept { return history_vis_; }
  [[nodiscard]] std::uint32_t retention_days() const noexcept { return retention_days_; }
  [[nodiscard]] const std::vector<room_settings_device> &devices() const noexcept {
    return devices_;
  }

  [[nodiscard]] std::string format_human_summary() const {
    std::size_t ver = 0, unver = 0, blk = 0;
    for (const auto &d : devices_) {
      if (d.shield == "verified") ++ver;
      else if (d.shield == "blacklisted") ++blk;
      else ++unver;
    }
    std::string out = "Room: " + (name_.empty() ? room_id_ : name_) + " (" + room_id_ + ")\n";
    if (!rich_topic_.empty())
      out += "Topic: " + rich_topic_ + "\n";
    out += "E2EE: " + std::string(e2ee_enabled_ ? "Enabled (Megolm)" : "Plaintext") +
           " | MSC3414 Encrypted State: " + std::string(encrypted_state_ ? "ON" : "OFF") + "\n";
    out += "Join Rule: " + join_rule_ + " | History: " + history_vis_ +
           " | Retention: " +
           (retention_days_ == 0u ? std::string("Unlimited")
                                  : (std::to_string(retention_days_) + " days")) +
           "\n";
    out += "Device Shield: " + std::to_string(ver) + " verified, " + std::to_string(unver) +
           " unverified, " + std::to_string(blk) + " blacklisted";
    return out;
  }

  [[nodiscard]] std::string serialize_json() const {
    std::size_t ver = 0, unver = 0, blk = 0;
    for (const auto &d : devices_) {
      if (d.shield == "verified") ++ver;
      else if (d.shield == "blacklisted") ++blk;
      else ++unver;
    }
    core::json::object root;
    root.insert_or_assign("open", core::json::value(open_));
    root.insert_or_assign("room_id", core::json::value(room_id_));
    root.insert_or_assign("name", core::json::value(name_));
    root.insert_or_assign("rich_topic", core::json::value(rich_topic_));
    root.insert_or_assign("e2ee_enabled", core::json::value(e2ee_enabled_));
    root.insert_or_assign("msc3414_encrypted_state", core::json::value(encrypted_state_));
    root.insert_or_assign("join_rule", core::json::value(join_rule_));
    root.insert_or_assign("history_visibility", core::json::value(history_vis_));
    root.insert_or_assign("retention_days",
                          core::json::value(static_cast<std::int64_t>(retention_days_)));
    root.insert_or_assign("verified_devices", core::json::value(static_cast<std::int64_t>(ver)));
    root.insert_or_assign("unverified_devices",
                          core::json::value(static_cast<std::int64_t>(unver)));
    root.insert_or_assign("blacklisted_devices", core::json::value(static_cast<std::int64_t>(blk)));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  bool open_ = false;
  std::string room_id_;
  std::string name_;
  std::string rich_topic_;
  bool e2ee_enabled_ = true;
  bool encrypted_state_ = false;
  std::string join_rule_ = "invite";
  std::string history_vis_ = "shared";
  std::uint32_t retention_days_ = 0u;
  std::vector<room_settings_device> devices_;
};

// ============================================================================
// M273: Interactive 7-Emoji SAS Verification & 4S Recovery Key Modal Model
// ============================================================================

enum class sas_modal_tab : std::uint8_t {
  sas_emoji = 0,
  recovery_key = 1,
};

enum class sas_modal_phase : std::uint8_t {
  closed = 0,
  comparing = 1,
  verified = 2,
  mismatched = 3,
  recovery_applied = 4,
  recovery_error = 5,
};

[[nodiscard]] constexpr std::string_view sas_modal_phase_name(sas_modal_phase p) noexcept {
  switch (p) {
    case sas_modal_phase::closed:
      return "closed";
    case sas_modal_phase::comparing:
      return "comparing";
    case sas_modal_phase::verified:
      return "verified";
    case sas_modal_phase::mismatched:
      return "mismatched";
    case sas_modal_phase::recovery_applied:
      return "recovery_applied";
    case sas_modal_phase::recovery_error:
      return "recovery_error";
  }
  return "closed";
}

class sas_verification_modal_model {
 public:
  void open_sas(std::string peer_user, std::string peer_device,
                std::vector<std::string> emojis, std::array<std::uint16_t, 3> decimals) {
    open_ = true;
    tab_ = sas_modal_tab::sas_emoji;
    phase_ = sas_modal_phase::comparing;
    peer_user_ = std::move(peer_user);
    peer_device_ = std::move(peer_device);
    emojis_ = std::move(emojis);
    decimals_ = decimals;
    status_text_ = "Compare 7 emojis and 3 decimals with " + peer_user_ + " (" + peer_device_ + ")";
  }

  void open_recovery_key(std::string key_hint = {}) {
    open_ = true;
    tab_ = sas_modal_tab::recovery_key;
    if (phase_ == sas_modal_phase::closed)
      phase_ = sas_modal_phase::comparing;
    recovery_key_hint_ = std::move(key_hint);
    status_text_ = "Enter Matrix 4S Base58 Recovery Key (Es...) to restore SSSS & Key Backup";
  }

  void switch_tab(sas_modal_tab t) {
    tab_ = t;
    if (!open_) {
      open_ = true;
      phase_ = sas_modal_phase::comparing;
    }
  }

  bool confirm_match() {
    if (!open_)
      return false;
    phase_ = sas_modal_phase::verified;
    status_text_ = "SAS verified & cross-signed: " + peer_user_ + " (" + peer_device_ + ")";
    return true;
  }

  bool cancel_mismatch() {
    if (!open_)
      return false;
    phase_ = sas_modal_phase::mismatched;
    status_text_ = "SAS mismatch -- device blacklisted: " + peer_device_;
    return true;
  }

  bool set_recovery_key_result(bool valid, std::string detail) {
    open_ = true;
    tab_ = sas_modal_tab::recovery_key;
    phase_ = valid ? sas_modal_phase::recovery_applied : sas_modal_phase::recovery_error;
    status_text_ = std::move(detail);
    return valid;
  }

  void close() {
    open_ = false;
    phase_ = sas_modal_phase::closed;
  }

  [[nodiscard]] bool is_open() const noexcept { return open_; }
  [[nodiscard]] sas_modal_tab tab() const noexcept { return tab_; }
  [[nodiscard]] sas_modal_phase phase() const noexcept { return phase_; }
  [[nodiscard]] const std::string &peer_user() const noexcept { return peer_user_; }
  [[nodiscard]] const std::string &peer_device() const noexcept { return peer_device_; }
  [[nodiscard]] const std::vector<std::string> &emojis() const noexcept { return emojis_; }
  [[nodiscard]] const std::array<std::uint16_t, 3> &decimals() const noexcept { return decimals_; }
  [[nodiscard]] const std::string &recovery_key_hint() const noexcept { return recovery_key_hint_; }
  [[nodiscard]] const std::string &status_text() const noexcept { return status_text_; }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("open", core::json::value(open_));
    root.insert_or_assign(
        "tab", core::json::value(tab_ == sas_modal_tab::sas_emoji ? "sas_emoji" : "recovery_key"));
    root.insert_or_assign("phase", core::json::value(std::string(sas_modal_phase_name(phase_))));
    root.insert_or_assign("peer_user", core::json::value(peer_user_));
    root.insert_or_assign("peer_device", core::json::value(peer_device_));
    core::json::array ej;
    for (const auto &e : emojis_)
      ej.push_back(core::json::value(e));
    root.insert_or_assign("emojis", core::json::value(std::move(ej)));
    core::json::array dj;
    for (const auto d : decimals_)
      dj.push_back(core::json::value(static_cast<std::int64_t>(d)));
    root.insert_or_assign("decimals", core::json::value(std::move(dj)));
    root.insert_or_assign("recovery_key_hint", core::json::value(recovery_key_hint_));
    root.insert_or_assign("status", core::json::value(status_text_));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  bool open_ = false;
  sas_modal_tab tab_ = sas_modal_tab::sas_emoji;
  sas_modal_phase phase_ = sas_modal_phase::closed;
  std::string peer_user_{"@peer:matrix.org"};
  std::string peer_device_{"PEERDEV01"};
  std::vector<std::string> emojis_{"Dog", "Horse", "Rooster", "Octopus", "Rocket", "Lock", "Key"};
  std::array<std::uint16_t, 3> decimals_{1415u, 9265u, 3589u};
  std::string recovery_key_hint_;
  std::string status_text_{"Idle"};
};

// ============================================================================
// M273: Live Top-of-Room MatrixRTC Call Bar Model (RFC 9605 SFrame E2EE)
// ============================================================================

struct rtc_bar_participant {
  std::string user_id;
  std::string device_id;
  bool muted = false;
  bool speaking = false;
};

class rtc_call_bar_model {
 public:
  void join_call(std::string room_id, std::string call_id = "call-main",
                 std::uint32_t initial_epoch = 1u) {
    active_ = true;
    room_id_ = std::move(room_id);
    call_id_ = std::move(call_id);
    sframe_epoch_ = initial_epoch == 0u ? 1u : initial_epoch;
    muted_ = false;
    camera_on_ = false;
    screen_sharing_ = false;
    if (participants_.empty()) {
      participants_.push_back({"@self:progressive.chat", "PCHATSELF", false, true});
    }
  }

  void add_participant(rtc_bar_participant p) {
    for (auto &cur : participants_) {
      if (cur.user_id == p.user_id && cur.device_id == p.device_id) {
        cur = std::move(p);
        return;
      }
    }
    participants_.push_back(std::move(p));
  }

  bool remove_participant(std::string_view user_id) {
    const std::size_t before = participants_.size();
    std::erase_if(participants_, [&](const rtc_bar_participant &p) { return p.user_id == user_id; });
    if (participants_.size() < before) {
      if (active_)
        ++sframe_epoch_;
      return true;
    }
    return false;
  }

  void toggle_mute() noexcept { muted_ = !muted_; }
  void toggle_camera() noexcept { camera_on_ = !camera_on_; }
  void toggle_screen_share() noexcept { screen_sharing_ = !screen_sharing_; }
  void toggle_deafen() noexcept {
    deafened_ = !deafened_;
    if (deafened_)
      muted_ = true;
  }
  void set_simulcast_layer(std::string_view layer) {
    if (layer == "q" || layer == "h" || layer == "f")
      simulcast_layer_ = std::string(layer);
  }
  void update_mic_level(std::uint32_t pct) noexcept {
    mic_level_pct_ = pct > 100u ? 100u : pct;
  }

  std::uint32_t ratchet_sframe_epoch() noexcept {
    if (active_)
      ++sframe_epoch_;
    return sframe_epoch_;
  }

  void leave_call() {
    active_ = false;
    muted_ = false;
    deafened_ = false;
    camera_on_ = false;
    screen_sharing_ = false;
    mic_level_pct_ = 0u;
    participants_.clear();
  }

  bool apply_action(std::string_view action, std::string_view arg = {}) {
    if (action == "join") {
      join_call(arg.empty() ? std::string("!prog:matrix") : std::string(arg));
      return true;
    }
    if (action == "leave") {
      leave_call();
      return true;
    }
    if (action == "toggle_mute") {
      toggle_mute();
      return true;
    }
    if (action == "toggle_deafen") {
      toggle_deafen();
      return true;
    }
    if (action == "toggle_camera") {
      toggle_camera();
      return true;
    }
    if (action == "toggle_screen") {
      toggle_screen_share();
      return true;
    }
    if (action == "simulcast" && !arg.empty()) {
      set_simulcast_layer(arg);
      return true;
    }
    if (action == "mic_level" && !arg.empty()) {
      const unsigned long v = std::strtoul(std::string(arg).c_str(), nullptr, 10);
      update_mic_level(static_cast<std::uint32_t>(v));
      return true;
    }
    if (action == "ratchet") {
      (void)ratchet_sframe_epoch();
      return active_;
    }
    if (action == "add_peer" && !arg.empty()) {
      add_participant({std::string(arg), "PEERDEV", false, false});
      return true;
    }
    if (action == "remove_peer" && !arg.empty()) {
      return remove_participant(arg);
    }
    return false;
  }

  [[nodiscard]] bool active() const noexcept { return active_; }
  [[nodiscard]] const std::string &room_id() const noexcept { return room_id_; }
  [[nodiscard]] const std::string &call_id() const noexcept { return call_id_; }
  [[nodiscard]] bool muted() const noexcept { return muted_; }
  [[nodiscard]] bool deafened() const noexcept { return deafened_; }
  [[nodiscard]] bool camera_on() const noexcept { return camera_on_; }
  [[nodiscard]] bool screen_sharing() const noexcept { return screen_sharing_; }
  [[nodiscard]] const std::string &simulcast_layer() const noexcept { return simulcast_layer_; }
  [[nodiscard]] std::uint32_t mic_level_pct() const noexcept { return mic_level_pct_; }
  [[nodiscard]] std::uint32_t sframe_epoch() const noexcept { return sframe_epoch_; }
  [[nodiscard]] const std::vector<rtc_bar_participant> &participants() const noexcept {
    return participants_;
  }

  [[nodiscard]] std::string compact_banner() const {
    if (!active_)
      return "No active MatrixRTC call";
    return "[E2EE SFrame #" + std::to_string(sframe_epoch_) + "] " + room_id_ + " | " +
           std::to_string(participants_.size()) + " peer(s) | " +
           (deafened_ ? "Deafened" : (muted_ ? "Mic MUTED" : "Mic ON")) + " | " +
           (camera_on_ ? "Cam ON" : "Cam OFF") + " | Sim:" + simulcast_layer_ +
           (screen_sharing_ ? " | Screen ON" : "");
  }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("active", core::json::value(active_));
    root.insert_or_assign("room_id", core::json::value(room_id_));
    root.insert_or_assign("call_id", core::json::value(call_id_));
    root.insert_or_assign("muted", core::json::value(muted_));
    root.insert_or_assign("deafened", core::json::value(deafened_));
    root.insert_or_assign("camera_on", core::json::value(camera_on_));
    root.insert_or_assign("screen_sharing", core::json::value(screen_sharing_));
    root.insert_or_assign("simulcast_layer", core::json::value(simulcast_layer_));
    root.insert_or_assign("mic_level_pct",
                          core::json::value(static_cast<std::int64_t>(mic_level_pct_)));
    root.insert_or_assign("sframe_epoch",
                          core::json::value(static_cast<std::int64_t>(sframe_epoch_)));
    root.insert_or_assign("participant_count",
                          core::json::value(static_cast<std::int64_t>(participants_.size())));
    root.insert_or_assign("banner", core::json::value(compact_banner()));
    core::json::array parr;
    for (const auto &p : participants_) {
      core::json::object po;
      po.insert_or_assign("user_id", core::json::value(p.user_id));
      po.insert_or_assign("device_id", core::json::value(p.device_id));
      po.insert_or_assign("muted", core::json::value(p.muted));
      po.insert_or_assign("speaking", core::json::value(p.speaking));
      parr.push_back(core::json::value(std::move(po)));
    }
    root.insert_or_assign("participants", core::json::value(std::move(parr)));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  bool active_ = false;
  std::string room_id_;
  std::string call_id_;
  bool muted_ = false;
  bool deafened_ = false;
  bool camera_on_ = false;
  bool screen_sharing_ = false;
  std::string simulcast_layer_ = "h";
  std::uint32_t mic_level_pct_ = 42u;
  std::uint32_t sframe_epoch_ = 0u;
  std::vector<rtc_bar_participant> participants_;
};

// ============================================================================
// M274: Live Matrix Login Modal Model (Password + MSC3861 OIDC PKCE)
// ============================================================================

enum class login_auth_mode : std::uint8_t {
  password = 0,
  oidc_pkce = 1,
};

enum class login_phase : std::uint8_t {
  closed = 0,
  editing = 1,
  connecting = 2,
  connected = 3,
  error = 4,
};

[[nodiscard]] constexpr std::string_view login_phase_name(login_phase p) noexcept {
  switch (p) {
    case login_phase::closed:
      return "closed";
    case login_phase::editing:
      return "editing";
    case login_phase::connecting:
      return "connecting";
    case login_phase::connected:
      return "connected";
    case login_phase::error:
      return "error";
  }
  return "closed";
}

class matrix_login_modal_model {
 public:
  void open(std::string default_homeserver = {}) {
    open_ = true;
    phase_ = login_phase::editing;
    if (!default_homeserver.empty())
      homeserver_url_ = std::move(default_homeserver);
    else if (homeserver_url_.empty())
      homeserver_url_ = "https://matrix.org";
    status_text_ = "Enter Matrix homeserver and credentials or launch OIDC PKCE";
  }

  void close() {
    open_ = false;
    if (phase_ != login_phase::connected)
      phase_ = login_phase::closed;
  }

  void set_mode(login_auth_mode m) {
    mode_ = m;
    status_text_ = (m == login_auth_mode::oidc_pkce)
                       ? "MSC3861 OIDC PKCE RFC 8252 loopback ready"
                       : "Matrix v3 m.login.password mode";
  }

  void set_homeserver(std::string url) { homeserver_url_ = std::move(url); }

  void set_credentials(std::string user, std::string pass) {
    username_ = std::move(user);
    password_ = std::move(pass);
  }

  void set_oidc_redirect(std::string redirect_uri, std::string state_token) {
    oidc_redirect_uri_ = std::move(redirect_uri);
    oidc_state_ = std::move(state_token);
  }

  void mark_connecting(std::string status = "Authenticating with homeserver...") {
    phase_ = login_phase::connecting;
    status_text_ = std::move(status);
  }

  void mark_connected(std::string user_id, std::string device_id, bool sync_running) {
    phase_ = login_phase::connected;
    resolved_user_id_ = std::move(user_id);
    resolved_device_id_ = std::move(device_id);
    sync_driver_running_ = sync_running;
    password_.clear();  // Drop plaintext password from modal memory immediately after login.
    status_text_ = "Connected as " + resolved_user_id_ + " (" + resolved_device_id_ + ")";
  }

  void mark_error(std::string err) {
    phase_ = login_phase::error;
    status_text_ = std::move(err);
  }

  bool apply_action(std::string_view action, std::string_view arg = {}) {
    if (action == "open") {
      open(arg.empty() ? std::string("https://matrix.org") : std::string(arg));
      return true;
    }
    if (action == "close") {
      close();
      return true;
    }
    if (action == "mode_password") {
      set_mode(login_auth_mode::password);
      return true;
    }
    if (action == "mode_oidc") {
      set_mode(login_auth_mode::oidc_pkce);
      return true;
    }
    if (action == "set_homeserver") {
      set_homeserver(std::string(arg));
      return true;
    }
    if (action == "set_username") {
      username_ = std::string(arg);
      return true;
    }
    if (action == "set_password") {
      password_ = std::string(arg);
      return true;
    }
    if (action == "reset") {
      password_.clear();
      resolved_user_id_.clear();
      resolved_device_id_.clear();
      sync_driver_running_ = false;
      phase_ = open_ ? login_phase::editing : login_phase::closed;
      status_text_ = "Reset";
      return true;
    }
    return false;
  }

  [[nodiscard]] bool is_open() const noexcept { return open_; }
  [[nodiscard]] login_auth_mode mode() const noexcept { return mode_; }
  [[nodiscard]] login_phase phase() const noexcept { return phase_; }
  [[nodiscard]] const std::string &homeserver_url() const noexcept { return homeserver_url_; }
  [[nodiscard]] const std::string &username() const noexcept { return username_; }
  [[nodiscard]] const std::string &password() const noexcept { return password_; }
  [[nodiscard]] const std::string &oidc_redirect_uri() const noexcept { return oidc_redirect_uri_; }
  [[nodiscard]] const std::string &oidc_state() const noexcept { return oidc_state_; }
  [[nodiscard]] const std::string &resolved_user_id() const noexcept { return resolved_user_id_; }
  [[nodiscard]] const std::string &resolved_device_id() const noexcept {
    return resolved_device_id_;
  }
  [[nodiscard]] bool sync_driver_running() const noexcept { return sync_driver_running_; }
  [[nodiscard]] const std::string &status_text() const noexcept { return status_text_; }

  // Security invariant: NEVER serialize raw password_ in JSON!
  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("open", core::json::value(open_));
    root.insert_or_assign(
        "mode", core::json::value(mode_ == login_auth_mode::oidc_pkce ? "oidc_pkce" : "password"));
    root.insert_or_assign("phase", core::json::value(std::string(login_phase_name(phase_))));
    root.insert_or_assign("homeserver_url", core::json::value(homeserver_url_));
    root.insert_or_assign("username", core::json::value(username_));
    root.insert_or_assign("has_password", core::json::value(!password_.empty()));
    root.insert_or_assign("oidc_redirect_uri", core::json::value(oidc_redirect_uri_));
    root.insert_or_assign("resolved_user_id", core::json::value(resolved_user_id_));
    root.insert_or_assign("resolved_device_id", core::json::value(resolved_device_id_));
    root.insert_or_assign("sync_driver_running", core::json::value(sync_driver_running_));
    root.insert_or_assign("status", core::json::value(status_text_));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  bool open_ = false;
  login_auth_mode mode_ = login_auth_mode::password;
  login_phase phase_ = login_phase::closed;
  std::string homeserver_url_{"https://matrix.org"};
  std::string username_;
  std::string password_;
  std::string oidc_redirect_uri_;
  std::string oidc_state_;
  std::string resolved_user_id_;
  std::string resolved_device_id_;
  bool sync_driver_running_ = false;
  std::string status_text_{"Disconnected"};
};

// ============================================================================
// M274: Voyage Timeline Bubble Grouper & Per-Message E2EE Trust Shield Badges
// ============================================================================

enum class message_trust_shield : std::uint8_t {
  verified = 0,
  unverified = 1,
  key_mismatch = 2,
  unencrypted = 3,
  recovering = 4,
};

[[nodiscard]] constexpr std::string_view trust_shield_badge(message_trust_shield s) noexcept {
  switch (s) {
    case message_trust_shield::verified:
      return "[Verified]";
    case message_trust_shield::unverified:
      return "[Unverified]";
    case message_trust_shield::key_mismatch:
      return "[!KeyMismatch]";
    case message_trust_shield::unencrypted:
      return "[!Unencrypted]";
    case message_trust_shield::recovering:
      return "[Recovering]";
  }
  return "[Unverified]";
}

struct grouped_timeline_row {
  std::string event_id;
  std::string sender;
  std::string sender_display_name;
  std::string body;
  bool compact_continuation = false;
  bool edited = false;
  bool encrypted = false;
  bool outgoing = false;
  message_trust_shield shield = message_trust_shield::unencrypted;
  std::string shield_badge;
  std::string delivery_badge;
  std::vector<std::string> reaction_pills;
};

[[nodiscard]] inline message_trust_shield classify_event_trust_shield(
    const core::timeline_event &ev, const std::set<std::string, std::less<>> &verified_senders,
    const std::set<std::string, std::less<>> &mismatched_senders) {
  if (ev.body.find("Unable to decrypt") != std::string::npos ||
      ev.body.find("[UTD]") != std::string::npos) {
    return message_trust_shield::recovering;
  }
  if (!ev.encrypted)
    return message_trust_shield::unencrypted;
  if (mismatched_senders.contains(ev.sender.value))
    return message_trust_shield::key_mismatch;
  if (ev.outgoing || verified_senders.contains(ev.sender.value))
    return message_trust_shield::verified;
  return message_trust_shield::unverified;
}

[[nodiscard]] inline std::vector<grouped_timeline_row> build_grouped_timeline(
    const std::vector<core::timeline_event> &events,
    const std::set<std::string, std::less<>> &verified_senders = {},
    const std::set<std::string, std::less<>> &mismatched_senders = {},
    core::moment cluster_window_ms = 300'000) {
  std::vector<grouped_timeline_row> out;
  out.reserve(events.size());
  for (std::size_t i = 0; i < events.size(); ++i) {
    const auto &ev = events[i];
    grouped_timeline_row row;
    row.event_id = ev.id.value;
    row.sender = ev.sender.value;
    row.sender_display_name = ev.sender_display_name;
    row.body = ev.body;
    row.edited = !ev.edit_history.empty();
    row.encrypted = ev.encrypted;
    row.outgoing = ev.outgoing;
    row.shield = classify_event_trust_shield(ev, verified_senders, mismatched_senders);
    row.shield_badge = std::string(trust_shield_badge(row.shield));
    row.delivery_badge = std::string(format_delivery_badge(ev.delivery, ev.outgoing));
    for (const auto &rx : ev.reactions) {
      row.reaction_pills.push_back(rx.key + " x" + std::to_string(rx.senders.size()));
    }
    if (i > 0u) {
      const auto &prev = events[i - 1u];
      const bool same_sender = (prev.sender.value == ev.sender.value) && (prev.outgoing == ev.outgoing);
      const bool normal_kinds = (ev.kind != core::message_kind::redacted &&
                                 ev.kind != core::message_kind::state &&
                                 prev.kind != core::message_kind::redacted &&
                                 prev.kind != core::message_kind::state);
      const core::moment dt =
          (ev.origin_server_ts >= prev.origin_server_ts)
              ? (ev.origin_server_ts - prev.origin_server_ts)
              : (cluster_window_ms + 1);
      if (same_sender && normal_kinds && dt <= cluster_window_ms)
        row.compact_continuation = true;
    }
    out.push_back(std::move(row));
  }
  return out;
}

[[nodiscard]] inline std::string serialize_grouped_timeline_json(
    const std::vector<grouped_timeline_row> &rows) {
  std::size_t compact_count = 0;
  std::size_t verified_count = 0;
  std::size_t mismatch_count = 0;
  core::json::array arr;
  for (const auto &r : rows) {
    if (r.compact_continuation)
      ++compact_count;
    if (r.shield == message_trust_shield::verified)
      ++verified_count;
    if (r.shield == message_trust_shield::key_mismatch)
      ++mismatch_count;
    core::json::object o;
    o.insert_or_assign("event_id", core::json::value(r.event_id));
    o.insert_or_assign("sender", core::json::value(r.sender));
    o.insert_or_assign("sender_display_name", core::json::value(r.sender_display_name));
    o.insert_or_assign("body", core::json::value(r.body));
    o.insert_or_assign("compact", core::json::value(r.compact_continuation));
    o.insert_or_assign("edited", core::json::value(r.edited));
    o.insert_or_assign("encrypted", core::json::value(r.encrypted));
    o.insert_or_assign("shield_badge", core::json::value(r.shield_badge));
    o.insert_or_assign("delivery_badge", core::json::value(r.delivery_badge));
    core::json::array pills;
    for (const auto &p : r.reaction_pills)
      pills.push_back(core::json::value(p));
    o.insert_or_assign("reaction_pills", core::json::value(std::move(pills)));
    arr.push_back(core::json::value(std::move(o)));
  }
  core::json::object root;
  root.insert_or_assign("count", core::json::value(static_cast<std::int64_t>(rows.size())));
  root.insert_or_assign("compact_continuations",
                        core::json::value(static_cast<std::int64_t>(compact_count)));
  root.insert_or_assign("verified_count",
                        core::json::value(static_cast<std::int64_t>(verified_count)));
  root.insert_or_assign("mismatch_count",
                        core::json::value(static_cast<std::int64_t>(mismatch_count)));
  root.insert_or_assign("rows", core::json::value(std::move(arr)));
  return core::json::dump_canonical(core::json::value(std::move(root)));
}

// ============================================================================
// M281: Native Message Bubble Cell Model (macOS NSTableView, iOS UITableView,
//       Win32 Owner-Draw ListBox) with MXID Avatar Colors, Trust Shields & Media
// ============================================================================

[[nodiscard]] inline std::uint32_t voyage_mxid_argb(std::string_view mxid) noexcept {
  static constexpr std::array<std::uint32_t, 8> kPalette = {
      0xFF368BD6u, 0xFFAC3BA8u, 0xFF03B381u, 0xFFE64F7Au,
      0xFFFF812Du, 0xFF2DC2C5u, 0xFF5C56F5u, 0xFF74D12Cu,
  };
  std::uint32_t h = 2166136261u;
  for (const unsigned char ch : mxid) {
    h ^= ch;
    h *= 16777619u;
  }
  return kPalette[h % kPalette.size()];
}

[[nodiscard]] inline std::string make_avatar_initials(std::string_view display_name,
                                                      std::string_view fallback_id) {
  std::string_view src = display_name.empty() ? fallback_id : display_name;
  while (!src.empty() && (src.front() == '@' || src.front() == ' ' || src.front() == '#'))
    src.remove_prefix(1u);
  if (src.empty())
    return "?";
  std::string out;
  out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(src[0]))));
  const std::size_t sp = src.find(' ');
  if (sp != std::string_view::npos && sp + 1u < src.size()) {
    const unsigned char c2 = static_cast<unsigned char>(src[sp + 1u]);
    if (std::isalnum(c2) != 0)
      out.push_back(static_cast<char>(std::toupper(c2)));
  }
  return out;
}

struct bubble_poll_option {
  std::string id;
  std::string label;
  std::size_t votes = 0;
  std::uint32_t pct = 0;
};

struct bubble_rich_span {
  std::string kind;  // "plain", "bold", "italic", "code", "mention", "link", "quote"
  std::string text;
};

[[nodiscard]] inline std::vector<bubble_rich_span> parse_bubble_rich_spans(std::string_view body) {
  std::vector<bubble_rich_span> out;
  auto push = [&](std::string kind, std::string_view txt) {
    if (txt.empty())
      return;
    if (!out.empty() && out.back().kind == kind && kind == "plain") {
      out.back().text.append(txt);
    } else {
      out.push_back({std::move(kind), std::string(txt)});
    }
  };
  std::size_t i = 0;
  const std::size_t n = body.size();
  while (i < n) {
    // Quote line starting with "> " at beginning of message or after '\n'.
    if ((i == 0u || body[i - 1u] == '\n') && i + 1u < n && body[i] == '>' && body[i + 1u] == ' ') {
      const std::size_t nl = body.find('\n', i);
      const std::size_t end = (nl == std::string_view::npos) ? n : nl;
      push("quote", body.substr(i + 2u, end - (i + 2u)));
      if (nl != std::string_view::npos)
        push("plain", "\n");
      i = (nl == std::string_view::npos) ? n : (nl + 1u);
      continue;
    }
    // Inline code `...`
    if (body[i] == '`') {
      const std::size_t close = body.find('`', i + 1u);
      if (close != std::string_view::npos && close > i + 1u) {
        push("code", body.substr(i + 1u, close - (i + 1u)));
        i = close + 1u;
        continue;
      }
    }
    // Bold **...**
    if (i + 1u < n && body[i] == '*' && body[i + 1u] == '*') {
      const std::size_t close = body.find("**", i + 2u);
      if (close != std::string_view::npos && close > i + 2u) {
        push("bold", body.substr(i + 2u, close - (i + 2u)));
        i = close + 2u;
        continue;
      }
    }
    // Italic *...*
    if (body[i] == '*' && (i + 1u < n && body[i + 1u] != ' ' && body[i + 1u] != '*')) {
      const std::size_t close = body.find('*', i + 1u);
      if (close != std::string_view::npos && close > i + 1u) {
        push("italic", body.substr(i + 1u, close - (i + 1u)));
        i = close + 1u;
        continue;
      }
    }
    // URL https://... or http://...
    if (body.substr(i).starts_with("https://") || body.substr(i).starts_with("http://")) {
      std::size_t end = i;
      while (end < n && body[end] != ' ' && body[end] != '\n' && body[end] != '\r' &&
             body[end] != ')' && body[end] != ']') {
        ++end;
      }
      push("link", body.substr(i, end - i));
      i = end;
      continue;
    }
    // Matrix @user:server or @room mention
    if (body[i] == '@' && (i == 0u || body[i - 1u] == ' ' || body[i - 1u] == '\n')) {
      std::size_t end = i + 1u;
      while (end < n && (std::isalnum(static_cast<unsigned char>(body[end])) ||
                         body[end] == '_' || body[end] == '-' || body[end] == '.' ||
                         body[end] == ':')) {
        ++end;
      }
      if (end > i + 2u) {
        push("mention", body.substr(i, end - i));
        i = end;
        continue;
      }
    }
    push("plain", body.substr(i, 1u));
    ++i;
  }
  return out;
}

[[nodiscard]] inline std::string format_hhmm_utc(core::moment ts_ms) {
  if (ts_ms <= 0)
    return {};
  const std::int64_t secs = ts_ms / 1000;
  const std::int64_t day_secs = ((secs % 86400) + 86400) % 86400;
  const int hh = static_cast<int>(day_secs / 3600);
  const int mm = static_cast<int>((day_secs % 3600) / 60);
  char buf[8];
  std::snprintf(buf, sizeof(buf), "%02d:%02d", hh, mm);
  return std::string(buf);
}

[[nodiscard]] inline std::tm local_tm_of(core::moment ts_ms, bool &ok) {
  std::tm out{};
  ok = false;
  if (ts_ms <= 0)
    return out;
  const std::time_t secs = static_cast<std::time_t>(ts_ms / 1000);
  const std::tm *tp = std::localtime(&secs);
  if (tp == nullptr)
    return out;
  out = *tp;
  ok = true;
  return out;
}

// M367: wall-clock time in the user's local zone (was UTC-only, which confused everyone).
[[nodiscard]] inline std::string format_hhmm_local(core::moment ts_ms) {
  bool ok = false;
  const std::tm tmv = local_tm_of(ts_ms, ok);
  if (!ok)
    return "--:--";
  const int hh = tmv.tm_hour;
  const int mm = tmv.tm_min;
  return std::string(hh < 10 ? "0" : "") + std::to_string(hh) + ":" +
         (mm < 10 ? "0" : "") + std::to_string(mm);
}

[[nodiscard]] inline std::string format_date_divider_local(core::moment ts_ms,
                                                          core::moment now_ms) {
  bool ok = false;
  const std::tm ev = local_tm_of(ts_ms, ok);
  if (!ok)
    return {};
  if (now_ms > 0) {
    bool nok = false;
    const std::tm nw = local_tm_of(now_ms, nok);
    if (nok) {
      if (ev.tm_year == nw.tm_year && ev.tm_yday == nw.tm_yday)
        return "Today";
      if (ev.tm_year == nw.tm_year && (nw.tm_yday - ev.tm_yday) == 1)
        return "Yesterday";
    }
  }
  static constexpr const char *kMonths[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                              "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  const int mon = (ev.tm_mon >= 0 && ev.tm_mon < 12) ? ev.tm_mon : 0;
  return std::string(kMonths[mon]) + " " + std::to_string(ev.tm_mday);
}

[[nodiscard]] inline std::string format_date_divider_utc(core::moment ts_ms, core::moment now_ms) {
  if (ts_ms <= 0)
    return {};
  const std::int64_t ev_day = ts_ms / 86'400'000;
  if (now_ms > 0) {
    const std::int64_t now_day = now_ms / 86'400'000;
    if (ev_day == now_day)
      return "Today";
    if (ev_day + 1 == now_day)
      return "Yesterday";
  }
  // Howard Hinnant civil-from-days algorithm (pure integer calendar math).
  const std::int64_t z = ev_day + 719468;
  const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const std::uint64_t doe = static_cast<std::uint64_t>(z - era * 146097);
  const std::uint64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  std::int64_t y = static_cast<std::int64_t>(yoe) + era * 400;
  const std::uint64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const std::uint64_t mp = (5 * doy + 2) / 153;
  const unsigned d = static_cast<unsigned>(doy - (153 * mp + 2) / 5 + 1);
  const unsigned m = static_cast<unsigned>(mp < 10 ? mp + 3 : mp - 9);
  y += (m <= 2);
  char buf[24];
  std::snprintf(buf, sizeof(buf), "%04lld-%02u-%02u", static_cast<long long>(y), m, d);
  return std::string(buf);
}

[[nodiscard]] inline std::pair<std::string, std::string> extract_first_code_fence(
    std::string_view body) {
  const std::size_t open = body.find("```");
  if (open == std::string_view::npos)
    return {{}, {}};
  const std::size_t nl = body.find('\n', open + 3u);
  if (nl == std::string_view::npos)
    return {{}, {}};
  std::string lang(body.substr(open + 3u, nl - (open + 3u)));
  while (!lang.empty() && (lang.back() == '\r' || lang.back() == ' '))
    lang.pop_back();
  const std::size_t close = body.find("```", nl + 1u);
  if (close == std::string_view::npos || close <= nl + 1u)
    return {{}, {}};
  std::string code(body.substr(nl + 1u, close - (nl + 1u)));
  while (!code.empty() && (code.back() == '\n' || code.back() == '\r'))
    code.pop_back();
  return {std::move(lang), std::move(code)};
}

struct native_bubble_cell {
  std::string event_id;
  std::string sender;
  std::string sender_display_name;
  std::string avatar_initials;
  std::uint32_t avatar_argb = 0xFF00BCD4u;
  std::string body;
  bool outgoing = false;
  bool compact_continuation = false;
  bool encrypted = false;
  bool edited = false;
  bool redacted = false;
  std::uint8_t shield_level = 3u;  // 0=verified, 1=unverified, 2=mismatch, 3=unencrypted, 4=recovering
  std::string shield_badge;
  std::string delivery_badge;
  // M371: delivery state exposed so shells can offer Retry/Discard on failed sends.
  std::uint8_t delivery_state = 4u;  // 0=local_echo,1=offline_queued,2=retrying,3=failed,4=synced
  bool can_retry = false;
  std::vector<std::string> reaction_pills;
  std::string media_mxc_url;
  std::string media_filename;
  std::string media_mimetype;
  std::size_t thread_reply_count = 0u;
  // M297: Inline MSC3381 Poll, Agent Thinking/Tools, Fenced Code Block & MSC3246 Voice Note.
  bool is_poll = false;
  bool poll_closed = false;
  std::string poll_question;
  std::vector<bubble_poll_option> poll_options;
  std::size_t poll_total_votes = 0u;
  bool is_agent = false;
  std::string agent_model;
  std::string agent_thinking;
  bool agent_thinking_expanded = false;
  std::size_t agent_tool_count = 0u;
  std::string code_block_lang;
  std::string code_block_body;
  bool is_voice_note = false;
  std::uint32_t voice_duration_ms = 0u;
  std::vector<std::uint16_t> voice_waveform;
  bool has_pending_hitl = false;
  std::string hitl_tool_name;
  std::string hitl_preview;
  // M315: Timestamps, Calendar Day Dividers, Unread Line & Structured Rich Markdown Spans.
  std::string time_hhmm;
  std::string date_divider;
  bool unread_divider_before = false;
  std::vector<bubble_rich_span> rich_spans;
  // M331: Interactive Agent Diff Card metadata (file path, +/- line counts, status).
  bool has_diff_card = false;
  std::string diff_file_path;
  std::uint32_t diff_added_lines = 0u;
  std::uint32_t diff_removed_lines = 0u;
  std::string diff_preview;
  std::string diff_status = "pending";
  // M345: Structured reply quote preview & color-coded unified diff lines for 10/10 bubbles.
  std::string reply_preview_sender;
  std::string reply_preview_snippet;
  std::vector<std::string> diff_lines;
};

inline void extract_agent_diff_summary(std::string_view body, native_bubble_cell &cell) {
  if (body.find("@@ ") == std::string_view::npos && body.find("+++ ") == std::string_view::npos &&
      body.find("diff --git ") == std::string_view::npos) {
    return;
  }
  std::size_t pos = 0;
  std::uint32_t added = 0u;
  std::uint32_t removed = 0u;
  std::string fpath;
  std::string preview;
  std::vector<std::string> dlines;
  bool in_hunk = false;
  while (pos < body.size()) {
    const std::size_t nl = body.find('\n', pos);
    std::string_view line =
        (nl == std::string_view::npos) ? body.substr(pos) : body.substr(pos, nl - pos);
    if (!line.empty() && line.back() == '\r')
      line.remove_suffix(1u);
    if (line.starts_with("@@ ")) {
      in_hunk = true;
    } else if (line.starts_with("+++ ")) {
      std::string_view p = line.substr(4u);
      if (p.starts_with("b/"))
        p.remove_prefix(2u);
      if (!p.empty() && fpath.empty())
        fpath = std::string(p);
    } else if (line.starts_with("+") && !line.starts_with("+++")) {
      ++added;
      if (dlines.size() < 8u)
        dlines.emplace_back(line.substr(0, std::min<std::size_t>(line.size(), 96u)));
      if (preview.size() < 96u) {
        if (!preview.empty())
          preview += " | ";
        preview += std::string(line.substr(0, std::min<std::size_t>(line.size(), 44u)));
      }
    } else if (line.starts_with("-") && !line.starts_with("---")) {
      ++removed;
      if (dlines.size() < 8u)
        dlines.emplace_back(line.substr(0, std::min<std::size_t>(line.size(), 96u)));
      if (preview.size() < 96u) {
        if (!preview.empty())
          preview += " | ";
        preview += std::string(line.substr(0, std::min<std::size_t>(line.size(), 44u)));
      }
    } else if (in_hunk && line.starts_with(" ") && dlines.size() < 8u) {
      dlines.emplace_back(line.substr(0, std::min<std::size_t>(line.size(), 96u)));
    }
    if (nl == std::string_view::npos)
      break;
    pos = nl + 1u;
  }
  if (added > 0u || removed > 0u || !fpath.empty()) {
    cell.has_diff_card = true;
    cell.diff_file_path = fpath.empty() ? std::string("workspace.patch") : std::move(fpath);
    cell.diff_added_lines = added;
    cell.diff_removed_lines = removed;
    cell.diff_preview = std::move(preview);
    cell.diff_lines = std::move(dlines);
  }
}

// M339: Live Sandboxed Agent Worktree Unified Diff Apply & Lossless Rollback.
struct unified_diff_apply_result {
  bool ok = false;
  bool sandbox_violation = false;
  std::string target_rel_path;
  std::size_t hunks_applied = 0;
  bool existed_before = false;
  std::string backup_content;
  std::string error;
};

[[nodiscard]] inline std::optional<std::filesystem::path> resolve_diff_sandbox_path(
    const std::filesystem::path &workspace_root, std::string_view rel_path) {
  if (workspace_root.empty() || rel_path.empty())
    return std::nullopt;
  if (rel_path.find(':') != std::string_view::npos ||
      rel_path.find('\0') != std::string_view::npos) {
    return std::nullopt;
  }
  if (rel_path.front() == '/' || rel_path.front() == '\\')
    return std::nullopt;

  std::string norm(rel_path);
  for (char &ch : norm) {
    if (ch == '\\')
      ch = '/';
  }
  std::size_t seg_pos = 0;
  while (seg_pos <= norm.size()) {
    const std::size_t sl = norm.find('/', seg_pos);
    const std::string_view seg = (sl == std::string::npos)
                                     ? std::string_view(norm).substr(seg_pos)
                                     : std::string_view(norm).substr(seg_pos, sl - seg_pos);
    if (seg == "..")
      return std::nullopt;
    if (sl == std::string::npos)
      break;
    seg_pos = sl + 1u;
  }

  const std::filesystem::path req(norm);
  if (req.is_absolute() || req.has_root_path() || req.has_root_name() ||
      req.has_root_directory()) {
    return std::nullopt;
  }

  std::error_code ec;
  const std::filesystem::path canon_root = std::filesystem::weakly_canonical(workspace_root, ec);
  if (ec)
    return std::nullopt;
  const std::filesystem::path candidate = std::filesystem::weakly_canonical(canon_root / req, ec);
  if (ec)
    return std::nullopt;

  auto r_it = canon_root.begin();
  auto c_it = candidate.begin();
  for (; r_it != canon_root.end(); ++r_it, ++c_it) {
    if (c_it == candidate.end() || *r_it != *c_it)
      return std::nullopt;
  }
  if (c_it == candidate.end())
    return std::nullopt;
  return candidate;
}

[[nodiscard]] inline unified_diff_apply_result apply_unified_diff_to_workspace(
    const std::filesystem::path &workspace_root, std::string_view unified_diff) {
  unified_diff_apply_result out;
  auto split_diff_lines = [](std::string_view text) {
    std::vector<std::string> lines;
    std::size_t pos = 0;
    while (pos < text.size()) {
      const std::size_t nl = text.find('\n', pos);
      std::string_view ln =
          (nl == std::string_view::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
      if (!ln.empty() && ln.back() == '\r')
        ln.remove_suffix(1u);
      lines.emplace_back(ln);
      if (nl == std::string_view::npos)
        break;
      pos = nl + 1u;
    }
    return lines;
  };

  const auto diff_lines = split_diff_lines(unified_diff);
  std::string raw_target;
  for (const auto &ln : diff_lines) {
    if (ln.starts_with("+++ ")) {
      std::string_view p = std::string_view(ln).substr(4u);
      if (const auto tab = p.find('\t'); tab != std::string_view::npos)
        p = p.substr(0, tab);
      while (!p.empty() && (p.back() == ' ' || p.back() == '\r'))
        p.remove_suffix(1u);
      if (p.starts_with("b/"))
        p.remove_prefix(2u);
      if (!p.empty() && p != "/dev/null") {
        raw_target = std::string(p);
        break;
      }
    }
  }
  if (raw_target.empty()) {
    out.error = "missing target file path";
    return out;
  }
  out.target_rel_path = raw_target;

  const auto resolved = resolve_diff_sandbox_path(workspace_root, raw_target);
  if (!resolved) {
    out.sandbox_violation = true;
    out.error = "sandbox path violation: " + raw_target;
    return out;
  }

  std::error_code ec;
  out.existed_before = std::filesystem::exists(*resolved, ec) && !ec;
  bool had_trailing_nl = true;
  std::vector<std::string> old_lines;
  if (out.existed_before) {
    std::ifstream ifs(*resolved, std::ios::binary);
    if (!ifs.is_open()) {
      out.error = "cannot open target file for reading";
      return out;
    }
    out.backup_content.assign(std::istreambuf_iterator<char>(ifs),
                              std::istreambuf_iterator<char>());
    had_trailing_nl = out.backup_content.empty() || out.backup_content.back() == '\n';
    old_lines = split_diff_lines(out.backup_content);
  }

  std::vector<std::string> new_lines;
  std::size_t src_idx = 0;
  std::size_t i = 0;
  while (i < diff_lines.size()) {
    const std::string &hdr = diff_lines[i];
    if (!hdr.starts_with("@@ ")) {
      ++i;
      continue;
    }
    const auto minus_pos = hdr.find('-');
    if (minus_pos == std::string::npos) {
      out.error = "malformed hunk header";
      return out;
    }
    std::size_t p = minus_pos + 1u;
    std::size_t old_start = 0;
    bool has_digits = false;
    while (p < hdr.size() && hdr[p] >= '0' && hdr[p] <= '9') {
      old_start = old_start * 10u + static_cast<std::size_t>(hdr[p] - '0');
      has_digits = true;
      ++p;
    }
    if (!has_digits) {
      out.error = "malformed hunk old_start";
      return out;
    }
    const std::size_t target_idx = (old_start > 0u) ? (old_start - 1u) : 0u;
    if (target_idx < src_idx || target_idx > old_lines.size()) {
      out.error = "hunk line range out of bounds";
      return out;
    }
    while (src_idx < target_idx) {
      new_lines.push_back(old_lines[src_idx++]);
    }

    ++i;
    while (i < diff_lines.size()) {
      const std::string &ln = diff_lines[i];
      if (ln.starts_with("@@ ") || ln.starts_with("diff --git ") || ln.starts_with("--- ") ||
          ln.starts_with("+++ ")) {
        break;
      }
      if (ln.starts_with("\\ No newline")) {
        ++i;
        continue;
      }
      if (ln.empty()) {
        break;
      }
      const char tag = ln[0];
      const std::string payload = ln.substr(1u);
      if (tag == ' ') {
        if (src_idx >= old_lines.size() || old_lines[src_idx] != payload) {
          out.error = "hunk context mismatch";
          return out;
        }
        new_lines.push_back(old_lines[src_idx++]);
      } else if (tag == '-') {
        if (src_idx >= old_lines.size() || old_lines[src_idx] != payload) {
          out.error = "hunk removal mismatch";
          return out;
        }
        ++src_idx;
      } else if (tag == '+') {
        new_lines.push_back(payload);
      } else {
        break;
      }
      ++i;
    }
    ++out.hunks_applied;
  }

  if (out.hunks_applied == 0u) {
    out.error = "no unified diff hunks found";
    return out;
  }
  while (src_idx < old_lines.size()) {
    new_lines.push_back(old_lines[src_idx++]);
  }

  std::string rebuilt;
  for (std::size_t idx = 0; idx < new_lines.size(); ++idx) {
    rebuilt += new_lines[idx];
    if (idx + 1u < new_lines.size() || had_trailing_nl || !out.existed_before) {
      rebuilt.push_back('\n');
    }
  }

  if (resolved->has_parent_path()) {
    std::filesystem::create_directories(resolved->parent_path(), ec);
  }
  const std::filesystem::path tmp_path = std::filesystem::path(resolved->string() + ".pchat_tmp");
  {
    std::ofstream ofs(tmp_path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
      out.error = "cannot write temporary patch file";
      return out;
    }
    ofs.write(rebuilt.data(), static_cast<std::streamsize>(rebuilt.size()));
    if (!ofs) {
      out.error = "failed writing temporary patch file";
      return out;
    }
  }
  std::filesystem::rename(tmp_path, *resolved, ec);
  if (ec) {
    std::error_code rm_ec;
    std::filesystem::remove(tmp_path, rm_ec);
    std::ofstream ofs(*resolved, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
      out.error = "cannot write target file";
      return out;
    }
    ofs.write(rebuilt.data(), static_cast<std::streamsize>(rebuilt.size()));
    if (!ofs) {
      out.error = "failed writing target file";
      return out;
    }
  }
  out.ok = true;
  return out;
}

[[nodiscard]] inline bool rollback_unified_diff_backup(
    const std::filesystem::path &workspace_root, std::string_view rel_path,
    std::string_view backup_content, bool existed_before) {
  const auto resolved = resolve_diff_sandbox_path(workspace_root, rel_path);
  if (!resolved)
    return false;
  std::error_code ec;
  if (!existed_before) {
    (void)std::filesystem::remove(*resolved, ec);
    return !ec;
  }
  std::ofstream ofs(*resolved, std::ios::binary | std::ios::trunc);
  if (!ofs.is_open())
    return false;
  ofs.write(backup_content.data(), static_cast<std::streamsize>(backup_content.size()));
  return static_cast<bool>(ofs);
}

[[nodiscard]] inline std::vector<native_bubble_cell> build_native_bubble_cells(
    const std::vector<core::timeline_event> &events,
    const std::set<std::string, std::less<>> &verified_senders = {},
    const std::set<std::string, std::less<>> &mismatched_senders = {},
    core::moment cluster_window_ms = 300'000, std::string_view fully_read_event_id = {},
    core::moment now_ms = 0) {
  std::map<std::string, std::size_t, std::less<>> thread_counts;
  std::map<std::string, std::size_t, std::less<>> event_index;
  for (std::size_t i = 0; i < events.size(); ++i) {
    const auto &ev = events[i];
    if (!ev.id.empty())
      event_index[ev.id.value] = i;
    if (ev.thread_root && !ev.thread_root->empty())
      ++thread_counts[ev.thread_root->value];
  }
  const auto grouped =
      build_grouped_timeline(events, verified_senders, mismatched_senders, cluster_window_ms);
  std::vector<native_bubble_cell> cells;
  cells.reserve(events.size());
  std::int64_t prev_day = -1;
  bool mark_next_unread = false;
  for (std::size_t i = 0; i < events.size(); ++i) {
    const auto &ev = events[i];
    const auto &g = grouped[i];
    native_bubble_cell c;
    c.event_id = ev.id.value;
    c.sender = ev.sender.value;
    c.sender_display_name =
        ev.sender_display_name.empty() ? ev.sender.value : ev.sender_display_name;
    c.avatar_initials = make_avatar_initials(c.sender_display_name, c.sender);
    c.avatar_argb = voyage_mxid_argb(c.sender);
    c.redacted = (ev.kind == core::message_kind::redacted);
    c.body = c.redacted ? std::string("[Message redacted]") : ev.body;
    c.outgoing = ev.outgoing;
    c.compact_continuation = g.compact_continuation;
    c.encrypted = ev.encrypted;
    c.edited = g.edited;
    c.shield_level = static_cast<std::uint8_t>(g.shield);
    c.shield_badge = g.shield_badge;
    c.delivery_badge = g.delivery_badge;
    const auto dstate = ev.delivery;
    c.delivery_state =
        (dstate == core::delivery_state::local_echo)       ? 0u
        : (dstate == core::delivery_state::offline_queued) ? 1u
        : (dstate == core::delivery_state::retrying)       ? 2u
        : (dstate == core::delivery_state::failed)         ? 3u
                                                           : 4u;
    c.can_retry = ev.outgoing && (c.delivery_state == 1u || c.delivery_state == 2u ||
                                  c.delivery_state == 3u);
    c.reaction_pills = g.reaction_pills;
    c.time_hhmm = format_hhmm_local(ev.origin_server_ts);
    if (ev.origin_server_ts > 0) {
      const std::int64_t ev_day = ev.origin_server_ts / 86'400'000;
      if (ev_day != prev_day) {
        c.date_divider = format_date_divider_local(ev.origin_server_ts, now_ms);
        prev_day = ev_day;
      }
    }
    if (mark_next_unread) {
      c.unread_divider_before = true;
      mark_next_unread = false;
    }
    if (!fully_read_event_id.empty() && ev.id.value == fully_read_event_id)
      mark_next_unread = true;
    c.rich_spans = parse_bubble_rich_spans(c.body);
    if (!c.redacted)
      extract_agent_diff_summary(c.body, c);
    if (ev.attachment) {
      c.media_mxc_url = ev.attachment->mxc_url;
      c.media_filename = ev.attachment->filename;
      c.media_mimetype = ev.attachment->mimetype;
      if (ev.attachment->duration_ms > 0u || !ev.attachment->waveform.empty() ||
          ev.attachment->mimetype.starts_with("audio/")) {
        c.is_voice_note = true;
        c.voice_duration_ms = ev.attachment->duration_ms;
        c.voice_waveform = ev.attachment->waveform;
      }
    }
    if (ev.poll && !c.redacted) {
      c.is_poll = true;
      c.poll_closed = ev.poll->closed;
      c.poll_question = ev.poll->question;
      const auto tally = ev.poll->tally();
      std::size_t total_v = 0;
      for (const auto &[_, cnt] : tally)
        total_v += cnt;
      c.poll_total_votes = total_v;
      for (const auto &[aid, lbl] : ev.poll->choices) {
        const std::size_t cnt = tally.contains(aid) ? tally.at(aid) : 0u;
        const std::uint32_t pct =
            total_v > 0u ? static_cast<std::uint32_t>((cnt * 100u) / total_v) : 0u;
        c.poll_options.push_back({aid, lbl, cnt, pct});
      }
    }
    if (ev.agent_meta && !c.redacted) {
      c.is_agent = true;
      c.agent_model = ev.agent_meta->model_id;
      c.agent_thinking = ev.agent_meta->thinking_text;
      c.agent_thinking_expanded = ev.agent_meta->thinking_expanded;
      c.agent_tool_count = ev.agent_meta->tool_calls.size();
    }
    if (!c.redacted) {
      auto [lang, code] = extract_first_code_fence(c.body);
      c.code_block_lang = std::move(lang);
      c.code_block_body = std::move(code);
    }
    if (const auto it = thread_counts.find(ev.id.value); it != thread_counts.end())
      c.thread_reply_count = it->second;
    if (ev.reply_to && !ev.reply_to->empty()) {
      if (const auto rit = event_index.find(ev.reply_to->value); rit != event_index.end()) {
        const auto &parent = events[rit->second];
        c.reply_preview_sender = parent.sender_display_name.empty() ? parent.sender.value
                                                                    : parent.sender_display_name;
        std::string snip =
            (parent.kind == core::message_kind::redacted) ? "[Message redacted]" : parent.body;
        for (char &ch : snip)
          if (ch == '\n' || ch == '\r')
            ch = ' ';
        if (snip.size() > 84u)
          snip = snip.substr(0, 81u) + "...";
        c.reply_preview_snippet = std::move(snip);
      } else {
        c.reply_preview_sender = "Reply";
        c.reply_preview_snippet = ev.reply_to->value;
      }
    }
    cells.push_back(std::move(c));
  }
  return cells;
}

[[nodiscard]] inline std::string serialize_native_bubble_cell_json(const native_bubble_cell &c) {
  core::json::object o;
  o.insert_or_assign("event_id", core::json::value(c.event_id));
  o.insert_or_assign("sender", core::json::value(c.sender));
  o.insert_or_assign("sender_display_name", core::json::value(c.sender_display_name));
  o.insert_or_assign("avatar_initials", core::json::value(c.avatar_initials));
  o.insert_or_assign("avatar_argb",
                     core::json::value(static_cast<std::int64_t>(c.avatar_argb)));
  o.insert_or_assign("body", core::json::value(c.body));
  o.insert_or_assign("outgoing", core::json::value(c.outgoing));
  o.insert_or_assign("compact", core::json::value(c.compact_continuation));
  o.insert_or_assign("encrypted", core::json::value(c.encrypted));
  o.insert_or_assign("edited", core::json::value(c.edited));
  o.insert_or_assign("redacted", core::json::value(c.redacted));
  o.insert_or_assign("shield_level",
                     core::json::value(static_cast<std::int64_t>(c.shield_level)));
  o.insert_or_assign("shield_badge", core::json::value(c.shield_badge));
  o.insert_or_assign("delivery_badge", core::json::value(c.delivery_badge));
  o.insert_or_assign("delivery_state",
                     core::json::value(static_cast<std::int64_t>(c.delivery_state)));
  o.insert_or_assign("can_retry", core::json::value(c.can_retry));
  core::json::array pills;
  for (const auto &p : c.reaction_pills)
    pills.push_back(core::json::value(p));
  o.insert_or_assign("reaction_pills", core::json::value(std::move(pills)));
  o.insert_or_assign("media_mxc_url", core::json::value(c.media_mxc_url));
  o.insert_or_assign("media_filename", core::json::value(c.media_filename));
  o.insert_or_assign("media_mimetype", core::json::value(c.media_mimetype));
  o.insert_or_assign("thread_reply_count",
                     core::json::value(static_cast<std::int64_t>(c.thread_reply_count)));
  o.insert_or_assign("is_poll", core::json::value(c.is_poll));
  o.insert_or_assign("poll_closed", core::json::value(c.poll_closed));
  o.insert_or_assign("poll_question", core::json::value(c.poll_question));
  o.insert_or_assign("poll_total_votes",
                     core::json::value(static_cast<std::int64_t>(c.poll_total_votes)));
  core::json::array popts;
  for (const auto &po : c.poll_options) {
    core::json::object po_obj;
    po_obj.insert_or_assign("id", core::json::value(po.id));
    po_obj.insert_or_assign("label", core::json::value(po.label));
    po_obj.insert_or_assign("votes", core::json::value(static_cast<std::int64_t>(po.votes)));
    po_obj.insert_or_assign("pct", core::json::value(static_cast<std::int64_t>(po.pct)));
    popts.push_back(core::json::value(std::move(po_obj)));
  }
  o.insert_or_assign("poll_options", core::json::value(std::move(popts)));
  o.insert_or_assign("is_agent", core::json::value(c.is_agent));
  o.insert_or_assign("agent_model", core::json::value(c.agent_model));
  o.insert_or_assign("agent_thinking", core::json::value(c.agent_thinking));
  o.insert_or_assign("agent_thinking_expanded", core::json::value(c.agent_thinking_expanded));
  o.insert_or_assign("agent_tool_count",
                     core::json::value(static_cast<std::int64_t>(c.agent_tool_count)));
  o.insert_or_assign("code_block_lang", core::json::value(c.code_block_lang));
  o.insert_or_assign("has_code_block", core::json::value(!c.code_block_body.empty()));
  o.insert_or_assign("is_voice_note", core::json::value(c.is_voice_note));
  o.insert_or_assign("voice_duration_ms",
                     core::json::value(static_cast<std::int64_t>(c.voice_duration_ms)));
  core::json::array wf;
  for (const std::uint16_t v : c.voice_waveform)
    wf.push_back(core::json::value(static_cast<std::int64_t>(v)));
  o.insert_or_assign("voice_waveform", core::json::value(std::move(wf)));
  o.insert_or_assign("has_pending_hitl", core::json::value(c.has_pending_hitl));
  o.insert_or_assign("hitl_tool_name", core::json::value(c.hitl_tool_name));
  o.insert_or_assign("hitl_preview", core::json::value(c.hitl_preview));
  o.insert_or_assign("time_hhmm", core::json::value(c.time_hhmm));
  o.insert_or_assign("date_divider", core::json::value(c.date_divider));
  o.insert_or_assign("unread_divider_before", core::json::value(c.unread_divider_before));
  core::json::array rspans;
  for (const auto &sp : c.rich_spans) {
    core::json::object so;
    so.insert_or_assign("kind", core::json::value(sp.kind));
    so.insert_or_assign("text", core::json::value(sp.text));
    rspans.push_back(core::json::value(std::move(so)));
  }
  o.insert_or_assign("rich_spans", core::json::value(std::move(rspans)));
  o.insert_or_assign("has_diff_card", core::json::value(c.has_diff_card));
  o.insert_or_assign("diff_file_path", core::json::value(c.diff_file_path));
  o.insert_or_assign("diff_added_lines",
                     core::json::value(static_cast<std::int64_t>(c.diff_added_lines)));
  o.insert_or_assign("diff_removed_lines",
                     core::json::value(static_cast<std::int64_t>(c.diff_removed_lines)));
  o.insert_or_assign("diff_preview", core::json::value(c.diff_preview));
  o.insert_or_assign("diff_status", core::json::value(c.diff_status));
  o.insert_or_assign("reply_preview_sender", core::json::value(c.reply_preview_sender));
  o.insert_or_assign("reply_preview_snippet", core::json::value(c.reply_preview_snippet));
  core::json::array dlines;
  for (const auto &dl : c.diff_lines)
    dlines.push_back(core::json::value(dl));
  o.insert_or_assign("diff_lines", core::json::value(std::move(dlines)));
  return core::json::dump_canonical(core::json::value(std::move(o)));
}

// ============================================================================
// M315: Rich 2-Line Native Room List Cell Model (Avatar, Preview, Time, Unread)
// ============================================================================

struct native_room_row_cell {
  std::string room_id;
  std::string name;
  std::string avatar_initials;
  std::uint32_t avatar_argb = 0xFF00BCD4u;
  std::string protocol;
  bool encrypted = false;
  std::string last_preview;
  std::string time_hhmm;
  std::uint32_t unread_count = 0;
  std::uint32_t highlight_count = 0;
  bool active = false;
  bool has_draft = false;
};

[[nodiscard]] inline std::vector<native_room_row_cell> build_native_room_row_cells(
    const core::chat_store &store) {
  std::vector<native_room_row_cell> out;
  for (const auto &rm : store.rooms) {
    if (!store.room_visible_for_filter(rm))
      continue;
    native_room_row_cell r;
    r.room_id = rm.id.value;
    r.name = rm.name.empty() ? rm.id.value : rm.name;
    r.avatar_initials = make_avatar_initials(r.name, r.room_id);
    r.avatar_argb = voyage_mxid_argb(r.room_id);
    r.protocol = (rm.protocol == core::protocol_kind::matrix) ? "matrix"
                 : (rm.protocol == core::protocol_kind::irc)  ? "irc"
                 : (rm.protocol == core::protocol_kind::xmpp) ? "xmpp"
                                                              : "agent";
    r.encrypted = (rm.encryption != core::encryption_state::none);
    r.unread_count = rm.unread_count;
    r.highlight_count = rm.highlight_count;
    r.active = (store.active_room && *store.active_room == rm.id);
    r.has_draft = rm.has_draft;
    r.last_preview = rm.last_preview;
    core::moment ts = rm.last_activity_ts;
    if (const auto *tl = store.timeline_of(rm.id.value); tl && !tl->empty()) {
      const auto &back = tl->back();
      if (r.last_preview.empty())
        r.last_preview = back.sender_display_name + ": " + back.body;
      if (back.origin_server_ts > ts)
        ts = back.origin_server_ts;
    }
    for (char &ch : r.last_preview)
      if (ch == '\n' || ch == '\r')
        ch = ' ';
    if (r.last_preview.size() > 54u)
      r.last_preview = r.last_preview.substr(0, 51u) + "...";
    r.time_hhmm = format_hhmm_local(ts);
    out.push_back(std::move(r));
  }
  return out;
}

[[nodiscard]] inline std::string serialize_native_room_row_json(const native_room_row_cell &r) {
  core::json::object o;
  o.insert_or_assign("room_id", core::json::value(r.room_id));
  o.insert_or_assign("name", core::json::value(r.name));
  o.insert_or_assign("avatar_initials", core::json::value(r.avatar_initials));
  o.insert_or_assign("avatar_argb",
                     core::json::value(static_cast<std::int64_t>(r.avatar_argb)));
  o.insert_or_assign("protocol", core::json::value(r.protocol));
  o.insert_or_assign("encrypted", core::json::value(r.encrypted));
  o.insert_or_assign("last_preview", core::json::value(r.last_preview));
  o.insert_or_assign("time_hhmm", core::json::value(r.time_hhmm));
  o.insert_or_assign("unread_count",
                     core::json::value(static_cast<std::int64_t>(r.unread_count)));
  o.insert_or_assign("highlight_count",
                     core::json::value(static_cast<std::int64_t>(r.highlight_count)));
  o.insert_or_assign("active", core::json::value(r.active));
  o.insert_or_assign("has_draft", core::json::value(r.has_draft));
  return core::json::dump_canonical(core::json::value(std::move(o)));
}

// ============================================================================
// M282: Native OS Drag-and-Drop File Staging & Safe Path/MIME Sanitizer
// ============================================================================

struct dropped_file_item {
  std::string filename;
  std::string clean_path;
  std::string mimetype;
  std::uint64_t size_bytes = 0;
  bool encrypted = true;
  bool is_image = false;
};

class drag_drop_staging_model {
 public:
  static constexpr std::uint64_t kMaxUploadBytes = 100u * 1024u * 1024u;

  bool drop_file(std::string_view raw_path_or_name, std::uint64_t size_bytes,
                 bool encrypt_e2ee = true) {
    if (raw_path_or_name.empty() || size_bytes > kMaxUploadBytes)
      return false;
    std::string cleaned;
    std::string_view sv = raw_path_or_name;
    if (sv.starts_with("file://"))
      sv.remove_prefix(7u);
    for (const char ch : sv) {
      if (static_cast<unsigned char>(ch) >= 0x20u && ch != 0x7Fu)
        cleaned.push_back(ch);
    }
    if (cleaned.empty() || cleaned.find("..") != std::string::npos)
      return false;
    const std::size_t slash = cleaned.find_last_of("/\\");
    std::string fname = (slash == std::string::npos) ? cleaned : cleaned.substr(slash + 1u);
    if (fname.empty())
      return false;

    std::string lower_ext;
    if (const std::size_t dot = fname.find_last_of('.'); dot != std::string::npos) {
      for (std::size_t i = dot; i < fname.size(); ++i)
        lower_ext.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(fname[i]))));
    }
    std::string mime = "application/octet-stream";
    bool is_img = false;
    if (lower_ext == ".png") {
      mime = "image/png";
      is_img = true;
    } else if (lower_ext == ".jpg" || lower_ext == ".jpeg") {
      mime = "image/jpeg";
      is_img = true;
    } else if (lower_ext == ".webp") {
      mime = "image/webp";
      is_img = true;
    } else if (lower_ext == ".gif") {
      mime = "image/gif";
      is_img = true;
    } else if (lower_ext == ".ogg" || lower_ext == ".opus") {
      mime = "audio/ogg";
    } else if (lower_ext == ".mp4" || lower_ext == ".webm") {
      mime = "video/mp4";
    } else if (lower_ext == ".pdf") {
      mime = "application/pdf";
    } else if (lower_ext == ".txt" || lower_ext == ".md" || lower_ext == ".cc") {
      mime = "text/plain";
    }
    items_.push_back({std::move(fname), std::move(cleaned), std::move(mime), size_bytes,
                      encrypt_e2ee, is_img});
    return true;
  }

  void clear() { items_.clear(); }
  bool remove_at(std::size_t idx) {
    if (idx >= items_.size())
      return false;
    items_.erase(items_.begin() + static_cast<std::ptrdiff_t>(idx));
    return true;
  }
  [[nodiscard]] std::size_t count() const noexcept { return items_.size(); }
  [[nodiscard]] const std::vector<dropped_file_item> &items() const noexcept { return items_; }

  [[nodiscard]] std::string serialize_preview_strip_json(bool strip_exif) const {
    core::json::object root;
    root.insert_or_assign("count", core::json::value(static_cast<std::int64_t>(items_.size())));
    root.insert_or_assign("strip_exif", core::json::value(strip_exif));
    core::json::array arr;
    for (std::size_t i = 0; i < items_.size(); ++i) {
      const auto &it = items_[i];
      core::json::object o;
      o.insert_or_assign("index", core::json::value(static_cast<std::int64_t>(i)));
      o.insert_or_assign("filename", core::json::value(it.filename));
      o.insert_or_assign("clean_path", core::json::value(it.clean_path));
      o.insert_or_assign("mimetype", core::json::value(it.mimetype));
      o.insert_or_assign("size_bytes", core::json::value(static_cast<std::int64_t>(it.size_bytes)));
      const std::string sz_lbl =
          it.size_bytes >= 1024u * 1024u
              ? (std::to_string((it.size_bytes + 512u * 1024u) / (1024u * 1024u)) + " MiB")
              : (std::to_string(std::max<std::uint64_t>(1u, (it.size_bytes + 1023u) / 1024u)) +
                 " KiB");
      o.insert_or_assign("size_label", core::json::value(sz_lbl));
      o.insert_or_assign("is_image", core::json::value(it.is_image));
      o.insert_or_assign("encrypted", core::json::value(it.encrypted));
      o.insert_or_assign("badge",
                         core::json::value(std::string(it.is_image && strip_exif
                                                           ? "EXIF Stripped | E2EE"
                                                           : (it.encrypted ? "E2EE" : "Plain"))));
      arr.push_back(core::json::value(std::move(o)));
    }
    root.insert_or_assign("cards", core::json::value(std::move(arr)));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

  [[nodiscard]] std::string compact_summary() const {
    if (items_.empty())
      return {};
    if (items_.size() == 1u) {
      return "Staged: " + items_[0].filename + " (" + items_[0].mimetype +
             (items_[0].encrypted ? ", E2EE)" : ")");
    }
    return "Staged: " + std::to_string(items_.size()) + " files (first: " + items_[0].filename +
           ")";
  }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("count", core::json::value(static_cast<std::int64_t>(items_.size())));
    root.insert_or_assign("summary", core::json::value(compact_summary()));
    core::json::array arr;
    for (const auto &it : items_) {
      core::json::object o;
      o.insert_or_assign("filename", core::json::value(it.filename));
      o.insert_or_assign("clean_path", core::json::value(it.clean_path));
      o.insert_or_assign("mimetype", core::json::value(it.mimetype));
      o.insert_or_assign("size_bytes", core::json::value(static_cast<std::int64_t>(it.size_bytes)));
      o.insert_or_assign("encrypted", core::json::value(it.encrypted));
      o.insert_or_assign("is_image", core::json::value(it.is_image));
      arr.push_back(core::json::value(std::move(o)));
    }
    root.insert_or_assign("files", core::json::value(std::move(arr)));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  std::vector<dropped_file_item> items_;
};

// ============================================================================
// M282: Native Cross-Platform OS Notification & Dock/Tray Badge Queue
// ============================================================================

struct native_os_notification {
  std::string id;
  std::string room_id;
  std::string event_id;
  std::string title;
  std::string body;
  bool mention = false;
  bool acknowledged = false;
};

class native_notification_queue {
 public:
  void set_dnd(bool dnd) noexcept { dnd_ = dnd; }
  [[nodiscard]] bool dnd() const noexcept { return dnd_; }

  bool push(native_os_notification n) {
    if (dnd_ || n.id.empty())
      return false;
    for (const auto &cur : items_) {
      if (cur.id == n.id)
        return false;
    }
    if (items_.size() >= 64u)
      items_.erase(items_.begin());
    items_.push_back(std::move(n));
    return true;
  }

  bool acknowledge(std::string_view id) {
    for (auto &n : items_) {
      if (n.id == id && !n.acknowledged) {
        n.acknowledged = true;
        return true;
      }
    }
    return false;
  }

  void acknowledge_room(std::string_view room_id) {
    for (auto &n : items_) {
      if (n.room_id == room_id)
        n.acknowledged = true;
    }
  }

  [[nodiscard]] std::size_t unread_count() const noexcept {
    std::size_t cnt = 0;
    for (const auto &n : items_)
      if (!n.acknowledged)
        ++cnt;
    return cnt;
  }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("dnd", core::json::value(dnd_));
    root.insert_or_assign("unread_count",
                          core::json::value(static_cast<std::int64_t>(unread_count())));
    core::json::array arr;
    for (const auto &n : items_) {
      if (n.acknowledged)
        continue;
      core::json::object o;
      o.insert_or_assign("id", core::json::value(n.id));
      o.insert_or_assign("room_id", core::json::value(n.room_id));
      o.insert_or_assign("event_id", core::json::value(n.event_id));
      o.insert_or_assign("title", core::json::value(n.title));
      o.insert_or_assign("body", core::json::value(n.body));
      o.insert_or_assign("mention", core::json::value(n.mention));
      arr.push_back(core::json::value(std::move(o)));
    }
    root.insert_or_assign("pending", core::json::value(std::move(arr)));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  bool dnd_ = false;
  std::vector<native_os_notification> items_;
};

// ============================================================================
// M299: Live Multi-Room Ranked Search, Pinned Messages Bar & Room Members Ops
// ============================================================================

struct live_search_hit {
  std::string room_id;
  std::string event_id;
  std::size_t bubble_index = 0;
  std::string sender;
  std::string snippet;
  double score = 0.0;
};

class live_search_model {
 public:
  void run_query(const core::chat_store &store, std::string_view active_room_id,
                 std::string_view raw_query, bool all_rooms = false) {
    last_query_ = std::string(raw_query);
    all_rooms_ = all_rooms;
    hits_.clear();

    std::string sender_filter;
    bool need_media = false;
    bool need_e2ee = false;
    bool need_poll = false;
    bool need_code = false;
    std::vector<std::string> terms;

    auto to_lower = [](std::string_view sv) {
      std::string s;
      s.reserve(sv.size());
      for (const char ch : sv)
        s.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
      return s;
    };

    std::size_t pos = 0;
    while (pos < raw_query.size()) {
      while (pos < raw_query.size() && raw_query[pos] == ' ')
        ++pos;
      if (pos >= raw_query.size())
        break;
      std::size_t end = raw_query.find(' ', pos);
      if (end == std::string_view::npos)
        end = raw_query.size();
      const std::string tok = to_lower(raw_query.substr(pos, end - pos));
      pos = end;
      if (tok.starts_with("sender:"))
        sender_filter = tok.substr(7u);
      else if (tok.starts_with("from:"))
        sender_filter = tok.substr(5u);
      else if (tok == "has:media")
        need_media = true;
      else if (tok == "has:e2ee")
        need_e2ee = true;
      else if (tok == "has:poll")
        need_poll = true;
      else if (tok == "has:code")
        need_code = true;
      else if (!tok.empty())
        terms.push_back(tok);
    }

    auto scan_room = [&](const std::string &rid, const std::vector<core::timeline_event> &tl) {
      for (std::size_t i = 0; i < tl.size(); ++i) {
        const auto &ev = tl[i];
        if (ev.kind == core::message_kind::redacted)
          continue;
        if (need_media && !ev.attachment.has_value())
          continue;
        if (need_e2ee && !ev.encrypted)
          continue;
        if (need_poll && !ev.poll.has_value())
          continue;
        if (need_code && ev.body.find("```") == std::string::npos)
          continue;
        const std::string sender_l = to_lower(ev.sender.value + " " + ev.sender_display_name);
        if (!sender_filter.empty() && sender_l.find(sender_filter) == std::string::npos)
          continue;
        const std::string body_l = to_lower(ev.body);
        double score = 1.0;
        bool matched_all = true;
        for (const auto &t : terms) {
          const std::size_t p = body_l.find(t);
          if (p == std::string::npos && sender_l.find(t) == std::string::npos) {
            matched_all = false;
            break;
          }
          score += (p == 0u) ? 4.0 : 2.0;
        }
        if (!matched_all)
          continue;
        score += static_cast<double>(i) * 0.01;  // Slight recency boost.
        std::string snip = ev.body;
        if (snip.size() > 120u)
          snip = snip.substr(0, 117u) + "...";
        hits_.push_back({rid, ev.id.value, i,
                         ev.sender_display_name.empty() ? ev.sender.value : ev.sender_display_name,
                         std::move(snip), score});
      }
    };

    if (all_rooms) {
      for (const auto &[rid, tl] : store.timelines)
        scan_room(rid, tl);
    } else if (const auto *tl = store.timeline_of(active_room_id)) {
      scan_room(std::string(active_room_id), *tl);
    }

    std::sort(hits_.begin(), hits_.end(),
              [](const live_search_hit &a, const live_search_hit &b) { return a.score > b.score; });
    if (hits_.size() > 50u)
      hits_.resize(50u);
  }

  [[nodiscard]] const std::vector<live_search_hit> &hits() const noexcept { return hits_; }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("query", core::json::value(last_query_));
    root.insert_or_assign("all_rooms", core::json::value(all_rooms_));
    root.insert_or_assign("count", core::json::value(static_cast<std::int64_t>(hits_.size())));
    core::json::array arr;
    for (const auto &h : hits_) {
      core::json::object o;
      o.insert_or_assign("room_id", core::json::value(h.room_id));
      o.insert_or_assign("event_id", core::json::value(h.event_id));
      o.insert_or_assign("bubble_index",
                         core::json::value(static_cast<std::int64_t>(h.bubble_index)));
      o.insert_or_assign("sender", core::json::value(h.sender));
      o.insert_or_assign("snippet", core::json::value(h.snippet));
      arr.push_back(core::json::value(std::move(o)));
    }
    root.insert_or_assign("hits", core::json::value(std::move(arr)));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  std::string last_query_;
  bool all_rooms_ = false;
  std::vector<live_search_hit> hits_;
};

struct pinned_bar_entry {
  std::string event_id;
  std::size_t bubble_index = 0;
  std::string sender;
  std::string preview;
};

class pinned_messages_bar_model {
 public:
  void rebuild(const core::chat_store &store, std::string_view room_id) {
    room_id_ = std::string(room_id);
    entries_.clear();
    const auto *rs = store.find_room(room_id);
    if (!rs) {
      active_idx_ = 0;
      return;
    }
    const auto *tl = store.timeline_of(room_id);
    for (const auto &pid : rs->pinned_events) {
      pinned_bar_entry e;
      e.event_id = pid.value;
      e.sender = "Pinned";
      e.preview = pid.value;
      if (tl) {
        for (std::size_t i = 0; i < tl->size(); ++i) {
          if ((*tl)[i].id == pid) {
            e.bubble_index = i;
            e.sender = (*tl)[i].sender_display_name.empty() ? (*tl)[i].sender.value
                                                            : (*tl)[i].sender_display_name;
            e.preview = (*tl)[i].body.size() > 80u ? ((*tl)[i].body.substr(0, 77u) + "...")
                                                   : (*tl)[i].body;
            break;
          }
        }
      }
      entries_.push_back(std::move(e));
    }
    if (active_idx_ >= entries_.size())
      active_idx_ = 0;
  }

  void cycle_next() {
    if (!entries_.empty())
      active_idx_ = (active_idx_ + 1u) % entries_.size();
  }

  bool unpin(core::chat_store &store, std::string_view room_id, std::string_view event_id) {
    auto *rs = store.find_room(room_id);
    if (!rs)
      return false;
    const auto it = std::find_if(rs->pinned_events.begin(), rs->pinned_events.end(),
                                 [&](const core::event_id &id) { return id.value == event_id; });
    if (it == rs->pinned_events.end())
      return false;
    rs->pinned_events.erase(it);
    rebuild(store, room_id);
    return true;
  }

  [[nodiscard]] std::size_t count() const noexcept { return entries_.size(); }
  [[nodiscard]] std::size_t active_index() const noexcept { return active_idx_; }
  [[nodiscard]] const pinned_bar_entry *current() const noexcept {
    return active_idx_ < entries_.size() ? &entries_[active_idx_] : nullptr;
  }

  [[nodiscard]] std::string banner_text() const {
    if (entries_.empty())
      return {};
    const auto &cur = entries_[active_idx_];
    return "Pinned (" + std::to_string(active_idx_ + 1u) + "/" + std::to_string(entries_.size()) +
           ") " + cur.sender + ": " + cur.preview;
  }

  [[nodiscard]] std::string format_human_summary() const {
    if (entries_.empty())
      return "Pinned Messages: none in this room.";
    std::string out = "Pinned Messages (" + std::to_string(entries_.size()) + "):\n";
    const std::size_t cap = std::min<std::size_t>(entries_.size(), 6u);
    for (std::size_t i = 0; i < cap; ++i) {
      out += (i == active_idx_ ? "  > " : "  * ") + entries_[i].sender + ": " +
             entries_[i].preview + "\n";
    }
    return out;
  }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("room_id", core::json::value(room_id_));
    root.insert_or_assign("count", core::json::value(static_cast<std::int64_t>(entries_.size())));
    root.insert_or_assign("active_index",
                          core::json::value(static_cast<std::int64_t>(active_idx_)));
    root.insert_or_assign("banner", core::json::value(banner_text()));
    if (const auto *cur = current()) {
      root.insert_or_assign("current_event_id", core::json::value(cur->event_id));
      root.insert_or_assign("current_bubble_index",
                            core::json::value(static_cast<std::int64_t>(cur->bubble_index)));
    }
    core::json::array arr;
    for (const auto &e : entries_) {
      core::json::object o;
      o.insert_or_assign("event_id", core::json::value(e.event_id));
      o.insert_or_assign("bubble_index",
                         core::json::value(static_cast<std::int64_t>(e.bubble_index)));
      o.insert_or_assign("sender", core::json::value(e.sender));
      o.insert_or_assign("preview", core::json::value(e.preview));
      arr.push_back(core::json::value(std::move(o)));
    }
    root.insert_or_assign("pins", core::json::value(std::move(arr)));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  std::string room_id_;
  std::size_t active_idx_ = 0;
  std::vector<pinned_bar_entry> entries_;
};

struct room_member_action_result {
  bool ok = false;
  std::string action;
  std::string target_user;
  std::int32_t new_power_level = 0;
  std::string dm_room_id;
  std::string detail;
};

[[nodiscard]] inline room_member_action_result apply_room_member_action(
    core::chat_store &store, std::string_view room_id, std::string_view actor,
    std::string_view target_user, std::string_view action) {
  room_member_action_result res;
  res.action = std::string(action);
  res.target_user = std::string(target_user);
  if (target_user.empty()) {
    res.detail = "Target user ID is required";
    return res;
  }
  auto *rs = store.find_room(room_id);
  if (!rs) {
    res.detail = "Room not found";
    return res;
  }
  const std::string tgt(target_user);

  if (action == "verify_sas") {
    res.ok = true;
    res.new_power_level = rs->powers.level_of(tgt);
    res.detail = "Started SAS emoji verification with " + tgt;
    return res;
  }
  if (action == "start_dm") {
    const std::string dm_id = "!dm-" + tgt;
    if (!store.find_room(dm_id)) {
      core::room_summary dm;
      dm.id = core::room_id{dm_id};
      dm.name = "DM " + tgt;
      dm.kind = core::room_kind::direct;
      dm.encryption = core::encryption_state::verified;
      dm.members[tgt] = tgt;
      dm.members[std::string(actor)] = "You";
      dm.member_count = 2;
      store.rooms.push_back(std::move(dm));
    }
    store.active_room = core::room_id{dm_id};
    res.ok = true;
    res.dm_room_id = dm_id;
    res.detail = "Opened encrypted DM " + dm_id;
    return res;
  }
  if (rs->powers.is_privileged_creator(tgt)) {
    res.detail = "MSC4289 rejected: privileged room creator cannot be modified, kicked, or banned";
    return res;
  }
  if (action == "promote") {
    if (!rs->powers.can_modify_user_power(actor, tgt, 50)) {
      res.detail = "Insufficient power level to promote " + tgt;
      return res;
    }
    rs->powers.users[tgt] = 50;
    res.ok = true;
    res.new_power_level = 50;
    res.detail = "Promoted " + tgt + " to Moderator (PL 50)";
    return res;
  }
  if (action == "demote") {
    if (!rs->powers.can_modify_user_power(actor, tgt, 0)) {
      res.detail = "Insufficient power level to demote " + tgt;
      return res;
    }
    rs->powers.users[tgt] = 0;
    res.ok = true;
    res.new_power_level = 0;
    res.detail = "Demoted " + tgt + " to Default (PL 0)";
    return res;
  }
  if (action == "kick") {
    if (!rs->powers.can_kick(actor)) {
      res.detail = "Insufficient power level to kick " + tgt;
      return res;
    }
    rs->members.erase(tgt);
    rs->member_count = static_cast<std::uint32_t>(rs->members.size());
    res.ok = true;
    res.detail = "Kicked " + tgt + " from room";
    return res;
  }
  if (action == "ban") {
    if (!rs->powers.can_ban(actor)) {
      res.detail = "Insufficient power level to ban " + tgt;
      return res;
    }
    rs->members.erase(tgt);
    rs->banned_users[tgt] = "Banned via Native Room Members UI";
    rs->member_count = static_cast<std::uint32_t>(rs->members.size());
    res.ok = true;
    res.detail = "Banned " + tgt + " from room";
    return res;
  }
  if (action == "unban") {
    if (!rs->powers.can_ban(actor)) {
      res.detail = "Insufficient power level to unban " + tgt;
      return res;
    }
    rs->banned_users.erase(tgt);
    res.ok = true;
    res.detail = "Unbanned " + tgt;
    return res;
  }
  res.detail = "Unknown member action";
  return res;
}

// M305: Pure C++26 RIFF/WAVE 16-bit mono PCM synthesizer for real audible OS playback
// (AVAudioPlayer on macOS/iOS, dynamic winmm.dll PlaySoundW on Win32, SDL3 on Linux).
[[nodiscard]] inline std::vector<std::uint8_t> synthesize_pcm16_wav_tone(
    std::uint32_t sample_rate = 16000u, std::uint32_t duration_ms = 600u,
    double base_freq_hz = 440.0) {
  const std::uint32_t num_samples =
      std::max<std::uint32_t>(160u, (sample_rate * std::min<std::uint32_t>(duration_ms, 5000u)) / 1000u);
  const std::uint32_t data_bytes = num_samples * 2u;
  const std::uint32_t riff_size = 36u + data_bytes;
  std::vector<std::uint8_t> wav;
  wav.reserve(44u + data_bytes);
  auto put_u32 = [&](std::uint32_t v) {
    wav.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    wav.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
    wav.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
    wav.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFFu));
  };
  auto put_u16 = [&](std::uint16_t v) {
    wav.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    wav.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
  };
  wav.insert(wav.end(), {'R', 'I', 'F', 'F'});
  put_u32(riff_size);
  wav.insert(wav.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
  put_u32(16u);
  put_u16(1u);  // PCM
  put_u16(1u);  // Mono
  put_u32(sample_rate);
  put_u32(sample_rate * 2u);
  put_u16(2u);
  put_u16(16u);
  wav.insert(wav.end(), {'d', 'a', 't', 'a'});
  put_u32(data_bytes);
  constexpr double kTwoPi = 6.283185307179586;
  for (std::uint32_t i = 0; i < num_samples; ++i) {
    const double t = static_cast<double>(i) / static_cast<double>(sample_rate);
    const double env = (i < 400u) ? (static_cast<double>(i) / 400.0)
                                  : ((num_samples - i < 400u)
                                         ? (static_cast<double>(num_samples - i) / 400.0)
                                         : 1.0);
    const double s =
        0.35 * env * std::sin(kTwoPi * base_freq_hz * t) * (0.7 + 0.3 * std::sin(kTwoPi * 4.0 * t));
    const auto sample = static_cast<std::int16_t>(std::clamp(s * 32767.0, -32767.0, 32767.0));
    put_u16(static_cast<std::uint16_t>(sample));
  }
  return wav;
}

// M329: Wrap raw 16-bit mono PCM microphone samples (e.g. Win32 waveIn / SDL3 Audio) into RIFF/WAVE.
[[nodiscard]] inline std::vector<std::uint8_t> encode_pcm16_samples_to_wav(
    std::span<const std::int16_t> samples, std::uint32_t sample_rate = 16000u) {
  if (samples.empty())
    return {};
  const std::uint32_t sr = std::clamp<std::uint32_t>(sample_rate, 8000u, 96000u);
  const std::size_t max_samples = 16000u * 300u;
  const std::size_t n = std::min(samples.size(), max_samples);
  const std::uint32_t data_bytes = static_cast<std::uint32_t>(n * 2u);
  const std::uint32_t riff_size = 36u + data_bytes;
  std::vector<std::uint8_t> wav;
  wav.reserve(44u + data_bytes);
  auto put_u32 = [&](std::uint32_t v) {
    wav.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    wav.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
    wav.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
    wav.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFFu));
  };
  auto put_u16 = [&](std::uint16_t v) {
    wav.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    wav.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
  };
  wav.insert(wav.end(), {'R', 'I', 'F', 'F'});
  put_u32(riff_size);
  wav.insert(wav.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
  put_u32(16u);
  put_u16(1u);
  put_u16(1u);
  put_u32(sr);
  put_u32(sr * 2u);
  put_u16(2u);
  put_u16(16u);
  wav.insert(wav.end(), {'d', 'a', 't', 'a'});
  put_u32(data_bytes);
  for (std::size_t i = 0; i < n; ++i)
    put_u16(static_cast<std::uint16_t>(samples[i]));
  return wav;
}
// ============================================================================

class multi_protocol_connect_form {
 public:
  bool set_irc(std::string_view host, std::string_view nick, std::string_view channel = "#progressive",
               bool has_sasl_pass = false) {
    if (host.empty() || nick.empty())
      return false;
    irc_host_ = std::string(host);
    irc_nick_ = std::string(nick);
    irc_channel_ = channel.empty() ? std::string("#progressive") : std::string(channel);
    irc_sasl_configured_ = has_sasl_pass;
    last_status_ = "IRCv3 configured: " + irc_nick_ + "@" + irc_host_ + " (" + irc_channel_ + ")";
    return true;
  }

  bool set_xmpp(std::string_view jid, std::string_view muc_room = {}, bool omemo2 = true) {
    if (jid.empty() || jid.find('@') == std::string_view::npos)
      return false;
    xmpp_jid_ = std::string(jid);
    xmpp_muc_ = std::string(muc_room);
    xmpp_omemo2_ = omemo2;
    last_status_ = "XMPP configured: " + xmpp_jid_ + (omemo2 ? " [OMEMO 2]" : "");
    return true;
  }

  bool set_ai_provider(std::string_view kind, std::string_view base_url, std::string_view model,
                       bool has_api_key) {
    if (kind.empty() || model.empty())
      return false;
    ai_kind_ = std::string(kind);
    ai_base_url_ = std::string(base_url);
    ai_model_ = std::string(model);
    ai_key_set_ = has_api_key;
    last_status_ = "AI Provider configured: " + ai_kind_ + " / " + ai_model_;
    return true;
  }

  bool set_proxy(std::string_view kind, std::string_view host, std::uint16_t port) {
    if (kind.empty())
      return false;
    proxy_kind_ = std::string(kind);
    proxy_host_ = std::string(host);
    proxy_port_ = port;
    last_status_ = "Proxy configured: " + proxy_kind_ +
                   (proxy_host_.empty() ? std::string{} : (" " + proxy_host_ + ":" + std::to_string(port)));
    return true;
  }

  [[nodiscard]] const std::string &last_status() const noexcept { return last_status_; }

  [[nodiscard]] std::string format_human_summary() const {
    std::string out;
    out += "IRCv3: " +
           (irc_host_.empty()
                ? std::string("Not configured")
                : (irc_nick_ + "@" + irc_host_ + " (" + irc_channel_ + ")" +
                   (irc_sasl_configured_ ? " [SASL key set]" : ""))) +
           "\n";
    out += "XMPP: " +
           (xmpp_jid_.empty()
                ? std::string("Not configured")
                : (xmpp_jid_ + (xmpp_muc_.empty() ? std::string{} : (" | MUC: " + xmpp_muc_)) +
                   (xmpp_omemo2_ ? " [OMEMO 2]" : ""))) +
           "\n";
    out += "AI Provider: " +
           (ai_kind_.empty()
                ? std::string("Not configured")
                : (ai_kind_ + " / " + ai_model_ +
                   (ai_key_set_ ? " [API key stored]" : " [No key]"))) +
           "\n";
    out += "Proxy: " + proxy_kind_ +
           (proxy_host_.empty() ? std::string{}
                                : (" " + proxy_host_ + ":" + std::to_string(proxy_port_))) +
           "\n";
    out += "Status: " + last_status_;
    return out;
  }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("irc_host", core::json::value(irc_host_));
    root.insert_or_assign("irc_nick", core::json::value(irc_nick_));
    root.insert_or_assign("irc_channel", core::json::value(irc_channel_));
    root.insert_or_assign("irc_sasl_configured", core::json::value(irc_sasl_configured_));
    root.insert_or_assign("xmpp_jid", core::json::value(xmpp_jid_));
    root.insert_or_assign("xmpp_muc", core::json::value(xmpp_muc_));
    root.insert_or_assign("xmpp_omemo2", core::json::value(xmpp_omemo2_));
    root.insert_or_assign("ai_kind", core::json::value(ai_kind_));
    root.insert_or_assign("ai_base_url", core::json::value(ai_base_url_));
    root.insert_or_assign("ai_model", core::json::value(ai_model_));
    root.insert_or_assign("ai_key_configured", core::json::value(ai_key_set_));
    root.insert_or_assign("proxy_kind", core::json::value(proxy_kind_));
    root.insert_or_assign("proxy_host", core::json::value(proxy_host_));
    root.insert_or_assign("proxy_port",
                          core::json::value(static_cast<std::int64_t>(proxy_port_)));
    root.insert_or_assign("last_status", core::json::value(last_status_));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  std::string irc_host_;
  std::string irc_nick_;
  std::string irc_channel_;
  bool irc_sasl_configured_ = false;
  std::string xmpp_jid_;
  std::string xmpp_muc_;
  bool xmpp_omemo2_ = true;
  std::string ai_kind_;
  std::string ai_base_url_;
  std::string ai_model_;
  bool ai_key_set_ = false;
  std::string proxy_kind_ = "direct";
  std::string proxy_host_;
  std::uint16_t proxy_port_ = 0;
  std::string last_status_ = "Ready";
};

// ============================================================================
// M309: Cross-Platform Native Preferences / Settings Model (4 Categories)
// ============================================================================

class native_preferences_model {
 public:
  [[nodiscard]] static constexpr bool is_nonfree_push(std::string_view p) noexcept {
    return p == "apns" || p == "fcm" || p == "wns";
  }

  bool apply_setting(std::string_view key, std::string_view value) {
    if (key == "surface_mode") {
      if (value == "dark" || value == "oled" || value == "light") {
        surface_mode_ = std::string(value);
        return true;
      }
      return false;
    }
    if (key == "keymap") {
      if (value == "default" || value == "vim" || value == "emacs") {
        keymap_ = std::string(value);
        return true;
      }
      return false;
    }
    if (key == "language") {
      if (value == "cycle") {
        static constexpr std::array<std::string_view, 5> kLangs = {"en", "de", "ru", "es", "fr"};
        for (std::size_t i = 0; i < kLangs.size(); ++i) {
          if (kLangs[i] == language_) {
            language_ = std::string(kLangs[(i + 1u) % kLangs.size()]);
            return true;
          }
        }
        language_ = "en";
        return true;
      }
      if (value == "en" || value == "de" || value == "ru" || value == "es" || value == "fr") {
        language_ = std::string(value);
        return true;
      }
      return false;
    }
    if (key == "read_receipt_mode") {
      if (value == "public" || value == "private" || value == "off") {
        read_receipt_mode_ = std::string(value);
        return true;
      }
      return false;
    }
    if (key == "push_provider") {
      if (value == "unifiedpush" || value == "matrix-gateway") {
        push_provider_ = std::string(value);
        return true;
      }
      if (is_nonfree_push(value) && allow_nonfree_push_) {
        push_provider_ = std::string(value);
        return true;
      }
      return false;
    }
    const bool on = (value == "1" || value == "true" || value == "on");
    if (key == "allow_nonfree_push") {
      allow_nonfree_push_ = (value == "toggle") ? !allow_nonfree_push_ : on;
      if (!allow_nonfree_push_ && is_nonfree_push(push_provider_))
        push_provider_ = "unifiedpush";
      return true;
    }
    if (key == "strip_exif") {
      strip_exif_ = (value == "toggle") ? !strip_exif_ : on;
      return true;
    }
    if (key == "dnd") {
      dnd_ = (value == "toggle") ? !dnd_ : on;
      return true;
    }
    if (key == "auto_encrypt_dms") {
      auto_encrypt_dms_ = (value == "toggle") ? !auto_encrypt_dms_ : on;
      return true;
    }
    if (key == "block_unverified") {
      block_unverified_ = (value == "toggle") ? !block_unverified_ : on;
      return true;
    }
    if (key == "link_previews") {
      link_previews_ = (value == "toggle") ? !link_previews_ : on;
      return true;
    }
    if (key == "desktop_sounds") {
      desktop_sounds_ = (value == "toggle") ? !desktop_sounds_ : on;
      return true;
    }
    return false;
  }

  [[nodiscard]] const std::string &surface_mode() const noexcept { return surface_mode_; }
  [[nodiscard]] const std::string &keymap() const noexcept { return keymap_; }
  [[nodiscard]] const std::string &language() const noexcept { return language_; }
  [[nodiscard]] const std::string &read_receipt_mode() const noexcept { return read_receipt_mode_; }
  [[nodiscard]] const std::string &push_provider() const noexcept { return push_provider_; }
  [[nodiscard]] bool allow_nonfree_push() const noexcept { return allow_nonfree_push_; }
  [[nodiscard]] bool strip_exif() const noexcept { return strip_exif_; }
  [[nodiscard]] bool dnd() const noexcept { return dnd_; }
  [[nodiscard]] bool auto_encrypt_dms() const noexcept { return auto_encrypt_dms_; }
  [[nodiscard]] bool block_unverified() const noexcept { return block_unverified_; }

  [[nodiscard]] std::string format_human_summary() const {
    std::string out;
    out += "Appearance: Theme=" + surface_mode_ + " | Keymap=" + keymap_ +
           " | Language=" + language_ + "\n";
    out += "Privacy & Media: Strip EXIF/GPS=" + std::string(strip_exif_ ? "ON" : "OFF") +
           " | Read Receipts=" + read_receipt_mode_ +
           " | Link Previews=" + std::string(link_previews_ ? "ON" : "OFF") + "\n";
    out += "E2EE Security: Auto-Encrypt DMs=" + std::string(auto_encrypt_dms_ ? "ON" : "OFF") +
           " | Block Unverified=" + std::string(block_unverified_ ? "ON" : "OFF") + "\n";
    out += "Notifications: Do Not Disturb=" + std::string(dnd_ ? "ON" : "OFF") +
           " | Desktop Sounds=" + std::string(desktop_sounds_ ? "ON" : "OFF") +
           " | Push=" + push_provider_ +
           (allow_nonfree_push_ ? " (non-free opt-in ON)" : " (FOSS default, non-free OFF)");
    return out;
  }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object root;
    root.insert_or_assign("surface_mode", core::json::value(surface_mode_));
    root.insert_or_assign("keymap", core::json::value(keymap_));
    root.insert_or_assign("language", core::json::value(language_));
    root.insert_or_assign("read_receipt_mode", core::json::value(read_receipt_mode_));
    root.insert_or_assign("push_provider", core::json::value(push_provider_));
    root.insert_or_assign("allow_nonfree_push", core::json::value(allow_nonfree_push_));
    root.insert_or_assign("strip_exif", core::json::value(strip_exif_));
    root.insert_or_assign("dnd", core::json::value(dnd_));
    root.insert_or_assign("auto_encrypt_dms", core::json::value(auto_encrypt_dms_));
    root.insert_or_assign("block_unverified", core::json::value(block_unverified_));
    root.insert_or_assign("link_previews", core::json::value(link_previews_));
    root.insert_or_assign("desktop_sounds", core::json::value(desktop_sounds_));
    return core::json::dump_canonical(core::json::value(std::move(root)));
  }

 private:
  std::string surface_mode_ = "dark";
  std::string keymap_ = "default";
  std::string language_ = "en";
  std::string read_receipt_mode_ = "private";
  std::string push_provider_ = "unifiedpush";
  bool allow_nonfree_push_ = false;
  bool strip_exif_ = true;
  bool dnd_ = false;
  bool auto_encrypt_dms_ = true;
  bool block_unverified_ = false;
  bool link_previews_ = true;
  bool desktop_sounds_ = true;
};

// ============================================================================
// M317: Voyage Skia Top-Bar Diet Spec & Clipboard PNG Image Staging Helper
// ============================================================================

struct top_bar_diet_spec {
  std::size_t primary_visible_count = 0;
  bool show_cmd_k = false;
  bool show_find = false;
  bool show_call = false;
  bool show_e2ee = false;
  bool show_more = true;
  bool show_theme = true;
  bool tray_visible = false;
  float tray_x = 0.0f;
  float tray_y = 46.0f;
  float tray_w = 0.0f;
  float tray_h = 74.0f;
};

[[nodiscard]] inline top_bar_diet_spec compute_top_bar_diet(float viewport_w, bool more_open) {
  top_bar_diet_spec s;
  s.show_theme = true;
  s.show_more = true;
  s.show_e2ee = (viewport_w >= 390.0f);
  s.show_call = (viewport_w >= 460.0f);
  s.show_find = (viewport_w >= 540.0f);
  s.show_cmd_k = (viewport_w >= 620.0f);
  s.primary_visible_count = static_cast<std::size_t>(s.show_theme) +
                            static_cast<std::size_t>(s.show_more) +
                            static_cast<std::size_t>(s.show_e2ee) +
                            static_cast<std::size_t>(s.show_call) +
                            static_cast<std::size_t>(s.show_find) +
                            static_cast<std::size_t>(s.show_cmd_k);
  s.tray_visible = more_open;
  s.tray_w = std::min(560.0f, std::max(300.0f, viewport_w - 24.0f));
  s.tray_x = std::max(12.0f, viewport_w - s.tray_w - 12.0f);
  s.tray_y = 46.0f;
  s.tray_h = 74.0f;
  return s;
}

[[nodiscard]] inline std::string stage_clipboard_png_bytes(
    std::span<const std::uint8_t> png_bytes, std::string_view temp_dir, std::string_view filename,
    drag_drop_staging_model &tray) {
  static constexpr std::array<std::uint8_t, 8> kPngSig = {
      0x89u, 0x50u, 0x4Eu, 0x47u, 0x0Du, 0x0Au, 0x1Au, 0x0Au};
  if (png_bytes.size() < 24u || png_bytes.size() > 25u * 1024u * 1024u)
    return {};
  for (std::size_t i = 0; i < kPngSig.size(); ++i) {
    if (png_bytes[i] != kPngSig[i])
      return {};
  }
  std::string clean_name;
  for (const char c : filename) {
    if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.')
      clean_name.push_back(c);
  }
  if (clean_name.empty() || clean_name.find("..") != std::string::npos)
    clean_name = "clipboard_paste.png";
  if (clean_name.size() < 4u || clean_name.substr(clean_name.size() - 4u) != ".png")
    clean_name += ".png";
  std::error_code ec;
  std::filesystem::path dir =
      temp_dir.empty() ? std::filesystem::temp_directory_path(ec) : std::filesystem::path(temp_dir);
  if (ec || dir.empty())
    return {};
  std::filesystem::create_directories(dir, ec);
  const std::filesystem::path out_path = dir / clean_name;
  std::ofstream ofs(out_path, std::ios::binary | std::ios::trunc);
  if (!ofs.is_open())
    return {};
  ofs.write(reinterpret_cast<const char *>(png_bytes.data()),
            static_cast<std::streamsize>(png_bytes.size()));
  ofs.close();
  if (!ofs)
    return {};
  const std::string full = out_path.string();
  if (!tray.drop_file(full, png_bytes.size(), true))
    return {};
  return full;
}

// ============================================================================
// M321: Real PCM16 WAV Waveform Extractor & Non-Blocking Async Sync Scheduler
// ============================================================================

[[nodiscard]] inline std::vector<std::uint16_t> extract_pcm16_wav_waveform_24(
    std::span<const std::uint8_t> wav_bytes, std::uint32_t &out_duration_ms) {
  out_duration_ms = 0u;
  if (wav_bytes.size() < 44u || wav_bytes[0] != 'R' || wav_bytes[1] != 'I' ||
      wav_bytes[2] != 'F' || wav_bytes[3] != 'F' || wav_bytes[8] != 'W' ||
      wav_bytes[9] != 'A' || wav_bytes[10] != 'V' || wav_bytes[11] != 'E') {
    return {};
  }
  auto rd_u16 = [&](std::size_t off) -> std::uint16_t {
    return static_cast<std::uint16_t>(wav_bytes[off] | (wav_bytes[off + 1u] << 8));
  };
  auto rd_u32 = [&](std::size_t off) -> std::uint32_t {
    return static_cast<std::uint32_t>(wav_bytes[off]) |
           (static_cast<std::uint32_t>(wav_bytes[off + 1u]) << 8) |
           (static_cast<std::uint32_t>(wav_bytes[off + 2u]) << 16) |
           (static_cast<std::uint32_t>(wav_bytes[off + 3u]) << 24);
  };

  std::uint16_t channels = 1u;
  std::uint32_t sample_rate = 16000u;
  std::uint16_t bits_per_sample = 16u;
  std::size_t data_off = 0u;
  std::size_t data_len = 0u;

  std::size_t pos = 12u;
  while (pos + 8u <= wav_bytes.size()) {
    const std::uint32_t csz = rd_u32(pos + 4u);
    const std::size_t body_off = pos + 8u;
    const std::size_t avail = (body_off <= wav_bytes.size()) ? (wav_bytes.size() - body_off) : 0u;
    const std::size_t take = std::min<std::size_t>(csz, avail);
    if (wav_bytes[pos] == 'f' && wav_bytes[pos + 1u] == 'm' && wav_bytes[pos + 2u] == 't' &&
        wav_bytes[pos + 3u] == ' ' && take >= 16u) {
      channels = std::max<std::uint16_t>(1u, rd_u16(body_off + 2u));
      sample_rate = std::max<std::uint32_t>(8000u, rd_u32(body_off + 4u));
      bits_per_sample = rd_u16(body_off + 14u);
    } else if (wav_bytes[pos] == 'd' && wav_bytes[pos + 1u] == 'a' && wav_bytes[pos + 2u] == 't' &&
               wav_bytes[pos + 3u] == 'a') {
      data_off = body_off;
      data_len = take;
      break;
    }
    const std::size_t step = 8u + static_cast<std::size_t>(csz) + (csz & 1u);
    if (step == 0u || pos + step <= pos)
      break;
    pos += step;
  }

  if (data_off == 0u || data_len < 4u || bits_per_sample != 16u)
    return {};
  const std::size_t bytes_per_frame = static_cast<std::size_t>(channels) * 2u;
  const std::size_t total_frames = data_len / bytes_per_frame;
  if (total_frames == 0u)
    return {};

  const std::uint64_t raw_ms = (static_cast<std::uint64_t>(total_frames) * 1000ull) / sample_rate;
  out_duration_ms = static_cast<std::uint32_t>(std::clamp<std::uint64_t>(raw_ms, 100ull, 600000ull));

  std::vector<std::uint16_t> bars(24u, 64u);
  for (std::size_t b = 0; b < 24u; ++b) {
    const std::size_t f0 = (b * total_frames) / 24u;
    const std::size_t f1 = std::max(f0 + 1u, ((b + 1u) * total_frames) / 24u);
    double sum_sq = 0.0;
    std::size_t cnt = 0u;
    const std::size_t stride = std::max<std::size_t>(1u, (f1 - f0) / 128u);
    for (std::size_t f = f0; f < f1 && f < total_frames; f += stride) {
      const std::size_t off = data_off + f * bytes_per_frame;
      if (off + 1u >= wav_bytes.size())
        break;
      const auto s16 = static_cast<std::int16_t>(rd_u16(off));
      const double norm = static_cast<double>(s16) / 32768.0;
      sum_sq += norm * norm;
      ++cnt;
    }
    const double rms = (cnt > 0u) ? std::sqrt(sum_sq / static_cast<double>(cnt)) : 0.0;
    const double scaled = std::clamp(rms * 2.4, 0.05, 1.0);
    bars[b] = static_cast<std::uint16_t>(std::clamp(scaled * 1024.0, 48.0, 1024.0));
  }
  return bars;
}

class async_gui_sync_scheduler {
 public:
  static constexpr std::int64_t kDefaultIntervalMs = 5000;
  static constexpr std::int64_t kMaxBackoffMs = 30000;

  [[nodiscard]] bool due_for_tick(std::int64_t now_ms) const noexcept {
    if (in_flight_)
      return false;
    const std::int64_t wait_ms = (backoff_ms_ > 0) ? backoff_ms_ : kDefaultIntervalMs;
    return last_dispatch_ms_ == 0 || (now_ms - last_dispatch_ms_) >= wait_ms;
  }

  void mark_dispatched(std::int64_t now_ms) noexcept {
    in_flight_ = true;
    last_dispatch_ms_ = now_ms;
    ++dispatched_;
  }

  void mark_completed(bool ok, std::int64_t now_ms) noexcept {
    in_flight_ = false;
    last_complete_ms_ = now_ms;
    if (ok) {
      ++completed_;
      consecutive_errors_ = 0u;
      backoff_ms_ = 0;
    } else {
      ++errors_;
      ++consecutive_errors_;
      const std::int64_t next_bo =
          (backoff_ms_ <= 0) ? 2000 : std::min<std::int64_t>(backoff_ms_ * 2, kMaxBackoffMs);
      backoff_ms_ = next_bo;
    }
  }

  [[nodiscard]] bool in_flight() const noexcept { return in_flight_; }
  [[nodiscard]] std::uint64_t dispatched() const noexcept { return dispatched_; }
  [[nodiscard]] std::uint64_t completed() const noexcept { return completed_; }
  [[nodiscard]] std::uint64_t errors() const noexcept { return errors_; }
  [[nodiscard]] std::int64_t backoff_ms() const noexcept { return backoff_ms_; }

  [[nodiscard]] std::string serialize_json() const {
    core::json::object o;
    o.insert_or_assign("in_flight", core::json::value(in_flight_));
    o.insert_or_assign("dispatched", core::json::value(static_cast<std::int64_t>(dispatched_)));
    o.insert_or_assign("completed", core::json::value(static_cast<std::int64_t>(completed_)));
    o.insert_or_assign("errors", core::json::value(static_cast<std::int64_t>(errors_)));
    o.insert_or_assign("consecutive_errors",
                       core::json::value(static_cast<std::int64_t>(consecutive_errors_)));
    o.insert_or_assign("backoff_ms", core::json::value(backoff_ms_));
    return core::json::dump_canonical(core::json::value(std::move(o)));
  }

 private:
  bool in_flight_ = false;
  std::int64_t last_dispatch_ms_ = 0;
  std::int64_t last_complete_ms_ = 0;
  std::uint64_t dispatched_ = 0;
  std::uint64_t completed_ = 0;
  std::uint64_t errors_ = 0;
  std::uint32_t consecutive_errors_ = 0;
  std::int64_t backoff_ms_ = 0;
};

// ============================================================================
// M345-M346: 10/10 Universal UX Engine (Clean / Pro / Agent Experience Modes,
// Active Room Header, Live Room Filter & Smart Scroll Non-Jumping State)
// ============================================================================

enum class ui_experience_mode : std::uint8_t {
  clean = 0,  // Everyday user: minimal chrome, calm bubbles, zero jargon
  pro = 1,    // Matrix/IRC/XMPP power user: spaces, folders, E2EE/sync pills, quick tools
  agent = 2,  // Coding agent workbench: side Files/Diff/Agent drawer, context & mode strip
};

[[nodiscard]] inline std::string_view ui_experience_mode_name(ui_experience_mode m) noexcept {
  switch (m) {
    case ui_experience_mode::clean:
      return "clean";
    case ui_experience_mode::pro:
      return "pro";
    case ui_experience_mode::agent:
      return "agent";
  }
  return "clean";
}

[[nodiscard]] inline std::string_view ui_experience_mode_label(ui_experience_mode m) noexcept {
  switch (m) {
    case ui_experience_mode::clean:
      return "Clean";
    case ui_experience_mode::pro:
      return "Pro";
    case ui_experience_mode::agent:
      return "Agent";
  }
  return "Clean";
}

[[nodiscard]] inline ui_experience_mode parse_ui_experience_mode(std::string_view s) noexcept {
  if (s == "pro" || s == "Pro" || s == "PRO" || s == "power")
    return ui_experience_mode::pro;
  if (s == "agent" || s == "Agent" || s == "AGENT" || s == "studio" || s == "code")
    return ui_experience_mode::agent;
  return ui_experience_mode::clean;
}

[[nodiscard]] inline ui_experience_mode cycle_ui_experience_mode(ui_experience_mode m) noexcept {
  switch (m) {
    case ui_experience_mode::clean:
      return ui_experience_mode::pro;
    case ui_experience_mode::pro:
      return ui_experience_mode::agent;
    case ui_experience_mode::agent:
      return ui_experience_mode::clean;
  }
  return ui_experience_mode::clean;
}

struct experience_chrome_policy {
  bool show_spaces_rail = false;
  bool show_folder_chips = false;
  bool show_advanced_chrome = false;
  bool show_bubble_hover_bar = false;
  bool show_workbench_drawer = false;
  bool show_agent_context_strip = false;
  bool show_radio_by_default = false;
  std::size_t max_top_bar_buttons = 4u;
};

[[nodiscard]] inline experience_chrome_policy chrome_policy_for(ui_experience_mode m) noexcept {
  experience_chrome_policy p;
  if (m == ui_experience_mode::clean) {
    p.show_spaces_rail = false;
    p.show_folder_chips = false;
    p.show_advanced_chrome = false;
    p.show_bubble_hover_bar = false;
    p.show_workbench_drawer = false;
    p.show_agent_context_strip = false;
    p.show_radio_by_default = false;
    p.max_top_bar_buttons = 4u;
  } else if (m == ui_experience_mode::pro) {
    p.show_spaces_rail = true;
    p.show_folder_chips = true;
    p.show_advanced_chrome = true;
    p.show_bubble_hover_bar = true;
    p.show_workbench_drawer = false;
    p.show_agent_context_strip = false;
    p.show_radio_by_default = false;
    p.max_top_bar_buttons = 6u;
  } else {
    p.show_spaces_rail = true;
    p.show_folder_chips = true;
    p.show_advanced_chrome = true;
    p.show_bubble_hover_bar = true;
    p.show_workbench_drawer = true;
    p.show_agent_context_strip = true;
    p.show_radio_by_default = false;
    p.max_top_bar_buttons = 6u;
  }
  return p;
}

[[nodiscard]] inline top_bar_diet_spec compute_top_bar_diet_for_mode(
    float viewport_w, bool more_open, ui_experience_mode mode) {
  auto s = compute_top_bar_diet(viewport_w, more_open);
  if (mode == ui_experience_mode::clean) {
    s.show_cmd_k = false;
    s.show_e2ee = false;
    s.show_call = (viewport_w >= 640.0f);
    s.show_find = (viewport_w >= 460.0f);
    s.show_more = true;
    s.show_theme = true;
    s.primary_visible_count = static_cast<std::size_t>(s.show_theme) +
                              static_cast<std::size_t>(s.show_more) +
                              static_cast<std::size_t>(s.show_call) +
                              static_cast<std::size_t>(s.show_find);
  }
  return s;
}

struct active_room_header_view {
  std::string room_id;
  std::string title;
  std::string subtitle;
  std::string avatar_initials;
  std::uint32_t avatar_argb = 0xFF00BCD4u;
  std::string protocol = "matrix";
  std::string e2ee_state = "encrypted";  // verified | encrypted | unencrypted
  std::string e2ee_label = "Encrypted";
  bool is_agent_room = false;
  std::string typing_text;
  std::size_t pinned_count = 0u;
  std::size_t member_count = 0u;
  std::uint32_t unread_count = 0u;
  bool can_load_older = false;
  bool connected = false;
  bool welcome_needed = false;
  std::string ui_mode = "clean";
  std::string agent_mode = "build";
  std::string active_model;
};

[[nodiscard]] inline active_room_header_view build_active_room_header(
    const core::chat_store &store, bool matrix_connected, ui_experience_mode mode,
    std::string_view agent_mode, std::string_view model_id, std::string_view workspace_name = {}) {
  active_room_header_view h;
  h.ui_mode = std::string(ui_experience_mode_name(mode));
  h.agent_mode = agent_mode.empty() ? std::string("build") : std::string(agent_mode);
  h.active_model = std::string(model_id);
  h.connected = matrix_connected;
  h.welcome_needed = !matrix_connected;

  const core::room_summary *rs =
      store.active_room ? store.find_room(store.active_room->value) : nullptr;
  if (!rs && !store.rooms.empty())
    rs = &store.rooms.front();
  if (!rs) {
    h.title = "Progressive Chat";
    h.subtitle = "Connect Matrix, IRC, XMPP or an AI Coding Agent";
    h.avatar_initials = "PC";
    return h;
  }
  h.room_id = rs->id.value;
  h.title = rs->name.empty() ? rs->id.value : rs->name;
  h.avatar_initials = make_avatar_initials(h.title, h.room_id);
  h.avatar_argb = voyage_mxid_argb(h.room_id);
  h.protocol = (rs->protocol == core::protocol_kind::matrix) ? "matrix"
               : (rs->protocol == core::protocol_kind::irc)  ? "irc"
               : (rs->protocol == core::protocol_kind::xmpp) ? "xmpp"
                                                             : "agent";
  h.is_agent_room = (rs->protocol == core::protocol_kind::agent);
  h.pinned_count = rs->pinned_events.size();
  h.member_count = rs->members.size();
  h.unread_count = rs->unread_count;
  h.can_load_older = matrix_connected && (rs->protocol == core::protocol_kind::matrix);
  if (!rs->typing_users.empty()) {
    h.typing_text = rs->typing_users.front() + " is typing...";
  }
  if (rs->encryption == core::encryption_state::verified) {
    h.e2ee_state = "verified";
    h.e2ee_label = "Verified E2EE";
  } else if (rs->encryption != core::encryption_state::none) {
    h.e2ee_state = "encrypted";
    h.e2ee_label = "End-to-End Encrypted";
  } else {
    h.e2ee_state = "unencrypted";
    h.e2ee_label = h.is_agent_room ? "Local Agent" : "Unencrypted";
  }

  if (!h.typing_text.empty()) {
    h.subtitle = h.typing_text;
  } else if (h.is_agent_room) {
    h.subtitle = "Coding Agent | Mode: " + h.agent_mode;
    if (!h.active_model.empty())
      h.subtitle += " | " + h.active_model;
    if (!workspace_name.empty())
      h.subtitle += " | " + std::string(workspace_name);
  } else if (!rs->topic_plain.empty()) {
    h.subtitle = rs->topic_plain;
  } else {
    h.subtitle = h.e2ee_label;
    if (h.member_count > 0u)
      h.subtitle += " | " + std::to_string(h.member_count) + " members";
  }
  if (h.subtitle.size() > 86u)
    h.subtitle = h.subtitle.substr(0, 83u) + "...";
  return h;
}

[[nodiscard]] inline std::string serialize_active_room_header_json(
    const active_room_header_view &h) {
  core::json::object o;
  o.insert_or_assign("room_id", core::json::value(h.room_id));
  o.insert_or_assign("title", core::json::value(h.title));
  o.insert_or_assign("subtitle", core::json::value(h.subtitle));
  o.insert_or_assign("avatar_initials", core::json::value(h.avatar_initials));
  o.insert_or_assign("avatar_argb", core::json::value(static_cast<std::int64_t>(h.avatar_argb)));
  o.insert_or_assign("protocol", core::json::value(h.protocol));
  o.insert_or_assign("e2ee_state", core::json::value(h.e2ee_state));
  o.insert_or_assign("e2ee_label", core::json::value(h.e2ee_label));
  o.insert_or_assign("is_agent_room", core::json::value(h.is_agent_room));
  o.insert_or_assign("typing_text", core::json::value(h.typing_text));
  o.insert_or_assign("pinned_count", core::json::value(static_cast<std::int64_t>(h.pinned_count)));
  o.insert_or_assign("member_count", core::json::value(static_cast<std::int64_t>(h.member_count)));
  o.insert_or_assign("unread_count", core::json::value(static_cast<std::int64_t>(h.unread_count)));
  o.insert_or_assign("can_load_older", core::json::value(h.can_load_older));
  o.insert_or_assign("connected", core::json::value(h.connected));
  o.insert_or_assign("welcome_needed", core::json::value(h.welcome_needed));
  o.insert_or_assign("ui_mode", core::json::value(h.ui_mode));
  o.insert_or_assign("agent_mode", core::json::value(h.agent_mode));
  o.insert_or_assign("active_model", core::json::value(h.active_model));
  return core::json::dump_canonical(core::json::value(std::move(o)));
}

[[nodiscard]] inline bool room_matches_sidebar_query(const core::room_summary &rm,
                                                     std::string_view query) {
  if (query.empty())
    return true;
  auto to_low = [](std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s)
      out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c);
    return out;
  };
  const std::string q = to_low(query);
  if (q == "unread")
    return rm.unread_count > 0u || rm.highlight_count > 0u;
  if (q == "e2ee" || q == "encrypted")
    return rm.encryption != core::encryption_state::none;
  if (q == "agent" || q == "ai")
    return rm.protocol == core::protocol_kind::agent;
  if (q == "matrix")
    return rm.protocol == core::protocol_kind::matrix;
  if (q == "irc")
    return rm.protocol == core::protocol_kind::irc;
  if (q == "xmpp")
    return rm.protocol == core::protocol_kind::xmpp;
  return to_low(rm.name).find(q) != std::string::npos ||
         to_low(rm.id.value).find(q) != std::string::npos ||
         to_low(rm.last_preview).find(q) != std::string::npos ||
         to_low(rm.topic_plain).find(q) != std::string::npos;
}

struct smart_scroll_decision {
  bool should_scroll_to_bottom = false;
  bool show_jump_pill = false;
  std::size_t unread_below = 0u;
};

class smart_scroll_state {
 public:
  void on_room_changed(std::size_t count) noexcept {
    near_bottom_ = true;
    last_count_ = count;
    unread_below_ = 0u;
  }

  void on_viewport_scrolled(bool is_near_bottom) noexcept {
    near_bottom_ = is_near_bottom;
    if (near_bottom_)
      unread_below_ = 0u;
  }

  [[nodiscard]] smart_scroll_decision on_timeline_updated(std::size_t new_count,
                                                          bool user_just_sent) noexcept {
    smart_scroll_decision dec;
    if (user_just_sent) {
      near_bottom_ = true;
      unread_below_ = 0u;
      last_count_ = new_count;
      dec.should_scroll_to_bottom = (new_count > 0u);
      return dec;
    }
    if (new_count > last_count_) {
      const std::size_t delta = new_count - last_count_;
      last_count_ = new_count;
      if (near_bottom_) {
        dec.should_scroll_to_bottom = true;
        unread_below_ = 0u;
      } else {
        unread_below_ += delta;
      }
    } else {
      last_count_ = new_count;
    }
    dec.unread_below = unread_below_;
    dec.show_jump_pill = !near_bottom_ && new_count > 0u;
    return dec;
  }

  [[nodiscard]] bool near_bottom() const noexcept { return near_bottom_; }
  [[nodiscard]] std::size_t unread_below() const noexcept { return unread_below_; }

 private:
  bool near_bottom_ = true;
  std::size_t last_count_ = 0u;
  std::size_t unread_below_ = 0u;
};

}  // namespace pchat::wm::rich_canvas
