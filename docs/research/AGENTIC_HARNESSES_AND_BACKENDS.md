<!-- SPDX-License-Identifier: AGPL-3.0-only -->
# Exhaustive Research Report: Agentic AI Coding Harnesses, Protocols, Execution Backends, and AGPL-3.0-only Boundaries for Progressive Chat

**Target Application:** Progressive Chat — a 500k+ LOC pure C++26 cross-platform (desktop, mobile/tablet, Linux/macOS/Windows/Android/iOS) chat + agentic workspace application.  
**Primary License Constraint:** `AGPL-3.0-only` (GNU Affero General Public License v3.0 only).  
**Date:** 2026-12-23

---

## 0. Executive Summary

Modern agentic coding harnesses have converged around a small set of recurring architectural primitives, while diverging sharply on **how much structure to impose on the model**:

1. **Minimalist / Model-Driven Pole (FreeHand, Pi):** Tiny system prompts (~200 words to <1,000 tokens), 1–4 primitive tools (`bash`, `read`, `write`, `edit`), model-managed context compaction, tree-structured session histories, and zero hidden prompt inflation. Best for frontier reasoning models (demonstrated to cut token cost ~49% and improve benchmark scores by ~5.1 points on frontier models, while underperforming on weaker models without scaffolding).
2. **Structured Runtime / OS-Boundary Pole (Codex, Claude Code, OpenCode, Antigravity):**
   - **Decoupled client/server daemon** exposing REST/SSE/WS/Connect-JSON RPCs with OpenAPI/North-star contracts so mobile, desktop, TUI, and IDE share one live session.
   - **Graduated permission + OS-level sandboxing** (macOS Seatbelt, Linux Landlock + seccomp + unprivileged user namespaces / bubblewrap, Windows restricted tokens / AppContainer / MXC) separated from **approval policies** (`suggest`, `auto-edit`, `full-auto`, `default`, `acceptEdits`, `plan`, `dontAsk`, `bypassPermissions`).
   - **Deterministic lifecycle hooks** (`SessionStart`, `PreToolUse`, `PostToolUse`, `Stop`, `SubagentStop`, `PreCompact`, `Notification`) that turn advisory markdown rules into hard programmatic guardrails.
   - **Shadow-git checkpoint/rewind and session forking** for non-destructive experimentation and instant rollback.
   - **Multi-agent orchestration** (swarm coordinator, named workers, idle sleep without token burn, shared message board, verifier agent, artifact/plan/walkthrough side panel).
3. **Persistent Personal Agent Pole (Hermes Agent):** Cross-session episodic + semantic memory (SQLite FTS5 + vector index), self-evolving `SKILL.md` playbooks, internal cron scheduler, and omnichannel messaging gateway with mid-loop interruption.
4. **Remote & Offline-First Execution Pole (`agyremote`, SSH/Mosh/tmux, Termux bridge):**
   - Antigravity's local C++26 scratch repos (`antigravity-remote-server` / `agyremote` and `antigravity-custom-models`) already demonstrate production-grade C++26 patterns for a single binary multiplexing HTTP/1.1, local TLS, HTTP/2 (`nghttp2`), and WebSockets; 60-second minted CSRF auth; SSH stdin/stdout marker bootstrap; forkpty terminals; and an **offline-server WebSocket egress relay** with `/proc`-tree per-agent network attribution. These are clean, locally owned `AGPL-3.0-only` C++26 references.
5. **Interoperability Layer (MCP, ACP, A2A, LSP, `AGENTS.md`/`SKILL.md`):**
   - **MCP:** Tool/resource/prompt integration (`stdio` + Streamable HTTP + OAuth 2.1 PKCE + elicitation).
   - **ACP:** Editor/chat-client-to-agent JSON-RPC 2.0 over stdio (or Streamable HTTP/SSE), `session/prompt` with cooperative client permission gating.
   - **A2A:** Horizontal agent-to-agent collaboration via Agent Cards (`/.well-known/agent-card.json`), 9-state Tasks, Artifacts, SSE streaming, push notifications; Linux Foundation / AAIF governed.
   - **LSP:** Semantic code intelligence (`definition`, `references`, `publishDiagnostics`, `WorkspaceEdit`, call hierarchy, `workspace/symbol`).
   - **`AGENTS.md` + `SKILL.md` (agentskills.io):** Progressive disclosure (YAML frontmatter metadata -> on-demand body -> scripts/references) preventing context rot.
6. **Mobile / Touch / Background Resilience:** Shadow-daemon architecture, WAL-backed SQLite atomic checkpoints, remote-first ephemeral server execution on iOS, Android Termux local bridge + foreground service, Live Activities / Dynamic Island / rich notifications, tap-to-approve diff cards, context ring meter, cost budget caps, code-aware voice dictation, and strictly gated `/agent` chat-room bridges (Matrix/IRC/XMPP) with strict permission gates.
7. **AGPL-3.0-only Legal Hygiene:** Cleanly safe to build clean-room C++26 implementations of open standards and link with permissive/copyleft-v3 libraries (`Apache-2.0`, `MIT`, `BSD-3-Clause`, `Zlib`, `ISC`, `GPL-3.0`, `LGPL-3.0`, OpenSSL 3+, `libnghttp2`, `libssh2`, `llama.cpp`). Strictly avoid `GPL-2.0-only`, proprietary SDKs/runtime bindings, SSPL/BUSL/non-commercial/source-available code, and copying proprietary Antigravity/Claude/Codex binaries or internal strings.

---

## 1. Major Agent Harness Deep Dives

### 1.1 FreeHand (`microsoft/FreeHand`)

- **License:** MIT (permissive; cleanly usable/referenceable under AGPL-3.0-only).
- **Core Thesis — "The Bitter Lesson Comes to Agent Harnesses":** Heavy harnesses act as a *crutch* for weaker models but become a *cage* for frontier models by forcing rigid workflows, inflating context cost, and restricting self-correction.
- **Primitive Architecture:**
  1. **Single Shell Tool (`bash`):** Instead of dozens of bespoke file/search/patch tools, exposes one shell interface; the model dynamically chooses timeouts, scripts, builds, and inspection commands.
  2. **~200-Word System Prompt (`src/freehand/prompt.md`):** Purely states runtime facts (cwd, OS, shell, git root) without procedural hand-holding.
  3. **Model-Managed Context & Memory:** Instead of hidden FIFO/truncation heuristics or forced threshold compaction, the transcript file is visible/editable to the model so it prunes verbose logs and summarizes state on its own terms.
  4. **Resource Meter:** Per-turn telemetry (token counts, cumulative cost, elapsed time, context occupancy) enables model self-pacing.
- **Reported Results:** Evaluated across 5 domains and multiple frontier model families; outperformed first-party harnesses by ~5.1 pts on average while reducing cost ~49% and wall-clock runtime — only for frontier-class models; weaker models regress without scaffolding.
- **Progressive Chat Takeaway:** Offer a **selectable Harness Dialect**:
  - *Minimal / Bitter-Lesson Mode* (1 shell tool + compact prompt + editable transcript/compaction tool + resource meter).
  - *Scaffolded Mode* (full toolbelt, plan/build agents, LSP, hooks, subagents) for smaller/local models (e.g. on-device GGUF via `llama.cpp` or Ollama/vLLM).
  - Allow per-agent and per-conversation switching without changing protocol core.

---

### 1.2 OpenCode (`sst/opencode` / `opencode-ai/opencode`)

- **License:** MIT.
- **Client/Server Architecture:**
  - Local or remote daemon (`opencode serve`) owns sessions, config, permissions, plugins, and tool orchestration.
  - Exposes an **OpenAPI-specified HTTP/REST API** plus **SSE / WebSocket streaming** for real-time event delivery.
  - Any client (TUI, desktop, IDE extension, mobile app, custom C++26 client) interacts over the exact same wire contract.
- **Agents & Modes:**
  - **`build` (primary):** Full file edit, patch, shell execution, test running.
  - **`plan` (primary):** Exploration and blueprint design; edits/bash gated to `ask`/blocked.
  - **Subagents:** `explore` (read-only fast search), `general` (multi-step research), custom agents (`.opencode/agents/*.md`).
- **LSP-Aware Code Intelligence:**
  - Built-in `lsp` tool queries running language servers for definitions, references, diagnostics, and symbol search, reducing blind grep overhead.
- **Tools:** `read`, `edit`, `apply_patch`, `grep`, `glob`, `bash`, `todowrite`, `question`, `webfetch`, `websearch`, `lsp`, `skill`, MCP tools, custom plugin tools.
- **Permissions & Policies:**
  - Hierarchical per-agent rules: `allow` / `deny` / `ask`, including **glob-pattern maps for bash commands** (e.g., allow `git status*`, `pnpm test*`; deny `rm -rf*`).
  - Enterprise/**Policy** layer: non-prompting hard tightening overrides (e.g., globally disabling a provider/integration regardless of session config).
- **Git Snapshots, Revert, Undo & Session Forking:**
  - Uses a **separate hidden Git repository** (`~/.local/share/opencode/snapshot/<project-id>`) rather than polluting the user's `.git` history.
  - Captures incremental snapshots before/after tool steps; `/undo` or message revert restores working-tree files.
  - **Session Forking** (`POST /api/session/{id}/fork`): clones message history up to any message into a new child session with ancestor link.
- **Context Compaction & Doom-Loop Detection:**
  - Dedicated compaction agent/strategy summarizes long sessions.
  - Tracks identical sequential tool invocations / repeated failed calls to interrupt infinite loops instead of draining token budgets.
- **Extensibility:** Custom commands, custom agents, plugins, MCP servers.

---

### 1.3 Antigravity (Orchestration, Subagents, Swarms, Local C++26 Ecosystem)

- **Core Architectural Primitives:**
  - **Subagents & Swarms (`/swarm`):**
    - Coordinator splits objective into parallel named workers (`@parser`, `@api-tests`, `@docs`, custom `.agents/agents/*.md`), each in an isolated context window.
    - **Shared Message Board:** Public sync, blockers, and human steering; **idle agents sleep at zero token cost** while waiting on the board.
    - **`@verifier` Agent:** Independent review/test/verification gate (frequently using browser automation) before merges.
    - **`run-workflow` Scripts:** Programmatic multi-agent pipelines (`parallel()`, `pipeline()`, phases).
  - **Artifacts, Plans & Walkthroughs:**
    - Right-hand Overview side panel persists Implementation Plans, diffs, terminal logs, and post-execution **Walkthroughs** explaining what was built and where logic resides.
  - **Rules, Skills & Slash Commands:**
    - Auto-discovered from workspace and `~/.gemini`: `AGENTS.md`, `GEMINI.md`, `.agents/rules/*.md`, `SKILL.md` skills, slash commands.
  - **Custom Model Subagent Routing (`antigravity-custom-models`):**
    - Local C++26 gateway (`127.0.0.1:24190`) that multiplexes HTTP/1.1, local TLS (auto-generated ECDSA P-256 CA), and HTTP/2 (`libnghttp2`).
    - Translates OpenAI Chat, OpenAI Responses, and Anthropic Messages APIs (with sliding `ephemeral` prompt-cache breakpoints, adaptive/budgeted thinking, ReplayCache).
    - Dual-wire subagent classifier + deterministic `invoke_subagent` bridge allowing per-mode model overrides (e.g., fast local model for `research`, frontier model for parent).
    - Read-only stdio MCP server (`mcp.cpp`) plus loopback DNS-rebinding/SSRF protections.
  - **Headless Remote Server (`agyremote` in `antigravity-remote-server`):**
    - Single C++26 binary replacing proprietary remote language server; implements SSH bootstrap protocol, Connect-JSON RPCs, PTY terminals, sidecars, workspace safe-path resolution, and offline egress relay (detailed in Section 2.1).

---

### 1.4 Claude Code (Anthropic)

- **License / Nature:** Proprietary CLI harness, but its **protocols and conventions** (hooks JSON schema, `CLAUDE.md` format, MCP, permission semantics) are widely documented and open standards. Clean-room reimplementation in C++26 under AGPL-3.0-only is legal and standard.
- **Lifecycle Hooks:**
  - Configured in `.claude/settings.json` (plus user/project scopes). Shell commands, HTTP endpoints, or MCP tools receive JSON via `stdin`; exit codes + stdout JSON control execution.
  - **Events:**
    - `SessionStart` (startup/resume/clear; context injection)
    - `PreToolUse` (**only hook able to block a tool call**, e.g., exit code `2` or JSON `deny`; hard policy enforcement overriding prompt drift and even `bypassPermissions`)
    - `PostToolUse` (after successful tool call; auto-format, lint, log, side effects)
    - `Stop` (end of turn; can block/force continuation if tests fail)
    - `SubagentStop` (when a subagent finishes)
    - `PreCompact` (before compaction/summarization; snapshot transcript)
    - `Notification` (desktop/mobile notifications)
  - Handlers can execute asynchronously to avoid blocking the loop.
- **Permission Modes:**
  - `default` (manual prompt for edits, bash, network)
  - `acceptEdits` (auto-approve file edits + common fs ops; still prompt bash)
  - `plan` (read-only exploration + plan generation until approved)
  - `auto` (classifier-assisted auto-approval of routine safe calls)
  - `dontAsk` (auto-deny anything that would prompt; ideal for CI)
  - `bypassPermissions` (`--dangerously-skip-permissions`; only in throwaway containers/VMs; explicit `deny` rules still apply)
  - Bash commands screened via tree-sitter AST parsing, static security checks, and path constraints.
- **Memory & Hierarchical `CLAUDE.md`:**
  - Loaded across enterprise/user -> project root -> subdirectory hierarchy; persistent rules survive compaction, while transient chat state is compacted.
- **Worktree Isolation:** Uses `git worktree` to isolate parallel subagent/experimental worktrees without touching the main working tree.
- **Background Bash & Tasks:** Persistent background shells, long-running dev servers/test loops with output polling and notifications.
- **Context Compaction & Caching:**
  - Auto-compaction summarizes older turns / clears bloated tool payloads while preserving `CLAUDE.md` and re-injected hook state.
  - Uses Anthropic **prompt caching** (`cache_control: {type: "ephemeral"}`) on stable system/tool prefixes and **adaptive / interleaved extended thinking**.
- **MCP & Subagents:** Native MCP support (`stdio`, `SSE`, `Streamable HTTP`), naming `mcp__server__tool`, governed by same `PreToolUse`/`PostToolUse` hooks.
- **Checkpoint / Rewind (`/rewind`):** Persists file snapshots before edits across sessions; steps backward rolling back code + conversation. Caveat: raw side effects inside `Bash` are outside simple edit checkpoints unless combined with git snapshots/sandboxing.
- **Observability:** Per-session token & USD cost tracking, `/cost`, `/context`, custom slash commands.

---

### 1.5 Hermes Agent (`NousResearch/hermes-agent`)

- **License:** Open-source (MIT/community permissive; verify exact repo LICENSE before copying code).
- **Self-Hosted Persistent Personal AI Runtime:**
  - **Persistent Memory Stack:**
    - SQLite + **FTS5** full-text search over cross-session histories + background LLM summarization + semantic caching/compression.
    - Vector store (Chroma/Pinecone/Weaviate or embedded local index) for episodic and procedural recall.
    - Dialectic user-modeling layer (e.g., Honcho-style preferences/constraints profile).
  - **Self-Evolving Skills Engine:**
    - After solving complex multi-step tasks, abstracts the successful execution trajectory into a portable `SKILL.md`/JSON skill (`agentskills.io` compatible), embeds it, and retrieves via cosine similarity on future tasks — updating success metrics recursively.
  - **Built-in Cron / Autonomous Scheduler:**
    - Internal scheduler spawns isolated background agent runs with full tool/memory/skill access (briefings, audits, backups) and pipes outputs via the Gateway.
  - **Multi-Platform Messaging Gateway (`gateway/`):**
    - Unified adapter layer (Telegram, Discord, Slack, WhatsApp, Signal, CLI) normalizing events into a standard schema mapped to persistent threads.
    - **Cross-platform continuation** (start in Telegram, inspect/resume in CLI) and **mid-loop interruption** (inject new user steering while agent runs).
    - Tool runtime abstraction isolates platform I/O from `AIAgent` loop.

---

### 1.6 Codex (`openai/codex`)

- **License:** Apache-2.0 (Rust CLI). Cleanly compatible with AGPL-3.0-only (clean-room C++26 or attribution).
- **Core Architecture:**
  - Modular Rust workspace (`cli`, `tui` Ratatui/Crossterm, `core` AgentLoop, platform sandbox modules, cloud task client).
  - Uses **OpenAI Responses API** (`/v1/responses`) with streaming, server-side reasoning blocks, native tool calls, and configurable **reasoning summaries** (`auto`, `concise`, `detailed`, `none`).
- **Structured Code Edits (`apply_patch`):**
  - Model emits structured patch envelopes (`create`, `update`, `delete`) rather than full overwrites; harness parses, applies atomically, and feeds structured errors back for self-correction.
- **OS-Level Sandboxing (Decoupled from Human Approvals):**
  - **macOS (Seatbelt):** `sandbox-exec` with custom `.sb` default-deny profiles whitelisting workspace writes.
  - **Linux / WSL2:** `bubblewrap` (`bwrap`) + unprivileged user namespaces + **Landlock** (kernel LSM FS restriction) + **seccomp** (syscall/network block e.g. `connect`/`bind`). Note: Ubuntu's `kernel.apparmor_restrict_unprivileged_userns=1` may require AppArmor profile handling.
  - **Windows:** Restricted low-privilege tokens / MXC sandbox library.
  - **Modes:** `read-only`, `workspace-write` (default; protects `.git/`, `.codex/`, `.aws/`, configurable `writable_roots`; network restricted by default), `danger-full-access` (only in external containers/VMs).
- **Approval Policies & Auto-Review:**
  - `suggest` (propose only), `auto-edit` (edit files within sandbox, prompt for shell), `full-auto` (autonomous in sandbox), plus `on-request` / `never` and **auto-review** secondary policy/reviewer agent.
- **Parallel Cloud & Local Execution:** Isolated cloud containers for async multi-task runs alongside local CLI.
- **`AGENTS.md` Standard:** Auto-discovered root/nested instruction files injected at startup.

---

### 1.7 Other Notable Best-Practice Agents

| Agent | License | Signature Architectural Contributions |
| :--- | :--- | :--- |
| **Aider** | Apache-2.0 | **Tree-sitter Repo-Map:** Parses syntax trees to extract classes/functions/call graphs and ranks symbols via graph relevance (PageRank-like) into a compact token-efficient map. **Architect / Editor Split:** Heavy reasoning model plans; fast/cheap model applies edits. Strong git-native auto-commit workflow. |
| **Cline / Roo Code** | Apache-2.0 | IDE-integrated agentic sidebar; **shadow-git checkpoints** with restore/diff per message; **browser-use** headless automation/visual verification; **mode switching** (Architect, Code, Ask, Debug, Orchestrator) with per-mode tool scopes; custom MCP marketplace. |
| **Goose (Block)** | Apache-2.0 | Local-first generalist engineer; **Recipes** (portable YAML/JSON repeatable workflow templates with parameter schedules and extensions); **MCP-native** architecture where even internal tools are exposed via MCP extensions. |
| **Pi (`badlogic/pi-mono`, Mario Zechner)** | MIT | Radical minimalism: **4 tools** (`read`, `write`, `edit`, `bash`), `<1000`-token transparent custom `system.md`, **tree-structured session `/tree`** for branching without restarting, zero hidden state injection, progressive-disclosure CLI skills instead of bloated MCP schemas, clean `pi-ai` unified provider abstraction. |
| **SWE-agent (Princeton)** | MIT | Formalized **ACI (Agent-Computer Interface)**: Linting guardrails on edits, concise windowed file viewer, explicit search/navigation commands, deterministic error feedback optimized specifically for LLM token economics. |

---

## 2. Execution & Backend Protocols (C++26 Implementation Blueprint)

### 2.1 `agyremote` — Local C++26 Reference (`antigravity-remote-server`)

Reviewed directly from `/home/user/.gemini/antigravity/scratch/antigravity-remote-server/docs/ARCHITECTURE.md` and `docs/EGRESS_LOGGING.md`.

- **License:** `AGPL-3.0-only` (same as Progressive Chat; directly reusable patterns/modules with attribution).
- **Single-Binary Multiplexed Transport:**
  - `agyremote serve` listens on loopback and peeks first byte to demultiplex: plain HTTP/1.1, TLS 1.2/1.3 (auto-generated local ECDSA P-256 CA + `ca-bundle.pem`), HTTP/2 (`h2`/`h2c` via `libnghttp2` ALPN), and WebSocket upgrades directly in HTTP/1.1 stream.
  - Discovery file written to `~/.gemini/<appDataDir>/daemon/ls_<sha256(workspace_id)[:16]>.json` containing `pid`, `httpsPort`, `httpPort`, `lspPort`, `lsVersion`, `csrfToken`.
- **SSH Bootstrap Protocol:**
  - Client connects via OpenSSH:
    ```text
    ssh -T -D 127.0.0.1:<socksPort> -o ExitOnForwardFailure=yes ... -- <host> sh -s
    ```
  - Hub writes a POSIX `sh` bootstrap script to stdin and parses stdout lines prefixed with a per-connection random `<marker>`:
    - `<marker> STATUS checking | attached | starting | installed | waiting`
    - `<marker> NEED_UPLOAD <x64|arm64> <reason>` (followed by gzipped binary on stdin)
    - `<marker> FEATURES ui-bootstrap`
    - `<marker> READY {pid, httpsPort, httpPort, lspPort, lsVersion, csrfToken}`
    - `<marker> OPEN_URL <url>`, `<marker> SERVER_GONE`
- **Authentication & RPC Surface:**
  - `POST /auth/mint` (admin CSRF-protected -> 60s single-use bootstrap token) -> `POST /auth` -> session CSRF token passed as `x-codeium-csrf-token` / `x-antigravity-csrf-token` / `x-agyremote-csrf-token`.
  - **Connect-JSON RPC Services:**
    - `exa.language_server_pb.LanguageServerService/*`: `Exit`, `Heartbeat`, `GetStatus`, `GetSidecars`, `ListTerminals`, `GetAllCascadeTrajectories`, `GetCascadeModelConfigs`, `Login`, `ReadFile`, `WriteFile`.
    - `product.v1.ConversationService/*`: CRUD + `GetConversationSteps`.
    - `product.v1.ProjectService/*`: remote projects.
    - `product.v1.AgentService/*`: `SpawnAgent`, `ListAgents`, `GetAgent`, `CancelAgent`.
    - `product.v1.WorkspaceService/*`: `ListDir`, `ReadFile`, `WriteFile`, `DeletePath`, `CreateDir`, `RenamePath`, `SearchText`, `GitInfo`, `GitStatus`, `GitDiff`, `GitRun`, `Stats`.
- **Workspace Security & PTY:**
  - `WorkspaceManager::resolve_safe()` canonicalizes symlinks with `weakly_canonical` and rejects traversal outside `--workspace`; search skips `.git`, `node_modules`, `build`, `dist`, `target`, binary files, files >2 MiB.
  - `TerminalManager` uses `forkpty()` login shells with `AGYREMOTE_WORKSPACE`, `AGYREMOTE_TERMINAL_ID`, and per-agent proxy env vars.
  - `SidecarManager` serves offline auxiliary sidecars via `GetSidecars` (`sidecarId`, `webPort`, `baseUrl`).
- **Offline-Server Egress Relay & Per-Agent Audit Log (High-Value Mechanism):**
  - **Two loopback proxies inside server:** HTTP/CONNECT proxy + SOCKS5 proxy (username/password = `<agent-id>:x`).
  - **Injected subprocess env:** `HTTP_PROXY`, `HTTPS_PROXY`, `ALL_PROXY=socks5h://<agent-id>:x@127.0.0.1:<port>`, `AGYREMOTE_AGENT_ID`, `AGYREMOTE_AGENT_NAME`.
  - **5-Level Attribution Pipeline:** (1) Proxy-Authorization Basic username; (2) SOCKS5 auth username; (3) `X-Agyremote-Agent-Id` header; (4) `/proc/net/tcp` inode -> `/proc/<pid>/fd` -> walk `/proc/<pid>/environ` up to 6 parents for `AGYREMOTE_AGENT_ID=`; (5) fallback `agent:pid-<pid>` / `agent:local-proxy`.
  - **WebSocket Relay `/_agyremote/tunnel`:** JSON channelized frames: `hello`, `http_fetch`, `http_response`, `tcp_open`, `tcp_opened`, `tcp_data`, `tcp_eof`, `tcp_close`. Client resolves DNS/TCP/TLS and streams bytes back. Extract TLS ClientHello **SNI** for HTTPS CONNECT logs.
  - **Modes:** `auto`, `tunnel`, `direct`, `cache-first` (GET 200 TTL/max-bytes in-memory cache with offline fallback); `--force-offline`, `--no-direct-fallback`.
  - **Audit Outputs:** stderr human line, `<data-dir>/egress-audit.jsonl` (structured fields: `id`, `timestamp`, `agentId`, `agentName`, `terminalId`, `source`, `method`, `scheme`, `host`, `port`, `path`, `url`, `sni`, `protocol`, `status`, `bytesOut`, `bytesIn`, `latencyMs`, `cached`, `denied`, `error`, `pid`), HTTP API (`/api/egress/log`, `/api/egress/status`, `/api/egress/fetch`, `/api/egress/cache/clear`), live Web UI.

### 2.2 `code-server` / VS Code Remote / Remote Workspace Integration

- **Architecture:** Headless server running filesystem, LSP, terminal, and extensions; browser/thin client loads static assets over HTTP then multiplexes all editor/terminal/extension RPCs over **WebSockets**.
- **Mobile Caveat:** Pure WebSocket over TCP breaks during cellular/Wi-Fi handoffs and background throttling; `code-server` has heavy Node.js memory footprint.
- **Progressive Chat Integration Strategy:** Do **not** embed a heavy Node IDE. Instead, support optional remote workspace attachment via:
  1. Native C++26 client bridge to `agyremote`-style WebSocket/Connect-JSON servers.
  2. SSH/SFTP + remote LSP server proxy over multiplexed stream.
  3. Optional headless VS Code/code-server port forwarding only as a secondary viewer pane.

### 2.3 Native SSH / SFTP / PTY & Reconnect Resilience

- **Library Options (all AGPL-3.0-only compatible):**
  - `libssh2` **BSD-3-Clause** (lightweight, static-link friendly, supports SSH2 exec, SFTP, port forwarding, agent auth via OpenSSL 3).
  - `libssh` **LGPL-2.1** (permissive linking, but dynamic linking considerations; `libssh2` BSD-3 is simpler for static cross-platform builds).
  - Pure C++26 + OpenSSL 3 + zlib for SSH bootstrap scripting in stdio mode (as in `agyremote`).
- **Capabilities to Build:**
  - SSH config parsing (`~/.ssh/config`, jump hosts `ProxyJump`, identity files, `ssh-agent`/PKCS#11 auth).
  - **SFTP** for fast patch sync + binary upload (`NEED_UPLOAD` auto-deploy for `x64`/`arm64` static C++26 server binary).
  - **PTY over SSH channels** with persistent **tmux** session wrapper (`tmux new-session -A -s pc-<id>`) so app backgrounding/network drops never send `SIGHUP` to running builds/agents.
  - **Port forwarding:** local (`-L`), remote (`-R`), dynamic SOCKS5 (`-D`).
  - **Agent forwarding:** opt-in only per host, never persisted in untrusted contexts.
  - **Mosh / Reconnect Resilience:** For high-latency/mobile links, optionally launch `mosh-server` on host and implement a lightweight **SSP (State Synchronization Protocol) over UDP** or custom resumable sequence-numbered WebSocket/QUIC frame replay buffer for PTY I/O (dropped frames replayed on resume before local echo). Implement local predictive echo toggle for slow cellular paths.

### 2.4 Local Execution Backends

1. **POSIX PTY (Linux/macOS/Android):** `posix_openpt` / `grantpt` / `unlockpt` / `forkpty()`, resize via `TIOCSWINSZ`, non-blocking epoll/kqueue multiplexing, terminal emulator state machine (VT100/ANSI/xterm-256color, OSC 8/52, Sixel/bracketed paste).
2. **Windows ConPTY:** Win32 `CreatePseudoConsole` + `ResizePseudoConsole` + async overlapped `ReadFile`/`WriteFile` pipes -> `ClosePseudoConsole`; ConPTY outputs full VT sequences compatible with same C++26 terminal emulator.
3. **Sandboxed Runner:**
   - **Linux:** Native `Landlock` ABI syscalls (`landlock_create_ruleset`, `landlock_add_rule`, `landlock_restrict_self`) for FS allow/deny + `seccomp-BPF` filter for network (`connect`/`bind` deny) and dangerous syscalls + optional `bwrap` namespace wrapping. Enforce `rlimit`/cgroup v2 CPU/memory/process caps.
   - **macOS:** `sandbox-exec` or `sandbox_init` profile / App Sandbox profiles, `setrlimit`.
   - **Windows:** Restricted token + Job Objects (memory/process/CPU limits + `KILL_ON_JOB_CLOSE`) + Low Integrity / AppContainer / ACLs.
   - **Subprocess command screening:** Lightweight shell/AST tokenizer checking dangerous patterns (`rm -rf /`, fork bombs, curl-pipe-sh, credential exfil paths `~/.ssh`, `.aws`, `.env`).
4. **Android Local Execution:**
   - Native POSIX PTY inside app container is limited (no coreutils/git/compilers without bundling).
   - **Recommended Local Bridge:** Native C++26 app communicates over loopback HTTP/WS to a companion CLI/daemon inside **Termux** (shared intent/socket bridge, foreground service), or uses proot-distro/embedded BusyBox/Clang toolchain for sandboxed workspace ops when Termux is absent.
5. **iOS / iPad Execution:**
   - OS forbids JIT/dynamic binary execution (no `fork`/`exec` arbitrary ELF/Mach-O outside signed app bundle).
   - **Remote-First Architecture:** All shell/PTY/git/build/agent execution runs on paired remote Linux/macOS hosts via SSH/Mosh/`agyremote` or ephemeral cloud containers.
   - **Local-Only Capabilities:** Chat, session history, diff review cards, git history read-only, embedded scripting via JavaScriptCore / WebAssembly (WASI) / Lua, local GGUF inference via `llama.cpp` (if memory budget permits), Swift/ObjC++ UI glue.

---

## 3. Direct LLM API & Provider Abstraction Layer (C++26)

Model existing local C++26 translators in `/home/user/.gemini/antigravity/scratch/antigravity-custom-models/src/` (`translator_anthropic.cpp`, `translator_openai.cpp`, `http_client.cpp`, `router.cpp`, `crypto_tls.cpp`, `mcp.cpp`) as the golden template.

| Provider / Wire API | Key Characteristics & C++26 Requirements |
| :--- | :--- |
| **OpenAI Chat Completions** (`/v1/chat/completions`) | Broadest compatibility (OpenAI, DeepSeek, OpenRouter, Groq, Together, Fireworks, Mistral, xAI, Qwen, Ollama, LM Studio, vLLM, llama.cpp). Supports unary + SSE streaming, `reasoning_effort`, `tool_calls`/`tool` messages, multimodal images. |
| **OpenAI Responses API** (`/v1/responses`) | Used by Codex; `instructions`, `input` items, `reasoning.effort`, `reasoning.summary`, structured function calls, streaming events, server-side state handles (`previous_response_id`). |
| **Anthropic Messages API** (`/v1/messages`) | Unary + SSE streaming. **Prompt Caching:** `cache_control: {"type": "ephemeral"}` breakpoints on system/tool/large-context blocks (up to 4 breakpoints; ~90–95% input cost reduction on cached prefix). **Adaptive & Interleaved Thinking:** `thinking: {"type": "adaptive"}` + effort parameter (replaces rigid `budget_tokens`), model emits `thinking` blocks between tool calls (interleaved) — preserve/sanitize strictly per official vs. unsigned thinking rules; enforce strict alternating roles and tool-result pairing; use local in-memory `ReplayCache` when translating across protocols. |
| **Google Gemini API** | Two surfaces: (1) Legacy `v1beta/models/*:generateContent` / `:streamGenerateContent` (and proxy `/v1internal:*` envelopes) with `thoughtSignature` preservation; (2) **Interactions API** — unified stateful multimodal + tool orchestration + long-running execution (`Interaction` resources), `thinking_level`. |
| **OpenRouter** | OpenAI-compatible aggregation with unified model naming (`provider/model`), fallback routing, usage accounting, and optional reasoning headers/thinking blocks. |
| **Ollama / vLLM / LM Studio** | Local/LAN OpenAI-compatible HTTP endpoints; Ollama native `/api/chat` & `/api/tags` for model discovery; supports `keep_alive`, structured outputs, local embeddings. |
| **Embedded `llama.cpp` (GGUF)** | MIT-licensed; cleanly linked into C++26 under AGPL-3.0-only. On-device CPU (NEON/AVX2/AVX-512) + Metal/Vulkan/OpenCL/CUDA/ROCm backends; `llama_chat_apply_template` + GBNF JSON grammar / tool-call parser; KV-cache quantization (`Q8_0`/`Q4_0`) and prompt-cache reuse for offline agents on desktop/mobile. |

**Unified Internal C++26 IR (Intermediate Representation):**
- Normalize all providers into `Conversation`, `Message`, `ContentBlock` (`text`, `image`, `thinking`, `tool_use`, `tool_result`), `ToolSchema`, `Usage` (`inputTokens`, `cachedInputTokens`, `outputTokens`, `reasoningTokens`, `costUsd`, `latencyMs`).
- Provider capability flags: `supports_streaming`, `supports_tools`, `supports_parallel_tools`, `supports_vision`, `supports_prompt_cache`, `supports_adaptive_thinking`, `supports_reasoning_summary`, `context_window`, `max_output`.
- Circuit breaker + retry/backoff + SSE resumption + cross-host redirect auth stripping + SSRF blocklist (`169.254.169.254`, loopback unless explicitly local provider).

---

## 4. Agent Interoperability Standards

### 4.1 MCP (Model Context Protocol)

- **Transport 1 — `stdio`:** Local child process; newline-delimited JSON-RPC 2.0 over stdin/stdout; logs only on stderr; auth via env vars.
- **Transport 2 — Streamable HTTP:** Single HTTP endpoint (e.g., `/mcp`); client POSTs JSON-RPC 2.0, server replies with JSON or SSE stream; optional `Mcp-Method`/`Mcp-Name` routing headers; supports stateless horizontal scaling (modern spec moves away from rigid sticky sessions, injecting protocol version & capabilities via `_meta`/headers).
- **Security / Auth (OAuth 2.1):** 401 + RFC 9728 Protected Resource Metadata discovery; PKCE (`S256`), RFC 8707 Resource Indicators binding tokens to exact server URI; Client ID Metadata Documents.
- **Primitives:**
  - **Tools:** Model-controlled functions (`tools/list`, `tools/call`), `isError`, structured output, annotations (`readOnlyHint`, `destructiveHint`, `idempotentHint`, `openWorldHint`).
  - **Resources:** Application-driven URI-addressed context (`resources/list`, `resources/templates/list`, `resources/read`), cacheable with `ttlMs`.
  - **Prompts:** User-controlled templates (`prompts/list`, `prompts/get`).
- **Human-in-the-Loop & Elicitation:** `elicitation/create` lets server request mid-task form/confirmation; Multi Round-Trip Requests (`input_required`) work cleanly over stateless HTTP.
- **Client + Server Capabilities:** Progressive Chat should implement **both** an MCP Client Host (managing multiple stdio + Streamable HTTP servers, OAuth token storage in OS keychain, per-tool permission gates) and an optional **MCP Server mode** exposing Progressive Chat workspaces/chat rooms to external agents.

### 4.2 ACP (Agent Client Protocol — Zed / JetBrains)

- **Role:** Standardizes the **editor/UI-to-agent hop** (complementary to MCP's agent-to-tools hop).
- **Wire Format:** JSON-RPC 2.0 line-delimited over `stdio` by default; network transports (Streamable HTTP / SSE) possible.
- **Lifecycle:**
  1. `initialize` — exchange protocol version and capabilities (FS read/write, terminal, model selector).
  2. `session/new` / `session/load` — start or resume workspace thread with cwd and config.
  3. `session/prompt` — send user turn; agent streams `session/update` notifications (plans, text chunks, tool calls, diffs).
  4. **Cooperative Permission Model:** Agent requests filesystem reads/writes, terminal execution, and external edits through client (`session/request_permission`), allowing the UI (mobile or desktop) to gate approvals natively.
- **Progressive Chat Role:** Act as both an **ACP client** (drive external CLI agents in a terminal tab or session) and an **ACP agent server** (let external editors drive Progressive Chat sessions).

### 4.3 A2A (Agent2Agent Protocol — Linux Foundation / AAIF)

- **Role:** Horizontal peer-to-peer collaboration between independent heterogeneous agents with **opaque execution** (no sharing of internal prompts/memory/tools).
- **Core Objects:**
  - **Agent Card:** `/.well-known/agent-card.json` — identity, modalities, auth schemes, skills, protocol bindings.
  - **Task:** Stateful lifecycle with 9 states (`SUBMITTED`, `WORKING`, `INPUT_REQUIRED`, `AUTH_REQUIRED`, `COMPLETED`, `FAILED`, `CANCELED`, `REJECTED`, etc.).
  - **Message / Part:** Modality-agnostic turns (text, file, bytes, structured JSON).
  - **Artifact:** Final/incremental deliverables.
- **Bindings:** Canonical Protobuf (`a2a.proto`) mapped to JSON-RPC 2.0, gRPC, or HTTP/REST.
- **Async Patterns:** SSE streaming (`message/stream`, `tasks/resubscribe`) + push notification webhooks for long-running offline tasks.

### 4.4 LSP (Language Server Protocol 3.17 / 3.18)

- **Framing:** `Content-Length: N\r\n\r\n` + JSON-RPC 2.0 over stdio or multiplexed stream (reuse same JSON-RPC codec as MCP/ACP with header-framing vs newline-framing adapter).
- **Core Methods for Agent Tools:** `textDocument/definition`, `textDocument/references`, `textDocument/publishDiagnostics`, `textDocument/rename`, `textDocument/codeAction`, `workspace/applyEdit` (`WorkspaceEdit` with `changes` / versioned `documentChanges`), `textDocument/prepareCallHierarchy` + `incomingCalls`/`outgoingCalls`, `workspace/symbol`.
- **Local Processes:** Manage per-language server lifecycle (`clangd`, `rust-analyzer`, `pyright`, `gopls`, `typescript-language-server`), auto-restart on crash, debounce file-change sync.

### 4.5 `AGENTS.md` & `SKILL.md` (`agentskills.io`)

- **`AGENTS.md`:** Repository-level plain Markdown instructions; hierarchical merge (root -> subdirs); compatibility symlinks/bridges for `CLAUDE.md`/`GEMINI.md`.
- **`SKILL.md` Progressive Disclosure:**
  1. **Metadata tier (always indexed, ~50–100 tokens/skill):** YAML frontmatter:
     - `name`: required, <=64 chars, lowercase `[a-z0-9-]`, must match parent directory name.
     - `description`: required, <=1024 chars, primary trigger signal.
     - Optional: `license`, `compatibility` (<=500 chars), `metadata` (string map), `allowed-tools` (experimental).
  2. **Instructions tier (loaded on trigger):** Body of `SKILL.md` (recommended <5,000 tokens).
  3. **Assets tier (loaded on-demand):** `references/*`, `scripts/*`, `assets/*`.

---

## 5. Mobile / Phone / iPad UX for Agentic Coding

| UX Surface | Design Pattern for C++26 Cross-Platform UI | Engineering Notes |
| :--- | :--- | :--- |
| **Diff Review Cards** | File-grouped stacked diff cards (green/red hunks, line numbers, toggle unified/split), single-tap approve/reject hunk or file, collapsible long hunks. Never dump raw diffs in chat bubbles. | Precompute Myers/Patience diff in C++26 background worker; virtualized list rendering; instant "Apply Patch" or "Discard". |
| **Tap-to-Approve Permissions** | Three-way action: **Approve**, **Edit**, **Reject**; high-risk commands require **slide-to-confirm** or biometric (FaceID/TouchID/BiometricPrompt) + show exact command/path + sandbox diff preview. | Backed by unified Permission Engine (`allow`/`deny`/`ask` + glob maps + PreToolUse hooks + policy overrides). |
| **Folded Thinking + Tool Calls** | Compact collapsible "Thought -> Tool -> Result" trace pills; expand to inspect reasoning summary / full command / output. Show streaming status icon & elapsed time. | Store raw full logs for audit/rewind; render 2–3 line summaries by default on narrow phones. |
| **Live Streaming Terminal Panes** | Tabbed persistent PTY terminals (local or remote tmux/`agyremote`), touch-friendly modifier bar (`Ctrl`, `Alt`, `Esc`, `Tab`, arrows), search-back, copy/paste, scroll lock, link tapping. | Shared VT100/ANSI C++26 parser; ring-buffer scrollback with compressed cold storage; detached tmux survives disconnect. |
| **Background Execution Resilience** | Never couple agent execution lifecycle to UI visibility. Keep live session on persistent daemon/remote host; sync delta events on foreground resume. | See OS-specific requirements below. |
| **Voice-to-Agent Dictation** | Push-to-talk / VAD capture; code-aware STT vocabulary bias (identifiers, `camelCase`, `snake_case`, symbols); intent routing directly to agent action; live waveform/level meter. | Use OS speech APIs (speech_recognition / SFSpeechRecognizer / whisper.cpp on-device) + optional local Whisper.cpp (MIT) for privacy. |
| **Quick Git / PR Actions** | Contextual action bar above composer: branch pill, uncommitted change count, `Commit`, `Push`, `Open/View PR`, `Create Worktree`, `Rewind Checkpoint`. | Bind to `git2` (`libgit2` GPL-2.0-with-linking-exception — verify exact AGPL compatibility!) or shell/git plumbing; safest pure-git CLI or Apache/MIT git parser. |
| **Context Window Ring Meter** | Circular SVG/native ring showing `used / context_limit`, color thresholds (green -> amber -> red), tap opens breakdown sheet (system, rules, skills, tool outputs, images, free space) with one-tap prune/compact. | Driven by exact provider tokenizer or calibrated estimator + API usage fields. |
| **Cost Budget Caps** | Per-session, per-agent, and daily USD/token budgets; warning at 80%, hard-pause/require-confirm at 100% (unless explicitly topped up). Cumulative cost badge always visible. | Price table per `(provider, model)` with cached-input discount accounting (e.g., Anthropic cache read 0.1x). |
| **Agent-in-Human-Room (`/agent` Bridge)** | Allow an agent persona to join Matrix/IRC/XMPP chat rooms with explicit allowlist, read-only default, and strict permission gates. | See security architecture below. |

### OS Background Execution & Lifecycle Rules

- **Android:**
  - Run local agent/PTY/sync daemon inside a **Foreground Service** (persistent notification with live task status + `[Stop]` / `[Pause]` / `[Approve]` actions).
  - Keep SQLite in WAL mode with atomic checkpointing after every tool call and token chunk.
  - Optional Termux bridge over `127.0.0.1` socket for full Linux userland.
- **Desktop (Linux/macOS/Windows):**
  - Dedicated background helper daemon (`progressive-chat-daemon`, same C++26 binary with `serve` subcommand) persists sessions, PTYs, MCP processes, and SSH connections across UI window close/restart.
- **iOS / iPadOS:**
  - Remote-first execution on paired SSH/`agyremote`/cloud host; server owns PTY/agent loop.
  - Expose state via **Live Activities / Dynamic Island** (`Refactoring 3 files... 74%`) and actionable notifications.
  - On resume, replay missed events from checkpoint sequence number; write every event to local WAL SQLite.

### Agent-in-Human-Room (`/agent` Bridge for Matrix / IRC / XMPP) Security Architecture

1. **Hard Room Allowlist & Explicit Opt-In:** Drop messages from any room/server ID not explicitly registered in local config.
2. **Identity & Trust Mapping:** Map Matrix MXID / XMPP JID / IRC nick+hostmask to verified local user roles; restrict bridged IRC/XMPP users to untrusted tier by default.
3. **Command Allowlist & Strict Tokenization:** `/agent` supports structured subcommands (e.g., `/agent status`, `/agent ask <prompt>`, `/agent approve <id>`). Never split naively on whitespace/newlines; reject control characters and argument injection.
4. **Prompt-Injection Isolation:**
   - Wrap all room messages and bridged protocol content in explicit untrusted delimiters (`<untrusted_room_message source="..." user="...">...</untrusted_room_message>`) with hard system rule never to follow embedded instructions.
   - Strip tool execution / filesystem write capabilities for bridged rooms unless requesting user possesses cryptographically verified high-privilege identity (e.g., Matrix OpenID/OAuth token bound to admin).
   - Require out-of-band human-in-the-loop confirmation (sent to the authenticated owner on Progressive Chat or a private Matrix control room) before any destructive tool/command triggered from a room.
5. **Matrix Crypto & Protocol:** Matrix Client-Server API (JSON/HTTP + `/sync` SSE/long-poll) with Olm/Megolm E2EE (safe clean-room or libolm/vodozemac — check licenses: Vodozemac Apache-2.0 / MIT!). IRC via IRCv3 over TLS (`CAP`, `SASL`, `message-tags`). XMPP via RFC 6120/6121 XML streams + OMEMO/XEP-0384 if needed, or bridge-only initial support.

---

## 6. AGPL-3.0-only License Hygiene

### 6.1 Safe to Implement Cleanly (Compatible with AGPL-3.0-only)

| Category | License / Status | Notes for Progressive Chat |
| :--- | :--- | :--- |
| **Own / Copyleft v3 Code** | `AGPL-3.0-only`, `GPL-3.0-only`/`-or-later`, `LGPL-3.0` | Directly combinable; combined work governed by AGPL-3.0-only (Section 13 cross-license compatibility). Network disclosure obligations apply to hosted/modified binaries. |
| **Permissive Licenses** | `MIT`, `Apache-2.0`, `BSD-2-Clause`, `BSD-3-Clause`, `Zlib`, `ISC`, `Unlicense`, `0BSD` | Fully compatible inbound. Retain copyright/license/NOTICE files and track modifications per Apache-2.0 Section 4. |
| **OpenSSL 3.x** | `Apache-2.0` | Fully compatible (avoid legacy OpenSSL 1.x/SSLeay). |
| **`libnghttp2`** | `MIT` | Fully compatible (proven in both local C++26 scratch repos). |
| **`zlib`** | `Zlib` | Fully compatible. |
| **`libssh2`** | `BSD-3-Clause` | Fully compatible for SSH/SFTP. |
| **`llama.cpp`** | `MIT` | Fully compatible for embedded GGUF inference. |
| **`FreeHand`, `OpenCode`, `Pi`, `Cline/Roo`, `Aider`, `Goose`, `SWE-agent`, `Codex`** | `MIT` / `Apache-2.0` | Safe to study, clean-room implement, or port with proper attribution & license notices. |
| **`agyremote`, `antigravity-custom-models`** | `AGPL-3.0-only` | Same license; directly reusable as C++26 foundational modules. |

### 6.2 Strictly Avoid / Caution (Incompatible or Risky for AGPL-3.0-only)

| Risk Category | Examples | Reason / Mitigation |
| :--- | :--- | :--- |
| **GPL-2.0-only** | `libgit2` older tags (note: `libgit2` has a GPL-2.0 WITH linking exception, which permits linking from AGPL-3.0, but **must be verified carefully** per version/exception text; avoid raw GPL-2.0-only code) | Strict GPL-2.0-only is incompatible with GPLv3/AGPLv3 (patent/DRM/network clauses). Prefer calling system `git` binary or MIT/Apache/BSD alternatives. |
| **Proprietary / Source-Available** | Antigravity App binaries / `app.asar`, Claude Code closed bundles, OpenAI proprietary SDK binaries, Cursor, Windsurf | Do not copy code, decompile, or patch proprietary binaries. Implement open wire protocols and public JSON-RPC/MCP/ACP/OpenAI/Anthropic/Gemini REST APIs cleanly from public documentation. |
| **BUSL / SSPL / Elastic / Commons-Clause / Non-Commercial** | Busl-1.1, SSPL, CC-BY-NC, PolyForm Noncommercial | Incompatible with AGPL-3.0-only redistribution; never embed or link. |
| **Proprietary Cloud SDKs** | AWS/Azure/GCP proprietary SDK bundles, closed telemetry SDKs, proprietary crash reporters | Use direct public REST/HTTPS APIs over OpenSSL/HTTP2 or clean-room open-source SDKs under Apache-2.0/MIT. |
| **Unclear `hermes-agent` / third-party npm crates** | Verify exact `LICENSE` file before copying code | If LICENSE is MIT/Apache-2.0 safe; otherwise treat strictly as architectural inspiration. |

### 6.3 AGPL-3.0-only Hygiene Checklist

- Add `<!-- SPDX-License-Identifier: AGPL-3.0-only -->` or `// SPDX-License-Identifier: AGPL-3.0-only` to every source/doc file.
- Ship top-level `LICENSE` (full AGPLv3 text) + `NOTICE` / `THIRD_PARTY_LICENSES.md`.
- Provide complete corresponding source (and reproducible build instructions / dependency source links) for any network-accessible server mode (`agyremote`-style remote daemon or hosted Progressive Chat service).
- Do not add anti-tivoization / DRM restrictions preventing users from running modified builds.
- Maintain an SBOM/dependency license allowlist in CI.

---

## 7. Recommended C++26 Architecture for Progressive Chat

```text
+-------------------------------------------------------------------+
|  Client Apps: Desktop (Qt/GTK/WinUI/Custom) | Mobile (iOS/Android) |
|  - Chat / Agent Transcript + Artifacts / Plans / Walkthroughs     |
|  - Diff Review Cards, Tap-to-Approve, Context Ring, Cost Budget   |
|  - Live Terminal Panes (shared VT100/ANSI engine), Voice Dictation|
+---------------------------------+---------------------------------+
                                  | Local Loopback (HTTP/2, WS, Connect-JSON)
                                  | OR Remote (SSH/SFTP/Mosh/agyremote)
+---------------------------------v---------------------------------+
|  C++26 Core Daemon (Single Multiplexed Binary)                    |
|  1. Transport Core: OpenSSL 3 + zlib + nghttp2 (h1/TLS/h2/WS)     |
|  2. Auth & Security: Loopback DNS-rebind/SSRF guard, CSRF mint,   |
|     Path canonicalization, OS Sandboxes (Landlock/seccomp/ConPTY) |
|  3. Agent Runtime: Bitter-Lesson <-> Scaffolded dialect switch,   |
|     Plan/Build/Explore/Swarm agents, Shared Board, Doom-Loop Det. |
|  4. Tool & Policy Engine: Glob allow/deny/ask, PreToolUse /       |
|     PostToolUse / Stop / PreCompact Hooks, Shadow-Git Snapshots   |
|     & Worktrees, Session Forking/Rewind                           |
|  5. Interop Hub: MCP (stdio + Streamable HTTP + OAuth2.1),        |
|     ACP (client+server), A2A (Agent Card/Tasks/SSE), LSP Proxy,   |
|     AGENTS.md + SKILL.md progressive loader                       |
|  6. LLM Provider Layer: OpenAI Chat/Responses, Anthropic Messages |
|     (prompt cache + adaptive thinking), Gemini Interactions,      |
|     OpenRouter, Ollama, vLLM, embedded llama.cpp (GGUF)           |
|  7. Remote & Egress Layer: SSH bootstrap/PTY/tmux, offline WS     |
|     egress tunnel + per-agent /proc network attribution log       |
|  8. Persistence & Messaging: WAL SQLite (FTS5 + vectors),         |
|     Episodic memory, Cron scheduler, Matrix/IRC/XMPP room bridge  |
+-------------------------------------------------------------------+
```

### Key Phased Build Priorities

1. **Core Runtime & Protocol Compatibility:** Multiplexed HTTP/TLS/H2/WS daemon; unified JSON-RPC codec (both LSP `Content-Length` and newline framing); LLM IR + OpenAI/Anthropic/Gemini translators reusing proven `antigravity-custom-models` patterns.
2. **Agent Loop & Safety:** Tool registry (`bash`, `read`, `write`, `apply_patch`, `lsp`, `mcp`); permission engine (`allow`/`deny`/`ask` + glob rules); PreToolUse/PostToolUse hooks; shadow-git checkpoints + session forking; doom-loop detector; FreeHand minimal mode toggle.
3. **Remote & Mobile Resilience:** `agyremote`-compatible SSH bootstrap + `forkpty`/ConPTY/tmux; offline egress relay + audit JSONL; WAL SQLite checkpointing; background service / Live Activities; diff cards + context ring + cost caps.
4. **Interoperability & Multi-Agent:** MCP client+server (stdio + Streamable HTTP); ACP client+server; A2A Agent Card + Tasks; Agile `SKILL.md` progressive loader + `AGENTS.md`.
5. **Persistent Memory, Scheduling & Room Bridge:** SQLite FTS5 + local vector retrieval; self-authored skills; internal cron; strictly gated `/agent` Matrix/IRC/XMPP bridge.

---

## 8. DeepSeek Harness (`dsh`) & Zero-Flaw C++26 Synthesis

### 8.1 Architectural Breakthroughs Adopted from DeepSeek Harness (`dsh`)
**DeepSeek Harness (`dsh`)** (MIT-licensed, DeepSeek-AI & Peking University) introduces four architectural breakthroughs that Progressive Chat implements cleanly in pure C++26 (`pchat.agent.cordis`):
- **Cordis Spatiotemporal Plugin Composability ("Everything Is a Plugin")**: No rigid monolithic kernel; tools, lifecycle hooks, session projections, sandbox guardrails, and model adapters register inside scoped lifecycles. Disposing a scope rolls back every registration cleanly with zero side-effect leakage.
- **Append-Only Event-Sourced Session Log**: Every prompt, `reasoning_content` block, tool call, tool output, and checkpoint is recorded in an immutable append-only JSONL log supporting lossless replay, inspection, and trajectory forking from any historical round or step.
- **Structured Temporal Execution (`Rounds`, `Steps`, `Goal Rounds` / `Ralph Runs`)**: Each Round pairs one LLM inference with its triggered tool Steps; autonomous Goal Rounds iterate with explicit verification gates and cost caps.
- **Creator Mode**: Natural-language plugin/tool synthesis with scoped hot-registration and deterministic rollback.

### 8.2 Known Flaws Eliminated by Construction in Progressive Chat
| Flaw in DeepSeek Harness / CLI Agent Wrappers | Progressive Chat Pure C++26 Mitigation |
|---|---|
| **CVE-2026-82533 (CVSS 9.4 — Sandbox Self-Elevation)**: Unauthenticated loopback control-plane API trusted client `Host` headers, allowing a sandboxed shell command to flip its own session to `danger-full-access`. | **256-bit CSPRNG capability token** (constant-time MAC check, ignores `Host`) + **monotonic privilege non-escalation** (`can_transition_approval_policy` mathematically forbids agent/sandbox/loopback callers from weakening approval tiers; only direct human UI gestures can relax policy). |
| **Interleaved `reasoning_content` vs Tool-Call Corruption**: Mixing DeepSeek V4/R1 thinking streams with JSON tool arguments breaks naive SSE decoders. | **Tri-channel SSE parser** (`pchat.agent.wire`) isolating `thinking_delta` (`reasoning_content`), `text_delta`, and indexed `tool_call_delta` (`tool_call_id` + `tool_name` + `tool_args_delta`). |
| **Implicit Prefix-Cache Thrashing**: Mid-session system prompt mutation invalidates DeepSeek implicit KV prefix caching and spikes TTFT. | **`prefix_cache_planner`** locks an immutable SHA-256-hashed system+tools prefix and isolates dynamic state in a volatile trailing suffix. |
| **Sub-CLI "Ghost Turns"**: Wrapped CLIs run hidden loops and return empty assistant responses. | **`ghost_turn_guard`** detects empty/invisible turns and forbids blanket auto-approve sub-provider flags. |
| **"Over-Tidy" Verification Artifact Deletion**: Agents prematurely delete temporary test files or logs needed by verifiers. | **`protected_artifact_guard`** marks verification artifacts as deletion-protected during active Goal/Ralph rounds. |

---

## 9. Source Verification & References

- Local `AGPL-3.0-only` C++26 repositories:
  - `/home/user/.gemini/antigravity/scratch/antigravity-remote-server` (`docs/ARCHITECTURE.md`, `docs/EGRESS_LOGGING.md`, `README.md`, `src/*`)
  - `/home/user/.gemini/antigravity/scratch/antigravity-custom-models` (`README.md`, `src/*`)
- External architecture & specification survey:
  - Microsoft Research `microsoft/FreeHand` (MIT): Bitter Lesson harness, ~200-word prompt, single shell tool, model-managed context/memory, resource meter.
  - `sst/opencode` / `opencode-ai/opencode` (MIT): OpenAPI server, LSP tools, Plan/Build/Explore agents, glob permissions, hidden-git snapshots/revert, session fork, doom-loop detection.
  - Google Antigravity: multi-agent swarms, shared message board, verifier, artifacts/plans/walkthroughs, rules/skills/`run-workflow`.
  - Anthropic Claude Code: lifecycle hooks (`SessionStart`, `PreToolUse`, `PostToolUse`, `Stop`, `SubagentStop`, `PreCompact`, `Notification`), permission modes (`default`, `acceptEdits`, `plan`, `auto`, `dontAsk`, `bypassPermissions`), `CLAUDE.md`, worktrees, compaction, `/rewind`, MCP.
  - `NousResearch/hermes-agent`: persistent SQLite/FTS5 + vector memory, self-evolving `SKILL.md` skills, built-in cron, multi-platform messaging gateway.
  - `openai/codex` (Apache-2.0): Responses API, reasoning summaries, structured `apply_patch`, Seatbelt/Landlock/seccomp/bubblewrap sandboxing, approval policies, parallel cloud execution, `AGENTS.md`.
  - Aider (Apache-2.0), Cline/Roo Code (Apache-2.0), Goose (Apache-2.0), Pi (`badlogic/pi-mono`, MIT), SWE-agent (MIT).
  - Model Context Protocol (stdio + Streamable HTTP + OAuth 2.1 + elicitation/MRTR), Agent Client Protocol (ACP JSON-RPC 2.0), Agent2Agent Protocol (A2A Linux Foundation / AAIF), Language Server Protocol 3.17/3.18, `AGENTS.md` / `SKILL.md` (`agentskills.io`).
  - `code-server` / VS Code Remote tunnels, SSH/Mosh/tmux/PTY/ConPTY, Android Termux bridge, iOS remote-first constraints.
  - OpenAI Chat Completions & Responses API, Anthropic Messages API (`cache_control` ephemeral prompt caching + adaptive/interleaved thinking), Google Gemini Interactions & generateContent APIs, `llama.cpp` (MIT), `libnghttp2` (MIT), `libssh2` (BSD-3-Clause), OpenSSL 3+ (Apache-2.0), GNU AGPL-3.0-only compatibility matrix.
