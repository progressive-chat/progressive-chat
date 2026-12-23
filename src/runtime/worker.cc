// SPDX-License-Identifier: AGPL-3.0-only
// pchat.runtime.worker -- Pure C++26 background async worker & live slash
// command controller connecting Matrix C-S, proxy routing, PCV1 vault,
// AgyRemote, and streaming OpenAI/Anthropic SSE endpoints to the UI store.
export module pchat.runtime.worker;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.core.markdown;
import pchat.net.url;
import pchat.net.proxy;
import pchat.net.http;
import pchat.net.transport;
import pchat.store.vault;
import pchat.proto.matrix;
import pchat.proto.matrix.client;
import pchat.agent.harness;
import pchat.agent.wire;
import pchat.agent.client;

export namespace pchat::runtime {

template <class... Ts>
struct overloaded : Ts... {
  using Ts::operator()...;
};

enum class ai_provider_kind : std::uint8_t {
  none,
  openai,
  anthropic,
  agyremote,
};

[[nodiscard]] constexpr std::string_view provider_name(ai_provider_kind p) noexcept {
  switch (p) {
    case ai_provider_kind::none: return "offline";
    case ai_provider_kind::openai: return "openai";
    case ai_provider_kind::anthropic: return "anthropic";
    case ai_provider_kind::agyremote: return "agyremote";
  }
  return "offline";
}

struct matrix_session {
  core::account_id account{"matrix-live"};
  std::string homeserver;
  core::user_id user;
  std::string access_token;
  std::string device_id;
  std::string since_token;
  bool connected = false;
};

struct ai_provider_config {
  ai_provider_kind kind = ai_provider_kind::none;
  std::string base_url;
  std::string secret;
  std::string model_id = "claude-sonnet-4";
};

// Typed UI -> Worker commands.
struct cmd_matrix_login {
  core::room_id reply_room;
  std::string homeserver;
  std::string username;
  std::string password;
  net::proxy_config proxy;
};

struct cmd_matrix_sync {
  core::room_id reply_room;
  matrix_session session;
  net::proxy_config proxy;
  std::int32_t timeout_ms = 0;
};

struct cmd_matrix_send {
  core::room_id room;
  std::string local_event_id;
  std::string txn_id;
  std::string body;
  matrix_session session;
  net::proxy_config proxy;
};

struct cmd_agent_prompt {
  core::room_id room;
  std::string target_event_id;
  ai_provider_config provider;
  agent::agent_session_config harness;
  std::vector<agent::wire::chat_turn> turns;
  net::proxy_config proxy;
};

using worker_command =
    std::variant<cmd_matrix_login, cmd_matrix_sync, cmd_matrix_send, cmd_agent_prompt>;

// Typed Worker -> UI events.
struct ev_notice {
  core::room_id room;
  std::string text;
  bool is_error = false;
};

struct ev_matrix_logged_in {
  core::room_id reply_room;
  std::string homeserver;
  proto::matrix::login_result result;
};

struct ev_matrix_synced {
  core::room_id reply_room;
  core::account_id account;
  std::string self_user_id;
  std::string raw_json;
  std::int64_t latency_ms = 0;
  std::string error;
};

struct ev_matrix_sent {
  core::room_id room;
  std::string local_event_id;
  std::string txn_id;
  std::string remote_event_id;
  std::string error;
};

struct ev_agent_delta {
  core::room_id room;
  std::string event_id;
  std::string text_delta;
  std::string thinking_delta;
};

struct ev_agent_done {
  core::room_id room;
  std::string event_id;
  std::int64_t elapsed_ms = 0;
  std::string error;
};

using worker_event = std::variant<ev_notice, ev_matrix_logged_in, ev_matrix_synced, ev_matrix_sent,
                                  ev_agent_delta, ev_agent_done>;

[[nodiscard]] inline std::uint16_t parse_port_or(std::string_view s,
                                                 std::uint16_t fallback) noexcept {
  unsigned int val = 0;
  auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), val, 10);
  if (ec != std::errc{} || ptr != s.data() + s.size() || val == 0 || val > 65535u)
    return fallback;
  return static_cast<std::uint16_t>(val);
}

// Split whitespace-delimited command arguments cleanly.
[[nodiscard]] inline std::vector<std::string> split_args(std::string_view input) {
  std::vector<std::string> parts;
  std::size_t i = 0;
  while (i < input.size()) {
    while (i < input.size() && (input[i] == ' ' || input[i] == '\t'))
      ++i;
    if (i >= input.size())
      break;
    const std::size_t start = i;
    while (i < input.size() && input[i] != ' ' && input[i] != '\t')
      ++i;
    parts.emplace_back(input.substr(start, i - start));
  }
  return parts;
}

class live_worker {
 public:
  live_worker() = default;
  ~live_worker() { stop(); }

  live_worker(const live_worker &) = delete;
  live_worker &operator=(const live_worker &) = delete;

  void stop() {
    {
      std::lock_guard<std::mutex> lock(in_mu_);
      stopping_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable())
      thread_.join();
  }

  void enqueue(worker_command cmd) {
#if defined(__EMSCRIPTEN__)
    // Browser builds run fetch on the browser worker rather than blocking threads.
    push_event(ev_notice{{},
                         "Live background sockets are disabled in WebAssembly preview; use desktop, "
                         "Android, or iPadOS builds for direct TCP/TLS.",
                         false});
    (void)cmd;
#else
    {
      std::lock_guard<std::mutex> lock(in_mu_);
      if (!started_) {
        started_ = true;
        stopping_ = false;
        thread_ = std::thread([this] { run_loop(); });
      }
      in_queue_.push(std::move(cmd));
    }
    cv_.notify_one();
#endif
  }

  // Deterministic synchronous execution helper for headless unit tests.
  void execute_sync(const worker_command &cmd) { handle_command(cmd); }

  [[nodiscard]] std::vector<worker_event> drain_events() {
    std::lock_guard<std::mutex> lock(out_mu_);
    std::vector<worker_event> out;
    out.swap(out_events_);
    return out;
  }

 private:
  std::mutex in_mu_;
  std::condition_variable cv_;
  std::queue<worker_command> in_queue_;
  bool started_ = false;
  bool stopping_ = false;
  std::thread thread_;

  std::mutex out_mu_;
  std::vector<worker_event> out_events_;

  void push_event(worker_event ev) {
    std::lock_guard<std::mutex> lock(out_mu_);
    out_events_.push_back(std::move(ev));
  }

  void run_loop() {
    for (;;) {
      worker_command cmd;
      {
        std::unique_lock<std::mutex> lock(in_mu_);
        cv_.wait(lock, [this] { return stopping_ || !in_queue_.empty(); });
        if (stopping_ && in_queue_.empty())
          return;
        cmd = std::move(in_queue_.front());
        in_queue_.pop();
      }
      handle_command(cmd);
    }
  }

  void handle_command(const worker_command &cmd) {
    std::visit(
        overloaded{
            [this](const cmd_matrix_login &c) { do_matrix_login(c); },
            [this](const cmd_matrix_sync &c) { do_matrix_sync(c); },
            [this](const cmd_matrix_send &c) { do_matrix_send(c); },
            [this](const cmd_agent_prompt &c) { do_agent_prompt(c); },
        },
        cmd);
  }

  void do_matrix_login(const cmd_matrix_login &c) {
    std::string hs = c.homeserver;
    if (hs.find("://") == std::string::npos)
      hs = "https://" + hs;
    // Try .well-known discovery first; fall back cleanly to provided URL.
    net::http_request wk;
    wk.method = "GET";
    wk.url = hs + "/.well-known/matrix/client";
    wk.timeout_ms = 8'000;
    const net::http_response wk_resp = net::perform_http(wk, c.proxy, c.username);
    if (wk_resp.ok()) {
      if (auto discovered = proto::matrix::parse_well_known_homeserver(wk_resp.body))
        hs = *discovered;
    }
    const net::http_request login_req =
        proto::matrix::build_password_login(hs, c.username, c.password);
    const net::http_response resp = net::perform_http(login_req, c.proxy, c.username);
    const proto::matrix::login_result res = proto::matrix::parse_login_response(resp);
    push_event(ev_matrix_logged_in{c.reply_room, hs, res});
  }

  void do_matrix_sync(const cmd_matrix_sync &c) {
    const auto t0 = std::chrono::steady_clock::now();
    const net::http_request req = proto::matrix::build_sync_request(
        c.session.homeserver, c.session.access_token, c.session.since_token, c.timeout_ms);
    const net::http_response resp = net::perform_http(req, c.proxy, c.session.account.value);
    const auto dt = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - t0)
                        .count();
    if (!resp.ok()) {
      push_event(ev_matrix_synced{
          c.reply_room, c.session.account, c.session.user.value, {}, dt,
          resp.error.empty() ? ("HTTP " + std::to_string(resp.status)) : resp.error});
      return;
    }
    push_event(ev_matrix_synced{c.reply_room, c.session.account, c.session.user.value, resp.body,
                                dt, {}});
  }

  void do_matrix_send(const cmd_matrix_send &c) {
    const net::http_request req = proto::matrix::build_send_message_request(
        c.session.homeserver, c.session.access_token, c.room.value, c.txn_id, c.body);
    const net::http_response resp = net::perform_http(req, c.proxy, c.session.account.value);
    if (auto eid = proto::matrix::parse_send_event_id(resp)) {
      push_event(ev_matrix_sent{c.room, c.local_event_id, c.txn_id, *eid, {}});
      return;
    }
    push_event(ev_matrix_sent{
        c.room, c.local_event_id, c.txn_id, {},
        resp.error.empty() ? ("HTTP " + std::to_string(resp.status)) : resp.error});
  }

  void do_agent_prompt(const cmd_agent_prompt &c) {
    const auto t0 = std::chrono::steady_clock::now();
    net::http_request req;
    const std::string preamble = agent::build_harness_preamble(c.harness);

    if (c.provider.kind == ai_provider_kind::openai) {
      std::vector<agent::wire::chat_turn> turns;
      turns.push_back({"system", preamble});
      for (const auto &t : c.turns)
        turns.push_back(t);
      req = agent::client::build_openai_http(c.provider.base_url, c.provider.secret,
                                             c.provider.model_id, turns);
    } else if (c.provider.kind == ai_provider_kind::anthropic) {
      req = agent::client::build_anthropic_http(c.provider.base_url, c.provider.secret,
                                                c.provider.model_id, preamble, c.turns);
    } else if (c.provider.kind == ai_provider_kind::agyremote) {
      const std::string prompt = c.turns.empty() ? "" : c.turns.back().text;
      core::json::object obj;
      obj.insert_or_assign("prompt", core::json::value(prompt));
      obj.insert_or_assign("model", core::json::value(c.provider.model_id));
      const std::string body = core::json::dump_canonical(core::json::value(std::move(obj)));
      req = agent::client::build_agyremote_rpc(
          c.provider.base_url, "exa.language_server_pb.LanguageServerService/SendUserCascadeMessage",
          c.provider.secret, body);
    } else {
      push_event(ev_agent_done{c.room, c.target_event_id, 0, "no live AI provider configured"});
      return;
    }

    struct sse_bridge final : net::http_stream_sink {
      live_worker *self = nullptr;
      core::room_id room;
      std::string event_id;
      net::sse_parser sse;
      bool saw_sse = false;
      std::string raw_fallback;

      bool on_body_chunk(std::string_view chunk) override {
        raw_fallback.append(chunk);
        for (const auto &ev : sse.feed(chunk)) {
          if (const auto delta = agent::wire::parse_sse_data_line(ev.data)) {
            saw_sse = true;
            if (!delta->text_delta.empty() || !delta->thinking_delta.empty()) {
              self->push_event(
                  ev_agent_delta{room, event_id, delta->text_delta, delta->thinking_delta});
            }
          }
        }
        return true;
      }
    };

    sse_bridge bridge;
    bridge.self = this;
    bridge.room = c.room;
    bridge.event_id = c.target_event_id;

    const net::http_response resp =
        net::perform_http_stream(req, bridge, c.proxy, "agent-" + c.provider.model_id);
    const auto dt = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - t0)
                        .count();

    if (!resp.ok()) {
      push_event(ev_agent_done{
          c.room, c.target_event_id, dt,
          resp.error.empty() ? ("HTTP " + std::to_string(resp.status)) : resp.error});
      return;
    }
    if (!bridge.saw_sse && !bridge.raw_fallback.empty()) {
      push_event(ev_agent_delta{c.room, c.target_event_id, bridge.raw_fallback, {}});
    }
    push_event(ev_agent_done{c.room, c.target_event_id, dt, {}});
  }
};

// State bundle mutated by slash commands and worker callbacks.
struct runtime_state {
  net::proxy_config proxy{};
  matrix_session matrix{};
  proto::matrix::sync_metrics sync_stats{};
  ai_provider_config provider{};
  agent::agent_session_config agent_cfg{};
  store::outbox_queue outbox{};
  std::string status_banner = "Offline | Direct";

  void refresh_banner() {
    std::string s;
    if (matrix.connected)
      s = "Matrix: " + matrix.user.value;
    else
      s = "Offline";
    s += " | Proxy: ";
    switch (proxy.kind) {
      case core::transport_proxy_kind::direct: s += "Direct"; break;
      case core::transport_proxy_kind::http: s += "HTTP"; break;
      case core::transport_proxy_kind::socks5: s += "SOCKS5"; break;
      case core::transport_proxy_kind::tor: s += "Tor"; break;
      case core::transport_proxy_kind::i2p: s += "I2P"; break;
      case core::transport_proxy_kind::yggdrasil: s += "Ygg"; break;
    }
    s += " | AI: ";
    s += provider_name(provider.kind);
    if (outbox.size() > 0)
      s += " | Outbox: " + std::to_string(outbox.size());
    status_banner = std::move(s);
  }
};

struct command_reply {
  bool handled = false;
  std::string message;
};

// Execute built-in power-user slash commands directly from the composer.
[[nodiscard]] inline command_reply handle_slash_command(std::string_view text,
                                                        const core::room_id &room,
                                                        core::chat_store &chat,
                                                        runtime_state &rt, live_worker &worker) {
  const auto parsed = core::markdown::parse_slash_command(text);
  if (!parsed)
    return {};

  const std::string &cmd = parsed->name;
  const std::vector<std::string> args = split_args(parsed->args);

  if (cmd == "help") {
    return {true,
            "Commands: /login <hs> <user> <pass> | /sync | /proxy direct|socks5|tor|http|i2p "
            "[host] [port] | /provider openai|anthropic|agyremote <url> <key> [model] | "
            "/harness freehand|claude|opencode|hermes|antigravity|codex | /search <query> | "
            "/export json|txt | /vault seal <pass> | /status"};
  }

  if (cmd == "status") {
    rt.refresh_banner();
    return {true,
            rt.status_banner + " | TLS=" + (net::tls_supported() ? "OpenSSL3" : "off") +
                " | Syncs=" + std::to_string(rt.sync_stats.total_syncs) +
                " p50=" + std::to_string(rt.sync_stats.percentile(0.5)) + "ms" +
                " | Harness=" + std::string(agent::harness_name(rt.agent_cfg.profile))};
  }

  if (cmd == "proxy") {
    if (args.empty())
      return {true, "Usage: /proxy direct|socks5|tor|http|i2p [host] [port]"};
    const std::string &mode = args[0];
    if (mode == "direct") {
      rt.proxy = {};
    } else if (mode == "tor") {
      rt.proxy.kind = core::transport_proxy_kind::tor;
      rt.proxy.proxy_host = args.size() > 1 ? args[1] : "127.0.0.1";
      rt.proxy.proxy_port = args.size() > 2 ? parse_port_or(args[2], 9050) : 9050;
      rt.proxy.tor_socks_port = rt.proxy.proxy_port;
      rt.proxy.auto_route_onion = true;
    } else if (mode == "socks5") {
      rt.proxy.kind = core::transport_proxy_kind::socks5;
      rt.proxy.proxy_host = args.size() > 1 ? args[1] : "127.0.0.1";
      rt.proxy.proxy_port = args.size() > 2 ? parse_port_or(args[2], 1080) : 1080;
    } else if (mode == "http") {
      rt.proxy.kind = core::transport_proxy_kind::http;
      rt.proxy.proxy_host = args.size() > 1 ? args[1] : "127.0.0.1";
      rt.proxy.proxy_port = args.size() > 2 ? parse_port_or(args[2], 8080) : 8080;
    } else if (mode == "i2p") {
      rt.proxy.kind = core::transport_proxy_kind::i2p;
      rt.proxy.proxy_host = args.size() > 1 ? args[1] : "127.0.0.1";
      rt.proxy.proxy_port = args.size() > 2 ? parse_port_or(args[2], 4444) : 4444;
      rt.proxy.i2p_http_port = rt.proxy.proxy_port;
    } else {
      return {true, "Unknown proxy mode: " + mode};
    }
    rt.refresh_banner();
    return {true, "Proxy updated: " + rt.status_banner};
  }

  if (cmd == "harness") {
    if (args.empty())
      return {true, "Active harness: " + std::string(agent::harness_name(rt.agent_cfg.profile))};
    const std::string &h = args[0];
    if (h == "freehand")
      rt.agent_cfg.profile = agent::harness_profile::freehand;
    else if (h == "claude" || h == "structured")
      rt.agent_cfg.profile = agent::harness_profile::structured;
    else if (h == "opencode")
      rt.agent_cfg.profile = agent::harness_profile::opencode;
    else if (h == "hermes")
      rt.agent_cfg.profile = agent::harness_profile::hermes;
    else if (h == "antigravity")
      rt.agent_cfg.profile = agent::harness_profile::antigravity;
    else if (h == "codex")
      rt.agent_cfg.profile = agent::harness_profile::codex;
    else
      return {true, "Unknown harness profile: " + h};
    return {true, "Harness switched to " + std::string(agent::harness_name(rt.agent_cfg.profile))};
  }

  if (cmd == "provider") {
    if (args.size() < 3)
      return {true, "Usage: /provider openai|anthropic|agyremote <base_url> <key_or_csrf> [model]"};
    if (args[0] == "openai")
      rt.provider.kind = ai_provider_kind::openai;
    else if (args[0] == "anthropic")
      rt.provider.kind = ai_provider_kind::anthropic;
    else if (args[0] == "agyremote")
      rt.provider.kind = ai_provider_kind::agyremote;
    else
      return {true, "Unknown provider: " + args[0]};
    rt.provider.base_url = args[1];
    rt.provider.secret = args[2];
    if (args.size() > 3) {
      rt.provider.model_id = args[3];
      rt.agent_cfg.model_id = args[3];
    }
    rt.refresh_banner();
    return {true, "Configured live AI provider " + args[0] + " (" + rt.provider.model_id + ")"};
  }

  if (cmd == "login") {
    if (args.size() < 3)
      return {true, "Usage: /login <homeserver_url> <username> <password>"};
    worker.enqueue(cmd_matrix_login{room, args[0], args[1], args[2], rt.proxy});
    return {true, "Authenticating against " + args[0] + " as " + args[1] + "..."};
  }

  if (cmd == "sync") {
    if (!rt.matrix.connected)
      return {true, "Not logged in to Matrix. Run /login <homeserver> <user> <password> first."};
    worker.enqueue(cmd_matrix_sync{room, rt.matrix, rt.proxy, 0});
    return {true, "Running Matrix /sync..."};
  }

  if (cmd == "search") {
    const auto *tl = chat.timeline_of(room.value);
    if (!tl)
      return {true, "Search returned 0 matches for: " + parsed->args};
    const auto q = store::parse_search_query(parsed->args);
    const auto hits = store::search_timeline(*tl, q);
    if (hits.empty())
      return {true, "Search returned 0 matches for: " + parsed->args};
    std::string summary = "Search (" + std::to_string(hits.size()) + " match";
    if (hits.size() != 1)
      summary += "es";
    summary += "): ";
    const std::size_t shown = std::min<std::size_t>(hits.size(), 3);
    for (std::size_t i = 0; i < shown; ++i) {
      if (i > 0)
        summary += " | ";
      std::string snippet = hits[i]->body;
      if (snippet.size() > 48)
        snippet = snippet.substr(0, 45) + "...";
      summary += hits[i]->sender_display_name + ": " + snippet;
    }
    return {true, summary};
  }

  if (cmd == "export") {
    const auto *rs = chat.find_room(room.value);
    if (!rs)
      return {true, "Room not found: " + room.value};
    const auto *tl = chat.timeline_of(room.value);
    const std::span<const core::timeline_event> evs =
        tl ? std::span<const core::timeline_event>(*tl) : std::span<const core::timeline_event>{};
    const bool as_txt = !args.empty() && args[0] == "txt";
    const std::string exported =
        as_txt ? store::export_room_text(*rs, evs) : store::export_room_json(*rs, evs);
    return {true, "Exported " + std::to_string(exported.size()) + " bytes (" +
                      (as_txt ? "TXT" : "JSON") + ") for " + room.value};
  }

  if (cmd == "vault") {
    const std::string pass = args.size() > 1 ? args[1] : "progressive-chat-session";
    const auto *rs = chat.find_room(room.value);
    const auto *tl = chat.timeline_of(room.value);
    const std::span<const core::timeline_event> evs =
        tl ? std::span<const core::timeline_event>(*tl) : std::span<const core::timeline_event>{};
    const std::string payload = rs ? store::export_room_json(*rs, evs) : std::string("{}");
    const std::array<std::uint8_t, 16> salt = {0x50, 0x43, 0x56, 0x31, 0x11, 0x22, 0x33, 0x44,
                                               0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC};
    const std::span<const std::uint8_t> plain_bytes(
        reinterpret_cast<const std::uint8_t *>(payload.data()), payload.size());
    const auto sealed = store::seal_vault(plain_bytes, pass, salt);
    const auto opened = store::open_vault(sealed, pass);
    const bool ok = opened.has_value() && opened->size() == plain_bytes.size() &&
                    std::equal(opened->begin(), opened->end(), plain_bytes.begin());
    return {true, "PCV1 vault sealed " + std::to_string(sealed.size()) + " bytes (verify=" +
                      (ok ? "OK" : "FAIL") + ")"};
  }

  return {};
}

}  // namespace pchat::runtime
