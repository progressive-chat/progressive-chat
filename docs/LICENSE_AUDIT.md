<!-- SPDX-License-Identifier: AGPL-3.0-only -->
# License Compatibility Audit (`AGPL-3.0-only`)

Progressive Chat is licensed strictly under the **GNU Affero General Public License v3.0 only** (`AGPL-3.0-only`). Every first-party file carries `SPDX-License-Identifier: AGPL-3.0-only` (enforced by `tools/tidy.py` and CI).

## Approved Dependencies

| Component | License | Compatibility with `AGPL-3.0-only` | Role |
| --- | --- | --- | --- |
| `progressive-chat` (first-party) | `AGPL-3.0-only` | Native | Core, crypto, protocols, agent harness, quasi-WM, Voyage UI |
| `skiff`, `skiff-widgets`, `skiff-framework` | `AGPL-3.0-only` | Identical | Scene graph, controls, SDL3/Skia window and browser DOM mirror |
| `splice` | `GPL-3.0-only` | Compatible via AGPLv3 §13 / GPLv3 §13 | `spl::variant`, `spl::overloaded`, zero-overhead dispatch |
| `cmake-everywhere` | `MIT` | Compatible | Reproducible CMake dependency provider |
| `SDL3` (`j4niwzis/SDL` fork) | `Zlib` | Compatible | Cross-platform windowing, input, audio, Android NativeActivity + DEX |
| `Skia` | `BSD-3-Clause` | Compatible | 2D GPU (Metal/GLES/OpenGL) and CPU rendering |
| `OpenSSL 3.x` | `Apache-2.0` | Compatible with GPLv3 / AGPLv3 | TLS 1.2/1.3, X25519, Ed25519, AES-256-GCM, HKDF |
| `SQLite` | Public Domain | Compatible | Local encrypted vault, offline cache, FTS5 search |
| `libssh2` (planned M7) | `BSD-3-Clause` | Compatible | Native SSH/SFTP/PTY remote execution |
| `libdatachannel` / `Opus` (planned M10) | `MPL-2.0` / `BSD-3-Clause` | Compatible (MPL-2.0 §3.3 allows AGPLv3 combination) | WebRTC / MatrixRTC / Jingle A/V |
| `llama.cpp` (optional local AI) | `MIT` | Compatible | Optional embedded GGUF inference |
| `Open Sans` (`fonts/`) | `SIL OFL 1.1` | Compatible (font embedding) | Embedded UI typography (`#embed`) |
| `progressive-radio` (optional applet) | `AGPL-3.0-only` | Identical | Compiled-in Progressive Radio workspace applet |
| `agyremote` / `antigravity-custom-models` | `AGPL-3.0-only` | Identical | Remote agent server & dual-wire LLM router |

## Prohibited Dependencies & Practices

- **Never** vendor or link `GPL-2.0-only` code (incompatible with GPLv3/AGPLv3).
- **Never** vendor proprietary SDKs, closed-source agent binaries, or source-available (`BUSL`, `SSPL`, `Commons Clause`, non-commercial) code.
- **Clean-Room Rule**: Features inspired by external clients or agent harnesses (FreeHand, OpenCode, Claude Code, Hermes, Codex, Voyage, Element, SchildiChat, etc.) are implemented from scratch in pure C++26 using open protocol specifications (Matrix Spec/MSCs, RFC 1459/2812/IRCv3, RFC 6120/6121/XEPs, OpenAI/Anthropic/Gemini HTTP APIs, MCP, ACP, LSP, SSH).
