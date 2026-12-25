// SPDX-License-Identifier: AGPL-3.0-only
// pchat.wm.layout -- In-app quasi-multi-window tiling & floating window manager
// (OS-independent across iPadOS, iOS, Android, Linux, macOS, Windows, Web).
export module pchat.wm.layout;

import std;
import pchat.core.types;
import pchat.core.json;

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

 private:
  std::uint32_t next_id_ = 1;
  std::unique_ptr<layout_node> root_;
  std::uint32_t focused_pane_ = 0;
  std::optional<std::uint32_t> maximized_pane_;
  std::vector<floating_pane> floating_;
  std::map<std::string, std::string, std::less<>> presets_;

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
