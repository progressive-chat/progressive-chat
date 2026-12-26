<!-- SPDX-License-Identifier: AGPL-3.0-only -->
# Development Roadmap (500k+ LOC Megaproject)

Progressive Chat is structured into **13 incremental milestones (`M0`–`M12`)** spanning roughly 12 months. Every milestone ships working, tested pure C++26 code verified by CI and multi-level English-only + SPDX checks.

## Phase 0 — Foundation & Deep Research (Completed / Active)

- **M0 — Repository Reboot, Deep Research & Governance**
  - Archive prior draft to `legacydraft`; reboot `main` cleanly under `AGPL-3.0-only`.
  - Install 4-level English-only positive-allowlist + SPDX verification (pre-commit, commit-msg, pre-push, GitHub Actions files/commits/PRs/issues).
  - Complete encyclopedic research across all Matrix clients & MSCs, IRCv3, XMPP XEPs, legacy `progressive-android` features, agentic harnesses (FreeHand, OpenCode, Antigravity, Claude Code, Hermes, Codex), Voyage UI anatomy, and `mux`/`progressive-radio` C++26 build pipelines.
- **M1 — Compilable Pure C++26 Vertical Slice & Multi-Platform CI**
  - Core modules (`pchat.core.*`, `pchat.crypto.primitives`, `pchat.proto.{matrix,irc,xmpp}`, `pchat.agent.{harness,wire}`, `pchat.wm.{layout,applet}`, `pchat.theme.palette`).
  - Voyage-styled `skiff` UI shell with Spaces rail, unified multi-protocol + agent Room List, Timeline (human messages + folded agent thinking/tool traces), Classic Flat Composer, and interactive Quasi-WM split panes.
  - Headless C++26 CTest suites + GitHub Actions workflows for Linux, Android, iOS/iPadOS, macOS, Windows, and Web.

## Phase 1 — Transport, Storage & Matrix Core (Months 1–3)

- **M2 — Native Async Transport, Proxies & Offline-First Vault**
  - Pure C++26 TLS 1.3 + HTTP/1.1 + HTTP/2 + WebSocket client over OpenSSL 3.
  - Per-account proxy routing: Direct, HTTP CONNECT, SOCKS5, Tor, I2P, and Yggdrasil (`.ygg`).
  - Encrypted local SQLite + FTS5 full-text search vault (passphrase-sealed), offline-first backdated outbox queue, and room export (HTML/JSON/TXT).
- **M3 — Matrix Client-Server, Sync & Sliding Sync (MSC4186)**
  - Password, OIDC/MAS (MSC3861), and QR login (MSC4108); multi-account concurrent sync.
  - Full timeline pagination, spaces hierarchy, custom synced sections, `/watch` read-only rooms, historical rooms, desync detector & cross-server state reconciliation, and sync/latency analyzer.
- **M4 — Pure C++26 Matrix E2EE (0% Rust)**
  - Clean-room C++26 Olm Double Ratchet + Megolm Group Ratchet over OpenSSL 3.
  - Cross-signing (MSK/SSK/USK), SAS Emoji/QR device verification, SSSS Secret Storage, Key Backup, room key export/import, Dehydrated Devices (MSC3814), and Invisible Crypto readiness.

## Phase 2 — Voyage Full Matrix Feature Parity (Months 3–6)

- **M5 — Power-User Matrix Timeline, Composer & Media**
  - Full Markdown/HTML/LaTeX/table/greentext/Misskey color rendering, 192-language syntax highlighting with 18 palettes, RLO bidi spoofing defense, sed `s/a/b/g` edits, edit history, intentional mentions (MSC3952) with frecency ranking, MSC3765 rich topics, MSC2545 custom emoji/sticker packs, MSC4095 encrypted link previews, MSC4140 scheduled events & temporary bans, MSC4391 bot commands, MSC3381 polls, MSC3488 locations, MSC2285 hidden receipts, MSC3916 authenticated media, Blurhash/Thumbhash, EXIF/GPS stripping, and inline media/waveform players.
  - Complete `/devtools` room-state inspector, raw JSON event sender, moderation tools (Draupnir/Mjolnir-style mass redaction & policy rooms), and UnifiedPush / APNs / freedesktop 4-level notifications.

## Phase 3 — Unified Agentic AI Workspace (Months 5–8)

- **M6 — Direct LLM Providers, Tooling & Multi-Harness Engine**
  - Live SSE streaming for OpenAI Chat/Responses, Anthropic Messages (prompt caching + adaptive thinking), Gemini API, OpenRouter, Ollama, vLLM, and optional on-device `llama.cpp` GGUF.
  - Switchable harness profiles (`FreeHand`, `Structured/Claude-Code`, `OpenCode`, `Hermes`, `Antigravity`, `Codex`) with hooks, 6-tier permission cards, doom-loop guard, context window ring meter, cost budget caps, and `/rewind` git snapshots.
- **M7 — Remote Execution, Terminals, Code Intelligence & Agent Rooms**
  - Native `agyremote` client (Connect-JSON RPCs, SSH bootstrap, WebSocket offline egress tunnel, live per-agent network audit viewer) + `antigravity-custom-models` integration.
  - Native SSH/SFTP/PTY/tmux client, `code-server` workspace bridge, local sandboxed PTY/ConPTY, LSP code intelligence, MCP (stdio + Streamable HTTP) & ACP clients, subagents/swarms board, Hermes persistent memory + self-evolving skills + cron, and permission-gated `/agent` inside Matrix/IRC/XMPP rooms.

## Phase 4 — IRCv3, XMPP & Quasi-WM Ecosystem (Months 8–10)

- **M8 — Complete IRCv3 & XMPP XEP Engines**
  - IRCv3: CAP 302, SASL, STS, `chathistory`, `batch`, `multiline`, `reply`, `react`, `typing`, `read-marker`, Soju/ZNC/Ergo bouncers, DCC/OTR.
  - XMPP: SASL2/Bind2/FAST, Stream Management (XEP-0198), MAM (XEP-0313), Carbons (XEP-0280), OMEMO (XEP-0384), MUC/MIX, Replies/Reactions/Corrections/Retractions, HTTP Upload + AES-GCM ESFS, Jingle signaling.
- **M9 — Progressive Ecosystem Applet Mounting**
  - Direct compiled-in `WorkspaceApplet` mount for **[Progressive Radio](https://github.com/MaurerAnton/progressive-radio)** (shared theme, wake cadence, and audio mixer).
  - Embedding interface for the upcoming **Progressive Browser** plus desktop IPC surface hosting, touch drag-to-split gestures, and synced workspace layout presets.

## Phase 5 — Realtime Calls, Mobile Polish & 1.0 Release (Months 10–12)

- **M10 — MatrixRTC / Element Call (MSC3401/4143), Jingle A/V & Voice Dictation**
  - Native WebRTC voice/video/screen-share via `libdatachannel` + Opus + platform codecs, voice-to-agent dictation, and PiP call overlays inside `pchat.wm`.
- **M11 — iOS/iPadOS & Android Hardware Polish**
  - iOS/iPadOS 15+ hardware keyboard shortcuts, Apple Pencil/touch gestures, Haptics, Share Extension, Live Activities / BGTask sync, and TrollStore/AltStore/App Store readiness.
  - Android 16 KiB pages, lock-screen media/call foreground service via pure C++26 DEX, UnifiedPush, and foldables/tablet multi-pane ergonomics.
- **M12 — Hardening, Security Audit, MLS (RFC 9420) & v1.0 Release**
  - Fuzzing parsers (JSON, XML, Matrix, IRCv3, XMPP, Olm/Megolm), memory/sanitizer sweeps, Matrix.org client directory submission, F-Droid & reproducible multi-platform releases.

---

## Delivered Incremental Milestones (`M0`–`M112`, 64 CTest Suites)

Continuous pure C++26 delivery has shipped **112 incremental milestones** across **64 headless CTest suites** verified on Linux, Windows (`llvm-mingw`), macOS, iOS/iPadOS 15+, Android (zero-Java), and WebAssembly:

- **M0–M29**: Core model, pure C++26 Olm/Megolm E2EE, Cross-Signing, SAS v1, SSSS, Server Key Backup, Native OpenSSL 3 TLS + Tor/I2P/SOCKS5 proxies, Matrix `/sync` & Sliding Sync (MSC4186), OIDC PKCE + Refresh, MatrixRTC, IRCv3, XMPP/OMEMO 2, 8 agent harnesses, Cordis anti-CVE-2026-82533 governance, MCP/LSP/SSH/code-server bridges, Quasi-WM split tree, Voyage UI, and PCV1 Vault.
- **M30–M49**: Live tool loop & HITL approval UI, Issue #51 non-invasive `AGENTS.md` workspace + git worktrees, multi-account isolation, FTS timeline search & room export, MSC3381 polls, MSC3440 threads, MSC1772 spaces, invites & knocks, MSC4095 link previews, MSC3245/3246 E2EE voice notes, offline outbox, message pinning, room upgrades, `m.tag` folders, and composer autocomplete.
- **M109–M110**: Pure C++26 MLS (RFC 9420) Group E2EE Engine (`pchat::crypto::mls`: Ed25519 KeyPackage verification with small-order torsion hardening, Binary Ratchet Tree & TreeKEM `update_path`, RFC 9420 HKDF-Expand-Label key schedule, X25519 Welcome join, Commit `confirmation_tag`, MLS-Exporter, AEAD application messages, `/mls`, Vault v4) + Deterministic 8-Parser Security Fuzz & Property Corpus (`/security-fuzz`, 63rd CTest).
- **M111–M112**: Voyage UI Rich Canvas (`pchat::wm::rich_canvas` + `src/ui/window.cc`: collapsible Agent Thinking & Tool-Call Trace Cards with inline `Approve/Always/Deny`, 18-palette line-numbered Code Blocks, Context Window Ring Meter & harness/cost strip, `/canvas`) + Interactive Quasi-WM Drag-Resize Dividers, Tab Hit-Testing/Close, Double-Click Zoom, Drag-to-Split Drop Zones, and Unified 4-Index `Cmd/Ctrl+K` Quick-Switcher (`/quick-switch` across rooms, commands, code symbols, and Progressive Browser tabs, 64th CTest).
- **M50–M108**: `/doctor` diagnostics & sandboxed `/doctor-export` Markdown report, 8-pillar `/verify-all` full-stack self-verification, live `/sync` latency & backoff telemetry (`/sync-stats`), sandboxed full room JSON backup & deduplicated restore (`/room-backup`, `/room-restore`), room security templates (`/room-template save|list|apply|delete` + Vault v4), Draupnir/Mjolnir batch moderation sweep (`/mod-sweep [dry-run|apply]`), Spec 11.12.1.2 Megolm key rotation policy (`/e2ee rotation` + Vault v4), cross-account priority unread & mentions digest (`/inbox`) + batch `/mark-all-read`, sandboxed MSC3440 thread Markdown export (`/thread-export`), cross-protocol bridge health inspector (`/bridge-health`), server-side search, presence & aliases (`/alias`, `/canonical-alias`), Spaces hierarchy traversal (`/space tree`), Matrix Room Widgets (`im.vector.modular.widgets` via `/widget list|add|remove|open` launching directly into Progressive Browser), Joined Members Roster Filter & Power-Level Badges (`/members [filter]`), MSC3266 Room Summary Previews (`/room-preview`), Federated Public Room Directory (`/directory [query] [server]`), Matrix `.well-known` & Federation Capabilities Probe (`/federation-check`), Cross-Protocol Bridge Relay Rules with automatic live ingress hook, anti-loop accounting & Vault v4 (`/relay add|list|remove|test|dispatch|stats|clear`), Local vs Server State Drift Audit (`/state-diff`), Content Abuse Reporting (`/report`), Granular Power-Levels Promotion/Demotion (`/promote`, `/demote`), VoIP TURN Server Discovery (`/turn-info`), MSC1763 Room Retention Policy (`m.room.retention` via `/retention`), Push Gateways Audit (`/pushers`), Account 3PID Audit (`/3pid`), Arbitrary Account-Data DevTools (`/account-data get|set`), E2EE Security Score Audit (`/e2ee audit`), Multi-Protocol Transport Diagnostics (`/net-diag`), event context jump, interactive spoilers, RLO/bidi spoofing inspector (`/sanitize`), rich replies with MSC3952 `m.mentions`, device & user directory management (`/users`, `/whois`, `/profile`), Spec 11.13 global + per-room push rules, room security state (Matrix 1.2+ restricted Space `allow` join rules) & header badges, Matrix Room Server ACLs (`m.room.server_acl`, `/acl`), Desync Gap Tracking & Full State Reconciliation (`/reconcile`), MSC4108/MSC3882 QR Code Login Rendezvous (`/login-qr`), MSC3814 Dehydrated Devices (`/e2ee dehydrate`), Voyage read-only `/watch` & `/unwatch` room peek + `/next-unread` jump, client-side timeline filtering (`/filter`), MSC2545 stickers & `im.ponies.user_emotes` pack sync (`/emoji sync|remove` + Vault v4), MSC3488 location sharing, MSC3765 rich topics, MSC4140 server-delayed events (`/delayed`), MSC4391 bot commands, Draupnir/Mjolnir policy lists & `/purge` mass redaction, MSC3381 `/poll-close` (`m.poll.end`), Matrix 1.11+ Authenticated Media (MSC3916) with automatic `/_matrix/media/v3` 404 fallback, configurable EXIF/GPS stripping (`/media strip-exif`) & O(1) BlurHash DC color preview (`/media blurhash`), MSC2285 privacy read receipt modes (`/read-mode public|private|off` + Vault v4), `/follow-upgrade` tombstone follow-up, IRCv3 multiline/reply/react/topic/whois/part & XMPP XEP-0045 MUC (`join`/`leave`/`nick`/`subject`) + XEP-0308/0424/0444, Voyage `s/old/new/g` sed editing + `/edits` revision history, Spec 11.12.2 Megolm key export/import (`/e2ee export-keys|import-keys`), `/devtools event|state` inspector & raw state PUT, `/go` fuzzy switcher, `matrix.to` `/link`, `m.fully_read` read markers & unread divider, `m.direct` `/dms`, AI presets + HTTP 429/5xx failover & `/provider health` telemetry, `/usage` & `/budget`, `/mode build|plan|explore` + Vault v4, unified named Agent Execution Profiles (`/profile-agent save|use|list|delete` + Vault v4), multi-file dry-run symbol refactor preview (`/refactor-preview`), pre-send context budget & compaction simulator (`/context-plan`), atomic patch rollback history (`/patch-history`), smart multi-tier model routing (`/route show|auto|manual|tier|set|reset` + Vault v4) & multi-tier prompt cost estimator (`/cost`), persistent multi-step agent task board (`/task` + Vault v4), smart context compaction policy (`/compact-policy` + Vault v4), pre-send prompt secret & bidi linter (`/lint-prompt`), zero-dependency pure C++26 workspace code indexer (`/index`), module dependency graph (`/deps`) & transitive refactor blast-radius report (`/impact`), Cordis tool policy & hook dry-run simulator (`/simulate-tool`), Cordis-guarded declarative agentic playbooks (`/playbook create|list|show|dry-run|run|delete` + Vault v4), real-time per-tool latency & Cordis block telemetry (`/tool-stats [reset|json]`), atomic Cordis-guarded patching with automatic pre-apply snapshot (`/apply-patch` + `/rewind`), unified 6-pillar Workspace Health Score (`/workspace-health`, 0-100 Grade `A+`..`F`), core micro-benchmarks (`/bench-core`), Codex dry-run `/patch-preview`, `/doom-loop status|reset|limit`, hierarchical project rules loader (`/rules show|reload` reading `AGENTS.md`/`CLAUDE.md`/`.cursorrules`), `/template`, `/workflow`, `/transcript`, `/retry`, Hermes pinned memory + self-evolving `/skill` store, Quasi-WM presets, `git_log`/`git_branch` sandbox tools, `/snapshot` & `/rewind` workspace rollback, atomic `/checkpoint save|list|restore`, Vault v4 `/snippet` prompt & command macros, dynamic MCP tool registration into Cordis `plugin_host` (`/mcp ingest`) & LSP 3.17 diagnostics store (`/lsp ingest|diagnostics|clear`), `/subagent` live delegation, `/approval`, `/hook` pre/post-tool enforcement, `/audit-log`, `/audit-risk` tool permission matrix, `/audit-summary` log aggregator, `/audit-export` JSONL exporter, and deep Progressive Browser & Progressive Radio integration with hardware keyboard shortcuts (`Cmd/Ctrl+K`, `Cmd/Ctrl+Shift+H`, `Cmd/Ctrl+T`), Quick Switch, Next Unread, Cycle Read Receipts, Edit History, Worktree Diff, Snapshot/Rewind, Timeline Filter, Account Switcher, Agent Mode, Provider Health, Privacy/Media, Security Posture, Routing/Cost, Agent Task Board, Code Index/Hygiene, E2EE Audit, Compaction Policy, Centennial 8-Pillar Self-Verification, Tool Telemetry & Playbooks, Workspace Health Score & Cross-Account Inbox, Agent Profiles & Room Templates, Bridge Health & Patch History, & LSP/MCP telemetry across Native Workspace Hubs (`M40-M108`).
