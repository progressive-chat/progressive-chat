// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 61 + Milestone 62 test suite:
//   * M61: Matrix Server Discovery (/versions + /v3/capabilities via /server-info),
//          Draupnir/Mjolnir Policy Lists (m.policy.rule.* /sync + Sliding Sync + /policy),
//          and Room Power-Levels Inspector (/powers)
//   * M62: IRCv3 draft power commands (/irc react|reply|multiline + BATCH roundtrip),
//          XMPP modern XEPs (/xmpp correct XEP-0308, retract XEP-0424, react XEP-0444 + roundtrip),
//          Multi-step Agent Workflows (/workflow + Vault v4 + recursion guard + live Gemini SSE),
//          /doctor diagnostics, autocomplete, and Native C ABI pchat_ios_workflows_json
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

export module pchat.test.m61_m62;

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
import pchat.proto.irc;
import pchat.proto.irc.client;
import pchat.proto.xmpp;
import pchat.proto.xmpp.client;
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

class mock_m61_m62_http_server {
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

  ~mock_m61_m62_http_server() { stop(); }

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
        std::string resp_body = "{}";
        if (path == "/_matrix/client/versions") {
          resp_body = R"({
            "versions": ["v1.11", "v1.12", "v1.13"],
            "unstable_features": {
              "org.matrix.msc4186": true,
              "org.matrix.msc3916": true,
              "org.matrix.msc4140": true
            }
          })";
        } else if (path == "/_matrix/client/v3/capabilities") {
          resp_body = R"({
            "capabilities": {
              "m.change_password": {"enabled": false},
              "m.room_versions": {"default": "11"},
              "m.upload_size": {"max_bytes": 52428800}
            }
          })";
        } else if (path.find(":streamGenerateContent") != std::string::npos) {
          ctype = "text/event-stream";
          resp_body =
              "data: {\"candidates\":[{\"content\":{\"role\":\"model\",\"parts\":[{\"text\":\"Workflow OK\"}]},\"finishReason\":\"STOP\"}],\"usageMetadata\":{\"promptTokenCount\":60,\"candidatesTokenCount\":20}}\n\n";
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
  const core::room_id pol{"!pol:progressive.chat"};

  // 1. M61 /sync & Sliding Sync ingestion of m.room.power_levels and Draupnir/Mjolnir policy rules.
  {
    const std::string sync_json = R"({
      "next_batch": "s61_1",
      "rooms": {
        "join": {
          "!pol:progressive.chat": {
            "state": {
              "events": [
                {"type":"m.room.name","content":{"name":"Moderation Policy"}},
                {"type":"m.room.power_levels","content":{"users_default":0,"events_default":10,"state_default":50,"ban":75,"kick":60,"redact":50,"invite":25,"users":{"@anton:progressive.chat":100}}},
                {"type":"m.policy.rule.user","state_key":"r1","content":{"entity":"@spam*:evil.org","recommendation":"m.ban","reason":"Known spammer"}},
                {"type":"org.matrix.mjolnir.rule.server","state_key":"r2","content":{"entity":"*.badnet.example","recommendation":"m.ban","reason":"Federation abuse"}}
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
    PCHAT_EXPECT(store.policy_rules.size() == 2u);
    store.active_room = pol;

    // Sliding Sync required_state policy rule ingestion.
    proto::matrix::sliding_sync_session ss;
    const std::string ss_json = R"({
      "pos": "ss61_1",
      "rooms": {
        "!pol:progressive.chat": {
          "name": "Moderation Policy",
          "required_state": [
            {"type":"m.policy.rule.room","state_key":"r3","content":{"entity":"!raid*:evil.org","recommendation":"m.ban","reason":"Raid coordination"}}
          ],
          "timeline": []
        }
      }
    })";
    const auto sres = ss.ingest(store, core::account_id{"matrix-live"}, "@anton:progressive.chat",
                                ss_json);
    PCHAT_EXPECT(sres.ok);
    PCHAT_EXPECT(store.policy_rules.size() == 3u);
  }

  mock_m61_m62_http_server srv;
  PCHAT_EXPECT(srv.start(3));

  runtime::runtime_state rt;
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};
  rt.matrix.access_token = "tok-m61";
  rt.matrix.device_id = "PCHAT61";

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

  // 2. M61 /server-info (HTTP reqs 0 & 1), /powers, and /policy commands.
  {
    const auto rsi = runtime::handle_slash_command("/server-info", pol, store, rt, worker);
    PCHAT_EXPECT(rsi.handled);
    const auto evs_si = wait_events(1);
    PCHAT_EXPECT(evs_si.size() == 1u);
    const auto *nsi = std::get_if<runtime::ev_notice>(&evs_si[0]);
    PCHAT_EXPECT(nsi != nullptr && !nsi->is_error);
    PCHAT_EXPECT(nsi->text.find("latest=v1.13") != std::string::npos);
    PCHAT_EXPECT(nsi->text.find("room_v=11") != std::string::npos);
    PCHAT_EXPECT(nsi->text.find("max_upload=52428800") != std::string::npos);
    PCHAT_EXPECT(nsi->text.find("change_pw=no") != std::string::npos);
    PCHAT_EXPECT(nsi->text.find("msc4186=on") != std::string::npos);
    PCHAT_EXPECT(nsi->text.find("msc3916=on") != std::string::npos);
    PCHAT_EXPECT(nsi->text.find("msc4140=on") != std::string::npos);

    const auto rpw = runtime::handle_slash_command("/powers", pol, store, rt, worker);
    PCHAT_EXPECT(rpw.handled);
    PCHAT_EXPECT(rpw.message.find("events=10") != std::string::npos);
    PCHAT_EXPECT(rpw.message.find("ban=75") != std::string::npos);
    PCHAT_EXPECT(rpw.message.find("@anton:progressive.chat=100") != std::string::npos);

    const auto rpl = runtime::handle_slash_command("/policy list", pol, store, rt, worker);
    PCHAT_EXPECT(rpl.handled && rpl.message.find("Policy rules (3)") != std::string::npos);
    const auto rpc1 = runtime::handle_slash_command("/policy check user @spammer42:evil.org", pol,
                                                    store, rt, worker);
    PCHAT_EXPECT(rpc1.handled && rpc1.message.find("Policy MATCH") != std::string::npos &&
                 rpc1.message.find("Known spammer") != std::string::npos);
    const auto rpc2 = runtime::handle_slash_command("/policy check user @alice:progressive.chat",
                                                    pol, store, rt, worker);
    PCHAT_EXPECT(rpc2.handled && rpc2.message.find("CLEAN") != std::string::npos);
    const auto rpa = runtime::handle_slash_command("/policy add user @bot*:spam.net Automated spam",
                                                   pol, store, rt, worker);
    PCHAT_EXPECT(rpa.handled && store.policy_rules.size() == 4u);
    const auto rpc3 = runtime::handle_slash_command("/policy check user @bot9:spam.net", pol, store,
                                                    rt, worker);
    PCHAT_EXPECT(rpc3.handled && rpc3.message.find("Policy MATCH") != std::string::npos);
  }

  // 3. M62 IRCv3 draft power commands (/irc react|reply|multiline) & BATCH roundtrip.
  {
    const auto irx =
        runtime::handle_slash_command("/irc react #prog msg-1 +1", pol, store, rt, worker);
    PCHAT_EXPECT(irx.handled && irx.message.find("+draft/react=+1") != std::string::npos &&
                 irx.message.find("+draft/reply=msg-1") != std::string::npos);
    const auto irep = runtime::handle_slash_command("/irc reply #prog msg-1 Looks great!", pol,
                                                    store, rt, worker);
    PCHAT_EXPECT(irep.handled && irep.message.find("+draft/reply=msg-1") != std::string::npos &&
                 irep.message.find("Looks great!") != std::string::npos);
    const auto iml = runtime::handle_slash_command(
        "/irc multiline #prog Line one | Line two | Line three", pol, store, rt, worker);
    PCHAT_EXPECT(iml.handled && iml.message.find("3 line(s), 5 frame(s)") != std::string::npos);

    const std::vector<std::string> ml_lines = {"Alpha", "Beta"};
    const auto frames = proto::irc::ircv3_session::build_multiline_batch("#prog", ml_lines, "mb1");
    PCHAT_EXPECT(frames.size() == 4u);
    PCHAT_EXPECT(frames[0].find("BATCH +mb1 draft/multiline #prog") == 0);
    PCHAT_EXPECT(frames[3].find("BATCH -mb1") == 0);
    // Feed batch with server prefix back into ircv3_session and verify combined multiline event.
    (void)rt.irc_sess.on_line(":irc.libera.chat " + frames[0], store);
    (void)rt.irc_sess.on_line("@batch=mb1;msgid=ml-ev1 :alice!u@h PRIVMSG #prog :Alpha\r\n", store);
    (void)rt.irc_sess.on_line("@batch=mb1 :alice!u@h PRIVMSG #prog :Beta\r\n", store);
    (void)rt.irc_sess.on_line(":irc.libera.chat " + frames[3], store);
    const auto *irc_tl = store.timeline_of("irc:irc.libera.chat/#prog");
    PCHAT_EXPECT(irc_tl != nullptr && !irc_tl->empty());
    PCHAT_EXPECT(irc_tl->back().body == "Alpha\nBeta");
  }

  // 4. M62 XMPP modern XEPs (/xmpp correct XEP-0308, retract XEP-0424, react XEP-0444) + roundtrip.
  {
    const auto xc = runtime::handle_slash_command(
        "/xmpp correct alice@progressive.chat xm-1 Fixed typo", pol, store, rt, worker);
    PCHAT_EXPECT(xc.handled && xc.message.find("urn:xmpp:message-correct:0") != std::string::npos);
    const auto xr = runtime::handle_slash_command(
        "/xmpp retract alice@progressive.chat xm-2", pol, store, rt, worker);
    PCHAT_EXPECT(xr.handled && xr.message.find("urn:xmpp:message-retract:1") != std::string::npos);
    const auto xrx = runtime::handle_slash_command(
        "/xmpp react alice@progressive.chat xm-1 fire", pol, store, rt, worker);
    PCHAT_EXPECT(xrx.handled && xrx.message.find("urn:xmpp:reactions:0") != std::string::npos);

    // Full inbound roundtrip via xmpp_session::ingest_xml.
    PCHAT_EXPECT(rt.xmpp_sess.ingest_xml(
        "<message from='alice@progressive.chat' to='anton@progressive.chat' id='xm-1' type='chat'><body>Orig</body></message>",
        store, 100));
    PCHAT_EXPECT(rt.xmpp_sess.ingest_xml(
        "<message from='alice@progressive.chat' to='anton@progressive.chat' id='xm-2' type='chat'><body>Delete me</body></message>",
        store, 200));

    auto inject_from = [](std::string st) {
      const auto p = st.find("to=");
      if (p != std::string::npos)
        st.insert(p, "from='alice@progressive.chat' ");
      return st;
    };
    PCHAT_EXPECT(rt.xmpp_sess.ingest_xml(
        inject_from(proto::xmpp::build_correction_stanza("anton@progressive.chat", "xm-1c", "xm-1",
                                                         "Fixed typo")),
        store, 300));
    PCHAT_EXPECT(rt.xmpp_sess.ingest_xml(
        inject_from(proto::xmpp::build_reaction_stanza("anton@progressive.chat", "xm-1r", "xm-1",
                                                       "fire")),
        store, 310));
    PCHAT_EXPECT(rt.xmpp_sess.ingest_xml(
        inject_from(proto::xmpp::build_retraction_stanza("anton@progressive.chat", "xm-2d", "xm-2")),
        store, 320));

    const auto *xtl = store.timeline_of("xmpp:alice@progressive.chat");
    PCHAT_EXPECT(xtl != nullptr && xtl->size() == 2u);
    PCHAT_EXPECT((*xtl)[0].body == "Fixed typo" && (*xtl)[0].edit_history.size() == 1u);
    PCHAT_EXPECT((*xtl)[0].reactions.size() == 1u && (*xtl)[0].reactions[0].key == "fire");
    PCHAT_EXPECT((*xtl)[1].kind == core::message_kind::redacted);
  }

  // 5. M62 Multi-step Workflows (/workflow) + Live Gemini SSE (HTTP req 2) + Recursion Guard + Vault v4.
  const auto tmp_vault = std::filesystem::temp_directory_path() / "pchat_m62_vault.pcv1";
  {
    (void)runtime::handle_slash_command(
        "/provider gemini " + srv.base_url() + " key-m62 gemini-2.5-flash", pol, store, rt, worker);
    const auto rws = runtime::handle_slash_command(
        "/workflow save prep /model gemini-2.5-pro ;; /system Be terse ;; "
        "/template save quick Summarize {{input}} ;; /template run quick m62.cc",
        pol, store, rt, worker);
    PCHAT_EXPECT(rws.handled && rws.message.find("4 step(s)") != std::string::npos);

    const auto rwr = runtime::handle_slash_command("/workflow run prep", pol, store, rt, worker);
    PCHAT_EXPECT(rwr.handled && rwr.message.find("Ran workflow 'prep'") != std::string::npos);
    PCHAT_EXPECT(rt.provider.model_id == "gemini-2.5-pro");
    PCHAT_EXPECT(rt.custom_system_prompt == "Be terse");
    const auto [ok_wf, dn_wf] = wait_agent_done();
    PCHAT_EXPECT(ok_wf && dn_wf.error.empty());

    // Recursion guard stops self-referential workflows cleanly.
    (void)runtime::handle_slash_command("/workflow save loop /workflow run loop", pol, store, rt,
                                        worker);
    const auto rloop = runtime::handle_slash_command("/workflow run loop", pol, store, rt, worker);
    PCHAT_EXPECT(rloop.handled && rloop.message.find("recursion limit") != std::string::npos);

    // Vault v4 persistence roundtrip for workflows_json.
    const auto snap = rt.capture_snapshot(nullptr, &store);
    PCHAT_EXPECT(store::save_encrypted_vault_file(tmp_vault, snap, "m62-pass"));
    const auto loaded = store::load_encrypted_vault_file(tmp_vault, "m62-pass");
    PCHAT_EXPECT(loaded.has_value());
    runtime::runtime_state rt2;
    rt2.apply_snapshot(*loaded, nullptr, nullptr);
    PCHAT_EXPECT(rt2.workflows.size() == 2u);
    PCHAT_EXPECT(rt2.workflows.find("prep") != nullptr &&
                 rt2.workflows.find("prep")->steps.size() == 4u);

    const auto doc = rt.run_doctor_diagnostics(store, nullptr);
    PCHAT_EXPECT(doc.find("\"workflows\":2") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"policy_rules\":4") != std::string::npos);

    const auto rwd = runtime::handle_slash_command("/workflow delete loop", pol, store, rt, worker);
    PCHAT_EXPECT(rwd.handled && rt.workflows.size() == 1u);

    std::error_code ec;
    std::filesystem::remove(tmp_vault, ec);
  }

  worker.stop();
  srv.stop();

  // 6. Verify all 3 captured wire HTTP requests.
  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 3u);
  PCHAT_EXPECT(reqs[0].method == "GET" && reqs[0].path == "/_matrix/client/versions");
  PCHAT_EXPECT(reqs[1].method == "GET" && reqs[1].path == "/_matrix/client/v3/capabilities");
  PCHAT_EXPECT(reqs[2].method == "POST" &&
               reqs[2].path == "/v1beta/models/gemini-2.5-pro:streamGenerateContent?alt=sse");
  PCHAT_EXPECT(reqs[2].body.find("Summarize m62.cc") != std::string::npos);
  PCHAT_EXPECT(reqs[2].body.find("Be terse") != std::string::npos);

  // 7. Autocomplete & Native C ABI pchat_ios_workflows_json.
  {
    auto has_cmd = [&](std::string_view prefix, std::string_view expected) {
      const auto ac = core::autocomplete::complete_composer_input(prefix, store, &pol);
      for (const auto &it : ac.items)
        if (it.insert_text == expected)
          return true;
      return false;
    };
    PCHAT_EXPECT(has_cmd("/server-i", "/server-info"));
    PCHAT_EXPECT(has_cmd("/polic", "/policy"));
    PCHAT_EXPECT(has_cmd("/powe", "/powers"));
    PCHAT_EXPECT(has_cmd("/workf", "/workflow"));

    pchat_ios_engine_init();
    pchat_ios_submit_input("/workflow save daily /status ;; /usage");
    const std::string wf_json = pchat_ios_workflows_json();
    PCHAT_EXPECT(wf_json.find("\"name\":\"daily\"") != std::string::npos);
    PCHAT_EXPECT(wf_json.find("\"/status\"") != std::string::npos);
    PCHAT_EXPECT(wf_json.find("\"/usage\"") != std::string::npos);
  }

  return pchat::test::finish("m61_m62");
}
