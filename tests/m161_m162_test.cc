// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 161 + Milestone 162 (89th Headless C++26 CTest Suite):
//   * M161: Pure C++26 RFC 4960 SCTP Chunk Codec with Castagnoli CRC-32C (`"123456789" == 0xE3069283`)
//           + RFC 8832 WebRTC DCEP (`DATA_CHANNEL_OPEN`/`ACK`) + `webrtc_datachannel_mux`
//   * M162: Real-Time Video Frame RTP Packetizer & Reassembler (VP8/AV1 descriptor), Simulcast
//           Layer Selector (`q`/`h`/`f`), TWCC Congestion-Control Bandwidth Estimator, and
//           Screen-Share Dirty-Tile Diff Codec + `/call datachannel|simulcast`, `/doctor`, C ABI
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m161_m162;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.proto.matrix.rtc;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // -------------------------------------------------------------------------
  // 1. M161: Castagnoli CRC-32C, SCTP DATA Framing & RFC 8832 WebRTC DCEP
  // -------------------------------------------------------------------------
  {
    const std::string tv = "123456789";
    const std::uint32_t crc = proto::matrix::rtc::crc32c_castagnoli(
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(tv.data()), tv.size()));
    PCHAT_EXPECT(crc == 0xE3069283u);

    proto::matrix::rtc::webrtc_datachannel_mux alice, bob;
    const auto open_wire = alice.open_channel("agent-rpc", "jsonrpc/2.0");
    // Corrupted SCTP byte must fail CRC-32C check
    auto bad_wire = open_wire;
    bad_wire.back() ^= 0xFFu;
    PCHAT_EXPECT(!bob.on_sctp_packet(bad_wire).valid);

    const auto open_rx = bob.on_sctp_packet(open_wire);
    PCHAT_EXPECT(open_rx.valid && open_rx.is_dcep_open && open_rx.label == "agent-rpc" &&
                 open_rx.reply_wire.has_value());
    const auto ack_rx = alice.on_sctp_packet(*open_rx.reply_wire);
    PCHAT_EXPECT(ack_rx.valid && ack_rx.is_dcep_ack);
    PCHAT_EXPECT(alice.find_channel(open_rx.stream_id)->open_acked);

    const auto msg_wire = alice.send_text(open_rx.stream_id, R"({"op":"ping"})");
    PCHAT_EXPECT(msg_wire.has_value());
    const auto msg_rx = bob.on_sctp_packet(*msg_wire);
    PCHAT_EXPECT(msg_rx.valid && msg_rx.text == R"({"op":"ping"})");
  }

  // -------------------------------------------------------------------------
  // 2. M162: Video RTP Packetizer, TWCC BWE, Simulcast & Screen-Share Tile Diff
  // -------------------------------------------------------------------------
  {
    std::vector<std::uint8_t> keyframe(3500u);
    for (std::size_t i = 0; i < keyframe.size(); ++i)
      keyframe[i] = static_cast<std::uint8_t>((i * 13u + 7u) & 0xFFu);
    std::uint16_t seq = 100;
    const auto pkts = proto::matrix::rtc::packetize_video_frame_rtp(
        keyframe, seq, 90000u, 0x11223344u, 1100u, true);
    PCHAT_EXPECT(pkts.size() == 4u && pkts.back().header.marker);
    const auto reassembled = proto::matrix::rtc::reassemble_video_frame_rtp(pkts);
    PCHAT_EXPECT(reassembled.has_value() && *reassembled == keyframe);

    proto::matrix::rtc::twcc_bandwidth_estimator bwe;
    for (int i = 0; i < 15; ++i)
      bwe.on_feedback(20, 20, 1200, false);
    PCHAT_EXPECT(bwe.estimated_bps() >= 1'500'000u &&
                 bwe.recommended_layer() == proto::matrix::rtc::simulcast_layer::high_f);
    for (int i = 0; i < 10; ++i)
      bwe.on_feedback(20, 60, 1200, true);
    PCHAT_EXPECT(bwe.recommended_layer() == proto::matrix::rtc::simulcast_layer::low_q);

    // Screen-share tile diff: 64x64 frame with 1 modified 16x16 tile -> only 1 dirty tile!
    std::vector<std::uint8_t> prev(64u * 64u, 0x10u);
    std::vector<std::uint8_t> cur = prev;
    cur[20u * 64u + 20u] = 0xFEu;
    const auto tiles = proto::matrix::rtc::encode_screen_tile_diff(prev, cur, 64, 64, 16);
    PCHAT_EXPECT(tiles.size() == 1u && tiles[0].tx == 16u && tiles[0].ty == 16u);
    proto::matrix::rtc::apply_screen_tile_diff(prev, tiles, 64, 64, 16);
    PCHAT_EXPECT(prev == cur);
  }

  // -------------------------------------------------------------------------
  // 3. Slash Commands, `/doctor` & Native C ABI
  // -------------------------------------------------------------------------
  core::chat_store store;
  const core::room_id rid{"!rtc:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.protocol = core::protocol_kind::matrix;
    rs.name = "RTC Lab";
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }
  wm::workspace_manager wm_mgr;
  wm_mgr.apply_chat_preset(rid.value);
  runtime::runtime_state rt;
  runtime::live_worker worker;

  PCHAT_EXPECT(runtime::handle_slash_command("/call datachannel whiteboard draw-rect", rid, store,
                                             rt, worker, &wm_mgr)
                   .message.find("VERIFIED") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/call simulcast", rid, store, rt, worker, &wm_mgr)
                   .message.find("est_bps=") != std::string::npos);

  const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
  PCHAT_EXPECT(doc.find("\"webrtc_datachannels\":1") != std::string::npos);

  pchat_ios_engine_init();
  const std::string wj = pchat_ios_webrtc_data_json();
  PCHAT_EXPECT(wj.find("\"twcc_estimated_bps\"") != std::string::npos);

  worker.stop();
  return pchat::test::finish("m161_m162");
}
