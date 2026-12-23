// SPDX-License-Identifier: AGPL-3.0-only
// Unit and loopback integration tests for Milestone 2 live clients:
// Matrix .well-known/login/sync/Sliding Sync/Desync + AgyRemote/LLM SSE streaming
// + real localhost TCP HTTP roundtrip on POSIX.
module;
#include "tests.h"
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

export module pchat.test.live_clients;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.net.http;
import pchat.net.transport;
import pchat.proto.matrix.client;
import pchat.agent.wire;
import pchat.agent.client;

int main() {
  using namespace pchat;

  // 1. Matrix .well-known, login, Sliding Sync, full /sync ingestion & desync tracking
  const auto hs = proto::matrix::parse_well_known_homeserver(
      R"({"m.homeserver":{"base_url":"https://progressive.chat/"}})");
  PCHAT_EXPECT(hs.has_value() && *hs == "https://progressive.chat");

  const auto login_req =
      proto::matrix::build_password_login("https://progressive.chat", "anton", "pw");
  PCHAT_EXPECT(login_req.method == "POST" && login_req.body.find("m.login.password") != std::string::npos);

  const auto slide_req =
      proto::matrix::build_sliding_sync_request("https://progressive.chat", "tok123", "p1", 15);
  PCHAT_EXPECT(slide_req.url.find("simplified_msc3575/sync?pos=p1") != std::string::npos);

  core::chat_store store;
  proto::matrix::sync_metrics metrics;
  metrics.record_latency(42);
  metrics.record_latency(120);
  metrics.record_latency(80);
  PCHAT_EXPECT(metrics.percentile(0.5) == 80);

  const std::string sync_payload = R"({
    "next_batch": "s_999",
    "rooms": {
      "join": {
        "!dev:progressive.chat": {
          "unread_notifications": {"notification_count": 2, "highlight_count": 1},
          "state": {
            "events": [
              {"type": "m.room.name", "content": {"name": "Progressive Core"}},
              {"type": "m.room.topic", "content": {"topic": "C++26", "m.topic": [{"mimetype": "text/html", "body": "<b>C++26</b>"}]}},
              {"type": "m.room.encryption", "content": {"algorithm": "m.megolm.v1.aes-sha2"}}
            ]
          },
          "ephemeral": {
            "events": [{"type": "m.typing", "content": {"user_ids": ["@alice:matrix.org"]}}]
          },
          "timeline": {
            "limited": true,
            "prev_batch": "t_100",
            "events": [
              {"type": "m.room.message", "event_id": "$m1", "sender": "@alice:matrix.org", "origin_server_ts": 1000, "content": {"msgtype": "m.text", "body": "First"}},
              {"type": "m.reaction", "event_id": "$r1", "sender": "@anton:progressive.chat", "content": {"m.relates_to": {"rel_type": "m.annotation", "event_id": "$m1", "key": "+"}}},
              {"type": "m.room.message", "event_id": "$m2", "sender": "@bob:matrix.org", "origin_server_ts": 1001, "content": {"msgtype": "m.text", "body": "Oops"}},
              {"type": "m.room.redaction", "event_id": "$red1", "sender": "@bob:matrix.org", "redacts": "$m2"}
            ]
          }
        }
      }
    }
  })";
  const auto res = proto::matrix::ingest_sync_response(
      store, core::account_id{"acc1"}, "@anton:progressive.chat", sync_payload, &metrics);
  PCHAT_EXPECT(res.ok && res.next_batch == "s_999" && res.events_added == 2);
  PCHAT_EXPECT(res.gaps.size() == 1 && res.gaps[0].desync_suspected && metrics.limited_gaps_seen == 1);
  const auto *room = store.find_room("!dev:progressive.chat");
  PCHAT_EXPECT(room != nullptr && room->name == "Progressive Core" && room->topic_html == "<b>C++26</b>");
  PCHAT_EXPECT(room->encryption == core::encryption_state::unverified && room->unread_count == 2);
  PCHAT_EXPECT(room->typing_users.size() == 1 && room->typing_users[0] == "@alice:matrix.org");
  const auto *tl = store.timeline_of("!dev:progressive.chat");
  PCHAT_EXPECT(tl != nullptr && tl->size() == 2);
  PCHAT_EXPECT((*tl)[0].reactions.size() == 1 && (*tl)[0].reactions[0].self_reacted);
  PCHAT_EXPECT((*tl)[1].kind == core::message_kind::redacted && (*tl)[1].body == "Message redacted");

  // 2. AgyRemote Connect-JSON + Egress Audit Log + Streaming SSE Accumulator
  const auto agy_req = agent::client::build_agyremote_rpc(
      "http://127.0.0.1:24190", "product.v1.AgentService/SpawnAgent", "csrf-xyz",
      agent::wire::encode_agyremote_spawn_agent("Reviewer", "Check E2EE", "pro"));
  PCHAT_EXPECT(agy_req.url == "http://127.0.0.1:24190/product.v1.AgentService/SpawnAgent");

  const auto audit = agent::client::parse_egress_audit_log(
      R"({"entries":[{"timestamp":"2026-12-23T20:00:00Z","agent_id":"researcher-1","method":"GET","url":"https://spec.matrix.org","status":200,"latency_ms":45,"source":"tunnel"}]})");
  PCHAT_EXPECT(audit.size() == 1 && audit[0].source == "tunnel" && audit[0].status == 200);

  agent::client::stream_accumulator acc;
  acc.feed_bytes("data: {\"type\":\"content_block_delta\",\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"Plan\"}}\n\n");
  acc.feed_bytes("data: {\"type\":\"content_block_delta\",\"delta\":{\"type\":\"text_delta\",\"text\":\"Done!\"}}\n\n");
  acc.feed_bytes("data: {\"type\":\"message_stop\"}\n\n");
  PCHAT_EXPECT(acc.thinking() == "Plan" && acc.text() == "Done!" && acc.finished());

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
  // 3. Real localhost POSIX loopback HTTP roundtrip verifying pchat::net::perform_http
  int srv = ::socket(AF_INET, SOCK_STREAM, 0);
  PCHAT_EXPECT(srv >= 0);
  if (srv >= 0) {
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    PCHAT_EXPECT(::bind(srv, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0);
    PCHAT_EXPECT(::listen(srv, 1) == 0);
    socklen_t len = sizeof(addr);
    PCHAT_EXPECT(::getsockname(srv, reinterpret_cast<sockaddr *>(&addr), &len) == 0);
    const std::uint16_t port = ::ntohs(addr.sin_port);

    std::thread server_thread([srv] {
      int client_fd = ::accept(srv, nullptr, nullptr);
      if (client_fd >= 0) {
        char req_buf[1024];
        (void)::recv(client_fd, req_buf, sizeof(req_buf), 0);
        const std::string reply =
            "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n"
            R"({"user_id":"@anton:progressive.chat","access_token":"syt_loopback","device_id":"DEV1"})";
        (void)::send(client_fd, reply.data(), reply.size(), 0);
        ::close(client_fd);
      }
      ::close(srv);
    });

    const auto http_resp = net::perform_http(
        proto::matrix::build_password_login("http://127.0.0.1:" + std::to_string(port), "anton", "pw"));
    server_thread.join();
    const auto login = proto::matrix::parse_login_response(http_resp);
    PCHAT_EXPECT(login.ok && login.access_token == "syt_loopback" && login.device_id == "DEV1");
  }
#endif

  return pchat::test::finish("pchat-live-clients-test");
}
