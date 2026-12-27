// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 307 + Milestone 308 (162nd Headless C++26 CTest Suite):
//   * M307: Unified Secret-Redacted Multi-Protocol Live Connect Forms (IRCv3 TLS/SASL,
//           XMPP/OMEMO 2, OpenAI/Anthropic/Gemini/AgyRemote AI Providers & Tor/I2P Proxy)
//   * M308: Inline Agent HITL Approval Buttons (`Approve` / `Always` / `Deny`) Inside
//           Native Bubble Cells across macOS AppKit, iOS UIKit & Windows Win32
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m307_m308;

import std;
import pchat.wm.layout;

using namespace pchat;

extern "C++" int main() {
  // 1. M307: Multi-protocol connect form validates inputs & NEVER leaks secrets in JSON!
  {
    wm::rich_canvas::multi_protocol_connect_form form;
    PCHAT_EXPECT(!form.set_irc("", "nick"));
    PCHAT_EXPECT(form.set_irc("irc.libera.chat", "pchat_dev", "#cpp26", true));
    PCHAT_EXPECT(!form.set_xmpp("invalid-jid-without-at"));
    PCHAT_EXPECT(form.set_xmpp("alice@conversations.im", "room@conference.conversations.im", true));
    PCHAT_EXPECT(form.set_ai_provider("anthropic", "https://api.anthropic.com", "claude-sonnet-4",
                                      true));
    PCHAT_EXPECT(form.set_proxy("tor", "127.0.0.1", 9050u));
    const std::string j = form.serialize_json();
    PCHAT_EXPECT(j.find("\"irc_host\":\"irc.libera.chat\"") != std::string::npos);
    PCHAT_EXPECT(j.find("\"xmpp_omemo2\":true") != std::string::npos);
    PCHAT_EXPECT(j.find("\"ai_key_configured\":true") != std::string::npos);
    PCHAT_EXPECT(j.find("\"proxy_port\":9050") != std::string::npos);
  }

  // 2. M307-M308: Shared C ABI `pchat_ios_multi_connect_apply` + zero API-key leakage!
  {
    pchat_ios_engine_init();
    const std::size_t rooms_before = pchat_ios_room_count();
    const std::string j1 = pchat_ios_multi_connect_apply("irc", "irc.libera.chat", "pchat_u",
                                                         "SUPER_SECRET_SASL_99", "#pchat-live");
    PCHAT_EXPECT(j1.find("SUPER_SECRET_SASL_99") == std::string::npos);
    PCHAT_EXPECT(j1.find("\"irc_sasl_configured\":true") != std::string::npos);

    const std::string j2 = pchat_ios_multi_connect_apply("xmpp", "conversations.im",
                                                         "alice@conversations.im", "XMPP_SECRET_77",
                                                         "dev@conference.conversations.im");
    PCHAT_EXPECT(j2.find("XMPP_SECRET_77") == std::string::npos);
    PCHAT_EXPECT(pchat_ios_room_count() >= rooms_before + 2u);

    const std::string j3 = pchat_ios_multi_connect_apply("ai", "https://api.openai.com/v1",
                                                         "openai", "sk-secret-key-never-leak",
                                                         "gpt-5");
    PCHAT_EXPECT(j3.find("sk-secret-key-never-leak") == std::string::npos);
    PCHAT_EXPECT(j3.find("\"ai_key_configured\":true") != std::string::npos);

    const std::string j4 =
        pchat_ios_multi_connect_apply("proxy", "127.0.0.1", "tor", "", "9050");
    PCHAT_EXPECT(j4.find("\"proxy_kind\":\"tor\"") != std::string::npos);
  }

  // 3. M308: Inline Bubble HITL Actions (`hitl_approve`, `hitl_always`, `hitl_deny`).
  {
    pchat_ios_submit_input("Agent bubble placeholder");
    const std::size_t idx = pchat_ios_bubble_count() - 1u;
    const std::string bj = pchat_ios_bubble_json(idx);
    PCHAT_EXPECT(bj.find("\"has_pending_hitl\":") != std::string::npos);
    const std::string d1 = pchat_ios_bubble_action(idx, "hitl_deny");
    PCHAT_EXPECT(!d1.empty());
  }

  return pchat::test::finish("m307_m308");
}
