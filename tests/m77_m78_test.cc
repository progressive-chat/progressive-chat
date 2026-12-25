// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 77 + Milestone 78 test suite:
//   * M77: Matrix 1.11+ Authenticated Media (MSC3916) automatic 404 fallback to
//          /_matrix/media/v3/download, /media auth, build_authenticated_url_preview_request,
//          /profile live lookup, and m.room.server_acl (Sliding Sync + glob/IP evaluation + /acl)
//   * M78: Atomic /checkpoint save|list|restore (workspace snapshot + Cordis session log),
//          Vault v4 /snippet save|list|show|use|delete + encrypted disk roundtrip,
//          /doctor, autocomplete, and Native C ABI (pchat_ios_create_snapshot,
//          pchat_ios_rewind_snapshot, pchat_ios_checkpoints_snippets_json)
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

export module pchat.test.m77_m78;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.store.vault;
import pchat.proto.matrix.client;
import pchat.proto.matrix.media;
import pchat.agent.cordis;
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

class mock_m77_http_server {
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

  ~mock_m77_http_server() { stop(); }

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
        std::string status_line = "HTTP/1.1 200 OK";
        std::string ctype = "application/json";
        std::string resp_body = R"({"event_id":"$acl77"})";
        if (path.find("/_matrix/client/v1/media/download/") != std::string::npos) {
          status_line = "HTTP/1.1 404 Not Found";
          resp_body = R"({"errcode":"M_UNRECOGNIZED"})";
        } else if (path.find("/_matrix/media/v3/download/") != std::string::npos) {
          ctype = "application/octet-stream";
          resp_body = "FALLBACK_MEDIA_OK";
        } else if (path.find("/_matrix/client/v3/profile/") != std::string::npos) {
          resp_body = R"({"displayname":"Anton","avatar_url":"mxc://progressive.chat/av77"})";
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

  // 1. M77: Matrix 1.11+ Authenticated URL preview builder & m.room.server_acl evaluation
  const auto prev_req = proto::matrix::media::build_authenticated_url_preview_request(
      "https://matrix.progressive.chat/", "tok77", "https://example.org/spec");
  PCHAT_EXPECT(prev_req.url.find("/_matrix/client/v1/media/preview_url?url=") !=
               std::string::npos);

  core::chat_store store;
  proto::matrix::sliding_sync_session ss;
  const std::string ss_json = R"({
    "pos": "p77",
    "rooms": {
      "!acl77:progressive.chat": {
        "name": "Moderated Room",
        "required_state": [
          {
            "type": "m.room.server_acl",
            "content": {
              "allow_ip_literals": false,
              "allow": ["*"],
              "deny": ["*.evil.org"]
            }
          }
        ]
      }
    }
  })";
  const auto ss_res =
      ss.ingest(store, core::account_id{"matrix-main"}, "@anton:progressive.chat", ss_json);
  PCHAT_EXPECT(ss_res.ok);
  const auto *room_ptr = store.find_room("!acl77:progressive.chat");
  PCHAT_EXPECT(room_ptr != nullptr);
  PCHAT_EXPECT(!room_ptr->acl_allow_ip_literals);
  PCHAT_EXPECT(room_ptr->acl_deny.size() == 1u && room_ptr->acl_deny[0] == "*.evil.org");

  proto::matrix::room_server_acl acl_unit{false, {"*"}, {"*.evil.org"}};
  PCHAT_EXPECT(proto::matrix::acl_allows_server(acl_unit, "matrix.org"));
  PCHAT_EXPECT(!proto::matrix::acl_allows_server(acl_unit, "spam.evil.org"));
  PCHAT_EXPECT(!proto::matrix::acl_allows_server(acl_unit, "192.168.1.5:8448"));
  PCHAT_EXPECT(!proto::matrix::acl_allows_server(acl_unit, "[::1]:8448"));

  // 2. M77: Live HTTP loopback for MSC3916 -> v3 404 fallback, /profile, and /acl PUT
  // Requests expected: 1) v1/media/download (404), 2) media/v3/download (200),
  //                    3) v3/profile (200), 4) PUT state/m.room.server_acl (200)
  mock_m77_http_server srv;
  PCHAT_EXPECT(srv.start(4));

  const core::room_id rid{"!acl77:progressive.chat"};
  store.active_room = rid;

  const std::filesystem::path tmp_ws =
      std::filesystem::temp_directory_path() / "pchat_m77_m78_ws";
  const std::filesystem::path tmp_vault =
      std::filesystem::temp_directory_path() / "pchat_m77_m78_vault.pcv1";
  std::error_code ec;
  std::filesystem::remove_all(tmp_ws, ec);
  std::filesystem::remove(tmp_vault, ec);
  std::filesystem::create_directories(tmp_ws / "src", ec);
  {
    std::ofstream f(tmp_ws / "src" / "app.cc", std::ios::binary);
    f << "const char *kState = \"v78-initial\";\n";
  }

  runtime::runtime_state rt;
  rt.executor.set_workspace(tmp_ws);
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.access_token = "tok77";
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};

  runtime::live_worker worker;

  const auto r_ma_off = runtime::handle_slash_command("/media auth off", rid, store, rt, worker);
  PCHAT_EXPECT(r_ma_off.handled && !rt.prefer_auth_media);
  const auto r_ma_on = runtime::handle_slash_command("/media auth on", rid, store, rt, worker);
  PCHAT_EXPECT(r_ma_on.handled && rt.prefer_auth_media);

  const auto r_dl = runtime::handle_slash_command(
      "/media download mxc://progressive.chat/file77", rid, store, rt, worker);
  PCHAT_EXPECT(r_dl.handled && r_dl.message.find("fallback") != std::string::npos);

  const auto r_prof = runtime::handle_slash_command("/profile", rid, store, rt, worker);
  PCHAT_EXPECT(r_prof.handled && r_prof.message.find("@anton:progressive.chat") != std::string::npos);

  const auto r_acl_chk =
      runtime::handle_slash_command("/acl check spam.evil.org", rid, store, rt, worker);
  PCHAT_EXPECT(r_acl_chk.handled && r_acl_chk.message.find("DENY") != std::string::npos);
  const auto r_acl_ok =
      runtime::handle_slash_command("/acl check matrix.org", rid, store, rt, worker);
  PCHAT_EXPECT(r_acl_ok.handled && r_acl_ok.message.find("ALLOW") != std::string::npos);

  const auto r_acl_deny =
      runtime::handle_slash_command("/acl deny bad.example", rid, store, rt, worker);
  PCHAT_EXPECT(r_acl_deny.handled && r_acl_deny.message.find("bad.example") != std::string::npos);

  bool saw_media_ok = false;
  bool saw_profile_ok = false;
  bool saw_acl_ok = false;
  for (int spin = 0; spin < 120 && !(saw_media_ok && saw_profile_ok && saw_acl_ok); ++spin) {
    for (const auto &ev : worker.drain_events()) {
      if (const auto *md = std::get_if<runtime::ev_matrix_media_downloaded>(&ev)) {
        const std::string txt(md->bytes.begin(), md->bytes.end());
        if (md->error.empty() && txt == "FALLBACK_MEDIA_OK")
          saw_media_ok = true;
      } else if (const auto *n = std::get_if<runtime::ev_notice>(&ev)) {
        if (n->text.find("Anton") != std::string::npos &&
            n->text.find("mxc://progressive.chat/av77") != std::string::npos)
          saw_profile_ok = true;
        if (n->text.find("m.room.server_acl") != std::string::npos)
          saw_acl_ok = true;
      }
    }
    if (!(saw_media_ok && saw_profile_ok && saw_acl_ok))
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  worker.stop();
  srv.stop();

  PCHAT_EXPECT(saw_media_ok);
  PCHAT_EXPECT(saw_profile_ok);
  PCHAT_EXPECT(saw_acl_ok);
  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 4u);
  PCHAT_EXPECT(reqs[0].path.find("/_matrix/client/v1/media/download/progressive.chat/file77") !=
               std::string::npos);
  PCHAT_EXPECT(reqs[1].path.find("/_matrix/media/v3/download/progressive.chat/file77") !=
               std::string::npos);
  PCHAT_EXPECT(reqs[2].path.find("/_matrix/client/v3/profile/") != std::string::npos);
  PCHAT_EXPECT(reqs[3].method == "PUT" &&
               reqs[3].path.find("/state/m.room.server_acl") != std::string::npos);
  PCHAT_EXPECT(reqs[3].body.find("bad.example") != std::string::npos);

  // 3. M78: Atomic /checkpoint save|list|restore (workspace files + Cordis session log)
  const auto cp_save =
      runtime::handle_slash_command("/checkpoint save pre-change", rid, store, rt, worker);
  PCHAT_EXPECT(cp_save.handled && cp_save.message.find("pre-change") != std::string::npos);
  PCHAT_EXPECT(rt.checkpoints.size() == 1u);

  {
    std::ofstream f(tmp_ws / "src" / "app.cc", std::ios::binary | std::ios::trunc);
    f << "const char *kState = \"v78-broken\";\n";
    std::ofstream extra(tmp_ws / "src" / "extra.cc", std::ios::binary | std::ios::trunc);
    extra << "// temp file\n";
  }
  const std::uint32_t saved_round = rt.checkpoints[0].round;
  (void)rt.agent_log.append(saved_round + 5u, 0, 0, agent::cordis::log_entry_kind::user_prompt,
                            "user", "divergent branch");

  const auto cp_list = runtime::handle_slash_command("/checkpoint list", rid, store, rt, worker);
  PCHAT_EXPECT(cp_list.handled && cp_list.message.find("pre-change") != std::string::npos);

  const auto cp_rest =
      runtime::handle_slash_command("/checkpoint restore pre-change", rid, store, rt, worker);
  PCHAT_EXPECT(cp_rest.handled && cp_rest.message.find("restored=1") != std::string::npos);
  PCHAT_EXPECT(cp_rest.message.find("removed=1") != std::string::npos);
  PCHAT_EXPECT(!std::filesystem::exists(tmp_ws / "src" / "extra.cc", ec));
  {
    std::ifstream ifs(tmp_ws / "src" / "app.cc");
    const std::string content((std::istreambuf_iterator<char>(ifs)),
                              std::istreambuf_iterator<char>());
    PCHAT_EXPECT(content.find("v78-initial") != std::string::npos);
  }

  // 4. M78: Vault v4 /snippet save|list|show|use + encrypted PCV1 roundtrip
  const auto sn1 = runtime::handle_slash_command(
      "/snippet save aclcheck /acl check {{input}}", rid, store, rt, worker);
  PCHAT_EXPECT(sn1.handled && rt.snippets.size() == 1u);
  const auto sn2 = runtime::handle_slash_command(
      "/snippet save review Review {{input}} for UB", rid, store, rt, worker);
  PCHAT_EXPECT(sn2.handled && rt.snippets.size() == 2u);

  const auto sn_use1 =
      runtime::handle_slash_command("/snippet use aclcheck spam.evil.org", rid, store, rt, worker);
  PCHAT_EXPECT(sn_use1.handled && sn_use1.message.find("DENY") != std::string::npos);

  const auto sn_use2 =
      runtime::handle_slash_command("/snippet use review worker.cc", rid, store, rt, worker);
  PCHAT_EXPECT(sn_use2.handled &&
               sn_use2.message.find("Review worker.cc for UB") != std::string::npos);

  const auto snap_out = rt.capture_snapshot(nullptr, &store);
  PCHAT_EXPECT(store::save_encrypted_vault_file(tmp_vault, snap_out, "m78-secret"));
  const auto snap_in = store::load_encrypted_vault_file(tmp_vault, "m78-secret");
  PCHAT_EXPECT(snap_in.has_value());
  runtime::runtime_state rt_restored;
  rt_restored.apply_snapshot(*snap_in, nullptr, &store);
  PCHAT_EXPECT(rt_restored.snippets.size() == 2u);
  PCHAT_EXPECT(rt_restored.snippets["review"] == "Review {{input}} for UB");

  // 5. M78: /doctor + autocomplete + Native C ABI
  const std::string doc = rt.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc.find("\"prefer_auth_media\":true") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"atomic_checkpoints\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"prompt_snippets\":2") != std::string::npos);

  const auto ac_acl = core::autocomplete::complete_composer_input("/acl", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_acl.items.empty() && ac_acl.items.front().insert_text == "/acl");
  const auto ac_prof = core::autocomplete::complete_composer_input("/prof", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_prof.items.empty() && ac_prof.items.front().insert_text == "/profile");
  const auto ac_cp = core::autocomplete::complete_composer_input("/check", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_cp.items.empty() && ac_cp.items.front().insert_text == "/checkpoint");
  const auto ac_sn = core::autocomplete::complete_composer_input("/snip", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_sn.items.empty() && ac_sn.items.front().insert_text == "/snippet");

  const std::filesystem::path tmp_abi_ws =
      std::filesystem::temp_directory_path() / "pchat_m78_abi_ws";
  std::filesystem::remove_all(tmp_abi_ws, ec);
  std::filesystem::create_directories(tmp_abi_ws, ec);

  pchat_ios_engine_init();
  pchat_ios_submit_input(("/workspace init " + tmp_abi_ws.generic_string()).c_str());
  const std::string c_snap = pchat_ios_create_snapshot("m78-abi");
  PCHAT_EXPECT(c_snap.find("Created workspace snapshot") != std::string::npos);
  const std::string c_rew = pchat_ios_rewind_snapshot(nullptr);
  PCHAT_EXPECT(c_rew.find("Rewound workspace to") != std::string::npos);
  const std::string c_json = pchat_ios_checkpoints_snippets_json();
  PCHAT_EXPECT(c_json.find("\"checkpoints\":[") != std::string::npos);
  PCHAT_EXPECT(c_json.find("\"snippets\":[") != std::string::npos);
  PCHAT_EXPECT(c_json.find("\"prefer_auth_media\":true") != std::string::npos);

  std::filesystem::remove_all(tmp_ws, ec);
  std::filesystem::remove_all(tmp_abi_ws, ec);
  std::filesystem::remove(tmp_vault, ec);
  return pchat::test::finish("m77_m78");
}
