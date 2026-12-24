// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 41 (Lightweight) + Milestone 42 test suite:
//   * M41: PCV1 Vault v4 encrypted session auto-save & cold-restart restore
//          (Push Rules / DND / keywords / VIPs, active account filter, active room,
//           timeline cache, Quasi-WM layout, and native C ABI pchat_ios_save_session /
//           pchat_ios_restore_session)
//   * M42: Matrix rooms.invite sync ingestion, /invites, live /accept (join),
//          /reject (leave), MSC2403 /knock, MSC1772 /space create & /space add
//   * M42: MSC4095 zero-dependency HTML OpenGraph extraction & live preview send/parse
//   * M42: MSC3245/MSC3246 WAV PCM waveform analysis, ASCII rendering, E2EE voice
//          upload/send & parse_message_event roundtrip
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

export module pchat.test.m41_m42;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.core.media;
import pchat.core.notifications;
import pchat.store.vault;
import pchat.wm.layout;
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

class mock_m42_http_server {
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

  ~mock_m42_http_server() { stop(); }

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
        std::string resp_body = R"({"event_id":"$m42-ev-)" + std::to_string(i + 1) + R"("})";
        if (path == "/og-article") {
          ctype = "text/html; charset=utf-8";
          resp_body =
              "<!doctype html><html><head>"
              "<meta property=\"og:title\" content=\"Progressive &amp; Fast\"/>"
              "<meta property=\"og:description\" content=\"Pure C++26 &quot;Zero Rust&quot; Engine\"/>"
              "<meta property=\"og:site_name\" content=\"Progressive Chat\"/>"
              "<meta property=\"og:image\" content=\"mxc://progressive.chat/ogthumb\"/>"
              "</head><body>Hello OpenGraph</body></html>";
        } else if (path.find("/_matrix/media/v3/upload") == 0) {
          resp_body = R"({"content_uri":"mxc://progressive.chat/voice42"})";
        } else if (path.find("/join/") != std::string::npos) {
          resp_body = R"({"room_id":"!inv1:progressive.chat"})";
        } else if (path.find("/knock/") != std::string::npos) {
          resp_body = R"({"room_id":"!vip:progressive.chat"})";
        } else if (path.find("/createRoom") != std::string::npos) {
          resp_body = R"({"room_id":"!space-eng:progressive.chat"})";
        } else if (path.find("/leave") != std::string::npos) {
          resp_body = "{}";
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

// Generate a valid 16-bit mono PCM RIFF/WAVE clip (8000 Hz, 1.0 second).
std::vector<std::uint8_t> make_test_wav_clip() {
  constexpr std::uint32_t kRate = 8000;
  constexpr std::uint32_t kSamples = 8000;  // 1000 ms
  constexpr std::uint32_t kDataBytes = kSamples * 2u;
  constexpr std::uint32_t kChunkSize = 36u + kDataBytes;

  std::vector<std::uint8_t> out;
  out.reserve(44u + kDataBytes);
  auto put_str = [&](std::string_view s) {
    for (char c : s)
      out.push_back(static_cast<std::uint8_t>(c));
  };
  auto put16 = [&](std::uint16_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xffu));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xffu));
  };
  auto put32 = [&](std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xffu));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xffu));
  };

  put_str("RIFF");
  put32(kChunkSize);
  put_str("WAVE");
  put_str("fmt ");
  put32(16u);
  put16(1u);          // PCM
  put16(1u);          // mono
  put32(kRate);       // sample rate
  put32(kRate * 2u);  // byte rate
  put16(2u);          // block align
  put16(16u);         // bits per sample
  put_str("data");
  put32(kDataBytes);

  for (std::uint32_t i = 0; i < kSamples; ++i) {
    const double t = static_cast<double>(i) / static_cast<double>(kRate);
    const double env = 0.25 + 0.65 * std::sin(3.14159265358979 * t);
    const double s = env * std::sin(2.0 * 3.14159265358979 * 440.0 * t);
    const auto pcm = static_cast<std::int16_t>(std::clamp(s * 28000.0, -32767.0, 32767.0));
    put16(static_cast<std::uint16_t>(pcm));
  }
  return out;
}

void test_m41_vault_v4_session_autosave_and_c_abi() {
  const auto tmp_dir =
      std::filesystem::temp_directory_path() /
      ("pchat_m41_vault_" +
       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  std::error_code ec;
  std::filesystem::create_directories(tmp_dir, ec);
  const std::string vault_file = (tmp_dir / "session.pcv1").generic_string();
  const std::string abi_vault_file = (tmp_dir / "ios_session.pcv1").generic_string();

  const core::room_id rid1{"!hq:progressive.chat"};
  const core::room_id rid2{"!ops:progressive.chat"};

  {
    core::chat_store store;
    core::room_summary r1;
    r1.id = rid1;
    r1.account = core::account_id{"mx-main"};
    r1.protocol = core::protocol_kind::matrix;
    r1.name = "HQ";
    store.rooms.push_back(r1);
    core::room_summary r2;
    r2.id = rid2;
    r2.account = core::account_id{"mx-work"};
    r2.protocol = core::protocol_kind::matrix;
    r2.name = "Ops";
    store.rooms.push_back(r2);
    store.active_account_filter = core::account_id{"mx-work"};
    store.active_room = rid2;

    core::timeline_event ev;
    ev.id = core::event_id{"$m41-ev-1"};
    ev.room = rid2;
    ev.sender = core::user_id{"@anton:progressive.chat"};
    ev.sender_display_name = "Anton";
    ev.kind = core::message_kind::redacted;
    ev.body = "[Message redacted]";
    ev.origin_server_ts = 1760000100000LL;
    store.append_event(ev);

    wm::workspace_manager wm;
    runtime::runtime_state rt;
    rt.notifications.set_dnd(true);
    rt.notifications.add_keyword("incident");
    rt.notifications.set_room_level(rid2.value, core::notification_level::mentions_only);
    rt.notifications.mute_sender("@noisy:example.org");
    rt.notifications.set_vip_sender("@oncall:progressive.chat");
    runtime::live_worker worker;

    const auto as_on = runtime::handle_slash_command(
        "/session autosave on " + vault_file + " vault4-secret-41", rid2, store, rt, worker, &wm);
    PCHAT_EXPECT(as_on.handled);
    PCHAT_EXPECT(as_on.message.find("ON") != std::string::npos);
    PCHAT_EXPECT(rt.session_autosave);
    PCHAT_EXPECT(rt.auto_persist_session(store, &wm));

    const auto st = runtime::handle_slash_command("/session status", rid2, store, rt, worker, &wm);
    PCHAT_EXPECT(st.handled && st.message.find("autosave=ON") != std::string::npos);
  }

  // Cold restart into brand-new runtime_state, chat_store, and workspace_manager.
  {
    core::chat_store store2;
    core::room_summary r1;
    r1.id = rid1;
    r1.account = core::account_id{"mx-main"};
    r1.name = "HQ";
    store2.rooms.push_back(r1);
    core::room_summary r2;
    r2.id = rid2;
    r2.account = core::account_id{"mx-work"};
    r2.name = "Ops";
    store2.rooms.push_back(r2);
    store2.active_room = rid1;

    wm::workspace_manager wm2;
    runtime::runtime_state rt2;
    runtime::live_worker worker2;

    // Wrong passphrase must fail cleanly.
    const auto bad = runtime::handle_slash_command(
        "/session restore " + vault_file + " wrong-pass", rid1, store2, rt2, worker2, &wm2);
    PCHAT_EXPECT(bad.handled && bad.message.find("FAILED") != std::string::npos);

    // Correct passphrase restores Vault v4 Push Rules, filter, active room, and redacted timeline kind.
    const auto ok = runtime::handle_slash_command(
        "/session restore " + vault_file + " vault4-secret-41", rid1, store2, rt2, worker2, &wm2);
    PCHAT_EXPECT(ok.handled && ok.message.find("restored") != std::string::npos);
    PCHAT_EXPECT(rt2.session_autosave);
    PCHAT_EXPECT(rt2.session_vault_path == vault_file);
    PCHAT_EXPECT(rt2.notifications.dnd());
    PCHAT_EXPECT(rt2.notifications.keywords().size() == 1u);
    PCHAT_EXPECT(rt2.notifications.keywords().front() == "incident");
    PCHAT_EXPECT(rt2.notifications.room_level(*store2.find_room(rid2.value)) ==
                 core::notification_level::mentions_only);
    PCHAT_EXPECT(rt2.notifications.summary().find("muted_senders=1") != std::string::npos);
    PCHAT_EXPECT(rt2.notifications.summary().find("vip=1") != std::string::npos);
    // Verify muted sender and VIP sender rules actually restored and behave correctly when DND off.
    rt2.notifications.set_dnd(false);
    core::timeline_event noisy_ev;
    noisy_ev.sender = core::user_id{"@noisy:example.org"};
    noisy_ev.body = "hello";
    PCHAT_EXPECT(!rt2.notifications.evaluate(*store2.find_room(rid1.value), noisy_ev).notify);
    core::timeline_event vip_ev;
    vip_ev.sender = core::user_id{"@oncall:progressive.chat"};
    vip_ev.body = "ping";
    PCHAT_EXPECT(rt2.notifications.evaluate(*store2.find_room(rid1.value), vip_ev).highlight);
    PCHAT_EXPECT(store2.active_account_filter.has_value() &&
                 store2.active_account_filter->value == "mx-work");
    PCHAT_EXPECT(store2.active_room.has_value() && store2.active_room->value == rid2.value);
    const auto &tl = store2.timelines[rid2.value];
    PCHAT_EXPECT(tl.size() == 1u && tl[0].kind == core::message_kind::redacted);
  }

  // Native C ABI session persistence roundtrip (iOS/macOS/Win32 shared bridge).
  pchat_ios_engine_init();
  PCHAT_EXPECT(pchat_ios_select_account("irc-libera") == 1);
  pchat_ios_submit_input("/notify dnd on");
  pchat_ios_submit_input("/notify keyword release");
  PCHAT_EXPECT(std::string_view(pchat_ios_notifications_summary()).find("[DND]") !=
               std::string_view::npos);
  PCHAT_EXPECT(pchat_ios_save_session(abi_vault_file.c_str(), "apple-m41-pass") == 1);

  // Mutate state away, verify wrong passphrase rejected, then restore cleanly.
  PCHAT_EXPECT(pchat_ios_select_account("all") == 1);
  pchat_ios_submit_input("/notify dnd off");
  PCHAT_EXPECT(std::string_view(pchat_ios_active_account_label()) == "All");
  PCHAT_EXPECT(std::string_view(pchat_ios_notifications_summary()).find("[LIVE]") !=
               std::string_view::npos);
  PCHAT_EXPECT(pchat_ios_restore_session(abi_vault_file.c_str(), "bad-pass") == 0);
  PCHAT_EXPECT(pchat_ios_restore_session(abi_vault_file.c_str(), "apple-m41-pass") == 1);
  PCHAT_EXPECT(std::string_view(pchat_ios_active_account_label()) == "irc-libera");
  PCHAT_EXPECT(std::string_view(pchat_ios_notifications_summary()).find("[DND]") !=
               std::string_view::npos);
  PCHAT_EXPECT(pchat_ios_select_account("all") == 1);
  pchat_ios_submit_input("/notify dnd off");

  std::filesystem::remove_all(tmp_dir, ec);
}

void test_m42_invites_knock_spaces_previews_and_voice() {
  // 1. Offline Matrix /sync rooms.invite ingestion + /invites + rooms.leave cleanup.
  core::chat_store store;
  const core::room_id hq{"!hq:progressive.chat"};
  core::room_summary rs;
  rs.id = hq;
  rs.account = core::account_id{"mx-main"};
  rs.protocol = core::protocol_kind::matrix;
  rs.name = "HQ";
  store.rooms.push_back(rs);

  const std::string sync_invite_json = R"({
    "next_batch": "s_inv_1",
    "rooms": {
      "invite": {
        "!inv1:progressive.chat": {
          "invite_state": {
            "events": [
              {"type":"m.room.name","content":{"name":"Core Developers"}},
              {"type":"m.room.topic","content":{"topic":"Pure C++26 architecture"}},
              {"type":"m.room.avatar","content":{"url":"mxc://progressive.chat/core"}},
              {"type":"m.room.member","sender":"@alice:progressive.chat","content":{"membership":"invite","is_direct":true}}
            ]
          }
        },
        "!inv2:progressive.chat": {
          "invite_state": {
            "events": [
              {"type":"m.room.name","content":{"name":"Spam Room"}},
              {"type":"m.room.member","sender":"@bot:example.org","content":{"membership":"invite","is_direct":false}}
            ]
          }
        }
      }
    }
  })";
  const auto sout = proto::matrix::ingest_sync_response(
      store, core::account_id{"mx-main"}, "@anton:progressive.chat", sync_invite_json);
  PCHAT_EXPECT(sout.ok && sout.invites_received == 2u);
  PCHAT_EXPECT(store.pending_invites.size() == 2u);

  runtime::runtime_state rt;
  runtime::live_worker worker;
  const auto inv_list = runtime::handle_slash_command("/invites", hq, store, rt, worker);
  PCHAT_EXPECT(inv_list.handled);
  PCHAT_EXPECT(inv_list.message.find("Core Developers") != std::string::npos);
  PCHAT_EXPECT(inv_list.message.find("[DM]") != std::string::npos);
  PCHAT_EXPECT(inv_list.message.find("Spam Room") != std::string::npos);

  // 2. Live HTTP loopback for /accept, /reject, /knock, /space create, /space add.
  mock_m42_http_server srv_ops;
  PCHAT_EXPECT(srv_ops.start(5u));
  rt.matrix.connected = true;
  rt.matrix.homeserver = srv_ops.base_url();
  rt.matrix.user = core::user_id{"@anton:progressive.chat"};
  rt.matrix.access_token = "syt_m42_tok";

  PCHAT_EXPECT(runtime::handle_slash_command("/accept !inv1:progressive.chat", hq, store, rt, worker)
                   .handled);
  PCHAT_EXPECT(runtime::handle_slash_command("/reject !inv2:progressive.chat", hq, store, rt, worker)
                   .handled);
  PCHAT_EXPECT(store.pending_invites.empty());
  PCHAT_EXPECT(runtime::handle_slash_command("/knock #vip:progressive.chat Let me in please", hq,
                                             store, rt, worker)
                   .handled);
  PCHAT_EXPECT(
      runtime::handle_slash_command("/space create Engineering public", hq, store, rt, worker)
          .handled);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/space add !space-eng:progressive.chat !hq:progressive.chat progressive.chat",
                   hq, store, rt, worker)
                   .handled);
  PCHAT_EXPECT(store.find_room(hq.value)->parent_spaces.size() == 1u);

  std::vector<std::string> op_notices;
  const auto deadline1 = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (op_notices.size() < 5u && std::chrono::steady_clock::now() < deadline1) {
    for (auto &ev : worker.drain_events()) {
      if (auto *n = std::get_if<runtime::ev_notice>(&ev))
        op_notices.push_back(n->text);
    }
    if (op_notices.size() < 5u)
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  srv_ops.stop();
  PCHAT_EXPECT(op_notices.size() == 5u);
  const auto reqs1 = srv_ops.requests();
  PCHAT_EXPECT(reqs1.size() == 5u);
  PCHAT_EXPECT(reqs1[0].method == "POST" && reqs1[0].path.find("/join/") != std::string::npos);
  PCHAT_EXPECT(reqs1[1].method == "POST" && reqs1[1].path.find("/leave") != std::string::npos);
  PCHAT_EXPECT(reqs1[2].method == "POST" && reqs1[2].path.find("/knock/") != std::string::npos &&
               reqs1[2].body.find("Let me in please") != std::string::npos);
  PCHAT_EXPECT(reqs1[3].method == "POST" && reqs1[3].path.find("/createRoom") != std::string::npos &&
               reqs1[3].body.find("\"m.space\"") != std::string::npos);
  PCHAT_EXPECT(reqs1[4].method == "PUT" &&
               reqs1[4].path.find("/state/m.space.child/") != std::string::npos &&
               reqs1[4].body.find("\"suggested\":true") != std::string::npos &&
               reqs1[4].body.find("progressive.chat") != std::string::npos);

  // 3. Direct unit check of OpenGraph extractor & MSC3246 WAV waveform analyzer.
  const auto og_unit = core::media::extract_opengraph_preview(
      "https://progressive.chat/docs",
      "<html><head><title>  Fallback &amp; Title </title>"
      "<meta name=\"description\" content=\"Fast &#39;C++26&#39; client\"/></head></html>");
  PCHAT_EXPECT(og_unit.valid);
  PCHAT_EXPECT(og_unit.title == "Fallback & Title");
  PCHAT_EXPECT(og_unit.description == "Fast 'C++26' client");

  const auto wav_bytes = make_test_wav_clip();
  const auto wav_info = core::media::analyze_wav_voice_message(wav_bytes, 48);
  PCHAT_EXPECT(wav_info.valid);
  PCHAT_EXPECT(wav_info.sample_rate == 8000u && wav_info.channels == 1u);
  PCHAT_EXPECT(wav_info.duration_ms == 1000u);
  PCHAT_EXPECT(wav_info.samples.size() == 48u);
  std::uint16_t peak = 0;
  for (std::uint16_t v : wav_info.samples) {
    PCHAT_EXPECT(v <= 1024u);
    peak = std::max(peak, v);
  }
  PCHAT_EXPECT(peak > 150u);
  const std::string ascii_wf = core::media::render_waveform_ascii(wav_info.samples, 20);
  PCHAT_EXPECT(ascii_wf.size() == 20u);

  // 4. Live HTTP loopback for MSC4095 /preview and E2EE MSC3245/MSC3246 /voice.
  const auto ws_dir =
      std::filesystem::temp_directory_path() /
      ("pchat_m42_ws_" +
       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  std::error_code ec;
  std::filesystem::create_directories(ws_dir, ec);
  {
    std::ofstream ofs(ws_dir / "clip.wav", std::ios::binary);
    ofs.write(reinterpret_cast<const char *>(wav_bytes.data()),
              static_cast<std::streamsize>(wav_bytes.size()));
  }
  rt.executor.set_workspace(ws_dir);

  mock_m42_http_server srv_media;
  PCHAT_EXPECT(srv_media.start(4u));
  rt.matrix.homeserver = srv_media.base_url();

  // First enqueue /preview and await notice.
  const auto pv_cmd = runtime::handle_slash_command(
      "/preview " + srv_media.base_url() + "/og-article Check out C++26", hq, store, rt, worker);
  PCHAT_EXPECT(pv_cmd.handled);
  bool got_preview = false;
  const auto deadline2 = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (!got_preview && std::chrono::steady_clock::now() < deadline2) {
    for (auto &ev : worker.drain_events()) {
      if (auto *n = std::get_if<runtime::ev_notice>(&ev)) {
        if (n->text.find("Sent MSC4095 preview") != std::string::npos)
          got_preview = true;
      }
    }
    if (!got_preview)
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  PCHAT_EXPECT(got_preview);

  // Next enqueue /voice (E2EE AES-256-CTR + MSC3245/MSC3246 waveform) and await upload event.
  const auto vox_cmd = runtime::handle_slash_command("/voice clip.wav", hq, store, rt, worker);
  PCHAT_EXPECT(vox_cmd.handled && vox_cmd.message.find("1000ms") != std::string::npos);
  bool got_voice = false;
  const auto deadline3 = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (!got_voice && std::chrono::steady_clock::now() < deadline3) {
    for (auto &ev : worker.drain_events()) {
      if (auto *up = std::get_if<runtime::ev_matrix_media_uploaded>(&ev)) {
        PCHAT_EXPECT(up->error.empty());
        PCHAT_EXPECT(up->encrypted);
        PCHAT_EXPECT(up->mxc_uri == "mxc://progressive.chat/voice42");
        PCHAT_EXPECT(!up->event_id.empty());
        got_voice = true;
      }
    }
    if (!got_voice)
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  PCHAT_EXPECT(got_voice);
  srv_media.stop();

  const auto reqs2 = srv_media.requests();
  PCHAT_EXPECT(reqs2.size() == 4u);
  PCHAT_EXPECT(reqs2[0].method == "GET" && reqs2[0].path == "/og-article");
  PCHAT_EXPECT(reqs2[1].method == "PUT" &&
               reqs2[1].path.find("/send/m.room.message/") != std::string::npos);
  PCHAT_EXPECT(reqs2[2].method == "POST" &&
               reqs2[2].path.find("/_matrix/media/v3/upload") == 0);
  PCHAT_EXPECT(reqs2[3].method == "PUT" &&
               reqs2[3].path.find("/send/m.room.message/") != std::string::npos);

  // Parse outbound MSC4095 link preview event back through parse_message_event.
  {
    const auto lp_content = core::json::parse(reqs2[1].body);
    PCHAT_EXPECT(lp_content.has_value() && lp_content->is_object());
    core::json::object ev_obj;
    ev_obj.insert_or_assign("event_id", core::json::value("$lp-rt"));
    ev_obj.insert_or_assign("sender", core::json::value("@anton:progressive.chat"));
    ev_obj.insert_or_assign("type", core::json::value("m.room.message"));
    ev_obj.insert_or_assign("origin_server_ts",
                            core::json::value(static_cast<std::int64_t>(1760000200000LL)));
    ev_obj.insert_or_assign("content", *lp_content);
    const auto parsed = proto::matrix::parse_message_event(hq, core::json::value(std::move(ev_obj)));
    PCHAT_EXPECT(parsed.has_value());
    PCHAT_EXPECT(parsed->body == "Check out C++26");
    PCHAT_EXPECT(parsed->previews.size() == 1u);
    PCHAT_EXPECT(parsed->previews[0].title == "Progressive & Fast");
    PCHAT_EXPECT(parsed->previews[0].description == "Pure C++26 \"Zero Rust\" Engine");
    PCHAT_EXPECT(parsed->previews[0].site_name == "Progressive Chat");
    PCHAT_EXPECT(parsed->previews[0].image_mxc == "mxc://progressive.chat/ogthumb");
  }

  // Parse outbound MSC3245/MSC3246 E2EE voice event back through parse_message_event.
  {
    const auto vox_content = core::json::parse(reqs2[3].body);
    PCHAT_EXPECT(vox_content.has_value() && vox_content->is_object());
    PCHAT_EXPECT(vox_content->string_at("msgtype", "") == "m.audio");
    PCHAT_EXPECT(vox_content->find("org.matrix.msc3245.voice") != nullptr);
    PCHAT_EXPECT(vox_content->find("file") != nullptr);
    core::json::object ev_obj;
    ev_obj.insert_or_assign("event_id", core::json::value("$vox-rt"));
    ev_obj.insert_or_assign("sender", core::json::value("@anton:progressive.chat"));
    ev_obj.insert_or_assign("type", core::json::value("m.room.message"));
    ev_obj.insert_or_assign("origin_server_ts",
                            core::json::value(static_cast<std::int64_t>(1760000300000LL)));
    ev_obj.insert_or_assign("content", *vox_content);
    const auto parsed = proto::matrix::parse_message_event(hq, core::json::value(std::move(ev_obj)));
    PCHAT_EXPECT(parsed.has_value());
    PCHAT_EXPECT(parsed->kind == core::message_kind::media);
    PCHAT_EXPECT(parsed->attachment.has_value());
    PCHAT_EXPECT(parsed->attachment->encrypted);
    PCHAT_EXPECT(parsed->attachment->mxc_url == "mxc://progressive.chat/voice42");
    PCHAT_EXPECT(parsed->attachment->duration_ms == 1000u);
    PCHAT_EXPECT(parsed->attachment->waveform.size() == 48u);
  }

  std::filesystem::remove_all(ws_dir, ec);
}

}  // namespace

extern "C++" int main() {
  wsa_guard wsa;
  test_m41_vault_v4_session_autosave_and_c_abi();
  test_m42_invites_knock_spaces_previews_and_voice();
  return 0;
}
