// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 51 + Milestone 52 test suite:
//   * M51: Matrix Event Context Jump (GET /rooms/{id}/context/{eventId} + /context),
//          Matrix Spoilers (data-mx-spoiler HTML parsing + ||reason|secret|| expansion + /spoiler),
//          and Scheduled Messages (/schedule + hermes_scheduler + Vault v4 persistence)
//   * M52: Native Google Gemini API SSE provider (streamGenerateContent?alt=sse,
//          thought reasoning parts, functionDeclarations / functionCall / functionResponse
//          autonomous Cordis tool loop, usageMetadata), /model, /usage ledger,
//          OpenAI/Anthropic SSE usage tracking, and C ABI pchat_ios_usage_summary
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

export module pchat.test.m51_m52;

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
import pchat.agent.scheduler;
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

class mock_m51_m52_http_server {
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

  ~mock_m51_m52_http_server() { stop(); }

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
  std::size_t gemini_round_ = 0;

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

        std::string ctype = "application/json";
        std::string resp_body = "{}";

        if (path.find("/context/") != std::string::npos) {
          resp_body = R"({
            "start": "s_tok_1",
            "end": "e_tok_2",
            "events_before": [
              {"type":"m.room.message","event_id":"$ev41","sender":"@bob:progressive.chat","origin_server_ts":1735000041000,"content":{"msgtype":"m.text","body":"Just before target"}},
              {"type":"m.room.message","event_id":"$ev40","sender":"@alice:progressive.chat","origin_server_ts":1735000040000,"content":{"msgtype":"m.text","body":"Earliest context"}}
            ],
            "event": {
              "type":"m.room.message","event_id":"$ev42","sender":"@alice:progressive.chat","origin_server_ts":1735000042000,
              "content":{"msgtype":"m.text","body":"Secret boss","format":"org.matrix.custom.html","formatted_body":"<span data-mx-spoiler=\"Boss\">Secret boss</span>"}
            },
            "events_after": [
              {"type":"m.room.message","event_id":"$ev43","sender":"@bob:progressive.chat","origin_server_ts":1735000043000,"content":{"msgtype":"m.text","body":"After target"}}
            ]
          })";
        } else if (path.find("/send/m.room.message/spl-") != std::string::npos) {
          resp_body = R"({"event_id":"$spl-remote-1"})";
        } else if (path.find("/send/m.room.message/sch-") != std::string::npos) {
          resp_body = R"({"event_id":"$sched-remote-1"})";
        } else if (path.find(":streamGenerateContent") != std::string::npos) {
          ctype = "text/event-stream";
          if (gemini_round_ == 0) {
            ++gemini_round_;
            resp_body =
                "data: {\"candidates\":[{\"content\":{\"role\":\"model\",\"parts\":[{\"thought\":true,\"text\":\"Let me list the workspace.\"}]}}],\"usageMetadata\":{\"promptTokenCount\":120,\"candidatesTokenCount\":15,\"cachedContentTokenCount\":40}}\n\n"
                "data: {\"candidates\":[{\"content\":{\"role\":\"model\",\"parts\":[{\"functionCall\":{\"name\":\"list_dir\",\"args\":{\"path\":\".\"}}}]},\"finishReason\":\"STOP\"}],\"usageMetadata\":{\"promptTokenCount\":120,\"candidatesTokenCount\":25,\"cachedContentTokenCount\":40}}\n\n";
          } else {
            ++gemini_round_;
            resp_body =
                "data: {\"candidates\":[{\"content\":{\"role\":\"model\",\"parts\":[{\"text\":\"Found hello.txt in workspace.\"}]},\"finishReason\":\"STOP\"}],\"usageMetadata\":{\"promptTokenCount\":180,\"candidatesTokenCount\":35,\"cachedContentTokenCount\":80}}\n\n";
          }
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

  // 1. M51 Matrix Spoiler parsing & markdown ||secret|| expansion.
  {
    const auto sp1 = proto::matrix::expand_markdown_spoilers(
        "Watch out: ||Plot twist|Darth is Luke's father||!");
    PCHAT_EXPECT(sp1.has_spoiler);
    PCHAT_EXPECT(sp1.reason == "Plot twist");
    PCHAT_EXPECT(sp1.formatted_html.find("<span data-mx-spoiler=\"Plot twist\">Darth is Luke's father</span>") !=
                 std::string::npos);
    PCHAT_EXPECT(sp1.plain_body.find("[Spoiler (Plot twist): Darth is Luke's father]") !=
                 std::string::npos);

    const auto sp2 = proto::matrix::expand_markdown_spoilers("Plain ||hidden||");
    PCHAT_EXPECT(sp2.has_spoiler);
    PCHAT_EXPECT(sp2.reason.empty());
    PCHAT_EXPECT(sp2.formatted_html.find("<span data-mx-spoiler>hidden</span>") != std::string::npos);

    auto ev_json = core::json::parse(
        R"({"type":"m.room.message","event_id":"$sp1","sender":"@alice:progressive.chat","origin_server_ts":1735000001000,"content":{"msgtype":"m.text","body":"Bruce is a ghost","format":"org.matrix.custom.html","formatted_body":"<span data-mx-spoiler=\"Ending\">Bruce is a ghost</span>"}})");
    PCHAT_EXPECT(ev_json.has_value());
    const auto parsed_ev = proto::matrix::parse_message_event(core::room_id{"!hq:progressive.chat"},
                                                              *ev_json, "@anton:progressive.chat");
    PCHAT_EXPECT(parsed_ev.has_value());
    PCHAT_EXPECT(parsed_ev->spoiler);
    PCHAT_EXPECT(parsed_ev->spoiler_reason == "Ending");
  }

  // 2. M52 OpenAI & Anthropic SSE usage tracking unit check.
  {
    agent::client::stream_accumulator oa;
    oa.feed_bytes(
        "data: {\"choices\":[{\"delta\":{\"content\":\"Hi\"}}]}\n\n"
        "data: {\"choices\":[],\"usage\":{\"prompt_tokens\":50,\"completion_tokens\":12,\"prompt_tokens_details\":{\"cached_tokens\":20}}}\n\n"
        "data: [DONE]\n\n");
    PCHAT_EXPECT(oa.text() == "Hi");
    PCHAT_EXPECT(oa.input_tokens() == 50u);
    PCHAT_EXPECT(oa.output_tokens() == 12u);
    PCHAT_EXPECT(oa.cached_tokens() == 20u);
    PCHAT_EXPECT(oa.finished());

    agent::client::stream_accumulator an;
    an.feed_bytes(
        "data: {\"type\":\"message_start\",\"message\":{\"usage\":{\"input_tokens\":200,\"cache_read_input_tokens\":90}}}\n\n"
        "data: {\"type\":\"content_block_delta\",\"delta\":{\"type\":\"text_delta\",\"text\":\"Hello\"}}\n\n"
        "data: {\"type\":\"message_delta\",\"usage\":{\"output_tokens\":33}}\n\n"
        "data: {\"type\":\"message_stop\"}\n\n");
    PCHAT_EXPECT(an.text() == "Hello");
    PCHAT_EXPECT(an.input_tokens() == 200u);
    PCHAT_EXPECT(an.output_tokens() == 33u);
    PCHAT_EXPECT(an.cached_tokens() == 90u);
    PCHAT_EXPECT(an.finished());
  }

  // 3. Start loopback HTTP/SSE server for M51 (/context, /spoiler, /schedule) & M52 (Gemini SSE).
  mock_m51_m52_http_server srv;
  PCHAT_EXPECT(srv.start(5));

  core::chat_store store;
  core::room_summary hq;
  hq.id = core::room_id{"!hq:progressive.chat"};
  hq.protocol = core::protocol_kind::matrix;
  hq.name = "Progressive HQ";
  store.rooms.push_back(hq);
  store.active_room = hq.id;

  runtime::runtime_state rt;
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};
  rt.matrix.access_token = "tok-m51";
  rt.matrix.device_id = "PCHAT51";

  runtime::live_worker worker;
  worker.start();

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

  // 3a. M51 /context $ev42 5
  {
    const auto r = runtime::handle_slash_command("/context $ev42 5", hq.id, store, rt, worker);
    PCHAT_EXPECT(r.handled);
    PCHAT_EXPECT(r.message.find("$ev42") != std::string::npos);

    const auto evs = wait_events(1);
    PCHAT_EXPECT(evs.size() == 1u);
    const auto *notice = std::get_if<runtime::ev_notice>(&evs[0]);
    PCHAT_EXPECT(notice != nullptr);
    PCHAT_EXPECT(!notice->is_error);
    PCHAT_EXPECT(notice->context_events.size() == 4u);
    PCHAT_EXPECT(notice->context_events[0].id.value == "$ev40");
    PCHAT_EXPECT(notice->context_events[1].id.value == "$ev41");
    PCHAT_EXPECT(notice->context_events[2].id.value == "$ev42");
    PCHAT_EXPECT(notice->context_events[3].id.value == "$ev43");
    PCHAT_EXPECT(notice->context_events[2].spoiler);
    PCHAT_EXPECT(notice->context_events[2].spoiler_reason == "Boss");
    (void)store.prepend_events_dedup(hq.id, notice->context_events);
  }

  // 3b. M51 /spoiler Ending | Rosebud is a sled
  {
    const auto r =
        runtime::handle_slash_command("/spoiler Ending | Rosebud is a sled", hq.id, store, rt, worker);
    PCHAT_EXPECT(r.handled);
    const auto evs = wait_events(1);
    PCHAT_EXPECT(evs.size() == 1u);
    const auto *notice = std::get_if<runtime::ev_notice>(&evs[0]);
    PCHAT_EXPECT(notice != nullptr);
    PCHAT_EXPECT(!notice->is_error);
    PCHAT_EXPECT(notice->text.find("$spl-remote-1") != std::string::npos);
  }

  // 3c. M51 /schedule + Vault v4 persistence + live dispatch via tick_scheduled_messages
  {
    const auto r =
        runtime::handle_slash_command("/schedule 60 Deploy release v1", hq.id, store, rt, worker);
    PCHAT_EXPECT(r.handled);
    PCHAT_EXPECT(r.message.find("Scheduled message") != std::string::npos);
    PCHAT_EXPECT(rt.scheduler.size() == 1u);

    // Verify Vault v4 roundtrip preserves scheduled chat message flag.
    const auto tmp_vault =
        std::filesystem::temp_directory_path() / "pchat_m51_sched_vault.pcv1";
    const auto snap = rt.capture_snapshot(nullptr, &store);
    PCHAT_EXPECT(store::save_encrypted_vault_file(tmp_vault, snap, "m51-pass"));
    const auto loaded = store::load_encrypted_vault_file(tmp_vault, "m51-pass");
    PCHAT_EXPECT(loaded.has_value());
    runtime::runtime_state rt2;
    rt2.apply_snapshot(*loaded, nullptr, nullptr);
    PCHAT_EXPECT(rt2.scheduler.size() == 1u);
    std::error_code ec;
    std::filesystem::remove(tmp_vault, ec);

    // Advance simulated clock past due_ms and dispatch live to Matrix mock server.
    const auto future_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count() +
        120'000;
    const auto tick = rt.tick_scheduled_messages(store, worker, future_ms);
    PCHAT_EXPECT(tick.messages_sent == 1u);
    PCHAT_EXPECT(tick.cron_jobs.empty());

    const auto evs = wait_events(1);
    PCHAT_EXPECT(evs.size() == 1u);
    const auto *sent = std::get_if<runtime::ev_matrix_sent>(&evs[0]);
    PCHAT_EXPECT(sent != nullptr);
    PCHAT_EXPECT(sent->error.empty());
    PCHAT_EXPECT(sent->remote_event_id == "$sched-remote-1");
  }

  // 4. M52 Live Google Gemini API SSE Provider + Cordis Tool Loop + /model + /usage
  {
    const auto def_r = runtime::handle_slash_command("/provider gemini default k-def", hq.id, store,
                                                     rt, worker);
    PCHAT_EXPECT(def_r.handled);
    PCHAT_EXPECT(rt.provider.kind == runtime::ai_provider_kind::gemini);
    PCHAT_EXPECT(rt.provider.base_url == "https://generativelanguage.googleapis.com");
    PCHAT_EXPECT(rt.provider.model_id == "gemini-2.5-flash");

    const auto cfg_r = runtime::handle_slash_command(
        "/provider gemini " + srv.base_url() + " gemini-test-key gemini-2.5-pro", hq.id, store, rt,
        worker);
    PCHAT_EXPECT(cfg_r.handled);
    PCHAT_EXPECT(rt.provider.model_id == "gemini-2.5-pro");

    const auto m1 = runtime::handle_slash_command("/model gemini-2.5-flash", hq.id, store, rt, worker);
    PCHAT_EXPECT(m1.handled);
    PCHAT_EXPECT(rt.provider.model_id == "gemini-2.5-flash");
    const auto m2 = runtime::handle_slash_command("/model gemini-2.5-pro", hq.id, store, rt, worker);
    PCHAT_EXPECT(m2.handled);
    PCHAT_EXPECT(rt.provider.model_id == "gemini-2.5-pro");

    // Prepare temporary workspace with hello.txt for Gemini functionCall -> list_dir.
    const auto ws_dir = std::filesystem::temp_directory_path() / "pchat_m52_gemini_ws";
    std::error_code ec;
    std::filesystem::remove_all(ws_dir, ec);
    std::filesystem::create_directories(ws_dir, ec);
    {
      std::ofstream ofs(ws_dir / "hello.txt");
      ofs << "pure-cpp26-gemini\n";
    }

    agent::agent_session_config hcfg = rt.agent_cfg;
    hcfg.approvals = agent::approval_policy::full_auto_sandboxed;
    std::vector<agent::wire::chat_turn> turns = {{"user", "Inspect workspace", {}, {}}};
    worker.enqueue(runtime::cmd_agent_prompt{
        hq.id, "$gem-1", rt.provider, hcfg, std::move(turns), rt.proxy, ws_dir, true, false});

    std::string thinking_accum;
    std::string text_accum;
    bool saw_tool_ok = false;
    bool saw_done = false;
    runtime::ev_agent_done done_ev{};

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!saw_done && std::chrono::steady_clock::now() < deadline) {
      for (const auto &ev : worker.drain_events()) {
        if (const auto *d = std::get_if<runtime::ev_agent_delta>(&ev)) {
          thinking_accum += d->thinking_delta;
          text_accum += d->text_delta;
        } else if (const auto *te = std::get_if<runtime::ev_agent_tool_event>(&ev)) {
          if (te->tool_name == "list_dir" && te->ok &&
              te->output.find("hello.txt") != std::string::npos) {
            saw_tool_ok = true;
          }
        } else if (const auto *dn = std::get_if<runtime::ev_agent_done>(&ev)) {
          done_ev = *dn;
          saw_done = true;
        }
      }
      if (!saw_done)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    std::filesystem::remove_all(ws_dir, ec);

    PCHAT_EXPECT(saw_done);
    PCHAT_EXPECT(done_ev.error.empty());
    PCHAT_EXPECT(saw_tool_ok);
    PCHAT_EXPECT(thinking_accum.find("Let me list the workspace.") != std::string::npos);
    PCHAT_EXPECT(text_accum.find("Found hello.txt in workspace.") != std::string::npos);
    PCHAT_EXPECT(done_ev.input_tokens == 300u);
    PCHAT_EXPECT(done_ev.output_tokens == 60u);
    PCHAT_EXPECT(done_ev.cached_tokens == 120u);

    rt.usage.record(done_ev.input_tokens, done_ev.output_tokens, done_ev.cached_tokens);
    const auto urep = runtime::handle_slash_command("/usage", hq.id, store, rt, worker);
    PCHAT_EXPECT(urep.handled);
    PCHAT_EXPECT(urep.message.find("gemini-2.5-pro") != std::string::npos);
    PCHAT_EXPECT(urep.message.find("in=300") != std::string::npos);
    PCHAT_EXPECT(urep.message.find("out=60") != std::string::npos);
    PCHAT_EXPECT(urep.message.find("cached=120") != std::string::npos);

    const auto doc_json = rt.run_doctor_diagnostics(store, nullptr);
    PCHAT_EXPECT(doc_json.find("\"provider\":\"gemini\"") != std::string::npos);
    PCHAT_EXPECT(doc_json.find("\"usage_total_tokens\":360") != std::string::npos);

    const auto ureset = runtime::handle_slash_command("/usage reset", hq.id, store, rt, worker);
    PCHAT_EXPECT(ureset.handled);
    PCHAT_EXPECT(rt.usage.total_tokens() == 0u);
  }

  worker.stop();
  srv.stop();

  // 5. Inspect all 5 wire HTTP requests captured by mock loopback server.
  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 5u);
  PCHAT_EXPECT(reqs[0].method == "GET");
  PCHAT_EXPECT(reqs[0].path.find("/context/%24ev42?limit=5") != std::string::npos);
  PCHAT_EXPECT(reqs[1].method == "PUT");
  PCHAT_EXPECT(reqs[1].body.find("org.matrix.custom.html") != std::string::npos);
  PCHAT_EXPECT(reqs[1].body.find("data-mx-spoiler=\\\"Ending\\\"") != std::string::npos);
  PCHAT_EXPECT(reqs[2].method == "PUT");
  PCHAT_EXPECT(reqs[2].body.find("Deploy release v1") != std::string::npos);
  PCHAT_EXPECT(reqs[3].method == "POST");
  PCHAT_EXPECT(reqs[3].path == "/v1beta/models/gemini-2.5-pro:streamGenerateContent?alt=sse");
  PCHAT_EXPECT(reqs[3].headers_lower.find("x-goog-api-key: gemini-test-key") != std::string::npos);
  PCHAT_EXPECT(reqs[3].body.find("\"functionDeclarations\"") != std::string::npos);
  PCHAT_EXPECT(reqs[4].method == "POST");
  PCHAT_EXPECT(reqs[4].body.find("\"functionResponse\"") != std::string::npos);
  PCHAT_EXPECT(reqs[4].body.find("hello.txt") != std::string::npos);

  // 6. Autocomplete coverage & Native C ABI pchat_ios_usage_summary.
  {
    const auto ac_ctx = core::autocomplete::complete_composer_input("/cont", store, &hq.id);
    PCHAT_EXPECT(!ac_ctx.items.empty() && ac_ctx.items[0].insert_text == "/context");
    const auto ac_spl = core::autocomplete::complete_composer_input("/spoil", store, &hq.id);
    PCHAT_EXPECT(!ac_spl.items.empty() && ac_spl.items[0].insert_text == "/spoiler");
    const auto ac_sch = core::autocomplete::complete_composer_input("/sched", store, &hq.id);
    PCHAT_EXPECT(!ac_sch.items.empty() && ac_sch.items[0].insert_text == "/schedule");
    const auto ac_mod = core::autocomplete::complete_composer_input("/mod", store, &hq.id);
    PCHAT_EXPECT(!ac_mod.items.empty() && ac_mod.items[0].insert_text == "/model");
    const auto ac_use = core::autocomplete::complete_composer_input("/usa", store, &hq.id);
    PCHAT_EXPECT(!ac_use.items.empty() && ac_use.items[0].insert_text == "/usage");

    pchat_ios_engine_init();
    pchat_ios_submit_input("/model gemini-2.5-flash");
    const char *us = pchat_ios_usage_summary();
    PCHAT_EXPECT(us != nullptr);
    PCHAT_EXPECT(std::string_view(us).find("gemini-2.5-flash") != std::string_view::npos);
  }

  return pchat::test::finish("m51_m52");
}
