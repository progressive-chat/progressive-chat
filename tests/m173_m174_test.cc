// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 173 + Milestone 174 (95th Headless C++26 CTest Suite):
//   * M173: Pure C++26 Offline-First CRDT Multi-Device State Sync Engine (Hybrid Logical Clock,
//           LWW-Element-Map, Observed-Remove Set with Add-Wins semantics, verified for formal
//           CRDT algebraic laws: Commutativity, Associativity & Idempotency across 3 devices)
//   * M174: Zero-Knowledge NIST SP 800-38D AES-256-GCM Sealed CRDT Delta Snapshots (HKDF-SHA-256
//           key derivation, AAD integrity, wrong-key & ciphertext tamper rejection), `/crdt`,
//           `/` autocomplete, `/doctor` & Native C ABI (`pchat_ios_crdt_sync_json`)
module;
#include "ios_bridge.h"
#include "tests.h"

export module pchat.test.m173_m174;

import std;
import pchat.core.types;
import pchat.core.model;
import pchat.core.autocomplete;
import pchat.store.vault;
import pchat.wm.layout;
import pchat.runtime.worker;

using namespace pchat;

extern "C++" int main() {

  // 1. Formal CRDT algebraic laws across 3 concurrent offline devices (iPad, Linux, Android).
  {
    store::crdt::device_state_crdt ipad("ipad-pro");
    store::crdt::device_state_crdt linux_dev("linux-desk");
    store::crdt::device_state_crdt android("android-phone");

    ipad.pin_room("!dev:ex", 1000);
    ipad.pin_room("!radio:ex", 1001);
    ipad.add_radio_favorite("SomaFM Groove Salad", 1002);
    ipad.set_pref("theme", "voyage-dark", 1005);
    ipad.set_pref("keymap", "vim", 1010);

    linux_dev.pin_room("!dev:ex", 1000);
    linux_dev.unpin_room("!dev:ex");  // removes only linux_dev's observed tag; ipad's add wins!
    linux_dev.pin_room("!ai:ex", 1004);
    linux_dev.add_browser_bookmark("https://spec.matrix.org/v1.16/", 1006);
    linux_dev.set_pref("theme", "voyage-oled", 1020);  // newer timestamp wins LWW

    android.mute_room("!noisy:ex", 1015);
    android.set_pref("wm_preset", "chat-agent-radio", 1018);

    // Commutativity: (A u B) == (B u A).
    auto ab = ipad;
    ab.merge(linux_dev, 1030);
    auto ba = linux_dev;
    ba.merge(ipad, 1030);
    PCHAT_EXPECT(ab.logically_equal(ba));
    PCHAT_EXPECT(ab.pinned_rooms().contains("!dev:ex"));  // OR-Set add-wins!
    PCHAT_EXPECT(ab.pinned_rooms().contains("!ai:ex"));
    PCHAT_EXPECT(ab.preferences().get("theme") == std::optional<std::string>("voyage-oled"));

    // Associativity: ((A u B) u C) == (A u (B u C)).
    auto ab_c = ab;
    ab_c.merge(android, 1040);
    auto bc = linux_dev;
    bc.merge(android, 1040);
    auto a_bc = ipad;
    a_bc.merge(bc, 1040);
    PCHAT_EXPECT(ab_c.logically_equal(a_bc));

    // Idempotency: (X u X) == X.
    auto idem = ab_c;
    idem.merge(ab_c, 1050);
    PCHAT_EXPECT(idem.logically_equal(ab_c));

    // Lossless JSON delta replication round-trip.
    const std::string delta_json = ab_c.serialize_state_json();
    store::crdt::device_state_crdt fresh("macbook-m4");
    PCHAT_EXPECT(fresh.merge_from_json(delta_json, 1060));
    PCHAT_EXPECT(fresh.logically_equal(ab_c));
    PCHAT_EXPECT(fresh.radio_favorites().contains("SomaFM Groove Salad"));
    PCHAT_EXPECT(fresh.browser_bookmarks().contains("https://spec.matrix.org/v1.16/"));
    PCHAT_EXPECT(fresh.muted_rooms().contains("!noisy:ex"));
    PCHAT_EXPECT(fresh.preferences().get("keymap") == std::optional<std::string>("vim"));
  }

  // 2. Zero-Knowledge AES-256-GCM Sealed CRDT Snapshots + Tamper & Wrong-Key Rejection.
  {
    store::crdt::device_state_crdt dev("iphone-16");
    dev.pin_room("!secret-ops:ex", 2000);
    dev.set_pref("folder.work", "!secret-ops:ex", 2001);

    std::array<std::uint8_t, 16> salt{};
    std::array<std::uint8_t, 12> iv{};
    for (std::size_t i = 0; i < 16u; ++i)
      salt[i] = static_cast<std::uint8_t>(0x10u + i);
    for (std::size_t i = 0; i < 12u; ++i)
      iv[i] = static_cast<std::uint8_t>(0xA0u + i);

    const std::string sealed = store::crdt::seal_crdt_snapshot(dev, "EsT9-Recovery-Key-99", salt, iv);
    PCHAT_EXPECT(sealed.find("\"alg\":\"AES-256-GCM\"") != std::string::npos);
    // Plaintext room ID must NOT leak in zero-knowledge ciphertext!
    PCHAT_EXPECT(sealed.find("!secret-ops:ex") == std::string::npos);

    const auto restored = store::crdt::open_crdt_snapshot(sealed, "EsT9-Recovery-Key-99");
    PCHAT_EXPECT(restored.has_value());
    PCHAT_EXPECT(restored->logically_equal(dev));

    // Wrong recovery key MUST fail GCM authentication.
    PCHAT_EXPECT(!store::crdt::open_crdt_snapshot(sealed, "Wrong-Key-00").has_value());

    // Tampering with ciphertext MUST fail GCM authentication.
    std::string tampered = sealed;
    const auto pos = tampered.find("\"ct_b64\":\"");
    PCHAT_EXPECT(pos != std::string::npos);
    tampered[pos + 12u] = (tampered[pos + 12u] == 'A') ? 'B' : 'A';
    PCHAT_EXPECT(!store::crdt::open_crdt_snapshot(tampered, "EsT9-Recovery-Key-99").has_value());
  }

  // 3. Slash command `/crdt`, `/` autocomplete, `/doctor`, and C ABI.
  {
    core::chat_store vs;
    wm::workspace_manager wmgr;
    runtime::runtime_state rt;
    runtime::live_worker worker;
    const core::room_id rid{"!crdt:ex"};

    PCHAT_EXPECT(runtime::handle_slash_command("/crdt pin !hq:ex", rid, vs, rt, worker, &wmgr).handled);
    PCHAT_EXPECT(runtime::handle_slash_command("/crdt set keymap vim", rid, vs, rt, worker, &wmgr).handled);
    const auto seal = runtime::handle_slash_command("/crdt seal MySecretPass", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(seal.handled);
    PCHAT_EXPECT(seal.message.find("AES-256-GCM Snapshot sealed") != std::string::npos);

    const auto v_bad = runtime::handle_slash_command("/crdt verify BadPass", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(v_bad.message.find("REJECTED") != std::string::npos);
    const auto v_ok = runtime::handle_slash_command("/crdt verify MySecretPass", rid, vs, rt, worker, &wmgr);
    PCHAT_EXPECT(v_ok.message.find("VERIFIED & MERGED") != std::string::npos);

    const auto ac = core::complete_input("/crd", {}, {}, 10);
    PCHAT_EXPECT(!ac.empty());

    const std::string doc = rt.run_doctor_diagnostics(vs, &wmgr);
    PCHAT_EXPECT(doc.find("\"crdt_pinned_rooms\":1") != std::string::npos);
    PCHAT_EXPECT(doc.find("\"crdt_zk_snapshot_ready\":true") != std::string::npos);

    pchat_ios_engine_init();
    const std::string abi = pchat_ios_crdt_sync_json();
    PCHAT_EXPECT(abi.find("\"zk_alg\":\"AES-256-GCM\"") != std::string::npos);
    const std::string tab3 = pchat_ios_inspector_tab_text(3);
    PCHAT_EXPECT(tab3.find("CRDT Zero-Knowledge Sync (M173-M174") != std::string::npos);
  }

  return pchat::test::finish("m173_m174");
}
