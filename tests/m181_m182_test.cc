// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 181 + Milestone 182 (99th Headless C++26 CTest Suite):
//   * M181: Pure C++26 Post-Quantum Hybrid Double Ratchet (`pq_double_ratchet_session`:
//           PQXDH X25519+ML-KEM-768 handshake, bi-directional X25519 DH ratchet, periodic
//           FIPS 203 ML-KEM-768 Post-Compromise Security KEM ratchet, AES-256-GCM AEAD with
//           header AAD, out-of-order skipped-key recovery, replay rejection & tamper rejection)
//   * M182: Slash Commands (`/e2ee pq-ratchet init|send|rekey|status`), `/doctor` telemetry
//           & Native C ABI (`pchat_ios_pq_ratchet_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m181_m182;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.crypto.curve25519;
import pchat.crypto.olm;
import pchat.store.vault;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {

  auto to_bytes = [](std::string_view sv) {
    return std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(sv.data()),
                                         sv.size());
  };
  auto to_str = [](const crypto::byte_vec &v) {
    return std::string(reinterpret_cast<const char *>(v.data()), v.size());
  };

  // 1. PQXDH Handshake, Out-of-Order Delivery, Replay Rejection, Ping-Pong DH & PQ KEM Rekey!
  {
    std::array<std::uint8_t, 32> bob_seed{}, alice_seed{};
    for (std::size_t i = 0; i < 32u; ++i) {
      bob_seed[i] = static_cast<std::uint8_t>(0x12u + i);
      alice_seed[i] = static_cast<std::uint8_t>(0x55u + i);
    }
    const auto bob_kp = crypto::pq_hybrid_keygen(bob_seed);
    auto init_pair = crypto::olm::pq_double_ratchet_session::create_initiator(
        bob_kp.mlkem.ek, bob_kp.x25519.public_key, alice_seed);
    PCHAT_EXPECT(init_pair.has_value());
    auto alice = std::move(init_pair->first);
    auto bob_opt =
        crypto::olm::pq_double_ratchet_session::create_responder(bob_kp, init_pair->second);
    PCHAT_EXPECT(bob_opt.has_value());
    auto bob = std::move(*bob_opt);

    // Alice sends 3 messages; Bob receives m2 FIRST (out-of-order), then m0, then m1!
    const auto m0 = alice.encrypt(to_bytes("msg-0-first"));
    const auto m1 = alice.encrypt(to_bytes("msg-1-second"));
    const auto m2 = alice.encrypt(to_bytes("msg-2-third"));
    PCHAT_EXPECT(m0.has_value() && m1.has_value() && m2.has_value());

    const auto d2 = bob.decrypt(*m2);
    PCHAT_EXPECT(d2.has_value() && to_str(*d2) == "msg-2-third");
    PCHAT_EXPECT(bob.skipped_key_cache_size() == 2u);

    const auto d0 = bob.decrypt(*m0);
    PCHAT_EXPECT(d0.has_value() && to_str(*d0) == "msg-0-first");
    PCHAT_EXPECT(bob.out_of_order_recovered() == 1u);

    // Replay of m0 MUST be rejected!
    PCHAT_EXPECT(!bob.decrypt(*m0).has_value());

    // Tampered ciphertext on m1 MUST be rejected by AES-256-GCM AAD/Tag!
    auto bad_m1 = *m1;
    bad_m1.ciphertext_and_tag[0] ^= 0xFFu;
    PCHAT_EXPECT(!bob.decrypt(bad_m1).has_value());

    // Legitimate m1 STILL decrypts cleanly!
    const auto d1 = bob.decrypt(*m1);
    PCHAT_EXPECT(d1.has_value() && to_str(*d1) == "msg-1-second");
    PCHAT_EXPECT(bob.skipped_key_cache_size() == 0u);

    // Bob replies -> triggers DH ratchet step!
    const auto b0 = bob.encrypt(to_bytes("bob-reply-dh-step"));
    PCHAT_EXPECT(b0.has_value());
    const auto da0 = alice.decrypt(*b0);
    PCHAT_EXPECT(da0.has_value() && to_str(*da0) == "bob-reply-dh-step");

    // Alice replies with BOTH fresh DH ratchet AND periodic FIPS 203 ML-KEM-768 PQ KEM ratchet!
    std::array<std::uint8_t, 32> pq_seed{};
    pq_seed.fill(0x7Bu);
    const auto a_pq = alice.encrypt(to_bytes("post-quantum-ratchet-epoch-2"), pq_seed);
    PCHAT_EXPECT(a_pq.has_value());
    PCHAT_EXPECT(a_pq->header.has_pq_kem);
    PCHAT_EXPECT(a_pq->header.pq_epoch == 2u);
    const auto db_pq = bob.decrypt(*a_pq);
    PCHAT_EXPECT(db_pq.has_value() && to_str(*db_pq) == "post-quantum-ratchet-epoch-2");
    PCHAT_EXPECT(bob.pq_epoch() == 2u);

    // Bob replies again on epoch 2 -> Alice decrypts!
    const auto b1 = bob.encrypt(to_bytes("bob-post-pq-confirm"));
    PCHAT_EXPECT(b1.has_value());
    const auto da1 = alice.decrypt(*b1);
    PCHAT_EXPECT(da1.has_value() && to_str(*da1) == "bob-post-pq-confirm");
  }

  // 2. Slash commands `/e2ee pq-ratchet init|send|rekey|status`, `/doctor`, and C ABI.
  {
    core::chat_store vs;
    wm::workspace_manager wmgr;
    runtime::runtime_state rt;
    runtime::live_worker worker;
    const core::room_id rid{"!pqdr:ex"};

    const auto r_init = runtime::handle_slash_command("/e2ee pq-ratchet init", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(r_init.handled);
    PCHAT_EXPECT(r_init.message.find("PQ Double Ratchet initialized") != std::string::npos);

    const auto r_send =
        runtime::handle_slash_command("/e2ee pq-ratchet send hello quantum", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(r_send.handled);
    PCHAT_EXPECT(r_send.message.find("VERIFIED") != std::string::npos);

    const auto r_rekey =
        runtime::handle_slash_command("/e2ee pq-ratchet rekey epoch2 msg", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(r_rekey.handled);
    PCHAT_EXPECT(r_rekey.message.find("VERIFIED") != std::string::npos);
    PCHAT_EXPECT(r_rekey.message.find("epoch=2") != std::string::npos);

    const std::string doc = rt.run_doctor_diagnostics(vs, &wmgr);
    PCHAT_EXPECT(doc.find("\"pq_double_ratchet_ready\":true") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"pq_double_ratchet_epoch\":2") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"pq_double_ratchet_roundtrips\":2") != std::string::npos);

    pchat_ios_engine_init();
    const std::string abi = pchat_ios_pq_ratchet_json();
    PCHAT_EXPECT(abi.find("\"scheme\":\"PQXDH+X25519+ML-KEM-768+AES-256-GCM\"") != std::string::npos);
    const std::string tab3 = pchat_ios_inspector_tab_text(3);
    PCHAT_EXPECT(tab3.find("PQ Double Ratchet (M181-M182") != std::string::npos);
  }

  return pchat::test::finish("m181_m182");
}
