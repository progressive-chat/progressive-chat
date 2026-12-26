// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 185 + Milestone 186 (101st Headless C++26 CTest Suite -- 110K+ LOC!):
//   * M185: Resumable Chunked E2EE Media Transfer Engine (`chunked_media_transfer`: per-chunk
//           SHA-256 verification, out-of-order chunk resume, corrupt chunk rejection, full
//           SHA-256 reassembly) + Content-Addressed Deduplicating Blob Store (`dedup_blob_store`)
//   * M186: Multi-Protocol Wire-Format Packet & Frame Dissector (`pchat::net::dissect`:
//           RFC 5389 STUN, RFC 3550 RTP v2, RFC 4960 SCTP, Matrix JSON, XMPP XML, IRCv3),
//           `/media-stream`, `/dissect`, `/` autocomplete, `/doctor` & C ABI
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m185_m186;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.crypto.primitives;
import pchat.net.http;
import pchat.proto.matrix.media;
import pchat.store.vault;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {

  // 1. Resumable Chunked Media Transfer (out-of-order commit + corruption rejection + SHA-256).
  {
    crypto::byte_vec payload(200u);
    for (std::size_t i = 0; i < payload.size(); ++i)
      payload[i] = static_cast<std::uint8_t>((i * 37u + 11u) & 0xFFu);

    const auto manifest =
        proto::matrix::media::chunked_media_transfer::plan("tx-42", payload, 64u);
    PCHAT_EXPECT(manifest.chunks.size() == 4u);  // 64 + 64 + 64 + 8

    proto::matrix::media::chunked_media_transfer rx;
    rx.begin_receive(manifest);
    PCHAT_EXPECT(rx.missing_chunk_indices().size() == 4u);

    // Corrupted chunk #1 MUST be rejected!
    crypto::byte_vec bad(payload.begin() + 64, payload.begin() + 128);
    bad[0] ^= 0xFFu;
    PCHAT_EXPECT(!rx.commit_chunk(1u, bad));
    PCHAT_EXPECT(rx.corrupted_chunks_rejected() == 1u);

    // Out-of-order resume: 3 -> 0 -> 2 -> 1.
    for (std::uint32_t idx : {3u, 0u, 2u, 1u}) {
      const auto &c = manifest.chunks[idx];
      PCHAT_EXPECT(rx.commit_chunk(idx, std::span<const std::uint8_t>(payload).subspan(c.offset, c.length)));
    }
    PCHAT_EXPECT(rx.is_complete());
    PCHAT_EXPECT(rx.progress_pct() == 100);
    const auto rebuilt = rx.reassemble_verified();
    PCHAT_EXPECT(rebuilt.has_value() && *rebuilt == payload);

    // Content-Addressed Deduplicating Blob Store.
    proto::matrix::media::dedup_blob_store ds;
    const auto p1 = ds.put(*rebuilt);
    const auto p2 = ds.put(*rebuilt);
    PCHAT_EXPECT(!p1.deduplicated);
    PCHAT_EXPECT(p2.deduplicated);
    PCHAT_EXPECT(p1.sha256_hex == p2.sha256_hex);
    PCHAT_EXPECT(ds.unique_blobs() == 1u);
    PCHAT_EXPECT(ds.physical_bytes() == 200u);
    PCHAT_EXPECT(ds.bytes_saved() == 200u);
  }

  // 2. Multi-Protocol Wire-Format Packet & Frame Dissector (STUN, RTP, SCTP, Matrix, XMPP, IRCv3).
  {
    std::array<std::uint8_t, 20> stun_pkt{0x00, 0x01, 0x00, 0x00, 0x21, 0x12, 0xA4, 0x42, 0xAA,
                                          0xBB, 0xCC, 0xDD, 1,    2,    3,    4,    5,    6,
                                          7,    8};
    const auto d_stun = net::dissect::dissect_binary_packet(stun_pkt);
    PCHAT_EXPECT(d_stun.valid && d_stun.protocol == "STUN-RFC5389");
    PCHAT_EXPECT(d_stun.summary.find("BindingRequest") != std::string::npos);

    std::array<std::uint8_t, 16> rtp_pkt{0x80, 0xE0, 0x01, 0x02, 0x00, 0x00, 0x10, 0x00,
                                         0xDE, 0xAD, 0xBE, 0xEF, 1,    2,    3,    4};
    const auto d_rtp = net::dissect::dissect_binary_packet(rtp_pkt);
    PCHAT_EXPECT(d_rtp.valid && d_rtp.protocol == "RTP-RFC3550");
    PCHAT_EXPECT(d_rtp.summary.find("pt=96") != std::string::npos);
    PCHAT_EXPECT(d_rtp.summary.find("seq=258") != std::string::npos);

    std::array<std::uint8_t, 16> sctp_pkt{0x13, 0x88, 0x13, 0x88, 0x00, 0x00, 0x00, 0x01,
                                          0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x04};
    const auto d_sctp = net::dissect::dissect_binary_packet(sctp_pkt);
    PCHAT_EXPECT(d_sctp.valid && d_sctp.protocol == "SCTP-RFC4960");
    PCHAT_EXPECT(d_sctp.summary.find("DATA") != std::string::npos);

    const auto d_mx = net::dissect::dissect_text_frame(
        "{\"type\":\"m.room.encrypted\",\"room_id\":\"!r:ex\",\"sender\":\"@a:ex\",\"algorithm\":\"m.megolm.v1.aes-sha2\"}");
    PCHAT_EXPECT(d_mx.valid && d_mx.protocol == "Matrix-JSON");

    const auto d_xmpp = net::dissect::dissect_text_frame(
        "<message id='m1' from='a@ex' to='b@ex' type='chat'><body>hi</body></message>");
    PCHAT_EXPECT(d_xmpp.valid && d_xmpp.protocol == "XMPP-XML");
    PCHAT_EXPECT(d_xmpp.summary.find("type=chat") != std::string::npos);

    const auto d_irc = net::dissect::dissect_text_frame(
        "@msgid=42;time=2026-12-26T19:00:00Z :alice!u@h PRIVMSG #pchat :hello");
    PCHAT_EXPECT(d_irc.valid && d_irc.protocol == "IRCv3");
    PCHAT_EXPECT(d_irc.summary.find("PRIVMSG") != std::string::npos);
    PCHAT_EXPECT(d_irc.summary.find("tags=2") != std::string::npos);
    PCHAT_EXPECT(net::dissect::format_dissected_json(d_irc).find("\"protocol\":\"IRCv3\"") !=
          std::string::npos);
  }

  // 3. Slash commands `/media-stream`, `/dissect`, `/` autocomplete, `/doctor`, and C ABI.
  {
    core::chat_store vs;
    wm::workspace_manager wmgr;
    runtime::runtime_state rt;
    runtime::live_worker worker;
    const core::room_id rid{"!wire:ex"};

    const auto ms = runtime::handle_slash_command("/media-stream demo", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(ms.handled);
    PCHAT_EXPECT(ms.message.find("verified=YES") != std::string::npos);
    PCHAT_EXPECT(ms.message.find("dedup_saved=256B") != std::string::npos);

    const auto ds = runtime::handle_slash_command("/dissect stun", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(ds.handled);
    PCHAT_EXPECT(ds.message.find("STUN-RFC5389") != std::string::npos);

    PCHAT_EXPECT(!core::complete_input("/media-st", {}, {}, 10).empty());
    PCHAT_EXPECT(!core::complete_input("/diss", {}, {}, 10).empty());

    const std::string doc = rt.run_doctor_diagnostics(vs, &wmgr);
    PCHAT_EXPECT(doc.find("\"media_dedup_bytes_saved\":256") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"packets_dissected\":1") != std::string::npos);

    pchat_ios_engine_init();
    const std::string abi = pchat_ios_dissector_media_json();
    PCHAT_EXPECT(abi.find("\"packets_dissected\":") != std::string::npos);
    const std::string tab4 = pchat_ios_inspector_tab_text(4);
    PCHAT_EXPECT(tab4.find("Chunked Media & Wire Dissector (M185-M186)") != std::string::npos);
  }

  return pchat::test::finish("m185_m186");
}
