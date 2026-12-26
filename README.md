<!-- SPDX-License-Identifier: AGPL-3.0-only -->
# Progressive Chat

[![License: AGPL-3.0-only](https://img.shields.io/badge/License-AGPL_3.0_only-blue.svg)](LICENSE)
[![C++26 Modules](https://img.shields.io/badge/C%2B%2B-26%20Modules-00599C.svg)](docs/ARCHITECTURE.md)
[![English-Only Policy](https://img.shields.io/badge/Policy-Strict%20English-2ea44f.svg)](CONTRIBUTING.md)

**Progressive Chat** is a ground-up, pure **C++26** cross-platform super-client unifying **multi-protocol human messaging** (Matrix, IRCv3, XMPP) and **agentic AI workspaces** inside an **in-app quasi-multi-window tiling manager**, styled after **[Voyage](https://github.com/VoyageClient/Voyage)** and built on the pure-C++26 cross-platform stack pioneered by **[mux](https://github.com/j4niwzis/mux)** (`skiff`, `skiff-widgets`, `skiff-framework`, `splice`, `cmake-everywhere`, SDL3, and Skia).

> **Legacy Archive Notice:** The earlier LLM-only prototype previously on `main` is preserved intact on the [`legacydraft`](../../tree/legacydraft) branch. Legacy organization repositories (`progressive-android`, `progressive-core`, `progressive-cli`, `progressive-qt`, `voyage-ios`, `progressive-server`) remain untouched while all unified cross-platform development proceeds here.

---

## Core Pillars

1. **Pure C++26 Modules Everywhere (0% Rust, Zero JVM UI)**
   - Built with Clang 23 (`import std;`), CMake 4+, Ninja, `skiff`, SDL3, and Skia from a single codebase.
   - End-to-end encryption (Olm, Megolm, Cross-Signing, SAS Emoji Verification, SSSS Secret Storage, and future MLS) is implemented natively in pure C++26 over OpenSSL 3 with zero Rust/Cargo toolchain overhead.
   - Primary initial targets: **iOS / iPadOS 15+** (SDL3 + Skia/Metal + minimal Obj-C++ platform bridge, TrollStore/AltStore/SideStore sideloadable) and **Android** (zero-Java pure C++26 DEX + SDL3 NativeActivity + Skia GLES), alongside **Linux** (`x86_64`, `arm64`), **macOS** (`arm64`, `x86_64`), **Windows** (`x86_64`, `arm64`), and **Web** (Emscripten WASM + `skiff::browser`).

2. **Voyage-Inspired Power-User Design**
   - Default **Dark + Cyan (`#00BCD4`)** theme alongside **Pure Black OLED** and **Light** modes, 30-color accent picker with monochrome contrast split, 8 deterministic MXID colors, power-level username coloring, and 18 syntax-highlighting palettes.
   - **Classic Flat Composer** (horizontal divider, bare `+`, flat input, outside emoji toggle, plain paper-plane send), compact reply/edit bar, full-width `/ @ # :` autocompletion, sed substitutions (`s/old/new/g`), RLO bidi-spoofing defense, and dense sectioned room lists.

3. **Full Multi-Protocol Human Chat (Matrix + IRCv3 + XMPP)**
   - **Matrix**: Targeting superset parity across all existing Matrix clients (Element/Element X, Voyage, SchildiChat, Cinny/Sable, Nheko, NeoChat, Mux, Gomuks, iamb, Robrix, Commet, FluffyChat, Circles, Ement.el, Draupnir) — Sliding Sync (MSC4186), Threads, Spaces, Polls (MSC3381), Custom Emoji/Stickers (MSC2545), Intentional Mentions (MSC3952), Rich Topics (MSC3765), Encrypted Bundled Link Previews (MSC4095), Scheduled Events & Temp Bans (MSC4140), Bot Commands (MSC4391), Authenticated Media (MSC3916), Hidden Read Receipts (MSC2285), MatrixRTC (MSC3401/4143), Offline-First Backdated Outbox, Desync Detection, and Tor/I2P/Yggdrasil proxy routing.
   - **IRCv3**: CAP 302, SASL, STS, `message-tags`, `server-time`, `batch`, `chathistory`, `echo-message`, `labeled-response`, `draft/multiline`, `draft/reply`, `draft/react`, `draft/typing`, `draft/read-marker`, and bouncers (Soju, ZNC, Ergo).
   - **XMPP**: RFC 6120/6121, SASL2/Bind2/FAST, Stream Management (XEP-0198), MAM (XEP-0313), Carbons (XEP-0280), OMEMO (XEP-0384), MUC/MIX, Corrections (XEP-0308), Retractions (XEP-0424), Replies (XEP-0461), Reactions (XEP-0444), HTTP Upload (XEP-0363), and Jingle A/V.

4. **Unified Agentic AI Harness (AGPL-3.0-only)**
   - Synthesizes best practices from **FreeHand** (Bitter Lesson single-shell + model-managed context + meter), **OpenCode** (LSP awareness, Plan/Build/Explore modes, git snapshots, doom-loop guard), **Antigravity** (subagents, swarms, artifacts, skills/rules, [`agyremote`](https://github.com/MaurerAnton) Connect-JSON + SSH bootstrap + offline egress tunnel), **Claude Code** (hooks, permission modes, hierarchical `CLAUDE.md`, worktrees), **Hermes Agent** (cross-session persistent memory, self-evolving skills, cron), and **Codex** (`apply_patch`, sandboxed execution, approval tiers).
   - Supports direct **OpenAI Chat/Responses**, **Anthropic Messages** (ephemeral prompt cache + adaptive thinking), **Gemini API**, **Ollama / vLLM / embedded `llama.cpp`**, **AgyRemote**, **code-server**, **SSH/SFTP/PTY**, **Local PTY**, **MCP**, **ACP**, and **LSP** — plus permission-gated `/agent` participation inside human chat rooms.

5. **In-App Quasi-Multi-Window Tiling Manager & Progressive Ecosystem**
   - OS-independent binary split-tree window manager (`pchat.wm`) with horizontal/vertical splits, drag-resize dividers, per-pane tabs, maximize/zoom, floating/PiP panes, and saved workspace presets across iPadOS, iOS, Android, Desktop, and Web.
   - Hybrid `WorkspaceApplet` contract allowing compiled-in C++26 Progressive ecosystem modules — starting with **[Progressive Radio](https://github.com/MaurerAnton/progressive-radio)** and the upcoming **Progressive Browser** — to mount directly as native `skiff` panes alongside optional desktop IPC surfaces.

---

## Documentation & Deep Research

| Document | Description |
| --- | --- |
| [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) | Six-layer C++26 module architecture, zero-Rust E2EE, protocol & agent layers, and platform bridges |
| [`docs/ROADMAP.md`](docs/ROADMAP.md) | 12-month / 500k+ LOC milestone roadmap (`M0`–`M12`) |
| [`docs/LICENSE_AUDIT.md`](docs/LICENSE_AUDIT.md) | Strict `AGPL-3.0-only` dependency compatibility audit |
| [`docs/research/MATRIX_CLIENTS_AND_MSCS.md`](docs/research/MATRIX_CLIENTS_AND_MSCS.md) | Encyclopedic survey of Matrix clients (mainstream, native, terminal, obscure) and Matrix 1.13 / MSC master matrix |
| [`docs/research/IRC_XMPP_AND_LEGACY_AUDIT.md`](docs/research/IRC_XMPP_AND_LEGACY_AUDIT.md) | IRCv3 & XMPP XEP specification map plus feature audit of legacy `progressive-chat` repositories |
| [`docs/research/AGENTIC_HARNESSES_AND_BACKENDS.md`](docs/research/AGENTIC_HARNESSES_AND_BACKENDS.md) | Comparative study of FreeHand, OpenCode, Antigravity, Claude Code, Hermes, Codex, remote backends, and mobile UX |
| [`docs/research/VOYAGE_UI_STACK_AND_QUASI_WM.md`](docs/research/VOYAGE_UI_STACK_AND_QUASI_WM.md) | Voyage UI anatomy, `mux`/`progressive-radio` C++26 pins, `WorkspaceApplet` contract, and iOS/Android build blueprints |
| [`CODE_STYLE.md`](CODE_STYLE.md) & [`CONTRIBUTING.md`](CONTRIBUTING.md) | C++26 module conventions and 4-level English-only + SPDX enforcement |

---

## Current Progress (Milestone 118 -- MatrixRTC/Jingle A/V Signaling & VT100 Terminal Multiplexer)

- **67 Headless C++26 CTest Suites** passing continuously across Linux (`x86_64`), Windows (`x86_64` `llvm-mingw`), and macOS (`arm64`) with **0% Rust** and **zero JVM UI**.
- **8 Continuously Built Platform Targets** in GitHub Actions:
  - **Linux Desktop** (`x86_64` & `arm64`, SDL3 + Skia Voyage UI)
  - **Windows** (`x86_64`, native Win32 GUI shell + C++26 core)
  - **macOS 14+** (`arm64`, native AppKit + AVFoundation `.app`)
  - **iOS / iPadOS 15+** (`arm64`, native UIKit + AVFoundation sideloadable `.ipa`)
  - **Android** (`arm64-v8a` & `armeabi-v7a`, pure C++26 zero-Java APKs)
  - **Web** (Emscripten WASM deployed to GitHub Pages)
- **Implemented Subsystems (M0-M108)**:
  - **Matrix**: Classic `/sync` & MSC4186 Sliding Sync + Desync Gap Tracking & Live `/sync` Telemetry (`/sync-stats` with latency p50/p95, batch counts & exponential backoff), Sandboxed Full Room JSON Backup & Deduplicated Restore (`/room-backup`, `/room-restore`), Room Security Templates (`/room-template save|list|apply|delete` + Vault v4), Draupnir/Mjolnir Batch Moderation Sweep (`/mod-sweep [dry-run|apply]`), Cross-Account Priority Unread & Mentions Inbox (`/inbox`) + Batch Mark-All-Read (`/mark-all-read [scope]`), Sandboxed MSC3440 Thread Markdown Export (`/thread-export`), Cross-Protocol Bridge Health Inspector (`/bridge-health`), Full Room State Reconciliation (`/reconcile`) & Local vs Server State Drift Audit (`/state-diff`), Olm/Megolm E2EE + Cross-Signing + SAS v1 + SSSS + Server Key Backup + Spec 11.12.1.2 Megolm Key Rotation Policy (`/e2ee rotation [show|set]` + Vault v4) + Spec 11.12.2 Passphrase-Encrypted Megolm Key Export/Import (`/e2ee export-keys|import-keys`) + MSC3814 Dehydrated Devices (`/e2ee dehydrate create|fetch|status`) + E2EE Security Score Audit (`/e2ee audit`), MatrixRTC/LiveKit + full pure C++26 SDP/ICE/DTLS-SRTP offer/answer & XMPP Jingle A/V (XEP-0166/0167/0176/0320) signaling with PiP call panes (`/call offer|answer|ice|participants|pip|stats`) + VoIP TURN Server Discovery (`/turn-info`), OIDC PKCE + Refresh, MSC4108/MSC3882 QR Code Login Rendezvous (`/login-qr generate|parse`), Reactions/Edits/Redactions + Draupnir-style mass `/purge` + Content Abuse Reporting (`/report`) + Granular Power-Levels Promotion/Demotion (`/promote`, `/demote`) + MSC1763 Room Retention Policy (`m.room.retention` via `/retention`) + Push Gateways Audit (`/pushers`) + Account 3PID Audit (`/3pid`) + Arbitrary Account-Data DevTools (`/account-data get|set`) + Multi-Protocol Transport Diagnostics (`/net-diag`) + Federated Public Room Directory (`/directory [query] [server]`) + Matrix `.well-known` & Federation Capabilities Probe (`/federation-check`) + Cross-Protocol Bridge Relay Rules with automatic live ingress hook, anti-loop accounting & Vault v4 (`/relay add|list|remove|test|dispatch|stats|clear`) + cross-platform `s/old/new/g` sed editing + `/edits` revision history, DevTools event inspector & arbitrary state PUT (`/devtools event|state`), Rich Replies (`/reply`) with automatic MSC3952 `m.mentions` & Message Forwarding (`/forward`), Interactive Spoilers (`/spoiler` + Voyage click-to-reveal), Event Context Jump (`/context`), `matrix.to` Permalinks (`/link`), Quick Fuzzy Room Switcher (`/go`), Voyage Read-Only Room Peek (`/watch`, `/unwatch`) & `/next-unread` Jump, Live Room Timeline Filtering (`/filter <keyword|sender:|has:media|has:e2ee|has:agent|clear>`), RLO/Bidi Spoofing Inspector (`/sanitize`), Matrix Room Widgets (`im.vector.modular.widgets` via `/widget list|add|remove|open` launching directly into Progressive Browser), Joined Members Roster Filter & Power-Level Badges (`/members [filter]`), MSC3266 Room Summary Previews (`/room-preview`), Local Scheduled Messages (`/schedule`) & MSC4140 Server-Delayed Events (`/delayed send-in|cancel|send|restart`), MSC3765 Rich Topics (`/topic <plain> |html=<rich>`), Room Server ACLs (`m.room.server_acl` via `/acl show|allow|deny|ip|check|reset`), Device Management (`/devices`), User Directory Search (`/users`) & Profile Lookup (`/whois`, `/profile`), MSC3381 Polls (`/poll`, `/vote`, `/poll-close` `m.poll.end`), MSC3440 Threads + Sidebar Index, MSC1772 Spaces + Hierarchy Traversal (`/space create|add|tree|list`), Invites & MSC2403 Knocks (`/knocks`, `/approve-knock`, `/deny-knock`), Room Security State (`/join-rule` with Matrix 1.2+ restricted Space `allow` rules, `/history-vis`, `/guest-access`, `/room-info`, `/powers` + Voyage header security badges), Ban Audit (`/bans`), Server Capability Discovery (`/server-info`), Draupnir/Mjolnir Policy Lists (`/policy`), MSC4391 Bot Commands (`/bot-cmd` + `/` autocomplete), MSC2545 Stickers (`/sticker`) & Custom Emote Pack Sync (`im.ponies.user_emotes` via `/emoji add|remove|sync` + Vault v4), MSC3488 Location Sharing (`/location`), MSC4095 OpenGraph Link Previews, MSC3245/MSC3246 E2EE Voice Waveforms, Matrix 1.11+ Authenticated Media (MSC3916) with automatic `/_matrix/media/v3` 404 fallback, configurable JPEG/PNG EXIF/GPS stripping (`/media strip-exif`) & O(1) BlurHash DC color preview (`/media blurhash`), MSC2285 Privacy Read Receipt Modes (`/read-mode public|private|off` + Vault v4), Spec 11.13 Push Rules + Per-Room & Global Server Sync (`/notify sync`, `/notify room`), Matrix Read Markers (`m.fully_read` + `/mark-read` + Voyage unread divider banner), Room Upgrades & Tombstone Follow-Up (`m.room.tombstone`, `/upgrade`, `/follow-upgrade`), Message Pinning (`m.room.pinned_events`), Account Data (`m.direct` via `/dms`, `m.ignored_user_list`, `m.tag` Voyage folders), Server-Side Search (`/search-remote`), Presence (`m.presence`), and Room & Canonical Aliases (`/alias`, `/canonical-alias`).
  - **IRCv3 & XMPP**: Persistent TLS sockets, SASL, STS, `CHATHISTORY`, typing/read markers, `+draft/react`, `+draft/reply`, `draft/multiline` batches, channel/user ops (`/irc join|part|topic|whois`), XEP-0280 Carbons, XEP-0313 MAM RSM, XEP-0085 ChatStates, XEP-0045 MUC management (`/xmpp join|leave|nick|subject`), XEP-0308 Corrections, XEP-0424 Retractions, XEP-0444 Reactions, and OMEMO 2 primitives.
  - **Agentic AI**: 8 harnesses (Antigravity, Claude Code, Codex, DeepSeek, FreeHand, Hermes, OpenCode, Cordis), OpenCode/Claude Code operational modes (`/mode build|plan|explore` + Vault v4), unified named Agent Execution Profiles (`/profile-agent save|use|list|delete` + Vault v4), multi-file dry-run symbol refactor preview (`/refactor-preview <old> <new>`), pre-send agent context budget & compaction simulator (`/context-plan <prompt...>`), atomic patch rollback history (`/patch-history`), smart multi-tier model routing (`/route show|auto|manual|tier|set|reset` + Vault v4) & multi-tier prompt cost estimator (`/cost`), persistent multi-step agent task board (`/task add|list|start|done|fail|remove|clear` + Vault v4), smart context compaction policy (`/compact-policy` + Vault v4), pre-send prompt secret & bidi security linter (`/lint-prompt`), zero-dependency pure C++26 workspace symbol & module code indexer (`/index build|search|stats`), module dependency graph (`/deps`) & transitive refactor blast-radius report (`/impact`), Cordis tool policy & hook dry-run simulator (`/simulate-tool`), Cordis-guarded declarative agentic playbooks (`/playbook create|list|show|dry-run|run|delete` + Vault v4), real-time per-tool latency & Cordis block telemetry (`/tool-stats [reset|json]`), atomic Cordis-guarded patching with automatic pre-apply snapshot (`/apply-patch` + `/rewind`), unified 6-pillar Workspace Health Score (`/workspace-health`, 0-100 Grade `A+`..`F`), 8-pillar Centennial full-stack self-verification (`/verify-all`), sandboxed Markdown diagnostic report exporter (`/doctor-export`), in-process core micro-benchmarks (`/bench-core`), Codex dry-run unified patch preview (`/patch-preview`), Cordis doom-loop guard inspection & recovery (`/doom-loop status|reset|limit`), live OpenAI/Anthropic/Google Gemini/AgyRemote SSE streaming tool loops, per-provider latency & HTTP 429 health telemetry (`/provider health`), sandboxed read-only git inspection tools (`git_status`, `git_diff`, `git_log`, `git_branch`), named AI presets & automatic HTTP 429/5xx provider failover (`/preset`), token & cost accounting (`/usage`), custom agent system prompt (`/system`), cost budget guardrail (`/budget`), `/context-stats` with compaction telemetry, `/retry` prompt replay, Markdown session transcript export (`/transcript`), multi-step command & agent workflows (`/workflow` + Vault v4), Cordis monotonic anti-escalation (`/approval`), user-defined pre/post-tool hooks (`/hook` + Vault v4), tool risk matrix audit (`/audit-risk`), append-only session audit viewer, aggregator & JSONL exporter (`/audit-log`, `/audit-summary`, `/audit-export`), & HITL approval UI, pure C++26 Workspace Snapshots & Rollback (`/snapshot create|list|diff|rewind`, `/rewind`), Atomic Agentic Checkpoints (`/checkpoint save|list|restore` uniting workspace snapshot + Cordis session log), Vault v4 Prompt & Command Snippets (`/snippet save|list|use|delete`), Git Worktree sandboxes + Native Diff C ABI, Hermes pinned memory injection & export (`/memory pin|export`) + self-evolving skills (`/skill save|use` + Vault v4) + cron, dynamic MCP tool registration into Cordis `plugin_host` (`/mcp attach|ingest|refresh`) & LSP 3.17 diagnostics store (`/lsp ingest|diagnostics|clear`), SSH/code-server probes & named pure C++26 VT100/ANSI Terminal Multiplexer (`vt100_screen` 2D grid/CSI/SGR/OSC/scrollback + `/term new|list|attach|send|screen|close` across Local/SSH/code-server/AgyRemote), Swarm & live role-scoped subagent delegation (`/subagent spawn|list|cancel`), reusable prompt templates (`/template` + `{{input}}`), and non-invasive hierarchical project rules loader (`/rules show|reload` reading `agent-base/AGENTS.md`, `AGENTS.md`, `CLAUDE.md`, `.cursorrules`) + Issue #51 Project Actions (`/action`), Nuances (`/nuance`), and Scope-Plan (`/plan`).
  - **Voyage UI, Quasi-WM & Ecosystem**: Binary split-tree tiling manager (`pchat.wm`) with interactive divider drag-resize, pane/tab hit-testing, double-click zoom, drag-to-split drop zones, and named layout presets (`/wm preset` + Vault v4), Voyage Rich Canvas (`/canvas`: collapsible Agent Thinking & Tool-Call Trace Cards with inline `Approve/Always/Deny` HITL actions, 18-palette line-numbered Code Block cards with copy/palette cycle, and Context Window Ring Meter + harness/cost strip), Unified 4-Index Quick-Switcher (`Cmd/Ctrl+K` / `/quick-switch` spanning rooms, slash commands, code index symbols, and Progressive Browser tabs), Pure C++26 MLS (RFC 9420) Group E2EE Engine (`/mls` + Vault v4) & 8-parser Security Fuzz Corpus (`/security-fuzz`), PCV1 Vault v4 encrypted session auto-save/restore + pure C++26 binary append-only WAL storage (`pchat::store::wal`: `PWF1` IEEE CRC32 + HMAC-SHA256 authenticated frames, incremental timeline append, atomic compaction, corruption detection, and Trigram FTS inverted index via `/wal`), multi-tabbed 5-tab Native Workspace Inspectors (`Inbox`, `E2EE/MLS`, `Agent/HITL`, `Bridge/WAL`, `Radio/Web` with inline `Approve/Always/Deny` HITL buttons across UIKit iOS/iPadOS, AppKit macOS `NSTabView`, and Win32 Windows), multi-protocol offline outbox with exponential backoff, pure C++26 composer autocomplete (`@ # / :` + exact-match ranking + MSC2545 + MSC4391), compiled-in **Progressive Radio** (`favorites`, `jump`, one-shot `sleep` timer) & **Progressive Browser** (multi-tab history, bookmark management, in-page `find`, zero-JS Markdown Reader Mode + sandboxed `reader-export`, Matrix Room Widget host), bi-directional JSON-RPC 2.0 Ecosystem IPC (ABI v1) over real cross-platform OS transport (POSIX `AF_UNIX` domain sockets & Win32 Named Pipes via `/ipc start|status|ping|open-widget|broadcast-radio|stop`), Cordis-sanitized Browser-to-Agent research pipeline (`/agent-browse <url> [question...]` with OpenGraph card extraction, anti-prompt-injection redaction & RLO bidi stripping), Native Workspace Hub (`M40-M108`) with hardware keyboard shortcuts (`Cmd/Ctrl+K`, `Cmd/Ctrl+Shift+H`, `Cmd/Ctrl+T`), interactive Quick Switch, Next Unread, Cycle Read Receipts, Edit History, Worktree Diff, Snapshot/Rewind, Timeline Filter, Account Switcher, Agent Mode, Provider Health, Privacy/Media, Security Posture, Routing/Cost, Agent Task Board, Code Index/Hygiene, E2EE Audit, Compaction Policy, Centennial 8-Pillar Self-Verification, Tool Telemetry & Playbooks, Workspace Health Score & Cross-Account Inbox, Agent Profiles & Room Templates, Bridge Health & Patch History, & LSP/MCP telemetry across iOS/macOS/Windows, and `/doctor` self-diagnostics.

---

## Building & Multi-Level Policy Verification

### Install Local Git Hooks (Required for Contributors)

```bash
./tools/install_hooks.sh
python3 tests/test_policy_checks.py -v
```

### Build & Test (Clang 23 + libc++ + CMake 4.4+ + Ninja)

```bash
cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_FLAGS_DEBUG='-O3 -g0' \
  -DCMAKE_C_FLAGS_DEBUG='-O3 -g0' \
  -DCMAKE_C_COMPILER=clang \
  -DCMAKE_CXX_COMPILER=clang++ \
  -DCMAKE_CXX_FLAGS="-stdlib=libc++" \
  -DPCHAT_TESTS=ON
cmake --build build --target pchat-tests progressive-chat --parallel 4
ctest --test-dir build --output-on-failure
```

Heavy cross-compilation (iOS/iPadOS 15+ arm64, Android arm64-v8a/armeabi-v7a, Linux x86_64/arm64, macOS, Windows, and WebAssembly) runs automatically in GitHub Actions workflows under `.github/workflows/`.

---

## License

Licensed under the **GNU Affero General Public License v3.0 only** (`AGPL-3.0-only`). See [LICENSE](LICENSE).
