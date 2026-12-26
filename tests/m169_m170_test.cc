// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 169 + Milestone 170 (93rd Headless C++26 CTest Suite):
//   * M169: Pure C++26 Post-Quantum Hash-Based Signatures (WOTS+ w=16 len=35 + XMSS-SHAKE-128
//           Merkle tree signatures built strictly on FIPS 202 SHAKE256, verified against
//           bit-exact reference vectors, stateful leaf exhaustion guard, tamper rejection)
//           + Hybrid Ed25519+XMSS-SHAKE-128 Cross-Signing & Device Attestation
//   * M170: Slash Commands (`/e2ee pq-sign`, `/e2ee pq-verify`, `/e2ee pq-status`), `/doctor`
//           PQ signature telemetry & Native C ABI (`pchat_ios_pq_sig_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m169_m170;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.json;
import pchat.crypto.primitives;
import pchat.crypto.curve25519;
import pchat.store.vault;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {

  // 1. Bit-exact WOTS+ / XMSS-SHAKE-128 reference vector test (height=4, 16 OTS leaves).
  {
    std::array<std::uint8_t, 32> seed{};
    for (std::size_t i = 0; i < 32u; ++i)
      seed[i] = static_cast<std::uint8_t>(0x21u + i);
    auto kp = crypto::xmss_keygen(seed, 4u);
    PCHAT_EXPECT(kp.pk.height == 4u);
    PCHAT_EXPECT(kp.max_signatures() == 16u);
    PCHAT_EXPECT(kp.remaining_signatures() == 16u);
    PCHAT_EXPECT(crypto::to_hex(kp.pk.root) == "5544e3b9eb8d1c55b5172471408b8d9e");
    PCHAT_EXPECT(crypto::to_hex(kp.pk.pub_seed) == "4a2639140e94daf729a934acccdd3c81");

    const std::string msg = "progressive-chat-pq-sig";
    const auto msg_bytes = std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t *>(msg.data()), msg.size());
    const auto sig = crypto::xmss_sign(kp, msg_bytes);
    PCHAT_EXPECT(sig.has_value());
    PCHAT_EXPECT(sig->leaf_index == 0u);
    PCHAT_EXPECT(kp.remaining_signatures() == 15u);
    PCHAT_EXPECT(crypto::to_hex(sig->r) == "1010ad293316443c77c86c762c32eb4b");
    PCHAT_EXPECT(crypto::to_hex(sig->wots_sig[0]) == "c95224e7ddc8a25b96320694d6461fff");
    PCHAT_EXPECT(sig->auth_path.size() == 4u);
    PCHAT_EXPECT(crypto::to_hex(sig->auth_path[0]) == "6a9bcc89cafed4f74031c204e04e1113");

    PCHAT_EXPECT(crypto::xmss_verify(kp.pk, msg_bytes, *sig));

    // Message tamper must fail verification.
    const std::string bad_msg = "progressive-chat-pq-siG";
    const auto bad_bytes = std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t *>(bad_msg.data()), bad_msg.size());
    PCHAT_EXPECT(!crypto::xmss_verify(kp.pk, bad_bytes, *sig));

    // Auth-path tamper must fail verification.
    auto bad_auth = *sig;
    bad_auth.auth_path[2][0] ^= 0x80u;
    PCHAT_EXPECT(!crypto::xmss_verify(kp.pk, msg_bytes, bad_auth));

    // WOTS+ chain element tamper must fail verification.
    auto bad_wots = *sig;
    bad_wots.wots_sig[10][3] ^= 0x01u;
    PCHAT_EXPECT(!crypto::xmss_verify(kp.pk, msg_bytes, bad_wots));

    // Leaf index tamper must fail verification.
    auto bad_leaf = *sig;
    bad_leaf.leaf_index = 1u;
    PCHAT_EXPECT(!crypto::xmss_verify(kp.pk, msg_bytes, bad_leaf));
  }

  // 2. Stateful leaf exhaustion guard (height=2 -> exactly 4 OTS signatures allowed).
  {
    std::array<std::uint8_t, 32> seed{};
    seed.fill(0x5Au);
    auto kp = crypto::xmss_keygen(seed, 2u);
    PCHAT_EXPECT(kp.max_signatures() == 4u);
    for (std::uint32_t i = 0; i < 4u; ++i) {
      const std::string m = "leaf-" + std::to_string(i);
      const auto mb = std::span<const std::uint8_t>(
          reinterpret_cast<const std::uint8_t *>(m.data()), m.size());
      const auto s = crypto::xmss_sign(kp, mb);
      PCHAT_EXPECT(s.has_value());
      PCHAT_EXPECT(s->leaf_index == i);
      PCHAT_EXPECT(crypto::xmss_verify(kp.pk, mb, *s));
    }
    PCHAT_EXPECT(kp.remaining_signatures() == 0u);
    const std::string extra = "leaf-4-overflow";
    const auto eb = std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t *>(extra.data()), extra.size());
    PCHAT_EXPECT(!crypto::xmss_sign(kp, eb).has_value());
  }

  // 3. Hybrid Ed25519 + XMSS-SHAKE-128 Cross-Signing & Dual-Tamper Rejection.
  {
    std::array<std::uint8_t, 32> seed{};
    for (std::size_t i = 0; i < 32u; ++i)
      seed[i] = static_cast<std::uint8_t>(0x70u + i);
    auto hkp = crypto::pq_hybrid_sig_keygen(seed, 3u);
    const std::string doc = "{\"device_id\":\"DEV_PQ_01\",\"user_id\":\"@anton:progressive.chat\"}";
    const auto doc_bytes = std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t *>(doc.data()), doc.size());
    const auto hsig = crypto::pq_hybrid_sign(hkp, doc_bytes);
    PCHAT_EXPECT(hsig.has_value());
    PCHAT_EXPECT(crypto::pq_hybrid_verify(hkp.ed25519.public_key, hkp.xmss.pk, doc_bytes, *hsig));

    // Tampering with classical Ed25519 half alone must reject.
    auto bad_ed = *hsig;
    bad_ed.ed25519_sig[0] ^= 0x04u;
    PCHAT_EXPECT(!crypto::pq_hybrid_verify(hkp.ed25519.public_key, hkp.xmss.pk, doc_bytes, bad_ed));

    // Tampering with Post-Quantum XMSS half alone must reject.
    auto bad_pq = *hsig;
    bad_pq.xmss_sig.r[0] ^= 0x02u;
    PCHAT_EXPECT(!crypto::pq_hybrid_verify(hkp.ed25519.public_key, hkp.xmss.pk, doc_bytes, bad_pq));
  }

  // 4. Slash commands `/e2ee pq-sign`, `/e2ee pq-verify`, `/e2ee pq-status`, `/doctor`.
  {
    core::chat_store vs;
    wm::workspace_manager wmgr;
    runtime::runtime_state rt;
    runtime::live_worker worker;
    const core::room_id rid{"!pqsig:progressive.chat"};
    const auto s_res =
        runtime::handle_slash_command("/e2ee pq-sign device-attestation-v1", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(s_res.handled);
    PCHAT_EXPECT(s_res.message.find("PQ Hybrid Signature Issued") != std::string::npos);
    PCHAT_EXPECT(s_res.message.find("leaf=0") != std::string::npos);

    const auto v_ok =
        runtime::handle_slash_command("/e2ee pq-verify device-attestation-v1", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(v_ok.handled);
    PCHAT_EXPECT(v_ok.message.find("VERIFIED") != std::string::npos);

    const auto v_bad =
        runtime::handle_slash_command("/e2ee pq-verify tampered-payload", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(v_bad.handled);
    PCHAT_EXPECT(v_bad.message.find("REJECTED") != std::string::npos);

    const auto st = runtime::handle_slash_command("/e2ee pq-status", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(st.handled);
    PCHAT_EXPECT(st.message.find("Ed25519+XMSS-SHAKE-128") != std::string::npos);
    PCHAT_EXPECT(st.message.find("sigs_issued=1") != std::string::npos);
    PCHAT_EXPECT(st.message.find("sigs_verified=1") != std::string::npos);

    const std::string doc = rt.run_doctor_diagnostics(vs, &wmgr);
    PCHAT_EXPECT(doc.find("\"pq_hybrid_sig_scheme\":\"Ed25519+XMSS-SHAKE-128\"") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"pq_sigs_verified\":1") != std::string::npos);
  }

  // 5. Native C ABI `pchat_ios_pq_sig_json` + Inspector Tab 3 wiring.
  {
    pchat_ios_engine_init();
    const std::string pre = pchat_ios_pq_sig_json();
    PCHAT_EXPECT(pre.find("\"scheme\":\"Ed25519+XMSS-SHAKE-128\"") != std::string::npos);
    PCHAT_EXPECT(pre.find("\"wots_chains\":35") != std::string::npos);
    PCHAT_EXPECT(pre.find("\"node_bytes\":16") != std::string::npos);
    const std::string tab3 = pchat_ios_inspector_tab_text(3);
    PCHAT_EXPECT(tab3.find("PQ Hybrid Signatures (M169-M170") != std::string::npos);
  }

  return pchat::test::finish("m169_m170");
}
