/* SPDX-License-Identifier: AGPL-3.0-only
 * pchat_ecosystem_abi.h -- Stable versioned C11/C++26 plugin ABI contract
 * enabling standalone Progressive ecosystem apps (Progressive Browser,
 * Progressive Radio, etc.) to mount inside Progressive Chat's Quasi-WM panes
 * with live Voyage theme synchronization and JSON-RPC 2.0 command dispatch.
 */
#ifndef PCHAT_ECOSYSTEM_ABI_H
#define PCHAT_ECOSYSTEM_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PCHAT_ECOSYSTEM_ABI_VERSION 1u

typedef struct pchat_eco_manifest {
  uint32_t abi_version;
  const char *applet_id;      /* e.g. "progressive.browser", "progressive.radio" */
  const char *display_name;
  const char *version;
  const char *license_spdx;   /* e.g. "AGPL-3.0-only" */
  uint32_t supports_pip;      /* 1 = supports floating Picture-in-Picture */
} pchat_eco_manifest;

typedef struct pchat_eco_theme_tokens {
  uint32_t canvas_argb;
  uint32_t toolbar_argb;
  uint32_t surface_argb;
  uint32_t accent_argb;
  uint32_t text_primary_argb;
  uint32_t text_secondary_argb;
} pchat_eco_theme_tokens;

typedef struct pchat_eco_vtable {
  pchat_eco_manifest (*describe)(void);
  void *(*create)(void);
  void (*destroy)(void *instance);
  void (*on_theme_changed)(void *instance, const pchat_eco_theme_tokens *theme);
  /* Dispatch JSON-RPC params; writes UTF-8 JSON reply into out_buf (returns bytes written). */
  size_t (*on_command_json)(void *instance, const char *method, const char *params_json,
                            char *out_buf, size_t out_cap);
  /* Render lightweight JSON view snapshot for Quasi-WM pane binding. */
  size_t (*snapshot_json)(void *instance, char *out_buf, size_t out_cap);
} pchat_eco_vtable;

#ifdef __cplusplus
}
#endif

#endif /* PCHAT_ECOSYSTEM_ABI_H */
