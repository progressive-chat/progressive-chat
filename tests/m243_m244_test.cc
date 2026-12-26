// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 243 + Milestone 244 (130th Headless C++26 CTest Suite):
//   * M243: Encrypted Disk-Backed Page-Indexed Room Store (`disk_room_index_store`:
//           O(1) cold-start room summaries sealed in PCV1 across 25 rooms, lazy per-room
//           PWF1 WAL page hydration, crash-safe restart recovery & persistent outbox)
//   * M244: Local-Echo -> Persistent Outbox -> `/sync` `unsigned.transaction_id` Zero-Duplicate
//           Reconciliation + REAL Loopback TCP `/messages?dir=b` Back-Pagination &
//           MSC4186 Multi-List Sliding Sync `pos` Window Progression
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
#include "tests.h"

export module pchat.test.m243_m244;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.store.vault;
import pchat.net.http;
import pchat.net.transport;
import pchat.proto.matrix.client;

using namespace pchat;

namespace {

#if defined(_WIN32)
using sock_t = SOCKET;
constexpr sock_t kBadSock = INVALID_SOCKET;
inline void close_sock(sock_t s) { ::closesocket(s); }
#else
using sock_t = int;
constexpr sock_t kBadSock = -1;
inline void close_sock(sock_t s) { ::close(s); }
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
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
  a.sin_port = 0;
  if (::bind(ls, reinterpret_cast<sockaddr *>(&a), sizeof(a)) != 0 || ::listen(ls, 8) != 0) {
    close_sock(ls);
    return kBadSock;
  }
  socklen_t len = sizeof(a);
  if (::getsockname(ls, reinterpret_cast<sockaddr *>(&a), &len) != 0) {
    close_sock(ls);
    return kBadSock;
  }
  port = ::ntohs(a.sin_port);
  return ls;
}

std::string read_req(sock_t c) {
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

void write_json(sock_t c, std::string_view body) {
  const std::string resp =
      "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
      std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + std::string(body);
  std::size_t off = 0;
  while (off < resp.size()) {
    const auto n = ::send(c, resp.data() + off, static_cast<int>(resp.size() - off), 0);
    if (n <= 0) break;
    off += static_cast<std::size_t>(n);
  }
}

}  // namespace

extern "C++" int main() {
  const auto dir = std::filesystem::temp_directory_path() / "pchat_m243_m244_sota_store";
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);

  // 1. M243: Cold-start encrypted disk room index across 25 rooms + restart + lazy page hydration.
  {
    store::wal::disk_room_index_store disk;
    PCHAT_EXPECT(disk.open(dir, "sota-passphrase-243"));
    disk.set_sync_tokens("s_batch_900", "ss_pos_42");
    for (int i = 0; i < 25; ++i) {
      const std::string rid = "!room_" + std::to_string(i) + ":matrix.org";
      disk.upsert_room_meta({rid, "Room #" + std::to_string(i), "t_prev_" + std::to_string(i),
                             false, (i % 2 == 0), static_cast<std::uint32_t>(i % 5), 0u, 0u, "",
                             1735200000000 + i * 1000});
    }
    core::timeline_event e1;
    e1.id = core::event_id{"$ev17_1"};
    e1.room = core::room_id{"!room_17:matrix.org"};
    e1.sender = core::user_id{"@alice:matrix.org"};
    e1.body = "Lazy hydrated message #1";
    e1.origin_server_ts = 1735201000000;
    e1.encrypted = true;
    PCHAT_EXPECT(disk.append_room_event(e1));
    PCHAT_EXPECT(disk.outbox().enqueue("pchat_txn_1", "!room_17:matrix.org", "Offline queued!", 100));
    PCHAT_EXPECT(disk.save_index());
  }

  // Simulated full process restart: reopen from disk!
  {
    store::wal::disk_room_index_store reopened;
    PCHAT_EXPECT(reopened.open(dir, "sota-passphrase-243"));
    PCHAT_EXPECT(reopened.room_count() == 25u);
    PCHAT_EXPECT(reopened.hydrated_room_count() == 0u);  // Cold start: zero WALs loaded yet!
    PCHAT_EXPECT(reopened.sync_next_batch() == "s_batch_900");
    PCHAT_EXPECT(reopened.sliding_sync_pos() == "ss_pos_42");
    PCHAT_EXPECT(reopened.outbox().pending_count() == 1u);

    core::chat_store cold_store;
    PCHAT_EXPECT(reopened.hydrate_summaries_into_store(cold_store) == 25u);
    PCHAT_EXPECT(cold_store.rooms.size() == 25u);
    PCHAT_EXPECT(reopened.hydrated_room_count() == 0u);

    // Click Room #17 -> lazy load ONLY Room #17's page!
    const auto page = reopened.load_room_page("!room_17:matrix.org", 20u);
    PCHAT_EXPECT(page.size() == 1u && page[0].body == "Lazy hydrated message #1");
    PCHAT_EXPECT(reopened.hydrated_room_count() == 1u);

    // 2. M244: Local-Echo -> Outbox -> `/sync` `transaction_id` zero-duplicate reconciliation.
    proto::matrix::local_echo_reconciler rec;
    const auto echo = rec.enqueue_echo("!room_17:matrix.org", "@me:matrix.org", "Offline queued!",
                                       1735202000000, cold_store, "pchat_txn_1");
    PCHAT_EXPECT(echo.local_event_id == "~local_pchat_txn_1");
    PCHAT_EXPECT(rec.set_delivery_state("pchat_txn_1", core::delivery_state::offline_queued,
                                        cold_store));
    const std::string sync_json =
        R"({"next_batch":"s_901","rooms":{"join":{"!room_17:matrix.org":{"timeline":{"prev_batch":"t_back_1","events":[{"event_id":"$srv_99","type":"m.room.message","sender":"@me:matrix.org","origin_server_ts":1735202001000,"content":{"msgtype":"m.text","body":"Offline queued!"},"unsigned":{"transaction_id":"pchat_txn_1"}}]}}}}})";
    PCHAT_EXPECT(proto::matrix::extract_room_prev_batch(sync_json, "!room_17:matrix.org") ==
                 "t_back_1");
    const auto sync_res = proto::matrix::ingest_sync_response(
        cold_store, core::account_id{"matrix"}, "@me:matrix.org", sync_json);
    PCHAT_EXPECT(sync_res.ok);
    PCHAT_EXPECT(rec.reconcile_sync_json(sync_json, cold_store) == 1u);
    PCHAT_EXPECT(rec.pending_count() == 0u && rec.reconciled_total() == 1u);
    PCHAT_EXPECT(reopened.outbox().mark_sent("pchat_txn_1"));
    PCHAT_EXPECT(reopened.outbox().pending_count() == 0u);
    const auto *tl = cold_store.timeline_of("!room_17:matrix.org");
    PCHAT_EXPECT(tl != nullptr && tl->size() == 1u && tl->front().id.value == "$srv_99" &&
                 tl->front().delivery == core::delivery_state::synced);
  }

  // 3. M244: REAL Loopback TCP `/messages?dir=b` Back-Pagination & MSC4186 Sliding Sync `pos` Loop.
  {
    std::uint16_t port = 0;
    sock_t ls = bind_loopback(port);
    PCHAT_EXPECT(ls != kBadSock && port > 0u);

    std::thread srv([&]() {
      for (int i = 0; i < 4; ++i) {
        sock_t c = ::accept(ls, nullptr, nullptr);
        if (c == kBadSock) break;
        const std::string req = read_req(c);
        if (req.find("/messages?dir=b") != std::string::npos &&
            req.find("from=t_back_1") != std::string::npos) {
          write_json(
              c,
              R"({"start":"t_back_1","end":"t_back_2","chunk":[{"event_id":"$old_2","type":"m.room.message","sender":"@alice:ex","origin_server_ts":2000,"content":{"msgtype":"m.text","body":"Older #2"}},{"event_id":"$old_1","type":"m.room.message","sender":"@alice:ex","origin_server_ts":1000,"content":{"msgtype":"m.text","body":"Oldest #1"}}]})");
        } else if (req.find("/messages?dir=b") != std::string::npos &&
                   req.find("from=t_back_2") != std::string::npos) {
          write_json(c, R"({"start":"t_back_2","end":"","chunk":[]})");
        } else if (req.find("simplified_msc3575/sync") != std::string::npos &&
                   req.find("pos=1") == std::string::npos) {
          write_json(
              c,
              R"({"pos":"1","lists":{"all_rooms":{"count":2,"ops":[{"op":"SYNC","range":[0,1],"room_ids":["!ss1:ex","!ss2:ex"]}]}},"rooms":{"!ss1:ex":{"name":"Sliding Room 1","notification_count":3,"timeline":[{"event_id":"$ss_ev1","type":"m.room.message","sender":"@bob:ex","origin_server_ts":5000,"content":{"msgtype":"m.text","body":"Hello Sliding Sync"}}]}}})");
        } else {
          write_json(
              c,
              R"({"pos":"2","lists":{"all_rooms":{"count":2,"ops":[]}},"rooms":{"!ss2:ex":{"name":"Sliding Room 2","notification_count":1,"timeline":[]}}})");
        }
        close_sock(c);
      }
      close_sock(ls);
    });

    const std::string hs = "http://127.0.0.1:" + std::to_string(port);
    core::chat_store st;
    core::timeline_event latest;
    latest.id = core::event_id{"$newest_3"};
    latest.room = core::room_id{"!hist:ex"};
    latest.sender = core::user_id{"@bob:ex"};
    latest.body = "Newest #3";
    latest.origin_server_ts = 3000;
    st.append_event(latest);

    // Back-paginate page 1 + page 2 (start of room).
    const auto req1 = proto::matrix::build_messages_pagination_request(
        hs, "tok", "!hist:ex", "t_back_1", true, 20);
    const auto http1 = net::perform_http(req1);
    PCHAT_EXPECT(http1.ok());
    const auto pg1 = proto::matrix::ingest_messages_response(
        st, core::room_id{"!hist:ex"}, "@me:ex", http1.body, true);
    PCHAT_EXPECT(pg1.ok && pg1.events_added == 2u && pg1.end_token == "t_back_2");

    const auto req2 = proto::matrix::build_messages_pagination_request(
        hs, "tok", "!hist:ex", pg1.end_token, true, 20);
    const auto http2 = net::perform_http(req2);
    PCHAT_EXPECT(http2.ok());
    const auto pg2 = proto::matrix::ingest_messages_response(
        st, core::room_id{"!hist:ex"}, "@me:ex", http2.body, true);
    PCHAT_EXPECT(pg2.ok && pg2.events_added == 0u && pg2.end_token.empty());

    // Chronological order verified: $old_1 -> $old_2 -> $newest_3!
    const auto *tl = st.timeline_of("!hist:ex");
    PCHAT_EXPECT(tl != nullptr && tl->size() == 3u && (*tl)[0].id.value == "$old_1" &&
                 (*tl)[1].id.value == "$old_2" && (*tl)[2].id.value == "$newest_3");

    // Live MSC4186 Multi-List Sliding Sync `pos` loop over real TCP.
    proto::matrix::multi_list_sliding_sync_controller ss;
    const auto ss_req1 = ss.build_request(hs, "tok", {}, 5000);
    const auto ss_http1 = net::perform_http(ss_req1);
    PCHAT_EXPECT(ss_http1.ok());
    const auto ss_out1 = ss.ingest_multi_list(st, core::account_id{"matrix"}, "@me:ex", ss_http1.body);
    PCHAT_EXPECT(ss_out1.ok && ss.pos() == "1");
    PCHAT_EXPECT(ss.view_of("all_rooms") != nullptr &&
                 ss.view_of("all_rooms")->ordered_rooms.size() == 2u);

    const auto ss_req2 = ss.build_request(hs, "tok", {}, 5000);
    PCHAT_EXPECT(ss_req2.url.find("pos=1") != std::string::npos);
    const auto ss_http2 = net::perform_http(ss_req2);
    PCHAT_EXPECT(ss_http2.ok());
    const auto ss_out2 = ss.ingest_multi_list(st, core::account_id{"matrix"}, "@me:ex", ss_http2.body);
    PCHAT_EXPECT(ss_out2.ok && ss.pos() == "2");

    srv.join();
  }

  std::filesystem::remove_all(dir, ec);
  return pchat::test::finish("m243_m244");
}
