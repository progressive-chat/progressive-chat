// SPDX-License-Identifier: AGPL-3.0-only
// Native macOS arm64 AppKit + AVFoundation GUI shell hosting the full pure
// C++26 Progressive Chat engine (Matrix/MatrixRTC, IRCv3, XMPP/OMEMO 2,
// 8 Agent Harnesses + SSH/Code-Server/AgyRemote, Voyage theme, and real
// hardware-decoded AVPlayer Progressive Radio with live ICY StreamTitle).
#import <AVFoundation/AVFoundation.h>
#import <AppKit/AppKit.h>
#if __has_include(<UserNotifications/UserNotifications.h>)
#import <UserNotifications/UserNotifications.h>
#endif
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

// M316: Rich attributed Markdown builder (bold, italic, inline code, mentions, links, quotes).
static NSAttributedString *pchat_mac_rich_attributed(NSArray *spans, NSString *fallbackBody,
                                                     pchat_ios_palette pal) {
  NSMutableAttributedString *out = [[NSMutableAttributedString alloc] init];
  NSFont *baseFont = [NSFont systemFontOfSize:13.0];
  NSFont *boldFont = [NSFont boldSystemFontOfSize:13.0];
  NSFont *monoFont = [NSFont monospacedSystemFontOfSize:12.0 weight:NSFontWeightRegular];
  NSFont *italicFont =
      [[NSFontManager sharedFontManager] convertFont:baseFont toHaveTrait:NSItalicFontMask];
  if (!italicFont)
    italicFont = baseFont;
  NSColor *fg = pchat_mac_color(pal.text_primary);
  NSColor *sec = pchat_mac_color(pal.text_secondary);
  NSColor *acc = pchat_mac_color(pal.accent);
  NSColor *codeBg = [pchat_mac_color(pal.surface_raised) colorWithAlphaComponent:0.85];

  if (![spans isKindOfClass:[NSArray class]] || spans.count == 0) {
    return [[NSAttributedString alloc]
        initWithString:(fallbackBody ?: @"")
            attributes:@{NSFontAttributeName : baseFont, NSForegroundColorAttributeName : fg}];
  }
  for (id item in spans) {
    if (![item isKindOfClass:[NSDictionary class]])
      continue;
    NSDictionary *sp = (NSDictionary *)item;
    NSString *kind = [sp[@"kind"] isKindOfClass:[NSString class]] ? sp[@"kind"] : @"plain";
    NSString *txt = [sp[@"text"] isKindOfClass:[NSString class]] ? sp[@"text"] : @"";
    if (txt.length == 0)
      continue;
    NSMutableDictionary *attrs =
        [@{NSFontAttributeName : baseFont, NSForegroundColorAttributeName : fg} mutableCopy];
    if ([kind isEqualToString:@"bold"]) {
      attrs[NSFontAttributeName] = boldFont;
    } else if ([kind isEqualToString:@"italic"]) {
      attrs[NSFontAttributeName] = italicFont;
    } else if ([kind isEqualToString:@"code"]) {
      attrs[NSFontAttributeName] = monoFont;
      attrs[NSForegroundColorAttributeName] = acc;
      attrs[NSBackgroundColorAttributeName] = codeBg;
    } else if ([kind isEqualToString:@"mention"]) {
      attrs[NSFontAttributeName] = boldFont;
      attrs[NSForegroundColorAttributeName] = acc;
    } else if ([kind isEqualToString:@"link"]) {
      attrs[NSForegroundColorAttributeName] = acc;
      attrs[NSUnderlineStyleAttributeName] = @(NSUnderlineStyleSingle);
      NSURL *u = [NSURL URLWithString:txt];
      if (u)
        attrs[NSLinkAttributeName] = u;
    } else if ([kind isEqualToString:@"quote"]) {
      attrs[NSFontAttributeName] = italicFont;
      attrs[NSForegroundColorAttributeName] = sec;
      txt = [@"| " stringByAppendingString:txt];
    }
    [out appendAttributedString:[[NSAttributedString alloc] initWithString:txt attributes:attrs]];
  }
  return out;
}

// M283: Native macOS NSDraggingDestination root view accepting Finder file drops.
@interface PChatDropRootView : NSView <NSDraggingDestination>
@property(nonatomic, copy) void (^onFilesDropped)(void);
@end

@implementation PChatDropRootView
- (instancetype)initWithFrame:(NSRect)frameRect {
  self = [super initWithFrame:frameRect];
  if (self) {
    self.wantsLayer = YES;
    [self registerForDraggedTypes:@[ NSPasteboardTypeFileURL ]];
  }
  return self;
}

- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
  (void)sender;
  // M355: visible drop-zone feedback (accent border while dragging files over the window).
  self.layer.borderWidth = 2.0;
  self.layer.borderColor = [NSColor controlAccentColor].CGColor;
  return NSDragOperationCopy;
}

- (void)draggingExited:(id<NSDraggingInfo>)sender {
  (void)sender;
  self.layer.borderWidth = 0.0;
}

- (BOOL)prepareForDragOperation:(id<NSDraggingInfo>)sender {
  (void)sender;
  return YES;
}

- (void)concludeDragOperation:(id<NSDraggingInfo>)sender {
  (void)sender;
  self.layer.borderWidth = 0.0;
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
  NSPasteboard *pb = [sender draggingPasteboard];
  NSArray<NSURL *> *urls =
      [pb readObjectsForClasses:@[ [NSURL class] ]
                        options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
  BOOL any = NO;
  NSFileManager *fm = [NSFileManager defaultManager];
  for (NSURL *u in urls) {
    NSString *path = u.path;
    if (path.length == 0)
      continue;
    NSDictionary *attrs = [fm attributesOfItemAtPath:path error:nil];
    uint64_t sz = (uint64_t)[attrs fileSize];
    if (pchat_ios_drop_file(path.UTF8String, sz) != 0)
      any = YES;
  }
  if (any && self.onFilesDropped)
    self.onFilesDropped();
  return any;
}
@end

// M355: Hover-aware table cell so Clean mode can reveal message actions on mouse-over
// (Telegram / Slack / Element X feel) instead of hiding them entirely.
@interface PChatHoverView : NSView
@property(nonatomic, copy) void (^onHoverChange)(BOOL inside);
@end

@implementation PChatHoverView {
  NSTrackingArea *_hoverArea;
}

- (void)updateTrackingAreas {
  [super updateTrackingAreas];
  if (_hoverArea)
    [self removeTrackingArea:_hoverArea];
  _hoverArea = [[NSTrackingArea alloc]
      initWithRect:NSZeroRect
           options:(NSTrackingMouseEnteredAndExited | NSTrackingActiveInKeyWindow |
                    NSTrackingInVisibleRect)
             owner:self
          userInfo:nil];
  [self addTrackingArea:_hoverArea];
}

- (void)mouseEntered:(NSEvent *)event {
  (void)event;
  if (self.onHoverChange)
    self.onHoverChange(YES);
}

- (void)mouseExited:(NSEvent *)event {
  (void)event;
  if (self.onHoverChange)
    self.onHoverChange(NO);
}
@end

@interface PChatMacAppDelegate
    : NSObject <NSApplicationDelegate, NSTableViewDataSource, NSTableViewDelegate,
                NSTextFieldDelegate, AVPlayerItemMetadataOutputPushDelegate,
                UNUserNotificationCenterDelegate>
@property(nonatomic, strong) NSWindow *window;
@property(nonatomic, strong) NSView *topBar;
@property(nonatomic, strong) NSTextField *brandLabel;
@property(nonatomic, strong) NSSegmentedControl *uiModeControl;
@property(nonatomic, strong) NSTextField *statusLabel;
@property(nonatomic, strong) NSButton *agentModeButton;
@property(nonatomic, strong) NSButton *workbenchBtn;
@property(nonatomic, strong) NSButton *radioToggleButton;
@property(nonatomic, assign) BOOL radioBarVisible;
@property(nonatomic, strong) NSView *radioBar;
@property(nonatomic, strong) NSTextField *radioTitleLabel;
@property(nonatomic, strong) NSButton *radioPlayButton;
@property(nonatomic, strong) NSButton *radioEqButton;
@property(nonatomic, strong) NSButton *adblockButton;
@property(nonatomic, strong) NSArray<NSView *> *spectrumBars;
@property(nonatomic, strong) NSSplitView *mainSplitView;
@property(nonatomic, strong) NSSearchField *roomFilterField;
@property(nonatomic, strong) NSView *roomHeaderBar;
@property(nonatomic, strong) NSView *roomHeaderAvatar;
@property(nonatomic, strong) NSTextField *roomHeaderAvatarLbl;
@property(nonatomic, strong) NSTextField *roomHeaderTitle;
@property(nonatomic, strong) NSTextField *roomHeaderSub;
@property(nonatomic, strong) NSView *welcomeBanner;
@property(nonatomic, assign) BOOL welcomeDismissed;
@property(nonatomic, strong) NSButton *jumpLatestBtn;
@property(nonatomic, assign) NSInteger lastBubbleCount;
@property(nonatomic, assign) BOOL forceScrollBottom;
@property(nonatomic, strong) NSView *drawerPane;
@property(nonatomic, strong) NSSegmentedControl *drawerTabControl;
@property(nonatomic, strong) NSScrollView *drawerScroll;
@property(nonatomic, strong) NSProgressIndicator *ctxProgress;
@property(nonatomic, strong) NSTextView *drawerTextView;
@property(nonatomic, assign) BOOL drawerVisible;
@property(nonatomic, strong) NSView *autocompleteBar;
@property(nonatomic, strong) NSMutableArray<NSButton *> *autocompleteChips;
@property(nonatomic, strong) NSTableView *roomTable;
@property(nonatomic, strong) NSTableView *timelineTable;
@property(nonatomic, strong) NSSegmentedControl *spaceControl;
@property(nonatomic, strong) NSView *composerCtxBar;
@property(nonatomic, strong) NSTextField *composerCtxLabel;
@property(nonatomic, strong) NSImageView *composerThumbView;
@property(nonatomic, strong) NSButton *removeStagedBtn;
@property(nonatomic, strong) NSButton *sendStagedBtn;
@property(nonatomic, strong) NSButton *cancelCtxBtn;
@property(nonatomic, strong) NSPanel *lightboxPanel;
@property(nonatomic, strong) NSPanel *callPanel;
@property(nonatomic, strong) NSTextField *callBannerLabel;
@property(nonatomic, strong) NSPanel *prefsPanel;
@property(nonatomic, strong) NSTextField *prefsLabel;
@property(nonatomic, strong) NSPanel *palettePanel;
@property(nonatomic, strong) NSTextField *paletteField;
@property(nonatomic, strong) NSTableView *paletteTable;
@property(nonatomic, strong) NSArray<NSDictionary *> *paletteHits;
@property(nonatomic, strong) NSPanel *searchPanel;
@property(nonatomic, strong) NSTextField *searchField;
@property(nonatomic, strong) NSButton *searchAllCheck;
@property(nonatomic, strong) NSTableView *searchTable;
@property(nonatomic, strong) NSArray<NSDictionary *> *searchHits;
@property(nonatomic, strong) NSPanel *connectPanel;
@property(nonatomic, strong) NSPopUpButton *connectProtoPop;
@property(nonatomic, strong) NSTextField *connectHostField;
@property(nonatomic, strong) NSTextField *connectIdentField;
@property(nonatomic, strong) NSSecureTextField *connectSecretField;
@property(nonatomic, strong) NSTextField *connectExtraField;
@property(nonatomic, strong) NSTextField *connectStatusLabel;
@property(nonatomic, strong) NSPanel *pinnedMembersPanel;
@property(nonatomic, strong) NSTextField *pinnedMembersLabel;
@property(nonatomic, strong) NSTextField *memberTargetField;
@property(nonatomic, strong) NSPanel *roomSettingsPanel;
@property(nonatomic, strong) NSTextField *roomSettingsLabel;
@property(nonatomic, strong) AVAudioPlayer *voicePlayer;
@property(nonatomic, strong) AVAudioRecorder *voiceRecorder;
@property(nonatomic, copy) NSString *voiceCapturePath;
@property(nonatomic, strong) NSButton *voiceButton;
@property(nonatomic, strong) NSTextField *composerField;
@property(copy, nonatomic) NSString *draftRoomId;
@property(assign, nonatomic) NSInteger lastUnreadNotifs;
@property(nonatomic, strong) NSTimer *pollTimer;
@property(nonatomic, strong) AVPlayer *radioPlayer;
@property(nonatomic, strong) AVPlayerItemMetadataOutput *metadataOutput;
@property(nonatomic, copy) NSString *loadedStreamUrl;
@property(nonatomic, strong) NSPanel *inspectorPanel;
@property(nonatomic, strong) NSMutableArray<NSTextView *> *inspectorTextViews;
- (NSDictionary *)bubbleDictForRow:(NSInteger)row;
@end

@implementation PChatMacAppDelegate

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
  (void)notification;
  pchat_ios_engine_init();
  (void)pchat_ios_auto_restore_session(pchat_mac_session_path().UTF8String, kPChatMacVaultKey);
  // M374: request notification permission once so unread messages raise native
  // Notification Center banners (clicking a banner jumps to that room).
  [UNUserNotificationCenter currentNotificationCenter].delegate = self;
  [[UNUserNotificationCenter currentNotificationCenter]
      requestAuthorizationWithOptions:(UNAuthorizationOptionAlert | UNAuthorizationOptionSound |
                                      UNAuthorizationOptionBadge)
                    completionHandler:^(BOOL granted, NSError *err) {
                      (void)granted;
                      (void)err;
                    }];

  NSRect frame = NSMakeRect(120, 120, 1140, 740);
  self.window = [[NSWindow alloc]
      initWithContentRect:frame
                styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                           NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                  backing:NSBackingStoreBuffered
                    defer:NO];
  self.window.title = @"Progressive Chat (Pure C++26 | macOS arm64)";
  self.window.minSize = NSMakeSize(820, 520);

  PChatDropRootView *root = [[PChatDropRootView alloc] initWithFrame:NSMakeRect(0, 0, 1140, 740)];
  __weak PChatMacAppDelegate *weakSelf = self;
  root.onFilesDropped = ^{
    [weakSelf refreshUI];
  };
  self.window.contentView = root;

  // M347: Clean, calm 44px top bar (Brand + Clean|Pro|Agent + 5 crisp primary actions).
  self.topBar = [[NSView alloc] initWithFrame:NSMakeRect(0, 696, 1140, 44)];
  self.topBar.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
  self.topBar.wantsLayer = YES;
  [root addSubview:self.topBar];

  self.brandLabel = [NSTextField labelWithString:@"Progressive Chat"];
  self.brandLabel.font = [NSFont boldSystemFontOfSize:14.5];
  self.brandLabel.frame = NSMakeRect(14, 12, 134, 20);
  [self.topBar addSubview:self.brandLabel];

  self.uiModeControl =
      [NSSegmentedControl segmentedControlWithLabels:@[ @"Clean", @"Pro", @"Agent" ]
                                        trackingMode:NSSegmentSwitchTrackingSelectOne
                                              target:self
                                              action:@selector(onUiModeChanged:)];
  self.uiModeControl.selectedSegment = 0;
  self.uiModeControl.frame = NSMakeRect(152, 9, 174, 26);
  [self.topBar addSubview:self.uiModeControl];

  self.statusLabel = [NSTextField labelWithString:@""];
  self.statusLabel.font = [NSFont systemFontOfSize:11.5];
  self.statusLabel.lineBreakMode = NSLineBreakByTruncatingTail;
  self.statusLabel.frame = NSMakeRect(336, 13, 270, 18);
  self.statusLabel.autoresizingMask = NSViewWidthSizable;
  [self.topBar addSubview:self.statusLabel];

  // Pro/Agent-only contextual controls (hidden in Clean mode for zero clutter).
  self.agentModeButton =
      [NSButton buttonWithTitle:@"build" target:self action:@selector(onCycleAgentMode:)];
  self.agentModeButton.frame = NSMakeRect(616, 8, 66, 28);
  self.agentModeButton.autoresizingMask = NSViewMinXMargin;
  self.agentModeButton.hidden = YES;
  [self.topBar addSubview:self.agentModeButton];

  self.workbenchBtn =
      [NSButton buttonWithTitle:@"Workbench" target:self action:@selector(onToggleSideDrawer:)];
  self.workbenchBtn.frame = NSMakeRect(688, 8, 86, 28);
  self.workbenchBtn.autoresizingMask = NSViewMinXMargin;
  self.workbenchBtn.hidden = YES;
  [self.topBar addSubview:self.workbenchBtn];

  NSButton *paletteBtn =
      [NSButton buttonWithTitle:@"Cmd+K" target:self action:@selector(onQuickSwitch:)];
  paletteBtn.frame = NSMakeRect(780, 8, 68, 28);
  paletteBtn.autoresizingMask = NSViewMinXMargin;
  [self.topBar addSubview:paletteBtn];

  NSButton *connectBtn =
      [NSButton buttonWithTitle:@"Connect" target:self action:@selector(onConnectWizard:)];
  connectBtn.frame = NSMakeRect(854, 8, 72, 28);
  connectBtn.autoresizingMask = NSViewMinXMargin;
  [self.topBar addSubview:connectBtn];

  self.radioToggleButton =
      [NSButton buttonWithTitle:@"Radio" target:self action:@selector(onToggleRadioBar:)];
  self.radioToggleButton.frame = NSMakeRect(932, 8, 60, 28);
  self.radioToggleButton.accessibilityLabel = @"Progressive Radio";
  self.radioToggleButton.autoresizingMask = NSViewMinXMargin;
  [self.topBar addSubview:self.radioToggleButton];

  NSButton *prefsBtn =
      [NSButton buttonWithTitle:@"Prefs" target:self action:@selector(onOpenPreferences:)];
  prefsBtn.frame = NSMakeRect(998, 8, 60, 28);
  prefsBtn.autoresizingMask = NSViewMinXMargin;
  [self.topBar addSubview:prefsBtn];

  NSButton *themeBtn = [NSButton buttonWithTitle:@"Theme" target:self action:@selector(onTheme:)];
  themeBtn.frame = NSMakeRect(1064, 8, 64, 28);
  themeBtn.autoresizingMask = NSViewMinXMargin;
  [self.topBar addSubview:themeBtn];

  // Progressive Radio live AVFoundation bar (hidden by default until user opens or plays Radio!)
  self.radioBarVisible = NO;
  self.radioBar = [[NSView alloc] initWithFrame:NSMakeRect(0, 654, 1140, 42)];
  self.radioBar.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
  self.radioBar.wantsLayer = YES;
  self.radioBar.hidden = YES;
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

  self.radioEqButton = [NSButton buttonWithTitle:@"EQ:flat" target:self action:@selector(onRadioCycleEQ:)];
  self.radioEqButton.frame = NSMakeRect(208, 7, 74, 28);
  [self.radioBar addSubview:self.radioEqButton];

  // Live 8-bar FFT audio spectrum meter inside the on-demand Radio bar.
  NSMutableArray<NSView *> *spec = [NSMutableArray arrayWithCapacity:8];
  for (NSInteger bi = 0; bi < 8; ++bi) {
    NSView *bar = [[NSView alloc] initWithFrame:NSMakeRect(288.0 + bi * 8.0, 9.0, 5.0, 6.0)];
    bar.wantsLayer = YES;
    bar.layer.cornerRadius = 2.0;
    [self.radioBar addSubview:bar];
    [spec addObject:bar];
  }
  self.spectrumBars = spec;

  self.radioTitleLabel = [NSTextField labelWithString:@"Progressive Radio"];
  self.radioTitleLabel.font = [NSFont systemFontOfSize:12.5];
  self.radioTitleLabel.frame = NSMakeRect(360, 11, 470, 20);
  self.radioTitleLabel.autoresizingMask = NSViewWidthSizable;
  [self.radioBar addSubview:self.radioTitleLabel];

  self.adblockButton = [NSButton buttonWithTitle:@"Shield:ON" target:self action:@selector(onToggleAdBlock:)];
  self.adblockButton.frame = NSMakeRect(840, 7, 80, 28);
  self.adblockButton.autoresizingMask = NSViewMinXMargin;
  [self.radioBar addSubview:self.adblockButton];

  NSButton *hubBtn = [NSButton buttonWithTitle:@"Inspector" target:self action:@selector(onWorkspaceHub:)];
  hubBtn.frame = NSMakeRect(926, 7, 82, 28);
  hubBtn.autoresizingMask = NSViewMinXMargin;
  [self.radioBar addSubview:hubBtn];

  NSButton *acctsBtn = [NSButton buttonWithTitle:@"Accts" target:self action:@selector(onAccounts:)];
  acctsBtn.frame = NSMakeRect(1014, 7, 56, 28);
  acctsBtn.autoresizingMask = NSViewMinXMargin;
  [self.radioBar addSubview:acctsBtn];

  NSButton *hideRadioBtn = [NSButton buttonWithTitle:@"Hide" target:self action:@selector(onToggleRadioBar:)];
  hideRadioBtn.frame = NSMakeRect(1076, 7, 52, 28);
  hideRadioBtn.autoresizingMask = NSViewMinXMargin;
  [self.radioBar addSubview:hideRadioBtn];

  // Draggable NSSplitView (Filter+Spaces+Sidebar | RoomHeader+Timeline | 4-Tab Agent Workbench)
  self.mainSplitView = [[NSSplitView alloc] initWithFrame:NSMakeRect(0, 78, 1140, 618)];
  self.mainSplitView.vertical = YES;
  self.mainSplitView.dividerStyle = NSSplitViewDividerStyleThin;
  self.mainSplitView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;

  // Sidebar container with Live Room Filter + Space Filter strip + 2-Line Room list (left pane)
  NSView *sidePane = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 260, 618)];
  self.roomFilterField = [[NSSearchField alloc] initWithFrame:NSMakeRect(8, 586, 244, 24)];
  self.roomFilterField.accessibilityLabel = @"Filter chats";
  self.roomFilterField.placeholderString = @"Filter chats, unread, agent...";
  self.roomFilterField.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
  self.roomFilterField.delegate = self;
  [sidePane addSubview:self.roomFilterField];

  self.spaceControl = [[NSSegmentedControl alloc] initWithFrame:NSMakeRect(8, 558, 244, 22)];
  self.spaceControl.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
  self.spaceControl.segmentStyle = NSSegmentStyleRounded;
  self.spaceControl.target = self;
  self.spaceControl.action = @selector(onSelectSpace:);
  [sidePane addSubview:self.spaceControl];

  NSScrollView *sideScroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, 260, 552)];
  sideScroll.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
  sideScroll.hasVerticalScroller = YES;
  self.roomTable = [[NSTableView alloc] initWithFrame:sideScroll.bounds];
  self.roomTable.accessibilityLabel = @"Chat list";
  NSTableColumn *col = [[NSTableColumn alloc] initWithIdentifier:@"room"];
  col.title = @"Chats & Coding Agents";
  col.width = 242;
  col.resizingMask = NSTableColumnAutoresizingMask;
  [self.roomTable addTableColumn:col];
  self.roomTable.dataSource = self;
  self.roomTable.delegate = self;
  self.roomTable.rowHeight = 54.0;
  sideScroll.documentView = self.roomTable;
  [sidePane addSubview:sideScroll];
  [self.mainSplitView addArrangedSubview:sidePane];

  // Center Chat Pane: Dedicated 48px Room Header + Optional Welcome Bar + Timeline + Jump Pill
  NSView *centerPane = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 878, 618)];
  centerPane.wantsLayer = YES;

  self.roomHeaderBar = [[NSView alloc] initWithFrame:NSMakeRect(0, 570, 878, 48)];
  self.roomHeaderBar.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
  self.roomHeaderBar.wantsLayer = YES;
  [centerPane addSubview:self.roomHeaderBar];

  self.roomHeaderAvatar = [[NSView alloc] initWithFrame:NSMakeRect(12, 8, 32, 32)];
  self.roomHeaderAvatar.wantsLayer = YES;
  self.roomHeaderAvatar.layer.cornerRadius = 16.0;
  self.roomHeaderAvatarLbl = [NSTextField labelWithString:@"PC"];
  self.roomHeaderAvatarLbl.font = [NSFont boldSystemFontOfSize:12.0];
  self.roomHeaderAvatarLbl.textColor = [NSColor whiteColor];
  self.roomHeaderAvatarLbl.alignment = NSTextAlignmentCenter;
  self.roomHeaderAvatarLbl.frame = NSMakeRect(0, 7, 32, 18);
  [self.roomHeaderAvatar addSubview:self.roomHeaderAvatarLbl];
  [self.roomHeaderBar addSubview:self.roomHeaderAvatar];

  self.roomHeaderTitle = [NSTextField labelWithString:@"Progressive Chat"];
  self.roomHeaderTitle.font = [NSFont systemFontOfSize:14.0 weight:NSFontWeightSemibold];
  self.roomHeaderTitle.lineBreakMode = NSLineBreakByTruncatingTail;
  self.roomHeaderTitle.frame = NSMakeRect(52, 24, 520, 19);
  self.roomHeaderTitle.autoresizingMask = NSViewWidthSizable;
  [self.roomHeaderBar addSubview:self.roomHeaderTitle];

  self.roomHeaderSub = [NSTextField labelWithString:@"End-to-End Encrypted"];
  self.roomHeaderSub.font = [NSFont systemFontOfSize:11.0];
  self.roomHeaderSub.lineBreakMode = NSLineBreakByTruncatingTail;
  self.roomHeaderSub.frame = NSMakeRect(52, 6, 520, 16);
  self.roomHeaderSub.autoresizingMask = NSViewWidthSizable;
  [self.roomHeaderBar addSubview:self.roomHeaderSub];

  NSButton *olderHdrBtn =
      [NSButton buttonWithTitle:@"Older" target:self action:@selector(onLoadOlderMessages:)];
  olderHdrBtn.frame = NSMakeRect(584, 11, 56, 26);
  olderHdrBtn.autoresizingMask = NSViewMinXMargin;
  [self.roomHeaderBar addSubview:olderHdrBtn];

  NSButton *findHdrBtn =
      [NSButton buttonWithTitle:@"Search" target:self action:@selector(onSearchGlobal:)];
  findHdrBtn.frame = NSMakeRect(646, 11, 62, 26);
  findHdrBtn.autoresizingMask = NSViewMinXMargin;
  [self.roomHeaderBar addSubview:findHdrBtn];

  NSButton *callHdrBtn =
      [NSButton buttonWithTitle:@"Call" target:self action:@selector(onOpenCallWindow:)];
  callHdrBtn.frame = NSMakeRect(714, 11, 48, 26);
  callHdrBtn.autoresizingMask = NSViewMinXMargin;
  [self.roomHeaderBar addSubview:callHdrBtn];

  NSButton *infoHdrBtn =
      [NSButton buttonWithTitle:@"Info" target:self action:@selector(onPinnedAndMembers:)];
  infoHdrBtn.frame = NSMakeRect(768, 11, 48, 26);
  infoHdrBtn.autoresizingMask = NSViewMinXMargin;
  [self.roomHeaderBar addSubview:infoHdrBtn];

  NSButton *splitHdrBtn =
      [NSButton buttonWithTitle:@"Split" target:self action:@selector(onToggleSideDrawer:)];
  splitHdrBtn.frame = NSMakeRect(822, 11, 48, 26);
  splitHdrBtn.autoresizingMask = NSViewMinXMargin;
  [self.roomHeaderBar addSubview:splitHdrBtn];

  // Zero-Friction Welcome Strip (visible only when offline & not dismissed).
  self.welcomeBanner = [[NSView alloc] initWithFrame:NSMakeRect(0, 536, 878, 34)];
  self.welcomeBanner.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
  self.welcomeBanner.wantsLayer = YES;
  NSTextField *wLbl = [NSTextField
      labelWithString:@"Ready! Connect Matrix/IRC/XMPP or bind a local code folder for Coding Agent."];
  wLbl.font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightMedium];
  wLbl.frame = NSMakeRect(12, 8, 520, 18);
  wLbl.autoresizingMask = NSViewWidthSizable;
  [self.welcomeBanner addSubview:wLbl];
  NSButton *wConnBtn =
      [NSButton buttonWithTitle:@"Connect Account" target:self action:@selector(onConnectWizard:)];
  wConnBtn.frame = NSMakeRect(544, 5, 118, 24);
  wConnBtn.autoresizingMask = NSViewMinXMargin;
  [self.welcomeBanner addSubview:wConnBtn];
  NSButton *wFolderBtn =
      [NSButton buttonWithTitle:@"Open Folder..." target:self action:@selector(onOpenWorkspaceFolder:)];
  wFolderBtn.frame = NSMakeRect(668, 5, 112, 24);
  wFolderBtn.autoresizingMask = NSViewMinXMargin;
  [self.welcomeBanner addSubview:wFolderBtn];
  NSButton *wHideBtn =
      [NSButton buttonWithTitle:@"Dismiss" target:self action:@selector(onDismissWelcome:)];
  wHideBtn.frame = NSMakeRect(786, 5, 76, 24);
  wHideBtn.autoresizingMask = NSViewMinXMargin;
  [self.welcomeBanner addSubview:wHideBtn];
  [centerPane addSubview:self.welcomeBanner];

  NSScrollView *tlScroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, 878, 536)];
  tlScroll.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
  tlScroll.hasVerticalScroller = YES;
  tlScroll.drawsBackground = YES;
  self.timelineTable = [[NSTableView alloc] initWithFrame:tlScroll.bounds];
  self.timelineTable.accessibilityLabel = @"Message timeline";
  NSTableColumn *tlCol = [[NSTableColumn alloc] initWithIdentifier:@"bubble"];
  tlCol.width = 850;
  tlCol.resizingMask = NSTableColumnAutoresizingMask;
  [self.timelineTable addTableColumn:tlCol];
  self.timelineTable.headerView = nil;
  self.timelineTable.selectionHighlightStyle = NSTableViewSelectionHighlightStyleNone;
  self.timelineTable.intercellSpacing = NSMakeSize(0.0, 4.0);
  self.timelineTable.dataSource = self;
  self.timelineTable.delegate = self;

  NSMenu *ctxMenu = [[NSMenu alloc] initWithTitle:@"Message Actions"];
  [ctxMenu addItemWithTitle:@"Retry Send" action:@selector(onCtxRetrySend:) keyEquivalent:@""];
  [ctxMenu addItemWithTitle:@"Discard Failed Send" action:@selector(onCtxDiscardSend:) keyEquivalent:@""];
  [ctxMenu addItemWithTitle:@"React +1" action:@selector(onCtxReact:) keyEquivalent:@""];
  [ctxMenu addItemWithTitle:@"Reply" action:@selector(onCtxReply:) keyEquivalent:@""];
  [ctxMenu addItemWithTitle:@"Edit Message" action:@selector(onCtxEdit:) keyEquivalent:@""];
  [ctxMenu addItemWithTitle:@"Open Thread" action:@selector(onCtxThread:) keyEquivalent:@""];
  [ctxMenu addItemWithTitle:@"Pin Event" action:@selector(onCtxPin:) keyEquivalent:@""];
  [ctxMenu addItemWithTitle:@"Copy Text" action:@selector(onCtxCopy:) keyEquivalent:@""];
  [ctxMenu addItemWithTitle:@"Copy Code Block" action:@selector(onCtxCopyCode:) keyEquivalent:@""];
  [ctxMenu addItemWithTitle:@"Toggle Agent Thinking" action:@selector(onCtxToggleThinking:) keyEquivalent:@""];
  [ctxMenu addItemWithTitle:@"Vote Poll Option 1" action:@selector(onCtxVoteOpt1:) keyEquivalent:@""];
  [ctxMenu addItemWithTitle:@"Vote Poll Option 2" action:@selector(onCtxVoteOpt2:) keyEquivalent:@""];
  [ctxMenu addItemWithTitle:@"View Event JSON" action:@selector(onCtxViewSource:) keyEquivalent:@""];
  [ctxMenu addItemWithTitle:@"Open Media Lightbox" action:@selector(onCtxLightbox:) keyEquivalent:@""];
  [ctxMenu addItem:[NSMenuItem separatorItem]];
  [ctxMenu addItemWithTitle:@"Redact Message" action:@selector(onCtxRedact:) keyEquivalent:@""];
  for (NSMenuItem *mi in ctxMenu.itemArray)
    mi.target = self;
  self.timelineTable.menu = ctxMenu;

  tlScroll.documentView = self.timelineTable;
  [centerPane addSubview:tlScroll];

  self.jumpLatestBtn =
      [NSButton buttonWithTitle:@"Jump to Latest" target:self action:@selector(onJumpToLatest:)];
  self.jumpLatestBtn.frame = NSMakeRect(746, 12, 118, 26);
  self.jumpLatestBtn.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;
  self.jumpLatestBtn.hidden = YES;
  [centerPane addSubview:self.jumpLatestBtn];

  [self.mainSplitView addArrangedSubview:centerPane];

  // M347: 4-Tab Coding Agent & Room Workbench Drawer (Files | Diff | Agent | Room -- Zero Raw JSON!)
  self.drawerPane = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 320, 618)];
  self.drawerPane.wantsLayer = YES;
  self.drawerTabControl =
      [NSSegmentedControl segmentedControlWithLabels:@[ @"Files", @"Diff", @"Agent", @"Room" ]
                                        trackingMode:NSSegmentSwitchTrackingSelectOne
                                              target:self
                                              action:@selector(onDrawerTabChanged:)];
  self.drawerTabControl.selectedSegment = 2;
  self.drawerTabControl.frame = NSMakeRect(8, 584, 304, 26);
  self.drawerTabControl.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
  [self.drawerPane addSubview:self.drawerTabControl];
  // M359: jump between agent patch bubbles from the Diff tab (Prev / Next).
  NSButton *prevDiffBtn = [NSButton buttonWithTitle:@"< Patch"
                                            target:self
                                            action:@selector(onPrevDiffPatch:)];
  prevDiffBtn.frame = NSMakeRect(8, 556, 92, 24);
  prevDiffBtn.bezelStyle = NSBezelStyleInline;
  prevDiffBtn.accessibilityLabel = @"Previous patch";
  [self.drawerPane addSubview:prevDiffBtn];

  NSButton *nextDiffBtn = [NSButton buttonWithTitle:@"Patch >"
                                            target:self
                                            action:@selector(onNextDiffPatch:)];
  nextDiffBtn.frame = NSMakeRect(106, 556, 92, 24);
  nextDiffBtn.bezelStyle = NSBezelStyleInline;
  nextDiffBtn.accessibilityLabel = @"Next patch";
  [self.drawerPane addSubview:nextDiffBtn];

  NSButton *promptBtn = [NSButton buttonWithTitle:@"Fix Bug"
                                          target:self
                                        action:@selector(onQuickPromptBar:)];
  promptBtn.frame = NSMakeRect(204, 556, 92, 24);
  promptBtn.bezelStyle = NSBezelStyleInline;
  promptBtn.accessibilityLabel = @"Insert fix-bug prompt";
  [self.drawerPane addSubview:promptBtn];

  // M362: graphical agent context-window meter in the Coding Agent drawer.
  self.ctxProgress = [[NSProgressIndicator alloc] initWithFrame:NSMakeRect(8, 528, 300, 12)];
  self.ctxProgress.style = NSProgressIndicatorStyleBar;
  self.ctxProgress.indeterminate = NO;
  self.ctxProgress.minValue = 0.0;
  self.ctxProgress.maxValue = 100.0;
  self.ctxProgress.hidden = YES;
  self.ctxProgress.accessibilityLabel = @"Agent context window used";
  [self.drawerPane addSubview:self.ctxProgress];

  NSButton *dFolderBtn =
      [NSButton buttonWithTitle:@"Folder..." target:self action:@selector(onOpenWorkspaceFolder:)];
  dFolderBtn.frame = NSMakeRect(8, 552, 76, 24);
  dFolderBtn.autoresizingMask = NSViewMinYMargin;
  [self.drawerPane addSubview:dFolderBtn];

  NSButton *dAppBtn =
      [NSButton buttonWithTitle:@"Approve" target:self action:@selector(onInspectorHitlApprove:)];
  dAppBtn.frame = NSMakeRect(90, 552, 74, 24);
  dAppBtn.autoresizingMask = NSViewMinYMargin;
  [self.drawerPane addSubview:dAppBtn];

  NSButton *dDenBtn =
      [NSButton buttonWithTitle:@"Deny" target:self action:@selector(onInspectorHitlDeny:)];
  dDenBtn.frame = NSMakeRect(170, 552, 58, 24);
  dDenBtn.autoresizingMask = NSViewMinYMargin;
  [self.drawerPane addSubview:dDenBtn];

  NSButton *dInspBtn =
      [NSButton buttonWithTitle:@"Full Hub" target:self action:@selector(onWorkspaceHub:)];
  dInspBtn.frame = NSMakeRect(234, 552, 78, 24);
  dInspBtn.autoresizingMask = NSViewMinXMargin | NSViewMinYMargin;
  [self.drawerPane addSubview:dInspBtn];

  self.drawerScroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, 320, 546)];
  self.drawerScroll.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
  self.drawerScroll.hasVerticalScroller = YES;
  self.drawerTextView = [[NSTextView alloc] initWithFrame:self.drawerScroll.bounds];
  self.drawerTextView.editable = NO;
  self.drawerTextView.font = [NSFont monospacedSystemFontOfSize:11.5 weight:NSFontWeightRegular];
  self.drawerTextView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
  self.drawerScroll.documentView = self.drawerTextView;
  [self.drawerPane addSubview:self.drawerScroll];
  self.drawerVisible = NO;
  [root addSubview:self.mainSplitView];
  [self.mainSplitView setPosition:260.0 ofDividerAtIndex:0];

  // M347: Live Interactive Autocomplete Chip Strip above Composer (`/`, `@`, `#`, `:`).
  self.autocompleteBar = [[NSView alloc] initWithFrame:NSMakeRect(0, 74, 1140, 26)];
  self.autocompleteBar.autoresizingMask = NSViewWidthSizable;
  self.autocompleteBar.wantsLayer = YES;
  self.autocompleteBar.hidden = YES;
  self.autocompleteChips = [NSMutableArray array];
  [root addSubview:self.autocompleteBar];

  // M291: Live Composer Reply/Edit Context, Staged-Files & Typing/Receipts Strip
  self.composerCtxBar = [[NSView alloc] initWithFrame:NSMakeRect(0, 46, 1140, 28)];
  self.composerCtxBar.autoresizingMask = NSViewWidthSizable;
  self.composerCtxBar.wantsLayer = YES;
  [root addSubview:self.composerCtxBar];

  self.composerThumbView = [[NSImageView alloc] initWithFrame:NSMakeRect(10, 2, 24, 24)];
  self.composerThumbView.imageScaling = NSImageScaleProportionallyUpOrDown;
  self.composerThumbView.hidden = YES;
  [self.composerCtxBar addSubview:self.composerThumbView];

  self.composerCtxLabel = [NSTextField labelWithString:@""];
  self.composerCtxLabel.font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightMedium];
  self.composerCtxLabel.frame = NSMakeRect(40, 5, 810, 18);
  self.composerCtxLabel.autoresizingMask = NSViewWidthSizable;
  [self.composerCtxBar addSubview:self.composerCtxLabel];

  self.removeStagedBtn = [NSButton buttonWithTitle:@"Remove" target:self action:@selector(onRemoveFirstStaged:)];
  self.removeStagedBtn.frame = NSMakeRect(860, 3, 74, 22);
  self.removeStagedBtn.autoresizingMask = NSViewMinXMargin;
  self.removeStagedBtn.hidden = YES;
  [self.composerCtxBar addSubview:self.removeStagedBtn];

  self.sendStagedBtn = [NSButton buttonWithTitle:@"Send Files" target:self action:@selector(onSendStagedFiles:)];
  self.sendStagedBtn.frame = NSMakeRect(940, 3, 96, 22);
  self.sendStagedBtn.autoresizingMask = NSViewMinXMargin;
  self.sendStagedBtn.hidden = YES;
  [self.composerCtxBar addSubview:self.sendStagedBtn];

  self.cancelCtxBtn = [NSButton buttonWithTitle:@"Cancel" target:self action:@selector(onCancelComposerCtx:)];
  self.cancelCtxBtn.frame = NSMakeRect(1044, 3, 82, 22);
  self.cancelCtxBtn.autoresizingMask = NSViewMinXMargin;
  self.cancelCtxBtn.hidden = YES;
  [self.composerCtxBar addSubview:self.cancelCtxBtn];

  // Voyage classic flat composer (bottom) with Attach, Voice Rec & Emoji Picker buttons
  NSButton *attachBtn = [NSButton buttonWithTitle:@"+" target:self action:@selector(onAttachStage:)];
  attachBtn.frame = NSMakeRect(14, 10, 32, 32);
  [root addSubview:attachBtn];

  self.voiceButton = [NSButton buttonWithTitle:@"Mic" target:self action:@selector(onVoiceRecord:)];
  self.voiceButton.frame = NSMakeRect(50, 10, 52, 32);
  [root addSubview:self.voiceButton];

  NSButton *emojiBtn = [NSButton buttonWithTitle:@":)" target:self action:@selector(onEmojiPicker:)];
  emojiBtn.frame = NSMakeRect(106, 10, 34, 32);
  emojiBtn.accessibilityLabel = @"Emoji reactions";
  [root addSubview:emojiBtn];

  // M372: MSC2545 sticker button next to the emoji picker.
  NSButton *stickerBtn = [NSButton buttonWithTitle:@"Stk" target:self action:@selector(onStickerPicker:)];
  stickerBtn.frame = NSMakeRect(142, 10, 42, 32);
  stickerBtn.accessibilityLabel = @"Stickers";
  [root addSubview:stickerBtn];

  // M360: two-line wrapping composer (long drafts stay readable, Shift+Enter adds a line).
  self.composerField = [[NSTextField alloc] initWithFrame:NSMakeRect(190, 6, 844, 52)];
  self.composerField.placeholderString = @"Message or /help (/login, /e2ee, /eq, /adblock, /provider, /tool, /radio)...";
  self.composerField.autoresizingMask = NSViewWidthSizable;
  self.composerField.delegate = self;
  NSTextFieldCell *composerCell = (NSTextFieldCell *)self.composerField.cell;
  composerCell.wraps = YES;
  composerCell.usesSingleLineMode = NO;
  composerCell.scrollable = NO;
  self.composerField.maximumNumberOfLines = 3;
  self.composerField.lineBreakMode = NSLineBreakByWordWrapping;
  self.composerField.font = [NSFont systemFontOfSize:12.5];
  self.composerField.accessibilityLabel = @"Message composer";
  [root addSubview:self.composerField];

  NSButton *sendBtn = [NSButton buttonWithTitle:@"Send" target:self action:@selector(onSend:)];
  sendBtn.accessibilityLabel = @"Send message";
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
  NSMenuItem *splitItem = [[NSMenuItem alloc] initWithTitle:@"Toggle Live Split Drawer"
                                                     action:@selector(onToggleSideDrawer:)
                                              keyEquivalent:@"D"];
  splitItem.target = self;
  [appMenu addItem:splitItem];
  NSMenuItem *eqItem = [[NSMenuItem alloc] initWithTitle:@"Cycle 5-Band EQ Preset"
                                                  action:@selector(onRadioCycleEQ:)
                                           keyEquivalent:@"E"];
  eqItem.target = self;
  [appMenu addItem:eqItem];
  NSMenuItem *pqItem = [[NSMenuItem alloc] initWithTitle:@"Run Post-Quantum Self-Test"
                                                  action:@selector(onPQSelfTest:)
                                           keyEquivalent:@"P"];
  pqItem.target = self;
  [appMenu addItem:pqItem];
  NSMenuItem *themeItem = [[NSMenuItem alloc] initWithTitle:@"Cycle Theme"
                                                     action:@selector(onTheme:)
                                              keyEquivalent:@"t"];
  themeItem.target = self;
  [appMenu addItem:themeItem];
  NSMenuItem *attachItem = [[NSMenuItem alloc] initWithTitle:@"Attachment Staging Tray..."
                                                      action:@selector(onAttachStage:)
                                               keyEquivalent:@"u"];
  attachItem.target = self;
  [appMenu addItem:attachItem];
  NSMenuItem *spacesItem = [[NSMenuItem alloc] initWithTitle:@"Spaces Tree & Call Simulcast..."
                                                      action:@selector(onSpacesAndCall:)
                                               keyEquivalent:@"g"];
  spacesItem.target = self;
  [appMenu addItem:spacesItem];
  NSMenuItem *connectItem =
      [[NSMenuItem alloc] initWithTitle:@"Connect Wizard (Matrix/IRC/XMPP/AI/Proxy)..."
                                 action:@selector(onConnectWizard:)
                          keyEquivalent:@"n"];
  connectItem.target = self;
  [appMenu addItem:connectItem];
  NSMenuItem *lbItem = [[NSMenuItem alloc] initWithTitle:@"Media Lightbox & Side-by-Side Diff..."
                                                  action:@selector(onMediaLightbox:)
                                           keyEquivalent:@"l"];
  lbItem.target = self;
  [appMenu addItem:lbItem];
  NSMenuItem *sotaItem =
      [[NSMenuItem alloc] initWithTitle:@"Matrix SOTA (Room Settings, RTC Call, Login)..."
                                 action:@selector(onMatrixSotaSheet:)
                          keyEquivalent:@"m"];
  sotaItem.target = self;
  [appMenu addItem:sotaItem];
  NSMenuItem *findItem = [[NSMenuItem alloc] initWithTitle:@"Search Messages & Jump..."
                                                    action:@selector(onSearchGlobal:)
                                             keyEquivalent:@"f"];
  findItem.target = self;
  [appMenu addItem:findItem];
  NSMenuItem *pinMemItem = [[NSMenuItem alloc] initWithTitle:@"Pinned Messages & Room Members..."
                                                      action:@selector(onPinnedAndMembers:)
                                               keyEquivalent:@"i"];
  pinMemItem.target = self;
  [appMenu addItem:pinMemItem];
  NSMenuItem *jumpItem = [[NSMenuItem alloc] initWithTitle:@"Jump to Latest & Mark Read"
                                                    action:@selector(onJumpToLatest:)
                                             keyEquivalent:@"j"];
  jumpItem.target = self;
  [appMenu addItem:jumpItem];
  NSMenuItem *callWinItem = [[NSMenuItem alloc] initWithTitle:@"MatrixRTC Live Call Window..."
                                                       action:@selector(onOpenCallWindow:)
                                                keyEquivalent:@"C"];
  callWinItem.target = self;
  [appMenu addItem:callWinItem];
  NSMenuItem *prefsItem = [[NSMenuItem alloc] initWithTitle:@"Preferences & Privacy..."
                                                     action:@selector(onOpenPreferences:)
                                              keyEquivalent:@","];
  prefsItem.target = self;
  [appMenu addItem:prefsItem];
  NSMenuItem *pasteImgItem = [[NSMenuItem alloc] initWithTitle:@"Paste Clipboard Image (E2EE)"
                                                        action:@selector(onPasteClipboardImage:)
                                                 keyEquivalent:@"V"];
  pasteImgItem.target = self;
  [appMenu addItem:pasteImgItem];
  NSMenuItem *olderItem = [[NSMenuItem alloc] initWithTitle:@"Load Older Messages"
                                                     action:@selector(onLoadOlderMessages:)
                                              keyEquivalent:@"O"];
  olderItem.target = self;
  [appMenu addItem:olderItem];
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
  const char *droppedRaw = pchat_ios_dropped_files_json();
  NSData *droppedData =
      droppedRaw ? [NSData dataWithBytes:droppedRaw length:strlen(droppedRaw)] : nil;
  NSDictionary *droppedDoc =
      droppedData ? [NSJSONSerialization JSONObjectWithData:droppedData options:0 error:nil] : nil;
  NSString *dropSum = [droppedDoc isKindOfClass:[NSDictionary class]] ? droppedDoc[@"summary"] : nil;
  if ([dropSum isKindOfClass:[NSString class]] && dropSum.length > 0)
    st = [st stringByAppendingFormat:@" | %@", dropSum];
  const char *syncPill = pchat_ios_sync_pill_label();
  if (syncPill && syncPill[0] != '\0')
    st = [st stringByAppendingFormat:@" | %s", syncPill];
  self.statusLabel.stringValue = st;
  self.statusLabel.textColor = pchat_mac_color(pal.text_secondary);

  // M283: Sync native macOS Dock unread badge from OS notification queue.
  const char *notifRaw = pchat_ios_pending_notifications_json();
  NSData *notifData = notifRaw ? [NSData dataWithBytes:notifRaw length:strlen(notifRaw)] : nil;
  NSDictionary *notifDoc =
      notifData ? [NSJSONSerialization JSONObjectWithData:notifData options:0 error:nil] : nil;
  NSInteger unreadNotifs =
      [notifDoc isKindOfClass:[NSDictionary class]] ? [notifDoc[@"unread_count"] integerValue] : 0;
  [NSApp dockTile].badgeLabel =
      (unreadNotifs > 0) ? [NSString stringWithFormat:@"%ld", (long)unreadNotifs] : nil;

  // M370: when the app is not focused, new messages bounce the dock icon and ping
  // (DND from preferences is respected) so nothing is silently missed.
  if (unreadNotifs > self.lastUnreadNotifs && unreadNotifs > 0) {
    BOOL dnd = NO;
    const char *prefsRaw = pchat_ios_preferences_json();
    NSData *prefsData = prefsRaw ? [NSData dataWithBytes:prefsRaw length:strlen(prefsRaw)] : nil;
    NSDictionary *prefsDoc =
        prefsData ? [NSJSONSerialization JSONObjectWithData:prefsData options:0 error:nil] : nil;
    if ([prefsDoc isKindOfClass:[NSDictionary class]])
      dnd = [prefsDoc[@"dnd"] boolValue];
    if (!dnd && ![NSApp isActive]) {
      [NSApp requestUserAttention:NSInformationalRequest];
      (void)[[NSSound soundNamed:@"Ping"] play];
      // Native Notification Center banner for each unread room, tapping focuses it.
      NSArray *items = [notifDoc isKindOfClass:[NSDictionary class]] &&
                               [notifDoc[@"items"] isKindOfClass:[NSArray class]]
                           ? notifDoc[@"items"]
                           : @[];
      for (NSDictionary *it in items) {
        if (![it isKindOfClass:[NSDictionary class]])
          continue;
        NSString *title = [it[@"title"] isKindOfClass:[NSString class]] ? it[@"title"] : @"New Message";
        NSString *body = [it[@"body"] isKindOfClass:[NSString class]] ? it[@"body"] : @"";
        NSString *rid = [it[@"room_id"] isKindOfClass:[NSString class]] ? it[@"room_id"] : @"";
        UNMutableNotificationContent *content = [[UNMutableNotificationContent alloc] init];
        content.title = title;
        content.body = body;
        content.userInfo = @{ @"room_id" : rid };
        UNTimeIntervalNotificationTrigger *trig =
            [UNTimeIntervalNotificationTrigger triggerWithTimeInterval:0.2 repeats:NO];
        UNNotificationRequest *req =
            [UNNotificationRequest requestWithIdentifier:[NSString stringWithFormat:@"pchat-%@", rid]
                                                 content:content
                                                 trigger:trig];
        [[UNUserNotificationCenter currentNotificationCenter] addNotificationRequest:req
                                                               withCompletionHandler:nil];
      }
    }
  }
  self.lastUnreadNotifs = unreadNotifs;

  // M367: keep a per-room draft so switching chats never loses what you typed.
  {
    const char *ridRaw = pchat_ios_active_room_id();
    NSString *ridNow = ridRaw ? [NSString stringWithUTF8String:ridRaw] : @"";
    if (![ridNow isEqualToString:self.draftRoomId ?: @""]) {
      if ((self.draftRoomId ?: @"").length > 0)
        pchat_ios_store_draft(self.draftRoomId.UTF8String,
                             (self.composerField.stringValue ?: @"").UTF8String);
      const char *saved = pchat_ios_draft_for_room(ridNow.UTF8String);
      self.composerField.stringValue = (saved && *saved) ? [NSString stringWithUTF8String:saved] : @"";
      self.draftRoomId = ridNow;
    }
  }

  // Sync Clean / Pro / Agent UI mode, on-demand Radio bar & Split geometry.
  const char *uim = pchat_ios_ui_mode();
  BOOL isClean = (!uim || strcmp(uim, "clean") == 0);
  BOOL isAgent = (uim && strcmp(uim, "agent") == 0);
  self.uiModeControl.selectedSegment = isClean ? 0 : (isAgent ? 2 : 1);
  self.agentModeButton.hidden = isClean;
  self.workbenchBtn.hidden = isClean;
  self.spaceControl.hidden = isClean;

  // M358: keep the Agent-mode prompt chips populated for an empty draft.
  if (self.autocompleteBar) {
    const BOOL emptyDraft = (self.composerField.stringValue.length == 0);
    if (isAgent && emptyDraft) {
      if (self.autocompleteChips.count == 0)
        [self refreshAutocompleteBar];
    } else if (!isAgent) {
      self.autocompleteBar.hidden = YES;
    }
  }

  BOOL showRadio = self.radioBarVisible || (pchat_ios_radio_is_playing() != 0);
  self.radioBar.hidden = !showRadio;
  CGFloat rootW = self.window.contentView.bounds.size.width;
  CGFloat rootH = self.window.contentView.bounds.size.height;
  CGFloat topUsed = 44.0 + (showRadio ? 42.0 : 0.0);
  CGFloat acH = self.autocompleteBar.hidden ? 0.0 : 26.0;
  CGFloat botUsed = 86.0 + acH;
  self.mainSplitView.frame = NSMakeRect(0, botUsed, rootW, MAX(120.0, rootH - topUsed - botUsed));

  // Sync Dedicated 48px Room Header & Zero-Friction Welcome Bar.
  self.roomHeaderBar.layer.backgroundColor = pchat_mac_color(pal.toolbar).CGColor;
  const char *hdrRaw = pchat_ios_active_room_header_json();
  NSData *hdrData = hdrRaw ? [NSData dataWithBytes:hdrRaw length:strlen(hdrRaw)] : nil;
  NSDictionary *hdrDoc =
      hdrData ? [NSJSONSerialization JSONObjectWithData:hdrData options:0 error:nil] : @{};
  if ([hdrDoc isKindOfClass:[NSDictionary class]]) {
    uint32_t hav = (uint32_t)[hdrDoc[@"avatar_argb"] unsignedLongLongValue];
    if (hav == 0) hav = pal.accent;
    self.roomHeaderAvatar.layer.backgroundColor = pchat_mac_color(hav).CGColor;
    self.roomHeaderAvatarLbl.stringValue =
        [hdrDoc[@"avatar_initials"] isKindOfClass:[NSString class]] ? hdrDoc[@"avatar_initials"] : @"PC";
    self.roomHeaderTitle.stringValue =
        [hdrDoc[@"title"] isKindOfClass:[NSString class]] ? hdrDoc[@"title"] : @"Progressive Chat";
    self.roomHeaderTitle.textColor = pchat_mac_color(pal.text_primary);
    self.roomHeaderSub.stringValue =
        [hdrDoc[@"subtitle"] isKindOfClass:[NSString class]] ? hdrDoc[@"subtitle"] : @"";
    {
      const char *pres = pchat_ios_presence_badge();
      if (pres && *pres)
        self.roomHeaderSub.stringValue =
            [NSString stringWithFormat:@"%@  |  %s", self.roomHeaderSub.stringValue, pres];
    }
    BOOL isVer = [hdrDoc[@"e2ee_state"] isKindOfClass:[NSString class]] &&
                 [hdrDoc[@"e2ee_state"] isEqualToString:@"verified"];
    self.roomHeaderSub.textColor = isVer ? pchat_mac_color(pal.thought_green) : pchat_mac_color(pal.text_secondary);
    BOOL needWelcome = [hdrDoc[@"welcome_needed"] boolValue] && !self.welcomeDismissed;
    self.welcomeBanner.hidden = !needWelcome;
    self.welcomeBanner.layer.backgroundColor =
        [pchat_mac_color(pal.accent) colorWithAlphaComponent:0.14].CGColor;
    NSScrollView *tlSc = self.timelineTable.enclosingScrollView;
    if (tlSc && tlSc.superview) {
      CGFloat cpW = tlSc.superview.bounds.size.width;
      CGFloat cpH = tlSc.superview.bounds.size.height;
      CGFloat tlTop = 48.0 + (needWelcome ? 34.0 : 0.0);
      tlSc.frame = NSMakeRect(0, 0, cpW, MAX(80.0, cpH - tlTop));
    }
  }

  // Smart non-jumping auto-scroll: never yanks user down while reading older history!
  NSScrollView *tlScroll = self.timelineTable.enclosingScrollView;
  BOOL wasNearBottom = YES;
  if (tlScroll) {
    NSRect vis = tlScroll.documentVisibleRect;
    CGFloat docH = self.timelineTable.bounds.size.height;
    wasNearBottom = (docH <= vis.size.height + 44.0) || (NSMaxY(vis) >= docH - 64.0);
  }
  self.timelineTable.backgroundColor = pchat_mac_color(pal.canvas);
  [self.timelineTable reloadData];
  NSInteger bCount = (NSInteger)pchat_ios_bubble_count();
  if (bCount > 0 && (self.forceScrollBottom || (wasNearBottom && bCount != self.lastBubbleCount))) {
    [self.timelineTable scrollRowToVisible:bCount - 1];
    wasNearBottom = YES;
  }
  self.forceScrollBottom = NO;
  self.lastBubbleCount = bCount;
  self.jumpLatestBtn.hidden = (wasNearBottom || bCount == 0);

  // M291: Sync Space Filter strip, Composer Reply/Edit Context & Typing/Receipts Strip.
  size_t spCount = pchat_ios_space_count();
  NSInteger segN = (NSInteger)MIN((size_t)4, spCount);
  if (segN > 0 && self.spaceControl.segmentCount != segN) {
    self.spaceControl.segmentCount = segN;
    self.spaceControl.selectedSegment = 0;
  }
  for (NSInteger si = 0; si < segN; ++si) {
    const char *sl = pchat_ios_space_label((size_t)si);
    NSString *sStr = sl ? [NSString stringWithUTF8String:sl] : @"All";
    if (sStr.length > 10)
      sStr = [sStr substringToIndex:10];
    [self.spaceControl setLabel:sStr forSegment:si];
  }

  self.composerCtxBar.layer.backgroundColor = pchat_mac_color(pal.toolbar).CGColor;
  const char *ctxRaw = pchat_ios_composer_context_json();
  NSData *ctxData = ctxRaw ? [NSData dataWithBytes:ctxRaw length:strlen(ctxRaw)] : nil;
  NSDictionary *ctxDoc =
      ctxData ? [NSJSONSerialization JSONObjectWithData:ctxData options:0 error:nil] : nil;
  BOOL ctxActive = [ctxDoc isKindOfClass:[NSDictionary class]] && [ctxDoc[@"active"] boolValue];
  NSString *ctxBanner = [ctxDoc isKindOfClass:[NSDictionary class]] ? ctxDoc[@"banner"] : nil;
  BOOL hasDrop = ([dropSum isKindOfClass:[NSString class]] && dropSum.length > 0);
  if (ctxActive && [ctxBanner isKindOfClass:[NSString class]] && ctxBanner.length > 0) {
    self.composerCtxLabel.stringValue = ctxBanner;
    self.composerCtxLabel.textColor = pchat_mac_color(pal.accent);
    self.cancelCtxBtn.hidden = NO;
    self.sendStagedBtn.hidden = !hasDrop;
  } else if (hasDrop) {
    NSString *badgeTxt = dropSum;
    const char *prevRaw = pchat_ios_attachment_preview_strip_json();
    NSData *pd = prevRaw ? [NSData dataWithBytes:prevRaw length:strlen(prevRaw)] : nil;
    id pobj = pd ? [NSJSONSerialization JSONObjectWithData:pd options:0 error:nil] : nil;
    NSArray *cards =
        [pobj isKindOfClass:[NSDictionary class]] && [pobj[@"cards"] isKindOfClass:[NSArray class]]
            ? pobj[@"cards"]
            : @[];
    NSImage *thumb = nil;
    if (cards.count > 0 && [cards[0] isKindOfClass:[NSDictionary class]]) {
      NSDictionary *c0 = cards[0];
      NSString *b64 = [c0[@"thumb_b64"] isKindOfClass:[NSString class]] ? c0[@"thumb_b64"] : @"";
      NSString *bdg = [c0[@"badge"] isKindOfClass:[NSString class]] ? c0[@"badge"] : @"E2EE";
      badgeTxt = [NSString stringWithFormat:@"%@  [%@]", dropSum, bdg];
      if (b64.length > 0) {
        NSData *td =
            [[NSData alloc] initWithBase64EncodedString:b64
                                                options:NSDataBase64DecodingIgnoreUnknownCharacters];
        if (td)
          thumb = [[NSImage alloc] initWithData:td];
      }
    }
    self.composerThumbView.image = thumb;
    self.composerThumbView.hidden = (thumb == nil);
    self.composerCtxLabel.stringValue = badgeTxt;
    self.composerCtxLabel.textColor = pchat_mac_color(pal.thought_green);
    self.removeStagedBtn.hidden = NO;
    self.cancelCtxBtn.hidden = NO;
    self.sendStagedBtn.hidden = NO;
  } else {
    const char *tb = pchat_ios_typing_receipts_bar();
    self.composerThumbView.hidden = YES;
    self.removeStagedBtn.hidden = YES;
    self.composerCtxLabel.stringValue = tb ? [NSString stringWithUTF8String:tb] : @"";
    self.composerCtxLabel.textColor = pchat_mac_color(pal.text_secondary);
    self.cancelCtxBtn.hidden = YES;
    self.sendStagedBtn.hidden = YES;
  }

  NSString *station = [NSString stringWithUTF8String:pchat_ios_radio_station_name()];
  NSString *nowPlaying = [NSString stringWithUTF8String:pchat_ios_radio_now_playing()];
  const char *eqName = pchat_ios_eq_preset_name();
  const char *kmName = pchat_ios_keymap_label();
  const char *abSummary = pchat_ios_adblock_summary();
  self.radioTitleLabel.stringValue =
      [NSString stringWithFormat:@"%@  |  %@ (%d%%)", station, nowPlaying,
                                 pchat_ios_radio_volume_pct()];
  self.radioTitleLabel.textColor = pchat_mac_color(pal.accent);
  self.radioPlayButton.title = pchat_ios_radio_is_playing() ? @"Stop" : @"Play";
  self.radioEqButton.title = [NSString stringWithFormat:@"EQ:%s", eqName ? eqName : "flat"];
  const char *amode = pchat_ios_agent_mode();
  self.agentModeButton.title = [NSString stringWithUTF8String:(amode && *amode) ? amode : "build"];
  self.adblockButton.title =
      (abSummary && strstr(abSummary, "AdBlock ON") != NULL) ? @"Shield:ON" : @"Shield:OFF";

  // Update live 8-bar FFT audio spectrum meter.
  const char *specRaw = pchat_ios_spectrum_16_json();
  NSData *specData = specRaw ? [NSData dataWithBytes:specRaw length:strlen(specRaw)] : nil;
  NSDictionary *specDoc =
      specData ? [NSJSONSerialization JSONObjectWithData:specData options:0 error:nil] : nil;
  NSArray *bars = [specDoc isKindOfClass:[NSDictionary class]] ? specDoc[@"bars"] : nil;
  CGColorRef cAccent = pchat_mac_color(pal.accent).CGColor;
  CGColorRef cGreen = pchat_mac_color(pal.thought_green).CGColor;
  for (NSUInteger bi = 0; bi < self.spectrumBars.count; ++bi) {
    NSView *bv = self.spectrumBars[bi];
    double lvl = (bi * 2 < bars.count) ? [bars[bi * 2] doubleValue] : 0.1;
    CGFloat bh = (CGFloat)(lvl * 24.0);
    if (bh < 3.0) bh = 3.0;
    if (bh > 24.0) bh = 24.0;
    bv.frame = NSMakeRect(288.0 + bi * 8.0, 9.0, 5.0, bh);
    bv.layer.backgroundColor = (lvl > 0.55) ? cAccent : cGreen;
  }

  if (self.drawerVisible && self.drawerTextView) {
    const char *cmRaw = pchat_ios_context_meter_json();
    NSData *cmData = cmRaw ? [NSData dataWithBytes:cmRaw length:strlen(cmRaw)] : nil;
    NSDictionary *cmDoc =
        cmData ? [NSJSONSerialization JSONObjectWithData:cmData options:0 error:nil] : nil;
    const BOOL cmAvail =
        [cmDoc isKindOfClass:[NSDictionary class]] && [cmDoc[@"available"] boolValue];
    if (self.ctxProgress) {
      self.ctxProgress.hidden = !cmAvail;
      if (cmAvail)
        self.ctxProgress.doubleValue = (double)[cmDoc[@"pct"] integerValue];
    }
    self.drawerPane.layer.backgroundColor = pchat_mac_color(pal.sidebar).CGColor;
    self.drawerTextView.backgroundColor = pchat_mac_color(pal.sidebar);
    self.drawerTextView.textColor = pchat_mac_color(pal.text_primary);
    static const char *const kTabs[4] = {"files", "diff", "agent", "room"};
    NSInteger ti = self.drawerTabControl ? self.drawerTabControl.selectedSegment : 2;
    if (ti < 0 || ti > 3) ti = 2;
    const char *wb = pchat_ios_agent_workbench_text(kTabs[ti]);
    self.drawerTextView.string = (wb && *wb) ? [NSString stringWithUTF8String:wb] : @"";
  }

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
  (void)pchat_ios_enqueue_async_sync();
  if (pchat_ios_poll_worker() || pchat_ios_radio_is_playing())
    [self refreshUI];
}

- (void)onSend:(id)sender {
  (void)sender;
  NSString *text = self.composerField.stringValue;
  if (text.length == 0)
    return;
  pchat_ios_submit_input(text.UTF8String);
  self.composerField.stringValue = @"";
  {
    const char *rid = pchat_ios_active_room_id();
    if (rid && *rid)
      pchat_ios_store_draft(rid, "");
  }
  self.autocompleteBar.hidden = YES;
  self.forceScrollBottom = YES;
  [self refreshUI];
}

- (void)onUiModeChanged:(id)sender {
  (void)sender;
  static const char *const kModes[3] = {"clean", "pro", "agent"};
  NSInteger idx = self.uiModeControl.selectedSegment;
  if (idx < 0 || idx > 2) idx = 0;
  (void)pchat_ios_set_ui_mode(kModes[idx]);
  if (idx == 2 && !self.drawerVisible) {
    [self onToggleSideDrawer:nil];
    return;
  }
  if (idx == 0 && self.drawerVisible) {
    [self onToggleSideDrawer:nil];
    return;
  }
  [self refreshUI];
}

- (void)onToggleRadioBar:(id)sender {
  (void)sender;
  self.radioBarVisible = !self.radioBarVisible;
  [self refreshUI];
}

- (void)jumpToPatchBubble:(int)direction {
  const int idx = pchat_ios_diff_nav(direction);
  if (idx < 0)
    return;
  if (self.drawerTabControl)
    self.drawerTabControl.selectedSegment = 1;
  NSInteger rows = (NSInteger)pchat_ios_bubble_count();
  if ((NSInteger)idx < rows) {
    [self.timelineTable scrollRowToVisible:(NSInteger)idx];
    [self.timelineTable selectRowIndexes:[NSIndexSet indexSetWithIndex:(NSUInteger)idx]
                    byExtendingSelection:NO];
  }
  [self refreshUI];
}

- (void)onPrevDiffPatch:(id)sender {
  (void)sender;
  [self jumpToPatchBubble:-1];
}

- (void)onNextDiffPatch:(id)sender {
  (void)sender;
  [self jumpToPatchBubble:1];
}

- (void)onQuickPromptBar:(id)sender {
  (void)sender;
  const char *raw = pchat_ios_quick_prompts_json();
  NSData *d = raw ? [NSData dataWithBytes:raw length:strlen(raw)] : nil;
  NSDictionary *doc = d ? [NSJSONSerialization JSONObjectWithData:d options:0 error:nil] : nil;
  NSArray *items = [doc isKindOfClass:[NSDictionary class]] && [doc[@"items"] isKindOfClass:[NSArray class]]
                       ? doc[@"items"]
                       : @[];
  if (items.count > 0 && [items[0] isKindOfClass:[NSDictionary class]]) {
    NSString *txt = items[0][@"text"];
    if ([txt isKindOfClass:[NSString class]])
      self.composerField.stringValue = txt;
  }
  [self refreshUI];
}

- (void)onDrawerTabChanged:(id)sender {
  (void)sender;
  [self refreshUI];
}

- (void)onDismissWelcome:(id)sender {
  (void)sender;
  self.welcomeDismissed = YES;
  [self refreshUI];
}

- (void)onOpenWorkspaceFolder:(id)sender {
  (void)sender;
  NSOpenPanel *panel = [NSOpenPanel openPanel];
  panel.canChooseFiles = NO;
  panel.canChooseDirectories = YES;
  panel.allowsMultipleSelection = NO;
  panel.prompt = @"Bind Workspace";
  if ([panel runModal] == NSModalResponseOK && panel.URL.path.length > 0) {
    (void)pchat_ios_set_workspace_root(panel.URL.path.UTF8String);
    self.welcomeDismissed = YES;
    [self refreshUI];
  }
}

- (void)onQuickPromptChip:(NSButton *)sender {
  NSString *txt = sender.identifier ?: @"";
  if (txt.length == 0)
    return;
  self.composerField.stringValue = txt;
  self.autocompleteBar.hidden = YES;
  [self refreshUI];
}

- (void)onAutocompleteChipClicked:(NSButton *)sender {
  NSString *ins = sender.identifier ?: @"";
  if (ins.length == 0)
    return;
  NSString *cur = self.composerField.stringValue ?: @"";
  NSRange ws = [cur rangeOfCharacterFromSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]
                                    options:NSBackwardsSearch];
  NSUInteger tokenStart = (ws.location == NSNotFound) ? 0 : (ws.location + ws.length);
  NSString *prefix = [cur substringToIndex:tokenStart];
  self.composerField.stringValue = [NSString stringWithFormat:@"%@%@ ", prefix, ins];
  self.autocompleteBar.hidden = YES;
  [self refreshUI];
}

- (void)refreshAutocompleteBar {
  for (NSButton *b in self.autocompleteChips)
    [b removeFromSuperview];
  [self.autocompleteChips removeAllObjects];
  NSString *cur = self.composerField.stringValue ?: @"";
  if (cur.length == 0) {
    // M358: Agent mode empty composer -> one-tap coding prompts and @file chips.
    const char *uimNow = pchat_ios_ui_mode();
    const BOOL agentMode = (uimNow && strcmp(uimNow, "agent") == 0);
    if (!agentMode) {
      self.autocompleteBar.hidden = YES;
      return;
    }
    pchat_ios_palette pal = pchat_ios_current_palette();
    self.autocompleteBar.layer.backgroundColor = pchat_mac_color(pal.sidebar).CGColor;
    const CGFloat maxX = MAX(260.0, self.window.contentView.bounds.size.width - 20.0);
    CGFloat ax = 10.0;
    const char *promptRaw = pchat_ios_quick_prompts_json();
    NSData *pdata =
        promptRaw ? [NSData dataWithBytes:promptRaw length:strlen(promptRaw)] : nil;
    NSDictionary *pdoc =
        pdata ? [NSJSONSerialization JSONObjectWithData:pdata options:0 error:nil] : nil;
    NSArray *prompts =
        [pdoc isKindOfClass:[NSDictionary class]] && [pdoc[@"items"] isKindOfClass:[NSArray class]]
            ? pdoc[@"items"]
            : @[];
    for (NSDictionary *it in prompts) {
      if (![it isKindOfClass:[NSDictionary class]])
        continue;
      NSString *lbl = [it[@"label"] isKindOfClass:[NSString class]] ? it[@"label"] : @"";
      NSString *txt = [it[@"text"] isKindOfClass:[NSString class]] ? it[@"text"] : @"";
      if (lbl.length == 0 || txt.length == 0)
        continue;
      CGFloat cw = MIN(148.0, MAX(58.0, (CGFloat)lbl.length * 7.5 + 18.0));
      if (ax + cw > maxX)
        break;
      NSButton *chip = [NSButton buttonWithTitle:lbl
                                         target:self
                                         action:@selector(onQuickPromptChip:)];
      chip.identifier = txt;
      chip.bezelStyle = NSBezelStyleInline;
      chip.frame = NSMakeRect(ax, 3.0, cw, 20.0);
      [self.autocompleteBar addSubview:chip];
      [self.autocompleteChips addObject:chip];
      ax += cw + 6.0;
    }
    const char *filesRaw = pchat_ios_workspace_quick_files_json();
    NSData *fdata = filesRaw ? [NSData dataWithBytes:filesRaw length:strlen(filesRaw)] : nil;
    NSDictionary *fdoc =
        fdata ? [NSJSONSerialization JSONObjectWithData:fdata options:0 error:nil] : nil;
    NSArray *files =
        [fdoc isKindOfClass:[NSDictionary class]] && [fdoc[@"items"] isKindOfClass:[NSArray class]]
            ? fdoc[@"items"]
            : @[];
    for (id f in files) {
      if (![f isKindOfClass:[NSString class]])
        continue;
      NSString *rel = (NSString *)f;
      NSString *lbl = [@"@" stringByAppendingString:rel.lastPathComponent];
      CGFloat cw = MIN(148.0, MAX(58.0, (CGFloat)lbl.length * 7.5 + 18.0));
      if (ax + cw > maxX)
        break;
      NSButton *chip = [NSButton buttonWithTitle:lbl
                                         target:self
                                         action:@selector(onAutocompleteChipClicked:)];
      chip.identifier = [NSString stringWithFormat:@"@%@ ", rel];
      chip.bezelStyle = NSBezelStyleInline;
      chip.frame = NSMakeRect(ax, 3.0, cw, 20.0);
      [self.autocompleteBar addSubview:chip];
      [self.autocompleteChips addObject:chip];
      ax += cw + 6.0;
    }
    self.autocompleteBar.hidden = (self.autocompleteChips.count == 0);
    return;
  }
  const char *raw = pchat_ios_autocomplete_json(cur.UTF8String);
  NSData *d = raw ? [NSData dataWithBytes:raw length:strlen(raw)] : nil;
  NSDictionary *doc = d ? [NSJSONSerialization JSONObjectWithData:d options:0 error:nil] : nil;
  NSArray *items = [doc isKindOfClass:[NSDictionary class]] ? doc[@"items"] : nil;
  if (![items isKindOfClass:[NSArray class]] || items.count == 0) {
    self.autocompleteBar.hidden = YES;
    return;
  }
  pchat_ios_palette pal = pchat_ios_current_palette();
  self.autocompleteBar.layer.backgroundColor = pchat_mac_color(pal.sidebar).CGColor;
  CGFloat x = 10.0;
  NSUInteger lim = MIN((NSUInteger)6, items.count);
  for (NSUInteger i = 0; i < lim; ++i) {
    NSDictionary *it = items[i];
    if (![it isKindOfClass:[NSDictionary class]])
      continue;
    NSString *lbl = [it[@"label"] isKindOfClass:[NSString class]] ? it[@"label"] : it[@"insert"];
    NSString *ins = [it[@"insert"] isKindOfClass:[NSString class]] ? it[@"insert"] : lbl;
    if (lbl.length == 0)
      continue;
    NSButton *chip = [NSButton buttonWithTitle:lbl
                                        target:self
                                        action:@selector(onAutocompleteChipClicked:)];
    chip.identifier = ins;
    chip.bezelStyle = NSBezelStyleInline;
    CGFloat cw = MIN(170.0, MAX(64.0, (CGFloat)lbl.length * 7.5 + 18.0));
    chip.frame = NSMakeRect(x, 3.0, cw, 20.0);
    [self.autocompleteBar addSubview:chip];
    [self.autocompleteChips addObject:chip];
    x += cw + 6.0;
  }
  self.autocompleteBar.hidden = (self.autocompleteChips.count == 0);
}

- (BOOL)control:(NSControl *)control textView:(NSTextView *)textView doCommandBySelector:(SEL)sel {
  (void)control;
  (void)textView;
  if (sel == @selector(insertNewline:)) {
    NSEvent *ev = [NSApp currentEvent];
    if (ev && (ev.modifierFlags & NSEventModifierFlagShift) != 0) {
      [textView insertNewlineIgnoringFieldEditor:nil];
      return YES;
    }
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

- (void)controlTextDidChange:(NSNotification *)obj {
  if (obj.object == self.roomFilterField) {
    pchat_ios_set_sidebar_filter((self.roomFilterField.stringValue ?: @"").UTF8String);
    [self refreshUI];
    return;
  }
  if (obj.object == self.paletteField) {
    [self reloadPaletteHits];
    return;
  }
  if (obj.object == self.searchField) {
    [self reloadSearchHits];
    return;
  }
  if (obj.object != self.composerField)
    return;
  {
    const char *rid = pchat_ios_active_room_id();
    if (rid && *rid)
      pchat_ios_store_draft(rid, (self.composerField.stringValue ?: @"").UTF8String);
  }
  [self refreshAutocompleteBar];
  static NSTimeInterval sLastTypingAt = 0;
  NSTimeInterval now = [NSDate date].timeIntervalSince1970;
  if (self.composerField.stringValue.length > 0 && (now - sLastTypingAt) > 4.0) {
    sLastTypingAt = now;
    (void)pchat_ios_send_typing(1);
  }
}

- (void)onPasteClipboardImage:(id)sender {
  (void)sender;
  NSPasteboard *pb = [NSPasteboard generalPasteboard];
  NSData *pngData = [pb dataForType:NSPasteboardTypePNG];
  if (!pngData) {
    NSData *tiffData = [pb dataForType:NSPasteboardTypeTIFF];
    if (tiffData) {
      NSBitmapImageRep *rep = [NSBitmapImageRep imageRepWithData:tiffData];
      if (rep)
        pngData = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    }
  }
  if (pngData.length > 0) {
    NSString *b64 = [pngData base64EncodedStringWithOptions:0];
    if (pchat_ios_stage_clipboard_png_base64(b64.UTF8String, "clipboard_macos.png")) {
      [self refreshUI];
      return;
    }
  }
  NSAlert *al = [[NSAlert alloc] init];
  al.messageText = @"Clipboard Image Paste";
  al.informativeText = @"No PNG or image found on the macOS clipboard.";
  [al runModal];
}

- (void)onLoadOlderMessages:(id)sender {
  (void)sender;
  (void)pchat_ios_load_older_messages(30);
  [self refreshUI];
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
  (void)pchat_ios_sas_modal_action("open_sas", "@peer:matrix.org");
  const char *preview = pchat_ios_run_sas_step(-1);
  NSAlert *alert = [[NSAlert alloc] init];
  alert.messageText = @"Matrix SAS v1 Verification & 4S Recovery";
  alert.informativeText = [NSString
      stringWithFormat:@"Compare these 7 emojis & 3 decimals with peer (or enter 4S Es... key):\n\n%s",
                       preview ? preview : ""];
  NSTextField *rkField = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 300, 24)];
  rkField.placeholderString = @"Optional Matrix 4S Recovery Key (Es...)";
  alert.accessoryView = rkField;
  [alert addButtonWithTitle:@"They Match! (Cross-Sign)"];
  [alert addButtonWithTitle:@"Mismatch (Blacklist)"];
  [alert addButtonWithTitle:@"Apply 4S Key"];
  [alert addButtonWithTitle:@"Cancel"];
  NSModalResponse resp = [alert runModal];
  if (resp == NSAlertFirstButtonReturn) {
    (void)pchat_ios_sas_modal_action("confirm_match", "");
  } else if (resp == NSAlertSecondButtonReturn) {
    (void)pchat_ios_sas_modal_action("cancel_mismatch", "");
  } else if (resp == NSAlertThirdButtonReturn && rkField.stringValue.length > 0) {
    const char *res = pchat_ios_sas_modal_action("apply_recovery_key", rkField.stringValue.UTF8String);
    NSAlert *info = [[NSAlert alloc] init];
    info.messageText = @"Matrix 4S Recovery Key Result";
    info.informativeText = [NSString stringWithUTF8String:res ? res : "{}"];
    [info runModal];
  }
  [self refreshUI];
}

- (void)onMatrixLoginDialog:(id)sender {
  (void)sender;
  (void)pchat_ios_login_modal_action("open", "https://matrix.org");
  NSAlert *dlg = [[NSAlert alloc] init];
  dlg.messageText = @"Matrix Live Login (Password / OIDC PKCE)";
  dlg.informativeText = @"Enter homeserver URL, username, and password (or switch to OIDC PKCE):";
  NSView *box = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 320, 86)];
  NSTextField *hs = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 60, 320, 24)];
  hs.stringValue = @"https://matrix.org";
  NSTextField *user = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 30, 320, 24)];
  user.placeholderString = @"@user:matrix.org";
  NSSecureTextField *pass = [[NSSecureTextField alloc] initWithFrame:NSMakeRect(0, 0, 320, 24)];
  pass.placeholderString = @"Password";
  [box addSubview:hs];
  [box addSubview:user];
  [box addSubview:pass];
  dlg.accessoryView = box;
  [dlg addButtonWithTitle:@"Connect Password"];
  [dlg addButtonWithTitle:@"OIDC PKCE"];
  [dlg addButtonWithTitle:@"Cancel"];
  NSModalResponse resp = [dlg runModal];
  if (resp == NSAlertFirstButtonReturn) {
    (void)pchat_ios_login_modal_action("mode_password", "");
    (void)pchat_ios_login_modal_action("set_homeserver", hs.stringValue.UTF8String);
    (void)pchat_ios_login_modal_action("set_username", user.stringValue.UTF8String);
    (void)pchat_ios_login_modal_action("set_password", pass.stringValue.UTF8String);
    if (hs.stringValue.length > 0 && user.stringValue.length > 0 && pass.stringValue.length > 0) {
      NSString *cmd = [NSString stringWithFormat:@"/login %@ %@ %@", hs.stringValue,
                                                 user.stringValue, pass.stringValue];
      pchat_ios_submit_input(cmd.UTF8String);
    }
  } else if (resp == NSAlertSecondButtonReturn) {
    (void)pchat_ios_login_modal_action("mode_oidc", "");
    (void)pchat_ios_login_modal_action("set_homeserver", hs.stringValue.UTF8String);
    NSString *cmd = [NSString stringWithFormat:@"/oidc %@", hs.stringValue];
    pchat_ios_submit_input(cmd.UTF8String);
  } else {
    (void)pchat_ios_login_modal_action("close", "");
  }
  [self refreshUI];
}

- (void)refreshRoomSettingsPanel {
  if (!self.roomSettingsLabel)
    return;
  const char *rs = pchat_ios_human_summary("room_settings");
  const char *rtc = pchat_ios_human_summary("call");
  self.roomSettingsLabel.stringValue =
      [NSString stringWithFormat:@"%s\n\nLive Call:\n%s", rs ? rs : "", rtc ? rtc : ""];
}

- (void)onRoomSettingsPanelAction:(NSButton *)sender {
  NSString *act = sender.identifier ?: @"";
  if ([act isEqualToString:@"rtc"]) {
    const char *rtcRaw = pchat_ios_rtc_bar_json();
    if (rtcRaw && strstr(rtcRaw, "\"active\":true") != NULL)
      (void)pchat_ios_rtc_bar_action("ratchet", "");
    else
      (void)pchat_ios_rtc_bar_action("join", "");
  } else if ([act isEqualToString:@"enc"]) {
    (void)pchat_ios_room_settings_action("toggle_enc_state", "");
  } else if ([act isEqualToString:@"join"]) {
    (void)pchat_ios_room_settings_action("cycle_join_rule", "");
  } else if ([act isEqualToString:@"thread"]) {
    (void)pchat_ios_open_thread("", "$root");
  } else if ([act isEqualToString:@"login"]) {
    [self onMatrixLoginDialog:nil];
    return;
  }
  [self refreshRoomSettingsPanel];
  [self refreshUI];
}

- (void)onMatrixSotaSheet:(id)sender {
  (void)sender;
  if (!self.roomSettingsPanel) {
    self.roomSettingsPanel = [[NSPanel alloc]
        initWithContentRect:NSMakeRect(250, 220, 560, 290)
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    self.roomSettingsPanel.title = @"Matrix Room Settings & E2EE Shield (Cmd+M)";
    self.roomSettingsPanel.releasedWhenClosed = NO;
    NSView *cv = self.roomSettingsPanel.contentView;

    self.roomSettingsLabel = [NSTextField wrappingLabelWithString:@""];
    self.roomSettingsLabel.frame = NSMakeRect(16, 118, 528, 154);
    self.roomSettingsLabel.font =
        [NSFont monospacedSystemFontOfSize:11.0 weight:NSFontWeightRegular];
    [cv addSubview:self.roomSettingsLabel];

    NSArray<NSArray<NSString *> *> *btns = @[
      @[ @"Toggle MSC3414", @"enc" ], @[ @"Cycle Join Rule", @"join" ],
      @[ @"Join/Rekey Call", @"rtc" ], @[ @"Open Thread", @"thread" ],
      @[ @"Matrix Login...", @"login" ]
    ];
    for (NSUInteger i = 0; i < btns.count; ++i) {
      CGFloat col = (CGFloat)(i % 3u);
      CGFloat row = (CGFloat)(i / 3u);
      NSButton *b = [NSButton buttonWithTitle:btns[i][0]
                                       target:self
                                       action:@selector(onRoomSettingsPanelAction:)];
      b.identifier = btns[i][1];
      b.frame = NSMakeRect(16.0 + col * 176.0, 68.0 - row * 38.0, 168.0, 28.0);
      [cv addSubview:b];
    }
  }
  [self refreshRoomSettingsPanel];
  [self.roomSettingsPanel makeKeyAndOrderFront:nil];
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

- (void)reloadPaletteHits {
  NSString *q = self.paletteField.stringValue ?: @"";
  const char *qsRaw = pchat_ios_quick_switch_json(q.UTF8String);
  NSData *qsData = qsRaw ? [NSData dataWithBytes:qsRaw length:strlen(qsRaw)] : nil;
  id obj = qsData ? [NSJSONSerialization JSONObjectWithData:qsData options:0 error:nil] : nil;
  NSDictionary *qsDoc = [obj isKindOfClass:[NSDictionary class]] ? (NSDictionary *)obj : @{};
  self.paletteHits = [qsDoc[@"hits"] isKindOfClass:[NSArray class]] ? qsDoc[@"hits"] : @[];
  [self.paletteTable reloadData];
}

- (void)onPaletteJump:(id)sender {
  (void)sender;
  NSInteger sel = self.paletteTable.selectedRow;
  NSString *target = nil;
  if (sel >= 0 && sel < (NSInteger)self.paletteHits.count) {
    NSDictionary *h = self.paletteHits[(NSUInteger)sel];
    target = [h[@"id"] isKindOfClass:[NSString class]] ? h[@"id"] : h[@"title"];
  } else if (self.paletteField.stringValue.length > 0) {
    target = self.paletteField.stringValue;
  }
  if (target.length > 0)
    (void)pchat_ios_quick_switch(target.UTF8String);
  [self.palettePanel orderOut:nil];
  [self refreshUI];
}

- (void)onQuickSwitch:(id)sender {
  (void)sender;
  if (!self.palettePanel) {
    self.palettePanel = [[NSPanel alloc]
        initWithContentRect:NSMakeRect(260, 260, 520, 340)
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                             NSWindowStyleMaskResizable)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    self.palettePanel.title = @"Command Palette (Live Fuzzy Search | Cmd+K)";
    self.palettePanel.releasedWhenClosed = NO;
    NSView *cv = self.palettePanel.contentView;

    self.paletteField = [[NSTextField alloc] initWithFrame:NSMakeRect(14, 296, 404, 28)];
    self.paletteField.placeholderString = @"Type room name, alias, symbol, or /command...";
    self.paletteField.delegate = self;
    self.paletteField.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [cv addSubview:self.paletteField];

    NSButton *jumpBtn = [NSButton buttonWithTitle:@"Jump" target:self action:@selector(onPaletteJump:)];
    jumpBtn.frame = NSMakeRect(426, 296, 80, 28);
    jumpBtn.autoresizingMask = NSViewMinXMargin | NSViewMinYMargin;
    [cv addSubview:jumpBtn];

    NSScrollView *sc = [[NSScrollView alloc] initWithFrame:NSMakeRect(14, 14, 492, 272)];
    sc.hasVerticalScroller = YES;
    sc.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.paletteTable = [[NSTableView alloc] initWithFrame:sc.bounds];
    NSTableColumn *col = [[NSTableColumn alloc] initWithIdentifier:@"pal"];
    col.width = 480;
    [self.paletteTable addTableColumn:col];
    self.paletteTable.headerView = nil;
    self.paletteTable.dataSource = self;
    self.paletteTable.delegate = self;
    self.paletteTable.doubleAction = @selector(onPaletteJump:);
    self.paletteTable.target = self;
    sc.documentView = self.paletteTable;
    [cv addSubview:sc];
  }
  self.paletteField.stringValue = @"";
  [self reloadPaletteHits];
  [self.palettePanel makeKeyAndOrderFront:nil];
  [self.palettePanel makeFirstResponder:self.paletteField];
}

- (void)onRadioCycleEQ:(id)sender {
  (void)sender;
  (void)pchat_ios_eq_cycle_preset();
  [self refreshUI];
}

- (void)onToggleAdBlock:(id)sender {
  (void)sender;
  (void)pchat_ios_adblock_toggle();
  [self refreshUI];
}

- (void)onCycleKeymap:(id)sender {
  (void)sender;
  (void)pchat_ios_keymap_cycle();
  [self refreshUI];
}

- (void)onCycleAgentMode:(id)sender {
  (void)sender;
  (void)pchat_ios_cycle_agent_mode();
  [self refreshUI];
}

- (void)onStickerPicker:(id)sender {
  (void)sender;
  const char *raw = pchat_ios_sticker_packs_json();
  NSData *d = raw ? [NSData dataWithBytes:raw length:strlen(raw)] : nil;
  NSDictionary *doc = d ? [NSJSONSerialization JSONObjectWithData:d options:0 error:nil] : nil;
  NSArray *stickers = [doc isKindOfClass:[NSDictionary class]] && [doc[@"stickers"] isKindOfClass:[NSArray class]]
                          ? doc[@"stickers"]
                          : @[];
  NSAlert *alert = [[NSAlert alloc] init];
  alert.messageText = [NSString stringWithFormat:@"MSC2545 Stickers  (%@)",
                                                 doc[@"pack"] ?: @"Starter"];
  alert.informativeText = @"Pick a sticker to send to this room:";
  NSMutableArray<NSDictionary *> *picked = [NSMutableArray array];
  for (id item in stickers) {
    if (![item isKindOfClass:[NSDictionary class]])
      continue;
    NSDictionary *st = (NSDictionary *)item;
    NSString *lbl = [st[@"label"] isKindOfClass:[NSString class]] ? st[@"label"] : @"Sticker";
    [alert addButtonWithTitle:lbl];
    [picked addObject:st];
    if (picked.count >= 6)
      break;
  }
  [alert addButtonWithTitle:@"Cancel"];
  NSModalResponse resp = [alert runModal];
  NSInteger idx = (NSInteger)resp - NSAlertFirstButtonReturn;
  if (idx >= 0 && idx < (NSInteger)picked.count) {
    NSDictionary *st = picked[(NSUInteger)idx];
    NSString *code = [st[@"shortcode"] isKindOfClass:[NSString class]] ? st[@"shortcode"] : @"";
    NSString *lbl = [st[@"label"] isKindOfClass:[NSString class]] ? st[@"label"] : @"sticker";
    (void)pchat_ios_send_sticker(code.UTF8String, lbl.UTF8String);
  }
  [self refreshUI];
}

- (void)onEmojiPicker:(id)sender {
  (void)sender;
  NSAlert *alert = [[NSAlert alloc] init];
  alert.messageText = @"Quick React (Voyage Emoji Picker)";
  alert.informativeText = @"Choose a reaction to attach to the latest message:";
  [alert addButtonWithTitle:@":+1:"];
  [alert addButtonWithTitle:@":rocket:"];
  [alert addButtonWithTitle:@":fire:"];
  [alert addButtonWithTitle:@"Cancel"];
  NSModalResponse resp = [alert runModal];
  if (resp == NSAlertFirstButtonReturn)
    (void)pchat_ios_pick_emoji(":+1:");
  else if (resp == NSAlertSecondButtonReturn)
    (void)pchat_ios_pick_emoji(":rocket:");
  else if (resp == NSAlertThirdButtonReturn)
    (void)pchat_ios_pick_emoji(":fire:");
  [self refreshUI];
}

- (void)onVoiceRecord:(id)sender {
  (void)sender;
  int rec = pchat_ios_voice_record_toggle();
  if (rec) {
    NSString *tmpPath = [NSTemporaryDirectory() stringByAppendingPathComponent:@"pchat_mac_voice.wav"];
    self.voiceCapturePath = tmpPath;
    NSDictionary *settings = @{
      AVFormatIDKey : @(kAudioFormatLinearPCM),
      AVSampleRateKey : @16000.0,
      AVNumberOfChannelsKey : @1,
      AVLinearPCMBitDepthKey : @16,
      AVLinearPCMIsFloatKey : @NO,
    };
    NSError *err = nil;
    self.voiceRecorder = [[AVAudioRecorder alloc] initWithURL:[NSURL fileURLWithPath:tmpPath]
                                                     settings:settings
                                                        error:&err];
    if (!err && self.voiceRecorder && [self.voiceRecorder prepareToRecord])
      [self.voiceRecorder record];
  } else if (self.voiceRecorder) {
    [self.voiceRecorder stop];
    self.voiceRecorder = nil;
    if (self.voiceCapturePath.length > 0) {
      NSDictionary *attrs =
          [[NSFileManager defaultManager] attributesOfItemAtPath:self.voiceCapturePath error:nil];
      if ([attrs[NSFileSize] unsignedLongLongValue] > 44u)
        (void)pchat_ios_send_recorded_voice_wav(self.voiceCapturePath.UTF8String);
    }
  }
  self.voiceButton.title = rec ? @"REC" : @"Mic";
  [self refreshUI];
}

- (void)onAttachStage:(id)sender {
  (void)sender;
  const char *tray = pchat_ios_human_summary("attachments");
  NSAlert *alert = [[NSAlert alloc] init];
  alert.messageText = @"E2EE Attachment & Poll Composer (Cmd+U)";
  alert.informativeText = [NSString stringWithUTF8String:(tray && *tray) ? tray : ""];
  [alert addButtonWithTitle:@"Choose File from Disk..."];
  [alert addButtonWithTitle:@"Paste Clipboard Image"];
  [alert addButtonWithTitle:@"+ Create Quick Poll"];
  [alert addButtonWithTitle:@"Clear Staged"];
  [alert addButtonWithTitle:@"Cancel"];
  NSModalResponse resp = [alert runModal];
  if (resp == NSAlertFirstButtonReturn) {
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.canChooseFiles = YES;
    panel.canChooseDirectories = NO;
    panel.allowsMultipleSelection = YES;
    if ([panel runModal] == NSModalResponseOK) {
      for (NSURL *u in panel.URLs) {
        NSString *p = u.path;
        if (p.length > 0) {
          NSDictionary *attrs = [[NSFileManager defaultManager] attributesOfItemAtPath:p error:nil];
          uint64_t fsz = (uint64_t)[attrs[NSFileSize] unsignedLongLongValue];
          (void)pchat_ios_drop_file(p.UTF8String, fsz > 0 ? fsz : 4096);
        }
      }
    }
  } else if (resp == NSAlertSecondButtonReturn) {
    [self onPasteClipboardImage:nil];
    return;
  } else if (resp == NSAlertThirdButtonReturn) {
    (void)pchat_ios_create_poll("Ship Release Candidate?", "Yes, ship now", "Run extra audit",
                                "Wait for tomorrow");
  } else if (resp == NSAlertThirdButtonReturn + 1) {
    pchat_ios_clear_dropped_files();
  }
  [self refreshUI];
}

- (void)onSpacesAndCall:(id)sender {
  (void)sender;
  // M353: zero raw JSON -- spaces tree & call grid rendered as human text.
  const char *spaces_raw = pchat_ios_human_summary("space_tree");
  NSString *spacesTxt = (spaces_raw && *spaces_raw)
                            ? [NSString stringWithUTF8String:spaces_raw]
                            : @"No spaces configured yet.";
  const char *call_raw = pchat_ios_human_summary("call");
  NSString *callTxt = (call_raw && *call_raw) ? [NSString stringWithUTF8String:call_raw]
                                              : @"Call idle.";
  NSAlert *alert = [[NSAlert alloc] init];
  alert.messageText = @"Nested Spaces & MatrixRTC Call Simulcast (Cmd+G)";
  alert.informativeText = [NSString stringWithFormat:@"%@\n\n%@", spacesTxt, callTxt];
  [alert addButtonWithTitle:@"Simulcast Q (180p)"];
  [alert addButtonWithTitle:@"Simulcast H (360p)"];
  [alert addButtonWithTitle:@"Simulcast F (720p)"];
  [alert addButtonWithTitle:@"Close"];
  NSModalResponse resp = [alert runModal];
  if (resp == NSAlertFirstButtonReturn)
    (void)pchat_ios_call_set_simulcast("q");
  else if (resp == NSAlertSecondButtonReturn)
    (void)pchat_ios_call_set_simulcast("h");
  else if (resp == NSAlertThirdButtonReturn)
    (void)pchat_ios_call_set_simulcast("f");
  [self refreshUI];
}

- (void)refreshConnectPanel {
  if (!self.connectStatusLabel)
    return;
  const char *sum = pchat_ios_human_summary("connect");
  self.connectStatusLabel.stringValue = sum ? [NSString stringWithUTF8String:sum] : @"";
}

- (void)onConnectApply:(id)sender {
  (void)sender;
  NSString *proto = self.connectProtoPop.titleOfSelectedItem ?: @"irc";
  NSString *host = self.connectHostField.stringValue ?: @"";
  NSString *ident = self.connectIdentField.stringValue ?: @"";
  NSString *sec = self.connectSecretField.stringValue ?: @"";
  NSString *extra = self.connectExtraField.stringValue ?: @"";
  if (host.length > 0 || ident.length > 0) {
    (void)pchat_ios_multi_connect_apply(proto.UTF8String, host.UTF8String, ident.UTF8String,
                                        sec.UTF8String, extra.UTF8String);
  }
  self.connectSecretField.stringValue = @"";
  [self refreshConnectPanel];
  [self refreshUI];
}

- (void)onConnectPreset:(NSButton *)sender {
  NSString *pid = sender.identifier ?: @"";
  if ([pid isEqualToString:@"irc"]) {
    (void)pchat_ios_multi_connect_apply("irc", "irc.libera.chat", "pchat_mac", "", "#progressive");
  } else if ([pid isEqualToString:@"xmpp"]) {
    (void)pchat_ios_multi_connect_apply("xmpp", "conversations.im", "user@conversations.im", "",
                                        "dev@conference.conversations.im");
  } else if ([pid isEqualToString:@"ai"]) {
    (void)pchat_ios_multi_connect_apply("ai", "https://api.openai.com/v1", "openai", "", "gpt-5");
  } else if ([pid isEqualToString:@"tor"]) {
    (void)pchat_ios_multi_connect_apply("proxy", "127.0.0.1", "tor", "", "9050");
  }
  [self refreshConnectPanel];
  [self refreshUI];
}

- (void)onConnectWizard:(id)sender {
  (void)sender;
  if (!self.connectPanel) {
    self.connectPanel = [[NSPanel alloc]
        initWithContentRect:NSMakeRect(240, 210, 540, 350)
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    self.connectPanel.title = @"Multi-Protocol Live Connect (IRCv3 / XMPP / AI / Tor | Cmd+N)";
    self.connectPanel.releasedWhenClosed = NO;
    NSView *cv = self.connectPanel.contentView;

    self.connectStatusLabel = [NSTextField wrappingLabelWithString:@""];
    self.connectStatusLabel.frame = NSMakeRect(16, 248, 508, 86);
    self.connectStatusLabel.font =
        [NSFont monospacedSystemFontOfSize:11.0 weight:NSFontWeightRegular];
    [cv addSubview:self.connectStatusLabel];

    self.connectProtoPop = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(16, 210, 110, 26)
                                                      pullsDown:NO];
    [self.connectProtoPop addItemsWithTitles:@[ @"irc", @"xmpp", @"ai", @"proxy" ]];
    [cv addSubview:self.connectProtoPop];

    self.connectHostField = [[NSTextField alloc] initWithFrame:NSMakeRect(134, 210, 390, 26)];
    self.connectHostField.placeholderString = @"Host / Base URL (e.g. irc.libera.chat or https://api.openai.com/v1)";
    [cv addSubview:self.connectHostField];

    self.connectIdentField = [[NSTextField alloc] initWithFrame:NSMakeRect(16, 174, 248, 26)];
    self.connectIdentField.placeholderString = @"Nick / JID / Provider (openai, tor)";
    [cv addSubview:self.connectIdentField];

    self.connectExtraField = [[NSTextField alloc] initWithFrame:NSMakeRect(274, 174, 250, 26)];
    self.connectExtraField.placeholderString = @"Channel / MUC / Model / Port";
    [cv addSubview:self.connectExtraField];

    self.connectSecretField = [[NSSecureTextField alloc] initWithFrame:NSMakeRect(16, 138, 360, 26)];
    self.connectSecretField.placeholderString = @"Optional Secret / Password / API Key (redacted)";
    [cv addSubview:self.connectSecretField];

    NSButton *applyBtn =
        [NSButton buttonWithTitle:@"Connect & Apply" target:self action:@selector(onConnectApply:)];
    applyBtn.frame = NSMakeRect(386, 136, 138, 28);
    [cv addSubview:applyBtn];

    NSArray<NSArray<NSString *> *> *presets = @[
      @[ @"IRCv3 Libera", @"irc" ], @[ @"XMPP OMEMO 2", @"xmpp" ],
      @[ @"AI OpenAI", @"ai" ], @[ @"Tor Proxy", @"tor" ]
    ];
    for (NSUInteger i = 0; i < presets.count; ++i) {
      NSButton *pb = [NSButton buttonWithTitle:presets[i][0]
                                        target:self
                                        action:@selector(onConnectPreset:)];
      pb.identifier = presets[i][1];
      pb.frame = NSMakeRect(16.0 + (CGFloat)i * 128.0, 86.0, 120.0, 28.0);
      [cv addSubview:pb];
    }
  }
  [self refreshConnectPanel];
  [self.connectPanel makeKeyAndOrderFront:nil];
}

- (void)onMediaLightbox:(id)sender {
  (void)sender;
  (void)pchat_ios_open_media_lightbox("");
  // M353: zero raw JSON -- lightbox state & diff digest rendered as human text.
  NSAlert *alert = [[NSAlert alloc] init];
  alert.messageText = @"Media Lightbox & Side-by-Side Diff (Cmd+L)";
  const char *lightbox_raw = pchat_ios_human_summary("lightbox");
  alert.informativeText = (lightbox_raw && *lightbox_raw)
                              ? [NSString stringWithUTF8String:lightbox_raw]
                              : @"No media in this room yet.";
  [alert addButtonWithTitle:@"Zoom +"];
  [alert addButtonWithTitle:@"Rotate 90"];
  [alert addButtonWithTitle:@"Close"];
  NSModalResponse resp = [alert runModal];
  if (resp == NSAlertFirstButtonReturn)
    (void)pchat_ios_lightbox_action("zoom_in");
  else if (resp == NSAlertSecondButtonReturn)
    (void)pchat_ios_lightbox_action("rotate");
  else
    (void)pchat_ios_lightbox_action("close");
  [self refreshUI];
}

- (void)onPQSelfTest:(id)sender {
  (void)sender;
  const char *res = pchat_ios_pq_run_self_test();
  NSAlert *alert = [[NSAlert alloc] init];
  alert.messageText = @"Post-Quantum Hybrid E2EE Self-Test";
  alert.informativeText = [NSString stringWithUTF8String:(res && *res) ? res : "OK"];
  [alert runModal];
  [self refreshUI];
}

- (void)onToggleSideDrawer:(id)sender {
  (void)sender;
  self.drawerVisible = !self.drawerVisible;
  if (self.drawerVisible) {
    if (self.drawerPane.superview != self.mainSplitView)
      [self.mainSplitView addArrangedSubview:self.drawerPane];
  } else {
    if (self.drawerPane.superview == self.mainSplitView)
      [self.drawerPane removeFromSuperview];
  }
  [self.mainSplitView adjustSubviews];
  [self refreshUI];
}

- (void)refreshInspectorTabs {
  if (!self.inspectorTextViews)
    return;
  for (NSUInteger i = 0; i < self.inspectorTextViews.count; ++i) {
    const char *txt = pchat_ios_inspector_tab_text((int)i);
    self.inspectorTextViews[i].string = (txt && *txt) ? [NSString stringWithUTF8String:txt] : @"";
  }
}

- (void)onInspectorHitlApprove:(id)sender {
  (void)sender;
  (void)pchat_ios_hitl_decide(1);
  [self refreshInspectorTabs];
  [self refreshUI];
}

- (void)onInspectorHitlAlways:(id)sender {
  (void)sender;
  (void)pchat_ios_hitl_decide(2);
  [self refreshInspectorTabs];
  [self refreshUI];
}

- (void)onInspectorHitlDeny:(id)sender {
  (void)sender;
  (void)pchat_ios_hitl_decide(0);
  [self refreshInspectorTabs];
  [self refreshUI];
}

- (void)onInspectorSnapshot:(id)sender {
  (void)sender;
  (void)pchat_ios_create_snapshot("macos-inspector");
  [self refreshInspectorTabs];
  [self refreshUI];
}

- (void)onInspectorRefresh:(id)sender {
  (void)sender;
  [self refreshInspectorTabs];
}

- (void)onInspectorClose:(id)sender {
  (void)sender;
  [self.inspectorPanel close];
}

// Milestone 115: Native macOS 5-Tab NSTabView Workspace Inspector Panel.
- (void)onWorkspaceHub:(id)sender {
  (void)sender;
  if (!self.inspectorPanel) {
    NSRect frame = NSMakeRect(180, 160, 760, 520);
    self.inspectorPanel = [[NSPanel alloc]
        initWithContentRect:frame
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                             NSWindowStyleMaskResizable)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    self.inspectorPanel.title = @"Workspace Inspector (7 Tabs + Matrix SOTA + VT100 + HITL + WAL)";
    self.inspectorPanel.releasedWhenClosed = NO;

    NSView *root = self.inspectorPanel.contentView;
    NSTabView *tabView = [[NSTabView alloc] initWithFrame:NSMakeRect(12, 52, 736, 456)];
    tabView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.inspectorTextViews = [NSMutableArray arrayWithCapacity:7];
    NSArray<NSString *> *titles =
        @[@"Inbox", @"E2EE/MLS", @"Agent/HITL", @"Bridge/WAL", @"Radio/Web", @"VT100",
          @"Matrix SOTA"];
    for (NSUInteger i = 0; i < titles.count; ++i) {
      NSTabViewItem *item = [[NSTabViewItem alloc] initWithIdentifier:@(i)];
      item.label = titles[i];
      NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, 710, 410)];
      scroll.hasVerticalScroller = YES;
      scroll.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
      NSTextView *tv = [[NSTextView alloc] initWithFrame:scroll.bounds];
      tv.editable = NO;
      tv.font = [NSFont monospacedSystemFontOfSize:11.5 weight:NSFontWeightRegular];
      tv.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
      scroll.documentView = tv;
      item.view = scroll;
      [tabView addTabViewItem:item];
      [self.inspectorTextViews addObject:tv];
    }
    [root addSubview:tabView];

    NSArray<NSString *> *btnTitles =
        @[@"Approve HITL", @"Always", @"Deny HITL", @"Quick Switch", @"Snapshot", @"Refresh",
          @"Close"];
    SEL btnSels[7] = {@selector(onInspectorHitlApprove:), @selector(onInspectorHitlAlways:),
                      @selector(onInspectorHitlDeny:),    @selector(onQuickSwitch:),
                      @selector(onInspectorSnapshot:),    @selector(onInspectorRefresh:),
                      @selector(onInspectorClose:)};
    CGFloat bx = 12.0;
    for (NSUInteger i = 0; i < 7; ++i) {
      NSButton *btn = [NSButton buttonWithTitle:btnTitles[i] target:self action:btnSels[i]];
      btn.frame = NSMakeRect(bx, 12.0, 98.0, 28.0);
      [root addSubview:btn];
      bx += 104.0;
    }
  }
  [self refreshInspectorTabs];
  [self.inspectorPanel makeKeyAndOrderFront:nil];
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
  (void)pchat_ios_cycle_language();
  [self refreshPrefsPanel];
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

- (void)onBubbleReact:(NSButton *)sender {
  (void)pchat_ios_bubble_action((size_t)sender.tag, "react_plus1");
  [self refreshUI];
}

// M355: one-click emoji reactions (any key) directly from the hover pill bar.
- (void)onBubbleReactKey:(NSButton *)sender {
  NSString *verb = sender.identifier ?: @"react:+1";
  (void)pchat_ios_bubble_action((size_t)sender.tag, verb.UTF8String);
  [self refreshUI];
}

- (void)onBubbleReply:(NSButton *)sender {
  (void)pchat_ios_bubble_action((size_t)sender.tag, "reply");
  [self refreshUI];
}

- (void)onBubbleThread:(NSButton *)sender {
  (void)pchat_ios_bubble_action((size_t)sender.tag, "open_thread");
  [self refreshUI];
}

- (void)onSelectSpace:(NSSegmentedControl *)sender {
  NSInteger idx = sender.selectedSegment;
  if (idx >= 0) {
    pchat_ios_select_space((size_t)idx);
    [self refreshUI];
  }
}

- (void)onSendStagedFiles:(id)sender {
  (void)sender;
  NSString *cap = self.composerField.stringValue ?: @"";
  (void)pchat_ios_send_staged_files(cap.UTF8String);
  self.composerField.stringValue = @"";
  [self refreshUI];
}

- (void)onRemoveFirstStaged:(id)sender {
  (void)sender;
  (void)pchat_ios_remove_dropped_file(0);
  [self refreshUI];
}

- (void)onCancelComposerCtx:(id)sender {
  (void)sender;
  pchat_ios_cancel_composer_context();
  pchat_ios_clear_dropped_files();
  [self refreshUI];
}

- (NSInteger)activeContextBubbleRow {
  NSInteger r = self.timelineTable.clickedRow;
  if (r < 0)
    r = (NSInteger)pchat_ios_bubble_count() - 1;
  return r;
}

- (void)onCtxRetrySend:(id)sender {
  (void)sender;
  NSInteger r = [self activeContextBubbleRow];
  if (r >= 0) {
    (void)pchat_ios_bubble_action((size_t)r, "retry_send");
    [self refreshUI];
  }
}

- (void)onCtxDiscardSend:(id)sender {
  (void)sender;
  NSInteger r = [self activeContextBubbleRow];
  if (r >= 0) {
    (void)pchat_ios_bubble_action((size_t)r, "discard_send");
    [self refreshUI];
  }
}

- (void)onCtxReact:(id)sender {
  (void)sender;
  NSInteger r = [self activeContextBubbleRow];
  if (r >= 0) {
    (void)pchat_ios_bubble_action((size_t)r, "react_plus1");
    [self refreshUI];
  }
}

- (void)onCtxReply:(id)sender {
  (void)sender;
  NSInteger r = [self activeContextBubbleRow];
  if (r >= 0) {
    (void)pchat_ios_bubble_action((size_t)r, "reply");
    [self refreshUI];
  }
}

- (void)onCtxEdit:(id)sender {
  (void)sender;
  NSInteger r = [self activeContextBubbleRow];
  if (r >= 0) {
    (void)pchat_ios_bubble_action((size_t)r, "edit");
    const char *orig = pchat_ios_bubble_action((size_t)r, "copy_body");
    if (orig && *orig)
      self.composerField.stringValue = [NSString stringWithUTF8String:orig];
    [self refreshUI];
  }
}

- (void)onCtxThread:(id)sender {
  (void)sender;
  NSInteger r = [self activeContextBubbleRow];
  if (r >= 0) {
    (void)pchat_ios_bubble_action((size_t)r, "open_thread");
    [self refreshUI];
  }
}

- (void)onCtxPin:(id)sender {
  (void)sender;
  NSInteger r = [self activeContextBubbleRow];
  if (r >= 0) {
    (void)pchat_ios_bubble_action((size_t)r, "pin");
    [self refreshUI];
  }
}

- (void)onCtxCopy:(id)sender {
  (void)sender;
  NSInteger r = [self activeContextBubbleRow];
  if (r >= 0) {
    const char *txt = pchat_ios_bubble_action((size_t)r, "copy_body");
    if (txt && *txt) {
      NSPasteboard *pb = [NSPasteboard generalPasteboard];
      [pb clearContents];
      [pb setString:[NSString stringWithUTF8String:txt] forType:NSPasteboardTypeString];
    }
  }
}

- (void)onCtxCopyCode:(id)sender {
  (void)sender;
  NSInteger r = [self activeContextBubbleRow];
  if (r >= 0) {
    const char *code = pchat_ios_bubble_action((size_t)r, "copy_code");
    if (code && *code) {
      NSPasteboard *pb = [NSPasteboard generalPasteboard];
      [pb clearContents];
      [pb setString:[NSString stringWithUTF8String:code] forType:NSPasteboardTypeString];
    }
  }
}

- (void)onCtxToggleThinking:(id)sender {
  (void)sender;
  NSInteger r = [self activeContextBubbleRow];
  if (r >= 0) {
    (void)pchat_ios_bubble_action((size_t)r, "toggle_thinking");
    [self refreshUI];
  }
}

- (void)onCtxVoteOpt1:(id)sender {
  (void)sender;
  NSInteger r = [self activeContextBubbleRow];
  if (r >= 0) {
    (void)pchat_ios_bubble_action((size_t)r, "vote:opt1");
    [self refreshUI];
  }
}

- (void)onCtxVoteOpt2:(id)sender {
  (void)sender;
  NSInteger r = [self activeContextBubbleRow];
  if (r >= 0) {
    (void)pchat_ios_bubble_action((size_t)r, "vote:opt2");
    [self refreshUI];
  }
}

- (void)onBubblePollVote:(NSButton *)sender {
  NSInteger r = sender.tag;
  NSString *oid = sender.identifier;
  if (r >= 0 && oid.length > 0) {
    NSString *act = [NSString stringWithFormat:@"vote:%@", oid];
    (void)pchat_ios_bubble_action((size_t)r, act.UTF8String);
    [self refreshUI];
  }
}

- (void)onBubbleVoicePlay:(NSButton *)sender {
  NSInteger r = sender.tag;
  if (r >= 0) {
    const char *st = pchat_ios_bubble_action((size_t)r, "play_voice");
    if (st && strncmp(st, "playing:", 8) == 0) {
      const char *b64 = pchat_ios_voice_audio_base64(st + 8);
      if (b64 && *b64) {
        NSData *wav = [[NSData alloc]
            initWithBase64EncodedString:[NSString stringWithUTF8String:b64]
                                options:NSDataBase64DecodingIgnoreUnknownCharacters];
        if (wav) {
          self.voicePlayer = [[AVAudioPlayer alloc] initWithData:wav error:nil];
          [self.voicePlayer play];
        }
      }
    } else if (self.voicePlayer) {
      [self.voicePlayer stop];
    }
    [self refreshUI];
  }
}

- (void)refreshCallWindow {
  if (!self.callBannerLabel)
    return;
  const char *raw = pchat_ios_rtc_bar_json();
  NSData *d = raw ? [NSData dataWithBytes:raw length:strlen(raw)] : nil;
  id obj = d ? [NSJSONSerialization JSONObjectWithData:d options:0 error:nil] : nil;
  NSDictionary *doc = [obj isKindOfClass:[NSDictionary class]] ? (NSDictionary *)obj : @{};
  NSString *banner = [doc[@"banner"] isKindOfClass:[NSString class]] ? doc[@"banner"] : @"Call idle";
  NSInteger mic = [doc[@"mic_level_pct"] integerValue];
  self.callBannerLabel.stringValue =
      [NSString stringWithFormat:@"%@\nMic Level: %ld%%", banner, (long)mic];
}

- (void)onCallWindowAction:(NSButton *)sender {
  NSString *act = sender.identifier ?: @"";
  if ([act isEqualToString:@"sim_h"]) {
    (void)pchat_ios_rtc_bar_action("simulcast", "h");
  } else if ([act isEqualToString:@"sim_f"]) {
    (void)pchat_ios_rtc_bar_action("simulcast", "f");
  } else if (act.length > 0) {
    (void)pchat_ios_rtc_bar_action(act.UTF8String, "");
  }
  [self refreshCallWindow];
  [self refreshUI];
}

- (void)onOpenCallWindow:(id)sender {
  (void)sender;
  if (!self.callPanel) {
    self.callPanel = [[NSPanel alloc]
        initWithContentRect:NSMakeRect(260, 240, 520, 210)
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    self.callPanel.title = @"MatrixRTC Live E2EE SFrame Call";
    NSView *cv = self.callPanel.contentView;
    self.callBannerLabel = [NSTextField wrappingLabelWithString:@""];
    self.callBannerLabel.frame = NSMakeRect(16, 118, 488, 72);
    self.callBannerLabel.font = [NSFont monospacedSystemFontOfSize:12.0 weight:NSFontWeightMedium];
    [cv addSubview:self.callBannerLabel];

    NSArray<NSArray<NSString *> *> *btns = @[
      @[ @"Join", @"join" ], @[ @"Leave", @"leave" ], @[ @"Mute", @"toggle_mute" ],
      @[ @"Deafen", @"toggle_deafen" ], @[ @"Cam", @"toggle_camera" ],
      @[ @"Screen", @"toggle_screen" ], @[ @"Rekey", @"ratchet" ], @[ @"HD 720p", @"sim_f" ]
    ];
    for (NSUInteger i = 0; i < btns.count; ++i) {
      CGFloat col = (CGFloat)(i % 4u);
      CGFloat row = (CGFloat)(i / 4u);
      NSButton *b = [NSButton buttonWithTitle:btns[i][0]
                                       target:self
                                       action:@selector(onCallWindowAction:)];
      b.identifier = btns[i][1];
      b.frame = NSMakeRect(16.0 + col * 122.0, 62.0 - row * 38.0, 114.0, 28.0);
      [cv addSubview:b];
    }
  }
  [self refreshCallWindow];
  [self.callPanel makeKeyAndOrderFront:nil];
}

- (void)refreshPrefsPanel {
  if (!self.prefsLabel)
    return;
  const char *raw = pchat_ios_human_summary("preferences");
  self.prefsLabel.stringValue = raw ? [NSString stringWithUTF8String:raw] : @"";
}

- (void)onPrefsAction:(NSButton *)sender {
  NSString *act = sender.identifier ?: @"";
  if ([act isEqualToString:@"exif"])
    (void)pchat_ios_preferences_set("strip_exif", "toggle");
  else if ([act isEqualToString:@"dnd"])
    (void)pchat_ios_preferences_set("dnd", "toggle");
  else if ([act isEqualToString:@"block_unv"])
    (void)pchat_ios_preferences_set("block_unverified", "toggle");
  else if ([act isEqualToString:@"rr_priv"])
    (void)pchat_ios_preferences_set("read_receipt_mode", "private");
  else if ([act isEqualToString:@"rr_off"])
    (void)pchat_ios_preferences_set("read_receipt_mode", "off");
  else if ([act isEqualToString:@"km_vim"])
    (void)pchat_ios_preferences_set("keymap", "vim");
  else if ([act isEqualToString:@"theme"])
    (void)pchat_ios_preferences_set("surface_mode", "oled");
  else if ([act isEqualToString:@"lang"])
    (void)pchat_ios_cycle_language();
  else if ([act isEqualToString:@"push_up"])
    (void)pchat_ios_preferences_set("push_provider", "unifiedpush");
  else if ([act isEqualToString:@"push_gw"])
    (void)pchat_ios_preferences_set("push_provider", "matrix-gateway");
  else if ([act isEqualToString:@"nonfree_push"])
    (void)pchat_ios_preferences_set("allow_nonfree_push", "toggle");
  else if ([act isEqualToString:@"save"])
    (void)pchat_ios_save_session(pchat_mac_session_path().UTF8String, kPChatMacVaultKey);
  [self refreshPrefsPanel];
  [self refreshUI];
}

- (void)onOpenPreferences:(id)sender {
  (void)sender;
  if (!self.prefsPanel) {
    self.prefsPanel = [[NSPanel alloc]
        initWithContentRect:NSMakeRect(280, 220, 540, 276)
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    self.prefsPanel.title = @"Preferences & Privacy (Appearance / E2EE / UnifiedPush / Locales)";
    NSView *cv = self.prefsPanel.contentView;
    self.prefsLabel = [NSTextField wrappingLabelWithString:@""];
    self.prefsLabel.frame = NSMakeRect(16, 154, 508, 106);
    self.prefsLabel.font = [NSFont monospacedSystemFontOfSize:11.0 weight:NSFontWeightRegular];
    [cv addSubview:self.prefsLabel];

    NSArray<NSArray<NSString *> *> *btns = @[
      @[ @"EXIF Strip", @"exif" ], @[ @"Toggle DND", @"dnd" ], @[ @"Block Unver.", @"block_unv" ],
      @[ @"RR Private", @"rr_priv" ], @[ @"RR Off", @"rr_off" ], @[ @"Vim Keymap", @"km_vim" ],
      @[ @"Cycle Theme", @"theme" ], @[ @"Language", @"lang" ],
      @[ @"UnifiedPush", @"push_up" ], @[ @"Push Gateway", @"push_gw" ],
      @[ @"Non-Free Push", @"nonfree_push" ], @[ @"Save Vault", @"save" ]
    ];
    for (NSUInteger i = 0; i < btns.count; ++i) {
      CGFloat col = (CGFloat)(i % 4u);
      CGFloat row = (CGFloat)(i / 4u);
      NSButton *b = [NSButton buttonWithTitle:btns[i][0]
                                       target:self
                                       action:@selector(onPrefsAction:)];
      b.identifier = btns[i][1];
      b.frame = NSMakeRect(16.0 + col * 128.0, 106.0 - row * 38.0, 120.0, 28.0);
      [cv addSubview:b];
    }
  }
  [self refreshPrefsPanel];
  [self.prefsPanel makeKeyAndOrderFront:nil];
}

- (void)onJumpToLatest:(id)sender {
  (void)sender;
  int lastRow = pchat_ios_jump_to_latest();
  self.forceScrollBottom = YES;
  [self refreshUI];
  if (lastRow >= 0 && lastRow < self.timelineTable.numberOfRows)
    [self.timelineTable scrollRowToVisible:(NSInteger)lastRow];
}

- (void)onBubbleHitlApprove:(NSButton *)sender {
  (void)pchat_ios_bubble_action((size_t)MAX(0, sender.tag), "hitl_approve");
  [self refreshUI];
}

- (void)onBubbleHitlAlways:(NSButton *)sender {
  (void)pchat_ios_bubble_action((size_t)MAX(0, sender.tag), "hitl_always");
  [self refreshUI];
}

- (void)onBubbleHitlDeny:(NSButton *)sender {
  (void)pchat_ios_bubble_action((size_t)MAX(0, sender.tag), "hitl_deny");
  [self refreshUI];
}

- (void)onBubbleDiffApply:(NSButton *)sender {
  (void)pchat_ios_bubble_action((size_t)MAX(0, sender.tag), "diff_apply");
  [self refreshUI];
}

- (void)onBubbleDiffDiscard:(NSButton *)sender {
  (void)pchat_ios_bubble_action((size_t)MAX(0, sender.tag), "diff_discard");
  [self refreshUI];
}

- (void)onCtxViewSource:(id)sender {
  (void)sender;
  NSInteger r = [self activeContextBubbleRow];
  if (r >= 0) {
    const char *src = pchat_ios_bubble_action((size_t)r, "view_source");
    NSAlert *al = [[NSAlert alloc] init];
    al.messageText = @"Matrix Event Source JSON";
    al.informativeText = src ? [NSString stringWithUTF8String:src] : @"{}";
    [al runModal];
  }
}

- (void)onCtxLightbox:(id)sender {
  (void)sender;
  NSInteger r = [self activeContextBubbleRow];
  if (r < 0)
    return;
  NSDictionary *b = [self bubbleDictForRow:r];
  NSString *mxc = [b[@"media_mxc_url"] isKindOfClass:[NSString class]] ? b[@"media_mxc_url"] : @"";
  NSString *fn = [b[@"media_filename"] isKindOfClass:[NSString class]] ? b[@"media_filename"] : mxc;
  NSImage *img = nil;
  if (mxc.length > 0) {
    const char *b64 = pchat_ios_media_bytes_base64(mxc.UTF8String);
    if (b64 && *b64) {
      NSData *rawImg =
          [[NSData alloc] initWithBase64EncodedString:[NSString stringWithUTF8String:b64]
                                              options:NSDataBase64DecodingIgnoreUnknownCharacters];
      if (rawImg)
        img = [[NSImage alloc] initWithData:rawImg];
    }
  }
  self.lightboxPanel = [[NSPanel alloc]
      initWithContentRect:NSMakeRect(220, 180, 520, 420)
                styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                           NSWindowStyleMaskResizable)
                  backing:NSBackingStoreBuffered
                    defer:NO];
  self.lightboxPanel.title =
      fn.length > 0 ? [NSString stringWithFormat:@"Media Lightbox -- %@", fn] : @"Media Lightbox";
  if (img) {
    NSImageView *iv = [[NSImageView alloc] initWithFrame:NSMakeRect(16, 16, 488, 388)];
    iv.image = img;
    iv.imageScaling = NSImageScaleProportionallyUpOrDown;
    iv.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [self.lightboxPanel.contentView addSubview:iv];
  } else {
    NSTextField *lbl = [NSTextField labelWithString:@"No cached image attached to this event."];
    lbl.frame = NSMakeRect(24, 190, 472, 28);
    lbl.alignment = NSTextAlignmentCenter;
    [self.lightboxPanel.contentView addSubview:lbl];
  }
  [self.lightboxPanel makeKeyAndOrderFront:nil];
}

- (void)onCtxRedact:(id)sender {
  (void)sender;
  NSInteger r = [self activeContextBubbleRow];
  if (r >= 0) {
    (void)pchat_ios_bubble_action((size_t)r, "redact");
    [self refreshUI];
  }
}

- (void)reloadSearchHits {
  NSString *q = self.searchField.stringValue ?: @"";
  int allRooms = (self.searchAllCheck && self.searchAllCheck.state == NSControlStateValueOn) ? 1 : 0;
  const char *raw = pchat_ios_search_global_json(q.UTF8String, allRooms);
  NSData *d = raw ? [NSData dataWithBytes:raw length:strlen(raw)] : nil;
  id obj = d ? [NSJSONSerialization JSONObjectWithData:d options:0 error:nil] : nil;
  NSDictionary *doc = [obj isKindOfClass:[NSDictionary class]] ? (NSDictionary *)obj : @{};
  self.searchHits = [doc[@"hits"] isKindOfClass:[NSArray class]] ? doc[@"hits"] : @[];
  [self.searchTable reloadData];
}

- (void)onSearchToggleScope:(id)sender {
  (void)sender;
  [self reloadSearchHits];
}

- (void)onSearchJumpHit:(id)sender {
  (void)sender;
  NSInteger sel = self.searchTable.selectedRow;
  if (sel < 0 && self.searchHits.count > 0)
    sel = 0;
  if (sel >= 0 && sel < (NSInteger)self.searchHits.count) {
    NSDictionary *hit = self.searchHits[(NSUInteger)sel];
    NSInteger bidx = [hit[@"bubble_index"] integerValue];
    if (bidx >= 0 && bidx < self.timelineTable.numberOfRows) {
      [self.timelineTable selectRowIndexes:[NSIndexSet indexSetWithIndex:(NSUInteger)bidx]
                      byExtendingSelection:NO];
      [self.timelineTable scrollRowToVisible:bidx];
    }
  }
}

- (void)onSearchGlobal:(id)sender {
  (void)sender;
  if (!self.searchPanel) {
    self.searchPanel = [[NSPanel alloc]
        initWithContentRect:NSMakeRect(280, 230, 560, 360)
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                             NSWindowStyleMaskResizable)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    self.searchPanel.title = @"Live Search & Jump (Active Room or All Rooms | Cmd+F)";
    self.searchPanel.releasedWhenClosed = NO;
    NSView *cv = self.searchPanel.contentView;

    self.searchField = [[NSTextField alloc] initWithFrame:NSMakeRect(14, 316, 332, 28)];
    self.searchField.placeholderString = @"Search text, sender:, has:media, has:poll, has:code...";
    self.searchField.delegate = self;
    self.searchField.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [cv addSubview:self.searchField];

    self.searchAllCheck = [NSButton checkboxWithTitle:@"All Rooms"
                                               target:self
                                               action:@selector(onSearchToggleScope:)];
    self.searchAllCheck.frame = NSMakeRect(354, 320, 96, 20);
    self.searchAllCheck.autoresizingMask = NSViewMinXMargin | NSViewMinYMargin;
    [cv addSubview:self.searchAllCheck];

    NSButton *jmpBtn = [NSButton buttonWithTitle:@"Jump" target:self action:@selector(onSearchJumpHit:)];
    jmpBtn.frame = NSMakeRect(458, 316, 88, 28);
    jmpBtn.autoresizingMask = NSViewMinXMargin | NSViewMinYMargin;
    [cv addSubview:jmpBtn];

    NSScrollView *sc = [[NSScrollView alloc] initWithFrame:NSMakeRect(14, 14, 532, 292)];
    sc.hasVerticalScroller = YES;
    sc.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.searchTable = [[NSTableView alloc] initWithFrame:sc.bounds];
    NSTableColumn *col = [[NSTableColumn alloc] initWithIdentifier:@"srch"];
    col.width = 516;
    [self.searchTable addTableColumn:col];
    self.searchTable.headerView = nil;
    self.searchTable.dataSource = self;
    self.searchTable.delegate = self;
    self.searchTable.doubleAction = @selector(onSearchJumpHit:);
    self.searchTable.target = self;
    sc.documentView = self.searchTable;
    [cv addSubview:sc];
  }
  [self reloadSearchHits];
  [self.searchPanel makeKeyAndOrderFront:nil];
  [self.searchPanel makeFirstResponder:self.searchField];
}

- (void)refreshPinnedMembersPanel {
  if (!self.pinnedMembersLabel)
    return;
  const char *summary = pchat_ios_human_summary("pinned_members");
  self.pinnedMembersLabel.stringValue =
      [NSString stringWithUTF8String:(summary && *summary) ? summary : ""];
}

- (void)onPinnedMembersAction:(NSButton *)sender {
  NSString *act = sender.identifier ?: @"";
  NSString *target = self.memberTargetField.stringValue.length > 0
                         ? self.memberTargetField.stringValue
                         : @"@peer:matrix.org";
  if ([act isEqualToString:@"cycle"]) {
    (void)pchat_ios_pinned_bar_action("cycle", "");
  } else if ([act isEqualToString:@"unpin"]) {
    (void)pchat_ios_pinned_bar_action("unpin", "");
  } else if ([act isEqualToString:@"verify_sas"] || [act isEqualToString:@"kick"] ||
             [act isEqualToString:@"ban"]) {
    (void)pchat_ios_member_action(target.UTF8String, act.UTF8String);
  }
  [self refreshPinnedMembersPanel];
  [self refreshUI];
}

- (void)onPinnedAndMembers:(id)sender {
  (void)sender;
  if (!self.pinnedMembersPanel) {
    self.pinnedMembersPanel = [[NSPanel alloc]
        initWithContentRect:NSMakeRect(270, 220, 560, 310)
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    self.pinnedMembersPanel.title = @"Pinned Messages & Room Members Moderation (Cmd+I)";
    self.pinnedMembersPanel.releasedWhenClosed = NO;
    NSView *cv = self.pinnedMembersPanel.contentView;

    self.pinnedMembersLabel = [NSTextField wrappingLabelWithString:@""];
    self.pinnedMembersLabel.frame = NSMakeRect(16, 134, 528, 160);
    self.pinnedMembersLabel.font =
        [NSFont monospacedSystemFontOfSize:11.0 weight:NSFontWeightRegular];
    [cv addSubview:self.pinnedMembersLabel];

    self.memberTargetField = [[NSTextField alloc] initWithFrame:NSMakeRect(16, 94, 528, 26)];
    self.memberTargetField.stringValue = @"@peer:matrix.org";
    self.memberTargetField.placeholderString = @"Target Matrix User ID (e.g. @peer:matrix.org)";
    [cv addSubview:self.memberTargetField];

    NSArray<NSArray<NSString *> *> *btns = @[
      @[ @"Cycle Pin", @"cycle" ], @[ @"Unpin Current", @"unpin" ],
      @[ @"Verify SAS", @"verify_sas" ], @[ @"Kick User", @"kick" ], @[ @"Ban User", @"ban" ]
    ];
    for (NSUInteger i = 0; i < btns.count; ++i) {
      NSButton *b = [NSButton buttonWithTitle:btns[i][0]
                                       target:self
                                       action:@selector(onPinnedMembersAction:)];
      b.identifier = btns[i][1];
      b.frame = NSMakeRect(16.0 + (CGFloat)i * 106.0, 44.0, 100.0, 28.0);
      [cv addSubview:b];
    }
  }
  [self refreshPinnedMembersPanel];
  [self.pinnedMembersPanel makeKeyAndOrderFront:nil];
}

- (NSDictionary *)bubbleDictForRow:(NSInteger)row {
  const char *raw = pchat_ios_bubble_json((size_t)row);
  NSData *d = raw ? [NSData dataWithBytes:raw length:strlen(raw)] : nil;
  id obj = d ? [NSJSONSerialization JSONObjectWithData:d options:0 error:nil] : nil;
  return [obj isKindOfClass:[NSDictionary class]] ? (NSDictionary *)obj : @{};
}

- (NSInteger)numberOfRowsInTableView:(NSTableView *)tableView {
  if (tableView == self.paletteTable)
    return (NSInteger)self.paletteHits.count;
  if (tableView == self.searchTable)
    return (NSInteger)self.searchHits.count;
  if (tableView == self.timelineTable)
    return (NSInteger)pchat_ios_bubble_count();
  return (NSInteger)pchat_ios_room_count();
}

- (CGFloat)tableView:(NSTableView *)tableView heightOfRow:(NSInteger)row {
  if (tableView == self.paletteTable)
    return 28.0;
  if (tableView == self.searchTable)
    return 36.0;
  if (tableView != self.timelineTable)
    return 54.0;
  NSDictionary *b = [self bubbleDictForRow:row];
  BOOL compact = [b[@"compact"] boolValue];
  NSString *body = [b[@"body"] isKindOfClass:[NSString class]] ? b[@"body"] : @"";
  NSArray *pills = [b[@"reaction_pills"] isKindOfClass:[NSArray class]] ? b[@"reaction_pills"] : @[];
  NSString *mxc = [b[@"media_mxc_url"] isKindOfClass:[NSString class]] ? b[@"media_mxc_url"] : @"";
  NSString *dateDiv =
      [b[@"date_divider"] isKindOfClass:[NSString class]] ? b[@"date_divider"] : @"";
  BOOL unreadDiv = [b[@"unread_divider_before"] boolValue];
  CGFloat lines = (CGFloat)MAX(1, (NSInteger)((body.length + 68) / 68));
  CGFloat h = (compact ? 42.0 : 62.0) + (lines - 1.0) * 18.0;
  if (dateDiv.length > 0)
    h += 22.0;
  if (unreadDiv)
    h += 20.0;
  if (pills.count > 0 || [b[@"thread_reply_count"] integerValue] > 0)
    h += 18.0;
  if (mxc.length > 0)
    h += 72.0;
  if ([b[@"is_poll"] boolValue]) {
    NSArray *popts = [b[@"poll_options"] isKindOfClass:[NSArray class]] ? b[@"poll_options"] : @[];
    h += (CGFloat)MIN((NSUInteger)3, popts.count) * 24.0 + 8.0;
  }
  if ([b[@"is_agent"] boolValue])
    h += 22.0;
  if ([b[@"is_voice_note"] boolValue])
    h += 28.0;
  if ([b[@"has_pending_hitl"] boolValue])
    h += 30.0;
  if ([b[@"has_diff_card"] boolValue]) {
    NSArray *dlines = [b[@"diff_lines"] isKindOfClass:[NSArray class]] ? b[@"diff_lines"] : @[];
    h += 32.0 + (CGFloat)MIN((NSUInteger)6, dlines.count) * 14.0;
  }
  NSString *repSnip =
      [b[@"reply_preview_snippet"] isKindOfClass:[NSString class]] ? b[@"reply_preview_snippet"] : @"";
  if (repSnip.length > 0)
    h += 28.0;
  return MIN(h, 520.0);
}

- (NSView *)tableView:(NSTableView *)tableView
    viewForTableColumn:(NSTableColumn *)tableColumn
                   row:(NSInteger)row {
  if (tableView == self.paletteTable) {
    NSDictionary *h =
        (row >= 0 && row < (NSInteger)self.paletteHits.count) ? self.paletteHits[(NSUInteger)row] : @{};
    NSString *line = [NSString stringWithFormat:@"[%@]  %@", h[@"kind"] ?: @"",
                                                h[@"title"] ?: h[@"id"] ?: @""];
    NSTextField *tf = [NSTextField labelWithString:line];
    tf.font = [NSFont systemFontOfSize:12.5 weight:NSFontWeightMedium];
    tf.lineBreakMode = NSLineBreakByTruncatingTail;
    return tf;
  }
  if (tableView == self.searchTable) {
    NSDictionary *h =
        (row >= 0 && row < (NSInteger)self.searchHits.count) ? self.searchHits[(NSUInteger)row] : @{};
    NSString *line = [NSString stringWithFormat:@"[#%@] %@: %@", h[@"bubble_index"] ?: @0,
                                                h[@"sender"] ?: @"", h[@"snippet"] ?: @""];
    NSTextField *tf = [NSTextField labelWithString:line];
    tf.font = [NSFont systemFontOfSize:12.0];
    tf.lineBreakMode = NSLineBreakByTruncatingTail;
    return tf;
  }
  if (tableView != self.timelineTable) {
    pchat_ios_palette pal = pchat_ios_current_palette();
    CGFloat colW = MAX(190.0, tableColumn.width);
    NSView *rcell = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, colW, 54.0)];
    rcell.wantsLayer = YES;
    const char *raw = pchat_ios_room_row_json((size_t)row);
    NSData *d = raw ? [NSData dataWithBytes:raw length:strlen(raw)] : nil;
    id obj = d ? [NSJSONSerialization JSONObjectWithData:d options:0 error:nil] : nil;
    NSDictionary *r = [obj isKindOfClass:[NSDictionary class]] ? (NSDictionary *)obj : @{};
    NSString *rname = [r[@"name"] isKindOfClass:[NSString class]] ? r[@"name"] : @"Room";
    NSString *initStr =
        [r[@"avatar_initials"] isKindOfClass:[NSString class]] ? r[@"avatar_initials"] : @"?";
    NSString *preview =
        [r[@"last_preview"] isKindOfClass:[NSString class]] ? r[@"last_preview"] : @"";
    NSString *timeStr = [r[@"time_hhmm"] isKindOfClass:[NSString class]] ? r[@"time_hhmm"] : @"";
    BOOL enc = [r[@"encrypted"] boolValue];
    NSInteger unread = [r[@"unread_count"] integerValue];
    uint32_t avArgb = (uint32_t)[r[@"avatar_argb"] unsignedLongLongValue];
    if (avArgb == 0)
      avArgb = pal.accent;

    NSView *av = [[NSView alloc] initWithFrame:NSMakeRect(8.0, 10.0, 34.0, 34.0)];
    av.wantsLayer = YES;
    av.layer.cornerRadius = 17.0;
    av.layer.backgroundColor = pchat_mac_color(avArgb).CGColor;
    NSTextField *avLbl = [NSTextField labelWithString:initStr];
    avLbl.font = [NSFont boldSystemFontOfSize:12.0];
    avLbl.textColor = [NSColor whiteColor];
    avLbl.alignment = NSTextAlignmentCenter;
    avLbl.frame = NSMakeRect(0, 8.0, 34.0, 18.0);
    [av addSubview:avLbl];
    [rcell addSubview:av];

    NSString *titleTxt = enc ? [NSString stringWithFormat:@"%@ [E2EE]", rname] : rname;
    NSTextField *nameLbl = [NSTextField labelWithString:titleTxt];
    nameLbl.font = [NSFont systemFontOfSize:13.0 weight:NSFontWeightSemibold];
    nameLbl.textColor = pchat_mac_color(pal.text_primary);
    nameLbl.lineBreakMode = NSLineBreakByTruncatingTail;
    nameLbl.frame = NSMakeRect(48.0, 29.0, MAX(80.0, colW - 96.0), 18.0);
    nameLbl.autoresizingMask = NSViewWidthSizable;
    [rcell addSubview:nameLbl];

    if (timeStr.length > 0) {
      NSTextField *tLbl = [NSTextField labelWithString:timeStr];
      tLbl.font = [NSFont systemFontOfSize:10.5];
      tLbl.textColor = pchat_mac_color(pal.text_secondary);
      tLbl.alignment = NSTextAlignmentRight;
      tLbl.frame = NSMakeRect(colW - 44.0, 30.0, 38.0, 15.0);
      tLbl.autoresizingMask = NSViewMinXMargin;
      [rcell addSubview:tLbl];
    }

    if ([r[@"has_draft"] boolValue])
      preview = [@"Draft: " stringByAppendingString:preview];
    NSTextField *prevLbl = [NSTextField labelWithString:preview.length > 0 ? preview : @"No messages yet"];
    prevLbl.font = [NSFont systemFontOfSize:11.5];
    prevLbl.textColor = pchat_mac_color(pal.text_secondary);
    prevLbl.lineBreakMode = NSLineBreakByTruncatingTail;
    prevLbl.frame = NSMakeRect(48.0, 9.0, MAX(70.0, colW - (unread > 0 ? 86.0 : 56.0)), 16.0);
    prevLbl.autoresizingMask = NSViewWidthSizable;
    [rcell addSubview:prevLbl];

    if (unread > 0) {
      NSView *badge = [[NSView alloc] initWithFrame:NSMakeRect(colW - 34.0, 8.0, 28.0, 18.0)];
      badge.wantsLayer = YES;
      badge.layer.cornerRadius = 9.0;
      badge.layer.backgroundColor = pchat_mac_color(pal.accent).CGColor;
      badge.autoresizingMask = NSViewMinXMargin;
      NSTextField *uLbl = [NSTextField labelWithString:[NSString stringWithFormat:@"%ld", (long)unread]];
      uLbl.font = [NSFont boldSystemFontOfSize:10.5];
      uLbl.textColor = [NSColor blackColor];
      uLbl.alignment = NSTextAlignmentCenter;
      uLbl.frame = NSMakeRect(0, 1.0, 28.0, 15.0);
      [badge addSubview:uLbl];
      [rcell addSubview:badge];
    }
    return rcell;
  }

  pchat_ios_palette pal = pchat_ios_current_palette();
  NSDictionary *b = [self bubbleDictForRow:row];
  CGFloat rowH = [self tableView:tableView heightOfRow:row];
  CGFloat colW = MAX(320.0, tableColumn.width);
  PChatHoverView *cell = [[PChatHoverView alloc] initWithFrame:NSMakeRect(0, 0, colW, rowH)];
  cell.wantsLayer = YES;

  NSString *dateDiv =
      [b[@"date_divider"] isKindOfClass:[NSString class]] ? b[@"date_divider"] : @"";
  BOOL unreadDiv = [b[@"unread_divider_before"] boolValue];
  CGFloat topOffset = 0.0;
  if (dateDiv.length > 0) {
    NSTextField *dLbl =
        [NSTextField labelWithString:[NSString stringWithFormat:@"--- %@ ---", dateDiv]];
    dLbl.font = [NSFont boldSystemFontOfSize:11.0];
    dLbl.textColor = pchat_mac_color(pal.text_secondary);
    dLbl.alignment = NSTextAlignmentCenter;
    dLbl.frame = NSMakeRect(16.0, rowH - 20.0, MAX(120.0, colW - 32.0), 16.0);
    dLbl.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [cell addSubview:dLbl];
    topOffset += 22.0;
  }
  if (unreadDiv) {
    NSTextField *uDiv = [NSTextField labelWithString:@"--- New Messages ---"];
    uDiv.font = [NSFont boldSystemFontOfSize:11.0];
    uDiv.textColor = pchat_mac_color(pal.accent);
    uDiv.alignment = NSTextAlignmentCenter;
    uDiv.frame = NSMakeRect(16.0, rowH - topOffset - 18.0, MAX(120.0, colW - 32.0), 16.0);
    uDiv.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [cell addSubview:uDiv];
    topOffset += 20.0;
  }
  CGFloat effRowH = MAX(36.0, rowH - topOffset);

  BOOL outgoing = [b[@"outgoing"] boolValue];
  BOOL compact = [b[@"compact"] boolValue];
  NSInteger shieldLvl = [b[@"shield_level"] integerValue];
  uint32_t avArgb = (uint32_t)[b[@"avatar_argb"] unsignedLongLongValue];
  if (avArgb == 0)
    avArgb = pal.accent;

  if (!compact) {
    NSView *av = [[NSView alloc] initWithFrame:NSMakeRect(10.0, effRowH - 36.0, 30.0, 30.0)];
    av.wantsLayer = YES;
    av.layer.cornerRadius = 15.0;
    av.layer.backgroundColor = pchat_mac_color(avArgb).CGColor;
    NSString *initStr = [b[@"avatar_initials"] isKindOfClass:[NSString class]] ? b[@"avatar_initials"] : @"?";
    NSTextField *avLbl = [NSTextField labelWithString:initStr];
    avLbl.font = [NSFont boldSystemFontOfSize:11.5];
    avLbl.textColor = [NSColor whiteColor];
    avLbl.alignment = NSTextAlignmentCenter;
    avLbl.frame = NSMakeRect(0, 6.0, 30.0, 18.0);
    [av addSubview:avLbl];
    [cell addSubview:av];
  }

  CGFloat bx = outgoing ? 90.0 : 48.0;
  CGFloat bw = MAX(220.0, colW - bx - 16.0);
  NSView *bubble = [[NSView alloc] initWithFrame:NSMakeRect(bx, 4.0, bw, MAX(32.0, effRowH - 8.0))];
  bubble.wantsLayer = YES;
  bubble.layer.cornerRadius = 10.0;
  bubble.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
  bubble.layer.backgroundColor =
      outgoing ? [pchat_mac_color(pal.accent) colorWithAlphaComponent:0.18].CGColor
               : pchat_mac_color(pal.surface_raised).CGColor;
  [cell addSubview:bubble];

  NSString *sender = [b[@"sender_display_name"] isKindOfClass:[NSString class]]
                         ? b[@"sender_display_name"]
                         : @"";
  NSString *shield = [b[@"shield_badge"] isKindOfClass:[NSString class]] ? b[@"shield_badge"] : @"";
  NSString *deliv = [b[@"delivery_badge"] isKindOfClass:[NSString class]] ? b[@"delivery_badge"] : @"";
  NSString *timeStr = [b[@"time_hhmm"] isKindOfClass:[NSString class]] ? b[@"time_hhmm"] : @"";
  BOOL edited = [b[@"edited"] boolValue];
  NSString *hdr = compact
                      ? [NSString stringWithFormat:@"%@%@%@%@", timeStr.length ? [timeStr stringByAppendingString:@" "] : @"",
                                                   shield, edited ? @" (edited)" : @"",
                                                   deliv.length ? [@" " stringByAppendingString:deliv] : @""]
                      : [NSString stringWithFormat:@"%@  %@%@%@%@", sender,
                                                   timeStr.length ? [timeStr stringByAppendingString:@" "] : @"",
                                                   shield, edited ? @" (edited)" : @"",
                                                   deliv.length ? [@" " stringByAppendingString:deliv] : @""];
  NSTextField *hdrLbl = [NSTextField labelWithString:hdr];
  hdrLbl.font = [NSFont boldSystemFontOfSize:11.5];
  if (shieldLvl == 2)
    hdrLbl.textColor = [NSColor systemRedColor];
  else if (shieldLvl == 0)
    hdrLbl.textColor = pchat_mac_color(pal.thought_green);
  else
    hdrLbl.textColor = outgoing ? pchat_mac_color(pal.accent) : pchat_mac_color(avArgb);
  hdrLbl.frame = NSMakeRect(10.0, bubble.frame.size.height - 22.0, MAX(120.0, bw - 146.0), 17.0);
  hdrLbl.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
  [bubble addSubview:hdrLbl];

  // M355: Hover-reveal pill bar in Clean mode, always-on in Pro/Agent.
  const char *uimNow = pchat_ios_ui_mode();
  const BOOL cleanMode = (!uimNow || strcmp(uimNow, "clean") == 0);
  const CGFloat pillW = 196.0;
  NSView *pillBar = [[NSView alloc] initWithFrame:NSMakeRect(
      MAX(8.0, bw - pillW - 8.0), bubble.frame.size.height - 24.0, pillW, 20.0)];
  pillBar.autoresizingMask = NSViewMinXMargin | NSViewMinYMargin;
  [bubble addSubview:pillBar];

  NSArray<NSString *> *quickTitles = @[
    @"+1", @"\U0001F44D", @"\U0001F525", @"\U0001F440"
  ];
  for (NSUInteger qi = 0; qi < quickTitles.count; ++qi) {
    NSButton *qb = [NSButton buttonWithTitle:quickTitles[qi]
                                      target:self
                                      action:@selector(onBubbleReactKey:)];
    qb.tag = row;
    qb.identifier = [@"react:" stringByAppendingString:quickTitles[qi]];
    qb.bezelStyle = NSBezelStyleInline;
    qb.frame = NSMakeRect((CGFloat)qi * 26.0, 0.0, 24.0, 20.0);
    [pillBar addSubview:qb];
  }

  NSButton *repBtn = [NSButton buttonWithTitle:@"Reply" target:self action:@selector(onBubbleReply:)];
  repBtn.tag = row;
  repBtn.bezelStyle = NSBezelStyleInline;
  repBtn.frame = NSMakeRect(110.0, 0.0, 48.0, 20.0);
  [pillBar addSubview:repBtn];

  NSButton *thrBtn = [NSButton buttonWithTitle:@"Thr" target:self action:@selector(onBubbleThread:)];
  thrBtn.tag = row;
  thrBtn.bezelStyle = NSBezelStyleInline;
  thrBtn.frame = NSMakeRect(160.0, 0.0, 34.0, 20.0);
  [pillBar addSubview:thrBtn];

  pillBar.hidden = cleanMode;
  __weak NSView *weakPillBar = pillBar;
  cell.onHoverChange = ^(BOOL inside) {
    weakPillBar.hidden = cleanMode ? !inside : NO;
  };

  // Optional structured Reply Quote Bar with vertical accent stripe under header.
  NSString *repSender =
      [b[@"reply_preview_sender"] isKindOfClass:[NSString class]] ? b[@"reply_preview_sender"] : @"";
  NSString *repSnip =
      [b[@"reply_preview_snippet"] isKindOfClass:[NSString class]] ? b[@"reply_preview_snippet"] : @"";
  CGFloat quoteH = (repSnip.length > 0) ? 26.0 : 0.0;
  if (quoteH > 0.0) {
    CGFloat qy = bubble.frame.size.height - 24.0 - quoteH;
    NSView *qBar = [[NSView alloc] initWithFrame:NSMakeRect(10.0, qy + 2.0, 3.0, quoteH - 4.0)];
    qBar.wantsLayer = YES;
    qBar.layer.cornerRadius = 1.5;
    qBar.layer.backgroundColor = pchat_mac_color(pal.accent).CGColor;
    qBar.autoresizingMask = NSViewMinYMargin;
    [bubble addSubview:qBar];
    NSTextField *qLbl = [NSTextField
        labelWithString:[NSString stringWithFormat:@"%@: %@", repSender.length ? repSender : @"Reply",
                                                   repSnip]];
    qLbl.font = [NSFont systemFontOfSize:11.0];
    qLbl.textColor = pchat_mac_color(pal.text_secondary);
    qLbl.lineBreakMode = NSLineBreakByTruncatingTail;
    qLbl.frame = NSMakeRect(18.0, qy + 4.0, MAX(120.0, bw - 28.0), 18.0);
    qLbl.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [bubble addSubview:qLbl];
  }

  // Strictly stacked bottom-up layout (zero overlap between Diff Card, HITL, Reactions, Media, Poll & Body!).
  CGFloat curY = 4.0;
  if ([b[@"has_diff_card"] boolValue]) {
    NSArray *dlines = [b[@"diff_lines"] isKindOfClass:[NSArray class]] ? b[@"diff_lines"] : @[];
    NSUInteger showLines = MIN((NSUInteger)6, dlines.count);
    CGFloat cardH = 26.0 + (CGFloat)showLines * 14.0;
    NSView *dCard = [[NSView alloc] initWithFrame:NSMakeRect(8.0, curY, MAX(160.0, bw - 16.0), cardH)];
    dCard.wantsLayer = YES;
    dCard.layer.cornerRadius = 6.0;
    dCard.layer.backgroundColor = pchat_mac_color(pal.toolbar).CGColor;
    dCard.autoresizingMask = NSViewWidthSizable;
    [bubble addSubview:dCard];

    NSString *fp = [b[@"diff_file_path"] isKindOfClass:[NSString class]] ? b[@"diff_file_path"] : @"patch";
    NSString *dst = [b[@"diff_status"] isKindOfClass:[NSString class]] ? b[@"diff_status"] : @"pending";
    NSInteger addN = [b[@"diff_added_lines"] integerValue];
    NSInteger remN = [b[@"diff_removed_lines"] integerValue];
    NSString *info = [NSString stringWithFormat:@"%@  +%ld / -%ld  [%@]", fp, (long)addN, (long)remN, dst];
    NSTextField *dLbl = [NSTextField labelWithString:info];
    dLbl.font = [NSFont monospacedSystemFontOfSize:10.5 weight:NSFontWeightSemibold];
    dLbl.textColor = [dst isEqualToString:@"blocked"] ? [NSColor systemRedColor] : pchat_mac_color(pal.thought_green);
    dLbl.frame = NSMakeRect(8.0, cardH - 20.0, MAX(100.0, dCard.frame.size.width - 178.0), 16.0);
    dLbl.autoresizingMask = NSViewWidthSizable;
    [dCard addSubview:dLbl];

    NSButton *apBtn = [NSButton buttonWithTitle:@"Apply"
                                         target:self
                                         action:@selector(onBubbleDiffApply:)];
    apBtn.tag = row;
    apBtn.bezelStyle = NSBezelStyleInline;
    apBtn.frame = NSMakeRect(dCard.frame.size.width - 158.0, cardH - 22.0, 68.0, 18.0);
    apBtn.autoresizingMask = NSViewMinXMargin;
    [dCard addSubview:apBtn];

    NSButton *dsBtn = [NSButton buttonWithTitle:@"Rollback"
                                         target:self
                                         action:@selector(onBubbleDiffDiscard:)];
    dsBtn.tag = row;
    dsBtn.bezelStyle = NSBezelStyleInline;
    dsBtn.frame = NSMakeRect(dCard.frame.size.width - 84.0, cardH - 22.0, 76.0, 18.0);
    dsBtn.autoresizingMask = NSViewMinXMargin;
    [dCard addSubview:dsBtn];

    if (showLines > 0) {
      NSMutableAttributedString *diffAttr = [[NSMutableAttributedString alloc] init];
      NSFont *dfont = [NSFont monospacedSystemFontOfSize:10.5 weight:NSFontWeightRegular];
      NSColor *addFg = pchat_mac_color(pal.thought_green);
      NSColor *addBg = [pchat_mac_color(pal.thought_green) colorWithAlphaComponent:0.14];
      NSColor *remFg = [NSColor systemRedColor];
      NSColor *remBg = [[NSColor systemRedColor] colorWithAlphaComponent:0.14];
      NSColor *ctxFg = pchat_mac_color(pal.text_secondary);
      for (NSUInteger di = 0; di < showLines; ++di) {
        NSString *dl = [dlines[di] isKindOfClass:[NSString class]] ? dlines[di] : @"";
        NSString *lineStr = (di + 1u < showLines) ? [dl stringByAppendingString:@"\n"] : dl;
        NSMutableDictionary *a = [@{NSFontAttributeName : dfont, NSForegroundColorAttributeName : ctxFg} mutableCopy];
        if ([dl hasPrefix:@"+"]) {
          a[NSForegroundColorAttributeName] = addFg;
          a[NSBackgroundColorAttributeName] = addBg;
        } else if ([dl hasPrefix:@"-"]) {
          a[NSForegroundColorAttributeName] = remFg;
          a[NSBackgroundColorAttributeName] = remBg;
        }
        [diffAttr appendAttributedString:[[NSAttributedString alloc] initWithString:lineStr attributes:a]];
      }
      NSTextField *codeLbl = [NSTextField wrappingLabelWithString:@""];
      codeLbl.attributedStringValue = diffAttr;
      codeLbl.selectable = YES;
      codeLbl.frame = NSMakeRect(8.0, 3.0, MAX(120.0, dCard.frame.size.width - 16.0), (CGFloat)showLines * 14.0);
      codeLbl.autoresizingMask = NSViewWidthSizable;
      [dCard addSubview:codeLbl];
    }
    curY += cardH + 4.0;
  }

  if ([b[@"has_pending_hitl"] boolValue]) {
    NSButton *appBtn = [NSButton buttonWithTitle:@"Approve Tool"
                                          target:self
                                          action:@selector(onBubbleHitlApprove:)];
    appBtn.tag = row;
    appBtn.bezelStyle = NSBezelStyleInline;
    appBtn.frame = NSMakeRect(10.0, curY, 96.0, 20.0);
    [bubble addSubview:appBtn];
    NSButton *alwBtn = [NSButton buttonWithTitle:@"Always"
                                          target:self
                                          action:@selector(onBubbleHitlAlways:)];
    alwBtn.tag = row;
    alwBtn.bezelStyle = NSBezelStyleInline;
    alwBtn.frame = NSMakeRect(112.0, curY, 66.0, 20.0);
    [bubble addSubview:alwBtn];
    NSButton *denBtn = [NSButton buttonWithTitle:@"Deny"
                                          target:self
                                          action:@selector(onBubbleHitlDeny:)];
    denBtn.tag = row;
    denBtn.bezelStyle = NSBezelStyleInline;
    denBtn.frame = NSMakeRect(184.0, curY, 58.0, 20.0);
    [bubble addSubview:denBtn];
    curY += 26.0;
  }

  NSArray *pills = [b[@"reaction_pills"] isKindOfClass:[NSArray class]] ? b[@"reaction_pills"] : @[];
  NSInteger thrN = [b[@"thread_reply_count"] integerValue];
  if (pills.count > 0 || thrN > 0) {
    NSMutableString *foot = [NSMutableString string];
    for (NSString *p in pills)
      [foot appendFormat:@"[%@] ", p];
    if (thrN > 0)
      [foot appendFormat:@"| %ld thread reply(s)", (long)thrN];
    NSTextField *fLbl = [NSTextField labelWithString:foot];
    fLbl.font = [NSFont boldSystemFontOfSize:11.0];
    fLbl.textColor = pchat_mac_color(pal.accent);
    fLbl.frame = NSMakeRect(10.0, curY, MAX(120.0, bw - 20.0), 16.0);
    [bubble addSubview:fLbl];
    curY += 18.0;
  }

  NSString *mxc = [b[@"media_mxc_url"] isKindOfClass:[NSString class]] ? b[@"media_mxc_url"] : @"";
  if (mxc.length > 0) {
    if ([b[@"is_voice_note"] boolValue]) {
      NSInteger durMs = [b[@"voice_duration_ms"] integerValue];
      NSArray *wf = [b[@"voice_waveform"] isKindOfClass:[NSArray class]] ? b[@"voice_waveform"] : @[];
      NSMutableString *bars = [NSMutableString string];
      for (NSNumber *v in wf) {
        NSInteger iv = v.integerValue;
        [bars appendString:(iv > 750 ? @"#" : (iv > 450 ? @"|" : (iv > 200 ? @":" : @".")))];
      }
      NSString *vt = [NSString stringWithFormat:@"Play Voice %.1fs  [%@]",
                                                (double)durMs / 1000.0,
                                                bars.length > 0 ? bars : @"..:|:||:|.."];
      NSButton *vb = [NSButton buttonWithTitle:vt target:self action:@selector(onBubbleVoicePlay:)];
      vb.tag = row;
      vb.bezelStyle = NSBezelStyleInline;
      vb.frame = NSMakeRect(10.0, curY + 2.0, MAX(180.0, bw - 24.0), 22.0);
      [bubble addSubview:vb];
      curY += 28.0;
    } else {
      const char *b64 = pchat_ios_media_bytes_base64(mxc.UTF8String);
      NSImage *img = nil;
      if (b64 && *b64) {
        NSData *rawImg =
            [[NSData alloc] initWithBase64EncodedString:[NSString stringWithUTF8String:b64]
                                                options:NSDataBase64DecodingIgnoreUnknownCharacters];
        if (rawImg)
          img = [[NSImage alloc] initWithData:rawImg];
      }
      if (img) {
        NSImageView *iv = [[NSImageView alloc] initWithFrame:NSMakeRect(10.0, curY + 2.0, 96.0, 60.0)];
        iv.image = img;
        iv.imageScaling = NSImageScaleProportionallyUpOrDown;
        [bubble addSubview:iv];
        curY += 66.0;
      } else {
        NSString *fn = [b[@"media_filename"] isKindOfClass:[NSString class]] ? b[@"media_filename"] : mxc;
        NSTextField *ml = [NSTextField labelWithString:[NSString stringWithFormat:@"[Media] %@", fn]];
        ml.font = [NSFont systemFontOfSize:11.5];
        ml.textColor = pchat_mac_color(pal.accent);
        ml.frame = NSMakeRect(10.0, curY + 2.0, MAX(120.0, bw - 20.0), 18.0);
        [bubble addSubview:ml];
        curY += 22.0;
      }
    }
  }

  NSArray *pollOpts = [b[@"is_poll"] boolValue] && [b[@"poll_options"] isKindOfClass:[NSArray class]]
                          ? b[@"poll_options"]
                          : @[];
  NSUInteger pollN = MIN((NSUInteger)3, pollOpts.count);
  if (pollN > 0) {
    for (NSUInteger pi = 0; pi < pollN; ++pi) {
      NSDictionary *po = pollOpts[pi];
      if (![po isKindOfClass:[NSDictionary class]])
        continue;
      NSString *oid = [po[@"id"] isKindOfClass:[NSString class]] ? po[@"id"] : @"opt1";
      NSString *olbl = [po[@"label"] isKindOfClass:[NSString class]] ? po[@"label"] : @"Option";
      NSInteger votes = [po[@"votes"] integerValue];
      NSInteger pct = [po[@"pct"] integerValue];
      NSString *title =
          [NSString stringWithFormat:@"Vote: %@  (%ld - %ld%%)", olbl, (long)votes, (long)pct];
      NSButton *pb = [NSButton buttonWithTitle:title
                                        target:self
                                        action:@selector(onBubblePollVote:)];
      pb.tag = row;
      pb.identifier = oid;
      pb.bezelStyle = NSBezelStyleInline;
      pb.frame = NSMakeRect(10.0, curY + (CGFloat)(pollN - 1u - pi) * 24.0,
                            MAX(160.0, bw - 24.0), 20.0);
      [bubble addSubview:pb];
    }
    curY += (CGFloat)pollN * 24.0 + 4.0;
  }

  NSString *body = [b[@"body"] isKindOfClass:[NSString class]] ? b[@"body"] : @"";
  NSArray *richSpans =
      [b[@"rich_spans"] isKindOfClass:[NSArray class]] ? b[@"rich_spans"] : @[];
  NSTextField *bodyLbl = [NSTextField wrappingLabelWithString:body];
  bodyLbl.attributedStringValue = pchat_mac_rich_attributed(richSpans, body, pal);
  bodyLbl.selectable = YES;
  bodyLbl.allowsEditingTextAttributes = YES;
  bodyLbl.frame = NSMakeRect(10.0, curY, MAX(140.0, bw - 20.0),
                             MAX(18.0, bubble.frame.size.height - 28.0 - quoteH - curY));
  bodyLbl.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
  [bubble addSubview:bodyLbl];
  return cell;
}

- (void)tableViewSelectionDidChange:(NSNotification *)notification {
  if (notification.object == self.searchTable) {
    [self onSearchJumpHit:nil];
    return;
  }
  if (notification.object != self.roomTable)
    return;
  NSInteger row = self.roomTable.selectedRow;
  if (row >= 0) {
    pchat_ios_select_room((size_t)row);
    self.forceScrollBottom = YES;
    [self refreshUI];
  }
}

- (void)userNotificationCenter:(UNUserNotificationCenter *)center
       willPresentNotification:(UNNotification *)notification
         withCompletionHandler:(void (^)(UNNotificationPresentationOptions))completionHandler {
  (void)center;
  (void)notification;
  completionHandler(UNNotificationPresentationOptionBanner |
                    UNNotificationPresentationOptionList |
                    UNNotificationPresentationOptionSound);
}

- (void)userNotificationCenter:(UNUserNotificationCenter *)center
    didReceiveNotificationResponse:(UNNotificationResponse *)response
             withCompletionHandler:(void (^)(void))completionHandler {
  (void)center;
  NSDictionary *info = response.notification.request.content.userInfo;
  NSString *rid = [info[@"room_id"] isKindOfClass:[NSString class]] ? info[@"room_id"] : @"";
  if (rid.length > 0) {
    (void)pchat_ios_quick_switch(rid.UTF8String);
    [NSApp activateIgnoringOtherApps:YES];
    [self refreshUI];
  }
  completionHandler();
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
