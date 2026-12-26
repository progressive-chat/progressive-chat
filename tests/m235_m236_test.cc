// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 235 + Milestone 236 (126th Headless C++26 CTest Suite):
//   * M235-M236: Centennial Matrix Spec Milestone -- 100 Implemented Matrix MSCs
//                (153 Total Protocol Specs: 100 Matrix MSCs + 25 IRCv3 + 28 XMPP XEPs)
//                covering MSC3414, MSC4362, MSC3981, MSC4028, MSC4115, MSC4180,
//                MSC4144, MSC4284, MSC3779, and MSC4210 + Shared C ABI `pchat_ios_msc100_summary_json`
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m235_m236;

import std;
import pchat.crypto.olm;
import pchat.proto.matrix.client;

using namespace pchat;

extern "C++" int main() {
  // 1. Verify exact Centennial 100-MSC count (`v3 == 90`, `v4 == 100`).
  PCHAT_EXPECT(proto::matrix::total_implemented_msc_count_v3() == 90u);
  PCHAT_EXPECT(proto::matrix::total_implemented_msc_count_v4() == 100u);

  // 2. MSC3414 & MSC4362: Megolm-encrypted room state event round-trip.
  {
    auto out_sess = crypto::olm::megolm_outbound_session::create();
    auto in_sess =
        crypto::olm::megolm_inbound_session::import_session_key(out_sess.session_key_b64());
    PCHAT_EXPECT(in_sess.has_value());
    const auto req = proto::matrix::build_msc3414_encrypted_state_request(
        "https://matrix.org", "tok", "!sec:matrix.org", "m.room.name", "",
        R"({"name":"Secret Hydra Room"})", "curve25519_key", "DEV1", out_sess);
    PCHAT_EXPECT(req.method == "PUT");
    PCHAT_EXPECT(req.url.find("/state/m.room.state.encrypted/") != std::string::npos);
    PCHAT_EXPECT(req.body.find("org.matrix.msc4362.encrypted_state") != std::string::npos);

    const auto dec = proto::matrix::decrypt_msc3414_encrypted_state(req.body, *in_sess);
    PCHAT_EXPECT(dec.valid && dec.inner_type == "m.room.name");
    PCHAT_EXPECT(dec.content_json.find("Secret Hydra Room") != std::string::npos);

    const std::string cf = proto::matrix::build_msc4362_encrypted_state_create_flag("12");
    PCHAT_EXPECT(cf.find("\"room_version\":\"12\"") != std::string::npos &&
                 cf.find("\"org.matrix.msc4362.encrypted_state\":true") != std::string::npos);
  }

  // 3. MSC3981 Recursive Relations + MSC4028 Push + MSC4115 Membership + MSC4180 Thread Counts.
  {
    const auto rel = proto::matrix::build_msc3981_recursive_relations_request(
        "https://matrix.org", "tok", "!r:ex", "$ev1", 25u);
    PCHAT_EXPECT(rel.url.find("recurse=true&limit=25") != std::string::npos);

    PCHAT_EXPECT(proto::matrix::evaluate_msc4028_encrypted_push(true, false, true));
    PCHAT_EXPECT(!proto::matrix::evaluate_msc4028_encrypted_push(true, true, true));

    PCHAT_EXPECT(proto::matrix::parse_msc4115_event_membership(
                     R"({"type":"m.room.message","unsigned":{"membership":"join"}})") == "join");

    const auto ths = proto::matrix::parse_msc4180_thread_notifications(
        R"({"unread_thread_notifications":{"$t1":{"notification_count":4,"highlight_count":1}}})");
    PCHAT_EXPECT(ths.size() == 1u && ths[0].thread_root_id == "$t1" &&
                 ths[0].notification_count == 4u && ths[0].highlight_count == 1u);
  }

  // 4. MSC4144 Sticky Events + MSC4284 Policy Server + MSC3779 Sync Filter + MSC4210 r0 Audit.
  {
    const std::string st =
        proto::matrix::build_msc4144_sticky_event_envelope("m.call.member", R"({"ok":true})", 60000u);
    PCHAT_EXPECT(st.find("\"duration_ms\":60000") != std::string::npos);

    const std::string ps = proto::matrix::build_msc4284_policy_server_state_json(
        {"policy.progressive.chat", "ed25519:pub", true});
    PCHAT_EXPECT(ps.find("\"via\":\"policy.progressive.chat\"") != std::string::npos);

    const std::string flt = proto::matrix::build_msc3779_sync_filter_json(true, 15u);
    PCHAT_EXPECT(flt.find("\"lazy_load_members\":true") != std::string::npos &&
                 flt.find("\"limit\":15") != std::string::npos);

    const auto aud =
        proto::matrix::audit_msc4210_endpoint("https://matrix.org/_matrix/client/r0/sync");
    PCHAT_EXPECT(!aud.modern_compliant);
    PCHAT_EXPECT(aud.normalized_url == "https://matrix.org/_matrix/client/v3/sync");
  }

  // 5. Shared C ABI Centennial 100-MSC summary (`matrix_mscs: 100`, `total_protocol_specs: 153`).
  {
    pchat_ios_engine_init();
    const std::string s = pchat_ios_msc100_summary_json();
    PCHAT_EXPECT(s.find("\"matrix_mscs\":100") != std::string::npos);
    PCHAT_EXPECT(s.find("\"total_protocol_specs\":153") != std::string::npos);
  }

  return pchat::test::finish("m235_m236");
}
