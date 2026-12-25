// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 83 + Milestone 84 (50th Headless C++26 CTest Suite):
//   * M83: Matrix full room state desync reconciliation (`GET /rooms/{id}/state`, `/reconcile`)
//          and MSC2545 custom emote pack sync (`im.ponies.user_emotes`, `/emoji add|remove|sync`,
//          PCV1 Vault v4 persistence, and `:shortcode:` autocomplete)
//   * M84: Hierarchical read-only project rules loader (`agent-base/AGENTS.md`, `CLAUDE.md`,
//          `.cursorrules`, `/rules show|reload`), AI provider latency/429 health telemetry
//          (`/provider health`), `/doctor`, autocomplete, and Native C ABI
//          (`pchat_ios_provider_health_json`, `pchat_ios_reload_project_rules`)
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

export module pchat.test.m83_m84;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.store.vault;
import pchat.proto.matrix.client;
import pchat.agent.workspace;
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

class mock_m83_http_server {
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

  ~mock_m83_http_server() { stop(); }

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
        std::string resp_body = "{}";
        if (path.find("/state") != std::string::npos) {
          resp_body = R"([
            {"type":"m.room.name","state_key":"","content":{"name":"Reconciled Room"}},
            {"type":"m.room.topic","state_key":"","content":{"topic":"Clean","m.topic":{"m.text":[{"mimetype":"text/html","body":"<b>Clean</b>"}]}}},
            {"type":"m.room.join_rules","state_key":"","content":{"join_rule":"knock"}},
            {"type":"m.room.server_acl","state_key":"","content":{"allow_ip_literals":false,"allow":["*"],"deny":["bad.org"]}},
            {"type":"m.room.pinned_events","state_key":"","content":{"pinned":["$pin83"]}},
            {"type":"m.room.member","state_key":"@alice:progressive.chat","content":{"membership":"join","displayname":"Alice"}},
            {"type":"m.room.member","state_key":"@bob:progressive.chat","content":{"membership":"join","displayname":"Bob"}}
          ])";
        } else if (method == "GET" && path.find("im.ponies.user_emotes") != std::string::npos) {
          resp_body =
              R"({"images":{"party":{"url":"mxc://progressive.chat/party83","usage":["emoticon"]},"cpp26":{"url":"mxc://progressive.chat/cpp26","usage":["emoticon"]}}})";
        }
        const std::string wire =
            "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
            std::to_string(resp_body.size()) + "\r\nConnection: close\r\n\r\n" + resp_body;
        (void)::send(c, wire.data(), static_cast<int>(wire.size()), 0);
      }
      close_native(c);
    }
  }
};

}  // namespace

extern "C++" int main() {
  wsa_guard wsa;

  // 1. M83: Live HTTP loopback for /reconcile + /emoji sync push|pull
  mock_m83_http_server srv;
  PCHAT_EXPECT(srv.start(3));

  core::chat_store store;
  const core::room_id rid{"!sync83:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.name = "Stale Name";
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }

  const std::filesystem::path tmp_ws =
      std::filesystem::temp_directory_path() / "pchat_m83_m84_ws";
  const std::filesystem::path tmp_vault =
      std::filesystem::temp_directory_path() / "pchat_m83_m84_vault.pcv1";
  std::error_code ec;
  std::filesystem::remove_all(tmp_ws, ec);
  std::filesystem::remove(tmp_vault, ec);
  std::filesystem::create_directories(tmp_ws / "agent-base", ec);
  {
    std::ofstream f1(tmp_ws / "agent-base" / "AGENTS.md", std::ios::binary);
    f1 << "Rule A: envelope priority\n";
    std::ofstream f2(tmp_ws / "CLAUDE.md", std::ios::binary);
    f2 << "Rule B: claude notes\n";
    std::ofstream f3(tmp_ws / ".cursorrules", std::ios::binary);
    f3 << "Rule C: cursor hints\n";
  }

  runtime::runtime_state rt;
  rt.executor.set_workspace(tmp_ws);
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.access_token = "tok83";
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};

  runtime::live_worker worker;

  const auto r_rec = runtime::handle_slash_command("/reconcile", rid, store, rt, worker);
  PCHAT_EXPECT(r_rec.handled && r_rec.message.find("Reconciling Matrix room state") != std::string::npos);

  const auto e_add1 = runtime::handle_slash_command(
      "/emoji add party mxc://progressive.chat/party83", rid, store, rt, worker);
  const auto e_add2 = runtime::handle_slash_command(
      "/emoji add temp mxc://progressive.chat/tmp", rid, store, rt, worker);
  const auto e_rem = runtime::handle_slash_command("/emoji remove temp", rid, store, rt, worker);
  PCHAT_EXPECT(e_add1.handled && e_add2.handled && e_rem.handled);
  PCHAT_EXPECT(rt.custom_emoji_shortcodes.size() == 1u);

  const auto e_push = runtime::handle_slash_command("/emoji sync push", rid, store, rt, worker);
  const auto e_pull = runtime::handle_slash_command("/emoji sync pull", rid, store, rt, worker);
  PCHAT_EXPECT(e_push.handled && e_pull.handled);

  bool saw_reconcile = false;
  bool saw_push = false;
  bool saw_pull = false;
  for (int spin = 0; spin < 120 && !(saw_reconcile && saw_push && saw_pull); ++spin) {
    for (const auto &ev : worker.drain_events()) {
      if (const auto *n = std::get_if<runtime::ev_notice>(&ev)) {
        if (!n->reconciled_state_json.empty()) {
          auto *rs = store.find_room(rid.value);
          PCHAT_EXPECT(rs != nullptr);
          const auto rr =
              proto::matrix::apply_room_state_reconciliation(*rs, n->reconciled_state_json);
          PCHAT_EXPECT(rr.ok && rr.state_events_applied == 7u);
          PCHAT_EXPECT(rs->name == "Reconciled Room");
          PCHAT_EXPECT(rs->topic_html == "<b>Clean</b>");
          PCHAT_EXPECT(rs->join_rule == "knock");
          PCHAT_EXPECT(!rs->acl_allow_ip_literals);
          PCHAT_EXPECT(rs->pinned_events.size() == 1u);
          PCHAT_EXPECT(rs->member_count == 2u);
          ++rt.reconciled_rooms_count;
          saw_reconcile = true;
        }
        if (n->text.find("Pushed MSC2545") != std::string::npos)
          saw_push = true;
        if (!n->synced_emotes.empty()) {
          for (const auto &[k, v] : n->synced_emotes)
            rt.custom_emoji_shortcodes.insert_or_assign(k, v);
          saw_pull = true;
        }
      }
    }
    if (!(saw_reconcile && saw_push && saw_pull))
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  worker.stop();
  srv.stop();

  PCHAT_EXPECT(saw_reconcile && saw_push && saw_pull);
  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 3u);
  PCHAT_EXPECT(reqs[0].method == "GET" && reqs[0].path.find("/state") != std::string::npos);
  PCHAT_EXPECT(reqs[1].method == "PUT" &&
               reqs[1].path.find("im.ponies.user_emotes") != std::string::npos);
  PCHAT_EXPECT(reqs[1].body.find("mxc://progressive.chat/party83") != std::string::npos);
  PCHAT_EXPECT(reqs[2].method == "GET" &&
               reqs[2].path.find("im.ponies.user_emotes") != std::string::npos);

  PCHAT_EXPECT(rt.custom_emoji_shortcodes.size() == 2u);
  const auto ac_em = core::autocomplete::complete_composer_input(
      ":cpp26", store, &rid, rt.custom_emoji_shortcodes, 8);
  PCHAT_EXPECT(!ac_em.items.empty() && ac_em.items.front().insert_text == ":cpp26:");

  // PCV1 Vault v4 persistence for custom_emoji_shortcodes
  const auto snap_out = rt.capture_snapshot(nullptr, &store);
  PCHAT_EXPECT(store::save_encrypted_vault_file(tmp_vault, snap_out, "m83-secret"));
  const auto snap_in = store::load_encrypted_vault_file(tmp_vault, "m83-secret");
  PCHAT_EXPECT(snap_in.has_value());
  runtime::runtime_state rt_restored;
  rt_restored.apply_snapshot(*snap_in, nullptr, &store);
  PCHAT_EXPECT(rt_restored.custom_emoji_shortcodes.size() == 2u);
  PCHAT_EXPECT(rt_restored.custom_emoji_shortcodes["cpp26"] == "mxc://progressive.chat/cpp26");

  // 2. M84: Hierarchical read-only project rules loader (/rules show|reload)
  const auto r_rul = runtime::handle_slash_command("/rules reload", rid, store, rt, worker);
  PCHAT_EXPECT(r_rul.handled && rt.loaded_rules.files.size() == 3u);
  PCHAT_EXPECT(rt.loaded_rules.files[0].source_label == "agent-base/AGENTS.md");
  PCHAT_EXPECT(rt.loaded_rules.files[1].source_label == "CLAUDE.md");
  PCHAT_EXPECT(rt.loaded_rules.files[2].source_label == ".cursorrules");
  PCHAT_EXPECT(rt.loaded_rules.merged_prompt.find("Rule A: envelope priority") !=
               std::string::npos);
  PCHAT_EXPECT(rt.loaded_rules.merged_prompt.find("Rule C: cursor hints") != std::string::npos);

  // 3. M84: Provider health telemetry (/provider health) + /doctor + autocomplete + Native C ABI
  const auto ph1 = runtime::handle_slash_command(
      "/provider health record openai ok 120", rid, store, rt, worker);
  const auto ph2 = runtime::handle_slash_command(
      "/provider health record openai 429 340", rid, store, rt, worker);
  const auto ph_show = runtime::handle_slash_command("/provider health", rid, store, rt, worker);
  PCHAT_EXPECT(ph1.handled && ph2.handled && ph_show.handled);
  PCHAT_EXPECT(ph_show.message.find("openai(req=2, ok=1, 429=1, avg=230ms)") != std::string::npos);

  const std::string doc = rt.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc.find("\"loaded_rule_files\":3") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"custom_emojis\":2") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"reconciled_rooms\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"tracked_providers\":1") != std::string::npos);

  const auto ac_rc = core::autocomplete::complete_composer_input("/recon", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_rc.items.empty() && ac_rc.items.front().insert_text == "/reconcile");
  const auto ac_rl = core::autocomplete::complete_composer_input("/rule", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_rl.items.empty() && ac_rl.items.front().insert_text == "/rules");

  pchat_ios_engine_init();
  pchat_ios_submit_input("/provider health record anthropic ok 95");
  const std::string h_json = pchat_ios_provider_health_json();
  PCHAT_EXPECT(h_json.find("\"anthropic\"") != std::string::npos);
  PCHAT_EXPECT(h_json.find("\"avg_latency_ms\":95") != std::string::npos);
  const std::string rl_str = pchat_ios_reload_project_rules();
  PCHAT_EXPECT(!rl_str.empty());

  std::filesystem::remove_all(tmp_ws, ec);
  std::filesystem::remove(tmp_vault, ec);
  return pchat::test::finish("m83_m84");
}
