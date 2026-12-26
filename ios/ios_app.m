// SPDX-License-Identifier: AGPL-3.0-only
// Native iOS/iPadOS 15+ Voyage multi-protocol chat, agentic workspace &
// Progressive Radio host (pure Objective-C UIKit calling pure C++26 engine).
#import <UIKit/UIKit.h>
#include <string.h>
#include "ios_bridge.h"

static NSString *PChatSessionVaultPath(void) {
  NSString *docs =
      NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES).firstObject;
  return [docs stringByAppendingPathComponent:@"pchat_session.pcv1"];
}

static const char *const kPChatLocalVaultKey = "pchat-device-session-v4";

static UIColor *PChatColorFromARGB(uint32_t argb) {
  CGFloat a = ((argb >> 24) & 0xFF) / 255.0;
  CGFloat r = ((argb >> 16) & 0xFF) / 255.0;
  CGFloat g = ((argb >> 8) & 0xFF) / 255.0;
  CGFloat b = (argb & 0xFF) / 255.0;
  return [UIColor colorWithRed:r green:g blue:b alpha:a];
}

@interface PChatViewController
    : UIViewController <UITableViewDataSource, UITableViewDelegate, UITextFieldDelegate>
@property(strong, nonatomic) UIView *topBar;
@property(strong, nonatomic) UILabel *titleLabel;
@property(strong, nonatomic) UILabel *statusLabel;
@property(strong, nonatomic) UIButton *roomsBtn;
@property(strong, nonatomic) UIButton *e2eeBtn;
@property(strong, nonatomic) UIButton *radioToggleBtn;
@property(strong, nonatomic) UIButton *themeBtn;
@property(strong, nonatomic) UIButton *accentBtn;

@property(strong, nonatomic) UITableView *roomTable;
@property(strong, nonatomic) UITextView *timelineView;

@property(strong, nonatomic) UIView *radioCard;
@property(strong, nonatomic) UILabel *radioStationLabel;
@property(strong, nonatomic) UILabel *radioTrackLabel;
@property(strong, nonatomic) UIButton *radioPlayBtn;
@property(strong, nonatomic) NSArray<UIButton *> *radioSecondaryBtns;

@property(strong, nonatomic) UIView *composerBar;
@property(strong, nonatomic) UIButton *findBtn;
@property(strong, nonatomic) UITextField *composerField;
@property(strong, nonatomic) UIButton *sendBtn;

@property(strong, nonatomic) NSLayoutConstraint *sidebarWidthConstraint;
@property(strong, nonatomic) NSLayoutConstraint *radioHeightConstraint;
@property(strong, nonatomic) NSLayoutConstraint *composerBottomConstraint;
@property(strong, nonatomic) NSTimer *pollTimer;
@property(assign, nonatomic) BOOL drawerOpen;
@property(assign, nonatomic) BOOL radioVisible;
@end

@implementation PChatViewController

- (UIButton *)makeChip:(NSString *)title action:(SEL)sel {
  UIButton *b = [UIButton buttonWithType:UIButtonTypeSystem];
  b.translatesAutoresizingMaskIntoConstraints = NO;
  [b setTitle:title forState:UIControlStateNormal];
  b.titleLabel.font = [UIFont boldSystemFontOfSize:12.0];
  b.layer.cornerRadius = 6.0;
  b.contentEdgeInsets = UIEdgeInsetsMake(5.0, 9.0, 5.0, 9.0);
  [b addTarget:self action:sel forControlEvents:UIControlEventTouchUpInside];
  return b;
}

- (void)viewDidLoad {
  [super viewDidLoad];
  pchat_ios_engine_init();
  (void)pchat_ios_restore_session(PChatSessionVaultPath().UTF8String, kPChatLocalVaultKey);
  self.radioVisible = YES;
  self.drawerOpen = NO;

  // Top Voyage chrome bar
  self.topBar = [[UIView alloc] init];
  self.topBar.translatesAutoresizingMaskIntoConstraints = NO;
  [self.view addSubview:self.topBar];

  self.roomsBtn = [self makeChip:@"Chats" action:@selector(onToggleDrawer)];
  self.titleLabel = [[UILabel alloc] init];
  self.titleLabel.translatesAutoresizingMaskIntoConstraints = NO;
  self.titleLabel.text = @"Progressive Chat";
  self.titleLabel.font = [UIFont boldSystemFontOfSize:16.0];

  self.statusLabel = [[UILabel alloc] init];
  self.statusLabel.translatesAutoresizingMaskIntoConstraints = NO;
  self.statusLabel.font = [UIFont monospacedSystemFontOfSize:11.0 weight:UIFontWeightRegular];

  self.e2eeBtn = [self makeChip:@"E2EE" action:@selector(onShowE2EE)];
  self.radioToggleBtn = [self makeChip:@"Radio" action:@selector(onToggleRadioCard)];
  self.themeBtn = [self makeChip:@"Theme" action:@selector(onCycleTheme)];
  self.accentBtn = [self makeChip:@"Accent" action:@selector(onCycleAccent)];

  for (UIView *v in @[
         self.roomsBtn, self.titleLabel, self.statusLabel, self.e2eeBtn, self.radioToggleBtn,
         self.themeBtn, self.accentBtn
       ]) {
    [self.topBar addSubview:v];
  }

  // Rooms sidebar
  self.roomTable = [[UITableView alloc] initWithFrame:CGRectZero style:UITableViewStylePlain];
  self.roomTable.translatesAutoresizingMaskIntoConstraints = NO;
  self.roomTable.dataSource = self;
  self.roomTable.delegate = self;
  self.roomTable.separatorStyle = UITableViewCellSeparatorStyleNone;
  [self.view addSubview:self.roomTable];

  // Live timeline
  self.timelineView = [[UITextView alloc] init];
  self.timelineView.translatesAutoresizingMaskIntoConstraints = NO;
  self.timelineView.editable = NO;
  self.timelineView.font = [UIFont systemFontOfSize:14.5];
  self.timelineView.textContainerInset = UIEdgeInsetsMake(12.0, 12.0, 12.0, 12.0);
  [self.view addSubview:self.timelineView];

  // Compiled-in Progressive Radio Quasi-WM dock with real AVPlayer playback
  self.radioCard = [[UIView alloc] init];
  self.radioCard.translatesAutoresizingMaskIntoConstraints = NO;
  self.radioCard.clipsToBounds = YES;
  [self.view addSubview:self.radioCard];

  self.radioStationLabel = [[UILabel alloc] init];
  self.radioStationLabel.translatesAutoresizingMaskIntoConstraints = NO;
  self.radioStationLabel.font = [UIFont boldSystemFontOfSize:13.0];

  self.radioTrackLabel = [[UILabel alloc] init];
  self.radioTrackLabel.translatesAutoresizingMaskIntoConstraints = NO;
  self.radioTrackLabel.font = [UIFont systemFontOfSize:12.0];

  UIButton *prevBtn = [self makeChip:@"Prev" action:@selector(onRadioPrev)];
  self.radioPlayBtn = [self makeChip:@"Play" action:@selector(onRadioPlayToggle)];
  UIButton *nextBtn = [self makeChip:@"Next" action:@selector(onRadioNext)];
  UIButton *volDownBtn = [self makeChip:@"V-" action:@selector(onRadioVolDown)];
  UIButton *volUpBtn = [self makeChip:@"V+" action:@selector(onRadioVolUp)];
  self.radioSecondaryBtns = @[ prevBtn, nextBtn, volDownBtn, volUpBtn ];

  UIStackView *radioBtns = [[UIStackView alloc]
      initWithArrangedSubviews:@[ prevBtn, self.radioPlayBtn, nextBtn, volDownBtn, volUpBtn ]];
  radioBtns.translatesAutoresizingMaskIntoConstraints = NO;
  radioBtns.axis = UILayoutConstraintAxisHorizontal;
  radioBtns.spacing = 6.0;

  [self.radioCard addSubview:self.radioStationLabel];
  [self.radioCard addSubview:self.radioTrackLabel];
  [self.radioCard addSubview:radioBtns];

  // Voyage Classic Flat Composer
  self.composerBar = [[UIView alloc] init];
  self.composerBar.translatesAutoresizingMaskIntoConstraints = NO;
  [self.view addSubview:self.composerBar];

  self.findBtn = [self makeChip:@"Find" action:@selector(onSearchTimeline)];
  self.composerField = [[UITextField alloc] init];
  self.composerField.translatesAutoresizingMaskIntoConstraints = NO;
  self.composerField.placeholder = @"Message or /help, /login, /dm, /e2ee, /tool, /agent tools...";
  self.composerField.font = [UIFont systemFontOfSize:15.0];
  self.composerField.returnKeyType = UIReturnKeySend;
  self.composerField.autocorrectionType = UITextAutocorrectionTypeNo;
  self.composerField.autocapitalizationType = UITextAutocapitalizationTypeNone;
  self.composerField.delegate = self;

  self.sendBtn = [self makeChip:@"Send" action:@selector(onSendTapped)];
  [self.composerBar addSubview:self.findBtn];
  [self.composerBar addSubview:self.composerField];
  [self.composerBar addSubview:self.sendBtn];

  UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
  self.sidebarWidthConstraint = [self.roomTable.widthAnchor constraintEqualToConstant:0.0];
  self.radioHeightConstraint = [self.radioCard.heightAnchor constraintEqualToConstant:68.0];
  self.composerBottomConstraint =
      [self.composerBar.bottomAnchor constraintEqualToAnchor:safe.bottomAnchor];

  [NSLayoutConstraint activateConstraints:@[
    // Top bar
    [self.topBar.topAnchor constraintEqualToAnchor:safe.topAnchor],
    [self.topBar.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
    [self.topBar.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
    [self.topBar.heightAnchor constraintEqualToConstant:52.0],

    [self.roomsBtn.leadingAnchor constraintEqualToAnchor:self.topBar.leadingAnchor constant:10.0],
    [self.roomsBtn.centerYAnchor constraintEqualToAnchor:self.topBar.centerYAnchor],
    [self.titleLabel.leadingAnchor constraintEqualToAnchor:self.roomsBtn.trailingAnchor constant:10.0],
    [self.titleLabel.topAnchor constraintEqualToAnchor:self.topBar.topAnchor constant:7.0],
    [self.statusLabel.leadingAnchor constraintEqualToAnchor:self.titleLabel.leadingAnchor],
    [self.statusLabel.topAnchor constraintEqualToAnchor:self.titleLabel.bottomAnchor constant:2.0],

    [self.accentBtn.trailingAnchor constraintEqualToAnchor:self.topBar.trailingAnchor constant:-10.0],
    [self.accentBtn.centerYAnchor constraintEqualToAnchor:self.topBar.centerYAnchor],
    [self.themeBtn.trailingAnchor constraintEqualToAnchor:self.accentBtn.leadingAnchor constant:-6.0],
    [self.themeBtn.centerYAnchor constraintEqualToAnchor:self.topBar.centerYAnchor],
    [self.radioToggleBtn.trailingAnchor constraintEqualToAnchor:self.themeBtn.leadingAnchor constant:-6.0],
    [self.radioToggleBtn.centerYAnchor constraintEqualToAnchor:self.topBar.centerYAnchor],
    [self.e2eeBtn.trailingAnchor constraintEqualToAnchor:self.radioToggleBtn.leadingAnchor constant:-6.0],
    [self.e2eeBtn.centerYAnchor constraintEqualToAnchor:self.topBar.centerYAnchor],

    // Sidebar + Main timeline
    [self.roomTable.topAnchor constraintEqualToAnchor:self.topBar.bottomAnchor],
    [self.roomTable.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
    [self.roomTable.bottomAnchor constraintEqualToAnchor:self.composerBar.topAnchor],
    self.sidebarWidthConstraint,

    [self.timelineView.topAnchor constraintEqualToAnchor:self.topBar.bottomAnchor],
    [self.timelineView.leadingAnchor constraintEqualToAnchor:self.roomTable.trailingAnchor],
    [self.timelineView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
    [self.timelineView.bottomAnchor constraintEqualToAnchor:self.radioCard.topAnchor],

    // Progressive Radio dock
    [self.radioCard.leadingAnchor constraintEqualToAnchor:self.roomTable.trailingAnchor],
    [self.radioCard.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
    [self.radioCard.bottomAnchor constraintEqualToAnchor:self.composerBar.topAnchor],
    self.radioHeightConstraint,

    [self.radioStationLabel.topAnchor constraintEqualToAnchor:self.radioCard.topAnchor constant:8.0],
    [self.radioStationLabel.leadingAnchor constraintEqualToAnchor:self.radioCard.leadingAnchor constant:12.0],
    [self.radioStationLabel.trailingAnchor constraintLessThanOrEqualToAnchor:radioBtns.leadingAnchor constant:-8.0],
    [self.radioTrackLabel.topAnchor constraintEqualToAnchor:self.radioStationLabel.bottomAnchor constant:2.0],
    [self.radioTrackLabel.leadingAnchor constraintEqualToAnchor:self.radioStationLabel.leadingAnchor],
    [self.radioTrackLabel.trailingAnchor constraintLessThanOrEqualToAnchor:radioBtns.leadingAnchor constant:-8.0],
    [radioBtns.trailingAnchor constraintEqualToAnchor:self.radioCard.trailingAnchor constant:-10.0],
    [radioBtns.centerYAnchor constraintEqualToAnchor:self.radioCard.centerYAnchor],

    // Composer
    [self.composerBar.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
    [self.composerBar.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
    [self.composerBar.heightAnchor constraintEqualToConstant:50.0],
    self.composerBottomConstraint,

    [self.findBtn.leadingAnchor constraintEqualToAnchor:self.composerBar.leadingAnchor constant:10.0],
    [self.findBtn.centerYAnchor constraintEqualToAnchor:self.composerBar.centerYAnchor],
    [self.composerField.leadingAnchor constraintEqualToAnchor:self.findBtn.trailingAnchor constant:8.0],
    [self.composerField.centerYAnchor constraintEqualToAnchor:self.composerBar.centerYAnchor],
    [self.composerField.trailingAnchor constraintEqualToAnchor:self.sendBtn.leadingAnchor constant:-8.0],
    [self.sendBtn.trailingAnchor constraintEqualToAnchor:self.composerBar.trailingAnchor constant:-10.0],
    [self.sendBtn.centerYAnchor constraintEqualToAnchor:self.composerBar.centerYAnchor],
  ]];

  [[NSNotificationCenter defaultCenter] addObserver:self
                                           selector:@selector(onKeyboardFrame:)
                                               name:UIKeyboardWillChangeFrameNotification
                                             object:nil];

  self.pollTimer = [NSTimer scheduledTimerWithTimeInterval:0.15
                                                    target:self
                                                  selector:@selector(onPollTick)
                                                  userInfo:nil
                                                   repeats:YES];
  [self refreshUI];
}

- (void)viewDidLayoutSubviews {
  [super viewDidLayoutSubviews];
  BOOL wide = self.view.bounds.size.width >= 720.0;
  self.sidebarWidthConstraint.constant = (wide || self.drawerOpen) ? 240.0 : 0.0;
  self.roomsBtn.hidden = wide;
}

- (void)onKeyboardFrame:(NSNotification *)note {
  CGRect endFrame = [note.userInfo[UIKeyboardFrameEndUserInfoKey] CGRectValue];
  CGRect local = [self.view convertRect:endFrame fromView:nil];
  CGFloat overlap = MAX(0.0, CGRectGetMaxY(self.view.safeAreaLayoutGuide.layoutFrame) - local.origin.y);
  self.composerBottomConstraint.constant = -overlap;
  [self.view layoutIfNeeded];
}

- (void)onPollTick {
  if (pchat_ios_poll_worker() != 0)
    [self refreshUI];
}

- (void)refreshUI {
  pchat_ios_palette pal = pchat_ios_current_palette();
  UIColor *cCanvas = PChatColorFromARGB(pal.canvas);
  UIColor *cToolbar = PChatColorFromARGB(pal.toolbar);
  UIColor *cSidebar = PChatColorFromARGB(pal.sidebar);
  UIColor *cRaised = PChatColorFromARGB(pal.surface_raised);
  UIColor *cAccent = PChatColorFromARGB(pal.accent);
  UIColor *cText = PChatColorFromARGB(pal.text_primary);
  UIColor *cSub = PChatColorFromARGB(pal.text_secondary);
  UIColor *cGreen = PChatColorFromARGB(pal.thought_green);

  self.view.backgroundColor = cCanvas;
  self.topBar.backgroundColor = cToolbar;
  self.titleLabel.textColor = cText;
  self.statusLabel.textColor = cSub;
  const char *banner = pchat_ios_status_banner();
  const char *acct = pchat_ios_active_account_label();
  const char *typing = pchat_ios_typing_summary();
  const char *notif = pchat_ios_notifications_summary();
  const char *outbox = pchat_ios_outbox_summary();
  BOOL isDnd = (notif && strstr(notif, "[DND]") != NULL);
  NSString *baseStatus =
      (typing && typing[0] != '\0')
          ? [NSString stringWithFormat:@"[%s] %s", acct ? acct : "All", typing]
          : [NSString stringWithFormat:@"[%s] %s", acct ? acct : "All", banner ? banner : ""];
  if (isDnd)
    baseStatus = [baseStatus stringByAppendingString:@" | DND"];
  if (outbox && strstr(outbox, "Outbox: 0") == NULL)
    baseStatus = [baseStatus stringByAppendingFormat:@" | %s", outbox];
  self.statusLabel.text = baseStatus;

  for (UIButton *b in @[ self.roomsBtn, self.radioToggleBtn, self.themeBtn, self.findBtn ]) {
    b.backgroundColor = cRaised;
    [b setTitleColor:cText forState:UIControlStateNormal];
  }
  self.e2eeBtn.backgroundColor = cRaised;
  [self.e2eeBtn setTitleColor:cGreen forState:UIControlStateNormal];
  self.accentBtn.backgroundColor = cAccent;
  [self.accentBtn setTitleColor:[UIColor blackColor] forState:UIControlStateNormal];

  self.roomTable.backgroundColor = cSidebar;
  [self.roomTable reloadData];

  self.timelineView.backgroundColor = cCanvas;
  self.timelineView.textColor = cText;
  const char *tl = pchat_ios_active_timeline_text();
  self.timelineView.text = tl ? [NSString stringWithUTF8String:tl] : @"";
  if (self.timelineView.text.length > 0) {
    NSRange end = NSMakeRange(self.timelineView.text.length - 1, 1);
    [self.timelineView scrollRangeToVisible:end];
  }

  self.radioCard.backgroundColor = cToolbar;
  self.radioHeightConstraint.constant = self.radioVisible ? 68.0 : 0.0;
  const char *stName = pchat_ios_radio_station_name();
  const char *track = pchat_ios_radio_now_playing();
  BOOL playing = pchat_ios_radio_is_playing() != 0;
  int vol = pchat_ios_radio_volume_pct();
  self.radioStationLabel.text = [NSString
      stringWithFormat:@"%s [%@] | Vol %d%%", stName ? stName : "Radio",
                       playing ? @"Playing" : @"Stopped", vol];
  self.radioStationLabel.textColor = cAccent;
  self.radioTrackLabel.text =
      [NSString stringWithFormat:@"Now: %s", track ? track : ""];
  self.radioTrackLabel.textColor = cSub;
  [self.radioPlayBtn setTitle:(playing ? @"Stop" : @"Play") forState:UIControlStateNormal];
  self.radioPlayBtn.backgroundColor = playing ? cAccent : cRaised;
  [self.radioPlayBtn setTitleColor:(playing ? [UIColor blackColor] : cAccent)
                          forState:UIControlStateNormal];
  for (UIButton *b in self.radioSecondaryBtns) {
    b.backgroundColor = cRaised;
    [b setTitleColor:cText forState:UIControlStateNormal];
  }

  self.composerBar.backgroundColor = cToolbar;
  self.composerField.textColor = cText;
  self.sendBtn.backgroundColor = cAccent;
  [self.sendBtn setTitleColor:[UIColor blackColor] forState:UIControlStateNormal];
}

- (void)syncRadioAudio {
  if (pchat_ios_radio_is_playing() != 0) {
    const char *url = pchat_ios_radio_stream_url();
    float vol = (float)pchat_ios_radio_volume_pct() / 100.0f;
    pchat_ios_audio_play_url(url, vol);
  } else {
    pchat_ios_audio_stop();
  }
}

- (void)onToggleDrawer {
  pchat_ios_haptic_light();
  self.drawerOpen = !self.drawerOpen;
  [self.view setNeedsLayout];
}

- (void)onToggleRadioCard {
  pchat_ios_haptic_light();
  self.radioVisible = !self.radioVisible;
  [self refreshUI];
}

- (void)onCycleTheme {
  pchat_ios_haptic_light();
  pchat_ios_cycle_theme();
  [self refreshUI];
}

- (void)onCycleAccent {
  pchat_ios_haptic_light();
  pchat_ios_cycle_accent();
  [self refreshUI];
}

- (void)onShowE2EE {
  pchat_ios_haptic_light();
  const char *ver = pchat_ios_core_version();
  const char *diag = pchat_ios_run_e2ee_diagnostics();
  const char *accts = pchat_ios_accounts_summary();
  NSString *msg = [NSString stringWithFormat:@"%s\n\n%s\n%s", ver ? ver : "", diag ? diag : "",
                                             accts ? accts : ""];
  UIAlertController *alert =
      [UIAlertController alertControllerWithTitle:@"Pure C++26 E2EE + Transport"
                                          message:msg
                                   preferredStyle:UIAlertControllerStyleAlert];
  [alert addAction:[UIAlertAction actionWithTitle:@"Switch Account Filter"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            [self onSwitchAccounts];
                                          }]];
  [alert addAction:[UIAlertAction actionWithTitle:@"Search & Export Room"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            [self onSearchTimeline];
                                          }]];
  [alert addAction:[UIAlertAction actionWithTitle:@"Verify SAS v1"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            [self onStartSAS];
                                          }]];
  [alert addAction:[UIAlertAction actionWithTitle:@"Cycle Proxy (Direct/Tor/SOCKS5/I2P)"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            pchat_ios_cycle_proxy();
                                            [self refreshUI];
                                          }]];
  [alert addAction:[UIAlertAction actionWithTitle:@"Threads, Pins & Invites Hub"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            [self onShowWorkspaceHub];
                                          }]];
  [alert addAction:[UIAlertAction actionWithTitle:@"Switch Voyage Folder"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            [self onSwitchFolders];
                                          }]];
  [alert addAction:[UIAlertAction actionWithTitle:@"Run System Doctor (/doctor)"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            const char *doc = pchat_ios_doctor_json();
                                            NSString *txt = doc ? [NSString stringWithUTF8String:doc] : @"{}";
                                            if (txt.length > 850)
                                              txt = [[txt substringToIndex:847] stringByAppendingString:@"..."];
                                            UIAlertController *d = [UIAlertController
                                                alertControllerWithTitle:@"Pure C++26 System Doctor"
                                                                 message:txt
                                                          preferredStyle:UIAlertControllerStyleAlert];
                                            [d addAction:[UIAlertAction actionWithTitle:@"Close"
                                                                                  style:UIAlertActionStyleCancel
                                                                                handler:nil]];
                                            [self presentViewController:d animated:YES completion:nil];
                                          }]];
  [alert addAction:[UIAlertAction actionWithTitle:@"Progressive Browser Reader"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            [self onShowBrowserReader];
                                          }]];
  [alert addAction:[UIAlertAction actionWithTitle:@"Setup AGENTS.md Workspace"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            pchat_ios_init_agents_workspace();
                                            [self refreshUI];
                                          }]];
  [alert addAction:[UIAlertAction actionWithTitle:@"Close"
                                            style:UIAlertActionStyleCancel
                                          handler:nil]];
  [self presentViewController:alert animated:YES completion:nil];
}

- (void)onStartSAS {
  const char *preview = pchat_ios_run_sas_step(-1);
  NSString *msg = [NSString
      stringWithFormat:@"Compare these 7 emojis & decimals with peer:\n\n%s",
                       preview ? preview : ""];
  UIAlertController *sasAlert =
      [UIAlertController alertControllerWithTitle:@"Matrix SAS v1 Verification"
                                          message:msg
                                   preferredStyle:UIAlertControllerStyleAlert];
  [sasAlert addAction:[UIAlertAction actionWithTitle:@"They Match! (Cross-Sign)"
                                               style:UIAlertActionStyleDefault
                                             handler:^(UIAlertAction *action) {
                                               (void)action;
                                               pchat_ios_run_sas_step(1);
                                               [self refreshUI];
                                             }]];
  [sasAlert addAction:[UIAlertAction actionWithTitle:@"Mismatch (Blacklist)"
                                               style:UIAlertActionStyleDestructive
                                             handler:^(UIAlertAction *action) {
                                               (void)action;
                                               pchat_ios_run_sas_step(0);
                                               [self refreshUI];
                                             }]];
  [sasAlert addAction:[UIAlertAction actionWithTitle:@"Cancel"
                                               style:UIAlertActionStyleCancel
                                             handler:nil]];
  [self presentViewController:sasAlert animated:YES completion:nil];
}

- (void)onSwitchAccounts {
  const char *raw = pchat_ios_accounts_json();
  NSData *data = raw ? [NSData dataWithBytes:raw length:strlen(raw)] : nil;
  NSDictionary *doc = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
  NSArray *accts = [doc isKindOfClass:[NSDictionary class]] ? doc[@"accounts"] : @[];
  UIAlertController *sheet =
      [UIAlertController alertControllerWithTitle:@"Multi-Account Workspace Filter"
                                          message:[NSString stringWithFormat:@"Active filter: %s",
                                                                             pchat_ios_active_account_label()]
                                   preferredStyle:UIAlertControllerStyleAlert];
  [sheet addAction:[UIAlertAction actionWithTitle:@"All Accounts"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            pchat_ios_select_account("all");
                                            [self refreshUI];
                                          }]];
  for (NSDictionary *item in accts) {
    NSString *alias = item[@"alias"];
    NSString *badge = item[@"badge"];
    NSNumber *rooms = item[@"rooms"];
    if (![alias isKindOfClass:[NSString class]])
      continue;
    NSString *title = [NSString stringWithFormat:@"[%@] %@ (%@ rooms)", badge ? badge : @"", alias,
                                                 rooms ? rooms : @0];
    [sheet addAction:[UIAlertAction actionWithTitle:title
                                              style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction *action) {
                                              (void)action;
                                              pchat_ios_select_account(alias.UTF8String);
                                              [self refreshUI];
                                            }]];
  }
  [sheet addAction:[UIAlertAction actionWithTitle:@"Close"
                                            style:UIAlertActionStyleCancel
                                          handler:nil]];
  [self presentViewController:sheet animated:YES completion:nil];
}

- (void)onSearchTimeline {
  pchat_ios_haptic_light();
  UIAlertController *prompt =
      [UIAlertController alertControllerWithTitle:@"Search Timeline & Export"
                                          message:@"Enter query (e.g. has:link, has:code, from:System) or export active room."
                                   preferredStyle:UIAlertControllerStyleAlert];
  [prompt addTextFieldWithConfigurationHandler:^(UITextField *tf) {
    tf.placeholder = @"Search query (blank = all)";
  }];
  __weak UIAlertController *weakPrompt = prompt;
  [prompt addAction:[UIAlertAction actionWithTitle:@"Search"
                                             style:UIAlertActionStyleDefault
                                           handler:^(UIAlertAction *action) {
                                             (void)action;
                                             NSString *q = weakPrompt.textFields.firstObject.text ?: @"";
                                             const char *json = pchat_ios_search_timeline_json(q.UTF8String);
                                             NSData *d = json ? [NSData dataWithBytes:json length:strlen(json)] : nil;
                                             NSDictionary *doc = d ? [NSJSONSerialization JSONObjectWithData:d options:0 error:nil] : nil;
                                             NSArray *hits = [doc isKindOfClass:[NSDictionary class]] ? doc[@"hits"] : @[];
                                             NSMutableString *body = [NSMutableString stringWithFormat:@"Matches: %lu\n\n", (unsigned long)hits.count];
                                             NSUInteger shown = 0;
                                             for (NSDictionary *h in hits) {
                                               if (shown++ >= 6)
                                                 break;
                                               [body appendFormat:@"%@: %@\n", h[@"sender"] ?: @"", h[@"body"] ?: @""];
                                             }
                                             UIAlertController *res =
                                                 [UIAlertController alertControllerWithTitle:@"Search Results"
                                                                                     message:body
                                                                              preferredStyle:UIAlertControllerStyleAlert];
                                             [res addAction:[UIAlertAction actionWithTitle:@"Close"
                                                                                     style:UIAlertActionStyleCancel
                                                                                   handler:nil]];
                                             [self presentViewController:res animated:YES completion:nil];
                                           }]];
  [prompt addAction:[UIAlertAction actionWithTitle:@"Export TXT"
                                             style:UIAlertActionStyleDefault
                                           handler:^(UIAlertAction *action) {
                                             (void)action;
                                             const char *txt = pchat_ios_export_active_room(1);
                                             NSString *preview = txt ? [NSString stringWithUTF8String:txt] : @"";
                                             if (preview.length > 600)
                                               preview = [[preview substringToIndex:597] stringByAppendingString:@"..."];
                                             UIAlertController *res =
                                                 [UIAlertController alertControllerWithTitle:@"Room Export (TXT)"
                                                                                     message:preview
                                                                              preferredStyle:UIAlertControllerStyleAlert];
                                             [res addAction:[UIAlertAction actionWithTitle:@"Close"
                                                                                     style:UIAlertActionStyleCancel
                                                                                   handler:nil]];
                                             [self presentViewController:res animated:YES completion:nil];
                                           }]];
  [prompt addAction:[UIAlertAction actionWithTitle:@"Cancel"
                                             style:UIAlertActionStyleCancel
                                           handler:nil]];
  [self presentViewController:prompt animated:YES completion:nil];
}

- (NSArray<UIKeyCommand *> *)keyCommands {
  return @[
    [UIKeyCommand commandWithTitle:@"Quick Switch"
                             image:nil
                            action:@selector(onQuickSwitch)
                             input:@"k"
                     modifierFlags:UIKeyModifierCommand
                      propertyList:nil],
    [UIKeyCommand commandWithTitle:@"Workspace Hub"
                             image:nil
                            action:@selector(onShowWorkspaceHub)
                             input:@"h"
                     modifierFlags:(UIKeyModifierCommand | UIKeyModifierShift)
                      propertyList:nil],
    [UIKeyCommand commandWithTitle:@"Cycle Theme"
                             image:nil
                            action:@selector(onCycleTheme)
                             input:@"t"
                     modifierFlags:UIKeyModifierCommand
                      propertyList:nil],
  ];
}

- (void)onQuickSwitch {
  UIAlertController *qAlert =
      [UIAlertController alertControllerWithTitle:@"Quick Switch (/go)"
                                          message:@"Enter room name, alias, or ID:"
                                   preferredStyle:UIAlertControllerStyleAlert];
  [qAlert addTextFieldWithConfigurationHandler:^(UITextField *tf) {
    tf.placeholder = @"e.g. agent, progressive, irc";
  }];
  [qAlert addAction:[UIAlertAction actionWithTitle:@"Jump"
                                             style:UIAlertActionStyleDefault
                                           handler:^(UIAlertAction *act) {
                                             (void)act;
                                             NSString *q = qAlert.textFields.firstObject.text;
                                             if (q.length > 0)
                                               (void)pchat_ios_quick_switch(q.UTF8String);
                                             [self refreshUI];
                                           }]];
  [qAlert addAction:[UIAlertAction actionWithTitle:@"Cancel"
                                             style:UIAlertActionStyleCancel
                                           handler:nil]];
  [self presentViewController:qAlert animated:YES completion:nil];
}

- (void)onShowWorkspaceHub {
  const char *notif = pchat_ios_notifications_summary();
  const char *outbox = pchat_ios_outbox_summary();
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
  const char *threads = pchat_ios_threads_json();
  const char *pins = pchat_ios_pinned_events_json();
  const char *invites = pchat_ios_invites_json();
  NSData *invData = invites ? [NSData dataWithBytes:invites length:strlen(invites)] : nil;
  NSDictionary *invDoc =
      invData ? [NSJSONSerialization JSONObjectWithData:invData options:0 error:nil] : nil;
  NSArray *invList = [invDoc isKindOfClass:[NSDictionary class]] ? invDoc[@"invites"] : @[];
  NSString *summary = [NSString
      stringWithFormat:@"%s\n%s\n%s | %s\nRoom: %s\nDMs: %s\nTemplates: %s\nWorkspace: %s\nWorkflows: %s\nWM Presets: %s\nSubagents: %s\nSkills/Hooks: %s\nMedia: %s\nSnapshots: %s\nCheckpoints/Snippets: %s\nLSP/MCP & Accounts: %s\nAgent Mode: %s\nProvider Health: %s\nPrivacy/Media: %s\nSecurity Posture: %s\nRouting/Cost: %s\nTasks: %s\nCode Index/Hygiene: %s\nE2EE Audit: %s\nCompaction Policy: %s\nVerify-All (M100): %s\nTool Telemetry (M102): %s\nWorkspace Health (M104): %s\nAgent Profiles (M106): %s\nBridge Health (M108): %s\nMLS RFC 9420 (M109): %s\nPresets: %s\nDevices: %s\nThreads: %s\nPins: %s\nInvites: %lu",
                       notif ? notif : "", outbox ? outbox : "", usage ? usage : "",
                       budget ? budget : "", roomInfo ? roomInfo : "{}", dms ? dms : "{}",
                       templates ? templates : "{}", wsPlan ? wsPlan : "{}",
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
                       devices ? devices : "{}", threads ? threads : "{}", pins ? pins : "{}",
                       (unsigned long)invList.count];
  if (summary.length > 1920)
    summary = [[summary substringToIndex:1917] stringByAppendingString:@"..."];
  UIAlertController *hub =
      [UIAlertController alertControllerWithTitle:@"Workspace Hub (M40-M110)"
                                          message:summary
                                   preferredStyle:UIAlertControllerStyleAlert];
  if (invList.count > 0 && [invList.firstObject isKindOfClass:[NSDictionary class]]) {
    NSString *firstRid = invList.firstObject[@"room_id"];
    if ([firstRid isKindOfClass:[NSString class]] && firstRid.length > 0) {
      [hub addAction:[UIAlertAction actionWithTitle:[NSString stringWithFormat:@"Accept %@", firstRid]
                                              style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction *action) {
                                              (void)action;
                                              pchat_ios_accept_invite(firstRid.UTF8String);
                                              [self refreshUI];
                                            }]];
      [hub addAction:[UIAlertAction actionWithTitle:[NSString stringWithFormat:@"Reject %@", firstRid]
                                              style:UIAlertActionStyleDestructive
                                            handler:^(UIAlertAction *action) {
                                              (void)action;
                                              pchat_ios_reject_invite(firstRid.UTF8String);
                                              [self refreshUI];
                                            }]];
    }
  }
  [hub addAction:[UIAlertAction actionWithTitle:@"Quick Switch (/go)..."
                                          style:UIAlertActionStyleDefault
                                        handler:^(UIAlertAction *action) {
                                          (void)action;
                                          [self onQuickSwitch];
                                        }]];
  [hub addAction:[UIAlertAction actionWithTitle:@"Next Unread (/next-unread)"
                                          style:UIAlertActionStyleDefault
                                        handler:^(UIAlertAction *action) {
                                          (void)action;
                                          (void)pchat_ios_jump_next_unread();
                                          [self refreshUI];
                                        }]];
  [hub addAction:[UIAlertAction actionWithTitle:@"Cycle Read Receipts (/read-mode)"
                                          style:UIAlertActionStyleDefault
                                        handler:^(UIAlertAction *action) {
                                          (void)action;
                                          (void)pchat_ios_cycle_read_mode();
                                          [self refreshUI];
                                        }]];
  [hub addAction:[UIAlertAction actionWithTitle:@"Snapshot Now (/snapshot)"
                                          style:UIAlertActionStyleDefault
                                        handler:^(UIAlertAction *action) {
                                          (void)action;
                                          const char *res = pchat_ios_create_snapshot("ios-hub");
                                          NSString *msg = (res && *res)
                                                              ? [NSString stringWithUTF8String:res]
                                                              : @"Snapshot done.";
                                          UIAlertController *sAlert = [UIAlertController
                                              alertControllerWithTitle:@"Workspace Snapshot"
                                                               message:msg
                                                        preferredStyle:UIAlertControllerStyleAlert];
                                          [sAlert addAction:[UIAlertAction actionWithTitle:@"OK"
                                                                                     style:UIAlertActionStyleCancel
                                                                                   handler:nil]];
                                          [self refreshUI];
                                          [self presentViewController:sAlert animated:YES completion:nil];
                                        }]];
  [hub addAction:[UIAlertAction actionWithTitle:@"Rewind Latest (/rewind)"
                                          style:UIAlertActionStyleDestructive
                                        handler:^(UIAlertAction *action) {
                                          (void)action;
                                          const char *res = pchat_ios_rewind_snapshot(NULL);
                                          NSString *msg = (res && *res)
                                                              ? [NSString stringWithUTF8String:res]
                                                              : @"Rewind done.";
                                          UIAlertController *rAlert = [UIAlertController
                                              alertControllerWithTitle:@"Workspace Rewind"
                                                               message:msg
                                                        preferredStyle:UIAlertControllerStyleAlert];
                                          [rAlert addAction:[UIAlertAction actionWithTitle:@"OK"
                                                                                     style:UIAlertActionStyleCancel
                                                                                   handler:nil]];
                                          [self refreshUI];
                                          [self presentViewController:rAlert animated:YES completion:nil];
                                        }]];
  [hub addAction:[UIAlertAction actionWithTitle:@"Edit History (/edits)"
                                          style:UIAlertActionStyleDefault
                                        handler:^(UIAlertAction *action) {
                                          (void)action;
                                          const char *eh = pchat_ios_edit_history_json();
                                          NSString *estr = (eh && *eh)
                                                               ? [NSString stringWithUTF8String:eh]
                                                               : @"{}";
                                          if (estr.length > 900)
                                            estr = [[estr substringToIndex:897] stringByAppendingString:@"..."];
                                          UIAlertController *eAlert = [UIAlertController
                                              alertControllerWithTitle:@"Room Edit History"
                                                               message:estr
                                                        preferredStyle:UIAlertControllerStyleAlert];
                                          [eAlert addAction:[UIAlertAction actionWithTitle:@"OK"
                                                                                     style:UIAlertActionStyleCancel
                                                                                   handler:nil]];
                                          [self presentViewController:eAlert animated:YES completion:nil];
                                        }]];
  [hub addAction:[UIAlertAction actionWithTitle:@"Worktree Diff"
                                          style:UIAlertActionStyleDefault
                                        handler:^(UIAlertAction *action) {
                                          (void)action;
                                          const char *diff = pchat_ios_worktree_diff_text();
                                          NSString *dstr = (diff && *diff)
                                                               ? [NSString stringWithUTF8String:diff]
                                                               : @"No active worktree or agent diff recorded yet.";
                                          if (dstr.length > 900)
                                            dstr = [[dstr substringToIndex:897] stringByAppendingString:@"..."];
                                          UIAlertController *dAlert = [UIAlertController
                                              alertControllerWithTitle:@"Worktree / Agent Diff"
                                                               message:dstr
                                                        preferredStyle:UIAlertControllerStyleAlert];
                                          [dAlert addAction:[UIAlertAction actionWithTitle:@"OK"
                                                                                     style:UIAlertActionStyleCancel
                                                                                   handler:nil]];
                                          [self presentViewController:dAlert animated:YES completion:nil];
                                        }]];
  [hub addAction:[UIAlertAction actionWithTitle:@"Toggle DND"
                                          style:UIAlertActionStyleDefault
                                        handler:^(UIAlertAction *action) {
                                          (void)action;
                                          pchat_ios_submit_input("/notify dnd");
                                          [self refreshUI];
                                        }]];
  [hub addAction:[UIAlertAction actionWithTitle:@"Flush Outbox"
                                          style:UIAlertActionStyleDefault
                                        handler:^(UIAlertAction *action) {
                                          (void)action;
                                          pchat_ios_submit_input("/outbox flush");
                                          [self refreshUI];
                                        }]];
  [hub addAction:[UIAlertAction actionWithTitle:@"Close"
                                          style:UIAlertActionStyleCancel
                                        handler:nil]];
  [self presentViewController:hub animated:YES completion:nil];
}

- (void)onShowBrowserReader {
  const char *md = pchat_ios_browser_reader_markdown();
  NSString *txt = md ? [NSString stringWithUTF8String:md] : @"Empty tab";
  if (txt.length > 900)
    txt = [[txt substringToIndex:897] stringByAppendingString:@"..."];
  UIAlertController *sheet =
      [UIAlertController alertControllerWithTitle:@"Progressive Browser Reader"
                                          message:txt
                                   preferredStyle:UIAlertControllerStyleAlert];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Share to Active Room"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            pchat_ios_submit_input("/browser share");
                                            [self refreshUI];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Close"
                                            style:UIAlertActionStyleCancel
                                          handler:nil]];
  [self presentViewController:sheet animated:YES completion:nil];
}

- (void)onSwitchFolders {
  const char *raw = pchat_ios_folders_json();
  NSData *data = raw ? [NSData dataWithBytes:raw length:strlen(raw)] : nil;
  NSDictionary *doc = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
  NSArray *folders = [doc isKindOfClass:[NSDictionary class]] ? doc[@"folders"] : @[];
  UIAlertController *sheet =
      [UIAlertController alertControllerWithTitle:@"Voyage Room Folders"
                                          message:[NSString stringWithUTF8String:pchat_ios_presence_summary()]
                                   preferredStyle:UIAlertControllerStyleAlert];
  [sheet addAction:[UIAlertAction actionWithTitle:@"All Rooms"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            pchat_ios_select_folder("all");
                                            [self refreshUI];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Favourites (m.favourite)"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            pchat_ios_select_folder("favourite");
                                            [self refreshUI];
                                          }]];
  for (NSString *fname in folders) {
    if (![fname isKindOfClass:[NSString class]])
      continue;
    [sheet addAction:[UIAlertAction actionWithTitle:fname
                                              style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction *action) {
                                              (void)action;
                                              pchat_ios_select_folder(fname.UTF8String);
                                              [self refreshUI];
                                            }]];
  }
  [sheet addAction:[UIAlertAction actionWithTitle:@"Close"
                                            style:UIAlertActionStyleCancel
                                          handler:nil]];
  [self presentViewController:sheet animated:YES completion:nil];
}

- (void)onRadioPlayToggle {
  pchat_ios_haptic_light();
  pchat_ios_radio_toggle_play();
  [self syncRadioAudio];
  [self refreshUI];
}

- (void)onRadioNext {
  pchat_ios_haptic_light();
  pchat_ios_radio_next();
  [self syncRadioAudio];
  [self refreshUI];
}

- (void)onRadioPrev {
  pchat_ios_haptic_light();
  pchat_ios_radio_prev();
  [self syncRadioAudio];
  [self refreshUI];
}

- (void)onRadioVolDown {
  pchat_ios_radio_vol_delta(-10);
  pchat_ios_audio_set_volume((float)pchat_ios_radio_volume_pct() / 100.0f);
  [self refreshUI];
}

- (void)onRadioVolUp {
  pchat_ios_radio_vol_delta(10);
  pchat_ios_audio_set_volume((float)pchat_ios_radio_volume_pct() / 100.0f);
  [self refreshUI];
}

- (void)onSendTapped {
  NSString *txt = [self.composerField.text
      stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
  if (txt.length == 0)
    return;
  pchat_ios_haptic_light();
  pchat_ios_submit_input(txt.UTF8String);
  self.composerField.text = @"";
  [self refreshUI];
}

- (BOOL)textFieldShouldReturn:(UITextField *)textField {
  (void)textField;
  [self onSendTapped];
  return YES;
}

- (NSInteger)tableView:(UITableView *)tableView numberOfRowsInSection:(NSInteger)section {
  (void)tableView;
  (void)section;
  return (NSInteger)pchat_ios_room_count();
}

- (UITableViewCell *)tableView:(UITableView *)tableView
         cellForRowAtIndexPath:(NSIndexPath *)indexPath {
  UITableViewCell *cell = [tableView dequeueReusableCellWithIdentifier:@"room"];
  if (!cell) {
    cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault
                                  reuseIdentifier:@"room"];
  }
  pchat_ios_palette pal = pchat_ios_current_palette();
  BOOL selected = ((size_t)indexPath.row == pchat_ios_active_room_index());
  cell.backgroundColor =
      selected ? PChatColorFromARGB(pal.surface_raised) : PChatColorFromARGB(pal.sidebar);
  cell.textLabel.textColor =
      selected ? PChatColorFromARGB(pal.accent) : PChatColorFromARGB(pal.text_primary);
  cell.textLabel.font = [UIFont systemFontOfSize:14.0 weight:UIFontWeightMedium];
  const char *lbl = pchat_ios_room_label((size_t)indexPath.row);
  cell.textLabel.text = lbl ? [NSString stringWithUTF8String:lbl] : @"";
  return cell;
}

- (void)tableView:(UITableView *)tableView didSelectRowAtIndexPath:(NSIndexPath *)indexPath {
  (void)tableView;
  pchat_ios_haptic_light();
  pchat_ios_select_room((size_t)indexPath.row);
  self.drawerOpen = NO;
  [self.view setNeedsLayout];
  [self refreshUI];
}

@end

@interface PChatAppDelegate : UIResponder <UIApplicationDelegate>
@property(strong, nonatomic) UIWindow *window;
@end

@implementation PChatAppDelegate
- (BOOL)application:(UIApplication *)application
    didFinishLaunchingWithOptions:(NSDictionary *)launchOptions {
  (void)application;
  (void)launchOptions;
  self.window = [[UIWindow alloc] initWithFrame:UIScreen.mainScreen.bounds];
  self.window.rootViewController = [[PChatViewController alloc] init];
  [self.window makeKeyAndVisible];
  return YES;
}

- (void)applicationDidEnterBackground:(UIApplication *)application {
  (void)application;
  (void)pchat_ios_save_session(PChatSessionVaultPath().UTF8String, kPChatLocalVaultKey);
}

- (void)applicationWillTerminate:(UIApplication *)application {
  (void)application;
  (void)pchat_ios_save_session(PChatSessionVaultPath().UTF8String, kPChatLocalVaultKey);
}
@end

int main(int argc, char *argv[]) {
  @autoreleasepool {
    return UIApplicationMain(argc, argv, nil, NSStringFromClass([PChatAppDelegate class]));
  }
}
