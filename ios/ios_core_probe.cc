// SPDX-License-Identifier: AGPL-3.0-only
// C ABI bridge exposing pure C++26 core, E2EE (X25519/Ed25519/Olm/Megolm/SAS/SSSS),
// net/TLS, store, protocol, agent, runtime, WM, and theme diagnostics for iOS/iPadOS 15+.
#include "ios_bridge.h"

import std;
import pchat.version;
import pchat.core.types;
import pchat.crypto.primitives;
import pchat.crypto.curve25519;
import pchat.crypto.olm;
import pchat.crypto.verification;
import pchat.net.url;
import pchat.net.proxy;
import pchat.net.transport;
import pchat.store.vault;
import pchat.proto.matrix;
import pchat.proto.matrix.client;
import pchat.proto.irc.client;
import pchat.proto.xmpp.client;
import pchat.applets.radio;
import pchat.agent.harness;
import pchat.agent.client;
import pchat.runtime.worker;
import pchat.wm.layout;
import pchat.theme.palette;

extern "C" const char *pchat_ios_core_version(void) {
  static const std::string cached = [] {
    const auto pal = pchat::theme::build_palette(pchat::theme::surface_mode::dark,
                                                 pchat::theme::accent_preset::cyan);
    pchat::wm::workspace_manager wm;
    wm.apply_chat_agent_radio_preset("!prog:matrix", "agent:pchat-core");
    const auto u = pchat::net::parse_url("https://progressive.chat/_matrix/client/v3/sync");
    const std::array<std::uint8_t, 16> salt = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    static constexpr std::array<std::uint8_t, 2> kProbe = {'o', 'k'};
    const auto sealed = pchat::store::seal_vault(kProbe, "ios-probe", salt);
    const auto opened = pchat::store::open_vault(sealed, "ios-probe");
    const bool vault_ok = opened.has_value() && opened->size() == 2 &&
                          (*opened)[0] == 'o' && (*opened)[1] == 'k';
    pchat::applets::radio::radio_controller radio;
    const auto radio_ok = radio.current_station() != nullptr;
    return std::string(pchat::version_string()) + " | panes=" + std::to_string(wm.leaf_count()) +
           " | tls=" + (pchat::net::tls_supported() ? "openssl3" : "off") +
           " | vault=" + (vault_ok ? "ok" : "bad") +
           " | radio=" + (radio_ok ? "ok" : "bad") +
           " | url=" + (u.valid ? "ok" : "bad") +
           " | accent=" + std::to_string(pal.accent);
  }();
  return cached.c_str();
}

extern "C" const char *pchat_ios_run_e2ee_diagnostics(void) {
  static std::string latest;
  pchat::runtime::runtime_state rt;
  rt.ensure_e2ee_identity();
  const std::string res = rt.run_e2ee_self_test();
  latest = "E2EE: " + res + "\nCurve25519: " + rt.e2ee_account->curve25519_b64().substr(0, 16) +
           "...\nEd25519: " + rt.e2ee_account->ed25519_b64().substr(0, 16) +
           "...\nSSSS: " + rt.ssss_recovery_key.substr(0, 24) +
           "...\nSAS: " + rt.last_sas_preview;
  return latest.c_str();
}
