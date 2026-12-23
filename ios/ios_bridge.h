// SPDX-License-Identifier: AGPL-3.0-only
// Minimal C ABI bridge for iOS/iPadOS 15+ platform capabilities (Safe Area,
// Keychain, Haptics, Audio Session, and C++26 core library probe).
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct pchat_safe_area {
  float top;
  float bottom;
  float left;
  float right;
} pchat_safe_area;

pchat_safe_area pchat_ios_safe_area(void);
void pchat_ios_haptic_light(void);
const char *pchat_ios_core_version(void);
const char *pchat_ios_run_e2ee_diagnostics(void);

#ifdef __cplusplus
}
#endif
