// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 89 + Milestone 90 (53rd Headless C++26 CTest Suite):
//   * M89: Matrix Room Widgets (`im.vector.modular.widgets` / `m.widget` parser, state PUT/DELETE,
//          `/widget list|add|remove|open` bridging directly into Progressive Browser), enhanced
//          `/members [filter]` with power-level role badges, and MSC3266 Room Summary Preview
//          (`/room-preview` via `GET /_matrix/client/v1/room_summary/{roomIdOrAlias}`)
//   * M90: Smart Multi-Tier Agent Model Routing (`/route show|auto|manual|tier|set|reset` +
//          PCV1 Vault v4 persistence), Multi-Tier Prompt Cost Estimator (`/cost`), Cordis Session
//          Audit Summary (`/audit-summary`), `/doctor`, autocomplete, and Native C ABI
//          (`pchat_ios_routing_cost_json`, `pchat_ios_cycle_routing_strategy`)
module;
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m89_m90;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.net.http;
import pchat.store.vault;
import pchat.proto.matrix.client;
import pchat.agent.harness;
import pchat.agent.cordis;
import pchat.agent.client;
import pchat.applets.browser;
import pchat.runtime.worker;

using namespace pchat;

namespace {

#if defined(_WIN32)
using native_sock = SOCKET;
inline constexpr native_sock kInvalidSock = INVALID_SOCKET;
void close_native(native_sock s) { ::closesocket(s); }
struct wsa_guard {
  wsa_guard() {
    WSADATA d{};
    ::WSAStartup(MAKEWORD(2, 2), &d);
  }
  ~wsa_guard() { ::WSACleanup(); }
};
#else
using native_sock = int;
inline constexpr native_sock kInvalidSock = -1;
void close_native(native_sock s) { ::close(s); }
struct wsa_guard {};
#endif

struct recorded_req {
  std::string method;
  std::string path;
  std::string body;
};

class mock_m89_http_server {
 public:
  bool start(std::size_t expected_requests) {
    expected_requests_ = expected_requests;
    listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd_ == kInvalidSock)
      return false;
    int yes = 1;
    ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&yes),
                 sizeof(yes));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(listen_fd_, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0)
      return false;
    socklen_t len = sizeof(addr);
    if (::getsockname(listen_fd_, reinterpret_cast<sockaddr *>(&addr), &len) != 0)
      return false;
    port_ = ntohs(addr.sin_port);
    if (::listen(listen_fd_, 16) != 0)
      return false;
    thread_ = std::thread([this] { serve(); });
    return true;
  }

  void stop() {
    stop_.store(true, std::memory_order_relaxed);
    if (listen_fd_ != kInvalidSock) {
#if defined(_WIN32)
      ::shutdown(listen_fd_, SD_BOTH);
#else
      ::shutdown(listen_fd_, SHUT_RDWR);
#endif
      if (port_ != 0) {
        native_sock wake = ::socket(AF_INET, SOCK_STREAM, 0);
        if (wake != kInvalidSock) {
          sockaddr_in dst{};
          dst.sin_family = AF_INET;
          dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
          dst.sin_port = htons(port_);
          (void)::connect(wake, reinterpret_cast<sockaddr *>(&dst), sizeof(dst));
          close_native(wake);
        }
      }
      close_native(listen_fd_);
      listen_fd_ = kInvalidSock;
    }
    if (thread_.joinable())
      thread_.join();
  }

  ~mock_m89_http_server() { stop(); }

  [[nodiscard]] std::string base_url() const {
    return "http://127.0.0.1:" + std::to_string(port_);
  }

  [[nodiscard]] std::vector<recorded_req> requests() const {
    std::lock_guard<std::mutex> lk(mu_);
    return requests_;
  }

 private:
  native_sock listen_fd_ = kInvalidSock;
  std::uint16_t port_ = 0;
  std::size_t expected_requests_ = 0;
  std::atomic<bool> stop_{false};
  std::thread thread_;
  mutable std::mutex mu_;
  std::vector<recorded_req> requests_;

  void serve() {
    for (std::size_t i = 0; i < expected_requests_ && !stop_.load(std::memory_order_relaxed); ++i) {
      native_sock c = ::accept(listen_fd_, nullptr, nullptr);
      if (c == kInvalidSock || stop_.load(std::memory_order_relaxed)) {
        if (c != kInvalidSock)
          close_native(c);
        break;
      }
      std::string raw;
      char buf[4096];
      std::size_t header_end = std::string::npos;
      std::size_t content_len = 0;
      for (;;) {
        const auto n = ::recv(c, buf, sizeof(buf), 0);
        if (n <= 0)
          break;
        raw.append(buf, static_cast<std::size_t>(n));
        if (header_end == std::string::npos) {
          header_end = raw.find("\r\n\r\n");
          if (header_end != std::string::npos) {
            std::string hdrs = raw.substr(0, header_end);
            for (char &ch : hdrs)
              ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (const auto cl = hdrs.find("content-length:"); cl != std::string::npos) {
              const auto eol = hdrs.find("\r\n", cl);
              std::string val = hdrs.substr(
                  cl + 15, eol == std::string::npos ? std::string::npos : eol - cl - 15);
              const auto first = val.find_first_not_of(" \t");
              if (first != std::string::npos) {
                val = val.substr(first);
                (void)std::from_chars(val.data(), val.data() + val.size(), content_len);
              }
            }
          }
        }
        if (header_end != std::string::npos && raw.size() >= header_end + 4 + content_len)
          break;
      }
      if (header_end != std::string::npos) {
        const auto first_eol = raw.find("\r\n");
        const std::string req_line = raw.substr(0, first_eol);
        const auto sp1 = req_line.find(' ');
        const auto sp2 = sp1 == std::string::npos ? std::string::npos : req_line.find(' ', sp1 + 1);
        const std::string method = sp1 == std::string::npos ? "" : req_line.substr(0, sp1);
        const std::string path = (sp1 != std::string::npos && sp2 != std::string::npos)
                                     ? req_line.substr(sp1 + 1, sp2 - sp1 - 1)
                                     : "";
        const std::string body = raw.substr(header_end + 4, content_len);
        {
          std::lock_guard<std::mutex> lk(mu_);
          requests_.push_back({method, path, body});
        }
        std::string ctype = "application/json";
        std::string resp_body = "{}";
        if (method == "GET" && path.find("/state") != std::string::npos) {
          resp_body =
              R"([{"type":"im.vector.modular.widgets","state_key":"dash","content":{"id":"dash","type":"m.custom","url":"http://127.0.0.1:)" +
              std::to_string(port_) +
              R"(/dash","name":"Ops Dashboard"}},{"type":"m.widget","state_key":"pad","content":{"id":"pad","type":"m.etherpad","url":"https://pad.progressive.chat/r","name":"Notes"}},{"type":"im.vector.modular.widgets","state_key":"deleted","content":{}}])";
        } else if (path.find("/room_summary/") != std::string::npos) {
          resp_body =
              R"({"room_id":"!hq89:progressive.chat","name":"Progressive HQ","canonical_alias":"#hq:progressive.chat","topic":"Pure C++26 chat","join_rule":"knock","num_joined_members":314,"world_readable":true,"guest_can_join":false})";
        } else if (path == "/dash") {
          ctype = "text/html";
          resp_body = "<html><head><title>Ops Dashboard</title></head><body>Live metrics</body></html>";
        } else if (method == "PUT" && path.find("im.vector.modular.widgets") != std::string::npos) {
          resp_body = R"({"event_id":"$wid89"})";
        }
        const std::string wire = "HTTP/1.1 200 OK\r\nContent-Type: " + ctype +
                                 "\r\nContent-Length: " + std::to_string(resp_body.size()) +
                                 "\r\nConnection: close\r\n\r\n" + resp_body;
        (void)::send(c, wire.data(), static_cast<int>(wire.size()), 0);
      }
      close_native(c);
    }
  }
};

}  // namespace

extern "C++" int main() {
  wsa_guard wsa;

  // 1. M89: Unit checks for Room Widget parser & MSC3266 Room Summary parser
  {
    const auto ws = proto::matrix::parse_room_widgets_from_state(
        R"([{"type":"im.vector.modular.widgets","state_key":"w1","content":{"id":"w1","url":"https://a.test","name":"Alpha"}},{"type":"m.widget","state_key":"w2","content":{"id":"w2","url":"https://b.test","name":"Beta"}},{"type":"im.vector.modular.widgets","state_key":"gone","content":{}}])");
    PCHAT_EXPECT(ws.size() == 2u);
    PCHAT_EXPECT(ws[0].id == "w1" && ws[0].name == "Alpha");
    PCHAT_EXPECT(ws[1].id == "w2" && ws[1].url == "https://b.test");

    const auto rs = proto::matrix::parse_msc3266_room_summary(
        R"({"room_id":"!p:ex","name":"Public Hub","canonical_alias":"#hub:ex","topic":"Welcome","join_rule":"public","num_joined_members":88,"world_readable":true})");
    PCHAT_EXPECT(rs.has_value() && rs->room_id == "!p:ex" && rs->num_joined_members == 88u &&
                 rs->world_readable && rs->join_rule == "public");
  }

  // 2. M89: Live HTTP loopback for /widget (add/list/open/remove) & /room-preview
  mock_m89_http_server srv;
  PCHAT_EXPECT(srv.start(5));

  core::chat_store store;
  const core::room_id rid{"!room89:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.name = "M89 Room";
    rs.members["@admin:progressive.chat"] = "Anton";
    rs.members["@mod:progressive.chat"] = "Elena";
    rs.members["@bob:progressive.chat"] = "Bob";
    rs.powers.users["@admin:progressive.chat"] = 100;
    rs.powers.users["@mod:progressive.chat"] = 50;
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }

  runtime::runtime_state rt;
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.access_token = "tok89";
  rt.matrix.user = core::user_id{"@admin:progressive.chat"};
  rt.provider.model_id = "gpt-4.1";

  runtime::live_worker worker;

  // Reject unsafe widget scheme
  const auto w_bad = runtime::handle_slash_command("/widget add xss javascript:alert(1)", rid,
                                                   store, rt, worker);
  PCHAT_EXPECT(w_bad.handled &&
               w_bad.message.find("Rejected unsafe widget URL") != std::string::npos);

  // Add widget -> PUT im.vector.modular.widgets/dash
  const std::string dash_url = srv.base_url() + "/dash";
  const auto w_add = runtime::handle_slash_command("/widget add dash " + dash_url + " Ops Dashboard",
                                                   rid, store, rt, worker);
  PCHAT_EXPECT(w_add.handled && w_add.message.find("Ops Dashboard") != std::string::npos);

  // List widgets -> GET .../state
  const auto w_list = runtime::handle_slash_command("/widget list", rid, store, rt, worker);
  PCHAT_EXPECT(w_list.handled &&
               w_list.message.find("Fetching Matrix room widgets") != std::string::npos);

  // Open widget directly inside Progressive Browser -> GET /dash
  const auto w_open = runtime::handle_slash_command("/widget open dash", rid, store, rt, worker);
  PCHAT_EXPECT(w_open.handled &&
               w_open.message.find("Opened Matrix widget 'Ops Dashboard' in Progressive Browser") !=
                   std::string::npos);
  PCHAT_EXPECT(rt.browser.active_tab() != nullptr && rt.browser.active_tab()->url == dash_url);

  // Remove widget -> PUT im.vector.modular.widgets/dash with empty {}
  const auto w_rem = runtime::handle_slash_command("/widget remove dash", rid, store, rt, worker);
  PCHAT_EXPECT(w_rem.handled && w_rem.message.find("Removing Matrix room widget") != std::string::npos);

  // MSC3266 Room Summary preview -> GET /_matrix/client/v1/room_summary/...
  const auto rp = runtime::handle_slash_command("/room-preview #hq:progressive.chat", rid, store,
                                                rt, worker);
  PCHAT_EXPECT(rp.handled &&
               rp.message.find("Fetching MSC3266 room preview") != std::string::npos);

  std::vector<runtime::ev_notice> notices;
  std::size_t browser_pages = 0;
  for (int spin = 0; spin < 120 && (notices.size() < 4u || browser_pages < 1u); ++spin) {
    for (const auto &ev : worker.drain_events()) {
      if (const auto *n = std::get_if<runtime::ev_notice>(&ev))
        notices.push_back(*n);
      else if (std::holds_alternative<runtime::ev_browser_loaded>(ev))
        ++browser_pages;
    }
    if (notices.size() < 4u || browser_pages < 1u)
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  worker.stop();
  srv.stop();

  PCHAT_EXPECT(notices.size() == 4u);
  PCHAT_EXPECT(browser_pages >= 1u);
  PCHAT_EXPECT(notices[0].text.find("Saved Matrix room widget 'dash'") != std::string::npos);
  PCHAT_EXPECT(notices[1].text.find("Matrix room widgets") != std::string::npos &&
               notices[1].synced_widgets.size() == 2u &&
               notices[1].synced_widgets_room == rid.value);
  PCHAT_EXPECT(notices[2].text.find("Removed Matrix room widget 'dash'") != std::string::npos);
  PCHAT_EXPECT(notices[3].text.find("MSC3266 Room Preview [Progressive HQ #hq:progressive.chat]") !=
               std::string::npos);
  PCHAT_EXPECT(notices[3].text.find("members=314") != std::string::npos &&
               notices[3].text.find("join=knock") != std::string::npos &&
               notices[3].text.find("world_readable") != std::string::npos);

  // Sync discovered widgets back into runtime_state for /doctor verification
  rt.room_widgets.insert_or_assign(notices[1].synced_widgets_room, notices[1].synced_widgets);

  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 5u);
  bool saw_put_add = false, saw_put_del = false, saw_summary = false;
  for (const auto &r : reqs) {
    if (r.method == "PUT" && r.path.find("/im.vector.modular.widgets/dash") != std::string::npos) {
      if (r.body.find("Ops Dashboard") != std::string::npos)
        saw_put_add = true;
      if (r.body == "{}")
        saw_put_del = true;
    }
    if (r.method == "GET" && r.path.find("/_matrix/client/v1/room_summary/") != std::string::npos)
      saw_summary = true;
  }
  PCHAT_EXPECT(saw_put_add && saw_put_del && saw_summary);

  // 3. M89: Enhanced /members [filter] with power-level role badges
  const auto m_adm = runtime::handle_slash_command("/members ant", rid, store, rt, worker);
  PCHAT_EXPECT(m_adm.handled &&
               m_adm.message.find("[ADMIN] Anton(@admin:progressive.chat)") != std::string::npos &&
               m_adm.message.find("(1/3)") != std::string::npos);
  const auto m_mod = runtime::handle_slash_command("/members elena", rid, store, rt, worker);
  PCHAT_EXPECT(m_mod.handled &&
               m_mod.message.find("[MOD] Elena(@mod:progressive.chat)") != std::string::npos);
  const auto m_none = runtime::handle_slash_command("/members nobody", rid, store, rt, worker);
  PCHAT_EXPECT(m_none.handled && m_none.message.find("(0/3): none") != std::string::npos);

  // 4. M90: Smart Multi-Tier Model Routing (/route) + Vault v4 + Cost Estimator (/cost)
  PCHAT_EXPECT(rt.effective_agent_model() == "gpt-4.1");  // manual default preserves /model

  const auto r_auto = runtime::handle_slash_command("/route auto", rid, store, rt, worker);
  PCHAT_EXPECT(r_auto.handled && rt.model_routing.strategy == "auto");
  rt.agent_cfg.mode = agent::agent_mode::explore;
  PCHAT_EXPECT(rt.effective_agent_model() == "gemini-2.5-flash");
  rt.agent_cfg.mode = agent::agent_mode::build;
  PCHAT_EXPECT(rt.effective_agent_model() == "claude-sonnet-4-6");
  rt.agent_cfg.mode = agent::agent_mode::plan;
  PCHAT_EXPECT(rt.effective_agent_model() == "deepseek-reasoner");

  const auto r_set =
      runtime::handle_slash_command("/route set fast gemini-2.5-flash-lite", rid, store, rt, worker);
  PCHAT_EXPECT(r_set.handled && rt.model_routing.fast_model == "gemini-2.5-flash-lite");
  const auto r_tier = runtime::handle_slash_command("/route tier fast", rid, store, rt, worker);
  PCHAT_EXPECT(r_tier.handled && rt.effective_agent_model() == "gemini-2.5-flash-lite");

  // Vault v4 persistence round-trip for model_routing_json
  const std::filesystem::path tmp_vault =
      std::filesystem::temp_directory_path() / "pchat_m89_m90_vault.pcv1";
  std::error_code ec;
  std::filesystem::remove(tmp_vault, ec);
  const auto snap_out = rt.capture_snapshot(nullptr, &store);
  PCHAT_EXPECT(store::save_encrypted_vault_file(tmp_vault, snap_out, "m90-pass"));
  const auto snap_in = store::load_encrypted_vault_file(tmp_vault, "m90-pass");
  PCHAT_EXPECT(snap_in.has_value());
  runtime::runtime_state rt_restored;
  rt_restored.apply_snapshot(*snap_in, nullptr, &store);
  PCHAT_EXPECT(rt_restored.model_routing.strategy == "tier");
  PCHAT_EXPECT(rt_restored.model_routing.active_tier == agent::model_tier::fast);
  PCHAT_EXPECT(rt_restored.model_routing.fast_model == "gemini-2.5-flash-lite");
  std::filesystem::remove(tmp_vault, ec);

  const auto cost_r = runtime::handle_slash_command("/cost 100000 20000", rid, store, rt, worker);
  PCHAT_EXPECT(cost_r.handled &&
               cost_r.message.find("Cost Estimate [100000 in / 20000 out]:") != std::string::npos);
  PCHAT_EXPECT(cost_r.message.find("active(gemini-2.5-flash-lite)=") != std::string::npos);
  PCHAT_EXPECT(cost_r.message.find("reasoning(deepseek-reasoner)=") != std::string::npos);
  PCHAT_EXPECT(cost_r.message.find("Session: Budget") != std::string::npos);

  // 5. M90: Cordis Audit Summary (/audit-summary) + /doctor + Autocomplete + Native C ABI
  (void)rt.agent_log.append(1, 0, 1000, agent::cordis::log_entry_kind::user_prompt, "user", "fix");
  (void)rt.agent_log.append(1, 1, 1001, agent::cordis::log_entry_kind::tool_call, "read_file", "a");
  (void)rt.agent_log.append(1, 2, 1002, agent::cordis::log_entry_kind::tool_result, "read_file", "ok");
  (void)rt.agent_log.append(2, 0, 1003, agent::cordis::log_entry_kind::checkpoint, "cordis", "snap");

  const auto as_r = runtime::handle_slash_command("/audit-summary", rid, store, rt, worker);
  PCHAT_EXPECT(as_r.handled &&
               as_r.message.find("entries=4, rounds=2, prompts=1") != std::string::npos);
  PCHAT_EXPECT(as_r.message.find("tool_calls=1, tool_results=1, checkpoints=1") !=
               std::string::npos);
  PCHAT_EXPECT(as_r.message.find("read_file=2") != std::string::npos);

  const std::string doc = rt.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc.find("\"routing_strategy\":\"tier\"") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"routed_model\":\"gemini-2.5-flash-lite\"") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"room_widgets_count\":2") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"audit_log_entries\":4") != std::string::npos);

  const auto ac_w = core::autocomplete::complete_composer_input("/widg", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_w.items.empty() && ac_w.items.front().insert_text == "/widget");
  const auto ac_rp = core::autocomplete::complete_composer_input("/room-p", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_rp.items.empty() && ac_rp.items.front().insert_text == "/room-preview");
  const auto ac_rt = core::autocomplete::complete_composer_input("/rou", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_rt.items.empty() && ac_rt.items.front().insert_text == "/route");
  const auto ac_co = core::autocomplete::complete_composer_input("/cos", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_co.items.empty() && ac_co.items.front().insert_text == "/cost");
  const auto ac_as = core::autocomplete::complete_composer_input("/audit-s", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_as.items.empty() && ac_as.items.front().insert_text == "/audit-summary");

  pchat_ios_engine_init();
  const std::string rc_json = pchat_ios_routing_cost_json();
  PCHAT_EXPECT(rc_json.find("\"strategy\":\"manual\"") != std::string::npos);
  PCHAT_EXPECT(rc_json.find("\"routed_model\":") != std::string::npos);
  PCHAT_EXPECT(rc_json.find("\"budget_status\":") != std::string::npos);
  PCHAT_EXPECT(rc_json.find("\"widgets_count\":") != std::string::npos);
  const std::string cy1 = pchat_ios_cycle_routing_strategy();
  PCHAT_EXPECT(cy1.find("'auto'") != std::string::npos);
  const std::string cy2 = pchat_ios_cycle_routing_strategy();
  PCHAT_EXPECT(cy2.find("'tier'") != std::string::npos);
  const std::string cy3 = pchat_ios_cycle_routing_strategy();
  PCHAT_EXPECT(cy3.find("'manual'") != std::string::npos);

  return pchat::test::finish("m89_m90");
}
