// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 57 + Milestone 58 test suite:
//   * M57: Matrix room security state (m.room.join_rules, m.room.history_visibility,
//          m.room.guest_access /sync + Sliding Sync ingestion, PUT /state/ builders,
//          /join-rule, /history-vis, /room-info), MSC2545 Stickers (/sticker),
//          and MSC3488 Location sharing (/location)
//   * M58: Issue #51 Project Actions (agent-base/actions/ discovery + /action list|run),
//          reusable Agent Prompt Templates with {{input}} substitution (/template + Vault v4),
//          live Gemini SSE dispatch, /doctor reporting, autocomplete, and Native C ABI
//          pchat_ios_room_info_json & pchat_ios_templates_json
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

export module pchat.test.m57_m58;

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

class mock_m57_m58_http_server {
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

  ~mock_m57_m58_http_server() { stop(); }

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
        std::string resp_body = R"({"event_id":"$st1"})";
        if (path.find(":streamGenerateContent") != std::string::npos) {
          ctype = "text/event-stream";
          resp_body =
              "data: {\"candidates\":[{\"content\":{\"role\":\"model\",\"parts\":[{\"text\":\"Action complete\"}]},\"finishReason\":\"STOP\"}],\"usageMetadata\":{\"promptTokenCount\":120,\"candidatesTokenCount\":40}}\n\n";
        } else if (path.find("/send/m.sticker/") != std::string::npos) {
          resp_body = R"({"event_id":"$stk1"})";
        } else if (path.find("/send/m.room.message/") != std::string::npos) {
          resp_body = R"({"event_id":"$loc1"})";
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
  const core::room_id sec{"!sec:progressive.chat"};

  // 1. M57 /sync & MSC4186 Sliding Sync ingestion of Matrix room security state.
  {
    const std::string sync_json = R"({
      "next_batch": "s57_1",
      "rooms": {
        "join": {
          "!sec:progressive.chat": {
            "state": {
              "events": [
                {"type":"m.room.name","content":{"name":"Security Ops"}},
                {"type":"m.room.encryption","content":{"algorithm":"m.megolm.v1.aes-sha2"}},
                {"type":"m.room.join_rules","content":{"join_rule":"knock"}},
                {"type":"m.room.history_visibility","content":{"history_visibility":"joined"}},
                {"type":"m.room.guest_access","content":{"guest_access":"forbidden"}},
                {"type":"m.room.member","state_key":"@alice:progressive.chat","content":{"membership":"join","displayname":"Alice"}}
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
    const auto *rs = store.find_room(sec.value);
    PCHAT_EXPECT(rs != nullptr);
    PCHAT_EXPECT(rs->join_rule == "knock");
    PCHAT_EXPECT(rs->history_visibility == "joined");
    PCHAT_EXPECT(rs->guest_access == "forbidden");
    PCHAT_EXPECT(rs->encryption != core::encryption_state::none);
    store.active_room = sec;

    // Also verify Sliding Sync required_state ingestion updates room security fields.
    proto::matrix::sliding_sync_session ss;
    const std::string ss_json = R"({
      "pos": "ss57_1",
      "rooms": {
        "!sec:progressive.chat": {
          "name": "Security Ops",
          "required_state": [
            {"type":"m.room.join_rules","content":{"join_rule":"restricted"}},
            {"type":"m.room.guest_access","content":{"guest_access":"can_join"}}
          ],
          "timeline": []
        }
      }
    })";
    const auto sres = ss.ingest(store, core::account_id{"matrix-live"}, "@anton:progressive.chat",
                                ss_json);
    PCHAT_EXPECT(sres.ok);
    PCHAT_EXPECT(rs->join_rule == "restricted");
    PCHAT_EXPECT(rs->guest_access == "can_join");
  }

  mock_m57_m58_http_server srv;
  PCHAT_EXPECT(srv.start(7));

  runtime::runtime_state rt;
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};
  rt.matrix.access_token = "tok-m57";
  rt.matrix.device_id = "PCHAT57";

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

  // 2. M57 /room-info, /join-rule, /history-vis, set_guest_access, /sticker, /location.
  {
    const auto ri = runtime::handle_slash_command("/room-info", sec, store, rt, worker);
    PCHAT_EXPECT(ri.handled);
    PCHAT_EXPECT(ri.message.find("join_rule=restricted") != std::string::npos);
    PCHAT_EXPECT(ri.message.find("history=joined") != std::string::npos);
    PCHAT_EXPECT(ri.message.find("guest=can_join") != std::string::npos);
    PCHAT_EXPECT(ri.message.find("enc=E2EE") != std::string::npos);

    // Reject invalid join_rule & out-of-range coordinates cleanly without network I/O.
    const auto bad_jr = runtime::handle_slash_command("/join-rule bogus", sec, store, rt, worker);
    PCHAT_EXPECT(bad_jr.handled && bad_jr.message.find("Invalid") != std::string::npos);
    const auto bad_loc =
        runtime::handle_slash_command("/location 95.0 13.4 Invalid", sec, store, rt, worker);
    PCHAT_EXPECT(bad_loc.handled && bad_loc.message.find("Invalid") != std::string::npos);

    // Live /join-rule public (HTTP req 0)
    const auto rjr = runtime::handle_slash_command("/join-rule public", sec, store, rt, worker);
    PCHAT_EXPECT(rjr.handled);
    PCHAT_EXPECT(store.find_room(sec.value)->join_rule == "public");
    const auto evs_jr = wait_events(1);
    PCHAT_EXPECT(evs_jr.size() == 1u);
    const auto *njr = std::get_if<runtime::ev_notice>(&evs_jr[0]);
    PCHAT_EXPECT(njr != nullptr && !njr->is_error &&
                 njr->text.find("m.room.join_rules") != std::string::npos);

    // Live /history-vis shared (HTTP req 1)
    const auto rhv = runtime::handle_slash_command("/history-vis shared", sec, store, rt, worker);
    PCHAT_EXPECT(rhv.handled);
    PCHAT_EXPECT(store.find_room(sec.value)->history_visibility == "shared");
    const auto evs_hv = wait_events(1);
    PCHAT_EXPECT(evs_hv.size() == 1u);
    const auto *nhv = std::get_if<runtime::ev_notice>(&evs_hv[0]);
    PCHAT_EXPECT(nhv != nullptr && !nhv->is_error &&
                 nhv->text.find("m.room.history_visibility") != std::string::npos);

    // Live set_guest_access forbidden (HTTP req 2)
    worker.enqueue(runtime::cmd_matrix_room_op{sec, runtime::matrix_room_op_kind::set_guest_access,
                                               rt.matrix, "forbidden", {}, false, rt.proxy});
    const auto evs_ga = wait_events(1);
    PCHAT_EXPECT(evs_ga.size() == 1u);
    const auto *nga = std::get_if<runtime::ev_notice>(&evs_ga[0]);
    PCHAT_EXPECT(nga != nullptr && !nga->is_error &&
                 nga->text.find("m.room.guest_access") != std::string::npos);

    // Live MSC2545 /sticker via registered shortcode (HTTP req 3)
    (void)runtime::handle_slash_command("/emoji add rocket mxc://progressive.chat/stk1", sec, store,
                                        rt, worker);
    const auto rstk =
        runtime::handle_slash_command("/sticker rocket Launch!", sec, store, rt, worker);
    PCHAT_EXPECT(rstk.handled);
    const auto evs_stk = wait_events(1);
    PCHAT_EXPECT(evs_stk.size() == 1u);
    const auto *nstk = std::get_if<runtime::ev_notice>(&evs_stk[0]);
    PCHAT_EXPECT(nstk != nullptr && !nstk->is_error &&
                 nstk->text.find("$stk1") != std::string::npos);

    // Live MSC3488 /location with label (HTTP req 4)
    const auto rloc =
        runtime::handle_slash_command("/location 52.52 13.405 Berlin HQ", sec, store, rt, worker);
    PCHAT_EXPECT(rloc.handled);
    const auto evs_loc = wait_events(1);
    PCHAT_EXPECT(evs_loc.size() == 1u);
    const auto *nloc = std::get_if<runtime::ev_notice>(&evs_loc[0]);
    PCHAT_EXPECT(nloc != nullptr && !nloc->is_error &&
                 nloc->text.find("geo:52.520000,13.405000") != std::string::npos &&
                 nloc->text.find("$loc1") != std::string::npos);

    const auto *tl = store.timeline_of(sec.value);
    PCHAT_EXPECT(tl != nullptr && tl->size() == 2u);
    PCHAT_EXPECT((*tl)[0].kind == core::message_kind::media && (*tl)[0].attachment.has_value() &&
                 (*tl)[0].attachment->mxc_url == "mxc://progressive.chat/stk1");
    PCHAT_EXPECT((*tl)[1].kind == core::message_kind::location &&
                 (*tl)[1].body.find("Berlin HQ") != std::string::npos);
  }

  // 3. M58 Issue #51 Project Actions (/action) & Reusable Prompt Templates (/template + Vault v4).
  const auto tmp_ws = std::filesystem::temp_directory_path() / "pchat_m58_ws";
  const auto tmp_vault = std::filesystem::temp_directory_path() / "pchat_m58_vault.pcv1";
  {
    std::error_code ec;
    std::filesystem::remove_all(tmp_ws, ec);
    const auto sc = agent::workspace::scaffold_noninvasive_workspace(tmp_ws, "pchat-m58");
    PCHAT_EXPECT(sc.ok);
    {
      std::ofstream ofs(sc.envelope.actions_dir / "release-check.md", std::ios::binary);
      ofs << "# Release Verification\nRun all CTest suites and verify SPDX headers.\n";
    }
    rt.executor.set_workspace(tmp_ws);

    const auto ral = runtime::handle_slash_command("/action list", sec, store, rt, worker);
    PCHAT_EXPECT(ral.handled);
    PCHAT_EXPECT(ral.message.find("build-and-test") != std::string::npos);
    PCHAT_EXPECT(ral.message.find("release-check(Release Verification)") != std::string::npos);

    // Offline /action run loads action runbook directly.
    const auto rao =
        runtime::handle_slash_command("/action run release-check", sec, store, rt, worker);
    PCHAT_EXPECT(rao.handled);
    PCHAT_EXPECT(rao.message.find("Run all CTest suites") != std::string::npos);

    // Prompt templates save, render with {{input}}, and fallback append without placeholder.
    const auto rts1 = runtime::handle_slash_command(
        "/template save review Review this diff: {{input}}", sec, store, rt, worker);
    PCHAT_EXPECT(rts1.handled);
    const auto rts2 = runtime::handle_slash_command("/template save explain Explain concisely", sec,
                                                    store, rt, worker);
    PCHAT_EXPECT(rts2.handled);
    PCHAT_EXPECT(rt.templates.size() == 2u);

    const auto rtr_off =
        runtime::handle_slash_command("/template run review main.cc", sec, store, rt, worker);
    PCHAT_EXPECT(rtr_off.handled);
    PCHAT_EXPECT(rtr_off.message.find("Review this diff: main.cc") != std::string::npos);
    const auto rtr_app =
        runtime::handle_slash_command("/template run explain worker.cc", sec, store, rt, worker);
    PCHAT_EXPECT(rtr_app.handled);
    PCHAT_EXPECT(rtr_app.message.find("Explain concisely\nworker.cc") != std::string::npos);

    // Live Gemini SSE dispatch via /template run (HTTP req 5) and /action run (HTTP req 6).
    (void)runtime::handle_slash_command(
        "/provider gemini " + srv.base_url() + " key-m58 gemini-2.5-flash", sec, store, rt, worker);

    const auto rtr_live =
        runtime::handle_slash_command("/template run review main.cc", sec, store, rt, worker);
    PCHAT_EXPECT(rtr_live.handled && rtr_live.message.find("Dispatched") != std::string::npos);
    const auto [ok_tpl, dn_tpl] = wait_agent_done();
    PCHAT_EXPECT(ok_tpl && dn_tpl.error.empty());

    const auto rar_live = runtime::handle_slash_command(
        "/action run release-check v0.58", sec, store, rt, worker);
    PCHAT_EXPECT(rar_live.handled && rar_live.message.find("Dispatched") != std::string::npos);
    const auto [ok_act, dn_act] = wait_agent_done();
    PCHAT_EXPECT(ok_act && dn_act.error.empty());

    // Vault v4 persistence roundtrip for prompt_templates_json.
    const auto snap = rt.capture_snapshot(nullptr, &store);
    PCHAT_EXPECT(store::save_encrypted_vault_file(tmp_vault, snap, "m58-pass"));
    const auto loaded = store::load_encrypted_vault_file(tmp_vault, "m58-pass");
    PCHAT_EXPECT(loaded.has_value());
    runtime::runtime_state rt2;
    rt2.apply_snapshot(*loaded, nullptr, nullptr);
    PCHAT_EXPECT(rt2.templates.size() == 2u);
    const auto rendered_restored = rt2.templates.render("review", "vault.cc");
    PCHAT_EXPECT(rendered_restored.has_value() && *rendered_restored == "Review this diff: vault.cc");

    const auto doc = rt.run_doctor_diagnostics(store, nullptr);
    PCHAT_EXPECT(doc.find("\"prompt_templates\":2") != std::string::npos);

    const auto rtd =
        runtime::handle_slash_command("/template delete explain", sec, store, rt, worker);
    PCHAT_EXPECT(rtd.handled && rt.templates.size() == 1u);

    std::filesystem::remove(tmp_vault, ec);
    std::filesystem::remove_all(tmp_ws, ec);
  }

  worker.stop();
  srv.stop();

  // 4. Inspect all 7 captured wire HTTP requests.
  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 7u);
  PCHAT_EXPECT(reqs[0].method == "PUT" &&
               reqs[0].path == "/_matrix/client/v3/rooms/%21sec%3Aprogressive.chat/state/m.room.join_rules/");
  PCHAT_EXPECT(reqs[0].body.find("\"join_rule\":\"public\"") != std::string::npos);
  PCHAT_EXPECT(reqs[1].method == "PUT" &&
               reqs[1].path ==
                   "/_matrix/client/v3/rooms/%21sec%3Aprogressive.chat/state/m.room.history_visibility/");
  PCHAT_EXPECT(reqs[1].body.find("\"history_visibility\":\"shared\"") != std::string::npos);
  PCHAT_EXPECT(reqs[2].method == "PUT" &&
               reqs[2].path ==
                   "/_matrix/client/v3/rooms/%21sec%3Aprogressive.chat/state/m.room.guest_access/");
  PCHAT_EXPECT(reqs[2].body.find("\"guest_access\":\"forbidden\"") != std::string::npos);
  PCHAT_EXPECT(reqs[3].method == "PUT" &&
               reqs[3].path.find("/_matrix/client/v3/rooms/%21sec%3Aprogressive.chat/send/m.sticker/stk-") == 0);
  PCHAT_EXPECT(reqs[3].body.find("\"url\":\"mxc://progressive.chat/stk1\"") != std::string::npos);
  PCHAT_EXPECT(reqs[3].body.find("\"body\":\"Launch!\"") != std::string::npos);
  PCHAT_EXPECT(reqs[4].method == "PUT" &&
               reqs[4].path.find("/_matrix/client/v3/rooms/%21sec%3Aprogressive.chat/send/m.room.message/loc-") == 0);
  PCHAT_EXPECT(reqs[4].body.find("\"msgtype\":\"m.location\"") != std::string::npos);
  PCHAT_EXPECT(reqs[4].body.find("\"geo_uri\":\"geo:52.520000,13.405000\"") != std::string::npos);
  PCHAT_EXPECT(reqs[4].body.find("\"m.asset\"") != std::string::npos);
  PCHAT_EXPECT(reqs[4].body.find("Berlin HQ") != std::string::npos);
  PCHAT_EXPECT(reqs[5].method == "POST" &&
               reqs[5].path == "/v1beta/models/gemini-2.5-flash:streamGenerateContent?alt=sse");
  PCHAT_EXPECT(reqs[5].body.find("Review this diff: main.cc") != std::string::npos);
  PCHAT_EXPECT(reqs[6].method == "POST" &&
               reqs[6].path == "/v1beta/models/gemini-2.5-flash:streamGenerateContent?alt=sse");
  PCHAT_EXPECT(reqs[6].body.find("Run all CTest suites") != std::string::npos);
  PCHAT_EXPECT(reqs[6].body.find("v0.58") != std::string::npos);

  // 5. Autocomplete for all 7 new commands & Native C ABI JSON helpers.
  {
    auto has_cmd = [&](std::string_view prefix, std::string_view expected) {
      const auto ac = core::autocomplete::complete_composer_input(prefix, store, &sec);
      for (const auto &it : ac.items)
        if (it.insert_text == expected)
          return true;
      return false;
    };
    PCHAT_EXPECT(has_cmd("/join-r", "/join-rule"));
    PCHAT_EXPECT(has_cmd("/history-v", "/history-vis"));
    PCHAT_EXPECT(has_cmd("/room-i", "/room-info"));
    PCHAT_EXPECT(has_cmd("/stic", "/sticker"));
    PCHAT_EXPECT(has_cmd("/loca", "/location"));
    PCHAT_EXPECT(has_cmd("/acti", "/action"));
    PCHAT_EXPECT(has_cmd("/temp", "/template"));

    pchat_ios_engine_init();
    pchat_ios_submit_input("/join-rule knock");
    pchat_ios_submit_input("/history-vis joined");
    const std::string ri_json = pchat_ios_room_info_json();
    PCHAT_EXPECT(ri_json.find("\"join_rule\":\"knock\"") != std::string::npos);
    PCHAT_EXPECT(ri_json.find("\"history_visibility\":\"joined\"") != std::string::npos);

    pchat_ios_submit_input("/template save bugfix Fix {{input}}");
    const std::string tpl_json = pchat_ios_templates_json();
    PCHAT_EXPECT(tpl_json.find("\"name\":\"bugfix\"") != std::string::npos);
    PCHAT_EXPECT(tpl_json.find("Fix {{input}}") != std::string::npos);
  }

  return pchat::test::finish("m57_m58");
}
