// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 257 + Milestone 258 (137th Headless C++26 CTest Suite):
//   * M257: Live Asynchronous `live_matrix_sync_driver` & HTTP 429 `M_LIMIT_EXCEEDED`
//           `retry_after_ms` Automatic Backoff over REAL Loopback TCP (`127.0.0.1:<ephemeral>`)
//   * M258: Autonomous 3-Phase E2EE Send (`/keys/query` -> `/keys/claim` -> Olm -> Megolm),
//           Resilient WAL Persistent Outbox Drain on Reconnect, Real Background Thread Sync Loop,
//           `/sync-driver` Slash Command, `/doctor` Telemetry & Shared C ABI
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
#include <sys/time.h>
#include <unistd.h>
#endif
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m257_m258;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.crypto.curve25519;
import pchat.crypto.olm;
import pchat.store.vault;
import pchat.net.http;
import pchat.net.transport;
import pchat.proto.matrix.client;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

namespace {

#if defined(_WIN32)
using sock_t = SOCKET;
constexpr sock_t kBadSock = INVALID_SOCKET;
inline void close_sock(sock_t s) { ::closesocket(s); }
inline void set_sock_timeout(sock_t s, int ms) {
  const DWORD tv = static_cast<DWORD>(ms);
  (void)::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&tv), sizeof(tv));
}
#else
using sock_t = int;
constexpr sock_t kBadSock = -1;
inline void close_sock(sock_t s) { ::close(s); }
inline void set_sock_timeout(sock_t s, int ms) {
  timeval tv{};
  tv.tv_sec = ms / 1000;
  tv.tv_usec = (ms % 1000) * 1000;
  (void)::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
}
#endif

sock_t bind_loopback(std::uint16_t &port) {
#if defined(_WIN32)
  WSADATA wd{};
  (void)::WSAStartup(MAKEWORD(2, 2), &wd);
#endif
  sock_t ls = ::socket(AF_INET, SOCK_STREAM, 0);
  if (ls == kBadSock) return kBadSock;
  int one = 1;
  (void)::setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&one), sizeof(one));
  set_sock_timeout(ls, 5000);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  a.sin_port = 0;
  if (::bind(ls, reinterpret_cast<sockaddr *>(&a), sizeof(a)) != 0 || ::listen(ls, 16) != 0) {
    close_sock(ls);
    return kBadSock;
  }
  socklen_t len = sizeof(a);
  if (::getsockname(ls, reinterpret_cast<sockaddr *>(&a), &len) != 0) {
    close_sock(ls);
    return kBadSock;
  }
  port = ntohs(a.sin_port);
  return ls;
}

std::string read_http_req(sock_t c) {
  set_sock_timeout(c, 5000);
  std::string raw;
  char buf[4096];
  std::size_t hdr_end = std::string::npos;
  std::size_t clen = 0;
  for (int i = 0; i < 64; ++i) {
    const auto n = ::recv(c, buf, sizeof(buf), 0);
    if (n <= 0) break;
    raw.append(buf, static_cast<std::size_t>(n));
    if (hdr_end == std::string::npos) {
      hdr_end = raw.find("\r\n\r\n");
      if (hdr_end != std::string::npos) {
        const std::string low = net::ascii_lower(std::string_view(raw).substr(0, hdr_end));
        if (const auto p = low.find("content-length:"); p != std::string::npos) {
          std::size_t q = p + 15u;
          while (q < low.size() && (low[q] == ' ' || low[q] == '\t')) ++q;
          (void)std::from_chars(low.data() + q, low.data() + low.size(), clen);
        }
      }
    }
    if (hdr_end != std::string::npos && raw.size() >= hdr_end + 4u + clen) break;
  }
  return raw;
}

void write_http_json(sock_t c, int status, std::string_view reason, std::string_view body) {
  const std::string resp = "HTTP/1.1 " + std::to_string(status) + " " + std::string(reason) +
                           "\r\nContent-Type: application/json\r\nContent-Length: " +
                           std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" +
                           std::string(body);
  std::size_t off = 0;
  while (off < resp.size()) {
    const auto n = ::send(c, resp.data() + off, static_cast<int>(resp.size() - off), 0);
    if (n <= 0) break;
    off += static_cast<std::size_t>(n);
  }
}

std::string extract_last_path_segment(std::string_view req_line) {
  const auto sp1 = req_line.find(' ');
  if (sp1 == std::string_view::npos) return {};
  const auto sp2 = req_line.find(' ', sp1 + 1u);
  const auto target = (sp2 == std::string_view::npos) ? req_line.substr(sp1 + 1u)
                                                      : req_line.substr(sp1 + 1u, sp2 - sp1 - 1u);
  const auto q = target.find('?');
  const auto path = (q == std::string_view::npos) ? target : target.substr(0, q);
  const auto slash = path.rfind('/');
  return (slash == std::string_view::npos) ? std::string(path) : std::string(path.substr(slash + 1u));
}

}  // namespace

extern "C++" int main() {
  // 1. M257: Matrix HTTP 429 M_LIMIT_EXCEEDED `retry_after_ms` & `Retry-After` parser.
  {
    net::http_response r429;
    r429.status = 429;
    r429.body = R"({"errcode":"M_LIMIT_EXCEEDED","error":"Slow down","retry_after_ms":15})";
    const auto rl = proto::matrix::parse_matrix_rate_limit(r429);
    PCHAT_EXPECT(rl.rate_limited && rl.retry_after_ms == 15 && rl.errcode == "M_LIMIT_EXCEEDED");

    net::http_response r_hdr;
    r_hdr.status = 429;
    r_hdr.headers_lower.insert_or_assign("retry-after", "2");
    const auto rl2 = proto::matrix::parse_matrix_rate_limit(r_hdr);
    PCHAT_EXPECT(rl2.rate_limited && rl2.retry_after_ms == 2000);
  }

  // 2. M257-M258: Live Loopback TCP Driver — 429 Backoff, Autonomous E2EE Send,
  //               Offline Outbox Drain, Echo Reconciliation & Background Sync Thread.
  const auto disk_dir = std::filesystem::temp_directory_path() / "pchat_m257_m258_drv";
  std::error_code ec;
  std::filesystem::remove_all(disk_dir, ec);

  auto alice_olm = crypto::olm::olm_account::create();
  auto bob_olm = crypto::olm::olm_account::create();
  const auto bob_otks = bob_olm.generate_one_time_keys(1u);
  const auto bob_up = proto::matrix::build_keys_upload_request(
      "http://hs", "t", "@bob:loop", "BDEV", bob_olm, bob_otks);
  const auto bob_up_doc = core::json::parse(bob_up.body);
  PCHAT_EXPECT(bob_up_doc.has_value());

  core::json::object bdev_dk;
  bdev_dk.insert_or_assign("BDEV", *bob_up_doc->find("device_keys"));
  core::json::object dk_map;
  dk_map.insert_or_assign("@bob:loop", core::json::value(std::move(bdev_dk)));
  core::json::object q_resp;
  q_resp.insert_or_assign("device_keys", core::json::value(std::move(dk_map)));
  const std::string query_json = core::json::dump_canonical(core::json::value(std::move(q_resp)));

  core::json::object bdev_otk;
  bdev_otk.insert_or_assign("BDEV", *bob_up_doc->find("one_time_keys"));
  core::json::object otk_map;
  otk_map.insert_or_assign("@bob:loop", core::json::value(std::move(bdev_otk)));
  core::json::object c_resp;
  c_resp.insert_or_assign("one_time_keys", core::json::value(std::move(otk_map)));
  const std::string claim_json = core::json::dump_canonical(core::json::value(std::move(c_resp)));

  std::uint16_t port = 0;
  sock_t ls = bind_loopback(port);
  PCHAT_EXPECT(ls != kBadSock && port > 0u);

  std::string captured_olm_td;
  std::vector<std::pair<std::string, std::string>> captured_megolm;  // (txn_id, encrypted_content_json)
  int to_device_attempts = 0;
  int send_attempts = 0;
  int sync_calls = 0;

  std::thread srv([&]() {
    for (int i = 0; i < 10; ++i) {
      sock_t c = ::accept(ls, nullptr, nullptr);
      if (c == kBadSock) break;
      const std::string req = read_http_req(c);
      const auto eol = req.find("\r\n");
      const std::string_view req_line =
          (eol == std::string::npos) ? std::string_view(req) : std::string_view(req).substr(0, eol);
      const auto sep = req.find("\r\n\r\n");
      const std::string body = (sep != std::string::npos) ? req.substr(sep + 4u) : std::string{};

      if (req.starts_with("POST /_matrix/client/v3/keys/query")) {
        write_http_json(c, 200, "OK", query_json);
      } else if (req.starts_with("POST /_matrix/client/v3/keys/claim")) {
        write_http_json(c, 200, "OK", claim_json);
      } else if (req.find("/sendToDevice/m.room.encrypted/") != std::string::npos) {
        if (++to_device_attempts == 1) {
          // Simulate Matrix HTTP 429 rate limit on first Olm share attempt!
          write_http_json(
              c, 429, "Too Many Requests",
              R"({"errcode":"M_LIMIT_EXCEEDED","error":"Rate limited","retry_after_ms":5})");
        } else {
          captured_olm_td = body;
          write_http_json(c, 200, "OK", "{}");
        }
      } else if (req.find("/send/m.room.encrypted/") != std::string::npos) {
        ++send_attempts;
        if (send_attempts == 2) {
          // Simulate transient network outage for Message #2 -> triggers offline WAL outbox!
          write_http_json(c, 503, "Service Unavailable", R"({"errcode":"M_UNKNOWN"})");
        } else {
          const std::string txn = extract_last_path_segment(req_line);
          captured_megolm.emplace_back(txn, body);
          const std::string eid = (captured_megolm.size() == 1u) ? "$drv_e1" : "$drv_e2";
          write_http_json(c, 200, "OK", R"({"event_id":")" + eid + R"("})");
        }
      } else if (req.starts_with("GET /_matrix/client/v3/sync")) {
        ++sync_calls;
        if (sync_calls == 1) {
          std::string evs = "[";
          for (std::size_t j = 0; j < captured_megolm.size(); ++j) {
            if (j > 0u) evs += ",";
            const std::string eid = (j == 0u) ? "$drv_e1" : "$drv_e2";
            evs += R"({"event_id":")" + eid +
                   R"(","type":"m.room.encrypted","sender":"@alice:loop","origin_server_ts":)" +
                   std::to_string(1735200001000 + static_cast<long long>(j) * 1000) +
                   R"(,"content":)" + captured_megolm[j].second +
                   R"(,"unsigned":{"transaction_id":")" + captured_megolm[j].first + R"("}})";
          }
          evs += "]";
          const std::string sj =
              R"({"next_batch":"s_drv_2","rooms":{"join":{"!drv:loop":{"timeline":{"prev_batch":"pb_1","events":)" +
              evs + R"(}}}}})";
          write_http_json(c, 200, "OK", sj);
        } else {
          const std::string nb = "s_drv_" + std::to_string(sync_calls + 1);
          write_http_json(c, 200, "OK", R"({"next_batch":")" + nb + R"("})");
        }
      } else {
        write_http_json(c, 200, "OK", "{}");
      }
      close_sock(c);
    }
    close_sock(ls);
  });

  const std::string hs = "http://127.0.0.1:" + std::to_string(port);
  {
    core::chat_store chat;
    core::room_summary rm;
    rm.id = core::room_id{"!drv:loop"};
    rm.name = "Driver E2EE Room";
    rm.encryption = core::encryption_state::unverified;
    chat.rooms.push_back(rm);
    chat.active_room = rm.id;

    runtime::runtime_state rt;
    PCHAT_EXPECT(rt.disk_index.open(disk_dir, "drv-pass-257"));
    rt.e2ee_auto.configure(hs, "tok_drv", "@alice:loop", "ADEV");
    const std::vector<std::string> members = {"@alice:loop", "@bob:loop"};
    rt.e2ee_auto.set_room_members("!drv:loop", members);

    runtime::live_sync_driver_config dcfg;
    dcfg.homeserver = hs;
    dcfg.access_token = "tok_drv";
    dcfg.user_id = "@alice:loop";
    dcfg.device_id = "ADEV";
    dcfg.max_retry_wait_ms = 20;
    rt.sync_driver.configure(dcfg);

    // Call A: Single call drives /keys/query -> /keys/claim -> 429 retry Olm -> Megolm!
    const auto s1 = rt.sync_driver.send_message_live(
        "!drv:loop", "Driver E2EE #1", true, chat, rt.e2ee_auto, rt.megolm, rt.echo_reconciler,
        &rt.disk_index, &alice_olm);
    PCHAT_EXPECT(s1.ok && s1.server_event_id == "$drv_e1" && s1.rate_limits_hit == 1u &&
                 s1.key_shares_sent == 1u);

    // Call B: 503 outage queues in encrypted WAL outbox -> next tick drains + reconciles both echoes!
    const auto s2 = rt.sync_driver.send_message_live(
        "!drv:loop", "Offline Queued #2", true, chat, rt.e2ee_auto, rt.megolm, rt.echo_reconciler,
        &rt.disk_index, &alice_olm);
    PCHAT_EXPECT(!s2.ok && s2.queued_offline && rt.disk_index.outbox().pending_count() == 1u);

    const auto t1 = rt.sync_driver.tick_once(chat, rt.e2ee_auto, rt.megolm, rt.echo_reconciler,
                                             &rt.disk_index, &rt.sync_stats, &alice_olm);
    PCHAT_EXPECT(t1.ok && t1.outbox_flushed == 1u && t1.echoes_reconciled == 2u &&
                 t1.decrypted_events == 2u && t1.next_batch == "s_drv_2");
    PCHAT_EXPECT(rt.disk_index.outbox().pending_count() == 0u);
    PCHAT_EXPECT(rt.echo_reconciler.pending_count() == 0u &&
                 rt.echo_reconciler.reconciled_total() == 2u);
    const auto *tl = chat.timeline_of("!drv:loop");
    PCHAT_EXPECT(tl != nullptr && tl->size() == 2u && (*tl)[0].id.value == "$drv_e1" &&
                 (*tl)[0].body == "Driver E2EE #1" && (*tl)[1].id.value == "$drv_e2" &&
                 (*tl)[1].body == "Offline Queued #2");

    // Call C: Real background thread executes 2 live `/sync` cycles asynchronously!
    std::mutex bg_mtx;
    PCHAT_EXPECT(rt.sync_driver.start_background(&chat, &rt.e2ee_auto, &rt.megolm,
                                                 &rt.echo_reconciler, &rt.disk_index,
                                                 &rt.sync_stats, &alice_olm, &bg_mtx, 2u, 2));
    for (int wait_i = 0; wait_i < 200 && rt.sync_driver.is_background_running(); ++wait_i)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    rt.sync_driver.stop_background();
    PCHAT_EXPECT(rt.sync_driver.sync_cycles() == 3u && rt.sync_driver.next_batch() == "s_drv_4");
    PCHAT_EXPECT(rt.sync_driver.rate_limits_handled() == 1u &&
                 rt.sync_driver.outbox_flushed_total() == 1u &&
                 rt.sync_driver.e2ee_sends_completed() == 2u);

    // Verify slash command `/sync-driver`, `/doctor`, and C ABI!
    runtime::live_worker worker;
    wm::workspace_manager wmm;
    const auto sc = runtime::handle_slash_command("/sync-driver status", rm.id, chat, rt, worker, &wmm);
    PCHAT_EXPECT(sc.handled && sc.message.find("\"sync_cycles\":3") != std::string::npos);
    const std::string doc = rt.run_doctor_diagnostics(chat, &wmm);
    PCHAT_EXPECT(doc.find("\"sync_driver_cycles\":3") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"sync_driver_outbox_flushed\":1") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"sync_driver_rate_limits\":1") != std::string::npos);
  }
  srv.join();

  // Verify Bob decrypts BOTH Olm-shared room key and BOTH Megolm events!
  {
    proto::matrix::megolm_keyring bob_kr;
    const auto td_doc = core::json::parse(captured_olm_td);
    PCHAT_EXPECT(td_doc.has_value());
    const auto *bob_olm_ev = td_doc->find("messages")->find("@bob:loop")->find("BDEV");
    PCHAT_EXPECT(proto::matrix::receive_olm_room_key_to_device(bob_olm, "@bob:loop", *bob_olm_ev, bob_kr)
                     .has_value());
    PCHAT_EXPECT(captured_megolm.size() == 2u);
    for (std::size_t idx = 0; idx < 2u; ++idx) {
      const auto ev_doc = core::json::parse(captured_megolm[idx].second);
      const std::string sid(ev_doc->string_at("session_id", ""));
      const std::string ct(ev_doc->string_at("ciphertext", ""));
      const auto *inb = bob_kr.find_inbound(sid);
      PCHAT_EXPECT(inb != nullptr);
      const auto dec = inb->decrypt(ct);
      PCHAT_EXPECT(dec.has_value());
      const std::string pt(reinterpret_cast<const char *>(dec->plaintext.data()),
                           dec->plaintext.size());
      if (idx == 0u)
        PCHAT_EXPECT(pt.find("Driver E2EE #1") != std::string::npos);
      else
        PCHAT_EXPECT(pt.find("Offline Queued #2") != std::string::npos);
    }
  }

  // 3. Shared C ABI `pchat_ios_sync_driver_json`.
  {
    pchat_ios_engine_init();
    const std::string dj = pchat_ios_sync_driver_json();
    PCHAT_EXPECT(dj.find("\"sync_cycles\":") != std::string::npos);
    PCHAT_EXPECT(dj.find("\"rate_limits_handled\":") != std::string::npos);
  }

  std::filesystem::remove_all(disk_dir, ec);
  return pchat::test::finish("m257_m258");
}
