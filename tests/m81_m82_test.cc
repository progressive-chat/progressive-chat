// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 81 + Milestone 82 test suite:
//   * M81: MSC3814 Dehydrated Devices (pure C++26 AES-256-CTR + HMAC-SHA256 Olm pickle
//          encryption/decryption, wrong-key rejection, live PUT/GET `/e2ee dehydrate`),
//          Voyage read-only `/watch` + `/unwatch` room peek, and `/next-unread` priority jump
//   * M82: OpenCode/Claude Code `/mode build|plan|explore` + Cordis read-only guardrail +
//          Vault v4 persistence, `/doom-loop status|limit|reset`, `/doctor`, autocomplete,
//          and Native C ABI (`pchat_ios_jump_next_unread`, `pchat_ios_set_agent_mode`,
//          `pchat_ios_agent_mode`)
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

export module pchat.test.m81_m82;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.crypto.primitives;
import pchat.crypto.olm;
import pchat.store.vault;
import pchat.proto.matrix.client;
import pchat.agent.harness;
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

class mock_m81_http_server {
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

  ~mock_m81_http_server() { stop(); }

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
        std::string resp_body = R"({"device_id":"DEHYDRATED_1"})";
        if (method == "GET") {
          resp_body =
              R"({"device_id":"DEHYDRATED_1","device_data":{"algorithm":"org.matrix.msc3814.v1.olm","iv":"AAAAAAAAAAAAAAAAAAAAAA==","mac":"BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB=","ciphertext":"Q0ND"}})";
        }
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

  // 1. M81: Pure C++26 MSC3814 Dehydrated Device pickle encryption/decryption & MAC check
  const auto acct = crypto::olm::olm_account::create();
  const auto mkey = crypto::sha256("m81-dehydration-passphrase");
  const auto wrong_key = crypto::sha256("wrong-passphrase");
  const auto bundle = proto::matrix::encrypt_dehydrated_device_pickle("DEHY81", acct, mkey);
  PCHAT_EXPECT(bundle.device_id == "DEHY81");
  PCHAT_EXPECT(bundle.algorithm == "org.matrix.msc3814.v1.olm");
  const auto restored = proto::matrix::decrypt_dehydrated_device_pickle(bundle, mkey);
  PCHAT_EXPECT(restored.has_value());
  PCHAT_EXPECT(restored->curve25519_b64() == acct.curve25519_b64());
  PCHAT_EXPECT(restored->ed25519_b64() == acct.ed25519_b64());
  PCHAT_EXPECT(!proto::matrix::decrypt_dehydrated_device_pickle(bundle, wrong_key).has_value());

  // 2. M81: Live HTTP loopback for /e2ee dehydrate create & fetch
  mock_m81_http_server srv;
  PCHAT_EXPECT(srv.start(2));

  core::chat_store store;
  const core::room_id r1{"!r1:progressive.chat"};
  const core::room_id r2{"!r2:progressive.chat"};
  const core::room_id r3{"!r3:progressive.chat"};
  {
    core::room_summary s1;
    s1.id = r1;
    s1.name = "General";
    store.rooms.push_back(std::move(s1));

    core::room_summary s2;
    s2.id = r2;
    s2.name = "Dev";
    s2.unread_count = 3;
    store.rooms.push_back(std::move(s2));

    core::room_summary s3;
    s3.id = r3;
    s3.name = "Alerts";
    s3.unread_count = 2;
    s3.highlight_count = 1;
    store.rooms.push_back(std::move(s3));

    store.active_room = r1;
  }

  runtime::runtime_state rt;
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv.base_url();
  rt.matrix.access_token = "tok81";
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};

  runtime::live_worker worker;

  const auto d_cr =
      runtime::handle_slash_command("/e2ee dehydrate create m81pass", r1, store, rt, worker);
  PCHAT_EXPECT(d_cr.handled && rt.dehydrated_device.has_value());
  const auto d_ft = runtime::handle_slash_command("/e2ee dehydrate fetch", r1, store, rt, worker);
  PCHAT_EXPECT(d_ft.handled);

  bool saw_put = false;
  bool saw_get = false;
  for (int spin = 0; spin < 100 && !(saw_put && saw_get); ++spin) {
    for (const auto &ev : worker.drain_events()) {
      if (const auto *n = std::get_if<runtime::ev_notice>(&ev)) {
        if (n->text.find("Uploaded MSC3814 dehydrated device") != std::string::npos)
          saw_put = true;
        if (n->text.find("Fetched MSC3814 dehydrated device DEHYDRATED_1") != std::string::npos)
          saw_get = true;
      }
    }
    if (!(saw_put && saw_get))
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  worker.stop();
  srv.stop();

  PCHAT_EXPECT(saw_put);
  PCHAT_EXPECT(saw_get);
  const auto reqs = srv.requests();
  PCHAT_EXPECT(reqs.size() == 2u);
  PCHAT_EXPECT(reqs[0].method == "PUT" &&
               reqs[0].path.find("/_matrix/client/unstable/org.matrix.msc3814.v1/dehydrated_device") !=
                   std::string::npos);
  PCHAT_EXPECT(reqs[0].body.find("org.matrix.msc3814.v1.olm") != std::string::npos);
  PCHAT_EXPECT(reqs[1].method == "GET" &&
               reqs[1].path.find("/_matrix/client/unstable/org.matrix.msc3814.v1/dehydrated_device") !=
                   std::string::npos);

  // 3. M81: Voyage /watch + /unwatch & /next-unread priority jump
  rt.matrix.connected = false;
  const auto w_res =
      runtime::handle_slash_command("/watch !peek81:progressive.chat", r1, store, rt, worker);
  PCHAT_EXPECT(w_res.handled);
  const auto *peeked = store.find_room("!peek81:progressive.chat");
  PCHAT_EXPECT(peeked != nullptr && peeked->watching_read_only);
  PCHAT_EXPECT(store.active_room && store.active_room->value == "!peek81:progressive.chat");

  const auto uw_res =
      runtime::handle_slash_command("/unwatch !peek81:progressive.chat", r1, store, rt, worker);
  PCHAT_EXPECT(uw_res.handled && store.find_room("!peek81:progressive.chat") == nullptr);

  store.active_room = r1;
  const auto nu1 = runtime::handle_slash_command("/next-unread", r1, store, rt, worker);
  PCHAT_EXPECT(nu1.handled && store.active_room && *store.active_room == r3);
  store.find_room(r3.value)->highlight_count = 0;
  store.find_room(r3.value)->unread_count = 0;

  const auto nu2 = runtime::handle_slash_command("/next-unread", r3, store, rt, worker);
  PCHAT_EXPECT(nu2.handled && store.active_room && *store.active_room == r2);
  store.find_room(r2.value)->unread_count = 0;

  const auto nu3 = runtime::handle_slash_command("/next-unread", r2, store, rt, worker);
  PCHAT_EXPECT(nu3.handled && nu3.message.find("caught up") != std::string::npos);

  // 4. M82: /mode build|plan|explore + Cordis read-only enforcement + Vault v4 roundtrip
  rt.agent_cfg.approvals = agent::approval_policy::full_auto_sandboxed;
  agent::tool_request write_req;
  write_req.tool_name = "write_file";
  write_req.risk = agent::tool_risk::workspace_write;
  agent::tool_request read_req;
  read_req.tool_name = "read_file";
  read_req.risk = agent::tool_risk::read_only;

  const auto m_plan = runtime::handle_slash_command("/mode plan", r1, store, rt, worker);
  PCHAT_EXPECT(m_plan.handled && rt.agent_cfg.mode == agent::agent_mode::plan);
  PCHAT_EXPECT(agent::evaluate_permission(rt.agent_cfg, write_req) ==
               agent::permission_verdict::deny);
  PCHAT_EXPECT(agent::evaluate_permission(rt.agent_cfg, read_req) ==
               agent::permission_verdict::allow);
  PCHAT_EXPECT(agent::build_harness_preamble(rt.agent_cfg).find("[MODE: PLAN") !=
               std::string::npos);

  const auto m_exp = runtime::handle_slash_command("/mode explore", r1, store, rt, worker);
  PCHAT_EXPECT(m_exp.handled && rt.agent_cfg.mode == agent::agent_mode::explore);
  PCHAT_EXPECT(agent::build_harness_preamble(rt.agent_cfg).find("[MODE: EXPLORE") !=
               std::string::npos);

  const std::filesystem::path tmp_vault =
      std::filesystem::temp_directory_path() / "pchat_m81_m82_vault.pcv1";
  std::error_code ec;
  std::filesystem::remove(tmp_vault, ec);
  const auto snap_out = rt.capture_snapshot(nullptr, &store);
  PCHAT_EXPECT(store::save_encrypted_vault_file(tmp_vault, snap_out, "m82-pass"));
  const auto snap_in = store::load_encrypted_vault_file(tmp_vault, "m82-pass");
  PCHAT_EXPECT(snap_in.has_value());
  runtime::runtime_state rt_restored;
  rt_restored.apply_snapshot(*snap_in, nullptr, &store);
  PCHAT_EXPECT(rt_restored.agent_cfg.mode == agent::agent_mode::explore);
  std::filesystem::remove(tmp_vault, ec);

  const auto m_bld = runtime::handle_slash_command("/mode build", r1, store, rt, worker);
  PCHAT_EXPECT(m_bld.handled && rt.agent_cfg.mode == agent::agent_mode::build);
  PCHAT_EXPECT(agent::evaluate_permission(rt.agent_cfg, write_req) ==
               agent::permission_verdict::allow);

  // 5. M82: /doom-loop status|limit|reset + /doctor + autocomplete + Native C ABI
  (void)rt.doom_guard.record_and_check_loop("read_file", "{}");
  (void)rt.doom_guard.record_and_check_loop("read_file", "{}");
  const auto dl_st = runtime::handle_slash_command("/doom-loop status", r1, store, rt, worker);
  PCHAT_EXPECT(dl_st.handled && dl_st.message.find("recorded_calls=2") != std::string::npos);
  const auto dl_lm = runtime::handle_slash_command("/doom-loop limit 5", r1, store, rt, worker);
  PCHAT_EXPECT(dl_lm.handled && rt.doom_guard.max_identical_calls == 5u);
  const auto dl_rs = runtime::handle_slash_command("/doom-loop reset", r1, store, rt, worker);
  PCHAT_EXPECT(dl_rs.handled && rt.doom_guard.recent_signatures.empty());

  const std::string doc = rt.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc.find("\"agent_mode\":\"build\"") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"dehydrated_device_ready\":true") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"doom_loop_limit\":5") != std::string::npos);

  const auto ac_w = core::autocomplete::complete_composer_input("/watch", store, &r1, {}, 8);
  PCHAT_EXPECT(!ac_w.items.empty() && ac_w.items.front().insert_text == "/watch");
  const auto ac_uw = core::autocomplete::complete_composer_input("/unwat", store, &r1, {}, 8);
  PCHAT_EXPECT(!ac_uw.items.empty() && ac_uw.items.front().insert_text == "/unwatch");
  const auto ac_nu = core::autocomplete::complete_composer_input("/next-u", store, &r1, {}, 8);
  PCHAT_EXPECT(!ac_nu.items.empty() && ac_nu.items.front().insert_text == "/next-unread");
  const auto ac_md = core::autocomplete::complete_composer_input("/mode", store, &r1, {}, 8);
  PCHAT_EXPECT(!ac_md.items.empty() && ac_md.items.front().insert_text == "/mode");
  const auto ac_ml = core::autocomplete::complete_composer_input("/model", store, &r1, {}, 8);
  PCHAT_EXPECT(!ac_ml.items.empty() && ac_ml.items.front().insert_text == "/model");
  const auto ac_dl = core::autocomplete::complete_composer_input("/doom", store, &r1, {}, 8);
  PCHAT_EXPECT(!ac_dl.items.empty() && ac_dl.items.front().insert_text == "/doom-loop");

  pchat_ios_engine_init();
  const std::string c_m1 = pchat_ios_set_agent_mode("plan");
  PCHAT_EXPECT(c_m1.find("plan") != std::string::npos);
  PCHAT_EXPECT(std::string(pchat_ios_agent_mode()) == "plan");
  (void)pchat_ios_set_agent_mode("build");
  PCHAT_EXPECT(std::string(pchat_ios_agent_mode()) == "build");
  const std::string c_nu = pchat_ios_jump_next_unread();
  PCHAT_EXPECT(!c_nu.empty());

  return pchat::test::finish("m81_m82");
}
