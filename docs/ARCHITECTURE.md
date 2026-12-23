<!-- SPDX-License-Identifier: AGPL-3.0-only -->
# System Architecture

Progressive Chat is designed from day one to scale cleanly to **500,000+ lines of pure C++26** across six platforms without architectural drift, circular module dependencies, or lowest-common-denominator protocol compromises.

## Six-Layer C++26 Module Hierarchy

```mermaid
flowchart TD
    L6["Layer 6: Platform Hosts & Thin Native Overlays<br/>main_desktop · main_android (NativeActivity/DEX) · main_ios (SDL3+Metal/ObjC++) · main_web (Emscripten)"]
    L5["Layer 5: Voyage UI & Application Controller<br/>pchat.ui (skiff + skiff-widgets) · pchat.theme.palette · pchat.app.requests · pchat.app.program"]
    L4["Layer 4: In-App Quasi-Multi-Window Manager & Ecosystem<br/>pchat.wm.layout (binary split tree + tabs + floating/PiP) · pchat.wm.applet (Progressive Radio / Browser / IPC)"]
    L3["Layer 3: Unified Agentic AI Harness & Backends<br/>pchat.agent.harness (FreeHand/OpenCode/Claude/Hermes/Antigravity/Codex) · pchat.agent.wire (OpenAI/Anthropic/Gemini/AgyRemote/SSH/code-server/MCP)"]
    L2["Layer 2: Sans-I/O Multi-Protocol Engines<br/>pchat.proto.matrix (Spec 1.13 + MSCs) · pchat.proto.irc (IRCv3) · pchat.proto.xmpp (RFC 6120/6121 + XEPs)"]
    L1["Layer 1: Pure C++26 E2EE Crypto & Offline Storage (0% Rust)<br/>pchat.crypto.primitives (SHA-256/HMAC/HKDF/Base64/Base58 + OpenSSL 3) · Olm/Megolm/SAS/SSSS · SQLite Vault"]
    L0["Layer 0: Core Foundation (Zero I/O, Zero GPU)<br/>pchat.version · pchat.core.types · pchat.core.json · pchat.core.xml · pchat.core.model · pchat.core.markdown"]

    L6 --> L5
    L5 --> L4
    L5 --> L3
    L5 --> L2
    L4 --> L0
    L3 --> L0
    L2 --> L1
    L2 --> L0
    L1 --> L0
```

### Strict Dependency Invariants

1. **Zero GPU/UI Leakage Below Layer 5**: `pchat_core`, `pchat_crypto`, `pchat_proto`, `pchat_agent`, `pchat_wm`, and `pchat_theme` never import `skiff`, `skia`, or `SDL3`. All headless unit tests compile and execute without a display server.
2. **Sans-I/O Protocol & Agent State Machines**: Every parser, serializer, state machine, rate limiter, permission evaluator, and layout engine operates on pure in-memory buffers and typed events, enabling 100% deterministic offline tests.
3. **Single `std` BMI Normalization**: Every C++26 module target in the CMake tree (including fetched ports such as `splice`, `skiff`, `skiff-widgets`, and `skiff-framework`) receives identical C++26 flags (`-fno-modules-reduced-bmi`, `-fconstexpr-steps=300000000`, `-fno-experimental-new-constant-interpreter`, `INTERPROCEDURAL_OPTIMIZATION OFF`) so Clang 23 builds exactly one `std` BMI.
4. **0% Rust Core Guarantee**: Unlike `mux` (which depends on Rust `vodozemac`), Progressive Chat implements Matrix Olm/Megolm, Cross-Signing, SAS Verification, SSSS, XMPP OMEMO, and local vault encryption natively in pure C++26 over OpenSSL 3 (and optional libsodium), keeping cross-compilation to iOS 15 arm64, Android arm64/armv7, Windows arm64, and WASM fast and self-contained.

## Concurrency & Threading Model

- **UI / Render Thread**: Owns the `skiff::scene` tree, layout pass, Skia GPU/software paint (or `skiff::browser` DOM mirror on Web), and drains typed `change` batches emitted by background engines between frames. Emits typed `request` commands (`spl::variant`) without blocking.
- **Protocol & Network Thread**: Single async event loop managing Matrix Sync/Sliding Sync, IRCv3 TLS streams, XMPP XML streams, Tor/I2P/Yggdrasil SOCKS5/HTTP proxies, offline backdated outbox retries, and media streaming.
- **Agent Execution Pool**: Runs LLM SSE streams, `agyremote` Connect-JSON + WebSocket egress relays, SSH/SFTP/PTY channels, `code-server` bridges, MCP tool servers, and local sandboxed PTYs with strict cancellation and per-agent network audit logs.

## Hybrid `WorkspaceApplet` Contract (`pchat.wm`)

Progressive Chat acts as a self-contained tiling and floating window manager on every OS — including iPadOS, iOS, and Android phones/tablets where OS windowing is restricted:

- **Binary Split Tree (`workspace_manager`)**: Arbitrary horizontal and vertical splits, clamped `[0.15, 0.85]` drag-resizable dividers, per-pane tab groups, instant pane zoom/maximize, floating Picture-in-Picture overlays, and one-tap responsive presets (collapsing gracefully to single-pane + drawer on narrow phone viewports).
- **Compiled-In Ecosystem Applets (`mount_mode::compiled_module_skiff`)**: Sibling C++26 `skiff` projects — starting with `MaurerAnton/progressive-radio` (`pradio_core` + `pradio_net` + `pradio_audio` + embeddable `pradio.ui` subtree) and the upcoming **Progressive Browser** — link directly into the unified binary on iOS, Android, Web, and Desktop while sharing the active Voyage theme palette and wake scheduler.
- **Desktop External Surface Applets (`mount_mode::desktop_ipc_surface`)**: On Linux/macOS/Windows, external Progressive tools or terminal/editor windows can attach over a local IPC / shared-texture surface protocol.

## Multi-Platform Build Matrix

| Platform | Architectures | Graphics / Shell | Packaging |
| --- | --- | --- | --- |
| **iOS / iPadOS 15+** | `arm64` | SDL3 + Skia/Metal + `skiff` + thin Obj-C++ bridge (Safe Area, `UIKeyInput`, Keychain, `UIDocumentPicker`, `AVAudioSession`, APNs/BGTask) | Static LLVM 23 `libc++.a` + `libc++abi.a`, unsigned `.ipa` for TrollStore / AltStore / SideStore |
| **Android (API 24/28+)** | `arm64-v8a`, `armeabi-v7a`, `x86_64` | SDL3 NativeActivity + Skia GLES + `skiff`, zero Java/Gradle (`minimal-android-ndk` + `sdl-native-dex`) | 16 KiB page-aligned `.so`, `aapt2` + `zipalign` + `apksigner` `.apk` |
| **Linux Desktop** | `x86_64`, `arm64` | SDL3 X11/Wayland + Skia GL/Software + `skiff` | Relocatable `.tar.gz` (`$ORIGIN` RPATH) |
| **macOS 15+** | `arm64`, `x86_64` | SDL3 + Skia + `skiff` (Homebrew LLVM 23 static `libc++`) | `.app` bundle |
| **Windows 10/11** | `x86_64`, `arm64` | SDL3 + Skia + `skiff` (`llvm-mingw` UCRT Clang 23) | Portable `.zip` |
| **Web** | `wasm32` | Emscripten 6.0.13 + `skiff::browser` DOM mirror + IndexedDB + COOP/COEP Service Worker | Static bundle / GitHub Pages |
