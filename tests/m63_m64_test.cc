// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 63 + Milestone 64 test suite:
//   * M63: Cross-platform Voyage sed substitution (s/old/new/[gi]) with live Matrix m.replace,
//          /go fuzzy room switcher + silent m.read.private receipt, and matrix.to permalink /link
//   * M64: Quasi-WM named workspace presets (/wm preset save|load|list|delete + Vault v4),
//          Hermes pinned memory injection into live Gemini SSE + /memory pin|unpin|delete|export,
//          /doctor diagnostics, autocomplete, and Native C ABI pchat_ios_wm_presets_json / memory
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

export module pchat.test.m63_m64;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.core.markdown;
import pchat.core.autocomplete;
import pchat.store.vault;
import pchat.net.proxy;
import pchat.net.http;
import pchat.proto.matrix;
import pchat.proto.matrix.client;
import pchat.wm.layout;
import pchat.agent.harness;
import pchat.agent.wire;
import pchat.agent.client;
import pchat.agent.protocols;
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

class mock_m63_m64_http_server {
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

  ~mock_m63_m64_http_server() { stop(); }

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
        std::string resp_body = R"({"event_id":"$ed63"})";
        if (path.find(":streamGenerateContent") != std::string::npos) {
          ctype = "text/event-stream";
          resp_body =
              "data: {\"candidates\":[{\"content\":{\"role\":\"model\",\"parts\":[{\"text\":\"Pinned OK\"}]},\"finishReason\":\"STOP\"}],\"usageMetadata\":{\"promptTokenCount\":70,\"candidatesTokenCount\":25}}\n\n";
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
  const core::room_id dev{"!dev:progressive.chat"};
  const core::room_id ops{"!ops:progressive.chat"};
  {
    core::room_summary r1;
    r1.id = dev;
    r1.name = "Dev Core";
    r1.canonical_alias = "#dev:progressive.chat";
    r1.protocol = core::protocol_kind::matrix;
    store.rooms.push_back(std::move(r1));

    core::room_summary r2;
    r2.id = ops;
    r2.name = "Ops Alerts";
    r2.protocol = core::protocol_kind::matrix;
    r2.unread_count = 3;
    store.rooms.push_back(std::move(r2));
    store.active_room = dev;

    core::timeline_event e1;
    e1.id = core::event_id{"$ev63"};
    e1.room = dev;
    e1.sender = core::user_id{"@anton:progressive.chat"};
    e1.sender_display_name = "You";
    e1.body = "helo world, helo C++26";
    e1.outgoing = true;
    store.append_event(std::move(e1));

    core::timeline_event e2;
    e2.id = core::event_id{"$ops1"};
    e2.room = ops;
    e2.sender = core::user_id{"@alice:progressive.chat"};
    e2.sender_display_name = "Alice";
    e2.body = "All systems nominal";
    store.append_event(std::move(e2));
  }

  mock_m63_m64_http_server srv;
  PCHAT_EXPECT(srv.start(3));

  runtime::runtime_state rt;
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};
  rt.matrix.access_token = "tok-m63";
  rt.matrix.device_id = "PCHAT63";

  runtime::live_worker worker;
  wm::workspace_manager wm_mgr;
  wm_mgr.reset_single(wm::applet_kind::chat_timeline, "Chat", dev.value);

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

  // 1. M63 Sed substitution (HTTP req 0), /go quick switcher (HTTP req 1), & /link matrix.to.
  {
    const auto sed_r = runtime::try_handle_sed_substitution("s/helo/hello/g", dev, store, rt, worker);
    PCHAT_EXPECT(sed_r.handled);
    PCHAT_EXPECT(sed_r.message.find("hello world, hello C++26") != std::string::npos);
    const auto *tl = store.timeline_of(dev.value);
    PCHAT_EXPECT(tl != nullptr && (*tl)[0].body == "hello world, hello C++26");
    PCHAT_EXPECT((*tl)[0].edit_history.size() == 1u);
    const auto evs_ed = wait_events(1);
    PCHAT_EXPECT(evs_ed.size() == 1u);
    const auto *ned = std::get_if<runtime::ev_notice>(&evs_ed[0]);
    PCHAT_EXPECT(ned != nullptr && !ned->is_error && ned->text.find("$ed63") != std::string::npos);

    const auto rlnk = runtime::handle_slash_command("/link $ev63", dev, store, rt, worker, &wm_mgr);
    PCHAT_EXPECT(rlnk.handled && rlnk.message.find("https://matrix.to/#/") != std::string::npos);
    const auto parsed = proto::matrix::parse_matrix_to_permalink(
        "https://matrix.to/#/%21dev%3Aprogressive.chat/%24ev63?via=progressive.chat");
    PCHAT_EXPECT(parsed.valid && parsed.room_id_or_alias == "!dev:progressive.chat");
    PCHAT_EXPECT(parsed.event_id == "$ev63");
    PCHAT_EXPECT(parsed.via.size() == 1u && parsed.via[0] == "progressive.chat");
    const auto rlp = runtime::handle_slash_command(
        "/link parse https://matrix.to/#/%23dev%3Aprogressive.chat/%24ev63?via=progressive.chat",
        dev, store, rt, worker, &wm_mgr);
    PCHAT_EXPECT(rlp.handled && rlp.message.find("#dev:progressive.chat") != std::string::npos &&
                 rlp.message.find("$ev63") != std::string::npos);

    const auto rgo = runtime::handle_slash_command("/go ops", dev, store, rt, worker, &wm_mgr);
    PCHAT_EXPECT(rgo.handled && store.active_room.has_value() && *store.active_room == ops);
    PCHAT_EXPECT(store.find_room(ops.value)->unread_count == 0u);
    // Give background worker brief moment to dispatch the silent m.read.private receipt (HTTP req 1).
    const auto wait_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (srv.requests().size() < 2u && std::chrono::steady_clock::now() < wait_deadline)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    PCHAT_EXPECT(srv.requests().size() == 2u);
  }

  // 2. M64 Quasi-WM Named Presets & Hermes Pinned Memory Injection (HTTP req 2) + Vault v4.
  const auto tmp_ws = std::filesystem::temp_directory_path() / "pchat_m64_ws";
  const auto tmp_vault = std::filesystem::temp_directory_path() / "pchat_m64_vault.pcv1";
  {
    std::error_code ec;
    std::filesystem::remove_all(tmp_ws, ec);
    std::filesystem::create_directories(tmp_ws, ec);
    rt.executor.set_workspace(tmp_ws);

    // Save single-pane preset, split into 2 panes, save dual preset, load single preset back.
    const auto ps1 =
        runtime::handle_slash_command("/wm preset save focus", dev, store, rt, worker, &wm_mgr);
    PCHAT_EXPECT(ps1.handled && wm_mgr.leaf_count() == 1u);
    (void)wm_mgr.split_pane(wm_mgr.focused_pane(), wm::split_axis::horizontal, 0.5f,
                            wm::applet_kind::agent_session, "Agent", "agent:main");
    PCHAT_EXPECT(wm_mgr.leaf_count() == 2u);
    const auto ps2 =
        runtime::handle_slash_command("/wm preset save coding", dev, store, rt, worker, &wm_mgr);
    PCHAT_EXPECT(ps2.handled && wm_mgr.presets().size() == 2u);
    const auto pl1 =
        runtime::handle_slash_command("/wm preset load focus", dev, store, rt, worker, &wm_mgr);
    PCHAT_EXPECT(pl1.handled && wm_mgr.leaf_count() == 1u);
    const auto pl2 =
        runtime::handle_slash_command("/wm preset load coding", dev, store, rt, worker, &wm_mgr);
    PCHAT_EXPECT(pl2.handled && wm_mgr.leaf_count() == 2u);

    // Hermes memory save, pin, export to sandbox, and live Gemini injection.
    (void)runtime::handle_slash_command("/memory save arch Always zero Rust pure C++26", dev, store,
                                        rt, worker, &wm_mgr);
    (void)runtime::handle_slash_command("/memory save note Throwaway note", dev, store, rt, worker,
                                        &wm_mgr);
    const auto rpin =
        runtime::handle_slash_command("/memory pin arch", dev, store, rt, worker, &wm_mgr);
    PCHAT_EXPECT(rpin.handled && rt.memory.pinned_entries().size() == 1u);

    const auto rexp = runtime::handle_slash_command("/memory export junk/mem.md", dev, store, rt,
                                                    worker, &wm_mgr);
    PCHAT_EXPECT(rexp.handled && rexp.message.find("Exported Hermes memory") != std::string::npos);
    {
      std::ifstream ifs(tmp_ws / "junk" / "mem.md", std::ios::binary);
      PCHAT_EXPECT(ifs.good());
      const std::string content((std::istreambuf_iterator<char>(ifs)),
                                std::istreambuf_iterator<char>());
      PCHAT_EXPECT(content.find("[PINNED]") != std::string::npos);
      PCHAT_EXPECT(content.find("Always zero Rust pure C++26") != std::string::npos);
    }

    (void)runtime::handle_slash_command(
        "/provider gemini " + srv.base_url() + " key-m64 gemini-2.5-flash", dev, store, rt, worker);
    (void)runtime::handle_slash_command("/template save check Check {{input}}", dev, store, rt,
                                        worker);
    const auto rtr =
        runtime::handle_slash_command("/template run check main.cc", dev, store, rt, worker);
    PCHAT_EXPECT(rtr.handled);
    const auto [ok_ai, dn_ai] = wait_agent_done();
    PCHAT_EXPECT(ok_ai && dn_ai.error.empty());

    // Vault v4 roundtrip for wm_presets_json and Hermes pinned memory flag.
    const auto snap = rt.capture_snapshot(&wm_mgr, &store);
    PCHAT_EXPECT(store::save_encrypted_vault_file(tmp_vault, snap, "m64-pass"));
    const auto loaded = store::load_encrypted_vault_file(tmp_vault, "m64-pass");
    PCHAT_EXPECT(loaded.has_value());
    runtime::runtime_state rt2;
    wm::workspace_manager wm2;
    rt2.apply_snapshot(*loaded, &wm2, nullptr);
    PCHAT_EXPECT(wm2.presets().size() == 2u);
    PCHAT_EXPECT(rt2.memory.pinned_entries().size() == 1u);
    PCHAT_EXPECT(rt2.memory.pinned_entries()[0]->key == "arch");

    const auto doc = rt.run_doctor_diagnostics(store, &wm_mgr);
    PCHAT_EXPECT(doc.find("\"wm_presets\":2") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"hermes_pinned_memories\":1") != std::string::npos);

    (void)runtime::handle_slash_command("/memory unpin arch", dev, store, rt, worker, &wm_mgr);
    PCHAT_EXPECT(rt.memory.pinned_entries().empty());
    (void)runtime::handle_slash_command("/memory delete note", dev, store, rt, worker, &wm_mgr);
    PCHAT_EXPECT(rt.memory.memory_count() == 1u);
    (void)runtime::handle_slash_command("/wm preset delete focus", dev, store, rt, worker, &wm_mgr);
    PCHAT_EXPECT(wm_mgr.presets().size() == 1u);

    std::filesystem::remove(tmp_vault, ec);
    std::filesystem::remove_all(tmp_ws, ec);
  }

  worker.stop();
  srv.stop();

  // 3. Verify all 3 captured wire HTTP requests.
  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 3u);
  PCHAT_EXPECT(reqs[0].method == "PUT" &&
               reqs[0].path.find("/_matrix/client/v3/rooms/%21dev%3Aprogressive.chat/send/m.room.message/ed-") == 0);
  PCHAT_EXPECT(reqs[0].body.find("\"m.replace\"") != std::string::npos);
  PCHAT_EXPECT(reqs[0].body.find("hello world, hello C++26") != std::string::npos);

  PCHAT_EXPECT(reqs[1].method == "POST" &&
               reqs[1].path == "/_matrix/client/v3/rooms/%21ops%3Aprogressive.chat/receipt/m.read.private/%24ops1");

  PCHAT_EXPECT(reqs[2].method == "POST" &&
               reqs[2].path == "/v1beta/models/gemini-2.5-flash:streamGenerateContent?alt=sse");
  PCHAT_EXPECT(reqs[2].body.find("[Pinned Hermes Memory]") != std::string::npos);
  PCHAT_EXPECT(reqs[2].body.find("Always zero Rust pure C++26") != std::string::npos);
  PCHAT_EXPECT(reqs[2].body.find("Throwaway note") == std::string::npos);

  // 4. Autocomplete & Native C ABI pchat_ios_wm_presets_json / pchat_ios_memory_json.
  {
    auto has_cmd = [&](std::string_view prefix, std::string_view expected) {
      const auto ac = core::autocomplete::complete_composer_input(prefix, store, &dev);
      for (const auto &it : ac.items)
        if (it.insert_text == expected)
          return true;
      return false;
    };
    PCHAT_EXPECT(has_cmd("/go", "/go"));
    PCHAT_EXPECT(has_cmd("/lin", "/link"));

    pchat_ios_engine_init();
    pchat_ios_submit_input("/wm preset save tablet");
    const std::string wmp = pchat_ios_wm_presets_json();
    PCHAT_EXPECT(wmp.find("\"tablet\"") != std::string::npos);

    pchat_ios_submit_input("/memory save pref Dark Cyan");
    pchat_ios_submit_input("/memory pin pref");
    const std::string memj = pchat_ios_memory_json();
    PCHAT_EXPECT(memj.find("\"key\":\"pref\"") != std::string::npos);
    PCHAT_EXPECT(memj.find("\"pinned\":true") != std::string::npos);
  }

  return pchat::test::finish("m63_m64");
}
