// SPDX-License-Identifier: AGPL-3.0-only
// Milestone 12 + Milestone 13 test suite:
//   * Encrypted PCV1 workspace snapshot + atomic disk save/load/tamper rejection
//   * Live Matrix /sync to_device m.room_key import + automatic Megolm decryption
//     + cross-room replay rejection + keyring persistence roundtrip
//   * Compiled-in Progressive Browser applet (zero-JS HTML reader/sanitizer,
//     script/style/javascript: stripping, entity decode, relative URL resolution,
//     multi-tab history & bookmarks)
//   * Quasi-WM tab switching, autosync interval gating, and /browse + /vault save|load
module;
#include "tests.h"

export module pchat.test.m12_m13;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;
import pchat.crypto.olm;
import pchat.net.http;
import pchat.store.vault;
import pchat.proto.matrix;
import pchat.proto.matrix.client;
import pchat.wm.layout;
import pchat.wm.applet;
import pchat.applets.browser;
import pchat.runtime.worker;

extern "C++" int main() {
  using namespace pchat;

  // -------------------------------------------------------------------------
  // 1. Encrypted PCV1 workspace snapshot & atomic disk persistence
  // -------------------------------------------------------------------------
  {
    const std::filesystem::path vault_path =
        std::filesystem::temp_directory_path() / "pchat_m12_vault_test.pcv1";
    std::error_code ec;
    std::filesystem::remove(vault_path, ec);

    store::workspace_snapshot snap;
    snap.matrix_homeserver = "https://progressive.chat";
    snap.matrix_user = "@anton:progressive.chat";
    snap.matrix_device_id = "IPAD26";
    snap.matrix_access_token = "syt_secret_token_123";
    snap.matrix_since_token = "s999_1_0";
    snap.wm_layout_json = R"({"focused_pane":1})";
    snap.active_harness = "progressive-ultra";
    snap.proxy_mode = "tor";
    snap.proxy_host = "127.0.0.1";
    snap.proxy_port = 9050;
    snap.radio_volume_pct = 62;
    snap.radio_muted = true;
    snap.radio_favorites = {"soma-groove", "nightride-synth"};
    snap.megolm_inbound_keys.insert_or_assign("!room:matrix|sid1", "sessionkeyb64");
    snap.browser_bookmarks = {"https://progressive.chat", "https://spec.matrix.org"};
    snap.browser_last_url = "https://progressive.chat";

    PCHAT_EXPECT(store::save_encrypted_vault_file(vault_path, snap, "super-secret-pass"));
    PCHAT_EXPECT(std::filesystem::exists(vault_path));

    // Wrong passphrase must fail HMAC authentication
    PCHAT_EXPECT(!store::load_encrypted_vault_file(vault_path, "wrong-pass").has_value());

    // Correct passphrase restores full snapshot losslessly
    const auto loaded = store::load_encrypted_vault_file(vault_path, "super-secret-pass");
    PCHAT_EXPECT(loaded.has_value());
    PCHAT_EXPECT(loaded->matrix_user == "@anton:progressive.chat");
    PCHAT_EXPECT(loaded->matrix_access_token == "syt_secret_token_123");
    PCHAT_EXPECT(loaded->proxy_port == 9050u);
    PCHAT_EXPECT(loaded->radio_volume_pct == 62);
    PCHAT_EXPECT(loaded->radio_muted);
    PCHAT_EXPECT(loaded->megolm_inbound_keys.size() == 1u);
    PCHAT_EXPECT(loaded->browser_bookmarks.size() == 2u);

    // Tampering with 1 byte on disk must fail HMAC authentication
    {
      std::fstream fs(vault_path, std::ios::in | std::ios::out | std::ios::binary);
      PCHAT_EXPECT(fs.good());
      fs.seekg(24);
      char b = 0;
      fs.read(&b, 1);
      b ^= 0x55;
      fs.seekp(24);
      fs.write(&b, 1);
    }
    PCHAT_EXPECT(!store::load_encrypted_vault_file(vault_path, "super-secret-pass").has_value());
    std::filesystem::remove(vault_path, ec);
  }

  // -------------------------------------------------------------------------
  // 2. Live Matrix /sync E2EE to_device m.room_key + automatic Megolm decrypt
  // -------------------------------------------------------------------------
  {
    auto alice_acct = crypto::olm::olm_account::create();
    auto alice_megolm = crypto::olm::megolm_outbound_session::create();
    const std::string skey_b64 = alice_megolm.session_key_b64();

    const auto enc_req = proto::matrix::build_encrypted_room_message_request(
        "https://progressive.chat", "tok", "!secret:matrix", "txn-1",
        alice_acct.curve25519_b64(), "ALICE_DEV", alice_megolm, "Live E2EE Megolm message!");

    // Compose /sync JSON with to_device m.room_key AND rooms.join m.room.encrypted
    const std::string sync_json =
        std::string(R"({"next_batch":"s_e2ee_2","to_device":{"events":[)") +
        R"({"type":"m.room_key","sender":"@alice:matrix","content":{"algorithm":"m.megolm.v1.aes-sha2","room_id":"!secret:matrix","session_id":")" +
        alice_megolm.session_id() + R"(","session_key":")" + skey_b64 +
        R"("}}]},"rooms":{"join":{"!secret:matrix":{"timeline":{"events":[)" +
        R"({"type":"m.room.encrypted","event_id":"$enc1","sender":"@alice:matrix","origin_server_ts":1735000000000,"content":)" +
        enc_req.body +
        R"(}]},"state":{"events":[{"type":"m.room.encryption","content":{"algorithm":"m.megolm.v1.aes-sha2"}}]}},"!other:matrix":{"timeline":{"events":[)" +
        R"({"type":"m.room.encrypted","event_id":"$replay1","sender":"@mallory:matrix","origin_server_ts":1735000001000,"content":)" +
        enc_req.body + R"(}]}}}}})";

    core::chat_store store;
    proto::matrix::sync_metrics metrics;
    proto::matrix::megolm_keyring bob_keyring;
    const auto outcome = proto::matrix::ingest_sync_response(
        store, core::account_id{"acc-bob"}, "@bob:matrix", sync_json, &metrics, &bob_keyring);

    PCHAT_EXPECT(outcome.ok);
    PCHAT_EXPECT(outcome.room_keys_imported == 1u);
    PCHAT_EXPECT(outcome.decrypted_events == 1u);  // Only !secret:matrix decrypted; replay rejected!

    const auto *secret_tl = store.timeline_of("!secret:matrix");
    PCHAT_EXPECT(secret_tl != nullptr);
    PCHAT_EXPECT(secret_tl->size() == 1u);
    PCHAT_EXPECT((*secret_tl)[0].encrypted);
    PCHAT_EXPECT((*secret_tl)[0].body == "Live E2EE Megolm message!");

    // Cross-room replay under !other:matrix must remain un-decrypted placeholder
    const auto *other_tl = store.timeline_of("!other:matrix");
    PCHAT_EXPECT(other_tl != nullptr);
    PCHAT_EXPECT(other_tl->size() == 1u);
    PCHAT_EXPECT((*other_tl)[0].body == "[Encrypted message]");

    // Keyring export/restore roundtrip
    proto::matrix::megolm_keyring restored_keyring;
    restored_keyring.restore_inbound_keys(bob_keyring.exported_inbound_keys());
    PCHAT_EXPECT(restored_keyring.inbound_count() == 1u);
    PCHAT_EXPECT(restored_keyring.find_inbound(alice_megolm.session_id()) != nullptr);
  }

  // -------------------------------------------------------------------------
  // 3. Compiled-in Progressive Browser applet (HTML reader + tabs + bookmarks)
  // -------------------------------------------------------------------------
  {
    const std::string sample_html =
        "<!doctype html><html><head><title>Progressive &amp; Browser</title>"
        "<style>body{color:red;}</style><script>alert('xss');</script></head>"
        "<body><h1>Hello &lt;C++26&gt;</h1>"
        "<p>Zero-JS reader &amp; privacy mode for Progressive Chat.</p>"
        "<p><a href=\"/docs/guide.html\">Read Guide</a> "
        "<a href=\"javascript:evil()\">Bad Link</a></p></body></html>";

    const auto page =
        applets::browser::parse_html_reader("https://progressive.chat/index.html", sample_html);
    PCHAT_EXPECT(page.is_https);
    PCHAT_EXPECT(page.title == "Progressive & Browser");
    PCHAT_EXPECT(page.paragraphs.size() >= 2u);
    PCHAT_EXPECT(page.paragraphs[0] == "Hello <C++26>");
    PCHAT_EXPECT(page.paragraphs[1].find("Zero-JS reader & privacy mode") != std::string::npos);
    PCHAT_EXPECT(page.paragraphs[1].find("alert") == std::string::npos);
    PCHAT_EXPECT(page.links.size() == 1u);  // javascript: link stripped!
    PCHAT_EXPECT(page.links[0].text == "Read Guide");
    PCHAT_EXPECT(page.links[0].url == "https://progressive.chat/docs/guide.html");

    applets::browser::browser_controller browser;
    PCHAT_EXPECT(browser.tabs().size() == 1u);
    PCHAT_EXPECT(browser.active_tab()->url == "about:progressive");

    const std::string fetch_url = browser.begin_navigate("progressive.chat");
    PCHAT_EXPECT(fetch_url == "https://progressive.chat");
    PCHAT_EXPECT(browser.active_tab()->loading);
    browser.on_http_loaded(fetch_url, 200, sample_html);
    PCHAT_EXPECT(!browser.active_tab()->loading);
    PCHAT_EXPECT(browser.active_tab()->title == "Progressive & Browser");

    const std::string back_url = browser.go_back();
    PCHAT_EXPECT(back_url.empty());  // about:progressive is local
    PCHAT_EXPECT(browser.active_tab()->url == "about:progressive");
    const std::string fwd_url = browser.go_forward();
    PCHAT_EXPECT(fwd_url == "https://progressive.chat");

    const std::size_t bm_before = browser.bookmarks().size();
    browser.toggle_bookmark();  // Removes existing progressive.chat bookmark
    PCHAT_EXPECT(browser.bookmarks().size() == bm_before - 1u);
    browser.toggle_bookmark();  // Re-adds it
    PCHAT_EXPECT(browser.bookmarks().size() == bm_before);

    browser.add_tab("about:progressive");
    PCHAT_EXPECT(browser.tabs().size() == 2u);
    PCHAT_EXPECT(browser.close_tab(1));
    PCHAT_EXPECT(browser.tabs().size() == 1u);

    // Registry reports progressive.browser v0.1.0 with web+mobile+pip support
    wm::applet_registry reg;
    reg.register_defaults();
    const auto *bdesc = reg.find("progressive.browser");
    PCHAT_EXPECT(bdesc != nullptr);
    PCHAT_EXPECT(bdesc->version == "0.1.0");
    PCHAT_EXPECT(bdesc->supports_web);
  }

  // -------------------------------------------------------------------------
  // 4. Quasi-WM tabs, autosync gating, and /browse + /vault save|load commands
  // -------------------------------------------------------------------------
  {
    wm::workspace_manager wm_mgr;
    wm_mgr.apply_chat_agent_radio_preset("!prog:matrix", "agent:pchat-core");
    const std::uint32_t focused = wm_mgr.focused_pane();
    PCHAT_EXPECT(wm_mgr.add_tab(focused, wm::applet_kind::progressive_browser,
                                "Progressive Browser", "about:progressive"));
    PCHAT_EXPECT(wm_mgr.cycle_tab(focused));
    PCHAT_EXPECT(wm_mgr.select_tab(focused, 1));

    core::chat_store chat;
    runtime::runtime_state rt;
    runtime::live_worker worker;
    const core::room_id room{"!prog:matrix"};

    // Autosync gating
    PCHAT_EXPECT(!rt.should_poll_autosync(10'000));
    rt.matrix.connected = true;
    rt.matrix.homeserver = "https://progressive.chat";
    rt.matrix.user = core::user_id{"@anton:progressive.chat"};
    rt.matrix.access_token = "tok_live";
    rt.auto_sync_enabled = true;
    PCHAT_EXPECT(rt.should_poll_autosync(10'000, 5'000));
    rt.last_autosync_ms = 9'000;
    PCHAT_EXPECT(!rt.should_poll_autosync(10'000, 5'000));
    PCHAT_EXPECT(rt.should_poll_autosync(15'000, 5'000));

    // Seed a Megolm key + save encrypted disk vault via slash command
    (void)rt.megolm.ensure_outbound("!prog:matrix");
    const std::filesystem::path cmd_vault("pchat_m12_cmd_vault.pcv1");
    std::error_code ec;
    std::filesystem::remove(cmd_vault, ec);

    const auto sv = runtime::handle_slash_command(
        "/vault save " + cmd_vault.string() + " vaultpass", room, chat, rt, worker, &wm_mgr);
    PCHAT_EXPECT(sv.handled);
    PCHAT_EXPECT(sv.message.find("OK") != std::string::npos);

    // Restore into a completely fresh runtime_state + workspace_manager
    runtime::runtime_state rt2;
    wm::workspace_manager wm2;
    const auto ld = runtime::handle_slash_command(
        "/vault load " + cmd_vault.string() + " vaultpass", room, chat, rt2, worker, &wm2);
    PCHAT_EXPECT(ld.handled);
    PCHAT_EXPECT(ld.message.find("restored") != std::string::npos);
    PCHAT_EXPECT(rt2.matrix.connected);
    PCHAT_EXPECT(rt2.matrix.user.value == "@anton:progressive.chat");
    PCHAT_EXPECT(rt2.megolm.inbound_count() == 1u);
    PCHAT_EXPECT(wm2.leaf_count() == 3u);

    const auto br = runtime::handle_slash_command("/browser status", room, chat, rt2, worker, &wm2);
    PCHAT_EXPECT(br.handled);
    PCHAT_EXPECT(br.message.find("Progressive Browser") != std::string::npos);

    std::filesystem::remove(cmd_vault, ec);
  }

  return pchat::test::finish("pchat-m12-m13");
}
