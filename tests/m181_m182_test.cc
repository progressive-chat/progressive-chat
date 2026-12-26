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

int main() {
  using namespace pchat::test;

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
    CHECK(init_pair.has_value());
    auto alice = std::move(init_pair->first);
    auto bob_opt =
        crypto::olm::pq_double_ratchet_session::create_responder(bob_kp, init_pair->second);
    CHECK(bob_opt.has_value());
    auto bob = std::move(*bob_opt);

    // Alice sends 3 messages; Bob receives m2 FIRST (out-of-order), then m0, then m1!
    const auto m0 = alice.encrypt(to_bytes("msg-0-first"));
    const auto m1 = alice.encrypt(to_bytes("msg-1-second"));
    const auto m2 = alice.encrypt(to_bytes("msg-2-third"));
    CHECK(m0.has_value() && m1.has_value() && m2.has_value());

    const auto d2 = bob.decrypt(*m2);
    CHECK(d2.has_value() && to_str(*d2) == "msg-2-third");
    CHECK(bob.skipped_key_cache_size() == 2u);

    const auto d0 = bob.decrypt(*m0);
    CHECK(d0.has_value() && to_str(*d0) == "msg-0-first");
    CHECK(bob.out_of_order_recovered() == 1u);

    // Replay of m0 MUST be rejected!
    CHECK(!bob.decrypt(*m0).has_value());

    // Tampered ciphertext on m1 MUST be rejected by AES-256-GCM AAD/Tag!
    auto bad_m1 = *m1;
    bad_m1.ciphertext_and_tag[0] ^= 0xFFu;
    CHECK(!bob.decrypt(bad_m1).has_value());

    // Legitimate m1 STILL decrypts cleanly!
    const auto d1 = bob.decrypt(*m1);
    CHECK(d1.has_value() && to_str(*d1) == "msg-1-second");
    CHECK(bob.skipped_key_cache_size() == 0u);

    // Bob replies -> triggers DH ratchet step!
    const auto b0 = bob.encrypt(to_bytes("bob-reply-dh-step"));
    CHECK(b0.has_value());
    const auto da0 = alice.decrypt(*b0);
    CHECK(da0.has_value() && to_str(*da0) == "bob-reply-dh-step");

    // Alice replies with BOTH fresh DH ratchet AND periodic FIPS 203 ML-KEM-768 PQ KEM ratchet!
    std::array<std::uint8_t, 32> pq_seed{};
    pq_seed.fill(0x7Bu);
    const auto a_pq = alice.encrypt(to_bytes("post-quantum-ratchet-epoch-2"), pq_seed);
    CHECK(a_pq.has_value());
    CHECK(a_pq->header.has_pq_kem);
    CHECK(a_pq->header.pq_epoch == 2u);
    const auto db_pq = bob.decrypt(*a_pq);
    CHECK(db_pq.has_value() && to_str(*db_pq) == "post-quantum-ratchet-epoch-2");
    CHECK(bob.pq_epoch() == 2u);

    // Bob replies again on epoch 2 -> Alice decrypts!
    const auto b1 = bob.encrypt(to_bytes("bob-post-pq-confirm"));
    CHECK(b1.has_value());
    const auto da1 = alice.decrypt(*b1);
    CHECK(da1.has_value() && to_str(*da1) == "bob-post-pq-confirm");
  }

  // 2. Slash commands `/e2ee pq-ratchet init|send|rekey|status`, `/doctor`, and C ABI.
  {
    store::vault_store vs;
    wm::workspace_manager wmgr;
    runtime::runtime_state rt;
    const core::room_id rid{"!pqdr:ex"};

    const auto r_init = runtime::execute_slash_command("/e2ee pq-ratchet init", rid, vs, wmgr, rt);
    CHECK(r_init.handled);
    CHECK(r_init.message.find("PQ Double Ratchet initialized") != std::string::npos);

    const auto r_send =
        runtime::execute_slash_command("/e2ee pq-ratchet send hello quantum", rid, vs, wmgr, rt);
    CHECK(r_send.handled);
    CHECK(r_send.message.find("VERIFIED") != std::string::npos);

    const auto r_rekey =
        runtime::execute_slash_command("/e2ee pq-ratchet rekey epoch2 msg", rid, vs, wmgr, rt);
    CHECK(r_rekey.handled);
    CHECK(r_rekey.message.find("VERIFIED") != std::string::npos);
    CHECK(r_rekey.message.find("epoch=2") != std::string::npos);

    const std::string doc = rt.serialize_doctor_json(vs);
    CHECK(doc.find("\"pq_double_ratchet_ready\":true") != std::string::npos);
    CHECK(doc.find("\"pq_double_ratchet_epoch\":2") != std::string::npos);
    CHECK(doc.find("\"pq_double_ratchet_roundtrips\":2") != std::string::npos);

    pchat_ios_init();
    const std::string abi = pchat_ios_pq_ratchet_json();
    CHECK(abi.find("\"scheme\":\"PQXDH+X25519+ML-KEM-768+AES-256-GCM\"") != std::string::npos);
    const std::string tab3 = pchat_ios_inspector_tab_text(3);
    CHECK(tab3.find("PQ Double Ratchet (M181-M182") != std::string::npos);
  }

  return 0;
}
