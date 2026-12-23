<!-- SPDX-License-Identifier: AGPL-3.0-only -->
# Exhaustive Protocol Ecosystem Survey & Legacy Progressive Chat Audit (IRCv3, XMPP, Matrix, Legacy Repos, C++26 Sans-I/O Core)

## 1. Full IRC & IRCv3 Client/Protocol Ecosystem

### 1.1 Base Protocol (RFC 1459 / RFC 2812 / RFC 1459bis)

IRC is a line-oriented, CRLF-delimited (`\r\n`), UTF-8 (historically ASCII/Latin-1) text protocol with a hard 512-byte limit per logical message (512 bytes including `\r\n`, extended to 8192-byte `<server>` tag payloads via IRCv3 `message-tags`, and 4096 bytes for client tags).

Core message grammar:
```
[ '@' <client-prefix-tags> SPACE ] [ ':' <source> SPACE ] <command> [ <params> ] CRLF
```
- **Prefixes**: `:nick!user@host` (mask) or `:server.name`.
- **Commands**:
  - Registration: `PASS`, `NICK`, `USER`, `CAP` (IRCv3), `AUTHENTICATE` (SASL).
  - Channel lifecycle: `JOIN`, `PART`, `KICK`, `INVITE`, `TOPIC`, `NAMES`, `LIST`, `MODE`.
  - Messaging: `PRIVMSG`, `NOTICE`, `PING`/`PONG`, `QUIT`, `ERROR`.
  - Queries & ops: `WHO`, `WHOIS`, `WHOWAS`, `ISON`, `USERHOST`, `OPER`, `KILL`, `REHASH`, `SQUIT`, `WALLOPS`.
- **CTCP (Client-To-Client Protocol)**: `\x01`-delimited sub-protocol inside `PRIVMSG`/`NOTICE`: `ACTION` (`/me`), `VERSION`, `PING`, `TIME`, `FINGER`, `CLIENTINFO`, `DCC`.
- **ISUPPORT (RFC / 005)**: `005` numeric advertising tokens: `CHANTYPES`, `CHANMODES`, `PREFIX` (e.g., `(ov)@+`), `CASEMAPPING` (`ascii`, `rfc1459`, `strict-rfc1459`), `NETWORK`, `MAXLEN`, `MODES`, `TARGMAX`, `EXCEPTS`, `INVEX`, `STATUSMSG`, `SAFELIST`, `WHOX`, `UTF8ONLY`, `CASEMAPPING=ascii`. Note: RFC 1459/2812 casefolding is `A-Z` <-> `a-z` plus `[]\~` <-> `{}|^` (mapping lowercase to uppercase via RFC 1459 table); modern networks prefer `CASEMAPPING=ascii` or Unicode-aware PRECIS/NFKC.

### 1.2 Complete IRCv3 Specifications & Drafts Taxonomy

| Capability / Spec | Status | Purpose & Wire Semantics | C++26 Sans-I/O Notes |
|---|---|---|---|
| **CAP (CAP 302 / CAP 302b)** | Standard | Capability negotiation via `CAP LS 302`, `CAP REQ`, `CAP ACK`/`NAK`, `CAP END`. 302 adds values (`cap=value`) and multi-line `CAP * LS * :...` continuation. | Model as explicit handshake FSM; buffer `CAP LS` until 302 termination line. |
| **SASL (`sasl=PLAIN,EXTERNAL,SCRAM-SHA-256,SCRAM-SHA-512`)** | Standard | `AUTHENTICATE <b64>` + `AUTHENTICATE +` / `AUTHENTICATE *`. Supports `PLAIN`, `EXTERNAL`, `SCRAM-SHA-256`, `SCRAM-SHA-512`. 400-byte chunking rule. | Sans-I/O SASL state machine; base64 chunk splitter separate from crypto backend. |
| **STS (`sts=port=6697,duration=...,preload`)** | Standard | Strict Transport Security: client upgrades to TLS on advertised `port` for `duration` seconds; persists policy per hostname with expiry. | Policy store with host+port+duration+preload; auto-upgrade before registration. |
| **message-tags** | Standard | `@tag=value;+client-tag=val;...` prefix. Escaping `\:` `\s` `\\` `\r` `\n`. Max 4096 bytes client-to-server, 8192 bytes server-to-client. | Zero-copy span parser with single-pass unescape; reject over-limit tags. |
| **server-time** | Standard | `@time=2026-12-23T18:00:00.123Z` (RFC 3339 UTC with milliseconds). | Canonical `int64_t` epoch ms parser/emitter; essential for bouncer/chathistory ordering. |
| **batch** | Standard | `BATCH +<ref> <type> [params...]` ... `BATCH -<ref>`. Nested batches with `@batch=<ref>` tag on enclosed messages. Used by `chathistory`, `netsplit`, `netjoin`, `labeled-response`, `multiline`. | Stack/DAG batch tracker keyed by opaque `ref`; lifetime tied to session. |
| **chathistory** | Standard | `CHATHISTORY <subcommand> <target> <timestamp|msgid|*> <timestamp|msgid|*> <limit>` (`LATEST`, `BEFORE`, `AFTER`, `AROUND`, `BETWEEN`, `TARGETS`). Responses wrapped in `BATCH +ref chathistory <target>`. | Pagination cursor abstraction; unified with XMPP MAM and Matrix `/messages`. |
| **echo-message** | Standard | Server echoes `PRIVMSG`/`NOTICE`/`TAGMSG` back to sender with server-assigned `msgid`, `time`, and account tags. | Enables single-source-of-truth optimistic UI + reconciliation by `msgid`. |
| **labeled-response** | Standard | Prefix client commands with `@label=<id>`. Server tags correlated replies or wraps multi-line responses in `BATCH +ref labeled-response` with `@label=<id>`. | Sans-I/O request/response correlation mux; replaces brittle numeric heuristics. |
| **account-notify** | Standard | Broadcasts `ACCOUNT <accountname|*>` when a user logs in/out of services. | Live identity tracking on `nick!user@host` masks. |
| **account-tag** | Standard | Server attaches `@account=<name>` to messages. | Authoritative account identity even across nick changes. |
| **extended-join** | Standard | `JOIN #chan account :realname` instead of bare `JOIN #chan`. | Includes both services account (`*` if unauthenticated) and gecos/realname. |
| **multi-prefix** | Standard | `NAMES`/`WHO` return all mode prefixes sorted high-to-low (e.g., `@+nick` instead of single highest). | Preserves op + voice + halfop state simultaneously. |
| **away-notify** | Standard | Broadcasts `AWAY [:reason]` / `AWAY` to channels when user goes away/returns. | Presence state updates without `WHO` polling. |
| **setname** | Standard | `SETNAME :Real Name` command + broadcasts `SETNAME :Real Name` to channels. | Real-time gecos profile updates. |
| **chghost** | Standard | `CHGHOST <newuser> <newhost>` when user's ident/host changes (e.g., cloaking, services). | Updates user mask live without re-WHO. |
| **invite-notify** | Standard | Broadcasts `INVITE <nick> <channel>` to channel ops with `INVITE` capability. | ChanOps see invites in real time. |
| **standard-replies** | Standard | `FAIL`, `WARN`, `NOTE` commands with typed context: `FAIL <command> <code> [context...] :<description>`. Machine-readable error codes (e.g., `ACCOUNT_REQUIRED`, `CHATHISTORY_UNKNOWN_BOUND`, `BATCH_TOO_LARGE`). | Structured error enum + human description; replaces ad-hoc numeric codes. |
| **cap-notify** | Standard | Server sends `CAP NEW`/`CAP DEL` mid-session to dynamically add/remove capabilities. | Dynamic feature renegotiation without reconnect. |
| **sasl-2.0 / draft/oauthbearer** | Draft / Emerging | WebSocket / OAuth token / JWT SASL mechanisms for modern auth providers. | Pluggable SASL mechanism trait. |
| **draft/read-marker** | Draft | `MARKREAD <target> <timestamp>` + server `MARKREAD <target> <timestamp>` broadcast to other sessions of same account. Multi-device read sync. | Unified read-marker semantics matching Matrix `m.read`/MSC2285 and XMPP XEP-0313/0333. |
| **draft/multiline** | Draft | `multiline=max-bytes=<n>,max-lines=<n>` capability. Client sends `BATCH +ref draft/multiline <target>`, individual `PRIVMSG`s with `@draft/multiline-concat` (last line or first line depending on draft version), server reassembles; `echo-message` echoes single reconstructed message. | Consistent multiline send/receive across protocols (Matrix `m.text` with `\n`, XMPP `<body>`). |
| **draft/react** | Draft | Client tag `+draft/react=<emoji>` on `TAGMSG <target>` referencing `@+draft/reply=<msgid>`. Unreact via `+draft/unreact=<emoji>`. | Maps directly to Matrix `m.annotation` and XMPP XEP-0444 `<reactions>`. |
| **draft/reply** | Draft | Client tag `+draft/reply=<msgid>` on `PRIVMSG`/`NOTICE` (and `+draft/reply` or `+reply` alias). Server echoes `@+draft/reply=<msgid>` with `msgid`. | Maps to Matrix `m.in_reply_to` and XMPP XEP-0461 `<reply>`. |
| **draft/typing** | Draft | Client tag `+typing=active|paused|done` on `TAGMSG <target>`. Server broadcasts `TAGMSG` with `@+typing=...` and `@time=...`. | Ephemeral presence event; 3-state FSM with expiry timer. |
| **draft/channel-rename** | Draft | `RENAME <old-channel> <new-channel> [reason]` command and broadcast. Preserves membership, modes, history, and channel identity via server-side alias. | Maps to Matrix `m.room.name` / `m.room.canonical_alias` and XMPP MUC room name subject/affiliation (note XMPP MUCs rarely rename JIDs natively). |
| **draft/event-playback** | Draft | Allows `CHATHISTORY` to return stateful events (`JOIN`, `PART`, `QUIT`, `NICK`, `MODE`, `TOPIC`, `KICK`, `SETNAME`, `CHGHOST`) as tagged batch items for full historical context replay. | Needed for accurate historical member lists and topic evolution when scrolling back. |
| **draft/no-implicit-names** | Draft | Advertises that client manages `NAMES` manually; server does not auto-send `353`/`366` burst on `JOIN`. Crucial for mobile/low-bandwidth or `WHOX`-driven lazy member loading. | Massive optimization on Tor/I2P/Yggdrasil and mobile links. |
| **draft/message-redaction** | Draft | Client/server message deletion via `REDACT <target> <msgid> [reason]` (proposed companion to reactions). | Maps to Matrix `m.room.redaction` and XMPP XEP-0424. |
| **draft/persistence / draft/search** | Draft | Server-side query search / persistent metadata drafts. | Optional server capability hook. |

### 1.3 Bouncers, Multi-Device Sync, and Legacy IRC Extensions

- **Bouncers**:
  - **ZNC**: Veteran C++ modular bouncer; client-prefix playback, `CAP LS` capability multiplexing, `znc.in/playback`, `znc.in/self-message`, `znc.in/ignore`, per-network modules. Limitation: non-standard playback tags vs IRCv3 `chathistory`.
  - **Soju**: Modern Go bouncer designed around IRCv3. Implements **`soju.im/bouncer-networks`** (`BOUNCER LISTNETWORKS`, `BOUNCER ADDNETWORK`, `BOUNCER DELNETWORK`, `BOUNCER GETNETWORK`, `BOUNCER CHANGENETWORK`), **`soju.im/bouncer-networks-notify`** (pushed `BOUNCER NETWORK` updates), `soju.im/read`, `soju.im/bouncer-networks`, full `chathistory`, `account-notify`, `extended-join`, `multi-prefix`, `away-notify`, `draft/read-marker`, `draft/event-playback`, `draft/channel-rename`, `draft/no-implicit-names`.
  - **Ergo (formerly Oragono)**: Integrated IRCv3 server with built-in personal history, always-on accounts, `MONITOR`, `WHOWAS`, `CHATHISTORY`, `draft/event-playback`, `draft/read-marker`, `draft/multiline`, `draft/react`, `draft/reply`, `draft/typing`, `draft/channel-rename`, `draft/no-implicit-names`, `standard-replies`, `sasl=PLAIN,EXTERNAL,SCRAM-SHA-256`, `sts`.
  - **Bouncer-Networks Abstraction**: One client WebSocket/TLS connection to Soju can multiplex *N* upstream IRC networks. Each `BOUNCER NETWORK` exposes `id`, `name`, `host`, `port`, `tls`, `nick`, `username`, `realname`, `state` (`connected`, `connecting`, `disconnected`), `error`, `createdAt`, `connectedAt`. Channels and targets are multiplexed via `soju.im/bouncer-networks/bouncername` or per-client prefix/tag (`@soju.im/bouncer-networks`).
- **DCC & XDCC**:
  - `DCC SEND <filename> <ip-int32> <port> <size>` (or IPv6 variant / reverse `DCC RESUME` / `ACCEPT`); `DCC CHAT`, `DCC GET`, `DCC RESUME`, `DCC ACCEPT`.
  - XDCC: automation layer over `PRIVMSG <bot> xdcc send #<n>`, parsing bot CTCP `DCC SEND` offers with queue position and pack list parsing.
  - Security: DCC requires strict IP-address validation (prevent bounce attacks via port/ip mismatch, prevent NAT traversal leaks by binding advertised IP to actual peer IP, enforce user prompt).
- **OTR & FiSH**:
  - **OTR (Off-The-Record v3)**: D-H key exchange + AES-CTR + HMAC-SHA1 + Socialist Millionaires Protocol (SMP) for deniable authentication over `PRIVMSG`/`WHITESPACE` tags. Mostly superseded by OMEMO/Matrix E2EE.
  - **FiSH (v1.30 Blowfish-ECB / v2.0-DH1080)**: Per-nick/channel shared-key encryption using `+OK` / `mcps` prefix in CTCP messages. Legacy, weak (ECB in v1), but occasionally requested by legacy users; easy to support as opt-in compatibility plugin if needed.

### 1.4 Best UX Features Across Modern & Classic IRC Clients

| Client | Stack | Signature UX & Protocol Innovations Worth Adopting |
|---|---|---|
| **Halloy** | Rust / Iced | Clean modern 3-pane / compact mobile layout; native IRCv3 `chathistory` backfill on scroll; Soju `bouncer-networks` first-class UI; inline image/file rendering via `draft/file-upload` / URL previews; rich command palette & `/` autocomplete; per-channel buffer context menus; smooth reconnection state banner. |
| **Senpai** | Go / TUI | Zero-local-log bouncer-first design; `bouncer-networks` & `chathistory` driven; efficient terminal rendering; channel & nick fuzzy completion; inline image previews in terminal (Kitty/Sixel); clean message redaction/editing lifecycle. |
| **Goguma** | Go / GTK4 Android | Mobile-first chat-bubble UI over Soju; offline-first local SQLite cache paired with server `chathistory`; swipe-to-reply; reaction long-press picker; typing indicators; push notifications via UnifiedPush/WebPush? (via bouncer apps); smooth keyboard & IME handling. |
| **WeeChat** | C / ncurses | Horizontal split windows, relay protocol (WebSocket + WeeChat protocol for multi-device sync), 500+ scripts, built-in encrypted secdata, smart buffer merging/alignment (same-line grouped timestamps), `buflist` with unread/highlight counters and hotlist. |
| **Irssi** | C / ncurses | Extremely fast keyboard-only workflow, powerful window cycling (`Alt+N`,activity bar), Perl scripting, robust `hilight`/`hilight_nick_matches`, statusbar item model, proxy support. |
| **HexChat** | C / GTK | Per-channel/per-user custom colors, spell-check underline, URL grabber, DCC/XDCC GUI, network list editor, X-Tray notification/attention system. |
| **TheLounge** | JS / Web | Self-hosted web client; channel list with previews & mentions; push notifications (WebPush); multi-network bouncer backend; search in history; link preview; image/video/audio inline viewer; themes. |
| **Igloo** | JS / Web | Web client / bouncer frontend; minimalist mobile-friendly layout (`view` model separates `network/channel`), PWA/push notifications. |
| **Palaver** | Swift / iOS | Mobile IRC UX with stored server-side/local sync, push notifications via ZNC push module, clean nick/channel list, inline media, readable typography. |
| **LimeChat** | Obj-C / macOS | Per-channel custom display fonts/colors, smart filter/mute rules, inline media, growl/native notifications, visual highlight rules. |
| **Textual** | Obj-C / macOS | Polished macOS native sidebar, per-channel log search, highlight matching engine, inline image thumbnails, address book. |
| **Colloquy** | Obj-C / macOS/iOS | Smart transcripts (HTML/SQLite), built-in bot/bouncer awareness, clean thread/channel grouping, buddy tracking. |
| **Quassel** | C++ / Qt | Distributed **Monolithic Core + Thin Client** architecture! Core stays connected 24/7, stores PostgreSQL/SQLite history; GUI clients attach from desktop/mobile; client-state sync (read markers, highlights, filters, buffer activity), backlog fetching by msgid, ping timeouts, SSL cert pinning. Directly validates a headless core + multi-frontend architecture. |
| **Konversation** | C++ / Qt | Per-channel tabs, nicklist sorting/coloring, auto-replace filters, URL catcher, DCC transfer queue with resume, WYSIWYG color formatting. |

---

## 2. Full XMPP & XEP Client/Protocol Ecosystem

### 2.1 Core RFCs (6120 / 6121 / 7622 / 7395)

- **RFC 6120 (Core)**: XML streams (`<stream:stream>`), TLS negotiation (`STARTTLS`), SASL authentication, resource binding (`bind`), stream errors, stanza semantics (`<message>`, `<presence>`, `<iq>`).
- **RFC 6121 (IM & Presence)**: Roster (`jabber:iq:roster` v2), subscription states (`none`, `to`, `from`, `both`), presence broadcast/probe, message types (`chat`, `groupchat`, `headline`, `normal`, `error`), delivery receipts (`urn:xmpp:receipts`).
- **RFC 7622 (XMPP Address Format)**: JID = `localpart@domainpart/resourcepart` using PRECIS (`UsernameCaseMapped`, `OpaqueString`, IDNA2008 for domain). Mandatory for canonical JID normalization and deduplication.
- **RFC 7395 (WebSocket Subprotocol)**: `xmpp` subprotocol, `<open xmlns='urn:ietf:params:xml:ns:xmpp-framing'/>`, `<close/>`, ideal for WASM/Web and Android.
- **XMPP C2S + S2S Transport Notes**: Unlike IRC line streams or Matrix HTTP, XMPP is an asynchronous XML stanza stream. Modern C++26 sans-I/O core must use zero-copy streaming tokenizer (or pull-based XML parser wrapper preserving namespace scopes) to avoid OOM on hostile streams.

### 2.2 Complete Modern XEP Inventory

| XEP | Name | Status | Semantics & Mapping to Unified Core |
|---|---|---|---|
| **XEP-0384** | OMEMO Encryption | Stable (0.8.x) + Legacy 0.3 | Multi-OMEMO (Signal Double Ratchet + X3DH + Curve25519/XEdDSA + AES-256-CBC/GCM-SIV/AES-128-GCM). 0.8 uses **urn:xmpp:omemo:2** with `sid` (uint32 key id), per-device bundles, `OMEMOAuthenticatedMessage` (HMAC), explicit `<device>` list in `<encrypted>`, `<keys jid='...'><key rid='...'>` header, `<payload>` encrypted content, **Trust Messages (XEP-0450)** for BTBV (blind trust before verification) and explicit trust states. Legacy 0.3 uses `eu.siacs.conversations.axolotl`, `deviceId` (integer), `key` elements, and `encrypted` namespace. Compatibility requires dual-stack decryption (0.8 + 0.3) and downgrade protection. |
| **XEP-0313** | Message Archive Management (MAM) | Stable (MAM 2: `urn:xmpp:mam:2`) | `<iq type='set'><query xmlns='urn:xmpp:mam:2' queryid='...'><x xmlns='jabber:x:data' type='submit'>...` with `<after>`/`<before>`/`<start>`/`<end>` + `<set xmlns='http://jabber.org/protocol/rsm'>`. Results wrapped in `<result xmlns='urn:xmpp:mam:2' queryid='...' id='...'><forwarded xmlns='urn:xmpp:forward:0'><delay xmlns='urn:xmpp:delay' stamp='...'/><message .../></forwarded></result>`. Supports 1:1 and MUC (`muc#user`/`muc#roominfo`). |
| **XEP-0280** | Message Carbons | Stable | `<carbons xmlns='urn:xmpp:carbons:2'/>` enabled per session; server wraps sent/received `<message>`s in `<sent>`/`<received>` inside `<message from='user@domain'><carbons><received>...</received></carbons></message>`. Prevents duplicate display alongside MAM via stanza-id/archive-id dedup. |
| **XEP-0198** | Stream Management (SM v1.6) | Stable | `<enable xmlns='urn:xmpp:sm:3' resume='true'/>`, `<enabled id='...' resume='true' max='300'/>`, `<r/>` (request ack), `<a h='N'/>` (handled count), `<resume xmlns='urn:xmpp:sm:3' previd='...' h='N'/>` / `<resumed>`. Crucial for mobile reconnect without losing stanzas; pairs with `ping` (XEP-0199) and `CSI` (XEP-0352). |
| **XEP-0352** | Client State Indication (CSI) | Stable | `<active xmlns='urn:xmpp:csi:0'/>` and `<inactive xmlns='urn:xmpp:csi:0'/>`. Tells server to throttle non-urgent presence/non-`chat` stanzas when app is backgrounded. |
| **XEP-0357** | Push Notifications | Stable | `<enable xmlns='urn:xmpp:push:0' jid='push.example.com' node='...'>` + `<publish-options>` (PubSub `pubsub#publish-options` with `token`, `service` e.g. `fcm`, `apns`, `unifiedpush`). Server pushes `<message><event xmlns='http://jabber.org/protocol/pubsub#event'><items ...>`. |
| **XEP-0363** | HTTP File Upload | Stable (v0.4.1) | `<request xmlns='urn:xmpp:http:upload:0' filename='...' size='...' content-type='...'/>` returns `<slot><put url='...'><header name='Authorization'>...</header></put><get url='...'/></slot>`. Client PUTs file with progress callback; sends URL in message (`OOB` XEP-0066). |
| **XEP-0446 / XEP-0447 / XEP-0448 / ESFS** | Encrypted File Sharing / Stateless File Sharing | Stable/Draft | **XEP-0448**: AES-256-GCM encryption of uploaded files with `key` + `iv` in SFS (`urn:xmpp:sfs:0`) + `esfs` metadata; **XEP-0446** File Metadata Element; **XEP-0447** Stateless File Sharing (links, hashes, size, media-type, thumbnails). Legacy: Encrypted File Transfer via SCE/OMEMO Jingle FT (XEP-0234 + XEP-0396). |
| **XEP-0045** | Multi-User Chat (MUC) | Stable | Join via `<presence to='room@muc.example/nick'><x xmlns='http://jabber.org/protocol/muc'/></presence>`. Self-presence in returned roster carries `<status code='...'>` (110=self, 201=new room, 100=non-anonymous, 170/172/104 etc.). Affiliations (owner/admin/member/outcast/none) and roles (moderator/participant/visitor/none). History limits via `<history maxstanzas='...' seconds='...' since='...'/>`. |
| **XEP-0249 / XEP-0045 Direct Invites** | MUC Direct / Mediated Invites | Stable | Mediated: `<message to='room@muc'><x xmlns='http://jabber.org/protocol/muc#user'><invite to='bob@example'><reason>...</reason></invite></x></message>`; Direct: `<message><x xmlns='jabber:x:conference' jid='room@muc' password='...' reason='...'/></message>`. |
| **XEP-0369 / XEP-0421 / XEP-0402 / MIX** | Mediated Information eXchange (MIX) | Experimental/Stalled | Modern replacement for MUC (unified PubSub channels, participant IDs to avoid JID leaks, per-participant JID visibility rules). Stalled/rarely deployed vs MUC; keep as optional protocol variant. |
| **XEP-0166 / 0167 / 0176 / 0215 / 0293 / 0353** | Jingle A/V Calls | Stable/Draft | **XEP-0166** Jingle session signaling (`session-initiate`, `session-accept`, `transport-info`, `session-terminate`, `jingle-errors`); **XEP-0167** RTP audio/video description; **XEP-0176** ICE-UDP transport; **XEP-0215** External Service Discovery (STUN/TURN via `<services xmlns='urn:xmpp:extdisco:2'/>`); **XEP-0293** Jingle RTP feedback; **XEP-0353** Jingle Message Initiation (JMI: `<propose>`, `<proceed>`, `<accept>`, `<ringing>`, `<reject>`, `<retract>`, `<finish>` — rings multiple devices before Jingle ICE starts!). |
| **XEP-0308** | Last Message Correction | Stable | `<message id='new'><body>fixed</body><replace id='old' xmlns='urn:xmpp:message-correct:0'/></message>`. Only last message in conversation; client keeps edit history local. |
| **XEP-0424** | Message Retraction | Stable | `<message id='retr'><retract id='target' xmlns='urn:xmpp:message-retract:1'/></message>` (derived from XEP-0428 fallback). Leaves tombstone on receiver. |
| **XEP-0425** | Message Moderation | Stable | MUC moderator sends `<message to='room@muc'><moderate xmlns='urn:xmpp:message-moderate:1' id='target'><retract xmlns='urn:xmpp:message-retract:1'/><reason>...</reason><occupant-id .../></moderate></message>`. Server broadcasts retraction to room. |
| **XEP-0461** | Message Replies | Stable | `<reply xmlns='urn:xmpp:reply:0' id='parent-id' to='sender@domain'><fallback xmlns='urn:xmpp:fallback:0' for='urn:xmpp:reply:0'/><quote>...</quote></reply>` + `<fallback><body>` for legacy clients. |
| **XEP-0444** | Message Reactions | Stable | `<reactions xmlns='urn:xmpp:reactions:0' id='target-id'><reaction>thumbs-up</reaction>...</reactions>`. Sent in `<message>`, replace semantics for same sender+target. |
| **XEP-0393** | Message Styling | Stable | Lightweight Markdown-like inline styling: `*bold*`, `_italic_`, `~strikethrough~`, `` `monospace` ``, triple-backtick code blocks ` ``` ` (with language hint), escape via `\`. Unstyled plain `<body>` + styled `<markup xmlns='urn:xmpp:styling:0'>` (or implicit). |
| **XEP-0382** | Spoiler Messages | Stable | `<spoiler xmlns='urn:xmpp:spoiler:0'><![CDATA[reason]]></spoiler>` child of `<message>` (with XEP-0393 formatting noting spoilers are content warnings). Client blurs/hides body until revealed. |
| **XEP-0385** | Stateless Inline Media Sharing (SIMS) | Stable | `<reference xmlns='urn:xmpp:reference:0' type='data' uri='...' media-type='image/png'/>` embedded in message body for public or encrypted media, avoiding full OOB clutter. |
| **XEP-0449** | Stickers | Stable | PubSub-based sticker pack discovery (`urn:xmpp:stickers:0`) + inline `<sticker xmlns='urn:xmpp:stickers:0'>` inside `<message>`. |
| **XEP-0402 / XEP-0048** | PEP Native Bookmarks 2 | Stable | Private PEP storage (`urn:xmpp:bookmarks:1`, `whitelist`/`whitelist+xmpp`/`private` access model) storing conference bookmarks (`jid`, `name`, `nick`, `password`, `autojoin`, `extensions`). |
| **XEP-0084 / XEP-0163 / XEP-0292** | Avatars & PEP / vCard4 | Stable | **XEP-0163** Personal Eventing Protocol (PEP); **XEP-0084** User Avatar (metadata + SHA-1/512 hash + data); **XEP-0292** vCard4 over XMPP (`urn:ietf:params:xml:ns:vcard-4.0`) with `FN`, `NICKNAME`, `PHOTO`, `ORG`, `URL`. |
| **XEP-0191** | Blocking Command | Stable | `<blocklist xmlns='urn:xmpp:blocking'/>` to query; `<block xmlns='urn:xmpp:blocking'><item jid='spam@example'/></block>` / `<unblock>`. |
| **XEP-0377** | Spam Reporting | Stable | `<report xmlns='urn:xmpp:reporting:1' reason='spam'><text>...</text></report>` inside a `<message>` forwarded from abusive user to server abuse address. |
| **XEP-0484** | FAST (Fast Authentication Streamlining Tokens) | Stable | `<fast xmlns='urn:xmpp:fast:0'/>` with `<token token='...'/>` inside SASL2's `<authenticate>` or `<continue>`. Token-based 0/1-RTT re-auth after initial SASL. |
| **XEP-0388 / XEP-0386** | SASL2 & Bind2 | Stable | **SASL2**: Client sends `<authenticate xmlns='urn:xmpp:sasl:2' mechanism='...'>` with optional inline `<bind xmlns='urn:xmpp:bind:0'>`, `<user-agent/>`, `<inline/>`; server responds `<success>` with `<inline><bind><jid>...</jid><bound/></bind></inline>`. **Bind2**: Capability `<bind xmlns='urn:xmpp:bind:0'><tag name='urn:xmpp:sm:3'/></bind>` allows binding simultaneously with SASL2 + SM enable in one round trip. |

### 2.3 Best UX Features Across Modern XMPP Clients

| Client | Platform / Stack | Signature UX & Engineering Innovations |
|---|---|---|
| **Conversations** | Android (Java/Kotlin) | Gold-standard mobile XMPP UX: AXOLOTL/OMEMO 0.3 & 0.8 with PIN/Trust UX, unified MAM + Carbons sync, Group Chat (MUC with non-anonymous/hats?), HTTP File Upload + encrypted attachments (AES-GCM), Voice notes with inline waveform, Share Location (geo: URI), Read receipts/typing, Inline edits/retractions, UnifiedPush, Battery/Doze resilience, Spam reporting. |
| **Dino** | Linux/macOS (Vala/GTK4) | Minimalist modern UI; strong OMEMO with device verification wizard, list/chat view responsive layout, inline image/video/preview, HTTP upload with background queue, MUC handle discovery, MAM backfill on scroll, conversation search, integrated call plugin (Jingle). |
| **Gajim** | Linux/Windows (Python/GTK) | Power-user features: Workspace/roster filtering, OMEMO 0.8 + legacy, MUC private messages + MUC MAM, Ad-Hoc Commands, Service Discovery browser, Jingle A/V + screen sharing, Plugins API, Bookmark management, XML console, Zero-config account discovery, Spell-check. |
| **Monal** | iOS/macOS (Swift) | Native Apple UI, APNs push with XEP-0357, background stream management resume, OMEMO with biometric keychain protection, voice/video Jingle, MUC notifications, avatar caching. |
| **Siskin** | iOS/macOS (Swift) | Clean multi-account & MUC UI, OMEMO, push, file upload, presence & status messages, fast account switcher. |
| **Cheogram / Snikket** | Android (Conversations fork) | Cheogram adds PSTN SMS/MMS/tel URIs via XMPP gateway + seamless channel commands. Snikket provides zero-config invite-based onboarding. |
| **Movim** | Web (PHP/JS) | Decentralized social + chat over XMPP (PubSub microblogging, communities, chatrooms, direct chat), REST/BOSH/WebSocket, rich attachments & stickers. |
| **Psi+ / Psi** | Desktop (Qt/C++) | Deep XMPP protocol introspection, XML log viewer, multi-account, strong Jingle (P2P + STUN/TURN), service discovery, custom icon packs, OTR/OMEMO. |
| **Poezio** | TUI (Python) | IRC-like tabbing and keybindings for XMPP, MUC & private chat views, bookmark autojoin, clean logs, command bar. |
| **Profanity** | TUI (C / ncurses) | High-performance C client: OMEMO + OTR (libotr/omemo), MUC, MAM, PGP (OpenPGP XEP-0373/0374), Carbons, SM, themes, `/msg`/`/join` ergonomics, plugin/UI hooks, low memory footprint. |
| **BeagleIM** | macOS (Swift) | Native macOS XMPP client (Tigase), OMEMO, Bookmarks 2, MAM, Carbons, Jingle calls, fast conversation switcher. |
| **Kaidan** | Qt/QML (Kirigami, Plasma Mobile/Desktop) | Modern mobile+desktop convergent UI, OMEMO 0.8 + legacy, HTTP upload, MAM, Message Correction/Retraction, Reactions, Smooth Kirigami UX. |

---

## 3. Deep Audit of Legacy `progressive-chat` Repositories

Audit performed read-only via `gh api` across `progressive-chat/progressive-android`, `progressive-chat/progressive-core`, `progressive-chat/progressive-cli`, `MaurerAnton/progressive-desktop`, plus `progressive-chat/progressive-chat` (the new pure-C++26 rewrite) and sibling protocol forks (`progressive-android-xmpp`, `progressive-android-irc`, `progressive-android-delta`, `progressive-android-telegram`, `progressive-android-lemmy`, `progressive-chat-reddit`, `progressive-qt`).

### 3.1 Inventory of High-Value Native/C++ Modules (`progressive-core` & `progressive-android`)

`progressive-core` contains ~450+ header/source pairs under `native/include/progressive/` and `native/src/`, plus a Qt-free core under `src/core/` (crypto/olm/megolm/cross-sign/sas/key_backup/ssss/decryptor/media_crypto, sync engine `fast_sync`, `state_resolver`, `timeline_state`, `room_state`, `sync_applier`, `http_client`, `thread_pool`, `sqlite_store`). The genuinely novel or high-leverage modules worth porting/reimplementing in pure C++26 are:

1. **Anonymity / Overlay Transport (`yggdrasil.hpp/cpp`, `proxy.hpp/cpp`, and `progressive-cli/cppcli/lib/http/proxy.cpp`)**:
   - `ProxyConfig` + `ConnectionType { Matrix, Onion, I2P, Yggdrasil, Direct, Custom }`:
     - Tor: SOCKS5 / SOCKS5h (`127.0.0.1:9050`) with remote DNS resolution (`socks5h`) so hostnames never leak locally.
     - I2P: HTTP proxy (`127.0.0.1:4444`) or SOCKS5 (`127.0.0.1:4447`).
     - Yggdrasil: IPv6 mesh (`200::/7`), `.ygg` domain detection, URL rewrite to `https://[200:...]:8448`, normalization/bracketing, peer routing.
   - Worth bringing into C++26: Unified `TransportPolicy` enum + pluggable socket connector interface in outer I/O shell, supporting Direct, SOCKS5(h), HTTP CONNECT, I2P, Yggdrasil, plus optional stream multiplexing/DoH. Enables privacy-first onboarding (Tor/I2P/Yggdrasil at login) for Matrix, IRC, XMPP, and Nostr/ActivityPub alike.

2. **Offline-First Queue, Backdated Creation & Deduplication (`message_queue.hpp`, `message_send_queue.hpp`, `offline_cache.hpp`, `live_draft.hpp`, `draft_manager.hpp`, `task_queue.hpp`)**:
   - **Offline cache budget allocator**: Priority-scored room cache (`computeRoomCacheScore`: priority base + DM/favourite/pinned bonuses + recency - age penalty; `allocateCacheBudget` distributes storage budget proportionally to top-N rooms).
   - **Message deduplication**: Character-trigram fuzzy similarity (`textSimilarity`, `checkDuplicate` threshold 0.95, whitespace/case normalization) to prevent double-send dupes across retries/sync/carbons.
   - **Message batching/aggregation**: Consecutive same-sender messages within configurable window (default 5 min) marked `isContinuation` (maps cleanly to Matrix `m.aggregated_events` and unified timeline grouping).
   - **Send queue + backdated room/message creation queue**: Offline compose queue persists outbound sends locally with temp event IDs and reconciles on reconnect (also reflected in `progressive-desktop` lessons: draft persistence, offline queue survival across restarts, optimistic UI).
   - **PinManager with TTL**: `PinnedMessage` supports optional `expiresAtMs` (auto-expiring pins) and `checkExpired()`.
   - **Draft manager (`draft_manager_full`) & Undo text manager (`text_undo_manager`)**: Per-room draft persistence and multi-step compose undo.

3. **Desync Detector & Cross-Server State Reconciliation (`desync_detector.hpp/cpp`)**:
   - **Two-part design**:
     - Part A: `DesyncDetector` tracks `serverEvents_[serverName] -> set<eventId>` and `eventTimestamps_[eventId] -> ts`. `checkDesync(roomId, currentServer)` compares views across multiple homeservers logged into the same room (multi-account federation), reporting `hasDesync`, `missingOnCurrent`, `missingOnOther`, `missingEventIds`, `missingServer`, human warning string, JSON report, and `shouldCheck(lastCheckMs, intervalMinutes)`.
     - Part B: `checkSyncDesynchronization(roomId, lastSyncMs, localEventIds, serverEventIds, localReadMarker, serverReadMarker, localMembership, serverMembership)` -> `DesyncCheckResult { isDesynchronized, reason, suggestedAction ("re-sync" | "clear_cache" | "re-login"), lastSyncAgeMs, missingEvents, extraEvents }`.
   - **Why bring into C++26**: Generalize beyond Matrix federation to **all protocols** (e.g., XMPP Carbons vs MAM vs local cache divergence; IRC bouncer `chathistory` vs local cache divergence; multi-relay Nostr view divergence). Expose explicit "State Reconciler" that detects gaps, merges missing events, resolves read-marker conflicts via LWW/HLC, and surfaces actionable diagnostics.

4. **Sync Analyzer & Latency Tracker (`sync_analyzer.hpp/cpp`, `latency_stats.hpp/cpp`, `sync_state_monitor.hpp/cpp`, `connection_monitor.hpp/cpp`, `network_monitor.hpp/cpp`)**:
   - **LatencyTracker**: Records `(timestampMs, latencyMs, serverName, endpoint, success)`. Computes `avg`, `min`, `max`, `median`, `p95`, `p99`, `stdDev`, `jitter` (avg absolute diff between consecutive samples), `packetLossRate`, `totalSamples`, `failedSamples`, window bounds, per-server slices, `prune(maxAgeSeconds)`, text/JSON formatters. Foundation for per-server health dashboard and smart server selection.
   - **SyncAnalyzer**: `SyncEvent` (`start`/`complete`/`error`/`timeout`, duration, eventsReceived, roomsUpdated, error, serverName) -> `SyncStats` (`successRate`, `avgDurationMs`, `avgEventsPerSync`, `totalUptimeMs`), `isSyncHealthy(stats, maxGapMs)`, `suggestSyncTimeout(stats)`. Also `InitSyncProgress` with ETA estimation (`estimateRemainingTime`) and ASCII progress bar formatter.
   - **UI integration from progressive-desktop**: Live status bar timers: `"Reconnecting (5s)"` and `"synced (last sync Xs ago)"` — simple, high-value UX that turns opaque network stalls into observable state.

5. **In-Chat LLM `/agent`, Translation & Smart Reply (`agent_executor.hpp/cpp`, `translate.hpp/cpp`, `smart_reply.hpp/cpp`, plus `progressive-cli` `llm_presets`, `llm_sse`, `agent_tools_*`, and `progressive-chat` `pchat.provider.*`)**:
   - **`/agent` Executor**: 9 chat-scoped tools (`read_messages`, `send_message`, `edit_message`, `search_messages`, `list_users`, `get_user_info`, `react_to_message`, `get_room_info`, `send_direct_message`). Builds system prompt in <1ms, parses tool calls in <1ms, supports multi-iteration tool loops safely. In C++26, generalize to protocol-agnostic chat tools (works on Matrix, IRC channels, XMPP MUC).
   - **Inline Translation Engine**: Protocol-agnostic prompt/response wrappers for OpenAI (`/v1/chat/completions`, `Bearer`) and Anthropic (`/v1/messages`, `x-api-key`, `anthropic-version: 2023-06-01`) plus local/custom OpenAI-compatible endpoints. Supports on-demand message translation with original/translated toggle.
   - **Smart Reply & Smart Reactions**: Heuristic offline pattern-based quick replies (`getPatternReplies`, `getDefaultReplies`, `getDefaultReactions`) + optional LLM prompt builders (`buildSmartReplyPrompt`, `buildSmartReactionPrompt`). Great for mobile/TUI UX without requiring cloud calls.

6. **Chat Export Engine (`exporter.cpp` & `account_export.hpp`)**:
   - Native C++ HTML, plain text, and JSON exporters (plus raw event dump). Note: `progressive-desktop` `memory/PROGRESS.md` explicitly highlighted the user request for room dump "format at least as useful as Element's": JSON (raw events) + readable HTML/text.
   - HTML exporter generates standalone doc with embedded CSS classes (`mx_ExportHeader`, `mx_EventTile`, `mx_EventTile_continuation`, `mx_EventTile_sender`, `mx_MessageTimestamp`, `mx_EventTile_body`, `mx_EventTile_content`, `mx_EventTile_attachment`, `mx_Attachment_name`, `mx_Attachment_size`, `mx_EventTile_reaction`). Benchmark: 10,000 events -> ~120ms HTML, ~40ms TXT, ~60ms JSON.
   - In C++26: Generalize `ChatExporter` to protocol-neutral `TimelineItem` (HTML self-contained with dark/light CSS, Markdown, TXT, JSON, and archive ZIP via `prgrssv`).

7. **Text Formatting, Rainbow Generator & Spoilers (`rainbow.cpp`, `spoiler_manager.hpp`, `text_formats.cpp`, `markdown.hpp/cpp`)**:
   - **CIELAB Rainbow Generator**: Ported from Element Android's `RainbowGenerator.kt`; uses CIELAB (`L*=75`, `a = chroma * 127 * cos(hue)`, `b = chroma * 127 * sin(hue)`) -> CIEXYZ -> linear RGB -> sRGB gamma correction. Perceptually uniform, UTF-8 codepoint aware, spaces remain uncolored (but advance hue). ~12x faster than Kotlin, zero heap allocations per char in C++. Note: For IRC (no HTML `<font>`), can map CIELAB to 24-bit truecolor or nearest 256-color ANSI/IRC hex color codes; for XMPP/Matrix, emit HTML/Markup.
   - **Spoiler Manager**: Wraps text and images in Matrix `<span data-mx-spoiler="...">...</span>` (and `||spoiler||` inline Markdown), tracks NSFW auto-spoiler, label, reason, strips spoilers before push notifications ("New spoiler message"). Maps to XMPP XEP-0382 `<spoiler>` and IRC/Matrix equivalents via unified `MessageStyle::spoiler`.

8. **Slash Command Engine (`slash_command.cpp`, `progressive-desktop` `slash_command_handler.cpp`)**:
   - 32+ commands ported from Element Android + desktop: `/me`, `/rainbow`, `/rainbowme`, `/spoiler`, `/shrug`, `/lenny`, `/tableflip`, `/plain`, `/whois`, `/ban`, `/unban`, `/ignore`, `/unignore`, `/op`, `/deop`, `/kick`/`/remove`, `/invite`, `/join`/`/j`/`/goto`, `/part`, `/roomname`, `/topic`, `/nick`, `/myroomnick`, `/markdown`, `/jumptodate`, `/agent`, `/createspace`, `/addToSpace`, `/joinSpace`, `/confetti`, `/snowfall`, `/help`, `/clear`, `/logout`.
   - C++26 Unified Slash Command Registry: Each command declares canonical syntax, protocol bindings (how to emit on Matrix vs IRC raw command vs XMPP IQ/MUC), permission requirements, and aliases, enabling both GUI completion popup and TUI/CLI parity.

9. **Notification Priority Engine (`notif_priority.cpp`, `push_translator.cpp`, `unified_push.cpp`)**:
   - Explicit 6-tier priority matrix: Incoming Call (Urgent, vibrate+wake) > Direct @mention (High, vibrate) > @room (High, vibrate+wake) > Keyword match (High bg / Normal fg) > DM (Normal, vibrate bg) > Favourite room (Normal) > Regular room (Low bg / Normal fg). Directly maps to IRC highlight/`MONITOR`/Soju push and XMPP `XEP-0357` + Carbons + CSI.

10. **Cross-Server / Multi-Protocol Bridges & Secondary Repo Findings**:
    - `progressive-cli`: Contains working C++ implementations of a basic `IrcClient` (`cppcli/lib/irc/irc_client.hpp` — TLS, JOIN/PART/PRIVMSG/NOTICE/WHOIS/TOPIC/NAMES, CTCP flag), `SlidingSync` (MSC3575 request/response structs + stateful list/subscription tracker), `room_sort.cpp` (10-tier relationship/favourite/DM/mention/unread/manual/recency sort), multi-format HTTP REST API (`JSON`, `text`, `Markdown`, `Gemtext`, `HTML`), WebSocket event bus, remote `serve --ttys` thin-client ASCII model, plus bridge stubs for DeltaChat (`dc_bridge`), TDLib (`tdlib_bridge`), Lemmy (`lemmy_client`).
    - `progressive-desktop`: Qt6 desktop architecture rules worth internalizing: `shared_ptr` ownership everywhere for long-lived async client/session objects (preventing use-after-free in thread-pool lambdas); strict handler propagation; no Qt in core; AArch64 libsodium caveats (ed25519 seed_keypair + crypto_box_seal_open quirks); dynamic message bubble width; room list right-click actions (copy room name, copy `matrix.to` link with `via`, focus composer, copy last message, pin room, anchor room position, view all members incl. invited/banned/ever-joined, room settings); room activity log (last 500 opens); event source viewer; own display name visible in room/composer header; decrypt-error badge visible on own bubbles; auto-cleanup/re-decrypt old "no key yet" placeholders when keys arrive.
    - `progressive-chat` (the new C++26 rewrite — `mux`/`skiff` + SDL3 + Skia + C++26 modules):
      - Already establishes a **sans-I/O protocol seam** (`pchat.provider.*` with zero sockets; `stream.feed()` accepts arbitrary byte chunks; `turns_of`, `wire_of`, `path_of`; SSE parser handling fragmented lines; `tool_calls[]` delta accumulation; `pchat.json` preserving member order and duplicate keys with explicit caller rule; `pchat.tools` pure tool definitions; `pchat.keep` SQLite persistence; `prgrssv` zip/JSON archive export).
      - Two architectural rules: (1) **No `#if` platform conditionals in source** — machine overlays selected by CMake (`opened.cc`, `opened_web.cc`); (2) **One module per file**, explicit named C++26 modules (`pchat.ui:composer`, `pchat.core`, `pchat.proto`), pure logic in `src/logic/` tested with zero UI/network, probes reading the rendered "glass" mirror.
    - **`progressive-qt`**: Targets Qt 5.6 / Android 2.3-4.x / low-end desktops — reinforces extreme memory/CPU frugality (zero-GC, compact data structures, low RAM footprint on PineTab/PinePhone).
    - **Sibling protocol repos** (`progressive-android-xmpp`, `-irc`, `-delta`, `-telegram`, `-lemmy`, `progressive-chat-reddit`): All are forks of the Matrix Element-Android-based codebase (`progressive-android`), not standalone protocol engines — confirming that unified multi-protocol support was desired historically but never cleanly unified in the Kotlin era. The new C++26 core is the first opportunity to do this properly.

### 3.2 Concrete Bugs / Anti-Patterns Learned from Legacy Repos to Avoid

From `progressive-desktop/AGENTS.md` and `bugs.txt` / `memory/PROGRESS.md`:
- Blocking history loading, layout, or image decoding on the UI thread caused "Not responding" freezes -> In C++26, **strictly sans-I/O + worker/actor separation**; UI renders only immutable frame snapshots produced by `before_frame`.
- Outbound Megolm/Olm sessions lost on restart (`client-comparison.md`) -> Persist all ratchet/session state transactionally in SQLite before acknowledging usage.
- Log spam (`ed25519Verify FAILED`, `verifyOtk INVALID` repeated thousands of times) -> Deduplicate/rate-limit verification errors per key/session.
- Hundreds of persistent "no key yet" placeholder bubbles -> Re-decrypt placeholder list once keys arrive, coalescing or replacing inline.
- Hardcoded theme colors -> All colors strictly from central `theme` module (`paints`).
- Missing per-test timeouts causing CI hangs -> Enforce mandatories per-test timeout in test harness.
- Manual `setClient()` propagation chain bug (40+ bugs B21..B40) -> Replaced in C++26 by value/reference lifetime ownership (`std::shared_ptr<CoreState>` injected once at root, no parent-child mutable pointer graphs).

---

## 4. Unified Multi-Protocol Abstraction Analysis: Matrix + IRCv3 + XMPP + Future Protocols in C++26 (`pchat.core` + `pchat.proto`)

### 4.1 Core Architectural Problem: Avoiding Lowest-Common-Denominator Loss

Naive multi-protocol clients collapse everything into a minimal `{room, sender, text}` struct and destroy protocol-native capabilities (e.g., IRC `CAP`/`batch`/`labeled-response`, XMPP `OMEMO` device lists + `XEP-0461` quotes + `MUC` roles, Matrix `state events`/`spaces`/`threads`/`RSA/Ed25519` cross-signing).

The solution is a **Superset Canonical Model (SCM) + Capability-Tagged Extensions + Protocol-Specific Retention**:
- Every canonical domain object carries:
  1. **Core universal fields** (stable typed C++26 structs: `AccountId`, `RoomId`, `ActorId`, `EventId`, `TimestampMs`, `HlcTimestamp`).
  2. **Capability bitset / feature matrix** (`CapSet`) declaring what the session actually supports right now (e.g., `HasReactions`, `HasEdits`, `HasRetraction`, `HasMultiline`, `HasThreads`, `HasReadMarker`, `HasTyping`, `HasChathistory`, `HasE2EE`, `HasE2EE_MultiDevice`, `HasPresence`, `HasCalls`, `HasFileUpload`, `HasMentions`, `HasStickers`, `HasSpoilers`, `HasChannelRename`).
  3. **Lossless raw wire retention** (`RawEnvelope` opaque byte/arena slice + protocol tag) stored optionally in archive/DB for exact replay, protocol-native debugging, export, and unrecognized extension preservation.
  4. **Typed extension bag** (`Ext` keyed by namespaced key, e.g., Matrix `m.relates_to`, XMPP `mam:result`/`occupant-id`, IRC `batch`/`label`/`account`/`msgid`) so protocol-specific metadata survives normalization without polluting core logic.
- **Graceful Degradation Policy (not Amputation)**:
  - When a user reacts on Matrix (`m.annotation`) and bridges/forwards to IRC without `draft/react`: core can either emit a `TAGMSG` if supported, or render a formatted `* nick reacted: <emoji>` fallback (opt-in setting), never silently dropping.
  - When a user edits on XMPP (`XEP-0308`) and counterparty lacks edit support: keep local edit history (`edit_history`) and show original vs edited clearly.
  - When E2EE is supported by protocol (Matrix Megolm/Vodozemac, XMPP OMEMO 0.8/0.3, Nostr NIP-44/NIP-59), crypto is a **protocol pipeline stage** inside the sans-I/O boundary, not an ad-hoc layer in UI.

### 4.2 C++26 Sans-I/O Protocol Trait / Variant Architecture

Following `progressive-chat/docs/PROTOCOL.md` (`pchat.provider` zero-socket principle) and modern sans-I/O state machine design:

```
+-------------------------------------------------------------------+
|  Frontends: SDL3+Skia UI | Android NativeActivity | WASM | TUI    |
+----------------------------+--------------------------------------+
                             | Pure Requests / Immutable Snapshots
+----------------------------v--------------------------------------+
|                        pchat.core                                 |
|  - Canonical domain types (Room, Actor, Message, EventId, HLC)    |
|  - Unified Timeline Store (aggregation, threads, edits, reactions)|
|  - Multi-account router & DesyncReconciler                        |
|  - Local SQLite persistence (pchat.keep) & ChatExporter           |
|  - Agent loop (`/agent`), Translate, SmartReply, SlashRegistry    |
|  - TransportPolicy (Direct/Tor/I2P/Yggdrasil/SOCKS5h)             |
+----------------------------+--------------------------------------+
                             | Protocol-neutral commands / events
+----------------------------v--------------------------------------+
|                        pchat.proto                                |
|  Trait: ProtoDriver                                               |
|    step(Input) -> (State', []OutboundFrame)                       |
|    on_timer(Now) -> []OutboundFrame                               |
|  Variant: std::variant<MatrixDriver, IrcDriver, XmppDriver,       |
|                       NostrDriver, ActivityPubDriver, Plugin>     |
|  Sub-traits / Modules:                                            |
|    - Codec (JSON / IRC line-tags / XML streaming / CBOR)          |
|    - CryptoPipeline (Olm/Megolm | OMEMO 0.8/0.3 | NIP-44/59)      |
|    - SyncEngine (Matrix Sync/SlidingSync | IRC CAP+CHATHISTORY+   |
|                  BOUNCER | XMPP SM+Carbons+MAM+FAST)              |
+----------------------------+--------------------------------------+
                             | OutboundFrame { target, proxy, bytes }
+----------------------------v--------------------------------------+
|                    pchat.io (Imperative Shell)                    |
|  - Async event loop (epoll/kqueue/IOCP/WASM async)                |
|  - TLS/Noise/WSS/TCP/UDP + SOCKS5h/HTTP/I2P/Yggdrasil sockets     |
|  - DNS / .onion / .i2p / .ygg resolution                          |
+-------------------------------------------------------------------+
```

#### C++26 Trait & Variant Sketch
```cpp
// pchat.proto (conceptual C++26 module interface)
export module pchat.proto;

import pchat.core;

export enum class ProtoKind : uint8_t { Matrix, Irc, Xmpp, Nostr, ActivityPub };

export struct OutboundFrame {
    ProtoKind    proto;
    TransportReq transport;
    std::vector<std::byte> payload;
};

export struct InboundChunk {
    ProtoKind    proto;
    AccountId    account;
    std::vector<std::byte> bytes;
    int64_t      receivedAtMs;
};

export struct ProtoEvent {
    ProtoKind proto;
    std::variant<
        Connected, Disconnected, CapabilitiesChanged,
        RoomListDelta, TimelineEvent, StatePatch,
        PresenceDelta, TypingEvent, ReadMarkerAccepted,
        CallSignal, ErrorEvent, ProtocolNotice
    > body;
};

export template <typename Self>
concept ProtoDriver = requires(Self& d, InboundChunk in, int64_t nowMs) {
    { d.kind() } noexcept -> std::same_as<ProtoKind>;
    { d.capabilities() } noexcept -> std::same_as<CapSet>;
    { d.feed(std::move(in)) } -> std::same_as<std::vector<ProtoEvent>>;
    { d.tick(nowMs) } -> std::same_as<std::vector<OutboundFrame>>;
    { d.submit(Command{}) } -> std::same_as<std::expected<RequestId, ProtoError>>;
};

export using AnyDriver = std::variant<IrcDriver, XmppDriver, MatrixDriver, NostrDriver>;
```

Each driver is **100% deterministic and sans-I/O**:
- `feed(InboundChunk)` parses arbitrary byte chunk sizes (fragmented TCP/TLS/XML/SSE chunks) using internal incremental decoders, advances the protocol FSM, and emits canonical `ProtoEvent`s + `OutboundFrame`s.
- `tick(nowMs)` drives timers (IRC `PING`/`PONG` timeout, IRC `+typing` expiry, IRC `chathistory` debounce, XMPP `XEP-0198` `<r/>` ack requests + reconnect resumption, XMPP CSI inactivity, Matrix sync long-poll timeout, SASL/OMEMO retry).
- Unit tests replay recorded wire captures (IRC lines, XMPP stanzas, Matrix `/sync` JSON, Nostr NIP-01 frames) without sockets, just like `pchat.provider.*` tests today.

### 4.3 Cross-Protocol Mapping Matrix (Lossless Superset Table)

| Concept | Matrix | IRC (IRCv3 / Bouncer) | XMPP (Modern XEPs) | Future (Nostr / ActivityPub) |
|---|---|---|---|---|
| **Account** | `@user:server`, `access_token` / SSO/OIDC | `nick` + SASL `account` + `network` / Soju bouncer network ID | `local@domain/resource` (JID, RFC 7622) | Nostr `npub` / secp256k1 pubkey; AP `Actor` URI |
| **Room / Channel** | `!opaque:server` (DAG state) or `#alias:server` | `#channel` + `casemapping`; `boiler`/Soju network namespace | MUC `room@muc.domain` / MIX channel | Nostr `e`/`p`/`h` (NIP-28/NIP-29) tags; AP `Collection`/`Group` |
| **Message ID** | `$event_id` | `@msgid=<opaque>` (IRCv3) | `<stanza-id>` / `<origin-id>` (XEP-0359) | Nostr `event.id` (sha256) |
| **Timestamp** | `origin_server_ts` | `@time=` (`server-time`) | `<delay stamp>` (XEP-0203) / XEP-0313 forwarded | Nostr `created_at` |
| **Sender Identity** | `sender`, `m.displayname` / room state | `nick!user@host` + `@account=` + `extended-join` realname | JID + MUC `occupant-id` + `nick` + vCard4 | Nostr `pubkey`; AP `attributedTo` |
| **Replies / Quote** | `m.relates_to {rel_type: m.in_reply_to}` | `@+draft/reply=<msgid>` | XEP-0461 `<reply id to>` + fallback | Nostr `e` tag with `reply` marker |
| **Threads** | `m.thread` (`rel_type`, `is_falling_back`) | No native standard (channel/thread convention) | No native standard (1:1 reply chain or MUC) | Nostr NIP-10 `e` root/reply markers |
| **Edits** | `m.replace` + `m.new_content` | Not in IRCv3 core (draft retract/edit emerging); local `edit_history` | XEP-0308 `<replace id>` (`urn:xmpp:message-correct:0`) | Nostr kind 30078 / replaceable events |
| **Deletes / Redaction** | `m.room.redaction` | `draft/message-redaction` / `REDACT` (emerging) | XEP-0424 `<retract>` + XEP-0425 MUC moderation | Nostr kind 5 deletion request |
| **Reactions** | `m.annotation` | `+draft/react=<emoji>` on `TAGMSG` | XEP-0444 `<reactions id><reaction>` | Nostr kind 7 reaction |
| **Mentions** | `m.mentions` + `m.room.member` + pill | `nick,` prefix + highlight rules | MUC nick mention + JID-based mentions | Nostr NIP-27 `p` tags |
| **Typing** | Ephemeral `m.typing` (`timeout`) | `+typing=active\|paused\|done` on `TAGMSG` | XEP-0085 `<composing/>`, `<paused/>`, `<active/>` | Ephemeral relay event |
| **Read Marker** | `m.read` receipt + `m.fully_read` + MSC2285 | `draft/read-marker` `MARKREAD` + `soju.im/read` | MAM cursor + XEP-0333 `<displayed-mark>` | Local + relay cursor |
| **History Backfill** | `/messages?dir=b&from=...` | `CHATHISTORY LATEST\|BEFORE\|AFTER\|AROUND` + `draft/event-playback` | XEP-0313 MAM 2 + RSM `<after>`/`<before>` | Relay `REQ` with `until`/`limit` |
| **Multi-Device Sync** | Server-side sync token (`next_batch`) + Sliding Sync | Bouncer (`Soju bouncer-networks`) + `echo-message` + `chathistory` | XEP-0280 Carbons + XEP-0198 SM + XEP-0313 MAM | Multi-relay subscriptions + NIP-59 wraps |
| **Auth & Fast Login** | `/login` -> `access_token`, refresh, OIDC/MAS | `CAP LS 302` + `SASL` (`PLAIN`/`EXTERNAL`/`SCRAM-SHA-256/512`) + `STS` | `STARTTLS`, XEP-0388 SASL2 + XEP-0386 Bind2 + XEP-0484 FAST | NIP-42 relay AUTH challenge |
| **E2EE** | Olm (1:1) + Megolm (group) + Cross-Signing + SSSS key backup | OTR/FiSH legacy; none in core IRCv3 | OMEMO 0.8 (`urn:xmpp:omemo:2`) + legacy 0.3 + XEP-0450 + AES-GCM file transfer | NIP-44 (1:1) + NIP-59 Gift Wrap + NIP-104 Marmot/MLS |
| **Presence / Status** | `m.presence` (opt-in), custom status | `AWAY`, `CHGHOST`, `SETNAME`, `MONITOR`, `WHOX` | `<presence>` + XEP-0084/0163 PEP + vCard4 | Nostr kind 0/10002 metadata |
| **File / Media** | `mxc://` content repo + encrypted attachments | `draft/file-upload` / URL OOB + DCC/XDCC | XEP-0363 HTTP Upload + XEP-0448/0447 SFS/AES-GCM + SIMS XEP-0385 | Blossom / NIP-94 |
| **Moderation** | Power levels (`m.room.power_levels`), kick/ban, `m.join_rules` | `MODE`, `KICK`, `BAN`, `INVITE`, `RENAME` | MUC affiliations/roles, XEP-0425, XEP-0191 blocking, XEP-0377 spam report | Relay policy / Mute lists (NIP-51) |
| **Calls** | `m.call.*` MatrixRTC / Element Call | None standard (DCC CHAT legacy) | XEP-0353 JMI + Jingle XEP-0166/0167/0176/0215 | Nostr NIP-53 live / NIP-AC |
| **Error Model** | Matrix `errcode` JSON (`M_FORBIDDEN`, `M_UNKNOWN_TOKEN`) | IRCv3 `FAIL`/`WARN`/`NOTE` + numeric fallback | RFC 6120 stanza errors (`auth`, `cancel`, `policy-required`) | Relay `OK false "error"` / AP HTTP problem+json |

### 4.4 Protocol-Specific Driver Responsibilities

1. **IRC Driver (`pchat.proto:irc`)**:
   - Line framing (`\r\n`), byte-length accounting accounting for UTF-8 and tag limits (4096 C2S / 8192 S2C).
   - `ISUPPORT` parser + `CASEMAPPING` normalizer.
   - `CAP 302` state machine + `SASL` (PLAIN/EXTERNAL/SCRAM-SHA-256) + `STS` policy enforcement.
   - `BATCH` / `labeled-response` correlation table + `standard-replies` error decoder.
   - Soju bouncer multiplexing (`bouncer-networks` + `bouncer-networks-notify`): exposes each upstream network as a sub-account/network node sharing one socket.
   - `chathistory` + `draft/event-playback` + `draft/read-marker` + `draft/multiline` + `draft/react`/`reply`/`typing`/`channel-rename`/`no-implicit-names`.
   - Optional DCC/XDCC module (with strict anti-bounce/safe-IP enforcement) separated from core text path.
   - Lazy member loading via `WHOX` when `draft/no-implicit-names` is active.

2. **XMPP Driver (`pchat.proto:xmpp`)**:
   - Incremental streaming XML parser (namespace-scoped, bounded depth/size, prevents entity expansion).
   - Transport: TCP+TLS `STARTTLS`, Direct TLS, or WebSocket RFC 7395.
   - Fast login pipeline: SASL2 (XEP-0388) + Bind2 (XEP-0386) + FAST (XEP-0484) with fallback to RFC 6120 SASL + RFC 6121 bind.
   - Session continuity: XEP-0198 Stream Management (`<r/>`/`<a h>` + resume), XEP-0352 CSI (`active`/`inactive`), XEP-0199 ping.
   - Sync: XEP-0280 Carbons + XEP-0313 MAM 2 + XEP-0359 stanza-id dedup; RSM pagination.
   - MUC (XEP-0045): join, subject, role/affiliation, status codes, mediated/direct invites (XEP-0249), MAM per MUC.
   - PEP/PubSub (XEP-0163): Bookmarks 2 (XEP-0402), Avatar (XEP-0084), vCard4 (XEP-0292), Stickers (XEP-0449).
   - Rich messaging: XEP-0308 correction, XEP-0424 retraction, XEP-0425 moderation, XEP-0461 replies, XEP-0444 reactions, XEP-0393 styling, XEP-0382 spoilers, XEP-0385 SIMS.
   - Crypto pipeline: Dual-stack OMEMO 0.8 (`urn:xmpp:omemo:2`) + legacy 0.3 + XEP-0450 trust, AES-256-GCM file sharing (XEP-0448).
   - Calls: XEP-0353 JMI signaling -> XEP-0166/0167/0176/0215 Jingle state machine (media plane delegated to outer WebRTC/toolkit).
   - Blocking (XEP-0191) & Spam Reporting (XEP-0377).

3. **Matrix Driver (`pchat.proto:matrix`)**:
   - Sync strategy: Sliding Sync (MSC3575 / Matrix v1.6+) when advertised, falling back to `/sync` with filters + `timeout`.
   - E2EE: Pure C++/Rust-FFI (Vodozemac / libolm compatibility until migration complete) for Olm/Megolm, Cross-Signing, SSSS, Key Backup, SAS verification, and media crypto. (Note: keep crypto primitives behind a narrow `CryptoProvider` trait so pure-C++26 or audited Rust `vodozemac` backend can be swapped cleanly.)
   - State resolution (`state_resolver`), timeline chunking, aggregation (`m.replace`, `m.annotation`, `m.in_reply_to`, `m.thread`), spaces, MSC3030 `jump to date` (`/timestamp_to_event`), MSC4142 intentional mentions.
   - Sliding Sync + e2ee backfill + local SQLite cache.

4. **Future Protocol Drivers (Out-of-Tree / Plugin Ready)**:
   - **Nostr (`pchat.proto:nostr`)**: Multi-relay `REQ`/`EVENT` subscriptions (NIP-01), NIP-42 auth, NIP-44 encryption + NIP-59 Gift Wrap pipeline, NIP-10 replies, NIP-28/NIP-29 channels, NIP-50 search, replaceable/deletion events. Maps cleanly to `ProtoDriver` as a multi-relay fan-out state machine.
   - **ActivityPub (`pchat.proto:activitypub`)**: Actor inbox/outbox delivery, LDN webhooks, `Create`/`Update`/`Delete`/`Announce`/`Undo`/`Like` activities mapped to `TimelineEvent`, HTTP Signatures (RFC 9421 / draft-cavage), followers/collections -> rooms, actor URIs -> actors.
   - **Bridges**: DeltaChat / TDLib / Lemmy / Reddit / IRC-XMPP-Matrix bridges can either live as `ProtoDriver` implementations (when native protocol is wanted) or via server-side Application Services / bridges (preferred to avoid heavy third-party SDK linkage in a pure C++26 core).

### 4.5 Key C++26 Engineering Recommendations

1. **Zero-Policy-Upper-Bound on Protocol Fidelity**: Treat `pchat.proto` as a pure superset engine where each driver owns its wire grammar, crypto pipeline, and sync FSM; `pchat.core` owns cross-protocol domain invariants, local SQLite storage, timeline aggregation, export, reconciliation, search, and LLM/agent tooling.
2. **Capability-Driven UI Rendering**: UI queries `CapSet` + per-event `CapabilityBadge` to enable/disable affordances (edit, react, retry, typing, read marker, spoiler, multiline) rather than hardcoding protocol checks (`if proto == IRC`) in UI code.
3. **Hybrid Logical Clocks (HLC) + `server-time`/`origin_server_ts`/`XEP-0203`**: Normalize event ordering with `(server_timestamp, hlc_tiebreak)` while retaining exact origin timestamps per protocol.
4. **Dual-Storage Architecture**:
   - Hot in-memory `TimelineCache` (O(1) lookup by `EventId`, relation map `sourceEventId -> reactions/replies`, room unread/highlight counters).
   - Transactional SQLite (`pchat.keep`) with outbox queue table for offline/backdated sends, per-room draft table, E2EE ratchet/session store, read-marker table, and desync audit log.
5. **Privacy & Transport Matrix First-Class**:
   - `TransportPolicy` selected per account (Direct / Tor SOCKS5h / I2P / Yggdrasil / Custom) lives above sockets and below protocol drivers; protocol drivers never touch sockets directly.
   - WebSocket/WSS support first-class for Matrix, XMPP (RFC 7395), IRC (WebSocket gateways), Nostr, and Web/WASM builds (especially since WASM in browsers only exposes `fetch`, `WebSocket`, and `WebTransport`).
6. **Legacy Repo Porting Priority Matrix**:
   - **Tier 1 (Immediate core value)**: `Proxy/Yggdrasil/Tor/I2P` transport policy; `LatencyTracker` + `SyncAnalyzer` (with UI reconnect/sync timers); `DesyncDetector` generalized to all protocols + `checkSyncDesynchronization`; `MessageQueue` (offline/backdated queue + fuzzy dedup + continuation batching); `ChatExporter` (HTML/TXT/JSON); `SlashCommandRegistry`; `SpoilerManager`; `RainbowGenerator` (CIELAB); `NotificationPriorityEngine`.
   - **Tier 2 (Power/Agent features)**: `/agent` 9-tool chat executor; inline LLM translation (OpenAI/Anthropic/compatible); `SmartReply`/`SmartReactions`; `DraftManager` + `TextUndoManager`; `PinManager` with TTL; `EventCache` context-menu fast path (<1 ms); `RoomActivityLog` + custom room pin/anchor sort; `EventSourceViewer`; dynamic message bubble width; auto-redecrypt placeholder cleanup.
   - **Tier 3 (Protocol depth)**: Full OMEMO 0.8 + 0.3 + XEP-0450; Matrix Cross-Signing + SSSS + Key Backup + Sliding Sync; IRCv3 full set incl. `chathistory` + `draft/event-playback` + `bouncer-networks` (Soju) + `standard-replies`; XMPP SASL2/Bind2/FAST + SM + Carbons + MAM 2 + JMI/Jingle signaling; DCC/XDCC opt-in module.

---

## 5. References & Sources

- IETF / IANA / IRCv3 specifications (ircv3.net): CAP 302, message-tags, batch, server-time, chathistory, echo-message, labeled-response, account-notify, account-tag, extended-join, multi-prefix, away-notify, setname, chghost, invite-notify, standard-replies, STS, SASL, and drafts: `read-marker`, `multiline`, `react`, `reply`, `typing`, `channel-rename`, `event-playback`, `no-implicit-names`.
- Bouncers & IRC clients: Soju (`soju.im/bouncer-networks`, `chathistory`), ZNC, Ergo, Halloy, Senpai, Goguma, WeeChat, Irssi, HexChat, TheLounge, Igloo, Palaver, LimeChat, Textual, Colloquy, Quassel, Konversation.
- XMPP Standards Foundation (xmpp.org): RFC 6120/6121/7622/7395 and XEPs 0384 (OMEMO 0.8/0.3), 0313 (MAM 2), 0280 (Carbons), 0198 (SM), 0352 (CSI), 0357 (Push), 0363/0447/0448 (Upload/SFS/ESFS), 0045 (MUC), 0249 (Direct Invite), 0369 (MIX), 0166/0167/0176/0215/0293/0353 (Jingle/JMI), 0308 (Correction), 0424 (Retraction), 0425 (Moderation), 0461 (Replies), 0444 (Reactions), 0393 (Styling), 0382 (Spoilers), 0385 (SIMS), 0449 (Stickers), 0402 (Bookmarks 2), 0084/0163/0292 (Avatars/PEP/vCard4), 0191 (Blocking), 0377 (Spam Reporting), 0484 (FAST), 0388 (SASL2), 0386 (Bind2).
- XMPP clients: Conversations, Dino, Gajim, Monal, Siskin, Cheogram/Snikket, Movim, Psi+, Poezio, Profanity, BeagleIM, Kaidan.
- GitHub org `progressive-chat` & `MaurerAnton`: `progressive-android`, `progressive-core`, `progressive-cli`, `progressive-desktop`, `progressive-chat` (C++26 mux/skiff rewrite), `progressive-qt`, and protocol forks.
