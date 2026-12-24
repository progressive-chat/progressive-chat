// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 53 + Milestone 54 test suite:
//   * M53: Matrix Rich Replies (/reply + m.in_reply_to), Forwarding (/forward),
//          Interactive Spoiler Reveal (/spoiler reveal|hide + toggle_spoiler_reveal),
//          and Matrix Device Management (/devices list|rename|delete + pchat_ios_devices_json)
//   * M54: Named AI Provider Presets (/preset save|use|delete|failover),
//          Automatic HTTP 503 Failover (Gemini -> OpenAI SSE),
//          Vault v4 persistence for AI provider, presets & token_usage_ledger,
//          and Native C ABI pchat_ios_presets_json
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

export module pchat.test.m53_m54;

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
  std::string headers_lower;
  std::string body;
};

class mock_m53_m54_http_server {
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

  ~mock_m53_m54_http_server() { stop(); }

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
      std::string hdrs_lower;
      for (;;) {
        const auto n = ::recv(c, buf, sizeof(buf), 0);
        if (n <= 0)
          break;
        raw.append(buf, static_cast<std::size_t>(n));
        if (header_end == std::string::npos) {
          header_end = raw.find("\r\n\r\n");
          if (header_end != std::string::npos) {
            hdrs_lower = raw.substr(0, header_end);
            for (char &ch : hdrs_lower)
              ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (const auto cl = hdrs_lower.find("content-length:"); cl != std::string::npos) {
              const auto eol = hdrs_lower.find("\r\n", cl);
              std::string val = hdrs_lower.substr(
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
          requests_.push_back({method, path, hdrs_lower, body});
        }

        std::string status_line = "HTTP/1.1 200 OK";
        std::string ctype = "application/json";
        std::string resp_body = "{}";

        if (path.find("/send/m.room.message/rep-") != std::string::npos) {
          resp_body = R"({"event_id":"$rep-remote-1"})";
        } else if (path.find("/send/m.room.message/fwd-") != std::string::npos) {
          resp_body = R"({"event_id":"$fwd-remote-1"})";
        } else if (path == "/_matrix/client/v3/devices" && method == "GET") {
          resp_body = R"({
            "devices": [
              {"device_id":"PCHAT53","display_name":"Linux Desktop","last_seen_ip":"127.0.0.1","last_seen_ts":1735000010000},
              {"device_id":"IOS15","display_name":"iPad Pro","last_seen_ip":"10.0.0.2","last_seen_ts":1735000020000}
            ]
          })";
        } else if (path.find(":streamGenerateContent") != std::string::npos) {
          // Simulate primary Gemini outage -> triggers automatic failover to OpenAI preset!
          status_line = "HTTP/1.1 503 Service Unavailable";
          resp_body = R"({"error":{"code":503,"message":"overloaded"}})";
        } else if (path == "/v1/chat/completions") {
          ctype = "text/event-stream";
          resp_body =
              "data: {\"choices\":[{\"delta\":{\"content\":\"Failover response OK\"}}]}\n\n"
              "data: {\"choices\":[],\"usage\":{\"prompt_tokens\":75,\"completion_tokens\":25}}\n\n"
              "data: [DONE]\n\n";
        }

        const std::string wire = status_line + "\r\nContent-Type: " + ctype +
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
  core::room_summary hq;
  hq.id = core::room_id{"!hq:progressive.chat"};
  hq.protocol = core::protocol_kind::matrix;
  hq.name = "Progressive HQ";
  store.rooms.push_back(hq);
  core::room_summary ops;
  ops.id = core::room_id{"!ops:progressive.chat"};
  ops.protocol = core::protocol_kind::matrix;
  ops.name = "Ops";
  store.rooms.push_back(ops);
  store.active_room = hq.id;

  // Seed a regular message and a hidden spoiler message in !hq.
  {
    core::timeline_event ev1;
    ev1.id = core::event_id{"$ev100"};
    ev1.room = hq.id;
    ev1.sender = core::user_id{"@alice:progressive.chat"};
    ev1.sender_display_name = "Alice";
    ev1.body = "Ship v1.0 today";
    ev1.origin_server_ts = 1735000001000;
    store.append_event(std::move(ev1));

    core::timeline_event sp;
    sp.id = core::event_id{"$sp1"};
    sp.room = hq.id;
    sp.sender = core::user_id{"@bob:progressive.chat"};
    sp.sender_display_name = "Bob";
    sp.body = "[Spoiler (Finale): Secret]";
    sp.formatted_html = "<span data-mx-spoiler=\"Finale\">Secret</span>";
    sp.spoiler = true;
    sp.spoiler_reason = "Finale";
    sp.spoiler_revealed = false;
    store.append_event(std::move(sp));
  }

  mock_m53_m54_http_server srv;
  PCHAT_EXPECT(srv.start(7));

  runtime::runtime_state rt;
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};
  rt.matrix.access_token = "tok-m53";
  rt.matrix.device_id = "PCHAT53";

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

  // 1. M53 Interactive Spoiler Reveal / Hide
  {
    const auto rev =
        runtime::handle_slash_command("/spoiler reveal $sp1", hq.id, store, rt, worker);
    PCHAT_EXPECT(rev.handled);
    PCHAT_EXPECT(rev.message.find("revealed") != std::string::npos);
    const auto *tl = store.timeline_of(hq.id.value);
    PCHAT_EXPECT(tl != nullptr && tl->size() == 2u && (*tl)[1].spoiler_revealed);

    const auto hid = runtime::handle_slash_command("/spoiler hide $sp1", hq.id, store, rt, worker);
    PCHAT_EXPECT(hid.handled);
    PCHAT_EXPECT(hid.message.find("hidden") != std::string::npos);
    PCHAT_EXPECT(!(*tl)[1].spoiler_revealed);
  }

  // 2. M53 Matrix Rich Reply (/reply $ev100 Sounds great!)
  {
    const auto r =
        runtime::handle_slash_command("/reply $ev100 Sounds great!", hq.id, store, rt, worker);
    PCHAT_EXPECT(r.handled);
    const auto evs = wait_events(1);
    PCHAT_EXPECT(evs.size() == 1u);
    const auto *notice = std::get_if<runtime::ev_notice>(&evs[0]);
    PCHAT_EXPECT(notice != nullptr && !notice->is_error);
    PCHAT_EXPECT(notice->text.find("$rep-remote-1") != std::string::npos);
  }

  // 3. M53 Message Forwarding (/forward $ev100 !ops:progressive.chat)
  {
    const auto r = runtime::handle_slash_command("/forward $ev100 !ops:progressive.chat", hq.id,
                                                 store, rt, worker);
    PCHAT_EXPECT(r.handled);
    const auto evs = wait_events(1);
    PCHAT_EXPECT(evs.size() == 1u);
    const auto *sent = std::get_if<runtime::ev_matrix_sent>(&evs[0]);
    PCHAT_EXPECT(sent != nullptr && sent->error.empty());
    PCHAT_EXPECT(sent->remote_event_id == "$fwd-remote-1");
  }

  // 4. M53 Matrix Device Management (/devices list, rename, delete)
  {
    const auto r1 = runtime::handle_slash_command("/devices list", hq.id, store, rt, worker);
    PCHAT_EXPECT(r1.handled);
    const auto evs1 = wait_events(1);
    PCHAT_EXPECT(evs1.size() == 1u);
    const auto *n1 = std::get_if<runtime::ev_notice>(&evs1[0]);
    PCHAT_EXPECT(n1 != nullptr && !n1->is_error);
    PCHAT_EXPECT(n1->devices.size() == 2u);
    PCHAT_EXPECT(n1->devices[0].device_id == "PCHAT53");
    PCHAT_EXPECT(n1->devices[1].device_id == "IOS15");
    rt.matrix_devices = n1->devices;

    const auto r2 =
        runtime::handle_slash_command("/devices rename IOS15 Anton iPad Pro", hq.id, store, rt, worker);
    PCHAT_EXPECT(r2.handled);
    const auto evs2 = wait_events(1);
    PCHAT_EXPECT(evs2.size() == 1u);
    const auto *n2 = std::get_if<runtime::ev_notice>(&evs2[0]);
    PCHAT_EXPECT(n2 != nullptr && !n2->is_error &&
                 n2->text.find("Anton iPad Pro") != std::string::npos);

    const auto r3 = runtime::handle_slash_command("/devices delete IOS15", hq.id, store, rt, worker);
    PCHAT_EXPECT(r3.handled);
    const auto evs3 = wait_events(1);
    PCHAT_EXPECT(evs3.size() == 1u);
    const auto *n3 = std::get_if<runtime::ev_notice>(&evs3[0]);
    PCHAT_EXPECT(n3 != nullptr && !n3->is_error &&
                 n3->text.find("Deleted Matrix device IOS15") != std::string::npos);
  }

  // 5. M54 AI Provider Presets + Automatic HTTP 503 Failover (Gemini -> OpenAI) + Vault v4
  {
    const auto s1 = runtime::handle_slash_command(
        "/preset save gem-primary gemini " + srv.base_url() + " key-gem gemini-2.5-pro", hq.id,
        store, rt, worker);
    PCHAT_EXPECT(s1.handled);
    const auto s2 = runtime::handle_slash_command(
        "/preset save oa-backup openai " + srv.base_url() + " key-oa gpt-4o", hq.id, store, rt,
        worker);
    PCHAT_EXPECT(s2.handled);

    const auto u1 = runtime::handle_slash_command("/preset use gem-primary", hq.id, store, rt, worker);
    PCHAT_EXPECT(u1.handled);
    PCHAT_EXPECT(rt.provider.kind == runtime::ai_provider_kind::gemini);
    PCHAT_EXPECT(rt.provider.model_id == "gemini-2.5-pro");

    const auto f1 =
        runtime::handle_slash_command("/preset failover oa-backup", hq.id, store, rt, worker);
    PCHAT_EXPECT(f1.handled);
    const auto fallbacks = rt.build_failover_providers();
    PCHAT_EXPECT(fallbacks.size() == 1u);
    PCHAT_EXPECT(fallbacks[0].kind == runtime::ai_provider_kind::openai);
    PCHAT_EXPECT(fallbacks[0].model_id == "gpt-4o");

    std::vector<agent::wire::chat_turn> turns = {{"user", "Ping failover", {}, {}}};
    worker.enqueue(runtime::cmd_agent_prompt{hq.id, "$ai-fo-1", rt.provider, rt.agent_cfg,
                                             std::move(turns), rt.proxy, {}, false, false, {}, {},
                                             fallbacks});

    bool saw_failover_notice = false;
    std::string text_accum;
    bool saw_done = false;
    runtime::ev_agent_done done_ev{};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!saw_done && std::chrono::steady_clock::now() < deadline) {
      for (const auto &ev : worker.drain_events()) {
        if (const auto *n = std::get_if<runtime::ev_notice>(&ev)) {
          if (n->text.find("failing over to openai (gpt-4o)") != std::string::npos)
            saw_failover_notice = true;
        } else if (const auto *d = std::get_if<runtime::ev_agent_delta>(&ev)) {
          text_accum += d->text_delta;
        } else if (const auto *dn = std::get_if<runtime::ev_agent_done>(&ev)) {
          done_ev = *dn;
          saw_done = true;
        }
      }
      if (!saw_done)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    PCHAT_EXPECT(saw_done);
    PCHAT_EXPECT(done_ev.error.empty());
    PCHAT_EXPECT(saw_failover_notice);
    PCHAT_EXPECT(text_accum == "Failover response OK");
    PCHAT_EXPECT(done_ev.input_tokens == 75u);
    PCHAT_EXPECT(done_ev.output_tokens == 25u);
    rt.usage.record(done_ev.input_tokens, done_ev.output_tokens, done_ev.cached_tokens);

    // Vault v4 persistence roundtrip for AI provider, presets, failover chain & usage ledger.
    const auto tmp_vault = std::filesystem::temp_directory_path() / "pchat_m54_ai_vault.pcv1";
    const auto snap = rt.capture_snapshot(nullptr, &store);
    PCHAT_EXPECT(store::save_encrypted_vault_file(tmp_vault, snap, "m54-pass"));
    const auto loaded = store::load_encrypted_vault_file(tmp_vault, "m54-pass");
    PCHAT_EXPECT(loaded.has_value());
    runtime::runtime_state rt2;
    rt2.apply_snapshot(*loaded, nullptr, nullptr);
    PCHAT_EXPECT(rt2.provider.kind == runtime::ai_provider_kind::gemini);
    PCHAT_EXPECT(rt2.provider.model_id == "gemini-2.5-pro");
    PCHAT_EXPECT(rt2.presets.size() == 2u);
    PCHAT_EXPECT(rt2.presets.active_name() == "gem-primary");
    PCHAT_EXPECT(rt2.presets.failover_chain().size() == 1u);
    PCHAT_EXPECT(rt2.presets.failover_chain()[0] == "oa-backup");
    PCHAT_EXPECT(rt2.usage.total_tokens() == 100u);
    PCHAT_EXPECT(rt2.usage.requests == 1u);
    std::error_code ec;
    std::filesystem::remove(tmp_vault, ec);

    const auto doc = rt.run_doctor_diagnostics(store, nullptr);
    PCHAT_EXPECT(doc.find("\"ai_presets\":2") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"matrix_devices\":2") != std::string::npos);
  }

  worker.stop();
  srv.stop();

  // 6. Inspect all 7 captured wire HTTP requests.
  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 7u);
  PCHAT_EXPECT(reqs[0].method == "PUT");
  PCHAT_EXPECT(reqs[0].body.find("\"m.in_reply_to\":{\"event_id\":\"$ev100\"}") != std::string::npos);
  PCHAT_EXPECT(reqs[0].body.find("<mx-reply><blockquote>") != std::string::npos);
  PCHAT_EXPECT(reqs[1].method == "PUT");
  PCHAT_EXPECT(reqs[1].path.find("%21ops%3Aprogressive.chat") != std::string::npos);
  PCHAT_EXPECT(reqs[1].body.find("[Forwarded from Alice] Ship v1.0 today") != std::string::npos);
  PCHAT_EXPECT(reqs[2].method == "GET" && reqs[2].path == "/_matrix/client/v3/devices");
  PCHAT_EXPECT(reqs[3].method == "PUT" && reqs[3].path == "/_matrix/client/v3/devices/IOS15");
  PCHAT_EXPECT(reqs[3].body.find("\"display_name\":\"Anton iPad Pro\"") != std::string::npos);
  PCHAT_EXPECT(reqs[4].method == "DELETE" && reqs[4].path == "/_matrix/client/v3/devices/IOS15");
  PCHAT_EXPECT(reqs[5].method == "POST" &&
               reqs[5].path == "/v1beta/models/gemini-2.5-pro:streamGenerateContent?alt=sse");
  PCHAT_EXPECT(reqs[6].method == "POST" && reqs[6].path == "/v1/chat/completions");
  PCHAT_EXPECT(reqs[6].headers_lower.find("authorization: bearer key-oa") != std::string::npos);

  // 7. Autocomplete & Native C ABI (pchat_ios_devices_json, pchat_ios_presets_json).
  {
    const auto ac_rep = core::autocomplete::complete_composer_input("/rep", store, &hq.id);
    PCHAT_EXPECT(!ac_rep.items.empty() && ac_rep.items[0].insert_text == "/reply");
    const auto ac_fwd = core::autocomplete::complete_composer_input("/forw", store, &hq.id);
    PCHAT_EXPECT(!ac_fwd.items.empty() && ac_fwd.items[0].insert_text == "/forward");
    const auto ac_dev = core::autocomplete::complete_composer_input("/dev", store, &hq.id);
    PCHAT_EXPECT(!ac_dev.items.empty() && ac_dev.items[0].insert_text == "/devices");
    const auto ac_pre = core::autocomplete::complete_composer_input("/pres", store, &hq.id);
    bool has_preset = false;
    for (const auto &it : ac_pre.items)
      if (it.insert_text == "/preset")
        has_preset = true;
    PCHAT_EXPECT(has_preset);

    pchat_ios_engine_init();
    pchat_ios_submit_input("/preset save g1 gemini default k1 gemini-2.5-flash");
    const std::string pjson = pchat_ios_presets_json();
    PCHAT_EXPECT(pjson.find("\"g1\"") != std::string::npos);
    PCHAT_EXPECT(pjson.find("gemini-2.5-flash") != std::string::npos);
    const std::string djson = pchat_ios_devices_json();
    PCHAT_EXPECT(djson.find("\"count\":") != std::string::npos);
  }

  return pchat::test::finish("m53_m54");
}
