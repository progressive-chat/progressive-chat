<!-- SPDX-License-Identifier: AGPL-3.0-only -->
# Progressive Chat: UI/UX Anatomy, C++26 Build & Stack Blueprint, Quasi-Multi-Window Manager (`pchat.wm`), and Pure C++26 iOS/iPadOS + Zero-Java Android Architecture

## 1. VoyageClient/Voyage UI/UX & Feature Anatomy

### 1.1 Branding and Palette Conventions
Voyage (`VoyageClient/Voyage`, `develop` branch) is a performance-focused fork of Element Android with a dense, power-user-oriented Matrix client design. Key documented defaults and tokens:
- **Default appearance**: Opens **dark with a cyan accent** and a **black app icon background** (`launcher_background_black = #000000`).
- **30-color Accent Picker** (`vector-app/src/main/res/values/colors.xml`):
  - Semantic/brand accents: `red (#FF0000)`, `vibecoder (#DE7356)`, `orange (#FF9800)`, `amber (#FFA000)`, `yellow (#FBC02D)`, `gold (#CFB53B)`, `lime (#C0CA33)`, `green (#8BC34A)`, `greendark (#4CAF50)`, `element (#0DBD8B)`, `teal (#008577)`, `turquoise (#00C1C1)`, `cyan (#00BCD4)`, `bluelight (#03A9F4)`, `blue (#2196F3)`, `denim (#1560BD)`, `indigo (#5C6BC0)`, `purple (#673AB7)`, `carnation (#FB83B2)`, `pink (#E91E63)`, `lava (#B20120)`, `peach (#FDBA74)`, `slate (#64748B)`, `rose (#FB7185)`, `magenta (#EC4899)`, `violet (#8B5CF6)`, `lavender (#A78BFA)`, `periwinkle (#6366F1)`, plus monochrome `white (#FFFFFF)` and `black (#000000)`.
- **Monochrome accent semantic split** (`library/ui-styles/src/main/res/values/colors.xml`):
  - `vctr_accent`: foreground color (tints text/icons; flips for contrast on monochrome accents).
  - `vctr_accent_fill`: literal fill for buttons/badges/send button.
  - `vctr_content_on_accent`: foreground drawn over `vctr_accent_fill`.
- **SchildiChat Theme & Bubble Tokens** (`library/ui-styles/src/main/res/values/colors_sc.xml`):
  - Three dark/light families: Light / Dark / Pure Black (`background_black_sc = #FF000000`; black-theme bubbles: incoming `#FF161616`, outgoing `#FF0D0D0D`).
  - Dark surfaces: `background_sc (#FF303030)`, `background_dark_sc (#FF212121)`, `background_floating_sc (#FF424242)`, `background_sc_bright (#FF616161)`.
  - Light surfaces: `background_sc_light_bright (#FFFFFFFF)`, `background_sc_light (#FFFAFAFA)`, `background_sc_light_secondary (#FFEEEEEE)`, `background_sc_light_toolbar (#FFF5F5F5)`.
  - Text foregrounds: Dark primary `#FFFFFFFF`, secondary `#B3FFFFFF`, tertiary `#80FFFFFF`; Light primary `#DE000000`, secondary `#8A000000`, tertiary `#4C000000`.
  - Dividers: Dark `#1FFFFFFF`, Light `#1F000000`.
  - Unread badges: `vctr_unread_background` + `vctr_unread_text` (accent in SC themes, notice color in Element themes).
  - 8 deterministic MXID user colors: `#4189C9`, `#AA43A7`, `#48A188`, `#B3526D`, `#BE6A31`, `#299EA0`, `#5C57DF`, `#69A011`.
  - Power-level name colors: PL 100 `#F44336`, 95 `#FF5722`, 51 `#03A9F4`, 50 `#2196F3`, 1 `#CDDC39`, 0 `#8BC34A`.
- **Bubble & Shape Customization**:
  - Opt-in bubbles (None / Both sides / Same side), configurable corner radius, optional tail, accent tinting of own bubbles, inline timestamps (and overlay timestamp pill `#80000000` bg / `#FFFFFF` fg on media).
  - 13 static avatar shapes (circle, rounded, triangle, semicircle, rhombus, polygons up to decagon) + 35 animated 3D avatar shapes.
  - 18 syntax-highlighting code block palettes across 192 languages (Element, SchildiChat, Gruvbox, Catppuccin, Dracula, Solarized, etc.), applied to code blocks and inline code.

### 1.2 Room List & Navigation Layout
- **Sectioned Room List** (`RoomListSectionBuilder.kt`, `HomeRoomListViewState.kt`):
  - Custom user-defined named sections that sync via account data (`m.com.favourite`, custom `u.*` tags). Sections can be created, renamed, reordered, and removed in place; collapsed state is remembered.
  - Sidebar/Drawer super-filters: **All Chats**, **People/DMs**, custom **Spaces**, **Invites**, **Watching** (`/watch` live read-only rooms without joining), **Historical** (retained read-only rooms after kick/ban).
  - Combined people+rooms Overview mode option; toggleable spaces drawer replacing bottom custom spaces view.
  - Per-row density: rounded-square avatar (spaces) vs circle (people) vs hashed-color letter tile, bold room title, single-line dimmed preview (with unified `"Message redacted"` + trash glyph for redacted messages in previews), relative timestamp, unread count pill or unread dot, typing indicator, offline/presence dot, per-room mute/sync-disabled icon.
  - Quick actions bottom sheet per chat row (mark read/unread via MSC2867, pin/mute, leave, stop watching).
  - **Settings row geometry**: Settings rows do **not** reserve an empty icon column, so label text aligns symmetrically from left and right edges.
- **Search & Filtering**:
  - Local event index (including encrypted rooms) supporting structured query operators: `from:`, `mentions:`, `has:(image|video|audio|file|sticker|poll|link)`, `before:`, `after:`, and `"quoted exact substring"`.
  - As-you-type filter suggestion chips; `from:` and `mentions:` complete from room members as inline mention pills; search results carry full timeline long-press actions.
  - Settings screens carry a per-screen search filter with section jump.

### 1.3 Timeline Layout & Message Anatomy
- **Classic Composer-First Room Header**: Room avatar, title, topic/member subtitle (tappable pills for MXIDs/aliases), search, overflow; top banners for invite preview (Accept/Decline), historical room ("removed by X: reason"), tombstone/upgrade, identity-change warning, failed-sending reasons, or hidden-history notice (`TimelineHistoryStartItem`).
- **Message Row Structure**:
  - Grouped consecutive sender runs (avatar + sender name on first message; compact vertical spacing on continuations; timestamp inline in bubble or trailing on last of group).
  - Reply/forward attribution header above message body: colored left rule matching sender accent, compact single-line `"Replying to Alice"` mode option (shrinks bar above composer), media thumbnail preview inside replies, redacted parent displays greyed out `"Message redacted"`.
  - Rich Markdown/HTML rendering: tables with no-wrap toggle, blockquotes, greentext (`>`, option to send blockquotes as greentext, multi-line `<<< ... >>>`), spoilers, underline `__x__`, strikethrough `~~x~~`, subscript `~x~`, superscript `^x^`, description lists (`<dl>/<dt>/<dd>`), Misskey color tags `$[fg.color=#ff0000 text]` / `$[bg.color=0f0 text]`, `/me` emote italic styling, code blocks (language label, syntax highlight palette, tap-to-copy, selection locked to code block on long-press), and inline code.
  - Typed-out mentions become pills automatically (`@user:server`, `#room:server`, `@room`); backspace into pill explodes it back to editable text; copying pill puts raw ID; leading `\` or code block keeps literal (MSC3952).
  - **RLO Spoofing Protection**: Hostile Unicode bidi overrides (U+202A–U+202E, U+2066–U+2069) render as visible placeholder boxes in names, messages, pills, and room titles; legitimate RTL text is untouched.
  - Reactions row (compact or full, quick-reactions synced via account data, freeform text/shortcode/mxc reactions), edited marker, gray key-backup shield / red encryption-warning shield (hideable), send status icons.
  - Media: Blurhash placeholders, gallery grids (MSC4274) with caption underneath, spoiler media blur toggle, animated image badge (MSC4230), inline audio metadata card (title/artist/album/artwork + waveform seek/speed/pitch).
  - Polls (MSC3381): tappable retract, live tally updates on redaction, long-press answer to view voters.
- **Navigation & Scroll Ergonomics**:
  - **Floating date pill** at top of timeline showing active day while scrolling, fading out when idle.
  - **Steady jump-to-message** (`ScrollAnchorMath.kt`): scrolls target to vertical center and holds anchor while older events/previews load and decrypt.
  - **Jump to bottom / unread**: optional "Hide Jump to Unread" mode that marks room read upon reaching bottom.
  - **Swipe actions**: configurable short and long swipe left/right per direction (Reply, Edit, Copy, React, Forward, Delete), global or per-room.
  - **Multi-select mode**: bulk copy, forward (MSC4553 framing), redact/delete; room export to image/animated WebP/HTML/JSON.

### 1.4 Composer Layout (Classic Flat Design)
Voyage defaults to the **Classic Flat Composer** (`PlainTextComposerLayout.kt`):
- Horizontal divider separating timeline from composer bar.
- No rounded container box; bare `+` attachment button on left, flat text input with horizontal scrolling/growth up to cap, emoji toggle outside the text box, accent-colored glyphs, plain paper-plane send button on right.
- **Compact reply/edit bar** above composer: single line `"Replying to Alice"` / `"Editing message"` with close `x` (optional avatar/preview).
- **Full-width sliding autocomplete panel** (`/`, `@`, `#`, `:`): slides out from behind the composer, spans full width, displays 3 separated rows at a time (chat list rows or pill chips); `@`-mentions sorted by per-room **frecency** (backed up to account data); MSC4391 bot commands integrated into `/` list with usage hint; `/` list includes sed substitution (`s/old/new/`), `/me`, `/watch`, `/unwatch`, `/jumpto`, `/blockquote`, `/greentext`, `/html`, `/translate`, `/raw`, `/serverinfo`, etc.
- **Attachment preview & editor pipeline**: caption input on preview screen, crop/rotate/censor-box image editor, filmstrip video trimmer (lossless re-wrap when keyframe-aligned), waveform audio trimmer, EXIF/GPS lossless metadata stripping (JPEG/PNG/WebP) and filename randomization options.
- **Voice/audio persistent bar**: `MiniPlayerBar`-style persistent audio bar + full controls popup (playlist picker, loop, seek, 0.1x–3x speed, pitch hold/follow).

---

## 2. `j4niwzis/mux` + `MaurerAnton/progressive-radio` + `progressive-chat` C++26 Build & Stack Blueprint

### 2.1 Compiler, Standard, and CMake Module Rules
All three repositories share a strict C++26 module-only discipline (`CODE_STYLE.md` in `mux` and `progressive-radio`):
- **Compiler**: Clang 23 (`clang`/`clang++`). With `libstdc++`, requires Clang >= **23.1.4** (workaround for imported module range-adaptor `operator|` bug); `libc++` has no such issue.
- **Build system**: CMake **>= 4.2** (`4.3.4` / `4.4.4` used across `progressive-radio` and `mux`), Ninja generator.
- **CMake `import std` gate** (`cmake/import-std.cmake`, included **before** `project()`):
  - CMake >= 4.4: `set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD "f35a9ac6-8463-4d38-8eec-5d6008153e7d")`
  - CMake 4.3: `set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD "451f2fe2-a8a2-47c3-bc32-94786d8fc91b")`
  - CMake 4.2: `set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD "d0edc3af-4c50-42ea-a356-e2862fe7a444")`
  - `set(CMAKE_CXX_MODULE_STD 1)`
  - `set(CMAKE_CXX_STANDARD 26)`, `CMAKE_CXX_STANDARD_REQUIRED ON`, `CMAKE_CXX_EXTENSIONS OFF`.
- **Mandatory Unified Module Flags** (avoiding Clang 23 BMI crashes and std duplication):
  - `CMAKE_INTERPROCEDURAL_OPTIMIZATION OFF` (and `_RELEASE OFF`).
  - `-fno-modules-reduced-bmi` for `CXX` in non-Release builds (prevents Clang 23 infinite recursion over local classes in deduced return types; note `progressive-chat` warns that removing it even in release produced a crashing binary, so keep full BMIs or verify carefully).
  - Unified `CONSTEXPR_STEPS=300000000` across `ALEF`, `KNOT`, `SPLICE`, `MUX`/`PCHAT`/`PRADIO` + `-fno-experimental-new-constant-interpreter` for Clang >= 23. Apply identically to **every** module target in the build tree via a recursive `targets_under()` loop so exactly one `std` BMI is synthesized.
  - Builds use `Debug` + `-O3 -g` (or `-O3 -g0`) on CI/desktop, or `Release` on iOS/macOS/Windows with verified BMI flags.
- **Style Rules (`CODE_STYLE.md`)**:
  - Modules only (`export module foo;`, partitions `:bar`, implementation units `module foo;`). No project headers; third-party C headers only in global module fragment (`module; ...`).
  - Typed boundary deserialization (read JSON/XML/protocol once into structs/enums/variants at boundary; use `knot` / `chevron`; no string branching past boundary; no `std::function` or function pointers in release builds; dispatch via `spl::variant` + `spl::overloaded` / ADL overloads; ranges pipelines over hand-written push loops; no `reinterpret_cast`).

### 2.2 Exact Pinned Dependency Matrix (`cmake-everywhere`)
All external libraries are resolved through `cmake-everywhere` (`cmake/get_cme.cmake` + `cme_declare_port` / `cme_find_package` / `cme_options`):

| Port / Component | Repository / Source URL | Exact Pinned Commit / Version | Notes & Patches |
|---|---|---|---|
| `cmake-everywhere` | `j4niwzis/cmake-everywhere` | `v0.2.77` (`SHA256=5f1a7dec38903ab7f7698c6e5a5e73b37da8cb94b1ee3640fb74c07bedae5bb6`) | `mux` & `progressive-radio`; `progressive-chat` still on `v0.2.53` (`bbbbeb64...`) — adopt `v0.2.77`. |
| `splice` | `j4niwzis/splice` | `477464d7aa200fec2aebce5daed40a6dbcbb07b1` (`v0.4.3`, GPL-3.0-only) | `progressive-radio` lockfile pin (includes `spl::remapped`). `progressive-chat` pins `3197b7cc3a4656916d09b4a49454a43b9bff5556`. Declare before `alef`/`knot`/`skiff`. |
| `skiff` | `j4niwzis/skiff` | `8ca3e9ec27356592186070be9db17f0de4cc96c6` (`v0.1.0`, AGPL-3.0-only) | `mux` & `progressive-radio` pin; `progressive-radio` applies `skiff-scroll-at-end.patch`. `progressive-chat` pins `4ed6367b24f8d7d67b6b9b3afc62d15732cff5a0`. |
| `skiff-widgets` | `j4niwzis/skiff-widgets` | `eb795f57c2399c0b9ef8cb6075c4e3e75c8e7baa` (`v0.1.0`) | Matches `skiff` `8ca3e9e...`; `progressive-chat` pins `d1bcbf6288b34fa58e1e8f4cfb12ea582080130a`. |
| `skiff-framework` | `j4niwzis/skiff-framework` | `2d3dc66e8aa666971324661bd932b4a5d92f3700` (`v0.1.0`) | `progressive-radio` patches: `skiff-framework-script-fonts.patch`, `skiff-window-full-redraw.patch`. `progressive-chat` pins `3b32853da648774e44087d4343ca42c75283b8cd`. |
| `knot` | `j4niwzis/knot` | `b40e838e9b39a1c49740f0bf49d0c942e27bf78f` | Typed/streaming JSON reader/writer. |
| `alef` | `j4niwzis/alef` | `fffad9b65df34a79a38acea67555e6e6c5ce30a9` (`v0.1.1`) | Unicode text shaping/layout/collation. |
| `chevron` | `j4niwzis/chevron` | `e0bf8985c23d0de5d20d1581244210ddac602c86` (`v0.2`) | Streaming XML/HTML reader (`dialect::html`, `spl::remapped`). |
| `tern` | `j4niwzis/tern` | `93ea4ac61084b22f0456ddfde5c57d73eccb7c4b` | XMPP protocol library (`mux`). |
| `cairn` | `j4niwzis/cairn` | `3bbd27d5f24b485b436910f7a4a9b86ddb94f857` | Sans-IO IRC protocol library (`mux`). |
| `loom` | `j4niwzis/loom` | `7eb30e29dbc93cf36626428463f7eaaa738a8fdb` (`v0.1.1`) | Matrix protocol library (`mux`; optional `crypto`/`calls`/`push` components; `vodozemac` via Cargo). |
| `sdl3` | `j4niwzis/SDL` | `91c08de87b43fdecc824464fcce15499ccbc7101` (`v3.5.0`, Zlib) | Custom fork carrying `SDL_ANDROID_NATIVE_ACTIVITY` (`SDL3/SDL_nativeactivity.h`) and `build-scripts/native-activity/dex` (`sdl-native-dex`). `progressive-radio` adds `sdl-android-volume-keys.patch`. |
| `skia` | `google/skia` | tag `153`, commit `9d07e5bad9e3e21da2426946e589daa647218271` | Archive `SHA512=9c1682194e671dd49eb1131f61bd6a1d48cd32f41f8df77b26d93a65092cd2c8f5c52d3101afc804b303537c2277bc1ba46deb9ac047b2132d59c28b3e6edd18`. GN build. |
| `wuffs-sources` | `google/wuffs-mirror-release-c` | `e3f919ccfe3ef542cfc983a82146070258fb57f8` (`0.3.0`) | Image decoding backend for Skia. |
| `minimal-android-ndk.cpp` | `j4niwzis/minimal-android-ndk.cpp` | `517d2f85f613dc07c71b98bad79e424a46e1a4c3` | Source-built NDK from AOSP `android-14.0.0_r75` (`bionic`, `frameworks/native`, `frameworks/base`, `av`, `wilhelm`, `logging`, `nativehelper`) with Clang 23 + `libc++.modules.json` + `framework-res.apk` + `apksigner.jar`. |
| `agora-core` | `MaurerAnton/agora` `core/` | snapshot `fe2821cc` | Vendored under `ports/agora-core` in `progressive-chat` (tokenizers `o200k_base.tiktoken`, `ChatDao`, provider request/stream codecs, sandbox, backup, MCP). |
| OpenSSL | `openssl/openssl` | `3.5.8` (`SHA256=a8f84a39...`) | iOS uses `no-asm`, `ios64-xcrun`, `no-shared`; Android uses `openssl-android-getentropy.patch`. |
| Audio codecs | `minimp3`, `faad2` (`2.11.4`), `flac` (`1.4.3`), `opus` (`1.5.2`), `ogg`, `vorbis` (`1.3.7`) | Pinned in `progressive-radio/cme-lock.json` | AAC uses platform codecs (MediaCodec / AudioToolbox / Media Foundation / browser `<audio>`; FAAD2 on Linux desktop). |

### 2.3 Skiff Build Options & Component Selection
- `skiff` components: `fontmgr-directory`, `text-shaping`, `png`, `jpeg`, `gif`, optionally `gl`, `webp`. **Important**: leave `webp` off unless `webpmux` is available (system `libwebp` port links decode/encode only).
- `cme_options(skiff "SKIFF_WEB ON" "SKIFF_EMSCRIPTEN_THREADS ON" "SKIFF_WEB_DOM memory")` for Emscripten; `SKIFF_UI OFF` for headless/CLI builds.
- `cme_options(skiff-framework "SKIFF_FRAMEWORK_APP OFF" "SKIFF_FRAMEWORK_SITE OFF" "SKIFF_FRAMEWORK_WINDOW ON" "SKIFF_FRAMEWORK_PAGE OFF")`.
- **Web (Emscripten) build**:
  - `emcmake cmake -G Ninja -DCMAKE_C_FLAGS="-pthread -msimd128" -DCMAKE_CXX_FLAGS="-stdlib=libc++ -fexceptions -pthread -msimd128" -DCMAKE_CXX_COMPILER_CLANG_SCAN_DEPS=.../clang-scan-deps -DCMAKE_CXX_STDLIB_MODULES_JSON=.../libc++.modules.json`.
  - Link flags: `-fexceptions -pthread -sASYNCIFY -sASYNCIFY_STACK_SIZE=2097152 -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=134217728 -sSTACK_SIZE=4194304 -sPTHREAD_POOL_SIZE=6 -sEXIT_RUNTIME=0 -sFORCE_FILESYSTEM=1 -sFETCH -lidbfs.js -sENVIRONMENT=web,worker -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=createProgressiveChat "-sEXPORTED_RUNTIME_METHODS=ccall,UTF8ToString" "-sEXPORTED_FUNCTIONS=_main,_malloc,_free,_skiff_web_event"`.
  - Service worker (`web/worker.js`) injects COOP/COEP headers for SharedArrayBuffer + `pthread`.
- **Desktop (Linux / macOS / Windows)**:
  - Linux: Clang 23 `-stdlib=libc++`, `RPATH='$ORIGIN'`, ship `libc++/libc++abi/libunwind` beside binary.
  - macOS: Homebrew LLVM 23 + CMake 4.4.4 + Ninja + GN; `-stdlib=libc++ -D_LIBCPP_DISABLE_AVAILABILITY -nostdinc++ -isystem $llvm/include/c++/v1`, `-nostdlib++` static link `libc++.a libc++abi.a`, `PKG_CONFIG_EXECUTABLE=/usr/bin/false`, `-DCME_SYSTEM=NEVER`.
  - Windows: `llvm-mingw` (`20261202` UCRT) for `x86_64` and `arm64`, `-pthread -DSK_ALWAYS_INLINE=inline`, `CMAKE_CXX_STDLIB_MODULES_JSON` from llvm-mingw.

---

## 3. Quasi-Multi-Window Manager (`pchat.wm`) & Progressive Ecosystem Integration

### 3.1 `progressive-radio` Module Decomposition (Integration Surface)
`MaurerAnton/progressive-radio` cleanly separates logic from rendering:
- `pradio.core` (model, `AppSettings`, `LibraryState`, `Station`, `TrackMeta`, `PlaybackState`, `NavTab`, playlist, DSP, fingerprint vault).
- `pradio.net` (streaming HTTP/TLS, radio-browser.info directory, LLM agent client, TTS remote).
- `pradio.audio` (decoders, playback engine with PCM tap, station prober, TTS announcer).
- `pradio.ui` (`:metrics`, `:icons`, `:components`, `:now_playing`, `:favorites`, `:explore`, `:ai_monitor`, `:settings`, `:window`):
  - `RootView`, `MainColumn`, `InputBar`, `MiniPlayerBar`, `SnackbarBanner`, `AppWindow`.
  - `WindowScene = skiff::scene::Scene<RootView>`; `sync(ViewState)`; `next_wake_ms()` adaptive repaint cadence (`16ms` dirty, `95ms` active visualizer, `250ms` loading, `1000ms` playing, `infinity` idle).
  - All UI interactions are emitted as typed structs into `pradio.app::RequestQueue` (`pradio.app.requests`: `PlayStation`, `PlayDirectStation`, `StopPlayback`, `ToggleMute`, `SetVolume`, `AdjustVolume`, `SearchDirectory`, `SelectFolder`, `ReplayHistoryEntry`, etc.).
- `pradio.app` (`requests`, `faces`, `controller`, `program`): `Controller` drains `RequestQueue`, updates `ViewState`, pushes to `AppWindow::sync()`, and supports `set_keyboard_open(bool)`, `resized(w, h)`.

**Direct Embedding Strategy for Progressive Radio Applet**:
1. Link `pradio_core`, `pradio_net`, `pradio_audio`, and refactored `pradio.ui.embed` (the widget partitions `:metrics`, `:icons`, `:components`, `:now_playing`, `:favorites`, `:explore`, `:settings` without `:window`'s root `AppWindow` or `SDL` window ownership).
2. `RadioApplet` owns a `pradio::app::Controller` (in headless/embedded mode: no `SDL_CreateWindow`, shares the host app's audio output callback and TTS/voice mixer) and mounts `pradio::ui::NowPlayingPane` / `FavoritesPane` / `ExplorePane` / `SettingsPane` directly as a `skiff::scene::Node` subtree inside the WM pane.
3. Theme bridge: map `pchat.theme` (Voyage dark/light/black + accent) into `pradio::theme::Paints` and `skiff::widgets::Theme` so the embedded radio inherits the active Material 3/Voyage surface, accent, and text colors seamlessly.
4. Wake scheduling: WM queries each applet's `wake_in_ms()` and schedules frame ticks at `min(home_controller.next_wake_ms(), radio.next_wake_ms(), ...)`.

### 3.2 `WorkspaceApplet` C++26 Concept & Interface (`pchat.wm`)
To keep CRC/CODE_STYLE compliance (no `std::function`, no virtual inheritance erasure in release builds, typed data-driven events, `spl::variant` dispatch), define `WorkspaceApplet` as a **structural C++26 concept** plus a concrete `AppletNode` wrapper or `spl::variant` of concrete applet types:

```cpp
// SPDX-License-Identifier: AGPL-3.0-only
export module pchat.wm.applet;

import std;
import splice;
import skiff.scene;
import skiff.paint;
import pchat.wm.rect;

export namespace pchat::wm {

struct PaneId {
  std::uint64_t value = 0;
  bool operator==(const PaneId&) const = default;
  auto operator<=>(const PaneId&) const = default;
};

struct AppletContext {
  PaneId pane;
  Rect viewport;          // logical px available after WM chrome (tab bar/header)
  Insets safe_area;       // device safe area (notch/status/home indicator)
  Insets keyboard;        // IME occluded rect
  float dpr = 1.0f;       // backing scale
  bool focused = false;   // active WM pane
  bool visible = true;    // false if minimized/backgrounded (audio may still run)
  skiff::widgets::Theme* theme = nullptr;
  skiff::platform::dialogs::dialogs* dialogs = nullptr;
};

// Typed lifecycle and input commands delivered to applets.
struct ResizeEvent { float width; float height; float dpr; };
struct FocusEvent { bool focused; };
struct VisibilityEvent { bool visible; };
struct BackPressEvent {};
struct CloseRequestEvent {};
struct DeepLinkEvent { std::string uri; };
struct CommandPaletteEvent { std::string query; };

using AppletEvent = spl::variant<
    ResizeEvent,
    FocusEvent,
    VisibilityEvent,
    BackPressEvent,
    CloseRequestEvent,
    DeepLinkEvent,
    CommandPaletteEvent
>;

// Dedicated header/tab metadata.
struct AppletDescriptor {
  std::string_view id;           // e.g. "chat.room", "agent.session", "radio"
  std::string_view title;        // display title (or dynamic room/session name)
  std::string_view icon_key;     // skiff icon key
  bool closable = true;
  bool singleton = false;        // e.g. single radio player or file tree per workspace
  bool allows_multiple = true;   // e.g. multiple chat rooms / agent sessions
};

// Structural concept satisfied by every built-in applet.
template <class A>
concept WorkspaceApplet = requires(A& a, const A& ca, AppletContext& ctx, const AppletEvent& ev) {
  { a.descriptor() } -> std::convertible_to<AppletDescriptor>;
  { a.title() } -> std::convertible_to<std::string_view>;
  // Mount the applet's skiff subtree inside its pane viewport.
  { a.mount(ctx) } -> std::same_as<void>;
  // Receive WM lifecycle/DPI/IME/visibility/deep-link events.
  { a.on_event(ev) } -> std::same_as<void>;
  // Produce a pointer to the root skiff node (owned by applet) for the WM scene.
  { a.root_node(ctx) } -> std::same_as<skiff::scene::Node*>;
  // Pump background work/requests (called on WM tick).
  { a.tick(ctx) } -> std::same_as<void>;
  // Keep-alive scheduling: std::numeric_limits<double>::infinity() when fully idle.
  { ca.wake_in_ms() } -> std::same_as<double>;
  // Persistence: serialize/restore applet-specific session state via knot JSON.
  { ca.save_state() } -> std::convertible_to<std::string_view>;
  { a.restore_state(std::string_view{}) } -> std::same_as<void>;
  // Tab badge / status (unread count, running spinner, audio playing indicator).
  { ca.status_badge() } -> std::same_as<AppletBadge>;
};

}  // namespace pchat::wm
```

#### Built-in Applet Implementations
1. **`ChatRoomApplet`** (`pchat.ui.room`): Bind to `(account_id, protocol, room_id)`. Provides Voyage-style flat composer, sliding `/ @ # :` suggestions, message timeline with floating date pill, steady jump anchor, syntax-highlighted code blocks, reactions, threads, search. Works identically for Matrix (`loom`), IRC (`cairn`), XMPP (`tern`), and local/encrypted rooms.
2. **`RoomListApplet`** (`pchat.ui.roomlist`): Voyage-style custom sections (`All Chats`, `People`, `Spaces`, `Invites`, `Watching`, `Historical`, plus custom user tags), quick filter pills, unread badges, presence indicators, drag-reorder sections. Clicking a room opens/focuses a `ChatRoomApplet` in the active (or split) pane.
3. **`AgentSessionApplet`** (`pchat.ui.agent`): Agora/mux-style LLM agent workspace bound to `agora-core` conversation/run state: streaming thinking blocks, collapsible tool-call cards (shell, file edit, search, MCP, `ask_user`), approval buttons, token/cost meter, model/context-budget bar, branch/regeneration tree.
4. **`TerminalApplet`** (`pchat.ui.terminal`): Embedded PTY/subprocess terminal (`forkpty`/`openpty` on POSIX; ConPTY on Windows; local virtual sandbox on iOS/Android) with ANSI/VT100 parser, scrollback ring buffer, monospace HarfBuzz/Skia glyph grid, soft-keyboard modifier row (Esc/Ctrl/Alt/Tab/Arrows), and resize propagation (`TIOCSWINSZ`).
5. **`DiffViewerApplet`** (`pchat.ui.diff`): Unified and side-by-side diff viewer built on `skiff.nodes.scroll` + `alef` + 192-language syntax highlighter (reusing Voyage/mux code-block palettes: Gruvbox, Catppuccin, Dracula, Solarized, etc.), inline hunk expansion, file jump sidebar, and "Apply/Reject" hooks for agent edits.
6. **`FileTreeApplet`** (`pchat.ui.filetree`): Lazy-expanded directory tree over local/sandbox/remote workspaces, git status dots, recent files, filter box; clicking a file dispatches an open-event to a DiffViewer or editor pane (or splits beside the current pane).
7. **`RadioApplet`** (`pchat.ui.radio`): Embedded `pradio.ui` subtree (`NowPlayingPane`, `FavoritesPane`, `ExplorePane`) + shared `pradio::app::Controller` + audio engine; supports compact mini-player tab and full-pane mode; wakes every 95ms only while visualizer is visible.
8. **`BrowserApplet`** (`pchat.ui.browser`, future): Pure C++/Skia embedded web view surface (e.g., `skiff.web` or custom layout/DOM view for docs/local previews), and on desktop optionally hosts an OS-native/IPC child view surface for full Chromium/WebKit compatibility; shares the same `WorkspaceApplet` lifecycle.

### 3.3 `pchat.wm` Binary Split Tree & Quasi-Multi-Window Model
Because the WM is rendered entirely inside a single SDL3 + Skia surface, it is **OS-independent** and behaves identically on iPadOS (Stage Manager, Split View, Slide Over), iOS landscape, Android phones/tablets/foldables, Desktop, and Web.

#### Data Model (`pchat.wm.tree`)
```cpp
enum class SplitAxis : std::uint8_t { horizontal, vertical }; // horizontal = left|right, vertical = top|bottom

struct SplitRatio { float ratio = 0.5f; }; // clamped [0.1f, 0.9f], normalized siblings sum = 1.0

struct TabEntry {
  PaneId id;
  std::string kind;          // AppletDescriptor::id
  std::string title;
  std::string state_json;    // opaque applet persistence blob (knot JSON)
};

struct LeafPane {
  PaneId active_tab;
  std::vector<TabEntry> tabs;
  bool zoomed = false;       // pane maximized within its parent split tree
  bool show_header = true;
};

struct SplitNode {
  SplitAxis axis = SplitAxis::horizontal;
  std::vector<float> ratios; // size == children.size(), sums to 1.0
  // Recursive node: either LeafPane or SplitNode (using heap-allocated index arena or std::unique_ptr)
  std::vector<TreeNode> children;
};

using TreeNode = spl::variant<LeafPane, SplitNode>;

struct FloatingPane {
  PaneId id;
  Rect rect;                 // normalized or logical-px bounds
  bool pinned_corner = false;
  bool minimized = false;
  std::uint32_t z_order = 0;
  TabEntry tab;
};

struct WorkspaceLayout {
  std::string name;          // e.g. "Coding", "Radio + Chat", "Mobile Single"
  TreeNode root;
  std::vector<FloatingPane> floating; // PiP / floating overlay panes rendered above root
  PaneId focused;
  std::vector<std::string> quick_splits; // remembered split configurations per aspect class
};

struct WorkspaceManagerState {
  std::vector<WorkspaceLayout> layouts;
  std::size_t active_layout = 0;
  float divider_hit_slop_px = 10.0f; // enlarged for touch
  float min_pane_width_px = 200.0f;
  float min_pane_height_px = 150.0f;
  bool narrow_adaptive_tabs = true;  // auto-collapse split tree to tab bar when width < 640px
};
```

#### Layout & Interaction Grammar
- **Tiling Operations**:
  - `split_focused(axis, placement, new_tab)`: replace focused leaf with a `SplitNode` holding `[old_leaf, new_leaf]` in requested order (`left/right/top/bottom`).
  - `close_tab(pane, tab_id)`: remove tab; if leaf empty, collapse leaf and redistribute parent split ratios proportionally; if root becomes empty, spawn default navigator/chat pane.
  - `move_tab(src_pane, tab_id, dst_pane, index)`: drag tab chips between panes or onto pane edges (edge drop zones show translucent 20px accent highlight bar for left/right/top/bottom split preview).
  - `toggle_zoom(pane)` / `focus_pane(direction)`: maximize active pane within workspace; keyboard directional focus (`Ctrl+Alt+Arrows` / `Cmd+Option+Arrows`).
  - `equalize_splits()`: normalize ratios evenly across siblings.
- **Divider Dragging**:
  - Divider rendered as 1px hairline (`pchatter divider`) inside a 10px logical hit-box.
  - Pointer hover shows resize cursor (`↔`/`↕`) on desktop; on touch, immediate capture if down within slop.
  - Dragging updates `SplitNode::ratios` live while enforcing `min_pane_width_px` / `min_pane_height_px` for adjacent subtrees; double-tap/double-click divider resets to `0.5f`.
- **Tab Groups inside Panes**:
  - Compact top tab strip (28–32px) with favicon/applet icon, truncated title, unread/status dot, close `×`, plus `+` button opening an applet launcher popover (Chats, Agent, Terminal, Diff, Files, Radio, Browser).
  - Horizontal scroll/shift-wheel when tabs overflow; middle-click closes; drag-reorder tabs.
- **Floating / PiP Overlay Panes**:
  - Rendered on top of the tiled root in `z_order`.
  - Snap modes: free floating with drag header + bottom-right resize corner, or docked **Picture-in-Picture** corner (mini 320x200 card, e.g., Radio mini-player or live Terminal preview).
  - Tapping a floating pane raises `z_order`; collapse button shrinks to a 48px pill chip along screen edge.
- **Adaptive Narrow / Foldable / Landscape Rules**:
  - Breakpoint `< 640px` width (phone portrait): root split tree collapses visually into a tabbed bar preserving split topology in saved layout; `narrow_adaptive_tabs` displays top-level pane tabs + inner room tabs. Rotating phone to landscape (`>= 640px`) immediately restores the side-by-side split tree.
  - Foldable hinge (`DisplayCutout`/posture API): when vertical hinge detected in Android/UIKit, auto-snap main split divider to hinge bounds if within 48px.
  - iPadOS / Android tablet (`>= 768px`): persistent 2-pane or 3-pane tiling (`Navigator | Chat/Agent | Dedicated Tool/Radio/Terminal`).
- **Saved Workspaces**:
  - Named layouts persisted via `knot` JSON (`workspace_layouts.json`); built-in presets: `Chat Dense`, `Agent Coding` (`Files | Agent | Terminal/Diff`), `Radio Lounge` (`Rooms | Chat | Radio PiP`), `Focus Single`.
- **Input & Shortcuts**:
  - Desktop: `Ctrl/Cmd+\` vertical split, `Ctrl/Cmd+Shift+\` horizontal split, `Ctrl/Cmd+W` close tab, `Ctrl/Cmd+T` applet launcher, `Ctrl/Cmd+1..9` switch tab in focused pane, `Ctrl/Cmd+Alt+Arrows` move focus, `Ctrl/Cmd+Shift+Enter` zoom pane, `Ctrl/Cmd+[ / ]` cycle tabs.
  - Touch gestures: drag divider with touch slop; two-finger pinch on empty gutter to resize split; long-press tab for Move/Split/Float/PiP menu.

---

## 4. Pure C++26 iOS/iPadOS 15+ & Android API 24+ (Zero-Java DEX) Technical Blueprint

### 4.1 iOS / iPadOS 15.0+ arm64 (SDL3 + Skia/Metal + skiff + Minimal Obj-C++ Bridge)
Building on the proven patterns in `progressive-radio` (`cmake/ios.cmake`, `.github/workflows/ios.yml`) and `progressive-chat`'s `ios-first-run` branch (which cross-compiles on Linux against Apple SDK via `ld64.lld-23` + stubs `__isPlatformVersionAtLeast`):

#### 1. Toolchain & Static LLVM 23 `libc++` (`std.cppm` / `std` module)
Apple's stock Xcode Clang lacks a C++26 `std.cppm` module (`Apple does not ship std.cppm` confirmed in `ios-first-run` workflow). Build static `libc++.a` + `libc++abi.a` + `libc++.modules.json` from LLVM 23 runtimes for `arm64-apple-ios15.0`:
```bash
cmake -S llvm-project/runtimes -B build-libcxx-ios -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_SYSTEM_NAME=iOS \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0 \
  -DCMAKE_OSX_SYSROOT="$(xcrun --sdk iphoneos --show-sdk-path)" \
  -DCMAKE_C_COMPILER="$LLVM23/bin/clang" \
  -DCMAKE_CXX_COMPILER="$LLVM23/bin/clang++" \
  -DCMAKE_C_FLAGS="-arch arm64 -miphoneos-version-min=15.0 -isysroot $SDK" \
  -DCMAKE_CXX_FLAGS="-arch arm64 -miphoneos-version-min=15.0 -isysroot $SDK" \
  -DCMAKE_INSTALL_PREFIX="$LIBCXX_IOS" \
  -DLLVM_ENABLE_RUNTIMES="libcxx;libcxxabi" \
  -DLLVM_INCLUDE_TESTS=OFF \
  -DLIBCXX_CXX_ABI=libcxxabi \
  -DLIBCXX_ABI_NAMESPACE=__pchat \
  -DLIBCXX_ENABLE_SHARED=OFF \
  -DLIBCXX_ENABLE_STATIC=ON \
  -DLIBCXX_ENABLE_ABI_LINKER_SCRIPT=OFF \
  -DLIBCXX_ENABLE_VENDOR_AVAILABILITY_ANNOTATIONS=OFF \
  -DLIBCXX_INSTALL_MODULES=ON \
  -DLIBCXX_INCLUDE_BENCHMARKS=OFF -DLIBCXX_INCLUDE_TESTS=OFF \
  -DLIBCXXABI_ENABLE_SHARED=OFF -DLIBCXXABI_ENABLE_STATIC=ON \
  -DLIBCXXABI_USE_LLVM_UNWINDER=OFF -DLIBCXXABI_INCLUDE_TESTS=OFF
```

#### 2. CMake Cross-Compilation Flags for iOS 15 arm64
- Discover `CXX_STDLIB_MODULES_JSON` from `find -L "$LIBCXX_IOS" -name 'libc++.modules.json'`.
- Core CMake flags:
  ```cmake
  -DCMAKE_BUILD_TYPE=Release
  -DCMAKE_SYSTEM_NAME=iOS
  -DCMAKE_OSX_ARCHITECTURES=arm64
  -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0
  -DCMAKE_OSX_SYSROOT="${SDK}"
  -DCMAKE_SYSTEM_PROCESSOR=arm64
  -DCMAKE_C_COMPILER="${LLVM23}/bin/clang"
  -DCMAKE_CXX_COMPILER="${LLVM23}/bin/clang++"
  -DCMAKE_C_FLAGS="-arch arm64 -miphoneos-version-min=15.0 -isysroot ${SDK}"
  -DCMAKE_CXX_FLAGS="-arch arm64 -miphoneos-version-min=15.0 -isysroot ${SDK} -stdlib=libc++ -D_LIBCPP_DISABLE_AVAILABILITY -nostdinc++ -isystem ${LIBCXX_IOS}/include/c++/v1"
  -DCMAKE_EXE_LINKER_FLAGS="-arch arm64 -miphoneos-version-min=15.0 -isysroot ${SDK} -nostdlib++ ${LIBCXX_IOS}/lib/libc++.a ${LIBCXX_IOS}/lib/libc++abi.a"
  -DCMAKE_CXX_STDLIB_MODULES_JSON="${JSON}"
  -DCMAKE_INTERPROCEDURAL_OPTIMIZATION=OFF
  -DCME_SYSTEM=NEVER
  ```
- **Sanitize imported targets** (`pradio_sanitize_ios_targets` in `cmake/ios.cmake`): strip duplicate `-arch arm64` and `-isysroot <sdk>` from third-party ports (OpenSSL, libjpeg-turbo, SDL, Skia) that clash after CMake token deduplication.
- **SDL3 iOS options**: `SDL_SHARED OFF`, `SDL_STATIC ON`, `SDL_INSTALL OFF`, `SDL_VULKAN OFF`, `SDL_CAMERA OFF`, keep `SDL_METAL ON` (and `SDL_OPENGL OFF` if targeting pure Metal backend; fallback to Skia software `SkSurfaces::Raster` if Metal device unavailable). Note: `common_main` in SDL3 includes `src/main/generic/SDL_sysmain_callbacks.c` / UIKit lifecycle bridge (`SDL_main` / `UIApplicationMain`); alternatively integrate SDL3 via `SDL_main_callbacks()` from our minimal Obj-C++ host so we fully control `UIApplicationDelegate`, safe area, IME, and scene lifecycle.
- **Skia + skiff on iOS/Metal**:
  - Configure `skiff` with `fontmgr-directory`, `text-shaping`, `png`, `jpeg`, `gif`, and Metal/GL component; link CoreGraphics `CGColorSpace`/CoreText/CoreFoundation for system font resolution (`/System/Library/Fonts` + bundle `assets/*.ttf` fallback).
  - Skia Metal backend (`GrDirectContext::MakeMetal`, `GrBackendTexture` backed by `CAMetalLayer`'s `nextDrawable.texture`) presents directly from the C++26 render loop without an Apple UI toolkit rewrite. If `PCHAT_GL=OFF` or software fallback is forced, upload `SkBitmap` via `CGImage`/`CALayer`/`MTLTexture`.

#### 3. Minimal Objective-C++ Platform Bridge Surface (`src/ios/ios_platform.mm`)
Keep Obj-C++ scope strictly limited to OS APIs and expose a pure C/C++-callable bridge to the C++26 modules:
1. **Window & Display Host**:
   - `UIApplicationDelegate` + `UIWindow` + `PCHostViewController` with `CAMetalLayer` / SDL window view; passes `contentScaleFactor`, `bounds`, and `safeAreaInsets` (top/bottom/left/right) on orientation, Stage Manager resize, Split View, and Slide Over transitions.
   - Emits `NSNotificationCenter` observers for `UIKeyboardWillChangeFrameNotification` / `UIKeyboardWillHideNotification` with animation duration/curve and keyboard frame height so `pchat.wm` smoothly shrinks/relayouts the active pane and scrolls the focused composer.
2. **Hardware Keyboard, Soft IME & Text Input (`UIKeyInput` / `UIKeyCommand`)**:
   - `UIResponder` conformance implementing `UIKeyInput` (`insertText:`, `deleteBackward:`, `hasText`) and `UITextInput` traits / marked text handling for CJK/accented Pinyin/dictation popups; forwards UTF-8 text, backspace, return, tab, arrow, Esc, and modifier flags (`UIKeyModifierCommand`/`Control`/`Option`/`Shift`) to `skiff.platform.events` and `pchat.wm` shortcuts.
   - Command+V / Command+C / Command+X / Command+A bridged to `UIPasteboard.generalPasteboard` and `skiff` clipboard atoms (with mention-pill round-trip handling per Voyage).
3. **Keychain (`Security.framework`)**:
   - Thin `SecItemAdd` / `SecItemCopyMatching` / `SecItemUpdate` / `SecItemDelete` wrapper for Matrix/IRC/XMPP access tokens, E2EE identity/pickle keys, LLM API keys (`kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly`).
4. **File Picker & Document Exchange (`UIDocumentPickerViewController` + `UTType`)**:
   - Import arbitrary files/archives/Font/Workspace layouts; export `.ipa`-independent backups/room exports via `UIDocumentPickerViewController(forExporting:)`.
   - `Info.plist`: `UIFileSharingEnabled = true`, `LSSupportsOpeningDocumentsInPlace = true`.
5. **Audio Session & Background Audio (`AVFoundation` / `MediaPlayer`)**:
   - `AVAudioSessionCategoryPlayback` (or `PlayAndRecord` when recording voice messages) with `AVAudioSessionCategoryOptionMixWithOthers` so Radio + TTS announcer + voice messages + in-app audio coexist on one shared mixer.
   - `MPNowPlayingInfoCenter` + `MPRemoteCommandCenter` wired to `RadioApplet` / voice playback.
   - `UIBackgroundModes = ["audio", "fetch"]` (for background sync + streaming radio).
6. **Notifications, Background Sync & Networking**:
   - `UNUserNotificationCenter` + APNs registration (`didRegisterForRemoteNotificationsWithDeviceToken` / `didReceiveRemoteNotification`); `BGAppRefreshTask` / `BGProcessingTask` scheduled for Matrix/IRC/XMPP sync and "reliable push retry queue" semantics from Voyage.
   - Network reachability via `NWPathMonitor` (C callback wake-up) and optional ATS exception configuration in `Info.plist` (`NSAllowsArbitraryLoads = true` for self-hosted Matrix/XMPP/IRC/LLM endpoints).
7. **TrollStore / AltStore IPA Packaging**:
   - Compile `src/ios/ios_platform.mm` with Apple Clang: `xcrun --sdk iphoneos clang -arch arm64 -miphoneos-version-min=15.0 -isysroot "$SDK" -fobjc-arc -O2 -c src/ios/ios_platform.mm -o ios_platform.o`.
   - Link executable with Apple Clang + `-nostdlib++`:
     - All static C++26 module archives (`libpchat_core.a`, `libpchat_ui.a`, `libpchat_wm.a`, `libpradio_core.a`, `libpradio_audio.a`, `libpradio_ui.a`, etc.)
     - All fetched static dependency archives (`libSDL3.a`, `libskia.a`, `libharfbuzz.a`, `libfreetype.a`, OpenSSL, etc.)
     - Synthesized `std` module objects (`find build-ios/CMakeFiles -path '*@cmake_cxx_std*.dir/*.o'`)
     - `$LIBCXX_IOS/lib/libc++.a` `$LIBCXX_IOS/lib/libc++abi.a`
     - System frameworks: `-lobjc -framework UIKit -framework Foundation -framework AVFoundation -framework AudioToolbox -framework CoreAudio -framework MediaPlayer -framework Metal -framework MetalKit -framework QuartzCore -framework CoreGraphics -framework CoreText -framework CoreFoundation -framework Security -framework UniformTypeIdentifiers -framework UserNotifications -lidn? (none) -lz`.
   - Verify binary hygiene:
     - `lipo -info` is `arm64`.
     - `otool -l ... | grep -A4 LC_BUILD_VERSION` confirms `minos 15.0`.
     - `otool -L ...` confirms zero references to `/opt/homebrew` or `/usr/local`.
   - Bundle layout (`Payload/ProgressiveChat.app/`):
     - `Info.plist`: `CFBundleIdentifier = chat.progressive.app`, `UIDeviceFamily = [1, 2]`, `UIRequiresFullScreen = false`, `UISupportsMultipleScenes = true`, portrait + landscape orientations on iPhone, all 4 on iPad, `UIRequiredDeviceCapabilities = [arm64]`, `UILaunchScreen = {}`, `UIBackgroundModes = [audio, fetch]`, `NSAllowsArbitraryLoads = true`.
     - App icons: `AppIcon120.png`, `AppIcon152.png`, `AppIcon167.png`, `AppIcon180.png` (generated by `sips -z` from `icon-source.png`), `PkgInfo` (`APPL????`), `assets/` fonts + licenses.
   - Package: `(cd Payload && zip -qry "../progressive-chat-<ver>-ios-arm64-unsigned.ipa" Payload)`.
   - **TrollStore**: Unsigned IPA installs directly with TrollStore (which fakes/embeds signing with `platform-application` + `get-task-allow`); optionally bundle `entitlements.plist` (`<key>platform-application</key><true/>`, `<key>get-task-allow</key><true/>`, `<key>com.apple.private.security.no-sandbox</key><true/>`, `<key>aps-environment</key><string>development</string>`).
   - **AltStore / SideStore**: Install the same unsigned IPA via AltStore after re-signing with user's Apple ID, or build via `xcodebuild`/`ldid -S<entitlements>` for local device signing.

### 4.2 Android API 24+ Zero-Java DEX (Clang 23 + `minimal-android-ndk` + `sdl-native-dex`)
Following `j4niwzis/mux` and `MaurerAnton/progressive-radio`'s exact source-built Android toolchain:

#### 1. Source-Built Minimal Android NDK (`minimal-android-ndk.cpp`)
- Pin `https://github.com/j4niwzis/minimal-android-ndk.cpp.git` at commit `517d2f85f613dc07c71b98bad79e424a46e1a4c3`.
- Build host generator with Clang 23 + libc++:
  ```bash
  cmake -S ndk-tool -B ndk-tool/build -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_CXX_COMPILER=clang++-23 \
    -DCMAKE_CXX_FLAGS='-stdlib=libc++ -fno-experimental-new-constant-interpreter'
  cmake --build ndk-tool/build -j4
  ```
- Run generator against `android-toolchain.json` (AOSP `android-14.0.0_r75` sources: `bionic`, `frameworks/native`, `frameworks/base`, `av`, `wilhelm`, `logging`, `nativehelper`; ABI matrix from `android/abis.json`: `arm64-v8a`, `armeabi-v7a`, `x86_64`):
  ```bash
  ndk-tool/build/minimal-android-ndk \
    --root "$HOME/.cache/pchat-android-$ABI" \
    --manifest "$PWD/android-toolchain.json" \
    --clang clang-23 --llvm-bin /usr/lib/llvm-23/bin --jobs 4 \
    build runtimes toolchain-file framework-res apksigner
  ```
- Produces complete sysroot with `libc++.modules.json`, static `libc++.a`, `libc++abi.a`, `libunwind.a`, `tools/framework-res.apk`, `tools/apksigner.jar`, and `src/ndk/sources/android/native_app_glue`.

#### 2. CRITICAL API 24+ Compatibility Requirements
`progressive-radio`'s `cmake/android-apk.cmake` notes that building with `android-28` imports `aligned_alloc` (API 28) and emits `RELR` relocations (API 28), forcing `minSdkVersion >= 28`.
To strictly hit **Android API 24+ (Android 7.0)**:
1. Build the `minimal-android-ndk` runtimes and C++26 sysroot with `--api 24` (not `28`), ensuring libc symbol stubs come from API 24 `libc.so` header/map and no API 28-only symbols (`aligned_alloc`, `memmem`? note `memmem` is API 27/28, check `readelf -Ws` on every `.so` against API 24 whitelist) are imported.
2. If Clang/LLVM `libc++` calls `aligned_alloc` on C++17+ aligned `operator new`, provide a fallback polyfill in a classic TU (`aligned_alloc(size_t alignment, size_t size)` forwarding to `posix_memalign` when `__ANDROID_API__ < 28` — or compile libc++ with `-DLIBCXX_HAS_ALIGNED_ALLOC=0` / disable `aligned_alloc` detection).
3. Ensure `-Wl,--no-undefined` and verify `readelf -Ws --dyn-syms` has zero symbols introduced after API 24 (also disable RELR relocations if target runtime linkage rejects it: `-Wl,--pack-dyn-relocs=none` or verify default Android linker handles `RELR` only on API 28+, so pass `-Wl,--pack-dyn-relocs=android` on API 24+). Wait — `DT_RELR` was added in Android 12 (API 31) / glibc; older Android bionic linkers (API 24–29) reject `DT_RELR`! Explicitly passing `-Wl,--pack-dyn-relocs=android` (or `none`) prevents `DT_RELR` emission on LLD 23, making the `.so` loadable on API 24+.
4. Verify no Bionic `iconv` import (`readelf -Ws --dyn-syms | grep -E '\biconv(_open|_close)?(@|[[:space:]]|$)'` must be empty) because Bionic's API 28 `iconv` loops infinitely on NUL bytes in `SDL_iconv_string`. Set `SDL_SYSTEM_ICONV OFF` and `SDL_LIBICONV OFF` in `cmake/android.cmake`.

#### 3. SDL3 Static Fork & Compiler/Linker Flags
In `cmake/android.cmake`:
```cmake
cme_declare_port(NAME sdl3 PROVIDES SDL3 sdl3 VERSION 3.5.0
  GITHUB_REPOSITORY j4niwzis/SDL
  GIT_TAG 91c08de87b43fdecc824464fcce15499ccbc7101
  PATCHES "${CMAKE_CURRENT_LIST_DIR}/patches/sdl-android-volume-keys.patch"
  LICENSE Zlib TARGETS SDL3::SDL3)
cme_options(sdl3
  "SDL_ANDROID_NATIVE_ACTIVITY ON"
  "SDL_ANDROID_JAR OFF"
  "SDL_SHARED OFF"
  "SDL_STATIC ON"
  "SDL_INSTALL OFF"
  "SDL_VULKAN OFF"
  "SDL_CAMERA OFF"
  "SDL_SYSTEM_ICONV OFF"
  "SDL_LIBICONV OFF"
  "SDL_ANDROID_NATIVE_APP_GLUE ${PCHAT_ANDROID_NATIVE_APP_GLUE}")
set(CME_SYSTEM_SDL3 OFF)
string(APPEND CMAKE_C_FLAGS " -fvisibility=hidden")
string(APPEND CMAKE_CXX_FLAGS " -fvisibility=hidden -fvisibility-inlines-hidden")
set(PCHAT_ANDROID_LINK_OPTIONS
  "LINKER:-z,max-page-size=16384"
  "LINKER:--no-undefined"
  "LINKER:--pack-dyn-relocs=android"
  "LINKER:--version-script=${CMAKE_CURRENT_LIST_DIR}/../android/exports.map"
  "LINKER:--build-id=sha1")
set_property(SOURCE src/main.cc APPEND PROPERTY COMPILE_OPTIONS
  -Wframe-larger-than=65536 -Werror=frame-larger-than)
```
Build the applet as a `SHARED` library (`libprogressive-chat.so`) linked with `log` and `SDL3::SDL3` (static inside the `.so`).

#### 4. Zero-Java DEX Generation & APK Packaging (`sdl-native-dex` + `aapt2` + `zipalign` + `apksigner`)
- Checkout `j4niwzis/SDL` at `91c08de87b43fdecc824464fcce15499ccbc7101`, build host tool `sdl::native-dex` from `${sdl_source}/build-scripts/native-activity/dex` using host `clang++-23 -stdlib=libc++ -fno-experimental-new-constant-interpreter`:
  ```bash
  sdl-native-dex --out "${out}/classes.dex" --library progressive-chat
  ```
  This writes a valid DEX directly from C++ with zero `javac`/`d8`/Gradle/Kotlin tooling. It contains `org.libsdl.nativeapp.NativeActivity` (loading `libprogressive-chat.so`) and any additional JNI service classes (e.g., `PlaybackService`).
- **Exports map (`android/exports.map`)**: export only `ANativeActivity_onCreate`, `JNI_OnLoad` (SDL's static registration), and any `Java_*` JNI entry points (e.g., background/audio service); hide all else (`local: *;`).
- **Manifest (`android/AndroidManifest.xml`)**:
  - `package="chat.progressive.app"`
  - Permissions: `INTERNET`, `ACCESS_NETWORK_STATE`, `WAKE_LOCK`, `FOREGROUND_SERVICE`, `FOREGROUND_SERVICE_MEDIA_PLAYBACK`, `POST_NOTIFICATIONS`, `MODIFY_AUDIO_SETTINGS`, `RECORD_AUDIO` (for voice messages; optional).
  - `<activity android:name="org.libsdl.nativeapp.NativeActivity" android:configChanges="orientation|screenSize|screenLayout|keyboard|keyboardHidden|density|uiMode|smallestScreenSize|fontScale" android:launchMode="singleTask" android:windowSoftInputMode="adjustResize">` with `<meta-data android:name="android.app.lib_name" android:value="progressive-chat" />`. Note: omit fixed `screenOrientation="portrait"` so landscape tiling on tablets/foldables/phones works natively.
  - `android:extractNativeLibs="true"`, `android:allowBackup="false"`, theme `@android:style/Theme.Material.NoActionBar`.
- **Packaging commands**:
  1. `aapt2 link -o mux-resources.apk --manifest android/AndroidManifest.xml -I "$MANDK_ROOT/tools/framework-res.apk" --min-sdk-version 24 --target-sdk-version 35 --version-code N --version-name ...` (plus `--debug-mode` for debug variant).
  2. `python3 tools/android_apk.py --resources ... --dex classes.dex --library libprogressive-chat.so --strip-tool llvm-strip --readelf llvm-readelf --abi $ABI --out ...` (strips a copy for release; retains debug `.so`).
  3. `zipalign -f 4 unaligned.apk unsigned.apk && zipalign -c 4 unsigned.apk`.
  4. `java -jar "$MANDK_ROOT/tools/apksigner.jar" sign --ks ... --min-sdk-version 24 --v1-signing-enabled false --v2-signing-enabled true --v3-signing-enabled true` (API 24+ uses v2/v3 signatures; v1 not required). Verify with `apksigner verify --min-sdk-version 24`.
  5. APK verification gate: confirm 16 KB alignment, `zipalign -c 4`, signature verification, absence of Bionic `iconv`, absence of `aligned_alloc`/API-28+ symbols, `DT_RELR` absence for API 24–29 compatibility, and `classes.dex` magic `dex\n` with `NativeActivity` entry.
