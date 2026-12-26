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

}  // namespace pchat::wm::rich_canvas
