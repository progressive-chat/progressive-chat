// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 159 + Milestone 160 (88th Headless C++26 CTest Suite):
//   * M159: Pure C++26 FIPS 202 Keccak-f[1600] (`SHA3-256`, `SHA3-512`, `SHAKE128`, `SHAKE256`)
//           verified against NIST vectors + Pure C++26 FIPS 203 ML-KEM-768 (Kyber-768: NTT,
//           CBD eta=2, ek=1184B, dk=2400B, ct=1088B, constant-time Fujisaki-Okamoto implicit
//           rejection, bit-exact vector verification) + X-Wing Hybrid X25519+ML-KEM-768 KEM
//   * M160: Hybrid Post-Quantum Matrix E2EE & PQ-MLS Handshake Integration (`/e2ee pq-keygen`,
//           `/e2ee pq-test`, `/e2ee pq-status`, `/mls pq-handshake`, `/doctor`, and Native C ABI
//           `pchat_ios_pq_e2ee_json`) -- 0% Rust, zero external PQ libraries!
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m159_m160;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.crypto.primitives;
import pchat.crypto.curve25519;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // -------------------------------------------------------------------------
  // 1. M159a: NIST FIPS 202 Known-Answer Vectors (SHA3-256, SHA3-512, SHAKE128, SHAKE256)
  // -------------------------------------------------------------------------
  {
    PCHAT_EXPECT(crypto::to_hex(crypto::sha3_256("")) ==
                 "a7ffc6f8bf1ed76651c14756a061d662f580ff4de43b49fa82d80a4b80f8434a");
    PCHAT_EXPECT(crypto::to_hex(crypto::sha3_256("abc")) ==
                 "3a985da74fe225b2045c172d6bd390bd855f086e3e9d525b46bfe24511431532");
    PCHAT_EXPECT(crypto::to_hex(crypto::sha3_512({})) ==
                 "a69f73cca23a9ac5c8b567dc185a756e97c982164fe25859e0d1dcc1475c80a6"
                 "15b2123af1f5f94c11e3e9402c3ac558f500199d95b6d3e301758586281dcd26");
    PCHAT_EXPECT(crypto::to_hex(crypto::shake128({}, 32)) ==
                 "7f9c2ba4e88f827d616045507605853ed73b8093f6efbc88eb1a6eacfa66ef26");
    PCHAT_EXPECT(crypto::to_hex(crypto::shake256({}, 32)) ==
                 "46b9dd2b0ba88d13233b3feb743eeb243fcd52ea62b81b82b50c27646ed5762f");
  }

  // -------------------------------------------------------------------------
  // 2. M159b: Pure C++26 FIPS 203 ML-KEM-768 Bit-Exact Vector & Implicit Rejection
  // -------------------------------------------------------------------------
  {
    std::array<std::uint8_t, 32> d{}, z{}, m{};
    for (std::size_t i = 0; i < 32u; ++i) {
      d[i] = static_cast<std::uint8_t>(i + 1u);
      z[i] = static_cast<std::uint8_t>(i + 33u);
      m[i] = static_cast<std::uint8_t>(i + 65u);
    }
    const auto kp = crypto::mlkem768_keygen_deterministic(d, z);
    PCHAT_EXPECT(crypto::mlkem768_validate_ek(kp.ek));

    // Corrupt ek coefficient >= 3329 must fail FIPS 203 Section 7.2 validation
    auto bad_ek = kp.ek;
    bad_ek[0] = 0xFFu;
    bad_ek[1] = 0x0Fu;
    PCHAT_EXPECT(!crypto::mlkem768_validate_ek(bad_ek));
    PCHAT_EXPECT(!crypto::mlkem768_encaps_deterministic(bad_ek, m).has_value());

    const auto enc = crypto::mlkem768_encaps_deterministic(kp.ek, m);
    PCHAT_EXPECT(enc.has_value());
    PCHAT_EXPECT(crypto::to_hex(enc->shared_secret) ==
                 "5501fc523b745f41762a188de44a59b920f430146204ee4e793732396df7aa48");

    const auto ss_dec = crypto::mlkem768_decaps(kp.dk, enc->ciphertext);
    PCHAT_EXPECT(crypto::constant_time_equal(ss_dec, enc->shared_secret));

    // Fujisaki-Okamoto implicit rejection on tampered ciphertext
    auto tampered = enc->ciphertext;
    tampered[0] ^= 0x01u;
    const auto ss_rej = crypto::mlkem768_decaps(kp.dk, tampered);
    PCHAT_EXPECT(!crypto::constant_time_equal(ss_rej, enc->shared_secret));
    PCHAT_EXPECT(crypto::to_hex(ss_rej).starts_with("d8bfe7076bddf105"));
  }

  // -------------------------------------------------------------------------
  // 3. M159c: X-Wing Style Hybrid X25519 + ML-KEM-768 Post-Quantum KEM
  // -------------------------------------------------------------------------
  {
    std::array<std::uint8_t, 32> seed{}, eph{};
    for (std::size_t i = 0; i < 32u; ++i) {
      seed[i] = static_cast<std::uint8_t>(0xA0u + i);
      eph[i] = static_cast<std::uint8_t>(0x40u + i);
    }
    const auto hkp = crypto::pq_hybrid_keygen(seed);
    const auto henc = crypto::pq_hybrid_encaps(hkp.mlkem.ek, hkp.x25519.public_key, eph);
    PCHAT_EXPECT(henc.has_value());
    const auto hdec = crypto::pq_hybrid_decaps(hkp, henc->mlkem_ct, henc->x25519_ct);
    PCHAT_EXPECT(hdec.has_value() && crypto::constant_time_equal(*hdec, henc->shared_secret));

    // Tampering with ML-KEM ciphertext breaks combined shared secret
    auto bad_pq = henc->mlkem_ct;
    bad_pq[17] ^= 0x80u;
    const auto hdec_bad = crypto::pq_hybrid_decaps(hkp, bad_pq, henc->x25519_ct);
    PCHAT_EXPECT(hdec_bad.has_value() && !crypto::constant_time_equal(*hdec_bad, henc->shared_secret));
  }

  // -------------------------------------------------------------------------
  // 4. M160: Slash Commands, `/doctor` & Native C ABI
  // -------------------------------------------------------------------------
  core::chat_store store;
  const core::room_id rid{"!pq:progressive.chat"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.protocol = core::protocol_kind::matrix;
    rs.name = "PQ Lab";
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }
  wm::workspace_manager wm_mgr;
  wm_mgr.apply_chat_preset(rid.value);
  runtime::runtime_state rt;
  runtime::live_worker worker;

  PCHAT_EXPECT(runtime::handle_slash_command("/e2ee pq-keygen", rid, store, rt, worker, &wm_mgr)
                   .message.find("ek=1184B") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/e2ee pq-test", rid, store, rt, worker, &wm_mgr)
                   .message.find("VERIFIED") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/e2ee pq-status", rid, store, rt, worker, &wm_mgr)
                   .message.find("verified_handshakes=1") != std::string::npos);
  PCHAT_EXPECT(runtime::handle_slash_command("/mls pq-handshake", rid, store, rt, worker, &wm_mgr)
                   .message.find("VERIFIED") != std::string::npos);

  const std::string doc = rt.run_doctor_diagnostics(store, &wm_mgr);
  PCHAT_EXPECT(doc.find("\"pq_hybrid_kem\":\"X25519+ML-KEM-768\"") != std::string::npos &&
               doc.find("\"pq_identity_ready\":true") != std::string::npos &&
               doc.find("\"pq_handshakes_verified\":2") != std::string::npos);

  pchat_ios_engine_init();
  const std::string pqj = pchat_ios_pq_e2ee_json();
  PCHAT_EXPECT(pqj.find("\"fips_standard\":\"FIPS-203\"") != std::string::npos &&
               pqj.find("\"ek_bytes\":1184") != std::string::npos);

  worker.stop();
  return pchat::test::finish("m159_m160");
}
