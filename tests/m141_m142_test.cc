// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 141 + Milestone 142 (79th Headless C++26 CTest Suite):
//   * M141: MSC2244 Mass Redactions (`/mass-redact`), MSC3083/MSC3787/MSC3288 Restricted &
//           Knock-Restricted Spaces + Space Invites (`/restricted-check`), and MSC2815
//           Moderator-Gated Redacted/Edit Revision Audit
//   * M142: MSC1236 + MSC2762 Full Matrix Widget API v2 (`fromWidget` RPC host with Cordis HITL
//           modular capability negotiation via `/widget cap|rpc`), MSC2191 LaTeX/Math
//           (`data-mx-maths` extractor & HTML formatter via `/math`), and MSC4278 Media Preview
//           Controls (`/media-preview`), `/doctor`, `/` autocomplete & Native C ABI
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m141_m142;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.proto.matrix.client;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // -------------------------------------------------------------------------
  // 1. M141: MSC2244 Mass Redactions + MSC3083/3787/3288 Spaces + MSC2815 Audit
  // -------------------------------------------------------------------------
  {
    core::chat_store cs;
    core::room_summary rs;
    rs.id = core::room_id{"!mod:ex"};
    rs.powers.users["@mod:ex"] = 50;
    rs.powers.users["@regular:ex"] = 0;
    cs.rooms.push_back(std::move(rs));

    for (int i = 1; i <= 3; ++i) {
      core::timeline_event ev;
      ev.id = core::event_id{"$spam" + std::to_string(i)};
      ev.room = core::room_id{"!mod:ex"};
      ev.sender = core::user_id{"@spammer:ex"};
      ev.body = "spam " + std::to_string(i);
      if (i == 1)
        ev.edit_history.push_back({core::event_id{"$ed1"}, "original text", 100});
      cs.append_event(std::move(ev));
    }

    const auto plan = proto::matrix::plan_mass_redaction(cs, "!mod:ex", "@spammer:ex", "Spam flood");
    PCHAT_EXPECT(plan.event_ids.size() == 3u);
    const auto mreq = proto::matrix::build_msc2244_mass_redaction_request(
        "https://matrix.progressive.chat", "tok", plan);
    PCHAT_EXPECT(mreq.method == "POST" && mreq.url.find("msc2244") != std::string::npos &&
                 mreq.body.find("\"$spam3\"") != std::string::npos);

    // MSC3083 + MSC3787 + MSC3288 Restricted & Knock-Restricted Rooms
    const auto pol_r = proto::matrix::parse_join_rule_policy_json(
        R"({"join_rule":"restricted","allow":[{"type":"m.room_membership","room_id":"!space1:ex"}]})");
    const auto pol_kr = proto::matrix::parse_join_rule_policy_json(
        R"({"join_rule":"knock_restricted","allow":[{"type":"m.room_membership","room_id":"!space1:ex"}]})");
    const std::set<std::string, std::less<>> empty_sp;
    const std::set<std::string, std::less<>> member_sp = {"!space1:ex"};

    const auto d1 = proto::matrix::evaluate_restricted_join(pol_r, empty_sp, false);
    PCHAT_EXPECT(!d1.can_join && !d1.can_knock);
    const auto d2 = proto::matrix::evaluate_restricted_join(pol_r, member_sp, false);
    PCHAT_EXPECT(d2.can_join && d2.matched_space_id == "!space1:ex");
    const auto d3 = proto::matrix::evaluate_restricted_join(pol_kr, empty_sp, false);
    PCHAT_EXPECT(!d3.can_join && d3.can_knock);

    const auto sireq = proto::matrix::build_msc3288_space_invite_request(
        "https://matrix.progressive.chat", "tok", "!space1:ex", "@bob:ex", "Join our space");
    PCHAT_EXPECT(sireq.method == "POST" &&
                 sireq.body.find("\"org.matrix.msc3288.space_invite\":true") != std::string::npos);

    // MSC2815: Regular user MUST be denied redacted/edit audit; moderator allowed!
    PCHAT_EXPECT(!proto::matrix::extract_msc2815_audit_trail(cs, "!mod:ex", "$spam1", "@regular:ex")
                      .has_value());
    const auto aud = proto::matrix::extract_msc2815_audit_trail(cs, "!mod:ex", "$spam1", "@mod:ex");
    PCHAT_EXPECT(aud.has_value() && aud->revision_bodies.size() == 1u &&
                 aud->revision_bodies[0] == "original text");
  }

  // -------------------------------------------------------------------------
  // 2. M142: MSC1236/MSC2762 Widget API v2 + MSC2191 LaTeX/Math + MSC4278 Previews
  // -------------------------------------------------------------------------
  {
    proto::matrix::widget_api_host host;
    const std::string ver_resp = host.handle_from_widget(
        R"({"api":"fromWidget","requestId":"r1","widgetId":"neoboard","action":"supported_api_versions","data":{}})");
    PCHAT_EXPECT(ver_resp.find("org.matrix.msc2762") != std::string::npos);

    // Privileged send capability MUST be blocked without HITL approval
    const auto denied = host.negotiate_capabilities(
        "neoboard", {"org.matrix.msc2762.send:event:m.room.message"}, false);
    PCHAT_EXPECT(denied.empty());
    const std::string send_denied = host.handle_from_widget(
        R"({"api":"fromWidget","requestId":"r2","widgetId":"neoboard","action":"send_event","data":{"type":"m.room.message"}})");
    PCHAT_EXPECT(send_denied.find("MSC2762 capability denied") != std::string::npos);

    // After HITL approval, send_event succeeds!
    const auto ok_caps = host.negotiate_capabilities(
        "neoboard", {"org.matrix.msc2762.send:event:m.room.message"}, true);
    PCHAT_EXPECT(ok_caps.size() == 1u);
    const std::string send_ok = host.handle_from_widget(
        R"({"api":"fromWidget","requestId":"r3","widgetId":"neoboard","action":"send_event","data":{"type":"m.room.message"}})");
    PCHAT_EXPECT(send_ok.find("\"event_id\":\"$wid-ev-") != std::string::npos);

    // MSC2191 LaTeX/Math
    const std::string expr = R"(Price \$5, Euler $e^{i\pi}+1=0$ and $$E=mc^2$$)";
    const auto spans = proto::matrix::extract_msc2191_math_spans(expr);
    PCHAT_EXPECT(spans.size() == 2u && !spans[0].display && spans[0].latex == "e^{i\\pi}+1=0" &&
                 spans[1].display && spans[1].latex == "E=mc^2");
    const std::string html = proto::matrix::format_msc2191_html(expr);
    PCHAT_EXPECT(html.find("<span data-mx-maths=\"e^{i\\pi}+1=0\">") != std::string::npos &&
                 html.find("<div data-mx-maths=\"E=mc^2\">") != std::string::npos);

    // MSC4278 Media Preview Controls
    const auto e2ee_dec = proto::matrix::evaluate_msc4278_media_preview(
        proto::matrix::media_preview_policy::allow_all, true, false);
    PCHAT_EXPECT(!e2ee_dec.allow_server_preview && e2ee_dec.allow_client_bundled);
    const auto sup_dec = proto::matrix::evaluate_msc4278_media_preview(
        proto::matrix::media_preview_policy::allow_all, false, true);
    PCHAT_EXPECT(!sup_dec.allow_server_preview && !sup_dec.allow_client_bundled);
  }

  // -------------------------------------------------------------------------
  // 3. Slash Commands, `/doctor`, `/` Autocomplete & Native C ABI
  // -------------------------------------------------------------------------
  core::chat_store store;
  const core::room_id rid{"!hq:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.protocol = core::protocol_kind::matrix;
    rs.name = "HQ";
    rs.encryption = core::encryption_state::verified;
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
    core::timeline_event ev;
    ev.id = core::event_id{"$sp1"};
    ev.room = rid;
    ev.sender = core::user_id{"@bot:evil"};
    ev.body = "spam";
    store.append_event(std::move(ev));
  }

  wm::workspace_manager wm_mgr;
  wm_mgr.apply_chat_preset(rid.value);
  runtime::runtime_state rt;
  runtime::live_worker worker;

  PCHAT_EXPECT(runtime::handle_slash_command("/mass-redact @bot:evil flood", rid, store, rt, worker,
                                             &wm_mgr)
                   .message.find("events=1") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/restricted-check knock_restricted !sp1:ex", rid, store, rt, worker, &wm_mgr)
                   .message.find("can_knock=yes") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/widget cap board1 approve org.matrix.msc2762.send:event:m.room.message", rid,
                   store, rt, worker, &wm_mgr)
                   .message.find("approved=1/1") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command(
                   "/widget rpc {\"api\":\"fromWidget\",\"requestId\":\"1\",\"widgetId\":\"board1\",\"action\":\"content_loaded\",\"data\":{}}",
                   rid, store, rt, worker, &wm_mgr)
                   .message.find("\"loaded\":true") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/math Area is $A=\\pi r^2$", rid, store, rt, worker,
                                             &wm_mgr)
                   .message.find("data-mx-maths") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/media-preview off", rid, store, rt, worker, &wm_mgr)
                   .message.find("disabled") != std::string::npos);

  const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
  PCHAT_EXPECT(doc.find("\"widget_api_sessions\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"mass_redactions_planned\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"media_preview_policy\":\"disabled\"") != std::string::npos);

  const auto ac_mr = core::autocomplete::complete_composer_input("/mass-r", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_mr.items.empty() && ac_mr.items.front().insert_text == "/mass-redact");
  const auto ac_ma = core::autocomplete::complete_composer_input("/mat", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_ma.items.empty() && ac_ma.items.front().insert_text == "/math");

  pchat_ios_engine_init();
  const std::string wm_json = pchat_ios_widgets_mod_json();
  PCHAT_EXPECT(wm_json.find("\"widget_api_sessions\":") != std::string::npos &&
               wm_json.find("\"media_preview_policy\":") != std::string::npos);

  worker.stop();
  return pchat::test::finish("m141_m142");
}
