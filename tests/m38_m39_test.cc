// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 38 + Milestone 39 test suite:
//   * M38: Multi-account room isolation, unread aggregation, /account filter
//   * M38: Live Matrix DM creation (/dm), joined_members (/members), typing (/typing),
//          MSC2285 m.read.private (/read private), profile displayname (/nick),
//          and m.room.member + m.receipt /sync ingestion
//   * M38: IRCv3 CHATHISTORY BEFORE, +draft/typing TAGMSG, MARKREAD, NICK &
//          XMPP XEP-0280 Carbons, XEP-0313 MAM <fin> RSM cursors, XEP-0085 ChatStates
//   * M39: Cordis-guarded write_file, edit_file, git_status, git_diff, MCP schema
//          deduplication & /agent tools|diff slash commands
//   * M39: Native C ABI (ios_core_probe.cc) multi-account switcher, timeline search,
//          room export, and typing indicator parity across iOS/macOS/Win32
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

export module pchat.test.m38_m39;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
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
import pchat.agent.protocols;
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

struct recorded_http_req {
  std::string method;
  std::string path;
  std::string body;
};

class mock_matrix_m38_server {
 public:
  bool start(std::size_t expected_requests = 5u) {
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

  ~mock_matrix_m38_server() { stop(); }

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
  std::size_t expected_requests_ = 5u;
  std::atomic<bool> stop_{false};
  std::thread thread_;
  mutable std::mutex mu_;
  std::vector<recorded_http_req> requests_;

  void serve() {
    for (std::size_t handled = 0;
         handled < expected_requests_ && !stop_.load(std::memory_order_relaxed); ++handled) {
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
              std::string val =
                  hdrs.substr(cl + 15, eol == std::string::npos ? std::string::npos : eol - cl - 15);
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

        std::string resp_body = "{}";
        if (path == "/_matrix/client/v3/createRoom") {
          resp_body = R"({"room_id":"!dm-bob:progressive.chat"})";
        } else if (path.find("/joined_members") != std::string::npos) {
          resp_body =
              R"({"joined":{"@anton:progressive.chat":{"display_name":"Anton"},"@bob:progressive.chat":{"display_name":"Bob"}}})";
        }
        const std::string http_resp =
            "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
            std::to_string(resp_body.size()) + "\r\nConnection: close\r\n\r\n" + resp_body;
        (void)::send(c, http_resp.data(), static_cast<int>(http_resp.size()), 0);
      }
      close_native(c);
    }
  }
};

void test_m38_multi_account_room_isolation() {
  core::chat_store store;
  core::room_summary r1;
  r1.id = core::room_id{"!m1:matrix"};
  r1.account = core::account_id{"matrix-work"};
  r1.protocol = core::protocol_kind::matrix;
  r1.name = "Work HQ";
  r1.unread_count = 3;
  store.rooms.push_back(r1);

  core::room_summary r2;
  r2.id = core::room_id{"irc:libera/#cpp"};
  r2.account = core::account_id{"irc-libera"};
  r2.protocol = core::protocol_kind::irc;
  r2.name = "#cpp";
  r2.unread_count = 5;
  store.rooms.push_back(r2);

  core::room_summary r3;
  r3.id = core::room_id{"!m2:matrix"};
  r3.account = core::account_id{"matrix-work"};
  r3.protocol = core::protocol_kind::matrix;
  r3.name = "Work Ops";
  r3.unread_count = 2;
  store.rooms.push_back(r3);

  PCHAT_EXPECT(store.filtered_rooms().size() == 3u);
  PCHAT_EXPECT(store.room_count_for_account("matrix-work") == 2u);
  PCHAT_EXPECT(store.unread_for_account("matrix-work") == 5u);
  PCHAT_EXPECT(store.unread_for_account("irc-libera") == 5u);

  runtime::runtime_state rt;
  runtime::live_worker worker;
  rt.accounts.upsert({"matrix-work", core::protocol_kind::matrix, "https://m.work", "@a:work", {}, {}, false});
  rt.accounts.upsert({"irc-libera", core::protocol_kind::irc, "irc.libera.chat", "a_irc", {}, {}, false});

  const auto f1 = runtime::handle_slash_command("/account filter matrix-work", r1.id, store, rt, worker);
  PCHAT_EXPECT(f1.handled);
  PCHAT_EXPECT(store.active_account_filter.has_value());
  PCHAT_EXPECT(store.filtered_rooms().size() == 2u);

  // Switching active account updates the active room filter automatically.
  const auto sw = runtime::handle_slash_command("/account switch irc-libera", r1.id, store, rt, worker);
  PCHAT_EXPECT(sw.handled);
  PCHAT_EXPECT(store.active_account_filter->value == "irc-libera");
  PCHAT_EXPECT(store.filtered_rooms().size() == 1u);
  PCHAT_EXPECT(store.filtered_rooms().front()->id.value == "irc:libera/#cpp");

  const auto f_all = runtime::handle_slash_command("/account filter all", r1.id, store, rt, worker);
  PCHAT_EXPECT(f_all.handled);
  PCHAT_EXPECT(!store.active_account_filter.has_value());
  PCHAT_EXPECT(store.filtered_rooms().size() == 3u);
}

void test_m38_matrix_dm_members_typing_receipts_and_sync() {
  // 1. Test /sync m.room.member + m.typing (self filtered) + m.receipt (m.read.private clears unread).
  core::chat_store store;
  const std::string sync_json = R"({
    "next_batch": "s_m38_1",
    "rooms": {
      "join": {
        "!eng:progressive.chat": {
          "unread_notifications": {"notification_count": 4, "highlight_count": 1},
          "state": {
            "events": [
              {"type": "m.room.name", "content": {"name": "Engineering"}},
              {"type": "m.room.member", "state_key": "@alice:progressive.chat", "content": {"membership": "join", "displayname": "Alice"}},
              {"type": "m.room.member", "state_key": "@bob:progressive.chat", "content": {"membership": "join", "displayname": "Bob"}},
              {"type": "m.room.member", "state_key": "@eve:progressive.chat", "content": {"membership": "leave"}}
            ]
          },
          "ephemeral": {
            "events": [
              {"type": "m.typing", "content": {"user_ids": ["@anton:progressive.chat", "@bob:progressive.chat"]}},
              {"type": "m.receipt", "content": {"$ev1": {"m.read.private": {"@anton:progressive.chat": {"ts": 1735000000000}}}}}
            ]
          },
          "timeline": {
            "events": [
              {"type": "m.room.message", "event_id": "$ev1", "sender": "@bob:progressive.chat", "origin_server_ts": 1735000000000, "content": {"msgtype": "m.text", "body": "Ready for M38!"}}
            ]
          }
        }
      }
    }
  })";
  const auto out = proto::matrix::ingest_sync_response(
      store, core::account_id{"matrix-main"}, "@anton:progressive.chat", sync_json);
  PCHAT_EXPECT(out.ok);
  const auto *room = store.find_room("!eng:progressive.chat");
  PCHAT_EXPECT(room != nullptr);
  PCHAT_EXPECT(room->members.size() == 2u);
  PCHAT_EXPECT(room->member_count == 2u);
  PCHAT_EXPECT(room->members.at("@alice:progressive.chat") == "Alice");
  PCHAT_EXPECT(room->typing_users.size() == 1u);
  PCHAT_EXPECT(room->typing_users.front() == "@bob:progressive.chat");
  PCHAT_EXPECT(room->unread_count == 0u);
  PCHAT_EXPECT(room->highlight_count == 0u);

  // 2. Live HTTP loopback verification of /dm, /members, /typing, /read private, and /nick.
  mock_matrix_m38_server srv;
  PCHAT_EXPECT(srv.start(5u));

  runtime::runtime_state rt;
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};
  rt.matrix.access_token = "syt_m38_token";
  rt.matrix.device_id = "DEV38";

  runtime::live_worker worker;
  const core::room_id rid{"!eng:progressive.chat"};

  PCHAT_EXPECT(runtime::handle_slash_command("/dm @bob:progressive.chat", rid, store, rt, worker).handled);
  PCHAT_EXPECT(runtime::handle_slash_command("/members", rid, store, rt, worker).handled);
  PCHAT_EXPECT(runtime::handle_slash_command("/typing on", rid, store, rt, worker).handled);
  PCHAT_EXPECT(runtime::handle_slash_command("/read private", rid, store, rt, worker).handled);
  PCHAT_EXPECT(runtime::handle_slash_command("/nick Anton C++26", rid, store, rt, worker).handled);

  std::vector<runtime::ev_notice> notices;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (notices.size() < 5u && std::chrono::steady_clock::now() < deadline) {
    for (auto &ev : worker.drain_events()) {
      if (const auto *n = std::get_if<runtime::ev_notice>(&ev))
        notices.push_back(*n);
    }
    if (notices.size() < 5u)
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  srv.stop();

  PCHAT_EXPECT(notices.size() == 5u);
  bool saw_members_map = false;
  for (const auto &n : notices) {
    PCHAT_EXPECT(!n.is_error);
    if (n.room_members.size() == 2u)
      saw_members_map = true;
  }
  PCHAT_EXPECT(saw_members_map);

  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 5u);
  PCHAT_EXPECT(reqs[0].method == "POST" && reqs[0].path == "/_matrix/client/v3/createRoom");
  PCHAT_EXPECT(reqs[0].body.find("\"is_direct\":true") != std::string::npos);
  PCHAT_EXPECT(reqs[0].body.find("m.megolm.v1.aes-sha2") != std::string::npos);
  PCHAT_EXPECT(reqs[1].method == "GET" && reqs[1].path.find("/joined_members") != std::string::npos);
  PCHAT_EXPECT(reqs[2].method == "PUT" && reqs[2].path.find("/typing/") != std::string::npos);
  PCHAT_EXPECT(reqs[2].body.find("\"typing\":true") != std::string::npos);
  PCHAT_EXPECT(reqs[3].method == "POST" &&
               reqs[3].path.find("/receipt/m.read.private/") != std::string::npos);
  PCHAT_EXPECT(reqs[4].method == "PUT" && reqs[4].path.find("/displayname") != std::string::npos);
  PCHAT_EXPECT(reqs[4].body.find("Anton C++26") != std::string::npos);
}

void test_m38_ircv3_and_xmpp_parity() {
  // IRCv3 wire builders
  const std::string ch_before =
      proto::irc::ircv3_session::build_chathistory_before("#progressive", "msgid=abc123", 25);
  PCHAT_EXPECT(ch_before == "CHATHISTORY BEFORE #progressive msgid=abc123 25\r\n");
  const std::string typ_on = proto::irc::ircv3_session::build_typing_tagmsg("#progressive", true);
  PCHAT_EXPECT(typ_on.find("+draft/typing=active") != std::string::npos);
  PCHAT_EXPECT(typ_on.find("TAGMSG #progressive") != std::string::npos);
  const std::string mr =
      proto::irc::ircv3_session::build_markread("#progressive", "2026-12-24T16:00:00.000Z");
  PCHAT_EXPECT(mr.starts_with("MARKREAD #progressive timestamp=2026-12-24"));
  PCHAT_EXPECT(proto::irc::ircv3_session::build_nick("pchat_new") == "NICK pchat_new\r\n");

  // XMPP Carbons, MAM paginated RSM & XEP-0085 ChatStates
  const std::string carb = proto::xmpp::build_carbons_enable_iq("c-1");
  PCHAT_EXPECT(carb.find("urn:xmpp:carbons:2") != std::string::npos);
  const std::string mam_b =
      proto::xmpp::build_mam_query_before("m-1", "alice@progressive.chat", "rsm-99", 30);
  PCHAT_EXPECT(mam_b.find("<before>rsm-99</before>") != std::string::npos);
  PCHAT_EXPECT(mam_b.find("<max>30</max>") != std::string::npos);
  const std::string cs = proto::xmpp::build_chatstate_stanza("alice@progressive.chat", "composing");
  PCHAT_EXPECT(cs.find("<composing xmlns='http://jabber.org/protocol/chatstates'/>") !=
               std::string::npos);

  proto::xmpp::xmpp_config xcfg;
  xcfg.bare_jid = "anton@progressive.chat";
  proto::xmpp::xmpp_session xsess(xcfg);
  core::chat_store store;

  // Ingest XEP-0085 composing then paused
  PCHAT_EXPECT(xsess.ingest_xml(
      "<message from='alice@progressive.chat/phone' to='anton@progressive.chat' type='chat'>"
      "<composing xmlns='http://jabber.org/protocol/chatstates'/></message>",
      store));
  const auto *xroom = store.find_room("xmpp:alice@progressive.chat");
  PCHAT_EXPECT(xroom != nullptr);
  PCHAT_EXPECT(xroom->typing_users.size() == 1u);
  PCHAT_EXPECT(xroom->typing_users.front() == "alice@progressive.chat");

  PCHAT_EXPECT(xsess.ingest_xml(
      "<message from='alice@progressive.chat/phone' to='anton@progressive.chat' type='chat'>"
      "<paused xmlns='http://jabber.org/protocol/chatstates'/></message>",
      store));
  PCHAT_EXPECT(xroom->typing_users.empty());

  // Ingest XEP-0313 MAM <fin> RSM pagination cursors
  PCHAT_EXPECT(xsess.ingest_xml(
      "<iq type='result' id='m-1'><fin xmlns='urn:xmpp:mam:2' complete='false'>"
      "<set xmlns='http://jabber.org/protocol/rsm'><first>mam-100</first><last>mam-149</last></set>"
      "</fin></iq>",
      store));
  PCHAT_EXPECT(xsess.last_mam_first_id() == "mam-100");
  PCHAT_EXPECT(xsess.last_mam_last_id() == "mam-149");
  PCHAT_EXPECT(!xsess.mam_complete());

  // Verify /xmpp carbons & /xmpp mam slash commands
  runtime::runtime_state rt;
  runtime::live_worker worker;
  const auto rc = runtime::handle_slash_command("/xmpp carbons", core::room_id{"!prog:matrix"},
                                                store, rt, worker);
  PCHAT_EXPECT(rc.handled && rt.xmpp_sess.carbons_enabled());
  const auto rm = runtime::handle_slash_command("/xmpp mam alice@progressive.chat 25",
                                                core::room_id{"!prog:matrix"}, store, rt, worker);
  PCHAT_EXPECT(rm.handled && rm.message.find("MAM") != std::string::npos);
}

void test_m39_cordis_agent_coding_tools_and_mcp_schemas() {
  const auto tmp_dir = std::filesystem::temp_directory_path() / "pchat_m39_agent_ws";
  std::error_code ec;
  std::filesystem::remove_all(tmp_dir, ec);
  std::filesystem::create_directories(tmp_dir, ec);

  agent::exec::tool_executor exec(tmp_dir);
  agent::agent_session_config ask_cfg;
  ask_cfg.approvals = agent::approval_policy::auto_read_ask_write;

  agent::tool_request write_req;
  write_req.call_id = "c1";
  write_req.tool_name = "write_file";
  write_req.risk = agent::tool_risk::workspace_write;
  write_req.arguments_json = R"({"path":"src/demo.txt","content":"alpha\nbeta\nalpha\n"})";

  // Under auto_read_ask_write, write_file must require user HITL confirmation.
  const auto gated = exec.execute(ask_cfg, write_req);
  PCHAT_EXPECT(!gated.ok);
  PCHAT_EXPECT(gated.verdict == agent::permission_verdict::require_user_confirmation);

  // Under full_auto_sandboxed, write_file creates parent dirs and emits a unified diff.
  agent::agent_session_config auto_cfg;
  auto_cfg.approvals = agent::approval_policy::full_auto_sandboxed;
  const auto wr = exec.execute(auto_cfg, write_req);
  PCHAT_EXPECT(wr.ok);
  PCHAT_EXPECT(wr.diff_text.find("+alpha") != std::string::npos);
  PCHAT_EXPECT(exec.last_diff_path() == "src/demo.txt");

  // Sandbox escape and .git/ internal writes must be blocked.
  agent::tool_request esc_req = write_req;
  esc_req.arguments_json = R"({"path":"../outside.txt","content":"bad"})";
  PCHAT_EXPECT(!exec.execute(auto_cfg, esc_req).ok);

  agent::tool_request git_write = write_req;
  git_write.arguments_json = R"({"path":".git/config","content":"pwn"})";
  const auto gw = exec.execute(auto_cfg, git_write);
  PCHAT_EXPECT(!gw.ok && gw.verdict == agent::permission_verdict::deny);

  // edit_file refuses ambiguous multi-match unless replace_all=true.
  agent::tool_request ambig_edit;
  ambig_edit.tool_name = "edit_file";
  ambig_edit.risk = agent::tool_risk::workspace_write;
  ambig_edit.arguments_json =
      R"({"path":"src/demo.txt","old_text":"alpha","new_text":"gamma"})";
  const auto ae = exec.execute(auto_cfg, ambig_edit);
  PCHAT_EXPECT(!ae.ok && ae.error.find("2 locations") != std::string::npos);

  // edit_file succeeds on unique target and emits unified diff.
  agent::tool_request uniq_edit = ambig_edit;
  uniq_edit.arguments_json = R"({"path":"src/demo.txt","old_text":"beta","new_text":"BETA"})";
  const auto ue = exec.execute(auto_cfg, uniq_edit);
  PCHAT_EXPECT(ue.ok);
  PCHAT_EXPECT(ue.diff_text.find("-beta") != std::string::npos);
  PCHAT_EXPECT(ue.diff_text.find("+BETA") != std::string::npos);

  // edit_file with replace_all=true replaces both occurrences.
  agent::tool_request all_edit = ambig_edit;
  all_edit.arguments_json =
      R"({"path":"src/demo.txt","old_text":"alpha","new_text":"OMEGA","replace_all":true})";
  const auto ra = exec.execute(auto_cfg, all_edit);
  PCHAT_EXPECT(ra.ok && ra.output.find("2 replacement(s)") != std::string::npos);

  // git_status rejects shell metacharacters in path argument.
  agent::tool_request bad_git;
  bad_git.tool_name = "git_status";
  bad_git.risk = agent::tool_risk::read_only;
  bad_git.arguments_json = R"({"path":"src;echo pwn"})";
  PCHAT_EXPECT(!exec.execute(ask_cfg, bad_git).ok);

  // Built-in tool definitions + MCP schema injection & deduplication.
  auto defs = agent::wire::default_sandbox_tool_definitions();
  const std::size_t base_defs = defs.size();
  PCHAT_EXPECT(base_defs >= 9u);
  PCHAT_EXPECT(agent::wire::append_mcp_tool_definition(
      defs, "github", "list_issues", "List repo issues",
      R"({"type":"object","properties":{"repo":{"type":"string"}}})"));
  PCHAT_EXPECT(!agent::wire::append_mcp_tool_definition(defs, "github", "list_issues", "Dup", "{}"));
  PCHAT_EXPECT(defs.size() == base_defs + 1u);

  const std::string oai_json = agent::wire::encode_openai_chat_request("gpt-5", {}, true, {}, defs);
  PCHAT_EXPECT(oai_json.find("write_file") != std::string::npos);
  PCHAT_EXPECT(oai_json.find("edit_file") != std::string::npos);
  PCHAT_EXPECT(oai_json.find("git_diff") != std::string::npos);
  PCHAT_EXPECT(oai_json.find("mcp__github__list_issues") != std::string::npos);

  // Slash commands: `/agent tools`, `/agent diff`, and regular `/agent <prompt>` fall-through.
  core::chat_store store;
  runtime::runtime_state rt;
  rt.executor.set_workspace(tmp_dir);
  rt.mcp_servers.push_back(
      {"github", {"mock-mcp"}, {{"list_issues", "List issues", R"({"type":"object"})"}}});
  runtime::live_worker worker;
  const auto at = runtime::handle_slash_command("/agent tools", core::room_id{"agent:pchat-core"},
                                                store, rt, worker);
  PCHAT_EXPECT(at.handled);
  PCHAT_EXPECT(at.message.find("write_file") != std::string::npos);
  PCHAT_EXPECT(at.message.find("mcp__github__list_issues") != std::string::npos);

  const auto regular = runtime::handle_slash_command(
      "/agent explain C++26 modules", core::room_id{"agent:pchat-core"}, store, rt, worker);
  PCHAT_EXPECT(!regular.handled);

  std::filesystem::remove_all(tmp_dir, ec);
}

void test_m39_native_c_abi_parity() {
  pchat_ios_engine_init();
  PCHAT_EXPECT(pchat_ios_room_count() == 4u);
  PCHAT_EXPECT(std::string_view(pchat_ios_active_account_label()) == "All");

  const std::string accts_raw = pchat_ios_accounts_json();
  const auto accts_doc = core::json::parse(accts_raw);
  PCHAT_EXPECT(accts_doc.has_value() && accts_doc->is_object());
  const auto *arr = accts_doc->find("accounts");
  PCHAT_EXPECT(arr != nullptr && arr->is_array() && arr->as_array()->size() >= 3u);

  // Filter rooms to irc-libera via C ABI
  PCHAT_EXPECT(pchat_ios_select_account("irc-libera") == 1);
  PCHAT_EXPECT(std::string_view(pchat_ios_active_account_label()) == "irc-libera");
  PCHAT_EXPECT(pchat_ios_room_count() == 1u);
  PCHAT_EXPECT(std::string_view(pchat_ios_room_label(0)).find("#progressive") !=
               std::string_view::npos);
  PCHAT_EXPECT(pchat_ios_select_account("nonexistent-alias") == 0);

  // Clear filter back to All
  PCHAT_EXPECT(pchat_ios_select_account("all") == 1);
  PCHAT_EXPECT(std::string_view(pchat_ios_active_account_label()) == "All");
  PCHAT_EXPECT(pchat_ios_room_count() == 4u);

  // Submit a message with a link, search it via C ABI JSON, and export active room as TXT & JSON.
  pchat_ios_select_room(0);
  pchat_ios_submit_input("Check https://progressive.chat for M39 release notes");
  const std::string search_raw = pchat_ios_search_timeline_json("has:link");
  const auto sdoc = core::json::parse(search_raw);
  PCHAT_EXPECT(sdoc.has_value() && sdoc->int_at("count", 0) >= 1);
  PCHAT_EXPECT(search_raw.find("https://progressive.chat") != std::string::npos);

  const std::string exp_txt = pchat_ios_export_active_room(1);
  const std::string exp_json = pchat_ios_export_active_room(0);
  PCHAT_EXPECT(exp_txt.find("M39 release notes") != std::string::npos);
  PCHAT_EXPECT(exp_json.find("M39 release notes") != std::string::npos);
  PCHAT_EXPECT(std::string_view(pchat_ios_typing_summary()).empty());
}

}  // namespace

extern "C++" int main() {
  wsa_guard wsa;
  test_m38_multi_account_room_isolation();
  test_m38_matrix_dm_members_typing_receipts_and_sync();
  test_m38_ircv3_and_xmpp_parity();
  test_m39_cordis_agent_coding_tools_and_mcp_schemas();
  test_m39_native_c_abi_parity();
  return 0;
}
