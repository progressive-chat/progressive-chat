// SPDX-License-Identifier: AGPL-3.0-only
// pchat.wm.ecosystem -- Pure C++26 Progressive Ecosystem Plugin & IPC Host
// implementing the versioned PCHAT_ECOSYSTEM_ABI_VERSION = 1 C ABI vtable
// contract AND JSON-RPC 2.0 out-of-process IPC envelope for embedding
// Progressive Browser, Progressive Radio, and future ecosystem applets inside
// Quasi-WM panes without recompiling the Progressive Chat core.
module;
#include "pchat_ecosystem_abi.h"
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif !defined(__EMSCRIPTEN__)
#include <cerrno>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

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

  [[nodiscard]] const theme_tokens &current_theme() const noexcept { return last_theme_; }

  // Milestone 113: Route an incoming framed JSON-RPC 2.0 request from external Progressive processes.
  [[nodiscard]] std::string handle_jsonrpc_message(std::string_view raw_json) {
    const auto req = decode_ipc_request(raw_json);
    if (!req) {
      return encode_ipc_response({0, false, {}, "invalid JSON-RPC 2.0 request"});
    }
    if (req->method == "ecosystem.ping" || req->method == "ping") {
      json::object res;
      res.insert_or_assign("abi", json::value(static_cast<std::int64_t>(kExpectedAbiVersion)));
      res.insert_or_assign("pong", json::value(true));
      res.insert_or_assign("target", json::value(req->target_applet));
      res.insert_or_assign("mounted", json::value(static_cast<std::int64_t>(mounted_count())));
      return encode_ipc_response({req->id, true, json::dump_canonical(json::value(std::move(res))), {}});
    }
    if (req->method == "ecosystem.theme.get") {
      json::object res;
      res.insert_or_assign("canvas", json::value(static_cast<std::int64_t>(last_theme_.canvas_argb)));
      res.insert_or_assign("toolbar", json::value(static_cast<std::int64_t>(last_theme_.toolbar_argb)));
      res.insert_or_assign("surface", json::value(static_cast<std::int64_t>(last_theme_.surface_argb)));
      res.insert_or_assign("accent", json::value(static_cast<std::int64_t>(last_theme_.accent_argb)));
      res.insert_or_assign("text_primary",
                           json::value(static_cast<std::int64_t>(last_theme_.text_primary_argb)));
      res.insert_or_assign("text_secondary",
                           json::value(static_cast<std::int64_t>(last_theme_.text_secondary_argb)));
      return encode_ipc_response({req->id, true, json::dump_canonical(json::value(std::move(res))), {}});
    }
    if (req->method == "ecosystem.widget.open") {
      std::string url;
      if (auto p = json::parse(req->params_json); p && p->is_object())
        url = std::string(p->string_at("url", ""));
      post_event({"external-ipc", "progressive-browser", "chat.open_url_in_browser", req->params_json});
      json::object res;
      res.insert_or_assign("opened", json::value(!url.empty()));
      res.insert_or_assign("url", json::value(url));
      return encode_ipc_response({req->id, true, json::dump_canonical(json::value(std::move(res))), {}});
    }
    if (req->method == "ecosystem.radio.now_playing") {
      std::string track;
      if (auto p = json::parse(req->params_json); p && p->is_object())
        track = std::string(p->string_at("track", ""));
      post_event({"progressive-radio", "progressive-chat", "radio.share_now_playing", req->params_json});
      json::object res;
      res.insert_or_assign("broadcast", json::value(true));
      res.insert_or_assign("track", json::value(track));
      return encode_ipc_response({req->id, true, json::dump_canonical(json::value(std::move(res))), {}});
    }
    if (req->method == "ecosystem.applets.list") {
      json::object res;
      res.insert_or_assign("abi", json::value(static_cast<std::int64_t>(kExpectedAbiVersion)));
      res.insert_or_assign("count", json::value(static_cast<std::int64_t>(mounted_count())));
      res.insert_or_assign("summary", json::value(list_summary()));
      return encode_ipc_response({req->id, true, json::dump_canonical(json::value(std::move(res))), {}});
    }
    ipc_response r = dispatch(req->target_applet, req->method, req->params_json);
    r.id = req->id;
    return encode_ipc_response(r);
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

// ---------------------------------------------------------------------------
// Milestone 113: Real Cross-Platform Local IPC Transport (POSIX AF_UNIX + Win32 Named Pipe)
// Framed wire protocol: 4-byte big-endian uint32 length (<= 1 MiB) + UTF-8 JSON-RPC 2.0 payload.
// ---------------------------------------------------------------------------

inline constexpr std::uint32_t kMaxIpcFrameBytes = 1024u * 1024u;

[[nodiscard]] constexpr std::string_view local_ipc_transport_kind() noexcept {
#if defined(_WIN32)
  return "win32-named-pipe";
#elif defined(__EMSCRIPTEN__)
  return "wasm-channel";
#else
  return "posix-unix-socket";
#endif
}

[[nodiscard]] inline std::vector<std::uint8_t> encode_ipc_frame(std::string_view payload) {
  const std::uint32_t len = static_cast<std::uint32_t>(
      std::min<std::size_t>(payload.size(), kMaxIpcFrameBytes));
  std::vector<std::uint8_t> out(4u + len);
  out[0] = static_cast<std::uint8_t>((len >> 24) & 0xFFu);
  out[1] = static_cast<std::uint8_t>((len >> 16) & 0xFFu);
  out[2] = static_cast<std::uint8_t>((len >> 8) & 0xFFu);
  out[3] = static_cast<std::uint8_t>(len & 0xFFu);
  for (std::size_t i = 0; i < len; ++i)
    out[4u + i] = static_cast<std::uint8_t>(payload[i]);
  return out;
}

[[nodiscard]] inline std::uint32_t decode_ipc_frame_length(
    std::span<const std::uint8_t, 4> hdr) noexcept {
  return (static_cast<std::uint32_t>(hdr[0]) << 24) |
         (static_cast<std::uint32_t>(hdr[1]) << 16) |
         (static_cast<std::uint32_t>(hdr[2]) << 8) |
         static_cast<std::uint32_t>(hdr[3]);
}

[[nodiscard]] inline std::string normalize_ipc_endpoint(std::string_view raw) {
#if defined(_WIN32)
  if (raw.starts_with("\\\\.\\pipe\\"))
    return std::string(raw);
  std::string name;
  for (char c : raw) {
    const unsigned char u = static_cast<unsigned char>(c);
    if ((u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || c == '-' ||
        c == '_') {
      name.push_back(c);
    } else if (c == '/' || c == '\\' || c == '.') {
      name.push_back('_');
    }
  }
  if (name.empty())
    name = "progressive_chat_eco";
  if (name.size() > 64u)
    name = name.substr(name.size() - 64u);
  return "\\\\.\\pipe\\" + name;
#else
  if (raw.empty())
    return (std::filesystem::temp_directory_path() / "pchat_eco.sock").string();
  return std::string(raw);
#endif
}

namespace detail {

#if defined(__EMSCRIPTEN__)
inline std::mutex &wasm_ipc_mu() {
  static std::mutex m;
  return m;
}
inline std::map<std::string, std::function<std::string(std::string_view)>, std::less<>> &
wasm_ipc_registry() {
  static std::map<std::string, std::function<std::string(std::string_view)>, std::less<>> r;
  return r;
}
#elif !defined(_WIN32)
inline bool write_all_fd(int fd, const std::uint8_t *data, std::size_t len) noexcept {
  std::size_t off = 0;
  while (off < len) {
    const ssize_t n = ::write(fd, data + off, len - off);
    if (n <= 0) {
      if (n < 0 && errno == EINTR)
        continue;
      return false;
    }
    off += static_cast<std::size_t>(n);
  }
  return true;
}

inline bool read_exact_fd(int fd, std::uint8_t *data, std::size_t len) noexcept {
  std::size_t off = 0;
  while (off < len) {
    const ssize_t n = ::read(fd, data + off, len - off);
    if (n <= 0) {
      if (n < 0 && errno == EINTR)
        continue;
      return false;
    }
    off += static_cast<std::size_t>(n);
  }
  return true;
}
#else
inline bool write_all_pipe(HANDLE h, const std::uint8_t *data, std::size_t len) noexcept {
  std::size_t off = 0;
  while (off < len) {
    DWORD written = 0;
    const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(len - off, 65536u));
    if (!::WriteFile(h, data + off, chunk, &written, nullptr) || written == 0)
      return false;
    off += static_cast<std::size_t>(written);
  }
  return true;
}

inline bool read_exact_pipe(HANDLE h, std::uint8_t *data, std::size_t len) noexcept {
  std::size_t off = 0;
  while (off < len) {
    DWORD got = 0;
    const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(len - off, 65536u));
    if (!::ReadFile(h, data + off, chunk, &got, nullptr) || got == 0)
      return false;
    off += static_cast<std::size_t>(got);
  }
  return true;
}
#endif

}  // namespace detail

class local_ipc_server {
 public:
  local_ipc_server() = default;
  ~local_ipc_server() { stop(); }

  local_ipc_server(const local_ipc_server &) = delete;
  local_ipc_server &operator=(const local_ipc_server &) = delete;

  bool start(std::string raw_endpoint, std::function<std::string(std::string_view)> handler) {
    stop();
    if (!handler)
      return false;
    endpoint_ = normalize_ipc_endpoint(raw_endpoint);
    handler_ = std::move(handler);
    last_error_.clear();

#if defined(__EMSCRIPTEN__)
    {
      std::lock_guard<std::mutex> lk(detail::wasm_ipc_mu());
      detail::wasm_ipc_registry().insert_or_assign(endpoint_, handler_);
    }
    running_.store(true, std::memory_order_release);
    return true;
#elif defined(_WIN32)
    running_.store(true, std::memory_order_release);
    ready_.store(false, std::memory_order_release);
    worker_ = std::thread([this] { run_win32(); });
    for (int i = 0; i < 100 && !ready_.load(std::memory_order_acquire) &&
                    running_.load(std::memory_order_acquire);
         ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return running_.load(std::memory_order_acquire);
#else
    sockaddr_un addr{};
    if (endpoint_.size() >= sizeof(addr.sun_path)) {
      last_error_ = "AF_UNIX socket path exceeds sun_path limit";
      return false;
    }
    ::unlink(endpoint_.c_str());
    listen_fd_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (listen_fd_ < 0) {
      last_error_ = "socket(AF_UNIX) failed";
      return false;
    }
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, endpoint_.data(), endpoint_.size());
    addr.sun_path[endpoint_.size()] = '\0';
    if (::bind(listen_fd_, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0) {
      last_error_ = "bind(AF_UNIX) failed";
      ::close(listen_fd_);
      listen_fd_ = -1;
      return false;
    }
    if (::listen(listen_fd_, 16) != 0) {
      last_error_ = "listen(AF_UNIX) failed";
      ::close(listen_fd_);
      listen_fd_ = -1;
      ::unlink(endpoint_.c_str());
      return false;
    }
    running_.store(true, std::memory_order_release);
    worker_ = std::thread([this] { run_posix(); });
    return true;
#endif
  }

  void stop() {
    const bool was_running = running_.exchange(false, std::memory_order_acq_rel);
#if defined(__EMSCRIPTEN__)
    if (was_running) {
      std::lock_guard<std::mutex> lk(detail::wasm_ipc_mu());
      detail::wasm_ipc_registry().erase(endpoint_);
    }
#elif defined(_WIN32)
    if (was_running && !endpoint_.empty()) {
      HANDLE wake = ::CreateFileA(endpoint_.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                  OPEN_EXISTING, 0, nullptr);
      if (wake != INVALID_HANDLE_VALUE)
        ::CloseHandle(wake);
    }
    if (worker_.joinable())
      worker_.join();
#else
    (void)was_running;
    if (worker_.joinable())
      worker_.join();
    if (listen_fd_ >= 0) {
      ::close(listen_fd_);
      listen_fd_ = -1;
    }
    if (!endpoint_.empty())
      ::unlink(endpoint_.c_str());
#endif
  }

  [[nodiscard]] bool running() const noexcept { return running_.load(std::memory_order_acquire); }
  [[nodiscard]] const std::string &endpoint() const noexcept { return endpoint_; }
  [[nodiscard]] const std::string &last_error() const noexcept { return last_error_; }
  [[nodiscard]] std::uint64_t requests_handled() const noexcept {
    return requests_handled_.load(std::memory_order_relaxed);
  }
  [[nodiscard]] std::uint64_t bytes_rx() const noexcept {
    return bytes_rx_.load(std::memory_order_relaxed);
  }
  [[nodiscard]] std::uint64_t bytes_tx() const noexcept {
    return bytes_tx_.load(std::memory_order_relaxed);
  }

 private:
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
  void run_posix() {
    while (running_.load(std::memory_order_acquire)) {
      pollfd pfd{};
      pfd.fd = listen_fd_;
      pfd.events = POLLIN;
      const int pr = ::poll(&pfd, 1, 40);
      if (pr <= 0 || !(pfd.revents & POLLIN))
        continue;
      const int cfd = ::accept(listen_fd_, nullptr, nullptr);
      if (cfd < 0)
        continue;
      std::array<std::uint8_t, 4> hdr{};
      if (detail::read_exact_fd(cfd, hdr.data(), 4u)) {
        const std::uint32_t len = decode_ipc_frame_length(hdr);
        if (len > 0 && len <= kMaxIpcFrameBytes) {
          std::string req_payload(len, '\0');
          if (detail::read_exact_fd(cfd, reinterpret_cast<std::uint8_t *>(req_payload.data()),
                                    len)) {
            bytes_rx_.fetch_add(4u + len, std::memory_order_relaxed);
            std::string resp_payload;
            {
              std::lock_guard<std::mutex> lk(handler_mu_);
              resp_payload = handler_(req_payload);
            }
            const auto frame = encode_ipc_frame(resp_payload);
            if (detail::write_all_fd(cfd, frame.data(), frame.size())) {
              bytes_tx_.fetch_add(frame.size(), std::memory_order_relaxed);
              requests_handled_.fetch_add(1u, std::memory_order_relaxed);
            }
          }
        }
      }
      ::close(cfd);
    }
  }
  int listen_fd_ = -1;
#elif defined(_WIN32)
  void run_win32() {
    while (running_.load(std::memory_order_acquire)) {
      HANDLE pipe = ::CreateNamedPipeA(
          endpoint_.c_str(), PIPE_ACCESS_DUPLEX,
          PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, PIPE_UNLIMITED_INSTANCES, 65536, 65536,
          0, nullptr);
      if (pipe == INVALID_HANDLE_VALUE) {
        last_error_ = "CreateNamedPipeA failed";
        running_.store(false, std::memory_order_release);
        ready_.store(true, std::memory_order_release);
        return;
      }
      ready_.store(true, std::memory_order_release);
      const BOOL connected =
          ::ConnectNamedPipe(pipe, nullptr) ? TRUE : (::GetLastError() == ERROR_PIPE_CONNECTED);
      if (!running_.load(std::memory_order_acquire)) {
        ::DisconnectNamedPipe(pipe);
        ::CloseHandle(pipe);
        break;
      }
      if (connected) {
        std::array<std::uint8_t, 4> hdr{};
        if (detail::read_exact_pipe(pipe, hdr.data(), 4u)) {
          const std::uint32_t len = decode_ipc_frame_length(hdr);
          if (len > 0 && len <= kMaxIpcFrameBytes) {
            std::string req_payload(len, '\0');
            if (detail::read_exact_pipe(pipe, reinterpret_cast<std::uint8_t *>(req_payload.data()),
                                        len)) {
              bytes_rx_.fetch_add(4u + len, std::memory_order_relaxed);
              std::string resp_payload;
              {
                std::lock_guard<std::mutex> lk(handler_mu_);
                resp_payload = handler_(req_payload);
              }
              const auto frame = encode_ipc_frame(resp_payload);
              if (detail::write_all_pipe(pipe, frame.data(), frame.size())) {
                ::FlushFileBuffers(pipe);
                bytes_tx_.fetch_add(frame.size(), std::memory_order_relaxed);
                requests_handled_.fetch_add(1u, std::memory_order_relaxed);
              }
            }
          }
        }
      }
      ::DisconnectNamedPipe(pipe);
      ::CloseHandle(pipe);
    }
  }
  std::atomic<bool> ready_{false};
#endif

  std::string endpoint_;
  std::string last_error_;
  std::function<std::string(std::string_view)> handler_;
  std::mutex handler_mu_;
  std::atomic<bool> running_{false};
  std::atomic<std::uint64_t> requests_handled_{0};
  std::atomic<std::uint64_t> bytes_rx_{0};
  std::atomic<std::uint64_t> bytes_tx_{0};
  std::thread worker_;
};

class local_ipc_client {
 public:
  [[nodiscard]] static std::optional<std::string> send_raw(std::string_view raw_endpoint,
                                                           std::string_view payload) {
    const std::string ep = normalize_ipc_endpoint(raw_endpoint);
#if defined(__EMSCRIPTEN__)
    std::function<std::string(std::string_view)> fn;
    {
      std::lock_guard<std::mutex> lk(detail::wasm_ipc_mu());
      auto it = detail::wasm_ipc_registry().find(ep);
      if (it == detail::wasm_ipc_registry().end())
        return std::nullopt;
      fn = it->second;
    }
    return fn(payload);
#elif defined(_WIN32)
    HANDLE pipe = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 20; ++attempt) {
      pipe = ::CreateFileA(ep.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0,
                           nullptr);
      if (pipe != INVALID_HANDLE_VALUE)
        break;
      if (::GetLastError() == ERROR_PIPE_BUSY) {
        (void)::WaitNamedPipeA(ep.c_str(), 250);
      } else {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
    }
    if (pipe == INVALID_HANDLE_VALUE)
      return std::nullopt;
    const auto frame = encode_ipc_frame(payload);
    if (!detail::write_all_pipe(pipe, frame.data(), frame.size())) {
      ::CloseHandle(pipe);
      return std::nullopt;
    }
    std::array<std::uint8_t, 4> hdr{};
    if (!detail::read_exact_pipe(pipe, hdr.data(), 4u)) {
      ::CloseHandle(pipe);
      return std::nullopt;
    }
    const std::uint32_t rlen = decode_ipc_frame_length(hdr);
    if (rlen == 0 || rlen > kMaxIpcFrameBytes) {
      ::CloseHandle(pipe);
      return std::nullopt;
    }
    std::string out(rlen, '\0');
    const bool ok = detail::read_exact_pipe(pipe, reinterpret_cast<std::uint8_t *>(out.data()), rlen);
    ::CloseHandle(pipe);
    return ok ? std::optional<std::string>(std::move(out)) : std::nullopt;
#else
    sockaddr_un addr{};
    if (ep.size() >= sizeof(addr.sun_path))
      return std::nullopt;
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
      return std::nullopt;
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, ep.data(), ep.size());
    addr.sun_path[ep.size()] = '\0';
    if (::connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0) {
      ::close(fd);
      return std::nullopt;
    }
    const auto frame = encode_ipc_frame(payload);
    if (!detail::write_all_fd(fd, frame.data(), frame.size())) {
      ::close(fd);
      return std::nullopt;
    }
    std::array<std::uint8_t, 4> hdr{};
    if (!detail::read_exact_fd(fd, hdr.data(), 4u)) {
      ::close(fd);
      return std::nullopt;
    }
    const std::uint32_t rlen = decode_ipc_frame_length(hdr);
    if (rlen == 0 || rlen > kMaxIpcFrameBytes) {
      ::close(fd);
      return std::nullopt;
    }
    std::string out(rlen, '\0');
    const bool ok = detail::read_exact_fd(fd, reinterpret_cast<std::uint8_t *>(out.data()), rlen);
    ::close(fd);
    return ok ? std::optional<std::string>(std::move(out)) : std::nullopt;
#endif
  }

  [[nodiscard]] static ipc_response send_json_rpc(std::string_view endpoint,
                                                  const ipc_request &req) {
    const std::string wire = encode_ipc_request(req);
    const auto raw_resp = send_raw(endpoint, wire);
    if (!raw_resp)
      return {req.id, false, {}, "local IPC transport unreachable: " + std::string(endpoint)};
    if (auto decoded = decode_ipc_response(*raw_resp))
      return *decoded;
    return {req.id, false, {}, "malformed JSON-RPC 2.0 response from local IPC peer"};
  }

  [[nodiscard]] static bool ping(std::string_view endpoint) {
    const auto resp = send_json_rpc(endpoint, {1, "progressive-chat", "ecosystem.ping", "{}"});
    return resp.ok && resp.result_json.find("\"pong\":true") != std::string::npos;
  }
};

}  // namespace pchat::wm::ecosystem
