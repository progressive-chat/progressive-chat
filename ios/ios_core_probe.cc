// SPDX-License-Identifier: AGPL-3.0-only
// C ABI bridge exposing pure C++26 core/crypto/proto/agent/wm/theme version
// metadata for iOS/iPadOS 15+ arm64 linkage verification.
#include "ios_bridge.h"

import std;
import pchat.version;
import pchat.core.types;
import pchat.crypto.primitives;
import pchat.proto.matrix;
import pchat.agent.harness;
import pchat.wm.layout;
import pchat.theme.palette;

extern "C" const char *pchat_ios_core_version(void) {
  static const std::string cached = [] {
    const auto pal = pchat::theme::build_palette(pchat::theme::surface_mode::dark,
                                                 pchat::theme::accent_preset::cyan);
    pchat::wm::workspace_manager wm;
    wm.apply_chat_agent_radio_preset("!prog:matrix", "agent:pchat-core");
    return std::string(pchat::version_string()) + " (panes=" + std::to_string(wm.leaf_count()) +
           ", accent=" + std::to_string(pal.accent) + ")";
  }();
  return cached.c_str();
}
