// SPDX-License-Identifier: AGPL-3.0-only
// pchat.core.autocomplete -- Pure C++26 zero-dependency composer autocomplete
// engine for @mentions (room members + @room), #room aliases, /slash commands,
// and :emoji: / MSC2545 custom shortcodes.
export module pchat.core.autocomplete;

import std;
import pchat.core.types;
import pchat.core.json;
import pchat.core.model;

export namespace pchat::core::autocomplete {

struct completion_item {
  char trigger = 0;
  std::string insert_text;
  std::string label;
  std::string detail;
};

struct completion_result {
  std::size_t replace_start = 0;
  std::size_t replace_len = 0;
  char trigger = 0;
  std::vector<completion_item> items;
};

namespace detail {

[[nodiscard]] inline std::string lower_ascii(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) {
    const unsigned char u = static_cast<unsigned char>(c);
    out.push_back((u >= 'A' && u <= 'Z') ? static_cast<char>(u - 'A' + 'a') : c);
  }
  return out;
}

struct slash_entry {
  std::string_view name;
  std::string_view usage;
};

inline constexpr slash_entry kSlashCommands[] = {
    {"/help", "List available commands"},
    {"/login", "/login <homeserver> <user> <pass>"},
    {"/login-qr", "/login-qr generate <rendezvous_url> [hs] | parse <payload> (MSC4108)"},
    {"/sync", "Trigger immediate Matrix /sync"},
    {"/join", "/join <room_id_or_alias>"},
    {"/go", "/go <room_name_or_alias> (fuzzy quick room switcher)"},
    {"/next-unread", "Jump to next highlighted or unread room across all protocols"},
    {"/watch", "/watch <room_id> (Voyage read-only room peek without joining)"},
    {"/unwatch", "/unwatch [room_id] (close a peeked read-only room)"},
    {"/link", "/link [event_id] | parse <matrix.to_url>"},
    {"/leave", "Leave active Matrix room"},
    {"/dm", "/dm <@user:server> [plain]"},
    {"/dms", "/dms list|tag <@user:server> [room]|sync (m.direct)"},
    {"/members", "/members [filter] (list or filter joined room members with roles)"},
    {"/typing", "/typing on|off"},
    {"/read", "/read [private|public]"},
    {"/read-mode", "/read-mode [public|private|off] (MSC2285 default receipt privacy)"},
    {"/mark-read", "/mark-read [event_id] (Matrix m.fully_read marker)"},
    {"/nick", "/nick <display_name>"},
    {"/react", "/react <event_id> <emoji>"},
    {"/edit", "/edit <event_id> <new_text>"},
    {"/edits", "/edits <event_id> (view message edit revision history)"},
    {"/redact", "/redact <event_id> [reason]"},
    {"/purge", "/purge <@user:server> [limit] (mass-redact user messages)"},
    {"/poll", "/poll <question> | <opt1> | <opt2>"},
    {"/vote", "/vote <poll_id> <answer_id>"},
    {"/poll-close", "/poll-close <poll_id> [summary] (MSC3381 m.poll.end)"},
    {"/avatar", "/avatar <mxc_url> [room]"},
    {"/notify", "/notify status|dnd|keyword|room|mute-sender|vip"},
    {"/session", "/session status|autosave|save|restore"},
    {"/invites", "List pending room invitations"},
    {"/accept", "/accept <room_id>"},
    {"/reject", "/reject <room_id>"},
    {"/knock", "/knock <room_or_alias> [reason]"},
    {"/room-preview", "/room-preview <room_id_or_alias> (MSC3266 summary before joining)"},
    {"/widget", "/widget list|add <id> <https://url> [name]|remove <id>|open <id>"},
    {"/space", "/space create|add|tree [space_id]|list"},
    {"/preview", "/preview <url> [message]"},
    {"/voice", "/voice <file|record|stop|send|vad|devices|loopback|status>"},
    {"/media", "/media list|prune|auth|strip-exif|blurhash <hash>|download <mxc>|cache"},
    {"/threads", "List MSC3440 threads in active room"},
    {"/thread", "/thread <root_id> [msg] | close"},
    {"/outbox", "/outbox list|flush|clear|queue"},
    {"/draft", "/draft show|set|clear"},
    {"/pins", "List pinned events in active room"},
    {"/pin", "/pin <event_id>"},
    {"/unpin", "/unpin <event_id>"},
    {"/upgrade", "/upgrade [room_version]"},
    {"/follow-upgrade", "Jump/join replacement room from m.room.tombstone"},
    {"/fav", "Toggle Matrix m.favourite tag on active room"},
    {"/lowprio", "Toggle Matrix m.lowpriority tag on active room"},
    {"/ignore", "/ignore [@user:server]"},
    {"/unignore", "/unignore <@user:server>"},
    {"/folder", "/folder list|create|add|remove|select"},
    {"/search-remote", "/search-remote <query> (Matrix server search)"},
    {"/presence", "/presence online|unavailable|offline [msg] | who"},
    {"/alias", "/alias resolve|add|remove <#alias:server>"},
    {"/canonical-alias", "/canonical-alias <#alias:server|clear> [alt_alias...]"},
    {"/sanitize", "/sanitize <text...> (Voyage RLO/bidi spoofing inspector)"},
    {"/context", "/context <event_id> [limit] (Matrix event context jump)"},
    {"/spoiler", "/spoiler <secret> | reveal <ev_id> | hide <ev_id>"},
    {"/reply", "/reply <event_id> <message...> (Matrix rich reply)"},
    {"/report", "/report <event_id> <score -100..0> [reason...] (Matrix abuse report)"},
    {"/promote", "/promote <@user:server> [mod|admin|<level>] (Matrix power level)"},
    {"/demote", "/demote <@user:server> (reset Matrix user power level)"},
    {"/turn-info", "Query Matrix VoIP TURN/STUN server credentials & URIs"},
    {"/retention", "/retention show|set <min_days> <max_days>|clear (m.room.retention)"},
    {"/pushers", "/pushers list|status|unifiedpush <url>|provider <name>|nonfree on|off|toggle|delete"},
    {"/3pid", "/3pid [list] (audit bound email/MSISDN third-party identities)"},
    {"/account-data", "/account-data get <type> | set <type> <json> (Matrix account_data)"},
    {"/net-diag", "Inspect Matrix, IRCv3, XMPP, Proxy, TURN & Outbox transport health"},
    {"/directory", "/directory [query] [server] (search federated Matrix public rooms)"},
    {"/federation-check", "/federation-check <domain_or_url> (probe .well-known & /versions)"},
    {"/relay", "/relay add|list|remove|test|dispatch|stats|clear (cross-protocol bridge)"},
    {"/sync-stats", "/sync-stats [reset] (Matrix /sync latency, event count & backoff telemetry)"},
    {"/room-backup", "/room-backup <workspace_rel_path.json> (sandboxed room metadata + timeline JSON)"},
    {"/room-restore", "/room-restore <workspace_rel_path.json> (restore room & deduplicated events)"},
    {"/room-template", "/room-template save|list|apply|delete (Matrix room security presets)"},
    {"/inbox", "/inbox [account|unread|mentions|all] (cross-account priority unread digest)"},
    {"/state-diff", "/state-diff [room_id|local] (diff local room state vs server)"},
    {"/forward", "/forward <event_id> <target_room_id>"},
    {"/devices", "/devices list|rename <id> <name>|delete <id>"},
    {"/users", "/users <query> (Matrix user directory search)"},
    {"/whois", "/whois <@user:server> (profile, presence, E2EE & shared rooms)"},
    {"/profile", "/profile [@user:server] (inspect Matrix displayname & avatar)"},
    {"/acl", "/acl show|allow <glob>|deny <glob>|ip <on|off>|check <srv>|reset"},
    {"/knocks", "List pending MSC2403 room knocks"},
    {"/approve-knock", "/approve-knock <@user:server>"},
    {"/deny-knock", "/deny-knock <@user:server> [reason]"},
    {"/join-rule", "/join-rule <public|invite|knock|restricted|knock_restricted> [space_id...]"},
    {"/filter", "/filter <keyword|sender:@u|has:media|has:e2ee|has:agent|clear|status>"},
    {"/history-vis", "/history-vis <shared|invited|joined|world_readable>"},
    {"/guest-access", "/guest-access <can_join|forbidden>"},
    {"/room-info", "Inspect active Matrix room security & state"},
    {"/reconcile", "/reconcile [room_id] (Matrix full room state desync reconciliation)"},
    {"/bans", "List banned members in active Matrix room"},
    {"/bot-cmd", "List MSC4391 Matrix room bot commands"},
    {"/server-info", "Inspect Matrix homeserver versions & capabilities"},
    {"/policy", "/policy list|add <kind> <glob> [reason]|check <kind> <entity>"},
    {"/powers", "Inspect m.room.power_levels of active Matrix room"},
    {"/sticker", "/sticker <shortcode_or_mxc> [desc...] (MSC2545)"},
    {"/location", "/location <lat> <lon> [label...] (MSC3488)"},
    {"/schedule", "/schedule <seconds> <msg...> | list | cancel <id>"},
    {"/delayed", "/delayed send-in <sec> <msg...> | list | cancel|send|restart <id> (MSC4140)"},
    {"/doctor", "Run comprehensive pure C++26 subsystem diagnostics"},
    {"/doctor-export", "/doctor-export <workspace_rel_path.md> (export M100 Markdown report)"},
    {"/verify-all", "Run deterministic 8-pillar Centennial (M100) self-verification suite"},
    {"/playbook", "/playbook create|list|show|dry-run|run|delete (Cordis-guarded playbooks)"},
    {"/tool-stats", "/tool-stats [reset|json] (real-time agent tool latency & Cordis block telemetry)"},
    {"/apply-patch", "/apply-patch <path> <old>|<new> (Cordis-guarded atomic patch + auto-snapshot)"},
    {"/workspace-health", "Compute unified 0-100 (Grade A+..F) Workspace Health Score across 6 pillars"},
    {"/profile-agent", "/profile-agent save|use|list|delete (unified harness+mode+routing profiles)"},
    {"/refactor-preview", "/refactor-preview <old_symbol> <new_symbol> (multi-file dry-run diff)"},
    {"/emoji", "/emoji add <code|mxc> | remove <code> | sync push|pull | list (MSC2545)"},
    {"/complete", "/complete <partial_input>"},
    {"/browser", "/browser tab|back|forward|bookmark|find|reader|reader-export|history|share"},
    {"/browse", "/browse <url>"},
    {"/radio", "/radio play|stop|next|prev|favorites|jump|sleep|vol|search|share"},
    {"/ecosystem", "/ecosystem list|open|events|theme"},
    {"/search", "/search <query> (from:, has:link, has:code)"},
    {"/export", "/export json|txt"},
    {"/vault", "/vault save|load|save-history|load-history"},
    {"/agent", "/agent <prompt> | tools | diff"},
    {"/provider", "/provider openai|anthropic|gemini|agyremote|local|offline|health"},
    {"/rules", "/rules [show|reload] (load AGENTS.md, CLAUDE.md, .cursorrules)"},
    {"/preset", "/preset list|save <name>|use <name>|delete <name>|failover <p1>..."},
    {"/model", "/model [model_id] (inspect or switch active AI model)"},
    {"/route", "/route [show|auto|manual|tier <t>|set <t> <model>|reset]"},
    {"/cost", "/cost [in_tokens] [out_tokens] (multi-tier prompt cost estimator)"},
    {"/mode", "/mode [build|plan|explore] (switch agent operational mode)"},
    {"/doom-loop", "/doom-loop status|reset|limit <n> (inspect/recover tool loop guard)"},
    {"/usage", "/usage [reset] (show token & cost accounting)"},
    {"/system", "/system [prompt_text...|clear] (custom agent system prompt)"},
    {"/budget", "/budget [usd_cap|off] (agent cost guardrail)"},
    {"/context-stats", "Inspect context window usage, cache & cost stats"},
    {"/action", "/action list|run <name> [extra...] (Issue #51 actions)"},
    {"/template", "/template list|save|run|delete (agent prompt templates)"},
    {"/nuance", "/nuance list|add <text...> (Issue #51 nuances.md)"},
    {"/plan", "/plan show|add <item...>|done <idx> (Issue #51 scope-plan.md)"},
    {"/patch-preview", "/patch-preview <rel_path> <old_text>|<new_text> (dry-run diff)"},
    {"/transcript", "/transcript [export <rel_path>] (agent Markdown export)"},
    {"/retry", "Retry last agent prompt with active provider/model"},
    {"/workflow", "/workflow list|save <name> <s1> ;; <s2>|run <name>|delete"},
    {"/subagent", "/subagent spawn <role> <prompt...> | list | cancel <name>"},
    {"/approval", "/approval [read-only|ask|auto-read|workspace-write|full-auto]"},
    {"/audit-log", "/audit-log [limit] (inspect Cordis append-only session log)"},
    {"/audit-risk", "Evaluate Cordis tool risk matrix under active mode, policy & hooks"},
    {"/audit-export", "/audit-export <workspace_rel_path.jsonl> (export Cordis log)"},
    {"/audit-summary", "Summarize Cordis append-only session log by kind & actor"},
    {"/task", "/task add <title...> [@owner]|list|start|done|fail|remove|clear"},
    {"/lint-prompt", "/lint-prompt <text...> (scan for leaked secrets, bidi & est. cost)"},
    {"/index", "/index build|search <symbol>|stats (pure C++26 workspace code indexer)"},
    {"/deps", "/deps [module_or_file] (inspect C++26 module imports & reverse dependents)"},
    {"/impact", "/impact <symbol_or_module> (workspace refactor blast-radius report)"},
    {"/compact-policy", "/compact-policy [show|auto|threshold <pct>|keep-turns <n>|pin-rules|reset]"},
    {"/simulate-tool", "/simulate-tool <tool_name> [human] (dry-run Cordis policy & hooks)"},
    {"/bench-core", "Run pure C++26 micro-benchmarks (SHA-256, HKDF, BlurHash, JSON, Linter)"},
    {"/snapshot", "/snapshot create [label]|list|diff <id>|rewind <id>"},
    {"/rewind", "/rewind <snapshot_id> (restore workspace files from snapshot)"},
    {"/checkpoint", "/checkpoint [save <name>|list|restore <name>] (atomic state)"},
    {"/snippet", "/snippet save <name> <tpl...>|list|show|use <name> [in]|delete"},
    {"/hook", "/hook list|add <name> <pre|post> <glob> <allow|deny|audit>|remove"},
    {"/skill", "/skill list|save <name> <instr...>|show|use <name> [in]|delete"},
    {"/devtools", "/devtools [event <ev_id> | state <type> [key=<k>] <json>]"},
    {"/mcp", "/mcp ping|attach|ingest <name> <json>|refresh|list"},
    {"/lsp", "/lsp ping|attach|ingest <json>|diagnostics [file]|clear|list"},
    {"/harness", "/harness antigravity|claude|codex|deepseek|hermes"},
    {"/proxy", "/proxy direct|tor|socks5|i2p|http"},
    {"/e2ee", "/e2ee init|test|audit|rotation|sas|upload|share|backup|dehydrate|export-keys|import-keys"},
    {"/mod-sweep", "/mod-sweep [dry-run|apply] (audit/ban room members matching /policy lists)"},
    {"/sas", "Start Matrix SAS v1 device verification"},
    {"/irc", "/irc connect|say|join|part|topic|whois|react|reply|multiline|history|networks|monitor|scram|redact|edit|parity"},
    {"/xmpp", "/xmpp connect|say|join|leave|nick|subject|correct|retract|react|carbons|mam|mix|sm|fast|upload|aesgcm|moderate|call|color|parity"},
    {"/lang", "/lang [en|de|ru|es|fr|list] (switch or cycle 5 bundled UI locales)"},
    {"/status", "Show engine and transport status"},
    {"/thread-export", "/thread-export <root_event_id> <rel_path.md> (export MSC3440 thread)"},
    {"/mark-all-read", "/mark-all-read [all|matrix|irc|xmpp|<account>] (clear unread & markers)"},
    {"/bridge-health", "Inspect cross-protocol relay bridge rules, orphans & transport status"},
    {"/context-plan", "/context-plan <prompt...> (simulate agent context budget & compaction)"},
    {"/patch-history", "/patch-history [clear] (list applied atomic patches & /rewind snapshots)"},
    {"/mls", "/mls init|add|remove|commit|encrypt|export-secret|status (RFC 9420 E2EE)"},
    {"/security-fuzz", "/security-fuzz [rounds] (8-parser deterministic fuzz & property corpus)"},
    {"/quick-switch", "/quick-switch [query...] (Cmd/Ctrl+K 4-index switcher: rooms, cmds, symbols, browser)"},
    {"/canvas", "/canvas [palette <name|next|list>|toggle <ev_id>|meter|status] (Voyage rich canvas)"},
    {"/ipc", "/ipc start [endpoint]|status|ping|open-widget <url>|broadcast-radio|stop (Local IPC v1)"},
    {"/agent-browse", "/agent-browse <url> [question...] (Cordis-sanitized Browser-to-Agent pipeline)"},
    {"/wal", "/wal open|append|stats|compact|verify|search|replay (Binary CRC32+HMAC WAL + FTS)"},
    {"/term", "/term new <name> [local|ssh|code-server|agyremote]|list|attach|send|exec|resize|screen|close"},
    {"/release-gate", "/release-gate [json] (12-pillar M120 release readiness & benchmark gate)"},
    {"/release-report", "/release-report <workspace_rel_path.md> (export M120 Markdown release report)"},
    {"/sync-mode", "/sync-mode [sliding|classic|lists|fallback|test|status] (MSC4186 multi-list sync)"},
    {"/dag", "/dag create|add|plan|run|status|cancel|clear (Multi-Agent DAG Scheduler)"},
    {"/review", "/review start|stage|diff|accept|reject|commit|discard|status (Shadow Hunk Review)"},
    {"/quiet-hours", "/quiet-hours [on <start_h> <end_h>|off|dnd on|off|status] (Push quiet hours)"},
    {"/push-decrypt", "/push-decrypt [test|<b64_envelope>] (UnifiedPush/APNs PPW1 payload decryptor)"},
    {"/chaos-test", "/chaos-test [json] (Deterministic chaos & WAL crash-recovery harness)"},
    {"/room-v12", "/room-v12 create|verify|status (Matrix v1.16 Hydra MSC4289+MSC4291)"},
    {"/creators", "/creators [list|check <uid>|test-guard <admin> <creator>] (MSC4289)"},
    {"/predecessor", "/predecessor [show|set <room> [ev]|chain] (MSC3946 dynamic predecessor)"},
    {"/profile-field", "/profile-field [get|set|del|list] (MSC4133 extensible user profiles)"},
    {"/user-status", "/user-status [show|set <avail> <ttl_m> <text>|clear] (MSC4426 m.status)"},
    {"/mutual-rooms", "/mutual-rooms <@user:server> (Matrix v1.19 MSC2666 mutual rooms)"},
    {"/sticky", "/sticky [set <type> <ttl_s> <val>|list|prune] (Matrix v1.20 MSC4354 sticky events)"},
    {"/unread", "/unread [on|off|toggle|status] (MSC2867 m.marked_unread)"},
    {"/jump-date", "/jump-date <ts_ms> [f|b] (MSC3030 timestamp_to_event)"},
    {"/beacon", "/beacon start|ping|stop|list (MSC3489 live location sharing)"},
    {"/invite-policy", "/invite-policy [allow-all|block-all|block-unknown|trust|check] (MSC4380+MSC3847)"},
    {"/report-room", "/report-room [reason...] (Matrix v1.18 MSC4151 room reporting)"},
    {"/report-user", "/report-user <@user:server> [reason...] (Matrix v1.18 MSC4277 user reporting)"},
    {"/mass-redact", "/mass-redact <@user:server> [reason...] (MSC2244 batch redactions)"},
    {"/restricted-check", "/restricted-check <rule> <space> [joined...] (MSC3083+MSC3787)"},
    {"/math", "/math <$inline$ or $$display$$ LaTeX> (MSC2191 data-mx-maths)"},
    {"/media-preview", "/media-preview [allow|bundled|off|status] (MSC4278 preview controls)"},
    {"/msc-matrix", "/msc-matrix [json|check <versions_json>] (68-MSC Matrix v1.20 compliance)"},
    {"/public-rooms", "/public-rooms <spaces|rooms|all> [query...] (MSC3827 room_types filter)"},
    {"/transcribe", "/transcribe <lang> <text...> (MSC4178 m.transcription)"},
    {"/as-device", "/as-device create|delete <@user:server> <dev> (MSC4190+MSC4326)"},
    {"/msc-all", "/msc-all [json] (Full 80-MSC Matrix v1.20 pure C++26 catalog)"},
    {"/ui-rich", "/ui-rich [json] (Voyage Skia Rich Message Cards, SAS 7-Emoji Modal & WM Drag)"},
    {"/parity-matrix", "/parity-matrix [json] (133-spec Matrix+IRCv3+XMPP + Audio + Rich UI audit)"},
    {"/sync-sched", "/sync-sched [status|register|priority|trip|reset|json] (Multi-account sync)"},
    {"/dev-notify", "/dev-notify <device_id|global> <silence|unsilence> (MSC3890+MSC4075)"},
    {"/ext-event", "/ext-event <text|emote|notice> <plain> [|html=<rich>] (MSC3954-3956)"},
    {"/search-bm25", "/search-bm25 <query with from:/in:/has:/\"phrase\"/-exclude> (BM25 search)"},
    {"/storage", "/storage [stats|quota <mb>|gc|json] (Local analytics & LRU cache GC)"},
    {"/codegraph", "/codegraph [status|callers <sym>|dead|risk <sym>|json] (Multi-lang AST graph)"},
    {"/svl", "/svl [start <goal>|verify [fail]|status|json] (Solve-Verify-Loop consensus)"},
    {"/keymap", "/keymap [profile default|vim|emacs|bind|resolve|conflicts|json] (Modal keymaps)"},
    {"/a11y", "/a11y [json] (Voyage VoiceOver/TalkBack/AT-SPI semantic accessibility tree)"},
    {"/stateres", "/stateres [demo|json] (Matrix Room v12 Hydra State Resolution v2.1 DAG engine)"},
    {"/bridge-v2", "/bridge-v2 [link|relay|status|json] (Matrix<->IRCv3<->XMPP bridge + loop guard)"},
    {"/crdt", "/crdt [status|pin <room>|unpin <room>|set <k> <v>|seal <key>|verify <key>|json]"},
    {"/memgraph", "/memgraph [add <s> <p> <o>|query <q...>|neighbors <e>|status|json] (Memory KG+RRF)"},
    {"/replay", "/replay [record <name>|call <tool> <args>|run|status|json] (Tool Replay Sandbox)"},
    {"/adblock", "/adblock [status|defaults|add <rule>|check <url> [host] [type]|json] (Privacy filter)"},
    {"/eq", "/eq [status|preset <flat|voice_clarity|bass_boost|radio_warm|podcast>|band <i> <db>|json]"},
    {"/chaos-federation", "/chaos-federation [json] (3-HS StateRes + PQDR + CRDT ZK + Bridge Storm)"},
    {"/media-stream", "/media-stream [demo|status|json] (Resumable chunked E2EE media + SHA-256 dedup)"},
    {"/dissect", "/dissect <stun|rtp|text> [frame...] (Multi-protocol wire-format packet dissector)"},
    {"/radio-playlist", "/radio-playlist [demo|export] (Parse/export M3U & Shoutcast PLS radio lists)"},
    {"/import-chat", "/import-chat [demo|status] (Import Slack, Discord & Telegram JSON chat exports)"},
};

struct emoji_entry {
  std::string_view code;
  std::string_view desc;
};

inline constexpr emoji_entry kBuiltinEmojis[] = {
    {":thumbsup:", "Thumbs Up (+1)"},
    {":heart:", "Heart"},
    {":fire:", "Fire"},
    {":rocket:", "Rocket"},
    {":eyes:", "Eyes"},
    {":check:", "Check Mark"},
    {":warning:", "Warning"},
    {":tada:", "Party Popper"},
    {":wave:", "Waving Hand"},
    {":thinking:", "Thinking Face"},
    {":sparkles:", "Sparkles"},
    {":bug:", "Bug"},
    {":lock:", "Locked (E2EE)"},
    {":shield:", "Shield (Verified)"},
    {":radio:", "Progressive Radio"},
    {":globe:", "Progressive Browser"},
};

}  // namespace detail

[[nodiscard]] inline completion_result complete_composer_input(
    std::string_view input, const core::chat_store &store, const core::room_id *active_room,
    const std::map<std::string, std::string, std::less<>> &custom_emoji = {},
    std::size_t limit = 8) {
  completion_result res;
  if (input.empty() || limit == 0)
    return res;

  // Locate start of the final whitespace-delimited token.
  std::size_t start = input.size();
  while (start > 0 && input[start - 1] != ' ' && input[start - 1] != '\t' &&
         input[start - 1] != '\n') {
    --start;
  }
  const std::string_view token = input.substr(start);
  if (token.empty())
    return res;

  const char trig = token.front();
  if (trig != '@' && trig != '#' && trig != '/' && trig != ':')
    return res;
  if (trig == '/' && start != 0)
    return res;  // Slash commands only complete at column 0.

  res.replace_start = start;
  res.replace_len = token.size();
  res.trigger = trig;

  const std::string needle = detail::lower_ascii(token.substr(1));
  std::vector<completion_item> exact_hits;
  std::vector<completion_item> prefix_hits;
  std::vector<completion_item> substr_hits;

  auto consider = [&](std::string insert_text, std::string label, std::string detail_str,
                      std::string_view match_key_a, std::string_view match_key_b = {}) {
    const std::string a = detail::lower_ascii(match_key_a);
    const std::string b = detail::lower_ascii(match_key_b);
    if (!needle.empty() && (a == needle || (!b.empty() && b == needle))) {
      exact_hits.push_back(
          {trig, std::move(insert_text), std::move(label), std::move(detail_str)});
    } else if (needle.empty() || a.starts_with(needle) || (!b.empty() && b.starts_with(needle))) {
      prefix_hits.push_back(
          {trig, std::move(insert_text), std::move(label), std::move(detail_str)});
    } else if (a.find(needle) != std::string::npos ||
               (!b.empty() && b.find(needle) != std::string::npos)) {
      substr_hits.push_back(
          {trig, std::move(insert_text), std::move(label), std::move(detail_str)});
    }
  };

  if (trig == '/') {
    for (const auto &sc : detail::kSlashCommands) {
      consider(std::string(sc.name), std::string(sc.name), std::string(sc.usage),
               sc.name.substr(1));
    }
    if (active_room) {
      if (const auto *rs = store.find_room(active_room->value)) {
        for (const auto &bc : rs->bot_commands) {
          if (bc.command.empty())
            continue;
          const std::string ins =
              (bc.command.front() == '/' || bc.command.front() == '!') ? bc.command
                                                                       : ("/" + bc.command);
          std::string_view key = bc.command;
          if (!key.empty() && (key.front() == '/' || key.front() == '!'))
            key.remove_prefix(1);
          consider(ins, ins,
                   bc.description.empty() ? "MSC4391 bot command" : ("Bot: " + bc.description),
                   key, bc.description);
        }
      }
    }
  } else if (trig == '@') {
    consider("@room", "@room", "Notify all room members (MSC3952)", "room");
    if (active_room) {
      if (const auto *rs = store.find_room(active_room->value)) {
        for (const auto &[uid, dname] : rs->members) {
          std::string_view key = uid;
          if (!key.empty() && key.front() == '@')
            key.remove_prefix(1);
          consider(uid, dname.empty() ? uid : dname, uid, key, dname);
        }
      }
    }
  } else if (trig == '#') {
    for (const auto &r : store.rooms) {
      const std::string ins = !r.canonical_alias.empty() ? r.canonical_alias : r.id.value;
      std::string_view key = ins;
      if (!key.empty() && (key.front() == '#' || key.front() == '!'))
        key.remove_prefix(1);
      consider(ins, r.name.empty() ? ins : r.name, ins, key, r.name);
    }
  } else if (trig == ':') {
    for (const auto &[raw_code, mxc] : custom_emoji) {
      std::string norm = raw_code;
      if (norm.empty())
        continue;
      if (norm.front() != ':')
        norm.insert(norm.begin(), ':');
      if (norm.back() != ':')
        norm.push_back(':');
      const std::string_view key =
          norm.size() > 2 ? std::string_view(norm).substr(1, norm.size() - 2) : std::string_view(norm);
      consider(norm, norm, "MSC2545 " + mxc, key);
    }
    for (const auto &em : detail::kBuiltinEmojis) {
      const std::string_view key = em.code.substr(1, em.code.size() - 2);
      consider(std::string(em.code), std::string(em.code), std::string(em.desc), key, em.desc);
    }
  }

  for (auto &it : exact_hits) {
    if (res.items.size() >= limit)
      break;
    res.items.push_back(std::move(it));
  }
  for (auto &it : prefix_hits) {
    if (res.items.size() >= limit)
      break;
    res.items.push_back(std::move(it));
  }
  for (auto &it : substr_hits) {
    if (res.items.size() >= limit)
      break;
    res.items.push_back(std::move(it));
  }
  return res;
}

[[nodiscard]] inline std::string apply_completion(std::string_view input,
                                                  const completion_result &res,
                                                  std::size_t choice_idx = 0) {
  if (choice_idx >= res.items.size() || res.replace_start + res.replace_len > input.size())
    return std::string(input);
  std::string out(input.substr(0, res.replace_start));
  out += res.items[choice_idx].insert_text;
  const std::string_view tail = input.substr(res.replace_start + res.replace_len);
  if (tail.empty() || tail.front() != ' ')
    out.push_back(' ');
  out += tail;
  return out;
}

[[nodiscard]] inline std::string serialize_completion_json(const completion_result &res) {
  core::json::object root;
  root.insert_or_assign("replace_start",
                        core::json::value(static_cast<std::int64_t>(res.replace_start)));
  root.insert_or_assign("replace_len",
                        core::json::value(static_cast<std::int64_t>(res.replace_len)));
  root.insert_or_assign("trigger",
                        core::json::value(res.trigger ? std::string(1, res.trigger) : std::string{}));
  root.insert_or_assign("count", core::json::value(static_cast<std::int64_t>(res.items.size())));
  core::json::array arr;
  for (const auto &it : res.items) {
    core::json::object o;
    o.insert_or_assign("insert", core::json::value(it.insert_text));
    o.insert_or_assign("label", core::json::value(it.label));
    o.insert_or_assign("detail", core::json::value(it.detail));
    arr.emplace_back(std::move(o));
  }
  root.insert_or_assign("items", core::json::value(std::move(arr)));
  return core::json::dump_canonical(core::json::value(std::move(root)));
}

}  // namespace pchat::core::autocomplete

export namespace pchat::core {

// Standalone convenience wrapper over `complete_composer_input` for callers without a chat_store.
[[nodiscard]] inline std::vector<autocomplete::completion_item> complete_input(
    std::string_view input, const std::vector<std::string> &users = {},
    const std::vector<std::string> &rooms = {}, std::size_t limit = 8u) {
  chat_store tmp;
  for (const auto &r : rooms) {
    room_summary rs;
    rs.id = room_id{r};
    rs.name = r;
    tmp.rooms.push_back(std::move(rs));
  }
  if (!users.empty()) {
    room_summary rs;
    rs.id = room_id{"!tmp:local"};
    for (const auto &u : users)
      rs.members.insert_or_assign(u, u);
    tmp.rooms.push_back(std::move(rs));
    const room_id rid{"!tmp:local"};
    return autocomplete::complete_composer_input(input, tmp, &rid, {}, limit).items;
  }
  return autocomplete::complete_composer_input(input, tmp, nullptr, {}, limit).items;
}

}  // namespace pchat::core
