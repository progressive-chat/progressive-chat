// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 18 + Milestone 19 test suite:
//   * Matrix MSC4186 Simplified Sliding Sync (request builder, viewport ranges,
//     SYNC/INSERT/DELETE delta ops, to_device Megolm room-key auto-import, live
//     m.room.encrypted decryption, and typing indicator ingestion)
//   * Pure C++26 MPEG-1 Layer III (MP3) frame + 32-band polyphase synthesis
//     decoder producing 48kHz stereo float32 PCM for SDL3 AudioStream
//   * Cross-Signing Device Trust Registry (TOFU -> verified -> MITM key-mismatch
//     automatic blacklist) & PCV1 encrypted timeline history cache on disk
//   * Human-in-the-Loop (HITL) agent tool approval flow (/tool exec -> pending ->
//     /deny -> /approve -> /approve always respecting Cordis human-UI policy)
module;
#include "tests.h"

export module pchat.test.m18_m19;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.crypto.olm;
import pchat.net.http;
import pchat.store.vault;
import pchat.proto.matrix.client;
import pchat.applets.radio.stream;
import pchat.agent.harness;
import pchat.agent.protocols;
import pchat.agent.executor;
import pchat.runtime.worker;

extern "C++" int main() {
  using namespace pchat;

  // -------------------------------------------------------------------------
  // 1. Matrix MSC4186 Simplified Sliding Sync (delta ops + E2EE + typing)
  // -------------------------------------------------------------------------
  {
    proto::matrix::sliding_sync_session ss;
    ss.set_viewport(0, 29);
    ss.subscribe_room("!e2ee:matrix");
    const auto req = proto::matrix::build_msc4186_sliding_sync_request(
        "https://matrix.progressive.chat", "syt_tok", ss.config());
    PCHAT_EXPECT(req.method == "POST");
    PCHAT_EXPECT(req.url.find("simplified_msc3575/sync") != std::string::npos);
    PCHAT_EXPECT(req.body.find("\"visible_rooms\"") != std::string::npos);
    PCHAT_EXPECT(req.body.find("\"room_subscriptions\"") != std::string::npos);
    PCHAT_EXPECT(req.body.find("\"!e2ee:matrix\"") != std::string::npos);

    // Prepare real Megolm ciphertext & session key for to_device auto-import!
    auto meg_out = crypto::olm::megolm_outbound_session::create();
    const std::string skey = meg_out.session_key_b64();
    const std::string sid = meg_out.session_id();
    const auto enc_req = proto::matrix::build_encrypted_room_message_request(
        "https://matrix.progressive.chat", "syt_tok", "!e2ee:matrix", "txn1", "sender_curve",
        "DEV1", meg_out, "Sliding Sync E2EE hello!");

    const std::string ss_json_1 =
        std::string(R"({"pos":"p1","lists":{"visible_rooms":{"count":3,"ops":[{"op":"SYNC","range":[0,2],"room_ids":["!a:m","!e2ee:matrix","!c:m"]}]}},)") +
        R"("extensions":{"to_device":{"events":[{"type":"m.room_key","content":{"room_id":"!e2ee:matrix","session_id":")" +
        sid + R"(","session_key":")" + skey +
        R"("}}]},"typing":{"rooms":{"!e2ee:matrix":{"content":{"user_ids":["@alice:matrix"]}}}}},)" +
        R"("rooms":{"!e2ee:matrix":{"name":"E2EE Sliding Room","notification_count":2,"required_state":[{"type":"m.room.encryption","content":{"algorithm":"m.megolm.v1.aes-sha2"}}],"timeline":[{"event_id":"$enc1","sender":"@alice:matrix","origin_server_ts":1735000001,"type":"m.room.encrypted","content":)" +
        enc_req.body + R"(}]}}})";

    core::chat_store store;
    proto::matrix::sync_metrics metrics;
    proto::matrix::megolm_keyring keyring;
    const auto r1 = ss.ingest(store, core::account_id{"acc"}, "@me:matrix", ss_json_1, &metrics,
                              &keyring);
    PCHAT_EXPECT(r1.ok);
    PCHAT_EXPECT(r1.pos == "p1");
    PCHAT_EXPECT(r1.total_room_count == 3u);
    PCHAT_EXPECT(r1.room_keys_imported == 1u);
    PCHAT_EXPECT(r1.decrypted_events == 1u);
    PCHAT_EXPECT(ss.ordered_rooms().size() == 3u);
    PCHAT_EXPECT(ss.ordered_rooms()[1] == "!e2ee:matrix");

    const auto *rs = store.find_room("!e2ee:matrix");
    PCHAT_EXPECT(rs != nullptr && rs->name == "E2EE Sliding Room");
    PCHAT_EXPECT(rs->typing_users.size() == 1u && rs->typing_users[0] == "@alice:matrix");
    const auto *tl = store.timeline_of("!e2ee:matrix");
    PCHAT_EXPECT(tl != nullptr && tl->size() == 1u &&
                 (*tl)[0].body == "Sliding Sync E2EE hello!" && (*tl)[0].encrypted);

    // Round 2 delta ops: DELETE index 2 ("!c:m"), INSERT "!top:m" at index 0
    const std::string ss_json_2 =
        R"({"pos":"p2","lists":{"visible_rooms":{"count":3,"ops":[{"op":"DELETE","index":2},{"op":"INSERT","index":0,"room_id":"!top:m"}]}}})";
    const auto r2 = ss.ingest(store, core::account_id{"acc"}, "@me:matrix", ss_json_2, &metrics,
                              &keyring);
    PCHAT_EXPECT(r2.ok && r2.pos == "p2" && r2.ops_applied == 2u);
    PCHAT_EXPECT(ss.ordered_rooms().size() == 3u);
    PCHAT_EXPECT(ss.ordered_rooms()[0] == "!top:m");
    PCHAT_EXPECT(ss.ordered_rooms()[2] == "!e2ee:matrix");
  }

  // -------------------------------------------------------------------------
  // 2. Pure C++26 MPEG-1 Layer III (MP3) 32-band polyphase synthesis -> 48kHz PCM
  // -------------------------------------------------------------------------
  {
    // Synthesize a valid 417-byte MPEG-1 Layer III 128kbps 44.1kHz stereo frame.
    std::vector<std::uint8_t> mp3_frame(417, 0u);
    mp3_frame[0] = 0xFFu;
    mp3_frame[1] = 0xFBu;  // MPEG-1, Layer III, no CRC
    mp3_frame[2] = 0x90u;  // 128 kbps, 44100 Hz, no padding
    mp3_frame[3] = 0x00u;  // Stereo
    for (std::size_t i = 4; i < mp3_frame.size(); ++i)
      mp3_frame[i] = static_cast<std::uint8_t>((i * 37u + 19u) & 0xFFu);

    const auto hdr = applets::radio::stream::parse_mpeg_audio_header(mp3_frame);
    PCHAT_EXPECT(hdr.valid && hdr.frame_bytes == 417u);
    const auto si = applets::radio::stream::parse_mpeg1_layer3_side_info(mp3_frame, hdr);
    PCHAT_EXPECT(si.valid);

    applets::radio::stream::mpeg_audio_decoder dec;
    const auto pcm48 = dec.decode_frame_to_stereo_48k(mp3_frame, hdr);
    PCHAT_EXPECT(dec.frames_decoded() == 1u);
    PCHAT_EXPECT(pcm48.size() >= 2400u);  // 1152 @ 44.1k -> ~1253 stereo frames @ 48k = ~2506 floats
    bool any_nonzero = false;
    bool all_bounded = true;
    for (float sample : pcm48) {
      if (sample != 0.0f)
        any_nonzero = true;
      if (sample < -1.0f || sample > 1.0f)
        all_bounded = false;
    }
    PCHAT_EXPECT(any_nonzero && all_bounded);

    applets::radio::stream::radio_stream_probe probe;
    applets::radio::stream::inspect_audio_payload(mp3_frame, probe);
    PCHAT_EXPECT(probe.codec == "MP3" && probe.frames_parsed == 1u &&
                 !probe.decoded_pcm_48k.empty());
  }

  // -------------------------------------------------------------------------
  // 3. E2EE Device Trust Registry (MITM detection) + PCV1 Encrypted Timeline Cache
  // -------------------------------------------------------------------------
  {
    store::device_trust_store trust;
    const auto o1 = trust.observe_device("@alice:m", "DEV1", "ed_key_original", "curve_1", 100);
    PCHAT_EXPECT(o1 == store::observe_device_result::added_tofu);
    PCHAT_EXPECT(trust.should_encrypt_for("@alice:m", "DEV1", false));
    PCHAT_EXPECT(!trust.should_encrypt_for("@alice:m", "DEV1", true));  // Not verified yet

    PCHAT_EXPECT(trust.mark_verified("@alice:m", "DEV1", true, 200));
    PCHAT_EXPECT(trust.should_encrypt_for("@alice:m", "DEV1", true));

    // Persistence roundtrip before MITM event
    const std::string saved_trust = trust.to_json();
    store::device_trust_store reloaded;
    PCHAT_EXPECT(reloaded.load_json(saved_trust));
    PCHAT_EXPECT(reloaded.should_encrypt_for("@alice:m", "DEV1", true));

    // Simulate key substitution (MITM) on same device ID -> must blacklist immediately!
    const auto mitm = reloaded.observe_device("@alice:m", "DEV1", "ed_key_SPOOFED", "curve_1", 300);
    PCHAT_EXPECT(mitm == store::observe_device_result::key_mismatch_blocked);
    PCHAT_EXPECT(!reloaded.should_encrypt_for("@alice:m", "DEV1", false));

    // PCV1 encrypted timeline history cache save/load on disk
    core::chat_store orig;
    core::room_summary room;
    room.id = core::room_id{"!vault:m"};
    room.name = "Vault Room";
    room.encryption = core::encryption_state::verified;
    orig.rooms.push_back(room);
    core::timeline_event ev;
    ev.id = core::event_id{"$ev1"};
    ev.room = room.id;
    ev.sender = core::user_id{"@anton:m"};
    ev.sender_display_name = "Anton";
    ev.body = "Top secret encrypted history entry";
    ev.encrypted = true;
    orig.append_event(ev);

    const std::filesystem::path cache_file =
        std::filesystem::temp_directory_path() / "pchat_m19_history.pcv1";
    std::error_code ec;
    std::filesystem::remove(cache_file, ec);
    PCHAT_EXPECT(store::save_encrypted_timeline_cache(cache_file, orig, "strong-passphrase"));

    core::chat_store wrong_store;
    PCHAT_EXPECT(store::load_encrypted_timeline_cache(cache_file, wrong_store, "wrong-pass") == 0u);

    core::chat_store restored;
    PCHAT_EXPECT(
        store::load_encrypted_timeline_cache(cache_file, restored, "strong-passphrase") == 1u);
    const auto *rtl = restored.timeline_of("!vault:m");
    PCHAT_EXPECT(rtl != nullptr && rtl->size() == 1u &&
                 (*rtl)[0].body == "Top secret encrypted history entry" && (*rtl)[0].encrypted);
    std::filesystem::remove(cache_file, ec);
  }

  // -------------------------------------------------------------------------
  // 4. Human-in-the-Loop (HITL) Tool Approval Gate & /trust slash commands
  // -------------------------------------------------------------------------
  {
    core::chat_store chat;
    runtime::runtime_state rt;
    runtime::live_worker worker;
    const core::room_id room{"agent:pchat-core"};

    // Default policy is auto_read_ask_write -> /tool exec must pause for HITL confirmation!
    const auto ask1 =
        runtime::handle_slash_command("/tool exec echo HITL_DENIED", room, chat, rt, worker);
    PCHAT_EXPECT(ask1.handled);
    PCHAT_EXPECT(rt.pending_approval.active);
    PCHAT_EXPECT(rt.pending_approval.request.tool_name == "run_command");

    const auto denied = runtime::handle_slash_command("/deny", room, chat, rt, worker);
    PCHAT_EXPECT(denied.handled && !rt.pending_approval.active);
    PCHAT_EXPECT(rt.executor.terminal().text().find("HITL_DENIED") == std::string::npos);

    // Re-issue and approve once -> executes cleanly and streams into VT100 terminal!
    (void)runtime::handle_slash_command("/tool exec echo HITL_APPROVED_OK", room, chat, rt, worker);
    PCHAT_EXPECT(rt.pending_approval.active);
    const auto approved = runtime::handle_slash_command("/approve", room, chat, rt, worker);
    PCHAT_EXPECT(approved.handled && !rt.pending_approval.active);
    PCHAT_EXPECT(approved.message.find("HITL_APPROVED_OK") != std::string::npos);
    PCHAT_EXPECT(rt.executor.terminal().text().find("HITL_APPROVED_OK") != std::string::npos);
    PCHAT_EXPECT(rt.agent_cfg.approvals == agent::approval_policy::auto_read_ask_write);

    // Approve always upgrades policy via control_caller::human_ui cleanly!
    (void)runtime::handle_slash_command("/tool exec echo HITL_ALWAYS_OK", room, chat, rt, worker);
    const auto always = runtime::handle_slash_command("/approve always", room, chat, rt, worker);
    PCHAT_EXPECT(always.handled && !rt.pending_approval.active);
    PCHAT_EXPECT(rt.agent_cfg.approvals == agent::approval_policy::full_auto_sandboxed);

    // /trust slash command flow
    const auto t1 = runtime::handle_slash_command("/trust observe @bob:m D1 ed_k1", room, chat, rt,
                                                  worker);
    PCHAT_EXPECT(t1.handled && rt.device_trust.size() == 1u);
    const auto t2 =
        runtime::handle_slash_command("/trust verify @bob:m D1", room, chat, rt, worker);
    PCHAT_EXPECT(t2.handled && rt.device_trust.should_encrypt_for("@bob:m", "D1", true));
    const auto t3 = runtime::handle_slash_command("/trust observe @bob:m D1 ed_EVIL", room, chat,
                                                  rt, worker);
    PCHAT_EXPECT(t3.handled && t3.message.find("BLACKLISTED") != std::string::npos);
    PCHAT_EXPECT(!rt.device_trust.should_encrypt_for("@bob:m", "D1", false));
  }

  return pchat::test::finish("pchat-m18-m19");
}
