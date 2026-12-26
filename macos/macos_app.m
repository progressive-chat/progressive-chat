// SPDX-License-Identifier: AGPL-3.0-only
// Native macOS arm64 AppKit + AVFoundation GUI shell hosting the full pure
// C++26 Progressive Chat engine (Matrix/MatrixRTC, IRCv3, XMPP/OMEMO 2,
// 8 Agent Harnesses + SSH/Code-Server/AgyRemote, Voyage theme, and real
// hardware-decoded AVPlayer Progressive Radio with live ICY StreamTitle).
#import <AVFoundation/AVFoundation.h>
#import <AppKit/AppKit.h>
#include <string.h>
#include "ios_bridge.h"

static NSString *pchat_mac_session_path(void) {
  NSString *base =
      NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES)
          .firstObject;
  NSString *dir = [base stringByAppendingPathComponent:@"ProgressiveChat"];
  [[NSFileManager defaultManager] createDirectoryAtPath:dir
                            withIntermediateDirectories:YES
                                             attributes:nil
                                                  error:nil];
  return [dir stringByAppendingPathComponent:@"session.pcv1"];
}

static const char *const kPChatMacVaultKey = "pchat-mac-session-v4";

static NSColor *pchat_mac_color(uint32_t argb) {
  CGFloat a = ((argb >> 24) & 0xFFu) / 255.0;
  CGFloat r = ((argb >> 16) & 0xFFu) / 255.0;
  CGFloat g = ((argb >> 8) & 0xFFu) / 255.0;
  CGFloat b = (argb & 0xFFu) / 255.0;
  return [NSColor colorWithSRGBRed:r green:g blue:b alpha:a];
}

@interface PChatMacAppDelegate
    : NSObject <NSApplicationDelegate, NSTableViewDataSource, NSTableViewDelegate,
                NSTextFieldDelegate, AVPlayerItemMetadataOutputPushDelegate>
@property(nonatomic, strong) NSWindow *window;
@property(nonatomic, strong) NSView *topBar;
@property(nonatomic, strong) NSTextField *brandLabel;
@property(nonatomic, strong) NSTextField *statusLabel;
@property(nonatomic, strong) NSView *radioBar;
@property(nonatomic, strong) NSTextField *radioTitleLabel;
@property(nonatomic, strong) NSButton *radioPlayButton;
@property(nonatomic, strong) NSTableView *roomTable;
@property(nonatomic, strong) NSTextView *timelineView;
@property(nonatomic, strong) NSTextField *composerField;
@property(nonatomic, strong) NSTimer *pollTimer;
@property(nonatomic, strong) AVPlayer *radioPlayer;
@property(nonatomic, strong) AVPlayerItemMetadataOutput *metadataOutput;
@property(nonatomic, copy) NSString *loadedStreamUrl;
@end

@implementation PChatMacAppDelegate

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
  (void)notification;
  pchat_ios_engine_init();
  (void)pchat_ios_restore_session(pchat_mac_session_path().UTF8String, kPChatMacVaultKey);

  NSRect frame = NSMakeRect(120, 120, 1140, 740);
  self.window = [[NSWindow alloc]
      initWithContentRect:frame
                styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                           NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                  backing:NSBackingStoreBuffered
                    defer:NO];
  self.window.title = @"Progressive Chat (Pure C++26 | macOS arm64)";
  self.window.minSize = NSMakeSize(820, 520);

  NSView *root = self.window.contentView;
  root.wantsLayer = YES;

  // Top Voyage chrome bar
  self.topBar = [[NSView alloc] initWithFrame:NSMakeRect(0, 692, 1140, 48)];
  self.topBar.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
  self.topBar.wantsLayer = YES;
  [root addSubview:self.topBar];

  self.brandLabel = [NSTextField labelWithString:@"Progressive Chat"];
  self.brandLabel.font = [NSFont boldSystemFontOfSize:15.0];
  self.brandLabel.frame = NSMakeRect(14, 14, 150, 22);
  [self.topBar addSubview:self.brandLabel];

  self.statusLabel = [NSTextField labelWithString:@""];
  self.statusLabel.font = [NSFont systemFontOfSize:12.0];
  self.statusLabel.frame = NSMakeRect(172, 15, 396, 20);
  self.statusLabel.autoresizingMask = NSViewWidthSizable;
  [self.topBar addSubview:self.statusLabel];

  NSButton *proxyBtn = [NSButton buttonWithTitle:@"Proxy" target:self action:@selector(onCycleProxy:)];
  proxyBtn.frame = NSMakeRect(576, 10, 56, 28);
  proxyBtn.autoresizingMask = NSViewMinXMargin;
  [self.topBar addSubview:proxyBtn];

  NSButton *sasBtn = [NSButton buttonWithTitle:@"SAS" target:self action:@selector(onSASVerify:)];
  sasBtn.frame = NSMakeRect(638, 10, 48, 28);
  sasBtn.autoresizingMask = NSViewMinXMargin;
  [self.topBar addSubview:sasBtn];

  NSButton *agentsBtn = [NSButton buttonWithTitle:@"AGENTS.md" target:self action:@selector(onInitAgents:)];
  agentsBtn.frame = NSMakeRect(692, 10, 84, 28);
  agentsBtn.autoresizingMask = NSViewMinXMargin;
  [self.topBar addSubview:agentsBtn];

  NSButton *e2eeBtn = [NSButton buttonWithTitle:@"E2EE" target:self action:@selector(onE2EE:)];
  e2eeBtn.frame = NSMakeRect(782, 10, 60, 28);
  e2eeBtn.autoresizingMask = NSViewMinXMargin;
  [self.topBar addSubview:e2eeBtn];

  NSButton *sshBtn = [NSButton buttonWithTitle:@"SSH" target:self action:@selector(onSSHHelp:)];
  sshBtn.frame = NSMakeRect(848, 10, 54, 28);
  sshBtn.autoresizingMask = NSViewMinXMargin;
  [self.topBar addSubview:sshBtn];

  NSButton *accentBtn = [NSButton buttonWithTitle:@"Accent" target:self action:@selector(onAccent:)];
  accentBtn.frame = NSMakeRect(908, 10, 70, 28);
  accentBtn.autoresizingMask = NSViewMinXMargin;
  [self.topBar addSubview:accentBtn];

  NSButton *themeBtn = [NSButton buttonWithTitle:@"Theme" target:self action:@selector(onTheme:)];
  themeBtn.frame = NSMakeRect(984, 10, 70, 28);
  themeBtn.autoresizingMask = NSViewMinXMargin;
  [self.topBar addSubview:themeBtn];

  NSButton *langBtn = [NSButton buttonWithTitle:@"Lang" target:self action:@selector(onToggleLang:)];
  langBtn.frame = NSMakeRect(1060, 10, 68, 28);
  langBtn.autoresizingMask = NSViewMinXMargin;
  [self.topBar addSubview:langBtn];

  // Progressive Radio live AVFoundation bar
  self.radioBar = [[NSView alloc] initWithFrame:NSMakeRect(0, 650, 1140, 42)];
  self.radioBar.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
  self.radioBar.wantsLayer = YES;
  [root addSubview:self.radioBar];

  NSButton *prevBtn = [NSButton buttonWithTitle:@"Prev" target:self action:@selector(onRadioPrev:)];
  prevBtn.frame = NSMakeRect(14, 7, 56, 28);
  [self.radioBar addSubview:prevBtn];

  self.radioPlayButton = [NSButton buttonWithTitle:@"Play" target:self action:@selector(onRadioPlay:)];
  self.radioPlayButton.frame = NSMakeRect(76, 7, 64, 28);
  [self.radioBar addSubview:self.radioPlayButton];

  NSButton *nextBtn = [NSButton buttonWithTitle:@"Next" target:self action:@selector(onRadioNext:)];
  nextBtn.frame = NSMakeRect(146, 7, 56, 28);
  [self.radioBar addSubview:nextBtn];

  self.radioTitleLabel = [NSTextField labelWithString:@"Progressive Radio"];
  self.radioTitleLabel.font = [NSFont systemFontOfSize:12.5];
  self.radioTitleLabel.frame = NSMakeRect(216, 11, 646, 20);
  self.radioTitleLabel.autoresizingMask = NSViewWidthSizable;
  [self.radioBar addSubview:self.radioTitleLabel];

  NSButton *hubBtn = [NSButton buttonWithTitle:@"Hub" target:self action:@selector(onWorkspaceHub:)];
  hubBtn.frame = NSMakeRect(870, 7, 52, 28);
  hubBtn.autoresizingMask = NSViewMinXMargin;
  [self.radioBar addSubview:hubBtn];

  NSButton *acctsBtn = [NSButton buttonWithTitle:@"Accts" target:self action:@selector(onAccounts:)];
  acctsBtn.frame = NSMakeRect(928, 7, 62, 28);
  acctsBtn.autoresizingMask = NSViewMinXMargin;
  [self.radioBar addSubview:acctsBtn];

  NSButton *findBtn = [NSButton buttonWithTitle:@"Find" target:self action:@selector(onSearchTimeline:)];
  findBtn.frame = NSMakeRect(996, 7, 56, 28);
  findBtn.autoresizingMask = NSViewMinXMargin;
  [self.radioBar addSubview:findBtn];

  NSButton *exportBtn = [NSButton buttonWithTitle:@"Export" target:self action:@selector(onExportRoom:)];
  exportBtn.frame = NSMakeRect(1058, 7, 68, 28);
  exportBtn.autoresizingMask = NSViewMinXMargin;
  [self.radioBar addSubview:exportBtn];

  // Sidebar room list (left)
  NSScrollView *sideScroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 52, 260, 598)];
  sideScroll.autoresizingMask = NSViewHeightSizable;
  sideScroll.hasVerticalScroller = YES;
  self.roomTable = [[NSTableView alloc] initWithFrame:sideScroll.bounds];
  NSTableColumn *col = [[NSTableColumn alloc] initWithIdentifier:@"room"];
  col.title = @"All Chats & Agents";
  col.width = 240;
  [self.roomTable addTableColumn:col];
  self.roomTable.dataSource = self;
  self.roomTable.delegate = self;
  self.roomTable.rowHeight = 32.0;
  sideScroll.documentView = self.roomTable;
  [root addSubview:sideScroll];

  // Timeline view (right)
  NSScrollView *tlScroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(262, 52, 878, 598)];
  tlScroll.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
  tlScroll.hasVerticalScroller = YES;
  self.timelineView = [[NSTextView alloc] initWithFrame:tlScroll.bounds];
  self.timelineView.editable = NO;
  self.timelineView.font = [NSFont monospacedSystemFontOfSize:13.0 weight:NSFontWeightRegular];
  self.timelineView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
  tlScroll.documentView = self.timelineView;
  [root addSubview:tlScroll];

  // Voyage classic flat composer (bottom)
  self.composerField = [[NSTextField alloc] initWithFrame:NSMakeRect(14, 10, 1020, 32)];
  self.composerField.placeholderString = @"Message or /help (/login, /provider, /ssh probe, /tool, /radio)...";
  self.composerField.autoresizingMask = NSViewWidthSizable;
  self.composerField.delegate = self;
  [root addSubview:self.composerField];

  NSButton *sendBtn = [NSButton buttonWithTitle:@"Send" target:self action:@selector(onSend:)];
  sendBtn.frame = NSMakeRect(1042, 10, 84, 32);
  sendBtn.autoresizingMask = NSViewMinXMargin;
  [root addSubview:sendBtn];

  self.pollTimer = [NSTimer scheduledTimerWithTimeInterval:0.15
                                                    target:self
                                                  selector:@selector(onPollTick:)
                                                  userInfo:nil
                                                   repeats:YES];

  NSMenu *mainMenu = [[NSMenu alloc] init];
  NSMenuItem *appMenuItem = [[NSMenuItem alloc] init];
  [mainMenu addItem:appMenuItem];
  NSMenu *appMenu = [[NSMenu alloc] initWithTitle:@"Progressive Chat"];
  NSMenuItem *qsItem = [[NSMenuItem alloc] initWithTitle:@"Quick Switch (/go)..."
                                                  action:@selector(onQuickSwitch:)
                                           keyEquivalent:@"k"];
  qsItem.target = self;
  [appMenu addItem:qsItem];
  NSMenuItem *hubItem = [[NSMenuItem alloc] initWithTitle:@"Workspace Hub"
                                                   action:@selector(onWorkspaceHub:)
                                            keyEquivalent:@"H"];
  hubItem.target = self;
  [appMenu addItem:hubItem];
  NSMenuItem *themeItem = [[NSMenuItem alloc] initWithTitle:@"Cycle Theme"
                                                     action:@selector(onTheme:)
                                              keyEquivalent:@"t"];
  themeItem.target = self;
  [appMenu addItem:themeItem];
  [appMenu addItem:[NSMenuItem separatorItem]];
  [appMenu addItemWithTitle:@"Quit Progressive Chat"
                     action:@selector(terminate:)
              keyEquivalent:@"q"];
  appMenuItem.submenu = appMenu;
  [NSApp setMainMenu:mainMenu];

  [self refreshUI];
  [self.window makeKeyAndOrderFront:nil];
  [NSApp activateIgnoringOtherApps:YES];
}

- (void)refreshUI {
  pchat_ios_palette pal = pchat_ios_current_palette();
  self.window.contentView.layer.backgroundColor = pchat_mac_color(pal.canvas).CGColor;
  self.topBar.layer.backgroundColor = pchat_mac_color(pal.toolbar).CGColor;
  self.radioBar.layer.backgroundColor = pchat_mac_color(pal.surface_raised).CGColor;

  self.brandLabel.textColor = pchat_mac_color(pal.text_primary);
  const char *acct = pchat_ios_active_account_label();
  const char *typing = pchat_ios_typing_summary();
  const char *banner = pchat_ios_status_banner();
  const char *notif = pchat_ios_notifications_summary();
  const char *outbox = pchat_ios_outbox_summary();
  NSString *st = (typing && typing[0] != '\0')
                     ? [NSString stringWithFormat:@"[%s] %s", acct ? acct : "All", typing]
                     : [NSString stringWithFormat:@"[%s] %s", acct ? acct : "All",
                                                  banner ? banner : ""];
  if (notif && strstr(notif, "[DND]") != NULL)
    st = [st stringByAppendingString:@" | DND"];
  if (outbox && strstr(outbox, "Outbox: 0") == NULL)
    st = [st stringByAppendingFormat:@" | %s", outbox];
  self.statusLabel.stringValue = st;
  self.statusLabel.textColor = pchat_mac_color(pal.text_secondary);

  self.timelineView.backgroundColor = pchat_mac_color(pal.canvas);
  self.timelineView.textColor = pchat_mac_color(pal.text_primary);
  self.timelineView.string = [NSString stringWithUTF8String:pchat_ios_active_timeline_text()];

  NSString *station = [NSString stringWithUTF8String:pchat_ios_radio_station_name()];
  NSString *nowPlaying = [NSString stringWithUTF8String:pchat_ios_radio_now_playing()];
  self.radioTitleLabel.stringValue =
      [NSString stringWithFormat:@"%@  |  %@ (%d%%)", station, nowPlaying,
                                 pchat_ios_radio_volume_pct()];
  self.radioTitleLabel.textColor = pchat_mac_color(pal.accent);
  self.radioPlayButton.title = pchat_ios_radio_is_playing() ? @"Stop" : @"Play";

  [self.roomTable reloadData];
  NSInteger activeIdx = (NSInteger)pchat_ios_active_room_index();
  if (activeIdx >= 0 && activeIdx < (NSInteger)pchat_ios_room_count()) {
    [self.roomTable selectRowIndexes:[NSIndexSet indexSetWithIndex:(NSUInteger)activeIdx]
                byExtendingSelection:NO];
  }
}

- (void)syncRadioAudio {
  if (!pchat_ios_radio_is_playing()) {
    [self.radioPlayer pause];
    return;
  }
  NSString *urlStr = [NSString stringWithUTF8String:pchat_ios_radio_stream_url()];
  if (urlStr.length == 0)
    return;
  if (!self.radioPlayer || ![self.loadedStreamUrl isEqualToString:urlStr]) {
    NSURL *url = [NSURL URLWithString:urlStr];
    if (!url)
      return;
    AVPlayerItem *item = [AVPlayerItem playerItemWithURL:url];
    self.metadataOutput = [[AVPlayerItemMetadataOutput alloc] initWithIdentifiers:nil];
    [self.metadataOutput setDelegate:self queue:dispatch_get_main_queue()];
    [item addOutput:self.metadataOutput];
    self.radioPlayer = [AVPlayer playerWithPlayerItem:item];
    self.loadedStreamUrl = urlStr;
  }
  self.radioPlayer.volume = (float)pchat_ios_radio_volume_pct() / 100.0f;
  [self.radioPlayer play];
}

- (void)metadataOutput:(AVPlayerItemMetadataOutput *)output
    didOutputTimedMetadataGroups:(NSArray<AVTimedMetadataGroup *> *)groups
             fromPlayerItemTrack:(AVPlayerItemTrack *)track {
  (void)output;
  (void)track;
  for (AVTimedMetadataGroup *g in groups) {
    for (AVMetadataItem *item in g.items) {
      NSString *val = item.stringValue;
      if (val.length > 0) {
        NSString *icy = [NSString stringWithFormat:@"StreamTitle='%@';", val];
        pchat_ios_radio_apply_icy(icy.UTF8String);
        [self refreshUI];
      }
    }
  }
}

- (void)onPollTick:(NSTimer *)timer {
  (void)timer;
  if (pchat_ios_poll_worker())
    [self refreshUI];
}

- (void)onSend:(id)sender {
  (void)sender;
  NSString *text = self.composerField.stringValue;
  if (text.length == 0)
    return;
  pchat_ios_submit_input(text.UTF8String);
  self.composerField.stringValue = @"";
  [self refreshUI];
}

- (BOOL)control:(NSControl *)control textView:(NSTextView *)textView doCommandBySelector:(SEL)sel {
  (void)control;
  (void)textView;
  if (sel == @selector(insertNewline:)) {
    [self onSend:nil];
    return YES;
  }
  if (sel == @selector(insertTab:)) {
    NSString *cur = self.composerField.stringValue ?: @"";
    const char *raw = pchat_ios_autocomplete_json(cur.UTF8String);
    NSData *d = raw ? [NSData dataWithBytes:raw length:strlen(raw)] : nil;
    NSDictionary *doc = d ? [NSJSONSerialization JSONObjectWithData:d options:0 error:nil] : nil;
    NSArray *items = [doc isKindOfClass:[NSDictionary class]] ? doc[@"items"] : nil;
    if (items.count > 0 && [items.firstObject isKindOfClass:[NSDictionary class]]) {
      NSString *ins = items.firstObject[@"insert"];
      if ([ins isKindOfClass:[NSString class]]) {
        NSRange ws = [cur rangeOfCharacterFromSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]
                                          options:NSBackwardsSearch];
        NSUInteger tokenStart = (ws.location == NSNotFound) ? 0 : (ws.location + ws.length);
        NSString *prefix = [cur substringToIndex:tokenStart];
        self.composerField.stringValue = [NSString stringWithFormat:@"%@%@ ", prefix, ins];
        return YES;
      }
    }
  }
  return NO;
}

- (void)onE2EE:(id)sender {
  (void)sender;
  NSAlert *alert = [[NSAlert alloc] init];
  alert.messageText = @"E2EE & Transport Security (0% Rust)";
  alert.informativeText = [NSString stringWithUTF8String:pchat_ios_run_e2ee_diagnostics()];
  [alert runModal];
  [self refreshUI];
}

- (void)onCycleProxy:(id)sender {
  (void)sender;
  pchat_ios_cycle_proxy();
  [self refreshUI];
}

- (void)onSASVerify:(id)sender {
  (void)sender;
  const char *preview = pchat_ios_run_sas_step(-1);
  NSAlert *alert = [[NSAlert alloc] init];
  alert.messageText = @"Matrix SAS v1 Verification";
  alert.informativeText = [NSString
      stringWithFormat:@"Compare these 7 emojis & 3 decimals with peer:\n\n%s",
                       preview ? preview : ""];
  [alert addButtonWithTitle:@"They Match! (Cross-Sign)"];
  [alert addButtonWithTitle:@"Mismatch (Blacklist)"];
  [alert addButtonWithTitle:@"Cancel"];
  NSModalResponse resp = [alert runModal];
  if (resp == NSAlertFirstButtonReturn)
    pchat_ios_run_sas_step(1);
  else if (resp == NSAlertSecondButtonReturn)
    pchat_ios_run_sas_step(0);
  [self refreshUI];
}

- (void)onInitAgents:(id)sender {
  (void)sender;
  pchat_ios_init_agents_workspace();
  [self refreshUI];
}

- (void)onAccounts:(id)sender {
  (void)sender;
  const char *raw = pchat_ios_accounts_json();
  NSData *data = raw ? [NSData dataWithBytes:raw length:strlen(raw)] : nil;
  NSDictionary *doc = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
  NSArray *accts = [doc isKindOfClass:[NSDictionary class]] ? doc[@"accounts"] : @[];
  NSAlert *alert = [[NSAlert alloc] init];
  alert.messageText = @"Multi-Account Workspace Filter";
  alert.informativeText = [NSString stringWithUTF8String:pchat_ios_accounts_summary()];
  [alert addButtonWithTitle:@"All Accounts"];
  NSMutableArray<NSString *> *aliases = [NSMutableArray array];
  for (NSDictionary *item in accts) {
    NSString *alias = item[@"alias"];
    if (![alias isKindOfClass:[NSString class]] || aliases.count >= 3)
      continue;
    [aliases addObject:alias];
    [alert addButtonWithTitle:alias];
  }
  NSModalResponse resp = [alert runModal];
  if (resp == NSAlertFirstButtonReturn) {
    pchat_ios_select_account("all");
  } else if (resp >= NSAlertSecondButtonReturn) {
    NSUInteger idx = (NSUInteger)(resp - NSAlertSecondButtonReturn);
    if (idx < aliases.count)
      pchat_ios_select_account(aliases[idx].UTF8String);
  }
  [self refreshUI];
}

- (void)onSearchTimeline:(id)sender {
  (void)sender;
  NSAlert *prompt = [[NSAlert alloc] init];
  prompt.messageText = @"Search Active Timeline";
  prompt.informativeText = @"Enter text or filter (has:link, has:code, from:System):";
  NSTextField *input = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 280, 24)];
  prompt.accessoryView = input;
  [prompt addButtonWithTitle:@"Search"];
  [prompt addButtonWithTitle:@"Cancel"];
  if ([prompt runModal] != NSAlertFirstButtonReturn)
    return;
  const char *raw = pchat_ios_search_timeline_json(input.stringValue.UTF8String);
  NSData *data = raw ? [NSData dataWithBytes:raw length:strlen(raw)] : nil;
  NSDictionary *doc = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
  NSArray *hits = [doc isKindOfClass:[NSDictionary class]] ? doc[@"hits"] : @[];
  NSMutableString *out = [NSMutableString stringWithFormat:@"Matches: %lu\n\n", (unsigned long)hits.count];
  NSUInteger shown = 0;
  for (NSDictionary *h in hits) {
    if (shown++ >= 8)
      break;
    [out appendFormat:@"%@: %@\n", h[@"sender"] ?: @"", h[@"body"] ?: @""];
  }
  NSAlert *res = [[NSAlert alloc] init];
  res.messageText = @"Timeline Search Results";
  res.informativeText = out;
  [res runModal];
}

- (void)onExportRoom:(id)sender {
  (void)sender;
  const char *txt = pchat_ios_export_active_room(1);
  NSString *body = txt ? [NSString stringWithUTF8String:txt] : @"";
  if (body.length > 900)
    body = [[body substringToIndex:897] stringByAppendingString:@"..."];
  NSAlert *res = [[NSAlert alloc] init];
  res.messageText = @"Active Room Export (TXT)";
  res.informativeText = body;
  [res runModal];
}

- (void)onQuickSwitch:(id)sender {
  (void)sender;
  NSAlert *qAlert = [[NSAlert alloc] init];
  qAlert.messageText = @"Quick Switch (/go)";
  qAlert.informativeText = @"Enter room name, alias, or ID:";
  NSTextField *input = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 260, 24)];
  qAlert.accessoryView = input;
  [qAlert addButtonWithTitle:@"Jump"];
  [qAlert addButtonWithTitle:@"Cancel"];
  if ([qAlert runModal] == NSAlertFirstButtonReturn && input.stringValue.length > 0)
    (void)pchat_ios_quick_switch(input.stringValue.UTF8String);
  [self refreshUI];
}

- (void)onWorkspaceHub:(id)sender {
  (void)sender;
  const char *notif = pchat_ios_notifications_summary();
  const char *outbox = pchat_ios_outbox_summary();
  const char *pres = pchat_ios_presence_summary();
  const char *usage = pchat_ios_usage_summary();
  const char *budget = pchat_ios_budget_status();
  const char *presets = pchat_ios_presets_json();
  const char *devices = pchat_ios_devices_json();
  const char *roomInfo = pchat_ios_room_info_json();
  const char *dms = pchat_ios_dms_json();
  const char *templates = pchat_ios_templates_json();
  const char *wsPlan = pchat_ios_workspace_plan_json();
  const char *workflows = pchat_ios_workflows_json();
  const char *wmPresets = pchat_ios_wm_presets_json();
  const char *subagents = pchat_ios_subagents_json();
  const char *skillsHooks = pchat_ios_skills_hooks_json();
  const char *media = pchat_ios_media_summary();
  const char *snapshots = pchat_ios_snapshots_json();
  const char *cpSnip = pchat_ios_checkpoints_snippets_json();
  const char *lspMcp = pchat_ios_lsp_mcp_summary();
  const char *agentMode = pchat_ios_agent_mode();
  const char *provHealth = pchat_ios_provider_health_json();
  const char *privMedia = pchat_ios_privacy_media_json();
  const char *secPosture = pchat_ios_security_posture_json();
  const char *routingCost = pchat_ios_routing_cost_json();
  const char *tasksJson = pchat_ios_tasks_json();
  const char *idxRet = pchat_ios_index_retention_json();
  const char *e2eeAudit = pchat_ios_e2ee_audit_json();
  const char *compPol = pchat_ios_compact_policy_json();
  const char *verifyAll = pchat_ios_verify_all_json();
  const char *toolStats = pchat_ios_tool_stats_json();
  const char *wsHealth = pchat_ios_workspace_health_json();
  const char *agentProfs = pchat_ios_agent_profiles_json();
  const char *bridgeHealth = pchat_ios_bridge_health_json();
  const char *mlsStatus = pchat_ios_mls_status_json();
  const char *folders = pchat_ios_folders_json();
  const char *doctor = pchat_ios_doctor_json();
  NSString *info = [NSString
      stringWithFormat:@"%s | %s\n%s\n%s | %s\nRoom: %s\nDMs: %s\nTemplates: %s\nWorkspace: %s\nWorkflows: %s\nWM Presets: %s\nSubagents: %s\nSkills/Hooks: %s\nMedia: %s\nSnapshots: %s\nCheckpoints/Snippets: %s\nLSP/MCP & Accounts: %s\nAgent Mode: %s\nProvider Health: %s\nPrivacy/Media: %s\nSecurity Posture: %s\nRouting/Cost: %s\nTasks: %s\nCode Index/Hygiene: %s\nE2EE Audit: %s\nCompaction Policy: %s\nVerify-All (M100): %s\nTool Telemetry (M102): %s\nWorkspace Health (M104): %s\nAgent Profiles (M106): %s\nBridge Health (M108): %s\nMLS RFC 9420 (M109): %s\nPresets: %s\nDevices: %s\nFolders: %s\n\nDoctor: %s",
                       notif ? notif : "", outbox ? outbox : "", pres ? pres : "",
                       usage ? usage : "", budget ? budget : "", roomInfo ? roomInfo : "{}",
                       dms ? dms : "{}", templates ? templates : "{}", wsPlan ? wsPlan : "{}",
                       workflows ? workflows : "{}", wmPresets ? wmPresets : "{}",
                       subagents ? subagents : "{}", skillsHooks ? skillsHooks : "{}",
                       media ? media : "", snapshots ? snapshots : "{}",
                       cpSnip ? cpSnip : "{}", lspMcp ? lspMcp : "{}",
                       agentMode ? agentMode : "build", provHealth ? provHealth : "{}",
                       privMedia ? privMedia : "{}", secPosture ? secPosture : "{}",
                       routingCost ? routingCost : "{}", tasksJson ? tasksJson : "{}",
                       idxRet ? idxRet : "{}", e2eeAudit ? e2eeAudit : "{}",
                       compPol ? compPol : "{}", verifyAll ? verifyAll : "{}",
                       toolStats ? toolStats : "{}", wsHealth ? wsHealth : "{}",
                       agentProfs ? agentProfs : "[]", bridgeHealth ? bridgeHealth : "{}",
                       mlsStatus ? mlsStatus : "{}", presets ? presets : "{}",
                       devices ? devices : "{}", folders ? folders : "{}", doctor ? doctor : "{}"];
  if (info.length > 2180)
    info = [[info substringToIndex:2177] stringByAppendingString:@"..."];
  NSAlert *alert = [[NSAlert alloc] init];
  alert.messageText = @"Workspace Hub (M40-M110 Doctor, MLS, AI & Ecosystem)";
  alert.informativeText = info;
  [alert addButtonWithTitle:@"Close"];
  [alert addButtonWithTitle:@"Quick Switch..."];
  [alert addButtonWithTitle:@"Worktree Diff"];
  [alert addButtonWithTitle:@"Edit History"];
  [alert addButtonWithTitle:@"Snapshot Now"];
  [alert addButtonWithTitle:@"Rewind Latest"];
  [alert addButtonWithTitle:@"Toggle DND"];
  [alert addButtonWithTitle:@"Flush Outbox"];
  [alert addButtonWithTitle:@"All Folders"];
  [alert addButtonWithTitle:@"Next Unread"];
  [alert addButtonWithTitle:@"Cycle Read Mode"];
  NSModalResponse resp = [alert runModal];
  if (resp == NSAlertSecondButtonReturn) {
    [self onQuickSwitch:nil];
  } else if (resp == NSAlertThirdButtonReturn) {
    const char *diff = pchat_ios_worktree_diff_text();
    NSString *dstr = (diff && *diff) ? [NSString stringWithUTF8String:diff]
                                     : @"No active worktree or agent diff recorded yet.";
    if (dstr.length > 1200)
      dstr = [[dstr substringToIndex:1197] stringByAppendingString:@"..."];
    NSAlert *dAlert = [[NSAlert alloc] init];
    dAlert.messageText = @"Worktree / Agent Diff";
    dAlert.informativeText = dstr;
    [dAlert addButtonWithTitle:@"OK"];
    [dAlert runModal];
  } else if (resp == NSAlertThirdButtonReturn + 1) {
    const char *eh = pchat_ios_edit_history_json();
    NSString *estr = (eh && *eh) ? [NSString stringWithUTF8String:eh] : @"{}";
    if (estr.length > 1200)
      estr = [[estr substringToIndex:1197] stringByAppendingString:@"..."];
    NSAlert *eAlert = [[NSAlert alloc] init];
    eAlert.messageText = @"Room Edit History (/edits)";
    eAlert.informativeText = estr;
    [eAlert addButtonWithTitle:@"OK"];
    [eAlert runModal];
  } else if (resp == NSAlertThirdButtonReturn + 2) {
    const char *res = pchat_ios_create_snapshot("macos-hub");
    NSAlert *sAlert = [[NSAlert alloc] init];
    sAlert.messageText = @"Workspace Snapshot";
    sAlert.informativeText = (res && *res) ? [NSString stringWithUTF8String:res] : @"Snapshot done.";
    [sAlert addButtonWithTitle:@"OK"];
    [sAlert runModal];
  } else if (resp == NSAlertThirdButtonReturn + 3) {
    const char *res = pchat_ios_rewind_snapshot(NULL);
    NSAlert *rAlert = [[NSAlert alloc] init];
    rAlert.messageText = @"Workspace Rewind";
    rAlert.informativeText = (res && *res) ? [NSString stringWithUTF8String:res] : @"Rewind done.";
    [rAlert addButtonWithTitle:@"OK"];
    [rAlert runModal];
  } else if (resp == NSAlertThirdButtonReturn + 4) {
    pchat_ios_submit_input("/notify dnd");
  } else if (resp == NSAlertThirdButtonReturn + 5) {
    pchat_ios_submit_input("/outbox flush");
  } else if (resp == NSAlertThirdButtonReturn + 6) {
    pchat_ios_select_folder("all");
  } else if (resp == NSAlertThirdButtonReturn + 7) {
    (void)pchat_ios_jump_next_unread();
  } else if (resp == NSAlertThirdButtonReturn + 8) {
    (void)pchat_ios_cycle_read_mode();
  }
  [self refreshUI];
}

- (void)onSSHHelp:(id)sender {
  (void)sender;
  pchat_ios_submit_input("/backend ssh");
  [self refreshUI];
}

- (void)onTheme:(id)sender {
  (void)sender;
  pchat_ios_cycle_theme();
  [self refreshUI];
}

- (void)onAccent:(id)sender {
  (void)sender;
  pchat_ios_cycle_accent();
  [self refreshUI];
}

- (void)onToggleLang:(id)sender {
  (void)sender;
  static const char *kLangCmds[5] = {
      "/lang en", "/lang de", "/lang ru", "/lang es", "/lang fr"};
  static int langIdx = 0;
  langIdx = (langIdx + 1) % 5;
  pchat_ios_submit_input(kLangCmds[langIdx]);
  [self refreshUI];
}

- (void)onRadioPlay:(id)sender {
  (void)sender;
  pchat_ios_radio_toggle_play();
  [self syncRadioAudio];
  [self refreshUI];
}

- (void)onRadioNext:(id)sender {
  (void)sender;
  pchat_ios_radio_next();
  [self syncRadioAudio];
  [self refreshUI];
}

- (void)onRadioPrev:(id)sender {
  (void)sender;
  pchat_ios_radio_prev();
  [self syncRadioAudio];
  [self refreshUI];
}

- (NSInteger)numberOfRowsInTableView:(NSTableView *)tableView {
  (void)tableView;
  return (NSInteger)pchat_ios_room_count();
}

- (id)tableView:(NSTableView *)tableView
    objectValueForTableColumn:(NSTableColumn *)tableColumn
                          row:(NSInteger)row {
  (void)tableView;
  (void)tableColumn;
  return [NSString stringWithUTF8String:pchat_ios_room_label((size_t)row)];
}

- (void)tableViewSelectionDidChange:(NSNotification *)notification {
  (void)notification;
  NSInteger row = self.roomTable.selectedRow;
  if (row >= 0) {
    pchat_ios_select_room((size_t)row);
    [self refreshUI];
  }
}

- (void)applicationWillTerminate:(NSNotification *)notification {
  (void)notification;
  (void)pchat_ios_save_session(pchat_mac_session_path().UTF8String, kPChatMacVaultKey);
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender {
  (void)sender;
  return YES;
}

@end

int main(int argc, const char *argv[]) {
  (void)argc;
  (void)argv;
  @autoreleasepool {
    NSApplication *app = [NSApplication sharedApplication];
    [app setActivationPolicy:NSApplicationActivationPolicyRegular];
    PChatMacAppDelegate *delegate = [[PChatMacAppDelegate alloc] init];
    app.delegate = delegate;
    [app run];
  }
  return 0;
}
