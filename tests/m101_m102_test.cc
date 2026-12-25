// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 101 + Milestone 102 (59th Headless C++26 CTest Suite):
//   * M101: Live Cross-Protocol Relay Dispatch (`/relay dispatch|stats` with HTTP loopback
//           Matrix send + anti-loop accounting), Matrix `/sync` Latency & Exponential Backoff
//           Telemetry (`/sync-stats`), and Sandboxed Full Room JSON Backup (`/room-backup`)
//   * M102: Real-Time Agent Tool Execution Telemetry (`/tool-stats [reset|json]`),
//           Cordis-Guarded Agentic Execution Playbooks (`/playbook create|list|show|dry-run|
//           run|delete` + PCV1 Vault v4 persistence), `/doctor`, `/` autocomplete, and
//           Native C ABI (`pchat_ios_tool_stats_json`, `pchat_ios_playbooks_json`)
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

export module pchat.test.m101_m102;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.net.http;
import pchat.store.vault;
import pchat.proto.matrix.client;
import pchat.agent.executor;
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

class mock_m101_http_server {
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

  ~mock_m101_http_server() { stop(); }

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
        const std::string resp_body = R"({"event_id":"$relayed101"})";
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

  // 1. M101: Live Cross-Protocol Relay Dispatch over HTTP Loopback + Anti-Loop Accounting
  mock_m101_http_server srv;
  PCHAT_EXPECT(srv.start(1));

  core::chat_store store;
  const core::room_id src_irc{"#irc-src:net"};
  const core::room_id dst_mx{"!dst101:progressive.chat"};
  {
    core::room_summary rs_irc;
    rs_irc.id = src_irc;
    rs_irc.name = "#irc-src";
    rs_irc.protocol = core::protocol_kind::irc;
    store.rooms.push_back(std::move(rs_irc));

    core::room_summary rs_mx;
    rs_mx.id = dst_mx;
    rs_mx.name = "Target Matrix Room";
    rs_mx.canonical_alias = "#dst:ex";
    rs_mx.protocol = core::protocol_kind::matrix;
    rs_mx.encryption = core::encryption_state::verified;
    rs_mx.members["@anton:ex"] = "Anton";
    rs_mx.pinned_events.push_back(core::event_id{"$pin1"});
    store.rooms.push_back(std::move(rs_mx));
    store.active_room = dst_mx;
  }

  const std::filesystem::path tmp_ws =
      std::filesystem::temp_directory_path() / "pchat_m101_m102_ws";
  std::error_code ec;
  std::filesystem::remove_all(tmp_ws, ec);
  std::filesystem::create_directories(tmp_ws, ec);
  {
    std::ofstream f(tmp_ws / "hello.txt", std::ios::binary);
    f << "Progressive Chat M101-M102\n";
  }

  runtime::runtime_state rt;
  rt.executor.set_workspace(tmp_ws);
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.access_token = "tok101";
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};

  runtime::live_worker worker;

  const auto add_rel = runtime::handle_slash_command(
      "/relay add #irc-src:net !dst101:progressive.chat [bridge]", dst_mx, store, rt, worker);
  PCHAT_EXPECT(add_rel.handled && add_rel.message.find("#1:") != std::string::npos);

  const auto disp_ok = runtime::handle_slash_command(
      "/relay dispatch #irc-src:net hello from irc", dst_mx, store, rt, worker);
  PCHAT_EXPECT(disp_ok.handled &&
               disp_ok.message.find("Dispatched relay from [#irc-src:net] -> 1 target(s)") !=
                   std::string::npos);
  PCHAT_EXPECT(disp_ok.message.find("forwarded=1, loop_blocked=0") != std::string::npos);

  std::vector<runtime::ev_matrix_sent> sent_evs;
  for (int spin = 0; spin < 100 && sent_evs.empty(); ++spin) {
    for (const auto &ev : worker.drain_events()) {
      if (const auto *s = std::get_if<runtime::ev_matrix_sent>(&ev))
        sent_evs.push_back(*s);
    }
    if (sent_evs.empty())
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  worker.stop();
  srv.stop();

  PCHAT_EXPECT(sent_evs.size() == 1u && sent_evs[0].remote_event_id == "$relayed101");
  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 1u);
  if (!reqs.empty()) {
    PCHAT_EXPECT(reqs[0].method == "PUT");
    PCHAT_EXPECT(reqs[0].path.find("/send/m.room.message/") != std::string::npos);
    PCHAT_EXPECT(reqs[0].body.find("[bridge] hello from irc") != std::string::npos);
  }

  const auto *dst_tl = store.timeline_of(dst_mx.value);
  PCHAT_EXPECT(dst_tl != nullptr && dst_tl->size() == 1u &&
               dst_tl->front().body.find("[bridge] hello from irc") != std::string::npos);

  const auto disp_loop = runtime::handle_slash_command(
      "/relay dispatch #irc-src:net [bridge] echo loop", dst_mx, store, rt, worker);
  PCHAT_EXPECT(disp_loop.handled &&
               disp_loop.message.find("0 forwards (forwarded=1, loop_blocked=1)") !=
                   std::string::npos);

  const auto rel_stats = runtime::handle_slash_command("/relay stats", dst_mx, store, rt, worker);
  PCHAT_EXPECT(rel_stats.handled &&
               rel_stats.message.find("rules=1, forwarded=1, loop_blocked=1") !=
                   std::string::npos);

  // 2. M101: Matrix /sync Latency, Batch Counts & Exponential Backoff Telemetry (/sync-stats)
  rt.sync_stats.record_latency(40);
  rt.sync_stats.record_latency(120);
  const std::string sync_json =
      R"({"next_batch":"s101_tok","rooms":{"join":{"!dst101:progressive.chat":{"timeline":{"events":[{"type":"m.room.message","event_id":"$ev101","sender":"@bob:ex","origin_server_ts":1700000101000,"content":{"msgtype":"m.text","body":"sync ping"}}]}}}}})";
  const auto sres = proto::matrix::ingest_sync_response(
      store, core::account_id{"default"}, "@anton:progressive.chat", sync_json, &rt.sync_stats);
  PCHAT_EXPECT(sres.ok && sres.events_added == 1u);
  rt.matrix.since_token = sres.next_batch;

  const auto ss1 = runtime::handle_slash_command("/sync-stats", dst_mx, store, rt, worker);
  PCHAT_EXPECT(ss1.handled && ss1.message.find("total=2") != std::string::npos &&
               ss1.message.find("events=1") != std::string::npos &&
               ss1.message.find("rooms=1") != std::string::npos &&
               ss1.message.find("last=120ms") != std::string::npos &&
               ss1.message.find("since=s101_tok") != std::string::npos);

  rt.sync_stats.record_error();
  rt.sync_stats.record_error();
  const auto ss_err = runtime::handle_slash_command("/sync-stats", dst_mx, store, rt, worker);
  PCHAT_EXPECT(ss_err.handled &&
               ss_err.message.find("errors=2 (consec=2, backoff=2000ms)") != std::string::npos);

  rt.sync_stats.record_latency(55);
  const auto ss_rec = runtime::handle_slash_command("/sync-stats", dst_mx, store, rt, worker);
  PCHAT_EXPECT(ss_rec.handled &&
               ss_rec.message.find("total=3") != std::string::npos &&
               ss_rec.message.find("errors=2 (consec=0, backoff=0ms)") != std::string::npos);

  // 3. M101: Sandboxed Full Room JSON Backup (/room-backup)
  const auto bk_bad =
      runtime::handle_slash_command("/room-backup ../escape.json", dst_mx, store, rt, worker);
  PCHAT_EXPECT(bk_bad.handled &&
               bk_bad.message.find("escapes workspace sandbox") != std::string::npos);

  const auto bk_ok =
      runtime::handle_slash_command("/room-backup backups/room101.json", dst_mx, store, rt, worker);
  PCHAT_EXPECT(bk_ok.handled &&
               bk_ok.message.find("Exported room backup for 'Target Matrix Room'") !=
                   std::string::npos);
  const std::filesystem::path bk_path = tmp_ws / "backups" / "room101.json";
  PCHAT_EXPECT(std::filesystem::exists(bk_path));
  {
    std::ifstream ifs(bk_path, std::ios::binary);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    const std::string raw_bk = oss.str();
    const auto parsed_bk = core::json::parse(raw_bk);
    PCHAT_EXPECT(parsed_bk.has_value() && parsed_bk->is_object());
    PCHAT_EXPECT(raw_bk.find("\"schema\":1") != std::string::npos);
    PCHAT_EXPECT(raw_bk.find("\"room_id\":\"!dst101:progressive.chat\"") != std::string::npos);
    PCHAT_EXPECT(raw_bk.find("\"canonical_alias\":\"#dst:ex\"") != std::string::npos);
    PCHAT_EXPECT(raw_bk.find("\"encrypted\":true") != std::string::npos);
    PCHAT_EXPECT(raw_bk.find("\"member_count\":1") != std::string::npos);
    PCHAT_EXPECT(raw_bk.find("\"$pin1\"") != std::string::npos);
    PCHAT_EXPECT(raw_bk.find("\"timeline_count\":2") != std::string::npos);
  }

  // 4. M102: Real-Time Agent Tool Execution Telemetry (/tool-stats)
  const auto t_rd = runtime::handle_slash_command("/tool read hello.txt", dst_mx, store, rt, worker);
  PCHAT_EXPECT(t_rd.handled && t_rd.message.find("Tool read_file OK:") != std::string::npos);

  const auto mode_plan = runtime::handle_slash_command("/mode plan", dst_mx, store, rt, worker);
  PCHAT_EXPECT(mode_plan.handled);
  const auto t_wr =
      runtime::handle_slash_command("/tool write blocked.txt nope", dst_mx, store, rt, worker);
  PCHAT_EXPECT(t_wr.handled && t_wr.message.find("blocked/failed") != std::string::npos);

  const auto ts_sum = runtime::handle_slash_command("/tool-stats", dst_mx, store, rt, worker);
  PCHAT_EXPECT(ts_sum.handled &&
               ts_sum.message.find("calls=2, ok=1, failed=1, cordis_blocked=1") !=
                   std::string::npos);
  PCHAT_EXPECT(ts_sum.message.find("read_file:1/1/blk=0") != std::string::npos);
  PCHAT_EXPECT(ts_sum.message.find("write_file:1/0/blk=1") != std::string::npos);

  const auto ts_json = runtime::handle_slash_command("/tool-stats json", dst_mx, store, rt, worker);
  PCHAT_EXPECT(ts_json.handled &&
               ts_json.message.find("\"total_calls\":2") != std::string::npos &&
               ts_json.message.find("\"total_blocks\":1") != std::string::npos);

  // 5. M102: Cordis-Guarded Agentic Execution Playbooks (/playbook) + PCV1 Vault v4 persistence
  const auto pb_mk = runtime::handle_slash_command(
      "/playbook create audit-flow /sync-stats ;; /tool write should_block.txt x ;; /verify-all",
      dst_mx, store, rt, worker);
  PCHAT_EXPECT(pb_mk.handled &&
               pb_mk.message.find("Saved Cordis playbook 'audit-flow' (3 step(s))") !=
                   std::string::npos);

  const auto pb_dry =
      runtime::handle_slash_command("/playbook dry-run audit-flow", dst_mx, store, rt, worker);
  PCHAT_EXPECT(pb_dry.handled &&
               pb_dry.message.find("safe=2, blocked=1, total=3") != std::string::npos &&
               pb_dry.message.find("DENY(write_file)") != std::string::npos);

  const auto pb_run =
      runtime::handle_slash_command("/playbook run audit-flow", dst_mx, store, rt, worker);
  PCHAT_EXPECT(pb_run.handled &&
               pb_run.message.find("passed=2, blocked=1, total=3") != std::string::npos &&
               pb_run.message.find("BLOCKED(DENY)") != std::string::npos &&
               pb_run.message.find("Centennial Self-Verification (M100): 8/8 PASS") !=
                   std::string::npos);
  PCHAT_EXPECT(!std::filesystem::exists(tmp_ws / "should_block.txt"));
  PCHAT_EXPECT(rt.tool_telemetry.total_blocks() == 2u);

  const std::filesystem::path tmp_vault =
      std::filesystem::temp_directory_path() / "pchat_m101_m102_vault.pcv1";
  std::filesystem::remove(tmp_vault, ec);
  const auto snap_out = rt.capture_snapshot(nullptr, &store);
  PCHAT_EXPECT(store::save_encrypted_vault_file(tmp_vault, snap_out, "m102-pass"));
  const auto snap_in = store::load_encrypted_vault_file(tmp_vault, "m102-pass");
  PCHAT_EXPECT(snap_in.has_value());
  runtime::runtime_state rt_restored;
  rt_restored.apply_snapshot(*snap_in, nullptr, &store);
  PCHAT_EXPECT(rt_restored.playbooks.size() == 1u);
  if (const auto *pb = rt_restored.playbooks.find("audit-flow")) {
    PCHAT_EXPECT(pb->steps.size() == 3u && pb->runs == 1u);
  }
  std::filesystem::remove(tmp_vault, ec);

  // 6. M102: /doctor telemetry, `/` autocomplete & Native C ABI
  const std::string doc = rt.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc.find("\"milestone\":100") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"current_milestone\":102") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"relay_forwarded\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"relay_loop_blocked\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"sync_batches\":3") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"sync_errors\":2") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"playbooks\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"tool_calls_total\":3") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"tool_blocks_total\":2") != std::string::npos);

  const auto ac_ss = core::autocomplete::complete_composer_input("/sync-s", store, &dst_mx, {}, 8);
  PCHAT_EXPECT(!ac_ss.items.empty() && ac_ss.items.front().insert_text == "/sync-stats");
  const auto ac_rb = core::autocomplete::complete_composer_input("/room-b", store, &dst_mx, {}, 8);
  PCHAT_EXPECT(!ac_rb.items.empty() && ac_rb.items.front().insert_text == "/room-backup");
  const auto ac_pb = core::autocomplete::complete_composer_input("/play", store, &dst_mx, {}, 8);
  PCHAT_EXPECT(!ac_pb.items.empty() && ac_pb.items.front().insert_text == "/playbook");
  const auto ac_ts = core::autocomplete::complete_composer_input("/tool-s", store, &dst_mx, {}, 8);
  PCHAT_EXPECT(!ac_ts.items.empty() && ac_ts.items.front().insert_text == "/tool-stats");

  pchat_ios_engine_init();
  const std::string ios_ts = pchat_ios_tool_stats_json();
  PCHAT_EXPECT(ios_ts.find("\"total_calls\":") != std::string::npos);
  const std::string ios_pb0 = pchat_ios_playbooks_json();
  PCHAT_EXPECT(ios_pb0 == "[]");
  pchat_ios_submit_input("/playbook create ci-pb /sync-stats ;; /verify-all");
  const std::string ios_pb1 = pchat_ios_playbooks_json();
  PCHAT_EXPECT(ios_pb1.find("\"ci-pb\"") != std::string::npos);

  std::filesystem::remove_all(tmp_ws, ec);
  return pchat::test::finish("m101_m102");
}
