<!-- SPDX-License-Identifier: AGPL-3.0-only -->
# Exhaustive Matrix Client Ecosystem & Specification / MSC Master Survey
**Target Project:** Progressive Chat (C++26 cross-platform client, AGPL-3.0-only)  
**Scope:** Encyclopedic catalog of mainstream, niche, terminal, mobile, desktop, web, retro/embedded, moderation, and multi-protocol Matrix clients; complete Matrix Client-Server API & MSC master matrix; actionable UX/protocol blueprint.

---

## 1. Executive Overview & Architectural Taxonomy

Matrix is an open, decentralized, event-based real-time communication protocol built on standard JSON over HTTPS REST and Server-Server federation. Because the specification is open and transport is plain REST/JSON, clients span an unusually wide spectrum of architectures:

| Archetype | Representative Clients | Core Engine / SDK |
| :--- | :--- | :--- |
| **Next-Gen Rust / Sliding Sync** | Element X (Android/iOS), SchildiChat Next, Fractal, Robrix, iamb | `matrix-rust-sdk`, `vodozemac` |
| **Native Desktop (C++/Qt)** | Nheko, NeoChat, Quaternion, Spectral, Tensor, Kazv | `mtxclient` (Nheko), `libQuotient` (NeoChat/Quaternion/Spectral), `libkazv` (Kazv) |
| **Native Desktop (Swift/Compose)** | Seaglass (macOS/Swift), Commet (Dart/Flutter), Tammy / Trixnity Messenger (Kotlin) | Native Cocoa, Flutter, Compose Multiplatform |
| **Modern Web / Electron / Wasm** | Element Web/Desktop, Cinny, Sable (Cinny fork/rewrite), Hydrogen, Daydream (Yew/Wasm), Beeper Desktop | React/TypeScript, Rust/Wasm, Electron, Tauri/Wails |
| **Legacy / Classic Mobile** | Element Classic (Android/iOS), SchildiChat Legacy, Voyage, FluffyChat, Circles | Kotlin/Java, Flutter, Swift |
| **Terminal / CLI / Editor** | gomuks, iamb, weechat-matrix, matrix-commander, Ement.el, matrix-client.el | `mautrix-go`, `matrix-rust-sdk`, `matrix-nio`, Emacs Lisp |
| **Retro / Embedded / Constrained** | Miitrix (Nintendo 3DS), Miitrix-NX (Switch), Chooj (KaiOS), Wristrix (Pebble), Matrix-Static (static HTML) | C/C++/custom SDK, JS, companion bridge |
| **Privacy / Niche / Multi-Network** | Mux (C++26/Skia/SDL3, Matrix+XMPP), Syphon, Quadrix, Pattle, Sailtrix (SailfishOS), Nio | Custom C++26, React Native, QML |
| **Moderation / Admin / Protocol Ops** | Synapse-Admin, Draupnir, Mjolnir, Pantalaimon | Python, Node.js, Matrix Admin API |

---

## 2. Exhaustive Matrix Client Catalog

Every entry catalogs: Platforms/Languages, Primary Focus, and **Unique Standout Features & Power-User UX Innovations** that Progressive Chat should consider absorbing or surpassing.

### 2.1 Flagship & Next-Generation Clients

#### 2.1.1 Element Web / Element Desktop (Official Reference)
- **Stack:** TypeScript / React, Electron (`element-hq/element-web`, `element-desktop`).
- **Platforms:** Web, Windows, macOS, Linux.
- **Standout Features:**
  - **Full Reference Coverage:** The most complete implementation of Matrix specification features: Spaces, Threads, Polls (MSC3381), Voice Broadcast (MSC3888), Static & Live Location (MSC3488), Pinned Messages, Rich Text/HTML formatting, Widgets (MSC1236/MSC2762), Jitsi group calls, 1:1 WebRTC calls, MatrixRTC/Element Call integration.
  - **`/devtools` Developer Console:** Flagship power-user tool allowing live inspection of raw room state events (`m.room.*`), sending arbitrary custom state events, viewing/editing account data, cross-signing keys, Megolm backup secrets, and feature flags.
  - **Labs Settings:** Granular toggles for bleeding-edge MSCs, experimental sync engines, and UI experiments.
  - **Chat Export:** Built-in encrypted and plaintext room/DM export (HTML, JSON).
  - **Hidden Snippet & Recovery UX:** Encryption key backup and passphrase/Secure Secret Storage (SSSS) onboarding, room upgrade migration banners, full room directory and space explore mode.
  - **Per-Room Notification Rules:** Granular push-rule overrides (All Messages, Mentions & Keywords, Mute).

#### 2.1.2 Element X (Android / iOS / Web Preview)
- **Stack:** `matrix-rust-sdk` + SwiftUI (iOS) / Jetpack Compose (Android).
- **Platforms:** Android, iOS (desktop/web in development).
- **Standout Features:**
  - **Native Simplified Sliding Sync (MSC4186 / MSC3575):** Instant startup and bounded-memory room lists without proxy server.
  - **MatrixRTC / Element Call (MSC4143 / MSC3401):** Full E2EE multi-party SFU voice/video calls, screen sharing, delayed leave events (MSC4140).
  - **Invisible Crypto (MSC4153) & OIDC/MAS (MSC3861):** Cross-signing-first trust model reducing manual device prompts; native OAuth 2.0 / OpenID Connect login via Matrix Authentication Service.
  - **QR Login (MSC4108 / MSC3903):** Scan QR from an already-authenticated device to bootstrap session + E2EE keys + cross-signing handoff.
  - **Unified Modern Media Viewer & Polls:** Native timeline rendering of polls, files, voice messages with waveforms, and extensible event fallbacks.

#### 2.1.3 SchildiChat Legacy & SchildiChat Next
- **Stack:** Legacy fork of Element Android (Kotlin); Next fork of Element X (`matrix-rust-sdk` + Compose).
- **Platforms:** Android, Windows, macOS, Linux, Web.
- **Standout Features (Legacy & UX Carryover):**
  - **Unified Inbox / Unified Chat List:** Merges Direct Messages and Group Chats into one cohesive stream instead of split tabs.
  - **Custom Overview & Room List Tweaks:** Prominent unread counters, persistent expanded/collapsed category state across restarts, floating dates, compact layouts.
  - **Message Bubble Themes:** Selectable bubble styles, corner radii, bubble tails, and distinct light/dark/black themes with custom accent colors.
  - **Power-Level Username Coloring:** Colors usernames according to room power levels for instant moderation clarity.
  - **Read Marker Controls:** Fine-grained read-marker behavior (e.g., manual mark-as-read, opening at first unread without prematurely marking read).
  - **SchildiChat Next:** Multi-account support, OIDC, MSC2545 custom emoji/epacks, threads, invisible crypto, MatrixRTC experimental, sliding sync.

#### 2.1.4 Voyage
- **Stack:** Fork of Element Classic (Android/iOS) with heavy enhancement layer.
- **Standout Features:**
  - **MSC4095 Encrypted Bundled Link Previews:** Client-generated URL metadata bundled into events so homeservers never fetch links shared in E2EE rooms.
  - **MSC4140 Delayed / Scheduled Events & Temp Bans:** Schedule messages, undo-send windows, cancellable delayed events, and time-limited moderation bans.
  - **MSC4391 In-Room Bot Commands:** Structured metadata (`org.matrix.msc4391.command_description`) rendering interactive command autocompletion and parameter forms in composer.
  - **Inline Sed Substitutions (`s/old/new/`):** Quick in-place typo/string replacement targeting recent message.
  - **192-Language Syntax Highlighting:** Deep code-block rendering in timelines.
  - **Classic Flat Composer Option:** Preserves distraction-free flat composer alongside modern rich composers.
  - **Custom Markdown & Gradients:** Enhanced markdown, code blocks, gradient text labels, anonymization options, offline room exports/archives, older-Android compatibility.

#### 2.1.5 FluffyChat & Forks
- **Stack:** Dart / Flutter (`krille-chan/fluffychat`).
- **Platforms:** Android, iOS, Linux, macOS, Windows, Web.
- **Standout Features:**
  - **Simple Onboarding & QR Login:** Low-friction Matrix onboarding hiding homeserver complexity; QR code device linking.
  - **Voice Waveform Rendering:** Visual audio waveforms for voice notes.
  - **MSC2545 Custom Emoji & Sticker Packs:** Create, share, subscribe to custom packs across rooms/spaces.
  - **Multi-Account & Spaces:** Clean Material You UI, encrypted chat backup, E2EE cross-signing, Jitsi + experimental MatrixRTC.

### 2.2 Modern Web, Desktop & Multi-Protocol Clients

#### 2.2.1 Cinny & Forks (Sable)
- **Cinny Stack:** TypeScript / React SPA (`cinnyapp/cinny`); Web + Desktop wrappers.
- **Cinny Standout Features:**
  - **Discord/Slack-inspired Clean Layout:** Crisp Spaces sidebar, room list, and uncluttered timeline.
  - **Full Threads & Jump-to-Date:** Thread side panels, date jump navigation, quick `ESC` mark-as-read in composer.
  - **MSC2545 Image Packs with Scopes:** Global account packs, room-scoped packs, and Space-scoped packs (inherited by subspaces), plus MSC4027 custom emoji reactions.
  - **Compact Layout & Inbox:** Unread/mention inbox, custom emoji packs, experimental simplified sliding sync (MSC4186), MatrixRTC, multi-account, OIDC.
- **Sable (`sable.moe`, Cinny fork / Compose+Rust rewrite):**
  - **Theme Creator & Custom App Icons, Configurable GIF Providers, Persona Support:** Per-message name/avatar/pronoun overrides (useful for PluralKit / multi-identity).
  - **UnifiedPush & On-Device Decrypted Push Previews** without Google Play Services.
  - **Side-panel Threads, Forum Rooms, UnifiedPush, Multi-platform (Android, Desktop, Web, iOS).**

#### 2.2.2 Nheko / Nheko-Reborn (C++ / Qt)
- **Stack:** C++20/26 + Qt6 + `mtxclient` + `libolm`/`vodozemac` wrappers (`nheko-reborn/nheko`).
- **Platforms:** Linux, Windows, macOS.
- **Standout Features (Direct C++ Reference!):**
  - **Native C++ Performance:** Lightweight native desktop feel with low RAM overhead.
  - **Hidden/Private Read Receipts (MSC2285):** `m.read.private` without revealing read timestamps to others.
  - **Extensive Custom Slash Commands:** `/me`, `/react`, `/md`, `/plain`, `/rainbow`, `/rainbowme`, `/ignore <user>`, `/reset-state`, plus custom user-defined slash commands.
  - **Confetti / Rainbow / Fun Effects & Power-Level Editor:** Visual timeline micro-interactions and full room power-level editing UI.
  - **Knocking (MSC2403), Threads, Custom Emoji/Stickers, Room Summary (MSC3266), VoIP (1:1 WebRTC/GStreamer + Jitsi + MatrixRTC modernization).**

#### 2.2.3 NeoChat, Quaternion, Spectral, Tensor (Qt / libQuotient family)
- **NeoChat (KDE):** C++ / Qt6 / Kirigami / `libQuotient`.
  - **Polls (MSC3381), Static & Live Locations (MSC3488):** Live broadcast integration with **KDE Itinerary** maps.
  - **Spellcheck (Sonnet/Hunspell)** integration, full Matrix Spaces tree, room state inspector/details, 1:1 calls, Jitsi.
  - Cross-platform: Linux (Plasma Desktop/Mobile), Windows, Android.
- **Quaternion (`matrix-org/quaternion`):** Classic C++/Qt reference client atop `libQuotient`; lightweight, multi-window/multi-room matrix browsing.
- **Spectral (`spectralim/spectral`, formerly Matrique):** Qt/QML + `libQuotient`; glossy desktop UI (largely unmaintained).
- **Tensor:** Qt/QML + `libQuotient`; alternative clean desktop/mobile interface.

#### 2.2.4 Kazv (C++ / Qt6 / Kirigami)
- **Stack:** C++ + Qt6 + Kirigami + `libkazv` (Re:Vanced / secure messaging initiative).
- **Standout Features:** Convergent Linux desktop + Plasma Mobile UI; mandatory E2EE philosophy ("no social media bloat"), SAS emoji/number verification, Spaces, Threads, SSO/OAuth 2.0, deeply customizable shortcut library.

#### 2.2.5 Fractal (GNOME / Rust)
- **Stack:** Rust + GTK4 + Libadwaita + `matrix-rust-sdk`.
- **Standout Features:** Native GNOME HIG adaptive UI (desktop + mobile), E2EE with invisible crypto (MSC4153), Spaces, Threads, MSC2545 custom emoji/stickers, multi-account, inline media, OIDC/OAuth 2.0, rich markdown composer.

#### 2.2.6 Robrix (Project Robius / Rust / Makepad)
- **Stack:** Pure Rust + Makepad GPU-accelerated UI + `matrix-rust-sdk`.
- **Standout Features:**
  - **IDE-like Dockable Tabs & Multi-Room Split Layouts:** Split, stack, and drag multiple rooms and threads side-by-side; persists layouts across restarts.
  - **Native Sliding Sync (MSC3575/MSC4186) & Stable Timelines:** Anchored timeline around loading room previews/media so content never jumps on rotation/theme change.
  - **Zero Web/Electron Runtime:** Pure Rust on macOS, Windows, Linux, Android, iOS.

#### 2.2.7 Commet (Flutter / Dart)
- **Stack:** Dart / Flutter (`commetchat/commet`), cross-platform (Android, Linux, Windows).
- **Standout Features:** Discord-style modern layout, deep Matrix Spaces hierarchy, multi-account unified experience, threads, E2EE, privacy-proxied Tenor GIFs, encrypted room search, MSC2545 packs, Jitsi + experimental MatrixRTC.

#### 2.2.8 Beeper Desktop (Commercial Multi-Network on Matrix)
- **Standout Features:** Aggregates dozens of networks (WhatsApp, Telegram, Signal, Discord, Slack, iMessage) via Matrix bridges + `matrix-rust-sdk` + Sliding Sync; unified inbox, cross-network local full-text search, local Desktop API/MCP server, polished ghost/puppet UX.

#### 2.2.9 Mux (`mux.chat`, C++26 / Skia / SDL3, Matrix + XMPP)
- **Stack:** C++26 modules, Skia rendering in SDL3 window (Linux, Android); multi-protocol (Matrix + XMPP).
- **Standout Features:**
  - **Telegram-style Folders & Spaces-as-Forums:** Rooms displayed as forum topics; pinned, muted, draft management; customizable sidebar/top spaces bars.
  - **Cross-Account Chat Listing & Migration:** Multiple accounts side-by-side with per-account proxy configuration; move chats across accounts or view merged cross-account list.
  - **Full Edit History Tracking:** Inspectable revision history for edited messages (AyuGram-like), plus replies, quotes, reactions, threads, deletions.
  - **Local Vault Passphrase Encryption:** Seals settings, credentials, cached chat history, drafts, and crypto keys under a user passphrase; offline disk cache loads before server query.

#### 2.2.10 Daydream (Rust / Wasm / Yew)
- **Stack:** Rust compiled to WebAssembly using Yew framework on `matrix-rust-sdk` (`daydream-mx/Daydream`).
- **Standout Features:** Experimental pure Rust/Wasm web client demonstrating `matrix-rust-sdk` in-browser execution without heavy JS frameworks.

#### 2.2.11 Hydrogen (Lightweight Web / PWA)
- **Stack:** Vanilla JS/TS (`element-hq/hydrogen-web`), Web/Android/iOS via PWA.
- **Standout Features:** Instant load, minimal CPU/RAM footprint, local IndexedDB caching, offline-first architecture, low-end hardware usability.

#### 2.2.12 Thunderbird Matrix Integration
- **Standout Features:** Built-in libpurple/native Matrix chat backend inside Mozilla Thunderbird; SSO/OAuth 2.0, Spaces browsing alongside email/calendar workflows.

### 2.3 Terminal, CLI & Editor-Integrated Clients

#### 2.3.1 gomuks (Go TUI + Web/Desktop/Wasm frontends)
- **Stack:** Go + `mautrix-go` (`tulir/gomuks`).
- **Standout Features:**
  - **Split Backend/Frontend Architecture (TUI + gomuks Web/Desktop/Wasm):** Keeps a single E2EE crypto state in a daemon while serving both terminal TUI and rich web/desktop UI.
  - **Kitty / Sixel Image Rendering** in terminal; local SQLite **FTS5 full-text search**; multi-account; high spec tracking (spaces, threads, polls, extensible events, voice messaging).

#### 2.3.2 iamb (Rust TUI, Vim-inspired)
- **Stack:** Rust + `matrix-rust-sdk` + `modalkit` (`ulyssa/iamb`).
- **Standout Features:**
  - **Deep Vim Modal Interface:** Normal/Insert/Visual modes, motions, customizable keybindings, multiple split windows and tabs, command-line mode, per-profile multi-account sessions.
  - **Terminal Graphics:** Sixel, Kitty, iTerm2 inline images with pixelated character fallback.
  - **SQLite-backed Offline Persistence** via Rust SDK; threads, spaces, read receipts, reactions, redactions, edits, pins.

#### 2.3.3 weechat-matrix & matrix-commander & matrix-client.el
- **weechat-matrix (`poljar/weechat-matrix`):** Python plugin for WeeChat; pairs with **Pantalaimon** local E2EE proxy daemon (`panctl` for device verification).
- **matrix-commander (`8go/matrix-commander`):** Python (`matrix-nio`) scriptable CLI for automation, file uploads, logging, CI/CD alerts, headless bots.
- **Ement.el (`alphapapa/ement.el`, Emacs):**
  - **Deep Org-mode Composer:** Write messages in Org syntax (tables, footnotes, source blocks, links) auto-converted to HTML with plain fallback (`ement-room-compose-org`).
  - **On-Demand Room Buffers:** Unlike clients loading all rooms, opens buffers lazily; integrates with `winner-mode`, `tab-bar-mode`, `frame-purpose`.
  - **Dedicated Mentions/Notifications Buffers:** Aggregate mentions with quick `TAB`/`S-TAB` jumps and `S-<RET>` inline reply.
- **matrix-client.el (`alphapapa/matrix-client.el`):** Earlier Emacs client precursor to Ement.el.

#### 2.3.4 Pantalaimon (E2EE Proxy Daemon)
- **Standout Features:** Local HTTP proxy (`localhost:8009`) handling Olm/Megolm encryption transparently for clients lacking native E2EE; `panctl` CLI for SAS verification, blacklisting, and key export.

### 2.4 Alternative, Mobile, Niche & OS-Specific Clients

- **Seaglass (`neilalexander/seaglass`):** Native macOS client in Swift + Cocoa. E2EE device verification/blacklisting, key import/export, room settings, native Auto Layout/notifications.
- **Sailtrix (Sailfish OS):** Native Qt/QML Silica app for Sailfish OS with E2EE.
- **Tammy & Trixnity Messenger (Connect2X / Kotlin):** Multiplatform Kotlin SDK (`Trixnity`) + Compose Multiplatform reference UI; white-label extensible design; Sliding Sync, OIDC/OAuth 2.0; powers large deployments (e.g., TI-Messenger).
- **Circles (FUTO):** E2EE privacy-focused social/photo gallery paradigm mapping friends/families/communities onto Matrix rooms; network-inspired gallery timeline for encrypted photos/videos.
- **Syphon:** Privacy-first Matrix client (Android, iOS, Linux); strips tracking metadata, zero analytics, clean minimalist UI.
- **Mirage -> Moment (`mx-moment.xyz`):** Python + Qt/QML keyboard-driven power-user client (fork of Mirage); deep keyboard operability, custom themes, Tor/proxy support, E2EE.
- **Quadrix:** Lightweight ReactXP/React Native cross-platform client (spaces, threads, 1:1 calls, OIDC, MSC2545, experimental MatrixRTC/MSC4186; early versions famously omitted E2EE).
- **Pattle:** Early Flutter Matrix client focused on sleek minimalist mobile UX (development largely stalled).
- **Nio (iOS native app, distinct from `matrix-nio` Python lib):** Experimental Swift iOS client.
- **Continuum (`koma-im/continuum-desktop`):** Lightweight Kotlin Matrix desktop client.
- **Thunderbird:** Email + Matrix chat hybrid.

### 2.5 Retro, Embedded & Constrained-Device Clients

- **Miitrix (`Sorunome/miitrix`):** Nintendo 3DS Matrix client (`matrix-3ds-sdk`, terminal/printf UI); also **Miitrix-NX** for Nintendo Switch.
- **Chooj (`farooqkz/chooj`):** KaiOS feature-phone Matrix client (login, messaging, voice notes, experimental calls on ultra-low-resource hardware).
- **Wristrix (`gymnae/wristrix`):** Pebble smartwatch Matrix client paired with a companion bridge that decrypts and relays messages to the wrist.
- **Bullet-Time:** Another Pebble smartwatch Matrix experiment.
- **Matrix-Static:** Read-only static HTML generator/exporter for public Matrix room histories.

### 2.6 Moderation, Admin & Bridge Ecosystem (UX & Protocol Patterns)

- **Draupnir (active) & Mjolnir (`Gnuxie/Draupnir`, `matrix-org/mjolnir`):**
  - Policy Rooms & Ban/Allow lists shared across rooms and homeservers; automatic spam-ring defense.
  - Mass redactions (wiping spammer message bursts), room-level and server-wide bans, Server ACL (`m.room.server_acl`) enforcement, protected-space management, user/room protection APIs.
- **Synapse-Admin:** Web dashboard on Synapse Admin API for user management (deactivate, reset password, user types, sessions), room inspection/purging/shutdown, media storage pruning, federation status.
- **mautrix Bridges / matrix-appservice-bridge / Beeper:**
  - **Ghost users** (virtual Matrix accounts representing remote network users) vs **Puppets** (user-controlled remote identities).
  - **Double Puppeting:** Bridge logs into user's Matrix account so native-app actions appear from the user's real MXID with synced read receipts, typing indicators, edits, reactions, and proper DM portals.
  - **Relay Mode:** Shared relay bot proxies messages for unauthenticated Matrix users in bridged rooms.
  - **Portal Rooms:** Bind Matrix room 1:1 with remote network chat.

---

## 3. Matrix Specification & MSC Master Matrix

### 3.1 Authentication, Registration & Session Onboarding
| MSC / Spec | Title / Purpose | Key Details & Progressive Chat Relevance |
| :--- | :--- | :--- |
| **MSC3861 / OIDC** | Matrix Authentication Service (MAS) / OAuth 2.0 + OIDC | Replaces legacy login flows; standard discovery via `/.well-known/matrix/client` and `/.well-known/matrix/server`. |
| **MSC2967** | Matrix OAuth 2.0 Scopes | Defines scopes (`urn:matrix:org.matrix.msc2967.client:api:*`, device IDs, guest scopes). |
| **MSC4108** | QR Code Login (Secure Biometric/Device Handoff) | Log in new client by scanning QR from authenticated session; includes E2EE key/cross-signing bootstrap. |
| **MSC3903** | X25519 Encrypted Rendezvous Channel | Ephemeral ECDH channel used for secure QR login / device-to-device handoff. |
| **MSC4126** | Deprecate Query-String Auth | Removes access tokens from URLs; mandates `Authorization: Bearer` headers. |
| **MSC3823** | Account Suspension | `M_USER_SUSPENDED` error code; restricted read-only experience vs full lock. |
| **MSC3939** | Account Locking | Administrative server-side lock with clear client error handling. |
| **MSC4190** | Device Management for Application Services | Allows bridges/appservices to manage cross-signing and devices cleanly. |
| **MSC4178** | `requestToken` Explicit Error Codes | Standardized error codes on token/email verification flows. |

### 3.2 Sync, Sliding Sync & Offline Architecture
| MSC / Spec | Title / Purpose | Key Details & Progressive Chat Relevance |
| :--- | :--- | :--- |
| **Legacy `/sync`** | Incremental Client Sync | `since`, `timeout`, `filter`, `set_presence`, `full_state`. |
| **MSC3575** | Sliding Sync (Proxy / Original) | Client declares room subsets (`sliding_window`, ranges) instead of downloading all rooms. |
| **MSC4186** | Simplified Native Sliding Sync | Native homeserver implementation (Synapse); lists, ranges, `required_state`, `timeline_limit`, extensions. |
| **MSC4306 / MSC4308** | Thread Subscriptions in Sliding Sync | Efficient subscription and unread tracking for active threads. |
| **MSC2774** | Server-Side Cache / Sync Filters | List/range filter refinements for efficient sync. |
| **MSC3946** | Dynamic Room Predecessor | State-event tracking of upgraded rooms instead of static `m.room.create` only; crucial with Sliding Sync. |
| **Offline/Local Cache** | Local SQLite / FTS5 Architecture | Demonstrated by gomuks (FTS5), Mux (disk cache before network), iamb/Rust SDK, Hydrogen (IndexedDB). |

### 3.3 End-to-End Encryption, Cross-Signing & Modern Crypto
| MSC / Spec | Title / Purpose | Key Details & Progressive Chat Relevance |
| :--- | :--- | :--- |
| **Core E2EE** | Olm (1:1) + Megolm (group) + X3DH / Double Ratchet | `/keys/upload`, `/keys/query`, `/keys/claim`, `/sendToDevice`, Olm/Megolm session rotation & device lists. |
| **MSC4225** | One-Time Key Claim Ordering | Deterministic OTAK issuance order by `/keys/claim`. |
| **SSSS** | Secure Secret Storage & Sharing (`m.secret_storage.*`) | AES-HMAC-SHA2 encrypted secrets stored in account data (cross-signing master key, backup key, recovery key). |
| **Key Backup** | Server-side Encrypted Megolm Backup (`m.megolm_backup.v1.curve25519-aes-sha2`) | Versioned key backup with trusted device/backup signatures. |
| **MSC3814** | Dehydrated Devices | Server-stored encrypted dormant device state; new client hydrates to decrypt initial history without online peer. |
| **MSC4153** | Invisible Crypto / Exclude Unverified Devices | Cross-signing-first UX; auto-trust own devices, suppress noisy per-device prompts. |
| **MLS (RFC 9420 / MSC4244)** | Messaging Layer Security | TreeKEM-based scalable group E2EE replacing quadratic key distribution in large rooms. |
| **MSC4190** | Appservice Device Management | Cross-signing for bridges/bots. |

### 3.4 Timeline, Rich Formatting, Extensible Events & Interactive Content
| MSC / Spec | Title / Purpose | Key Details & Progressive Chat Relevance |
| :--- | :--- | :--- |
| **MSC2674 / MSC2675** | Event Relationships & Server-side Aggregations | `m.relates_to`, bundled aggregations (`m.relations`). |
| **MSC2676 / MSC3925** | Message Edits (`m.replace`) | Inline edits with full replacement event in aggregated form; Mux-style local edit history can layer on top. |
| **MSC2677** | Reactions (`m.annotation`) | Emoji reactions with server aggregation. |
| **MSC4027** | Custom Emoji Reactions | Image-based custom emoji in reactions. |
| **MSC3440** | Threads (`m.thread`) | Threaded rooms via `rel_type: m.thread`, `is_falling_back`, reply fallback handling. |
| **MSC2781** | Removal of Reply Fallbacks | Spec v1.13 formalizes dropping fragile plaintext `> <@user>` fallback quoting. |
| **MSC1767** | Extensible Events | Modular event schema combining `m.text`, `m.html`, `m.file`, `m.image`, `m.audio`, `m.video`, `m.location`, `m.poll` with fallbacks. |
| **MSC3381** | Polls | `m.poll.start`, `m.poll.response`, `m.poll.end` (disclosed vs undisclosed votes). |
| **MSC2815** | Spoilers | `<span data-mx-spoiler>` inline text spoilers. |
| **MSC4193** | Spoilers on Media | `m.spoiler` flag blurring images/videos/audio until revealed. |
| **MSC3667** | Integer Power Levels / Markdown enhancements | Strict integer power levels; rich markdown rules. |
| **MSC2545** | Image Packs (Custom Emoji & Stickers) | `im.ponies.user_emotes`, `im.ponies.emote_rooms`, `im.ponies.room_emotes`; scoped to account, room, or space. |
| **MSC3488** | Location & Live Location | Static `m.location` and live beacons (`m.beacon_info`, `m.beacon`). |
| **MSC3888** | Voice Broadcast | Live streaming audio updates (`m.broadcast`). |
| **MSC3765** | Rich Text in Room Topics | `m.topic` structured rich-text block in `m.room.topic`. |
| **Custom Effect** | Sed Substitutions (`s/old/new/`) | Client-side Voyage innovation for quick self-edits. |

### 3.5 Rooms, Spaces, Access Control & Moderation
| MSC / Spec | Title / Purpose | Key Details & Progressive Chat Relevance |
| :--- | :--- | :--- |
| **MSC1772** | Matrix Spaces | `m.space` rooms with `m.space.child` / `m.space.parent`; nested subspaces and space-scoped image packs. |
| **MSC3266** | Room Summary API | Lightweight metadata preview (`im.nheko.summary`) without joining/syncing room. |
| **MSC2403** | Knocking | `knock` / `knock_restricted` join rules; knock requests & accept/deny flows. |
| **MSC3083 / MSC3288** | Restricted Rooms & Space Invites | Join if member of allowed space; identity server space invite metadata. |
| **MSC3289 / Room v12** | Room Version 12 & Creator Super-Rights | Closes auth loopholes (CVE-2025-49090); immutable room creator powers; stricter state resolution. |
| **Room Upgrades** | `m.room.tombstone` | Immutable room settings require creating new room version and tombstoning old one; MSC3946 dynamic predecessors. |
| **Moderation** | `m.room.power_levels`, `m.room.server_acl`, Redactions, `MSC2244` Mass Redactions | Power-level editor UI (Nheko/SchildiChat), mass redaction batching, glob-pattern Server ACLs (Draupnir). |
| **MSC4151** | Room Reporting | `POST /_matrix/client/v3/rooms/{roomId}/report` (spec v1.13); `MSC2414` optional reason on event report. |
| **MSC3847** | Ignore Invites via Policy Rooms | Anti-spam pre-filtering of invites. |

### 3.6 Media, Uploads & Authenticated Media
| MSC / Spec | Title / Purpose | Key Details & Progressive Chat Relevance |
| :--- | :--- | :--- |
| **MSC3916** | Authenticated Media | Mandatory signed/authenticated downloads for `mxc://` (closes unauthenticated media leaks). |
| **Blurhash / Thumbhash** | Placeholder Previews | Low-res visual placeholders while downloading/decrypting media. |
| **Encrypted Attachments** | AES-256-CTR + HMAC-SHA-256 (`m.file`) | Symmetric `jv` key in encrypted event content; streaming decrypt desirable for large media. |
| **MSC4095** | Bundled URL Previews | Client/bridge-generated `m.url_previews` inside event content; prevents homeserver URL leakage in E2EE rooms. |
| **Metadata Stripping** | EXIF/GPS Removal | Critical privacy signal before encrypting and uploading images. |
| **Thumbnails & Variants** | `m.thumbnail` / `info.thumbnail_file` | Animated GIF/WebP, AVIF, video/audio waveform JSON. |

### 3.7 Notifications, Presence, Receipts & Push
| MSC / Spec | Title / Purpose | Key Details & Progressive Chat Relevance |
| :--- | :--- | :--- |
| **MSC2285** | Hidden / Private Read Receipts | `m.read.private` stored in account data; marks unread locally without broadcasting. |
| **MSC3771 / MSC3773 / MSC4103** | Threaded Read Receipts & Notifications | Per-thread `m.read` receipt and unread counts. |
| **MSC3952** | Intentional Mentions | Structured `m.mentions.user_ids` + `room` flag; `.m.rule.is_user_mention` push rule (replaces display-name string matching). |
| **Push Rules & Gateway** | `/_matrix/client/v3/pushrules/*`, HTTP Pusher | Global/override/room/sender/content rules; remote toggle device push via **MSC3881**. |
| **UnifiedPush** | Open-Source Push Without FCM/GMS | Supported in Sable, SchildiChat, Element forks; ntfy/Gotify backends. |
| **MSC4426** | User Status (`m.status` / `m.call`) | Standardized profile status message & availability fields. |

### 3.8 Voice, Video & MatrixRTC
| MSC / Spec | Title / Purpose | Key Details & Progressive Chat Relevance |
| :--- | :--- | :--- |
| **Legacy 1:1 VoIP** | `m.call.invite`, `m.call.answer`, `m.call.candidates`, `m.call.hangup` | WebRTC P2P 1:1 calling. |
| **Jitsi Widgets** | `jitsi` widget state events | External/Self-hosted Jitsi group calls. |
| **MSC3401 / MSC4143** | Native Group VoIP -> **MatrixRTC** | SFU (LiveKit/Focus) + E2EE multi-party calls, room-scoped call membership state events (`m.call.member`), screen share. |
| **MSC4140** | Cancellable Delayed Events | Underpins delayed leave when dropping from SFU call, plus scheduled messages and undo-send windows. |

### 3.9 Widgets, Bots & Developer Tooling
| MSC / Spec | Title / Purpose | Key Details & Progressive Chat Relevance |
| :--- | :--- | :--- |
| **MSC1236 / MSC2762** | Matrix Widget API & Modular Capabilities | Sandboxed iframe widgets (NeoBoard collaborative whiteboard, meeting tools, polls); explicit capability handshake (`fromWidget`/`toWidget`). |
| **MSC4391** | In-Room Bot Commands | Bot-advertised command schemas (`org.matrix.msc4391.command_description`) enabling autocomplete & structured parameter forms. |
| **DevTools Pattern** | Element `/devtools`, Raw Event Inspector | Live state/account-data/event JSON inspection and state/timeline event injection. |

### 3.10 Privacy, Anti-Tracking & Network Hardening
- **Encrypted Link Previews (MSC4095):** Zero external URL fetches by homeserver in E2EE rooms.
- **Authenticated Media (MSC3916):** Token-gated media downloads.
- **Hidden Receipts (MSC2285) & Private Presence/Read States.**
- **Per-Account Proxy Support:** Demonstrated in Mux and Moment (HTTP/SOCKS5/Tor/I2P/Yggdrasil routing).
- **Local Vault Passphrase Sealing:** Mux-style encryption of local DB, cache, keys, settings.
- **Metadata Stripping & Blurhash/Thumbhash privacy-first previews.**

---

## 4. Cross-Client Synthesis & Blueprint for Progressive Chat (C++26)

To surpass everything all existing Matrix clients can do in pure C++26, Progressive Chat should consolidate these highest-value gems:

1. **Persistence & Sync Core:**
   - Native dual support for Legacy `/sync` AND Simplified Sliding Sync (**MSC4186**) + Thread Subscriptions (**MSC4308**).
   - Local SQLite + FTS5 encrypted full-text search + offline-first archive (combining gomuks FTS, Mux disk/vault cache, Hydrogen offline-first).
   - Mux-style passphrase-sealed local vault (AES-256-GCM sealing DB, drafts, keys, settings) with per-account proxy chains (HTTP/SOCKS5/Tor/I2P/Yggdrasil).
2. **Modern E2EE & Auth:**
   - Vodozemac-compatible Olm/Megolm + SSSS + Key Backup + **Dehydrated Devices (MSC3814)** + **Invisible Crypto (MSC4153)** + future **MLS (MSC4244)** readiness.
   - OIDC/MAS (**MSC3861 / MSC2967**), SSO, Password, Token, and **QR Login (MSC4108 / MSC3903)**.
3. **Power-User Chat UX (combining Voyage + SchildiChat + Mux + Nheko + Cinny + Sable):**
   - **Composer:** Rich Markdown + 192-language syntax highlighting + **MSC4391 Bot Commands** with interactive parameter UI + **Sed substitutions (`s/old/new/`)** + Nheko/Ement-like custom slash commands & Org/HTML export + classic flat composer toggle + Nheko-style confetti/effects.
   - **Organisation & Layout:** SchildiChat unified inbox + custom overview + bubble themes + power-level username colors; Cinny/Sable Spaces + jump-to-date + scoped **MSC2545** image packs + **MSC4027** custom emoji reactions; Mux Telegram-style folders + cross-account chat list + Spaces-as-forums; Robrix dockable multi-room/thread tabs; Sable Personas.
   - **Timeline & Media:** MSC2676/3925 full edit history view (Mux), **MSC4095 bundled encrypted link previews**, **MSC3916 authenticated media**, Blurhash/Thumbhash + EXIF stripping, voice waveforms, live & static locations (MSC3488), live voice broadcast (MSC3888), polls (MSC3381), text & media spoilers (MSC2815/MSC4193), rich topics (MSC3765), pins, custom reactions.
   - **Privacy & Receipts:** **MSC2285 hidden read receipts** + SchildiChat read-marker controls + thread receipts + **MSC3952 intentional mentions** + UnifiedPush + **MSC3881** remote push toggle.
4. **Calls & Collaboration:**
   - 1:1 WebRTC VoIP, Jitsi, and **MatrixRTC (MSC4143)** SFU with E2EE & **MSC4140** cancellable delayed leaves; **MSC1236/MSC2762** Widget API (NeoBoard, meeting widgets).
5. **Moderation & Developer Power:**
   - Element-like `/devtools` raw state/event/account-data/flag inspector; Nheko power-level editor; Draupnir-aligned policy-room inspection, mass redactions (MSC2244), room reports (MSC4151), knocking (MSC2403), room summary (MSC3266), room upgrades + dynamic predecessors (MSC3946).
6. **Accessibility & Power Workflows:**
   - Vim/modal keybinding engine (iamb-inspired) + IDE-like multi-room splits (Robrix) + native Emacs-like scriptable/composable workflows.
