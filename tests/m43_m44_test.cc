// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 43 + Milestone 44 test suite:
//   * M43: MSC3440 thread indexer (/threads, /thread focus/close/offline-queue),
//          persistent room drafts (/draft), exponential backoff outbox queue,
//          Vault v4 + timeline cache v2 persistence, and live Matrix outbox auto-flush
//   * M44: Progressive Browser multi-tab persistence, back/forward history, zero-JS
//          HTML-to-Markdown Reader Mode (/browser tab|reader|history|share),
//          bi-directional JSON-RPC 2.0 Ecosystem IPC (chat.open_url_in_browser,
//          browser.share_to_room, radio.share_now_playing), and native C ABI parity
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

export module pchat.test.m43_m44;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.store.vault;
import pchat.wm.layout;
import pchat.wm.ecosystem;
import pchat.applets.browser;
import pchat.net.proxy;
import pchat.net.http;
import pchat.proto.matrix;
import pchat.proto.matrix.client;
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

class mock_m43_m44_server {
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

  ~mock_m43_m44_server() { stop(); }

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
        std::string resp_body = R"({"event_id":"$m43-ev-)" + std::to_string(i + 1) + R"("})";
        if (path == "/reader-doc") {
          ctype = "text/html; charset=utf-8";
          resp_body =
              "<!doctype html><html><head><title>Pure C++26 Reader</title>"
              "<script>evil();</script></head><body>"
              "<h1>Main Heading</h1>"
              "<h2>Section &amp; Details</h2>"
              "<p>Zero JS engine needed.</p>"
              "<ul><li>Fast</li><li>Private</li></ul>"
              "<p><a href=\"/next\">Next Page</a></p>"
              "</body></html>";
        }
        const std::string http_resp = "HTTP/1.1 200 OK\r\nContent-Type: " + ctype +
                                      "\r\nContent-Length: " + std::to_string(resp_body.size()) +
                                      "\r\nConnection: close\r\n\r\n" + resp_body;
        (void)::send(c, http_resp.data(), static_cast<int>(http_resp.size()), 0);
      }
      close_native(c);
    }
  }
};

void test_m43_threads_drafts_and_outbox_persistence() {
  const auto tmp_dir =
      std::filesystem::temp_directory_path() /
      ("pchat_m43_test_" +
       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  std::error_code ec;
  std::filesystem::create_directories(tmp_dir, ec);
  const std::string vault_file = (tmp_dir / "m43_session.pcv1").generic_string();

  const core::room_id rid{"!eng:progressive.chat"};
  {
    core::chat_store store;
    core::room_summary rs;
    rs.id = rid;
    rs.protocol = core::protocol_kind::matrix;
    rs.name = "Engineering";
    store.rooms.push_back(rs);
    store.active_room = rid;

    auto push_ev = [&](std::string id, std::string sender, std::string body, core::moment ts,
                       std::optional<core::thread_id> thr = std::nullopt) {
      core::timeline_event ev;
      ev.id = core::event_id{std::move(id)};
      ev.room = rid;
      ev.sender = core::user_id{std::move(sender)};
      ev.sender_display_name = ev.sender.value;
      ev.body = std::move(body);
      ev.origin_server_ts = ts;
      ev.thread_root = std::move(thr);
      store.append_event(std::move(ev));
    };

    push_ev("$root1", "@alice:progressive.chat", "Design RFC", 1000);
    push_ev("$r1a", "@bob:progressive.chat", "Looks solid", 1100, core::thread_id{"$root1"});
    push_ev("$r1b", "@carol:progressive.chat", "Ship it", 1200, core::thread_id{"$root1"});
    push_ev("$root2", "@dave:progressive.chat", "Release checklist", 2000);
    push_ev("$r2a", "@alice:progressive.chat", "CI green", 2500, core::thread_id{"$root2"});

    const auto threads = store.list_threads(rid.value);
    PCHAT_EXPECT(threads.size() == 2u);
    PCHAT_EXPECT(threads[0].root_event_id.value == "$root2" && threads[0].reply_count == 1u &&
                 threads[0].participants.size() == 2u);
    PCHAT_EXPECT(threads[1].root_event_id.value == "$root1" && threads[1].reply_count == 2u &&
                 threads[1].participants.size() == 3u);
    PCHAT_EXPECT(store.thread_events(rid.value, "$root1").size() == 3u);

    wm::workspace_manager wm;
    runtime::runtime_state rt;
    runtime::live_worker worker;

    const auto th_list = runtime::handle_slash_command("/threads", rid, store, rt, worker, &wm);
    PCHAT_EXPECT(th_list.handled && th_list.message.find("$root1[2r/3p:") != std::string::npos);
    PCHAT_EXPECT(th_list.message.find("$root2[1r/2p:") != std::string::npos);

    const auto th_focus =
        runtime::handle_slash_command("/thread $root1", rid, store, rt, worker, &wm);
    PCHAT_EXPECT(th_focus.handled && store.active_thread.has_value() &&
                 store.active_thread->value == "$root1");
    const auto th_close =
        runtime::handle_slash_command("/thread close", rid, store, rt, worker, &wm);
    PCHAT_EXPECT(th_close.handled && !store.active_thread.has_value());

    // Persistent room draft.
    const auto dr_set =
        runtime::handle_slash_command("/draft set Work in progress", rid, store, rt, worker, &wm);
    PCHAT_EXPECT(dr_set.handled && store.draft_of(rid.value) == "Work in progress");
    PCHAT_EXPECT(store.find_room(rid.value)->has_draft);

    // Offline queueing: 1 MSC3440 thread reply + 1 regular message.
    const auto q_thr = runtime::handle_slash_command(
        "/thread $root1 Offline thread follow-up", rid, store, rt, worker, &wm);
    PCHAT_EXPECT(q_thr.handled && q_thr.message.find("Queued offline") != std::string::npos);
    const auto q_msg = runtime::handle_slash_command(
        "/outbox queue Offline regular message", rid, store, rt, worker, &wm);
    PCHAT_EXPECT(q_msg.handled && rt.outbox.size() == 2u);

    // Verify exponential backoff doubling & clamping.
    store::outbox_queue bo;
    PCHAT_EXPECT(bo.enqueue({"tx-b", rid, "hi", 100, 0, 100}));
    PCHAT_EXPECT(bo.mark_retry_exponential("tx-b", 1000, 2000, 10000) == 2000);
    PCHAT_EXPECT(bo.mark_retry_exponential("tx-b", 3000, 2000, 10000) == 4000);
    PCHAT_EXPECT(bo.mark_retry_exponential("tx-b", 7000, 2000, 10000) == 8000);
    PCHAT_EXPECT(bo.mark_retry_exponential("tx-b", 15000, 2000, 10000) == 10000);

    // Save entire session (Vault v4 + timeline cache v2).
    const auto saved = runtime::handle_slash_command(
        "/session save " + vault_file + " m43-pass", rid, store, rt, worker, &wm);
    PCHAT_EXPECT(saved.handled && saved.message.find("OK") != std::string::npos);
  }

  // Cold-restart into fresh store & runtime, verify outbox + drafts + thread_root restored, then flush live!
  {
    core::chat_store store2;
    wm::workspace_manager wm2;
    runtime::runtime_state rt2;
    runtime::live_worker worker2;

    const auto res = runtime::handle_slash_command(
        "/session restore " + vault_file + " m43-pass", rid, store2, rt2, worker2, &wm2);
    PCHAT_EXPECT(res.handled && res.message.find("restored") != std::string::npos);
    PCHAT_EXPECT(rt2.outbox.size() == 2u);
    PCHAT_EXPECT(store2.draft_of(rid.value) == "Work in progress");
    PCHAT_EXPECT(store2.find_room(rid.value) != nullptr && store2.find_room(rid.value)->has_draft);
    const auto threads2 = store2.list_threads(rid.value);
    PCHAT_EXPECT(threads2.size() == 2u);

    // Come online and flush both queued items against live HTTP loopback server.
    mock_m43_m44_server srv;
    PCHAT_EXPECT(srv.start(2u));
    rt2.matrix.connected = true;
    rt2.matrix.homeserver = srv.base_url();
    rt2.matrix.user = core::user_id{"@anton:progressive.chat"};
    rt2.matrix.access_token = "syt_m43_flush";

    const auto fl = runtime::handle_slash_command("/outbox flush", rid, store2, rt2, worker2, &wm2);
    PCHAT_EXPECT(fl.handled && fl.message.find("dispatched 2 item(s)") != std::string::npos);

    bool got_thread_notice = false;
    bool got_msg_sent = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while ((!got_thread_notice || !got_msg_sent) && std::chrono::steady_clock::now() < deadline) {
      for (auto &ev : worker2.drain_events()) {
        if (auto *n = std::get_if<runtime::ev_notice>(&ev)) {
          if (n->text.find("thread reply") != std::string::npos)
            got_thread_notice = true;
        } else if (auto *s = std::get_if<runtime::ev_matrix_sent>(&ev)) {
          PCHAT_EXPECT(s->error.empty());
          PCHAT_EXPECT(rt2.outbox.acknowledge(s->txn_id));
          got_msg_sent = true;
        }
      }
      if (!got_thread_notice || !got_msg_sent)
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    srv.stop();
    PCHAT_EXPECT(got_thread_notice && got_msg_sent);
    PCHAT_EXPECT(rt2.outbox.size() == 0u);

    const auto reqs = srv.requests();
    PCHAT_EXPECT(reqs.size() == 2u);
    PCHAT_EXPECT(reqs[0].method == "PUT" && reqs[0].body.find("\"m.thread\"") != std::string::npos &&
                 reqs[0].body.find("$root1") != std::string::npos);
    PCHAT_EXPECT(reqs[1].method == "PUT" &&
                 reqs[1].body.find("Offline regular message") != std::string::npos);
  }

  std::filesystem::remove_all(tmp_dir, ec);
}

void test_m44_browser_tabs_reader_mode_and_ecosystem_ipc() {
  const auto tmp_dir =
      std::filesystem::temp_directory_path() /
      ("pchat_m44_test_" +
       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  std::error_code ec;
  std::filesystem::create_directories(tmp_dir, ec);
  const std::string vault_file = (tmp_dir / "m44_browser.pcv1").generic_string();

  mock_m43_m44_server srv;
  PCHAT_EXPECT(srv.start(3u));

  core::chat_store store;
  const core::room_id rid{"!hq:progressive.chat"};
  core::room_summary rs;
  rs.id = rid;
  rs.protocol = core::protocol_kind::matrix;
  rs.name = "HQ";
  store.rooms.push_back(rs);

  runtime::runtime_state rt;
  runtime::live_worker worker;
  const std::string doc_url = srv.base_url() + "/reader-doc";

  // 1. Bi-directional Ecosystem IPC: chat.open_url_in_browser opens a new tab and fetches HTML.
  const auto eco_open = runtime::handle_slash_command(
      "/ecosystem open " + doc_url + " new", rid, store, rt, worker);
  PCHAT_EXPECT(eco_open.handled &&
               eco_open.message.find("chat.open_url_in_browser") != std::string::npos);
  PCHAT_EXPECT(rt.browser.tabs().size() == 2u);
  PCHAT_EXPECT(rt.ecosystem.pending_event_count() == 1u);

  // Verify JSON-RPC 2.0 event envelope encode/decode roundtrip.
  const std::string encoded_ev =
      wm::ecosystem::encode_ipc_event(rt.ecosystem.pending_events().front());
  const auto decoded_ev = wm::ecosystem::decode_ipc_event(encoded_ev);
  PCHAT_EXPECT(decoded_ev.has_value() && decoded_ev->method == "chat.open_url_in_browser" &&
               decoded_ev->source_applet == "progressive-chat" &&
               decoded_ev->target_applet == "progressive-browser");

  bool page_loaded = false;
  const auto dl1 = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (!page_loaded && std::chrono::steady_clock::now() < dl1) {
    for (auto &ev : worker.drain_events()) {
      if (auto *bl = std::get_if<runtime::ev_browser_loaded>(&ev)) {
        PCHAT_EXPECT(bl->error.empty());
        rt.browser.on_http_loaded(bl->url, bl->status, bl->html, bl->error);
        page_loaded = true;
      }
    }
    if (!page_loaded)
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  PCHAT_EXPECT(page_loaded);

  // 2. Pure C++26 HTML-to-Markdown Reader Mode & history/tab inspection.
  const auto reader = runtime::handle_slash_command("/browser reader", rid, store, rt, worker);
  PCHAT_EXPECT(reader.handled);
  PCHAT_EXPECT(reader.message.find("# Pure C++26 Reader") != std::string::npos);
  PCHAT_EXPECT(reader.message.find("# Main Heading") != std::string::npos);
  PCHAT_EXPECT(reader.message.find("## Section & Details") != std::string::npos);
  PCHAT_EXPECT(reader.message.find("- Fast") != std::string::npos);
  PCHAT_EXPECT(reader.message.find("[Next Page](" + srv.base_url() + "/next)") !=
               std::string::npos);
  PCHAT_EXPECT(reader.message.find("evil") == std::string::npos);

  const auto hist = runtime::handle_slash_command("/browser history", rid, store, rt, worker);
  PCHAT_EXPECT(hist.handled && hist.message.find(doc_url) != std::string::npos);
  const auto tlist = runtime::handle_slash_command("/browser tab list", rid, store, rt, worker);
  PCHAT_EXPECT(tlist.handled && tlist.message.find("Browser tabs (2)") != std::string::npos);

  // Persist multi-tab + history state through Vault v4 and verify restore into fresh runtime.
  PCHAT_EXPECT(store::save_encrypted_vault_file(vault_file, rt.capture_snapshot(nullptr, &store),
                                                "m44-pass"));
  const auto snap = store::load_encrypted_vault_file(vault_file, "m44-pass");
  PCHAT_EXPECT(snap.has_value());
  runtime::runtime_state rt_restored;
  rt_restored.apply_snapshot(*snap);
  PCHAT_EXPECT(rt_restored.browser.tabs().size() == 2u);
  PCHAT_EXPECT(rt_restored.browser.active_tab_index() == 1u);
  PCHAT_EXPECT(rt_restored.browser.active_tab()->url == doc_url);
  PCHAT_EXPECT(rt_restored.browser.active_tab()->history.size() == 2u);

  // 3. Live Ecosystem IPC shares: browser.share_to_room (MSC4095) + radio.share_now_playing.
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};
  rt.matrix.access_token = "syt_m44_share";

  const auto bsh =
      runtime::handle_slash_command("/browser share Must read", rid, store, rt, worker);
  PCHAT_EXPECT(bsh.handled && bsh.message.find("MSC4095") != std::string::npos);

  PCHAT_EXPECT(
      runtime::handle_slash_command("/radio icy Artist - C++26 Groove", rid, store, rt, worker)
          .handled);
  const auto rsh = runtime::handle_slash_command("/radio share", rid, store, rt, worker);
  PCHAT_EXPECT(rsh.handled && rsh.message.find("Ecosystem IPC") != std::string::npos);

  const auto eco_evs = runtime::handle_slash_command("/ecosystem events", rid, store, rt, worker);
  PCHAT_EXPECT(eco_evs.handled);
  PCHAT_EXPECT(eco_evs.message.find("browser.share_to_room") != std::string::npos);
  PCHAT_EXPECT(eco_evs.message.find("radio.share_now_playing") != std::string::npos);

  bool got_bsh = false;
  bool got_rsh = false;
  const auto dl2 = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while ((!got_bsh || !got_rsh) && std::chrono::steady_clock::now() < dl2) {
    for (auto &ev : worker.drain_events()) {
      if (auto *n = std::get_if<runtime::ev_notice>(&ev)) {
        if (n->text.find("Shared MSC4095 preview") != std::string::npos)
          got_bsh = true;
      } else if (auto *s = std::get_if<runtime::ev_matrix_sent>(&ev)) {
        PCHAT_EXPECT(s->error.empty());
        got_rsh = true;
      }
    }
    if (!got_bsh || !got_rsh)
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  srv.stop();
  PCHAT_EXPECT(got_bsh && got_rsh);

  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 3u);
  PCHAT_EXPECT(reqs[0].method == "GET" && reqs[0].path == "/reader-doc");
  PCHAT_EXPECT(reqs[1].method == "PUT" &&
               reqs[1].body.find("org.matrix.msc4095.url_previews") != std::string::npos &&
               reqs[1].body.find("Pure C++26 Reader") != std::string::npos);
  PCHAT_EXPECT(reqs[2].method == "PUT" &&
               reqs[2].body.find("[Progressive Radio]") != std::string::npos &&
               reqs[2].body.find("Artist - C++26 Groove") != std::string::npos);

  std::filesystem::remove_all(tmp_dir, ec);
}

void test_m43_m44_native_c_abi_parity() {
  pchat_ios_engine_init();
  pchat_ios_select_room(0);
  pchat_ios_submit_input("/outbox clear");
  pchat_ios_submit_input("/outbox queue Native C ABI offline test");
  PCHAT_EXPECT(std::string_view(pchat_ios_outbox_summary()).find("Outbox: 1 queued") !=
               std::string_view::npos);

  pchat_ios_submit_input("/thread $init-1 Native C ABI thread reply");
  const std::string th_json = pchat_ios_threads_json();
  const auto doc = core::json::parse(th_json);
  PCHAT_EXPECT(doc.has_value() && doc->int_at("count", 0) >= 1);
  PCHAT_EXPECT(th_json.find("$init-1") != std::string::npos);

  const std::string reader_md = pchat_ios_browser_reader_markdown();
  PCHAT_EXPECT(reader_md.find("# Progressive Browser") != std::string::npos);
  PCHAT_EXPECT(reader_md.find("## Links") != std::string::npos);

  pchat_ios_submit_input("/outbox clear");
}

}  // namespace

extern "C++" int main() {
  wsa_guard wsa;
  test_m43_threads_drafts_and_outbox_persistence();
  test_m44_browser_tabs_reader_mode_and_ecosystem_ipc();
  test_m43_m44_native_c_abi_parity();
  return 0;
}
