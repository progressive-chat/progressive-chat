// SPDX-License-Identifier: AGPL-3.0-only
// pchat.wm.ecosystem -- Pure C++26 Progressive Ecosystem Plugin & IPC Host
// implementing the versioned PCHAT_ECOSYSTEM_ABI_VERSION = 1 C ABI vtable
// contract AND JSON-RPC 2.0 out-of-process IPC envelope for embedding
// Progressive Browser, Progressive Radio, and future ecosystem applets inside
// Quasi-WM panes without recompiling the Progressive Chat core.
module;
#include "pchat_ecosystem_abi.h"

export module pchat.wm.ecosystem;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.wm.layout;

export namespace pchat::wm::ecosystem {

namespace json = pchat::core::json;

inline constexpr std::uint32_t kExpectedAbiVersion = PCHAT_ECOSYSTEM_ABI_VERSION;

struct theme_tokens {
  std::uint32_t canvas_argb = 0xFF0E1117u;
  std::uint32_t toolbar_argb = 0xFF161B22u;
  std::uint32_t surface_argb = 0xFF1F242Du;
  std::uint32_t accent_argb = 0xFF39C5CFu;
  std::uint32_t text_primary_argb = 0xFFE6EDF3u;
  std::uint32_t text_secondary_argb = 0xFF8B949Eu;
};

struct ipc_request {
  std::int64_t id = 1;
  std::string target_applet;
  std::string method;
  std::string params_json = "{}";
};

struct ipc_response {
  std::int64_t id = 0;
  bool ok = false;
  std::string result_json;
  std::string error;
};

// Milestone 44: Bi-directional JSON-RPC 2.0 Ecosystem IPC notification envelope
// (e.g. chat.open_url_in_browser, browser.share_to_room, radio.share_now_playing).
struct ipc_event {
  std::string source_applet;
  std::string target_applet;
  std::string method;
  std::string params_json = "{}";
};

[[nodiscard]] inline std::string encode_ipc_event(const ipc_event &ev) {
  json::object root;
  root.insert_or_assign("jsonrpc", json::value("2.0"));
  root.insert_or_assign("abi", json::value(static_cast<std::int64_t>(kExpectedAbiVersion)));
  root.insert_or_assign("source", json::value(ev.source_applet));
  root.insert_or_assign("target", json::value(ev.target_applet));
  root.insert_or_assign("method", json::value(ev.method));
  if (auto p = json::parse(ev.params_json.empty() ? "{}" : ev.params_json))
    root.insert_or_assign("params", std::move(*p));
  else
    root.insert_or_assign("params", json::value(json::object{}));
  return json::dump_canonical(json::value(std::move(root)));
}

[[nodiscard]] inline std::optional<ipc_event> decode_ipc_event(std::string_view raw) {
  auto doc = json::parse(raw);
  if (!doc || !doc->is_object())
    return std::nullopt;
  if (doc->string_at("jsonrpc", "") != "2.0")
    return std::nullopt;
  ipc_event ev;
  ev.source_applet = std::string(doc->string_at("source", ""));
  ev.target_applet = std::string(doc->string_at("target", ""));
  ev.method = std::string(doc->string_at("method", ""));
  if (const auto *p = doc->find("params"))
    ev.params_json = json::dump_canonical(*p);
  if (ev.method.empty())
    return std::nullopt;
  return ev;
}

// Encode a JSON-RPC 2.0 ecosystem IPC message for standalone Progressive processes.
[[nodiscard]] inline std::string encode_ipc_request(const ipc_request &req) {
  json::object root;
  root.insert_or_assign("jsonrpc", json::value("2.0"));
  root.insert_or_assign("abi", json::value(static_cast<std::int64_t>(kExpectedAbiVersion)));
  root.insert_or_assign("id", json::value(req.id));
  root.insert_or_assign("target", json::value(req.target_applet));
  root.insert_or_assign("method", json::value(req.method));
  if (auto p = json::parse(req.params_json.empty() ? "{}" : req.params_json))
    root.insert_or_assign("params", std::move(*p));
  else
    root.insert_or_assign("params", json::value(json::object{}));
  return json::dump_canonical(json::value(std::move(root)));
}

[[nodiscard]] inline std::optional<ipc_request> decode_ipc_request(std::string_view raw) {
  auto doc = json::parse(raw);
  if (!doc || !doc->is_object())
    return std::nullopt;
  if (doc->string_at("jsonrpc", "") != "2.0")
    return std::nullopt;
  ipc_request req;
  req.id = doc->int_at("id", 0);
  req.target_applet = std::string(doc->string_at("target", ""));
  req.method = std::string(doc->string_at("method", ""));
  if (const auto *p = doc->find("params"))
    req.params_json = json::dump_canonical(*p);
  if (req.target_applet.empty() || req.method.empty())
    return std::nullopt;
  return req;
}

[[nodiscard]] inline std::string encode_ipc_response(const ipc_response &resp) {
  json::object root;
  root.insert_or_assign("jsonrpc", json::value("2.0"));
  root.insert_or_assign("id", json::value(resp.id));
  if (resp.ok) {
    if (auto r = json::parse(resp.result_json.empty() ? "{}" : resp.result_json))
      root.insert_or_assign("result", std::move(*r));
    else
      root.insert_or_assign("result", json::value(resp.result_json));
  } else {
    json::object err;
    err.insert_or_assign("message", json::value(resp.error));
    root.insert_or_assign("error", json::value(std::move(err)));
  }
  return json::dump_canonical(json::value(std::move(root)));
}

[[nodiscard]] inline std::optional<ipc_response> decode_ipc_response(std::string_view raw) {
  auto doc = json::parse(raw);
  if (!doc || !doc->is_object())
    return std::nullopt;
  ipc_response out;
  out.id = doc->int_at("id", 0);
  if (const auto *err = doc->find("error"); err && err->is_object()) {
    out.ok = false;
    out.error = std::string(err->string_at("message", "unknown ecosystem error"));
    return out;
  }
  if (const auto *res = doc->find("result")) {
    out.ok = true;
    out.result_json = json::dump_canonical(*res);
    return out;
  }
  return std::nullopt;
}

struct mounted_applet_info {
  std::string applet_id;
  std::string display_name;
  std::string version;
  std::string license_spdx;
  bool is_ipc_external = false;
  bool supports_pip = false;
};

class ecosystem_host {
 public:
  ecosystem_host() = default;
  ~ecosystem_host() { unmount_all(); }

  ecosystem_host(const ecosystem_host &) = delete;
  ecosystem_host &operator=(const ecosystem_host &) = delete;

  // Mount an in-process C ABI vtable plugin (enforces exact ABI version match).
  bool mount_c_abi(const pchat_eco_vtable &vt) {
    if (!vt.describe || !vt.create || !vt.destroy)
      return false;
    const pchat_eco_manifest man = vt.describe();
    if (man.abi_version != kExpectedAbiVersion || !man.applet_id || !*man.applet_id)
      return false;
    const std::string id(man.applet_id);
    if (c_applets_.contains(id) || ipc_applets_.contains(id))
      return false;
    void *inst = vt.create();
    if (!inst)
      return false;

    c_slot slot;
    slot.info.applet_id = id;
    slot.info.display_name = man.display_name ? man.display_name : id;
    slot.info.version = man.version ? man.version : "0.1.0";
    slot.info.license_spdx = man.license_spdx ? man.license_spdx : "AGPL-3.0-only";
    slot.info.supports_pip = (man.supports_pip != 0u);
    slot.vtable = vt;
    slot.instance = inst;
    c_applets_.insert_or_assign(id, std::move(slot));
    return true;
  }

  // Register an external out-of-process IPC ecosystem applet (e.g. progressive-browser daemon).
  bool register_ipc_applet(mounted_applet_info info, std::string endpoint) {
    if (info.applet_id.empty() || c_applets_.contains(info.applet_id) ||
        ipc_applets_.contains(info.applet_id)) {
      return false;
    }
    const std::string key = info.applet_id;
    info.is_ipc_external = true;
    ipc_applets_.insert_or_assign(key, ipc_slot{std::move(info), std::move(endpoint)});
    return true;
  }

  void broadcast_theme(const theme_tokens &tok) {
    last_theme_ = tok;
    const pchat_eco_theme_tokens c_tok{tok.canvas_argb,       tok.toolbar_argb,
                                       tok.surface_argb,      tok.accent_argb,
                                       tok.text_primary_argb, tok.text_secondary_argb};
    for (auto &[_, slot] : c_applets_) {
      if (slot.vtable.on_theme_changed)
        slot.vtable.on_theme_changed(slot.instance, &c_tok);
    }
  }

  [[nodiscard]] ipc_response dispatch(std::string_view applet_id, std::string_view method,
                                      std::string_view params_json = "{}") {
    ipc_response resp;
    resp.id = next_rpc_id_++;
    if (auto it = c_applets_.find(std::string(applet_id)); it != c_applets_.end()) {
      if (!it->second.vtable.on_command_json) {
        resp.error = "applet does not implement on_command_json";
        return resp;
      }
      std::string out(4096, '\0');
      const std::string m(method);
      const std::string p(params_json);
      const std::size_t n =
          it->second.vtable.on_command_json(it->second.instance, m.c_str(), p.c_str(), out.data(),
                                            out.size());
      out.resize(std::min(n, out.size()));
      resp.ok = true;
      resp.result_json = std::move(out);
      return resp;
    }
    if (auto it = ipc_applets_.find(std::string(applet_id)); it != ipc_applets_.end()) {
      resp.ok = true;
      resp.result_json =
          encode_ipc_request({resp.id, std::string(applet_id), std::string(method),
                              std::string(params_json)});
      return resp;
    }
    resp.error = "ecosystem applet not mounted: " + std::string(applet_id);
    return resp;
  }

  [[nodiscard]] std::string snapshot_of(std::string_view applet_id) const {
    auto it = c_applets_.find(std::string(applet_id));
    if (it == c_applets_.end() || !it->second.vtable.snapshot_json)
      return {};
    std::string out(4096, '\0');
    const std::size_t n =
        it->second.vtable.snapshot_json(it->second.instance, out.data(), out.size());
    out.resize(std::min(n, out.size()));
    return out;
  }

  void unmount_all() noexcept {
    for (auto &[_, slot] : c_applets_) {
      if (slot.vtable.destroy && slot.instance)
        slot.vtable.destroy(slot.instance);
    }
    c_applets_.clear();
    ipc_applets_.clear();
  }

  [[nodiscard]] std::size_t mounted_count() const noexcept {
    return c_applets_.size() + ipc_applets_.size();
  }

  // Bi-directional event bus connecting Progressive Chat, Radio, and Browser applets.
  void post_event(ipc_event ev) {
    event_log_.push_back(std::move(ev));
    if (event_log_.size() > 128u)
      event_log_.erase(event_log_.begin());
  }

  [[nodiscard]] std::vector<ipc_event> drain_events() {
    std::vector<ipc_event> out;
    out.swap(event_log_);
    return out;
  }

  [[nodiscard]] const std::vector<ipc_event> &pending_events() const noexcept { return event_log_; }
  [[nodiscard]] std::size_t pending_event_count() const noexcept { return event_log_.size(); }

  [[nodiscard]] std::string events_summary() const {
    if (event_log_.empty())
      return "Ecosystem IPC event bus: 0 queued event(s).";
    std::string out = "Ecosystem IPC events (" + std::to_string(event_log_.size()) + "):";
    const std::size_t start = event_log_.size() > 6u ? event_log_.size() - 6u : 0u;
    for (std::size_t i = start; i < event_log_.size(); ++i)
      out += " " + event_log_[i].source_applet + "->" + event_log_[i].target_applet + ":" +
             event_log_[i].method;
    return out;
  }

  [[nodiscard]] std::string list_summary() const {
    std::string out = "Ecosystem host (ABI v" + std::to_string(kExpectedAbiVersion) + ", " +
                      std::to_string(mounted_count()) + " applet(s)):";
    for (const auto &[_, s] : c_applets_)
      out += " " + s.info.applet_id + "[C-ABI:" + s.info.version + "]";
    for (const auto &[_, s] : ipc_applets_)
      out += " " + s.info.applet_id + "[IPC:" + s.info.version + "]";
    return out;
  }

 private:
  struct c_slot {
    mounted_applet_info info{};
    pchat_eco_vtable vtable{};
    void *instance = nullptr;
  };
  struct ipc_slot {
    mounted_applet_info info{};
    std::string endpoint;
  };

  std::map<std::string, c_slot, std::less<>> c_applets_;
  std::map<std::string, ipc_slot, std::less<>> ipc_applets_;
  theme_tokens last_theme_{};
  std::int64_t next_rpc_id_ = 1;
  std::vector<ipc_event> event_log_;
};

}  // namespace pchat::wm::ecosystem
