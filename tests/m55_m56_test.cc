// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 55 + Milestone 56 test suite:
//   * M55: Matrix User Directory Search (/users), Profile Lookup (/whois),
//          MSC2403 Room Knock /sync ingestion + /knocks + /approve-knock + /deny-knock,
//          and Matrix Push Rules server sync (/notify sync push|pull)
//   * M56: Custom Agent System Prompt (/system + Vault v4 + live Gemini systemInstruction),
//          Cost Budget Guardrail (/budget + can_dispatch_agent_prompt blocking),
//          /context-stats, Native C ABI pchat_ios_budget_status, and autocomplete coverage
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

export module pchat.test.m55_m56;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.store.vault;
import pchat.net.proxy;
import pchat.net.http;
import pchat.proto.matrix;
import pchat.proto.matrix.client;
import pchat.agent.harness;
import pchat.agent.wire;
import pchat.agent.client;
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

struct recorded_http_req {
  std::string method;
  std::string path;
  std::string body;
};

class mock_m55_m56_http_server {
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

  ~mock_m55_m56_http_server() { stop(); }

  [[nodiscard]] std::string base_url() const {
    return "http://127.0.0.1:" + std::to_string(port_);
  }

  [[nodiscard]] std::vector<recorded_http_req> requests() const {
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
  std::vector<recorded_http_req> requests_;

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
              auto first = val.find_first_not_of(" \t");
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
        if (path == "/_matrix/client/v3/user_directory/search") {
          resp_body = R"({
            "limited": false,
            "results": [
              {"user_id":"@alice:progressive.chat","display_name":"Alice Dev","avatar_url":"mxc://progressive.chat/av1"}
            ]
          })";
        } else if (path.find("/_matrix/client/v3/profile/") == 0) {
          resp_body = R"({"displayname":"Alice Dev","avatar_url":"mxc://progressive.chat/av1"})";
        } else if (path == "/_matrix/client/v3/pushrules/" && method == "GET") {
          resp_body = R"({
            "global": {
              "override": [{"rule_id":".m.rule.master","enabled":false,"actions":[]}],
              "content": [
                {"rule_id":".m.rule.contains_user_name","pattern":"anton","enabled":true},
                {"rule_id":"urgent","pattern":"urgent","enabled":true}
              ]
            }
          })";
        } else if (path.find(":streamGenerateContent") != std::string::npos) {
          ctype = "text/event-stream";
          resp_body =
              "data: {\"candidates\":[{\"content\":{\"role\":\"model\",\"parts\":[{\"text\":\"Done\"}]},\"finishReason\":\"STOP\"}],\"usageMetadata\":{\"promptTokenCount\":1000000,\"candidatesTokenCount\":200000}}\n\n";
        }

        const std::string wire =
            "HTTP/1.1 200 OK\r\nContent-Type: " + ctype +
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

  core::chat_store store;
  const core::room_id hq{"!hq:progressive.chat"};

  // 1. M55 Ingest /sync with MSC2403 room knocks + joined member + presence.
  {
    const std::string sync_json = R"({
      "next_batch": "s55_1",
      "presence": {
        "events": [
          {"type":"m.presence","sender":"@alice:progressive.chat","content":{"presence":"online","currently_active":true}}
        ]
      },
      "rooms": {
        "join": {
          "!hq:progressive.chat": {
            "state": {
              "events": [
                {"type":"m.room.name","content":{"name":"Progressive HQ"}},
                {"type":"m.room.member","state_key":"@alice:progressive.chat","content":{"membership":"join","displayname":"Alice Dev"}},
                {"type":"m.room.member","state_key":"@carol:progressive.chat","content":{"membership":"knock","reason":"Please let me in"}},
                {"type":"m.room.member","state_key":"@dave:progressive.chat","content":{"membership":"knock","reason":"Guest"}}
              ]
            },
            "timeline": {"events": []}
          }
        }
      }
    })";
    const auto out = proto::matrix::ingest_sync_response(
        store, core::account_id{"matrix-live"}, "@anton:progressive.chat", sync_json);
    PCHAT_EXPECT(out.ok);
    const auto *rs = store.find_room(hq.value);
    PCHAT_EXPECT(rs != nullptr);
    PCHAT_EXPECT(rs->pending_knocks.size() == 2u);
    PCHAT_EXPECT(store.shared_rooms_with("@alice:progressive.chat").size() == 1u);
    store.active_room = hq;
  }

  mock_m55_m56_http_server srv;
  PCHAT_EXPECT(srv.start(8));

  runtime::runtime_state rt;
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};
  rt.matrix.access_token = "tok-m55";
  rt.matrix.device_id = "PCHAT55";

  runtime::live_worker worker;

  auto wait_events = [&](std::size_t min_count) {
    std::vector<runtime::worker_event> collected;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (collected.size() < min_count && std::chrono::steady_clock::now() < deadline) {
      auto batch = worker.drain_events();
      for (auto &e : batch)
        collected.push_back(std::move(e));
      if (collected.size() < min_count)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return collected;
  };

  // 2. M55 /users alice & /whois @alice:progressive.chat
  {
    const auto ru = runtime::handle_slash_command("/users alice", hq, store, rt, worker);
    PCHAT_EXPECT(ru.handled);
    const auto evs_u = wait_events(1);
    PCHAT_EXPECT(evs_u.size() == 1u);
    const auto *nu = std::get_if<runtime::ev_notice>(&evs_u[0]);
    PCHAT_EXPECT(nu != nullptr && !nu->is_error);
    PCHAT_EXPECT(nu->text.find("@alice:progressive.chat(Alice Dev)") != std::string::npos);

    const auto rw =
        runtime::handle_slash_command("/whois @alice:progressive.chat", hq, store, rt, worker);
    PCHAT_EXPECT(rw.handled);
    const auto evs_w = wait_events(1);
    PCHAT_EXPECT(evs_w.size() == 1u);
    const auto *nw = std::get_if<runtime::ev_notice>(&evs_w[0]);
    PCHAT_EXPECT(nw != nullptr && !nw->is_error);
    PCHAT_EXPECT(nw->text.find("Alice Dev") != std::string::npos);
    PCHAT_EXPECT(nw->text.find("mxc://progressive.chat/av1") != std::string::npos);
    PCHAT_EXPECT(nw->text.find("shared_rooms=1") != std::string::npos);
    PCHAT_EXPECT(nw->text.find("presence=online") != std::string::npos);
  }

  // 3. M55 /knocks, /approve-knock & /deny-knock
  {
    const auto rk = runtime::handle_slash_command("/knocks", hq, store, rt, worker);
    PCHAT_EXPECT(rk.handled);
    PCHAT_EXPECT(rk.message.find("@carol:progressive.chat") != std::string::npos);
    PCHAT_EXPECT(rk.message.find("@dave:progressive.chat") != std::string::npos);

    const auto ra =
        runtime::handle_slash_command("/approve-knock @carol:progressive.chat", hq, store, rt, worker);
    PCHAT_EXPECT(ra.handled);
    const auto evs_a = wait_events(1);
    PCHAT_EXPECT(evs_a.size() == 1u);
    const auto *na = std::get_if<runtime::ev_notice>(&evs_a[0]);
    PCHAT_EXPECT(na != nullptr && !na->is_error &&
                 na->text.find("Invited @carol:progressive.chat") != std::string::npos);

    const auto rd = runtime::handle_slash_command("/deny-knock @dave:progressive.chat No thanks",
                                                  hq, store, rt, worker);
    PCHAT_EXPECT(rd.handled);
    const auto evs_d = wait_events(1);
    PCHAT_EXPECT(evs_d.size() == 1u);
    const auto *nd = std::get_if<runtime::ev_notice>(&evs_d[0]);
    PCHAT_EXPECT(nd != nullptr && !nd->is_error &&
                 nd->text.find("Kicked @dave:progressive.chat") != std::string::npos);
    PCHAT_EXPECT(store.find_room(hq.value)->pending_knocks.empty());
  }

  // 4. M55 Matrix Push Rules Server Sync (/notify sync push & pull)
  {
    (void)runtime::handle_slash_command("/notify dnd on", hq, store, rt, worker);
    (void)runtime::handle_slash_command("/notify keyword add deploy", hq, store, rt, worker);
    const auto rpush = runtime::handle_slash_command("/notify sync push", hq, store, rt, worker);
    PCHAT_EXPECT(rpush.handled);
    const auto evs_p = wait_events(1);
    PCHAT_EXPECT(evs_p.size() == 1u);
    const auto *np = std::get_if<runtime::ev_notice>(&evs_p[0]);
    PCHAT_EXPECT(np != nullptr && !np->is_error);
    PCHAT_EXPECT(np->text.find("DND=ON") != std::string::npos);
    PCHAT_EXPECT(np->text.find("keywords=1") != std::string::npos);

    const auto rpull = runtime::handle_slash_command("/notify sync pull", hq, store, rt, worker);
    PCHAT_EXPECT(rpull.handled);
    const auto evs_g = wait_events(1);
    PCHAT_EXPECT(evs_g.size() == 1u);
    const auto *ng = std::get_if<runtime::ev_notice>(&evs_g[0]);
    PCHAT_EXPECT(ng != nullptr && !ng->is_error && ng->synced_push_rules.has_value());
    PCHAT_EXPECT(ng->synced_push_rules->ok);
    PCHAT_EXPECT(!ng->synced_push_rules->dnd_master);
    PCHAT_EXPECT(ng->synced_push_rules->keywords.size() == 1u);
    PCHAT_EXPECT(ng->synced_push_rules->keywords[0] == "urgent");
    rt.notifications.set_dnd(ng->synced_push_rules->dnd_master);
    for (const auto &kw : ng->synced_push_rules->keywords)
      rt.notifications.add_keyword(kw);
    PCHAT_EXPECT(!rt.notifications.dnd());
    PCHAT_EXPECT(rt.notifications.keywords().size() == 2u);
  }

  // 5. M56 Custom System Prompt (/system), Live Gemini Prompt Injection, /budget Guardrail,
  //    /context-stats & Vault v4 persistence.
  {
    const auto rs = runtime::handle_slash_command("/system Be ultra concise in pure C++26", hq,
                                                  store, rt, worker);
    PCHAT_EXPECT(rs.handled);
    PCHAT_EXPECT(rt.custom_system_prompt == "Be ultra concise in pure C++26");

    (void)runtime::handle_slash_command(
        "/provider gemini " + srv.base_url() + " key-m56 gemini-2.5-pro", hq, store, rt, worker);
    const auto rb1 = runtime::handle_slash_command("/budget 2.00", hq, store, rt, worker);
    PCHAT_EXPECT(rb1.handled);
    PCHAT_EXPECT(rb1.message.find("OK") != std::string::npos);

    std::string block_err;
    PCHAT_EXPECT(rt.can_dispatch_agent_prompt(block_err));

    std::vector<agent::wire::chat_turn> turns = {{"user", "Status?", {}, {}}};
    worker.enqueue(runtime::cmd_agent_prompt{hq, "$g56", rt.provider, rt.agent_cfg,
                                             std::move(turns), rt.proxy, {}, false, false, {}, {},
                                             {}, rt.custom_system_prompt});
    bool saw_done = false;
    runtime::ev_agent_done done_ev{};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!saw_done && std::chrono::steady_clock::now() < deadline) {
      for (const auto &ev : worker.drain_events()) {
        if (const auto *dn = std::get_if<runtime::ev_agent_done>(&ev)) {
          done_ev = *dn;
          saw_done = true;
        }
      }
      if (!saw_done)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    PCHAT_EXPECT(saw_done && done_ev.error.empty());
    rt.usage.record(done_ev.input_tokens, done_ev.output_tokens, done_ev.cached_tokens);

    // Cost for 1M in ($1.25) + 200k out ($2.00) = $3.25 >= $2.00 cap -> guardrail blocks next call!
    PCHAT_EXPECT(rt.usage.budget_exceeded(rt.provider.model_id));
    PCHAT_EXPECT(!rt.can_dispatch_agent_prompt(block_err));
    PCHAT_EXPECT(block_err.find("EXCEEDED") != std::string::npos);

    const auto rcs = runtime::handle_slash_command("/context-stats", hq, store, rt, worker);
    PCHAT_EXPECT(rcs.handled);
    PCHAT_EXPECT(rcs.message.find("ContextStats") != std::string::npos);
    PCHAT_EXPECT(rcs.message.find("EXCEEDED") != std::string::npos);

    // Vault v4 persistence roundtrip for custom_system_prompt + budget_cap_usd.
    const auto tmp_vault = std::filesystem::temp_directory_path() / "pchat_m56_vault.pcv1";
    const auto snap = rt.capture_snapshot(nullptr, &store);
    PCHAT_EXPECT(store::save_encrypted_vault_file(tmp_vault, snap, "m56-pass"));
    const auto loaded = store::load_encrypted_vault_file(tmp_vault, "m56-pass");
    PCHAT_EXPECT(loaded.has_value());
    runtime::runtime_state rt2;
    rt2.apply_snapshot(*loaded, nullptr, nullptr);
    PCHAT_EXPECT(rt2.custom_system_prompt == "Be ultra concise in pure C++26");
    PCHAT_EXPECT(rt2.usage.budget_cap_usd == 2.0);
    PCHAT_EXPECT(rt2.usage.budget_exceeded(rt2.provider.model_id));
    std::error_code ec;
    std::filesystem::remove(tmp_vault, ec);

    const auto doc = rt.run_doctor_diagnostics(store, nullptr);
    PCHAT_EXPECT(doc.find("\"budget_exceeded\":true") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"custom_system_prompt_len\":30") != std::string::npos);

    (void)runtime::handle_slash_command("/budget off", hq, store, rt, worker);
    PCHAT_EXPECT(!rt.usage.budget_exceeded(rt.provider.model_id));
    (void)runtime::handle_slash_command("/system clear", hq, store, rt, worker);
    PCHAT_EXPECT(rt.custom_system_prompt.empty());
  }

  worker.stop();
  srv.stop();

  // 6. Inspect all 8 captured wire HTTP requests.
  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 8u);
  PCHAT_EXPECT(reqs[0].method == "POST" && reqs[0].path == "/_matrix/client/v3/user_directory/search");
  PCHAT_EXPECT(reqs[0].body.find("\"search_term\":\"alice\"") != std::string::npos);
  PCHAT_EXPECT(reqs[1].method == "GET" &&
               reqs[1].path == "/_matrix/client/v3/profile/%40alice%3Aprogressive.chat");
  PCHAT_EXPECT(reqs[2].method == "POST" &&
               reqs[2].path == "/_matrix/client/v3/rooms/%21hq%3Aprogressive.chat/invite");
  PCHAT_EXPECT(reqs[3].method == "POST" &&
               reqs[3].path == "/_matrix/client/v3/rooms/%21hq%3Aprogressive.chat/kick");
  PCHAT_EXPECT(reqs[4].method == "PUT" &&
               reqs[4].path == "/_matrix/client/v3/pushrules/global/override/.m.rule.master/enabled");
  PCHAT_EXPECT(reqs[4].body.find("\"enabled\":true") != std::string::npos);
  PCHAT_EXPECT(reqs[5].method == "PUT" &&
               reqs[5].path == "/_matrix/client/v3/pushrules/global/content/deploy");
  PCHAT_EXPECT(reqs[6].method == "GET" && reqs[6].path == "/_matrix/client/v3/pushrules/");
  PCHAT_EXPECT(reqs[7].method == "POST" &&
               reqs[7].path == "/v1beta/models/gemini-2.5-pro:streamGenerateContent?alt=sse");
  PCHAT_EXPECT(reqs[7].body.find("Be ultra concise in pure C++26") != std::string::npos);

  // 7. Autocomplete & Native C ABI pchat_ios_budget_status.
  {
    const auto ac_u = core::autocomplete::complete_composer_input("/use", store, &hq);
    PCHAT_EXPECT(!ac_u.items.empty() && ac_u.items[0].insert_text == "/users");
    const auto ac_w = core::autocomplete::complete_composer_input("/who", store, &hq);
    PCHAT_EXPECT(!ac_w.items.empty() && ac_w.items[0].insert_text == "/whois");
    const auto ac_k = core::autocomplete::complete_composer_input("/kno", store, &hq);
    bool has_knocks = false;
    for (const auto &it : ac_k.items)
      if (it.insert_text == "/knocks")
        has_knocks = true;
    PCHAT_EXPECT(has_knocks);
    const auto ac_s = core::autocomplete::complete_composer_input("/sys", store, &hq);
    PCHAT_EXPECT(!ac_s.items.empty() && ac_s.items[0].insert_text == "/system");
    const auto ac_b = core::autocomplete::complete_composer_input("/bud", store, &hq);
    PCHAT_EXPECT(!ac_b.items.empty() && ac_b.items[0].insert_text == "/budget");
    const auto ac_c = core::autocomplete::complete_composer_input("/context-s", store, &hq);
    PCHAT_EXPECT(!ac_c.items.empty() && ac_c.items[0].insert_text == "/context-stats");

    pchat_ios_engine_init();
    pchat_ios_submit_input("/budget 5.00");
    const std::string bs = pchat_ios_budget_status();
    PCHAT_EXPECT(bs.find("5.0000") != std::string::npos);
    PCHAT_EXPECT(bs.find("OK") != std::string::npos);
  }

  return pchat::test::finish("m55_m56");
}
