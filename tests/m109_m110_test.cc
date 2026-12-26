// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 109 + Milestone 110 (63rd Headless C++26 CTest Suite):
//   * M109: Pure C++26 MLS (RFC 9420) Group E2EE Engine (`pchat::crypto::mls`: Ed25519
//           KeyPackage verification, Binary Ratchet Tree & TreeKEM update_path, RFC 9420
//           HKDF-Expand-Label Key Schedule, X25519 Welcome join, Commit confirmation_tag,
//           MLS-Exporter, AEAD application messages with tamper/epoch/post-removal isolation,
//           `/mls` slash commands, and PCV1 Vault v4 persistence)
//   * M110: Deterministic 8-Parser Security Fuzz & Property Corpus (`/security-fuzz` covering
//           JSON, Matrix, Vault/Crypto, MLS, IRCv3, XMPP, Markdown/Bidi, URL/Media), `/doctor`,
//           `/` autocomplete, and Native C ABI (`pchat_ios_mls_status_json`,
//           `pchat_ios_security_fuzz_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m109_m110;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.crypto.verification;
import pchat.store.vault;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {
  // 1. M109: Pure C++26 MLS (RFC 9420) Cryptographic Group Lifecycle
  {
    auto alice = crypto::mls::mls_identity::generate("@alice:progressive.chat/A1");
    auto bob = crypto::mls::mls_identity::generate("@bob:progressive.chat/B1");
    auto carol = crypto::mls::mls_identity::generate("@carol:progressive.chat/C1");

    const auto bob_kp = bob.make_key_package();
    const auto carol_kp = carol.make_key_package();
    PCHAT_EXPECT(bob_kp.verify() && carol_kp.verify());

    auto forged_kp = bob_kp;
    forged_kp.signature[0] ^= 0xFFu;
    PCHAT_EXPECT(!forged_kp.verify());

    auto alice_grp = crypto::mls::mls_group::create("!mls109:ex", alice);
    PCHAT_EXPECT(alice_grp.epoch() == 0u && alice_grp.tree().active_member_count() == 1u);
    PCHAT_EXPECT(!alice_grp.stage_add(forged_kp));
    PCHAT_EXPECT(alice_grp.stage_add(bob_kp));
    PCHAT_EXPECT(alice_grp.stage_add(carol_kp));
    const auto c1 = alice_grp.commit();
    PCHAT_EXPECT(c1.ok && c1.new_epoch == 1u && c1.welcomes.size() == 2u);
    PCHAT_EXPECT(alice_grp.tree().active_member_count() == 3u);

    // Bob joins from X25519 ECDH Welcome and derives identical epoch secrets & exporter key.
    const auto bob_grp_opt =
        crypto::mls::mls_group::join_from_welcome(c1.welcomes[0], bob, alice_grp.tree());
    PCHAT_EXPECT(bob_grp_opt.has_value());
    if (bob_grp_opt) {
      auto bob_grp = *bob_grp_opt;
      PCHAT_EXPECT(bob_grp.epoch() == 1u);
      PCHAT_EXPECT(bob_grp.confirmation_tag_hex() == alice_grp.confirmation_tag_hex());
      PCHAT_EXPECT(bob_grp.export_secret_hex("matrix-mls") ==
                   alice_grp.export_secret_hex("matrix-mls"));

      // Bidirectional authenticated AEAD application messages.
      const auto ct_a = alice_grp.encrypt_application("Hello MLS RFC 9420!");
      const auto pt_b = bob_grp.decrypt_application(ct_a);
      PCHAT_EXPECT(pt_b.has_value() && *pt_b == "Hello MLS RFC 9420!");

      const auto ct_b = bob_grp.encrypt_application("Reply from Bob");
      const auto pt_a = alice_grp.decrypt_application(ct_b);
      PCHAT_EXPECT(pt_a.has_value() && *pt_a == "Reply from Bob");

      // Tamper detection (body bit-flip & signature bit-flip must fail).
      auto bad_body = ct_a;
      bad_body.body[0] ^= 0x01u;
      PCHAT_EXPECT(!bob_grp.decrypt_application(bad_body).has_value());
      auto bad_sig = ct_a;
      bad_sig.signature[0] ^= 0x80u;
      PCHAT_EXPECT(!bob_grp.decrypt_application(bad_sig).has_value());

      // Post-compromise / Forward secrecy after removing Bob.
      PCHAT_EXPECT(alice_grp.stage_remove("@bob:progressive.chat/B1"));
      const auto c2 = alice_grp.commit();
      PCHAT_EXPECT(c2.ok && c2.new_epoch == 2u && alice_grp.tree().active_member_count() == 2u);
      const auto ct_ep2 = alice_grp.encrypt_application("Post-removal secret");
      PCHAT_EXPECT(!bob_grp.decrypt_application(ct_ep2).has_value());
      auto spoof_ep = ct_ep2;
      spoof_ep.epoch = 1u;
      PCHAT_EXPECT(!bob_grp.decrypt_application(spoof_ep).has_value());
    }
  }

  // 2. M109: Slash commands (/mls) & PCV1 Vault v4 persistence
  core::chat_store store;
  const core::room_id rid{"!mls-room:ex"};
  {
    core::room_summary rs;
    rs.id = rid;
    rs.name = "MLS Room";
    store.rooms.push_back(std::move(rs));
    store.active_room = rid;
  }

  runtime::runtime_state rt;
  runtime::live_worker worker;

  const auto m0 = runtime::handle_slash_command("/mls status", rid, store, rt, worker);
  PCHAT_EXPECT(m0.handled && m0.message.find("0 active groups") != std::string::npos);

  const auto m_init =
      runtime::handle_slash_command("/mls init !mls-cmd:ex", rid, store, rt, worker);
  PCHAT_EXPECT(m_init.handled &&
               m_init.message.find("Initialized MLS (RFC 9420) group '!mls-cmd:ex' at epoch 0") !=
                   std::string::npos);

  const auto m_add =
      runtime::handle_slash_command("/mls add @peer1:ex", rid, store, rt, worker);
  PCHAT_EXPECT(m_add.handled &&
               m_add.message.find("Staged MLS Add proposal for @peer1:ex") != std::string::npos);

  const auto m_c1 = runtime::handle_slash_command("/mls commit", rid, store, rt, worker);
  PCHAT_EXPECT(m_c1.handled &&
               m_c1.message.find("epoch=1, members=2, welcomes=1") != std::string::npos);

  const auto m_enc =
      runtime::handle_slash_command("/mls encrypt hello world", rid, store, rt, worker);
  PCHAT_EXPECT(m_enc.handled && m_enc.message.find("VERIFIED") != std::string::npos);

  const auto m_exp =
      runtime::handle_slash_command("/mls export-secret matrix-rtc", rid, store, rt, worker);
  PCHAT_EXPECT(m_exp.handled &&
               m_exp.message.find("MLS-Exporter [matrix-rtc, epoch=1]: ") != std::string::npos);

  const auto m_rem =
      runtime::handle_slash_command("/mls remove @peer1:ex", rid, store, rt, worker);
  PCHAT_EXPECT(m_rem.handled &&
               m_rem.message.find("Staged MLS Remove proposal") != std::string::npos);

  const auto m_c2 = runtime::handle_slash_command("/mls commit", rid, store, rt, worker);
  PCHAT_EXPECT(m_c2.handled &&
               m_c2.message.find("epoch=2, members=1, welcomes=0") != std::string::npos);

  const std::filesystem::path tmp_vault =
      std::filesystem::temp_directory_path() / "pchat_m109_m110_vault.pcv1";
  std::error_code ec;
  std::filesystem::remove(tmp_vault, ec);
  const auto snap_out = rt.capture_snapshot(nullptr, &store);
  PCHAT_EXPECT(store::save_encrypted_vault_file(tmp_vault, snap_out, "m110-pass"));
  const auto snap_in = store::load_encrypted_vault_file(tmp_vault, "m110-pass");
  PCHAT_EXPECT(snap_in.has_value());
  runtime::runtime_state rt_restored;
  rt_restored.apply_snapshot(*snap_in, nullptr, &store);
  PCHAT_EXPECT(rt_restored.mls_groups.size() == 1u &&
               rt_restored.active_mls_group_id == "!mls-cmd:ex");
  std::filesystem::remove(tmp_vault, ec);

  // 3. M110: Deterministic 8-Parser Security Fuzz & Property Corpus (/security-fuzz)
  const auto fz = runtime::handle_slash_command("/security-fuzz 24", rid, store, rt, worker);
  PCHAT_EXPECT(fz.handled &&
               fz.message.find("Security Fuzz Corpus (M110): 8/8 parsers CLEAN") !=
                   std::string::npos);
  PCHAT_EXPECT(fz.message.find("JSON:OK") != std::string::npos);
  PCHAT_EXPECT(fz.message.find("Matrix:OK") != std::string::npos);
  PCHAT_EXPECT(fz.message.find("Vault/Crypto:OK") != std::string::npos);
  PCHAT_EXPECT(fz.message.find("MLS:OK") != std::string::npos);
  PCHAT_EXPECT(fz.message.find("IRCv3:OK") != std::string::npos);
  PCHAT_EXPECT(fz.message.find("XMPP:OK") != std::string::npos);
  PCHAT_EXPECT(fz.message.find("Markdown/Bidi:OK") != std::string::npos);
  PCHAT_EXPECT(fz.message.find("URL/Media:OK") != std::string::npos);

  // 4. M110: /doctor telemetry, `/` autocomplete & Native C ABI
  const std::string doc = rt.run_doctor_diagnostics(store);
  PCHAT_EXPECT(doc.find("\"mls_groups\":1") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"mls_active_epoch\":2") != std::string::npos);
  PCHAT_EXPECT(doc.find("\"fuzz_parsers_total\":8") != std::string::npos);

  const auto ac_ml = core::autocomplete::complete_composer_input("/ml", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_ml.items.empty() && ac_ml.items.front().insert_text == "/mls");
  const auto ac_sf = core::autocomplete::complete_composer_input("/security-f", store, &rid, {}, 8);
  PCHAT_EXPECT(!ac_sf.items.empty() && ac_sf.items.front().insert_text == "/security-fuzz");

  pchat_ios_engine_init();
  const std::string mls_json = pchat_ios_mls_status_json();
  PCHAT_EXPECT(mls_json.find("\"count\":0") != std::string::npos);
  const std::string fz_json = pchat_ios_security_fuzz_json();
  PCHAT_EXPECT(fz_json.find("\"passed\":8") != std::string::npos &&
               fz_json.find("\"total\":8") != std::string::npos &&
               fz_json.find("\"clean\":true") != std::string::npos);

  worker.stop();
  return pchat::test::finish("m109_m110");
}
