// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 59 + Milestone 60 test suite:
//   * M59: MSC3952 intentional m.mentions extraction + live wire injection on send & /reply,
//          MSC4391 m.room.bot_commands /sync & Sliding Sync ingestion + /bot-cmd + / autocomplete,
//          Matrix banned members audit (/bans) & /guest-access security state
//   * M60: Issue #51 live /nuance & /plan checklist commands feeding load_agent_context_overlay,
//          agent Markdown /transcript export (sandboxed to workspace), /retry across /model switch,
//          /doctor bot_commands_active_room, and Native C ABI pchat_ios_workspace_plan_json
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

export module pchat.test.m59_m60;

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

struct recorded_http_req {
  std::string method;
  std::string path;
  std::string body;
};

class mock_m59_m60_http_server {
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

  ~mock_m59_m60_http_server() { stop(); }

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
        std::string resp_body = R"({"event_id":"$m59_ok"})";
        if (path.find("/members?membership=ban") != std::string::npos) {
          resp_body = R"({
            "chunk": [
              {"type":"m.room.member","state_key":"@spam:evil.org","content":{"membership":"ban","displayname":"Spammer","reason":"Spam bot"}}
            ]
          })";
        } else if (path.find(":streamGenerateContent") != std::string::npos) {
          ctype = "text/event-stream";
          resp_body =
              "data: {\"candidates\":[{\"content\":{\"role\":\"model\",\"parts\":[{\"text\":\"Retry OK\"}]},\"finishReason\":\"STOP\"}],\"usageMetadata\":{\"promptTokenCount\":90,\"candidatesTokenCount\":30}}\n\n";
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

  // 1. M59 Unit test for MSC3952 extract_intentional_mentions.
  {
    const auto m = proto::matrix::extract_intentional_mentions(
        "Ping @alice:progressive.chat, email user@example.com, cc @bob:matrix.org. and @room! @alice:progressive.chat:");
    PCHAT_EXPECT(m.room);
    PCHAT_EXPECT(m.user_ids.size() == 2u);
    PCHAT_EXPECT(m.user_ids[0] == "@alice:progressive.chat");
    PCHAT_EXPECT(m.user_ids[1] == "@bob:matrix.org");
  }

  core::chat_store store;
  const core::room_id ops{"!ops:progressive.chat"};

  // 2. M59 /sync & Sliding Sync ingestion of MSC4391 bot_commands & banned members.
  {
    const std::string sync_json = R"({
      "next_batch": "s59_1",
      "rooms": {
        "join": {
          "!ops:progressive.chat": {
            "state": {
              "events": [
                {"type":"m.room.name","content":{"name":"Ops Channel"}},
                {"type":"m.room.member","state_key":"@alice:progressive.chat","content":{"membership":"join","displayname":"Alice"}},
                {"type":"m.room.member","state_key":"@troll:bad.org","content":{"membership":"ban","reason":"Flooding"}},
                {"type":"m.room.bot_commands","content":{"commands":[{"command":"deploy","description":"Deploy build to staging"}]}}
              ]
            },
            "timeline": {
              "events": [
                {"event_id":"$m1","type":"m.room.message","sender":"@alice:progressive.chat","origin_server_ts":1700000000000,"content":{"msgtype":"m.text","body":"Ready for release?"}}
              ]
            }
          }
        }
      }
    })";
    const auto out = proto::matrix::ingest_sync_response(
        store, core::account_id{"matrix-live"}, "@anton:progressive.chat", sync_json);
    PCHAT_EXPECT(out.ok);
    const auto *rs = store.find_room(ops.value);
    PCHAT_EXPECT(rs != nullptr);
    PCHAT_EXPECT(rs->banned_users.size() == 1u);
    PCHAT_EXPECT(rs->banned_users.at("@troll:bad.org") == "Flooding");
    PCHAT_EXPECT(rs->bot_commands.size() == 1u && rs->bot_commands[0].command == "deploy");
    store.active_room = ops;

    // Sliding Sync object-map MSC4391 bot_commands update.
    proto::matrix::sliding_sync_session ss;
    const std::string ss_json = R"({
      "pos": "ss59_1",
      "rooms": {
        "!ops:progressive.chat": {
          "name": "Ops Channel",
          "required_state": [
            {"type":"org.matrix.msc4391.bot_commands","content":{"commands":{"deploy":"Deploy staging","!rollout":"Canary rollout"}}}
          ],
          "timeline": []
        }
      }
    })";
    const auto sres = ss.ingest(store, core::account_id{"matrix-live"}, "@anton:progressive.chat",
                                ss_json);
    PCHAT_EXPECT(sres.ok);
    const auto *rs2 = store.find_room(ops.value);
    PCHAT_EXPECT(rs2 != nullptr && rs2->bot_commands.size() == 2u);
  }

  mock_m59_m60_http_server srv;
  PCHAT_EXPECT(srv.start(6));

  runtime::runtime_state rt;
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};
  rt.matrix.access_token = "tok-m59";
  rt.matrix.device_id = "PCHAT59";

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

  auto wait_agent_done = [&]() {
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
    return std::pair{saw_done, done_ev};
  };

  // 3. M59 Live Matrix send (m.mentions), /reply (m.mentions), /guest-access, /bans, /bot-cmd.
  {
    const auto rbc = runtime::handle_slash_command("/bot-cmd", ops, store, rt, worker);
    PCHAT_EXPECT(rbc.handled && rbc.message.find("deploy") != std::string::npos &&
                 rbc.message.find("!rollout") != std::string::npos);

    const auto bad_ga =
        runtime::handle_slash_command("/guest-access invalid", ops, store, rt, worker);
    PCHAT_EXPECT(bad_ga.handled && bad_ga.message.find("Invalid") != std::string::npos);

    // Live Matrix send with MSC3952 mentions (HTTP req 0)
    worker.enqueue(runtime::cmd_matrix_send{
        ops, "$loc59", "txn-m59", "Hey @alice:progressive.chat check @room now!", rt.matrix,
        rt.proxy, false, {}});
    const auto evs_send = wait_events(1);
    PCHAT_EXPECT(evs_send.size() == 1u);
    const auto *ms = std::get_if<runtime::ev_matrix_sent>(&evs_send[0]);
    PCHAT_EXPECT(ms != nullptr && ms->error.empty());

    // Live /reply with MSC3952 mentions (HTTP req 1)
    const auto rrep = runtime::handle_slash_command(
        "/reply $m1 Thanks @bob:progressive.chat!", ops, store, rt, worker);
    PCHAT_EXPECT(rrep.handled);
    const auto evs_rep = wait_events(1);
    PCHAT_EXPECT(evs_rep.size() == 1u);
    const auto *nr = std::get_if<runtime::ev_notice>(&evs_rep[0]);
    PCHAT_EXPECT(nr != nullptr && !nr->is_error);

    // Live /guest-access can_join (HTTP req 2)
    const auto rga =
        runtime::handle_slash_command("/guest-access can_join", ops, store, rt, worker);
    PCHAT_EXPECT(rga.handled);
    PCHAT_EXPECT(store.find_room(ops.value)->guest_access == "can_join");
    const auto evs_ga = wait_events(1);
    PCHAT_EXPECT(evs_ga.size() == 1u);
    const auto *nga = std::get_if<runtime::ev_notice>(&evs_ga[0]);
    PCHAT_EXPECT(nga != nullptr && !nga->is_error);

    // Live /bans (HTTP req 3)
    const auto rban = runtime::handle_slash_command("/bans", ops, store, rt, worker);
    PCHAT_EXPECT(rban.handled);
    const auto evs_ban = wait_events(1);
    PCHAT_EXPECT(evs_ban.size() == 1u);
    const auto *nban = std::get_if<runtime::ev_notice>(&evs_ban[0]);
    PCHAT_EXPECT(nban != nullptr && !nban->is_error &&
                 nban->text.find("@spam:evil.org(Spam bot)") != std::string::npos);
  }

  // 4. M60 Issue #51 /nuance, /plan, /transcript export, and /retry after /model switch.
  const auto tmp_ws = std::filesystem::temp_directory_path() / "pchat_m60_ws";
  {
    std::error_code ec;
    std::filesystem::remove_all(tmp_ws, ec);
    const auto sc = agent::workspace::scaffold_noninvasive_workspace(tmp_ws, "pchat-m60");
    PCHAT_EXPECT(sc.ok);
    rt.executor.set_workspace(tmp_ws);

    const auto rn_add = runtime::handle_slash_command(
        "/nuance add Always compile C++26 modules with Clang 23", ops, store, rt, worker);
    PCHAT_EXPECT(rn_add.handled && rn_add.message.find("total=1") != std::string::npos);
    const auto rn_ls = runtime::handle_slash_command("/nuance list", ops, store, rt, worker);
    PCHAT_EXPECT(rn_ls.handled && rn_ls.message.find("Clang 23") != std::string::npos);

    const auto rp_add = runtime::handle_slash_command(
        "/plan add Verify M60 transcript export", ops, store, rt, worker);
    PCHAT_EXPECT(rp_add.handled && rp_add.message.find("#3") != std::string::npos);
    const auto rp_done = runtime::handle_slash_command("/plan done 3", ops, store, rt, worker);
    PCHAT_EXPECT(rp_done.handled && rp_done.message.find("done") != std::string::npos);
    const auto rp_show = runtime::handle_slash_command("/plan show", ops, store, rt, worker);
    PCHAT_EXPECT(rp_show.handled && rp_show.message.find("1/3 done") != std::string::npos &&
                 rp_show.message.find("[x] #3 Verify M60 transcript export") != std::string::npos);

    // Context overlay automatically includes updated nuances.md and scope-plan.md.
    const std::string overlay = agent::workspace::load_agent_context_overlay(tmp_ws);
    PCHAT_EXPECT(overlay.find("Clang 23") != std::string::npos);
    PCHAT_EXPECT(overlay.find("[x] Verify M60 transcript export") != std::string::npos);

    // Add a rich agent timeline event and export Markdown transcript inside workspace sandbox.
    core::timeline_event aev;
    aev.id = core::event_id{"$ag60"};
    aev.room = ops;
    aev.sender = core::user_id{"agent:gemini-2.5-flash"};
    aev.sender_display_name = "Agent";
    aev.kind = core::message_kind::agent_response;
    aev.body = "Verified pure C++26 build.";
    core::agent_turn_meta meta;
    meta.model_id = "gemini-2.5-flash";
    meta.thinking_text = "Inspecting workspace layout.";
    meta.thinking_ms = 42;
    meta.tool_calls.push_back({"c1", "read_file", "main.cc", "40 lines", 5, true});
    aev.agent_meta = std::move(meta);
    store.append_event(std::move(aev));

    const auto rtr_prev = runtime::handle_slash_command("/transcript", ops, store, rt, worker);
    PCHAT_EXPECT(rtr_prev.handled && rtr_prev.message.find("Agent transcript") != std::string::npos);
    const auto rtr_esc =
        runtime::handle_slash_command("/transcript export ../escape.md", ops, store, rt, worker);
    PCHAT_EXPECT(rtr_esc.handled && rtr_esc.message.find("escapes") != std::string::npos);
    const auto rtr_exp = runtime::handle_slash_command(
        "/transcript export junk/session.md", ops, store, rt, worker);
    PCHAT_EXPECT(rtr_exp.handled && rtr_exp.message.find("Exported agent transcript") != std::string::npos);
    {
      std::ifstream ifs(tmp_ws / "junk" / "session.md", std::ios::binary);
      PCHAT_EXPECT(ifs.good());
      const std::string content((std::istreambuf_iterator<char>(ifs)),
                                std::istreambuf_iterator<char>());
      PCHAT_EXPECT(content.find("# Agent Transcript:") != std::string::npos);
      PCHAT_EXPECT(content.find("<details><summary>Thinking (42 ms)</summary>") != std::string::npos);
      PCHAT_EXPECT(content.find("`read_file` (OK)") != std::string::npos);
      PCHAT_EXPECT(content.find("Verified pure C++26 build.") != std::string::npos);
    }

    // Live /template run (HTTP req 4) -> /model switch -> /retry (HTTP req 5).
    (void)runtime::handle_slash_command(
        "/provider gemini " + srv.base_url() + " key-m60 gemini-2.5-flash", ops, store, rt, worker);
    (void)runtime::handle_slash_command("/template save audit Audit {{input}}", ops, store, rt,
                                        worker);
    const auto r1 =
        runtime::handle_slash_command("/template run audit main.cc", ops, store, rt, worker);
    PCHAT_EXPECT(r1.handled && rt.last_agent_prompt == "Audit main.cc");
    const auto [ok1, dn1] = wait_agent_done();
    PCHAT_EXPECT(ok1 && dn1.error.empty());

    (void)runtime::handle_slash_command("/model gemini-2.5-pro", ops, store, rt, worker);
    const auto r2 = runtime::handle_slash_command("/retry", ops, store, rt, worker);
    PCHAT_EXPECT(r2.handled && r2.message.find("gemini-2.5-pro") != std::string::npos);
    const auto [ok2, dn2] = wait_agent_done();
    PCHAT_EXPECT(ok2 && dn2.error.empty());

    const auto doc = rt.run_doctor_diagnostics(store, nullptr);
    PCHAT_EXPECT(doc.find("\"bot_commands_active_room\":2") != std::string::npos);

    std::filesystem::remove_all(tmp_ws, ec);
  }

  worker.stop();
  srv.stop();

  // 5. Inspect all 6 captured wire HTTP requests.
  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 6u);
  PCHAT_EXPECT(reqs[0].method == "PUT" &&
               reqs[0].path == "/_matrix/client/v3/rooms/%21ops%3Aprogressive.chat/send/m.room.message/txn-m59");
  PCHAT_EXPECT(reqs[0].body.find("\"m.mentions\"") != std::string::npos);
  PCHAT_EXPECT(reqs[0].body.find("\"@alice:progressive.chat\"") != std::string::npos);
  PCHAT_EXPECT(reqs[0].body.find("\"room\":true") != std::string::npos);

  PCHAT_EXPECT(reqs[1].method == "PUT" &&
               reqs[1].path.find("/_matrix/client/v3/rooms/%21ops%3Aprogressive.chat/send/m.room.message/rep-") == 0);
  PCHAT_EXPECT(reqs[1].body.find("\"@bob:progressive.chat\"") != std::string::npos);
  PCHAT_EXPECT(reqs[1].body.find("\"@alice:progressive.chat\"") != std::string::npos);

  PCHAT_EXPECT(reqs[2].method == "PUT" &&
               reqs[2].path == "/_matrix/client/v3/rooms/%21ops%3Aprogressive.chat/state/m.room.guest_access/");
  PCHAT_EXPECT(reqs[2].body.find("\"guest_access\":\"can_join\"") != std::string::npos);

  PCHAT_EXPECT(reqs[3].method == "GET" &&
               reqs[3].path == "/_matrix/client/v3/rooms/%21ops%3Aprogressive.chat/members?membership=ban");

  PCHAT_EXPECT(reqs[4].method == "POST" &&
               reqs[4].path == "/v1beta/models/gemini-2.5-flash:streamGenerateContent?alt=sse");
  PCHAT_EXPECT(reqs[4].body.find("Audit main.cc") != std::string::npos);

  PCHAT_EXPECT(reqs[5].method == "POST" &&
               reqs[5].path == "/v1beta/models/gemini-2.5-pro:streamGenerateContent?alt=sse");
  PCHAT_EXPECT(reqs[5].body.find("Audit main.cc") != std::string::npos);
  PCHAT_EXPECT(reqs[5].body.find("Clang 23") != std::string::npos);

  // 6. Autocomplete (built-in commands + dynamic MSC4391 bot commands) & C ABI pchat_ios_workspace_plan_json.
  {
    auto has_cmd = [&](std::string_view prefix, std::string_view expected) {
      const auto ac = core::autocomplete::complete_composer_input(prefix, store, &ops);
      for (const auto &it : ac.items)
        if (it.insert_text == expected)
          return true;
      return false;
    };
    PCHAT_EXPECT(has_cmd("/bot", "/bot-cmd"));
    PCHAT_EXPECT(has_cmd("/ban", "/bans"));
    PCHAT_EXPECT(has_cmd("/gue", "/guest-access"));
    PCHAT_EXPECT(has_cmd("/nua", "/nuance"));
    PCHAT_EXPECT(has_cmd("/pla", "/plan"));
    PCHAT_EXPECT(has_cmd("/tra", "/transcript"));
    PCHAT_EXPECT(has_cmd("/ret", "/retry"));
    PCHAT_EXPECT(has_cmd("/dep", "/deploy"));
    PCHAT_EXPECT(has_cmd("/rol", "!rollout"));

    pchat_ios_engine_init();
    const std::string wp_json = pchat_ios_workspace_plan_json();
    PCHAT_EXPECT(wp_json.find("\"actions\":") != std::string::npos);
    PCHAT_EXPECT(wp_json.find("\"nuances\":") != std::string::npos);
    PCHAT_EXPECT(wp_json.find("\"plan_total\":") != std::string::npos);
    PCHAT_EXPECT(wp_json.find("\"bot_commands\":") != std::string::npos);
  }

  return pchat::test::finish("m59_m60");
}
