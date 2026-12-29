// SPDX-License-Identifier: AGPL-3.0-only
// Native iOS/iPadOS 15+ Voyage multi-protocol chat, agentic workspace &
// Progressive Radio host (pure Objective-C UIKit calling pure C++26 engine).
#import <AVFoundation/AVFoundation.h>
#import <UIKit/UIKit.h>
#if __has_include(<UserNotifications/UserNotifications.h>)
#import <UserNotifications/UserNotifications.h>
#endif
#if __has_include(<PhotosUI/PhotosUI.h>)
#import <PhotosUI/PhotosUI.h>
#endif
#if __has_include(<UniformTypeIdentifiers/UniformTypeIdentifiers.h>)
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#endif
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

// M316: Rich Markdown NSAttributedString builder for iOS/iPadOS PChatBubbleCell.
static NSAttributedString *PChatRichAttributed(NSArray *spans, NSString *fallbackBody,
                                               pchat_ios_palette pal) {
  NSMutableAttributedString *out = [[NSMutableAttributedString alloc] init];
  UIFont *baseFont = [UIFont systemFontOfSize:14.5];
  UIFont *boldFont = [UIFont boldSystemFontOfSize:14.5];
  UIFont *italicFont = [UIFont italicSystemFontOfSize:14.5];
  UIFont *monoFont = [UIFont monospacedSystemFontOfSize:13.0 weight:UIFontWeightRegular];
  UIColor *fg = PChatColorFromARGB(pal.text_primary);
  UIColor *accent = PChatColorFromARGB(pal.accent);
  UIColor *dim = PChatColorFromARGB(pal.text_secondary);
  UIColor *codeBg = [PChatColorFromARGB(pal.canvas) colorWithAlphaComponent:0.85];

  if (![spans isKindOfClass:[NSArray class]] || spans.count == 0) {
    return [[NSAttributedString alloc]
        initWithString:fallbackBody ?: @""
            attributes:@{NSFontAttributeName : baseFont, NSForegroundColorAttributeName : fg}];
  }
  for (NSDictionary *sp in spans) {
    if (![sp isKindOfClass:[NSDictionary class]])
      continue;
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
      attrs[NSForegroundColorAttributeName] = accent;
      attrs[NSBackgroundColorAttributeName] = codeBg;
    } else if ([kind isEqualToString:@"mention"]) {
      attrs[NSFontAttributeName] = boldFont;
      attrs[NSForegroundColorAttributeName] = accent;
    } else if ([kind isEqualToString:@"link"]) {
      attrs[NSForegroundColorAttributeName] = accent;
      attrs[NSUnderlineStyleAttributeName] = @(NSUnderlineStyleSingle);
    } else if ([kind isEqualToString:@"quote"]) {
      attrs[NSFontAttributeName] = italicFont;
      attrs[NSForegroundColorAttributeName] = dim;
      txt = [NSString stringWithFormat:@"| %@", txt];
    }
    [out appendAttributedString:[[NSAttributedString alloc] initWithString:txt attributes:attrs]];
  }
  return out;
}

// Milestone 115: Native 5-Tab Modal Workspace Inspector (Inbox, E2EE/MLS, Agent/HITL, Bridge/WAL, Radio/Web).
@interface PChatWorkspaceInspectorController : UIViewController
@property(strong, nonatomic) UISegmentedControl *tabControl;
@property(strong, nonatomic) UITextView *bodyView;
@property(strong, nonatomic) UILabel *hitlStatusLabel;
@property(copy, nonatomic) void (^onDidClose)(void);
@end

@implementation PChatWorkspaceInspectorController

- (void)viewDidLoad {
  [super viewDidLoad];
  pchat_ios_palette pal = pchat_ios_current_palette();
  self.view.backgroundColor = PChatColorFromARGB(pal.canvas);

  UILabel *title = [[UILabel alloc] init];
  title.translatesAutoresizingMaskIntoConstraints = NO;
  title.text = @"Workspace Inspector (M115-M130)";
  title.font = [UIFont boldSystemFontOfSize:16.0];
  title.textColor = PChatColorFromARGB(pal.text_primary);
  [self.view addSubview:title];

  UIButton *closeBtn = [UIButton buttonWithType:UIButtonTypeSystem];
  closeBtn.translatesAutoresizingMaskIntoConstraints = NO;
  [closeBtn setTitle:@"Close" forState:UIControlStateNormal];
  [closeBtn setTitleColor:PChatColorFromARGB(pal.accent)
                 forState:UIControlStateNormal];
  [closeBtn addTarget:self action:@selector(onClose) forControlEvents:UIControlEventTouchUpInside];
  [self.view addSubview:closeBtn];

  self.tabControl = [[UISegmentedControl alloc]
      initWithItems:@[@"Inbox", @"E2EE", @"Agent", @"WAL", @"IPC", @"VT100", @"Matrix"]];
  self.tabControl.translatesAutoresizingMaskIntoConstraints = NO;
  self.tabControl.selectedSegmentIndex = 0;
  [self.tabControl addTarget:self
                      action:@selector(onRefreshTab)
            forControlEvents:UIControlEventValueChanged];
  [self.view addSubview:self.tabControl];

  self.hitlStatusLabel = [[UILabel alloc] init];
  self.hitlStatusLabel.translatesAutoresizingMaskIntoConstraints = NO;
  self.hitlStatusLabel.font = [UIFont monospacedSystemFontOfSize:11.0 weight:UIFontWeightMedium];
  self.hitlStatusLabel.textColor = PChatColorFromARGB(pal.accent);
  [self.view addSubview:self.hitlStatusLabel];

  self.bodyView = [[UITextView alloc] init];
  self.bodyView.translatesAutoresizingMaskIntoConstraints = NO;
  self.bodyView.editable = NO;
  self.bodyView.font = [UIFont monospacedSystemFontOfSize:11.5 weight:UIFontWeightRegular];
  self.bodyView.backgroundColor = PChatColorFromARGB(pal.toolbar);
  self.bodyView.textColor = PChatColorFromARGB(pal.text_primary);
  self.bodyView.layer.cornerRadius = 8.0;
  [self.view addSubview:self.bodyView];

  UIStackView *actions = [[UIStackView alloc] init];
  actions.translatesAutoresizingMaskIntoConstraints = NO;
  actions.axis = UILayoutConstraintAxisHorizontal;
  actions.spacing = 6.0;
  actions.distribution = UIStackViewDistributionFillEqually;
  [self.view addSubview:actions];

  NSArray<NSString *> *labels = @[@"Approve", @"Always", @"Deny", @"Quick", @"VT100", @"Refresh"];
  SEL sels[6] = {@selector(onHitlApprove), @selector(onHitlAlways), @selector(onHitlDeny),
                 @selector(onQuickSwitchPopup), @selector(onOpenVt100Tab), @selector(onRefreshTab)};
  for (NSUInteger i = 0; i < 6; ++i) {
    UIButton *btn = [UIButton buttonWithType:UIButtonTypeSystem];
    [btn setTitle:labels[i] forState:UIControlStateNormal];
    btn.titleLabel.font = [UIFont boldSystemFontOfSize:11.5];
    btn.backgroundColor = PChatColorFromARGB(pal.toolbar);
    [btn setTitleColor:PChatColorFromARGB(pal.text_primary)
              forState:UIControlStateNormal];
    btn.layer.cornerRadius = 6.0;
    [btn addTarget:self action:sels[i] forControlEvents:UIControlEventTouchUpInside];
    [actions addArrangedSubview:btn];
  }

  UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
  [NSLayoutConstraint activateConstraints:@[
    [title.topAnchor constraintEqualToAnchor:safe.topAnchor constant:12.0],
    [title.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:14.0],
    [closeBtn.centerYAnchor constraintEqualToAnchor:title.centerYAnchor],
    [closeBtn.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-14.0],
    [self.tabControl.topAnchor constraintEqualToAnchor:title.bottomAnchor constant:10.0],
    [self.tabControl.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:12.0],
    [self.tabControl.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-12.0],
    [self.hitlStatusLabel.topAnchor constraintEqualToAnchor:self.tabControl.bottomAnchor constant:6.0],
    [self.hitlStatusLabel.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:14.0],
    [self.hitlStatusLabel.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-14.0],
    [self.bodyView.topAnchor constraintEqualToAnchor:self.hitlStatusLabel.bottomAnchor constant:6.0],
    [self.bodyView.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:12.0],
    [self.bodyView.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-12.0],
    [self.bodyView.bottomAnchor constraintEqualToAnchor:actions.topAnchor constant:-10.0],
    [actions.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:12.0],
    [actions.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-12.0],
    [actions.bottomAnchor constraintEqualToAnchor:safe.bottomAnchor constant:-12.0],
    [actions.heightAnchor constraintEqualToConstant:34.0],
  ]];

  [self onRefreshTab];
}

- (void)onRefreshTab {
  int idx = (int)self.tabControl.selectedSegmentIndex;
  const char *txt = pchat_ios_inspector_tab_text(idx);
  self.bodyView.text = (txt && *txt) ? [NSString stringWithUTF8String:txt] : @"";
  const char *hitl = pchat_ios_human_summary("hitl");
  self.hitlStatusLabel.text = (hitl && *hitl) ? [NSString stringWithUTF8String:hitl] : @"Ready";
}

- (void)onHitlApprove {
  (void)pchat_ios_hitl_decide(1);
  [self onRefreshTab];
}

- (void)onHitlAlways {
  (void)pchat_ios_hitl_decide(2);
  [self onRefreshTab];
}

- (void)onHitlDeny {
  (void)pchat_ios_hitl_decide(0);
  [self onRefreshTab];
}

- (void)onSnapshotNow {
  (void)pchat_ios_create_snapshot("ios-inspector");
  [self onRefreshTab];
}

- (void)onOpenVt100Tab {
  self.tabControl.selectedSegmentIndex = 5;
  [self onRefreshTab];
}

- (void)onQuickSwitchPopup {
  const char *qs = pchat_ios_human_summary("quick_switch");
  NSString *msg = (qs && *qs) ? [NSString stringWithUTF8String:qs] : @"No rooms available";
  UIAlertController *ac =
      [UIAlertController alertControllerWithTitle:@"Quick Jump Targets"
                                          message:msg
                                   preferredStyle:UIAlertControllerStyleAlert];
  [ac addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
  [self presentViewController:ac animated:YES completion:nil];
}

- (void)onClose {
  void (^cb)(void) = self.onDidClose;
  [self dismissViewControllerAnimated:YES
                           completion:^{
                             if (cb)
                               cb();
                           }];
}

@end

// M284/M349: Native iOS/iPadOS 10/10 Voyage Bubble Cell (Dividers, Reply Quote, Color Diff & Media).
@interface PChatBubbleCell : UITableViewCell
@property(strong, nonatomic) UILabel *dividerLabel;
@property(strong, nonatomic) UILabel *avatarLabel;
@property(strong, nonatomic) UIView *bubbleView;
@property(strong, nonatomic) UILabel *headerLabel;
@property(strong, nonatomic) UILabel *quoteLabel;
@property(strong, nonatomic) UILabel *bodyLabel;
@property(strong, nonatomic) UILabel *diffLabel;
@property(strong, nonatomic) UIImageView *mediaImageView;
@property(strong, nonatomic) NSLayoutConstraint *mediaHeightConstraint;
@property(strong, nonatomic) UILabel *footerLabel;
@property(strong, nonatomic) UIStackView *actionsRow;
@property(strong, nonatomic) NSLayoutConstraint *actionsHeightConstraint;
@property(assign, nonatomic) NSInteger bubbleIndex;
@property(copy, nonatomic) void (^onInlineAction)(NSInteger row, NSString *verb);
@property(strong, nonatomic) NSLayoutConstraint *bubbleLeadingConstraint;
@property(strong, nonatomic) NSLayoutConstraint *bubbleTrailingConstraint;
- (void)configureWithBubble:(NSDictionary *)b palette:(pchat_ios_palette)pal;
@end

@implementation PChatBubbleCell
- (instancetype)initWithStyle:(UITableViewCellStyle)style reuseIdentifier:(NSString *)reuseIdentifier {
  self = [super initWithStyle:style reuseIdentifier:reuseIdentifier];
  if (self) {
    self.selectionStyle = UITableViewCellSelectionStyleNone;
    self.backgroundColor = [UIColor clearColor];

    self.dividerLabel = [[UILabel alloc] init];
    self.dividerLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.dividerLabel.font = [UIFont boldSystemFontOfSize:11.0];
    self.dividerLabel.textAlignment = NSTextAlignmentCenter;
    self.dividerLabel.numberOfLines = 0;
    [self.contentView addSubview:self.dividerLabel];

    self.avatarLabel = [[UILabel alloc] init];
    self.avatarLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.avatarLabel.font = [UIFont boldSystemFontOfSize:12.0];
    self.avatarLabel.textColor = [UIColor whiteColor];
    self.avatarLabel.textAlignment = NSTextAlignmentCenter;
    self.avatarLabel.layer.cornerRadius = 15.0;
    self.avatarLabel.clipsToBounds = YES;
    [self.contentView addSubview:self.avatarLabel];

    self.bubbleView = [[UIView alloc] init];
    self.bubbleView.translatesAutoresizingMaskIntoConstraints = NO;
    self.bubbleView.layer.cornerRadius = 12.0;
    [self.contentView addSubview:self.bubbleView];

    self.headerLabel = [[UILabel alloc] init];
    self.headerLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.headerLabel.font = [UIFont boldSystemFontOfSize:11.5];
    [self.bubbleView addSubview:self.headerLabel];

    self.quoteLabel = [[UILabel alloc] init];
    self.quoteLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.quoteLabel.font = [UIFont systemFontOfSize:11.5];
    self.quoteLabel.numberOfLines = 1;
    [self.bubbleView addSubview:self.quoteLabel];

    self.bodyLabel = [[UILabel alloc] init];
    self.bodyLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.bodyLabel.font = [UIFont systemFontOfSize:14.5];
    self.bodyLabel.numberOfLines = 0;
    [self.bubbleView addSubview:self.bodyLabel];

    self.diffLabel = [[UILabel alloc] init];
    self.diffLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.diffLabel.font = [UIFont monospacedSystemFontOfSize:11.0 weight:UIFontWeightRegular];
    self.diffLabel.numberOfLines = 0;
    self.diffLabel.layer.cornerRadius = 6.0;
    self.diffLabel.clipsToBounds = YES;
    [self.bubbleView addSubview:self.diffLabel];

    self.mediaImageView = [[UIImageView alloc] init];
    self.mediaImageView.translatesAutoresizingMaskIntoConstraints = NO;
    self.mediaImageView.contentMode = UIViewContentModeScaleAspectFill;
    self.mediaImageView.clipsToBounds = YES;
    self.mediaImageView.layer.cornerRadius = 8.0;
    [self.bubbleView addSubview:self.mediaImageView];

    // M357: inline one-tap action row (Apply / Rollback / Approve / Play / Vote).
    self.actionsRow = [[UIStackView alloc] init];
    self.actionsRow.translatesAutoresizingMaskIntoConstraints = NO;
    self.actionsRow.axis = UILayoutConstraintAxisHorizontal;
    self.actionsRow.spacing = 6.0;
    self.actionsRow.alignment = UIStackViewAlignmentFill;
    self.actionsRow.distribution = UIStackViewDistributionFillProportionally;
    self.actionsRow.hidden = YES;
    [self.bubbleView addSubview:self.actionsRow];
    self.actionsHeightConstraint = [self.actionsRow.heightAnchor constraintEqualToConstant:0.0];

    self.footerLabel = [[UILabel alloc] init];
    self.footerLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.footerLabel.font = [UIFont boldSystemFontOfSize:11.0];
    self.footerLabel.numberOfLines = 0;
    [self.bubbleView addSubview:self.footerLabel];

    self.bubbleLeadingConstraint =
        [self.bubbleView.leadingAnchor constraintEqualToAnchor:self.contentView.leadingAnchor
                                                      constant:48.0];
    self.bubbleTrailingConstraint =
        [self.bubbleView.trailingAnchor constraintEqualToAnchor:self.contentView.trailingAnchor
                                                       constant:-14.0];
    self.mediaHeightConstraint = [self.mediaImageView.heightAnchor constraintEqualToConstant:0.0];

    [NSLayoutConstraint activateConstraints:@[
      [self.dividerLabel.topAnchor constraintEqualToAnchor:self.contentView.topAnchor constant:2.0],
      [self.dividerLabel.leadingAnchor constraintEqualToAnchor:self.contentView.leadingAnchor constant:16.0],
      [self.dividerLabel.trailingAnchor constraintEqualToAnchor:self.contentView.trailingAnchor constant:-16.0],

      [self.avatarLabel.leadingAnchor constraintEqualToAnchor:self.contentView.leadingAnchor
                                                     constant:10.0],
      [self.avatarLabel.topAnchor constraintEqualToAnchor:self.dividerLabel.bottomAnchor constant:4.0],
      [self.avatarLabel.widthAnchor constraintEqualToConstant:30.0],
      [self.avatarLabel.heightAnchor constraintEqualToConstant:30.0],

      self.bubbleLeadingConstraint,
      self.bubbleTrailingConstraint,
      [self.bubbleView.topAnchor constraintEqualToAnchor:self.dividerLabel.bottomAnchor constant:3.0],
      [self.bubbleView.bottomAnchor constraintEqualToAnchor:self.contentView.bottomAnchor
                                                   constant:-4.0],

      [self.headerLabel.topAnchor constraintEqualToAnchor:self.bubbleView.topAnchor constant:7.0],
      [self.headerLabel.leadingAnchor constraintEqualToAnchor:self.bubbleView.leadingAnchor
                                                     constant:10.0],
      [self.headerLabel.trailingAnchor constraintEqualToAnchor:self.bubbleView.trailingAnchor
                                                      constant:-10.0],

      [self.quoteLabel.topAnchor constraintEqualToAnchor:self.headerLabel.bottomAnchor constant:2.0],
      [self.quoteLabel.leadingAnchor constraintEqualToAnchor:self.bubbleView.leadingAnchor constant:10.0],
      [self.quoteLabel.trailingAnchor constraintEqualToAnchor:self.bubbleView.trailingAnchor constant:-10.0],

      [self.bodyLabel.topAnchor constraintEqualToAnchor:self.quoteLabel.bottomAnchor constant:2.0],
      [self.bodyLabel.leadingAnchor constraintEqualToAnchor:self.bubbleView.leadingAnchor
                                                   constant:10.0],
      [self.bodyLabel.trailingAnchor constraintEqualToAnchor:self.bubbleView.trailingAnchor
                                                    constant:-10.0],

      [self.diffLabel.topAnchor constraintEqualToAnchor:self.bodyLabel.bottomAnchor constant:3.0],
      [self.diffLabel.leadingAnchor constraintEqualToAnchor:self.bubbleView.leadingAnchor constant:10.0],
      [self.diffLabel.trailingAnchor constraintEqualToAnchor:self.bubbleView.trailingAnchor constant:-10.0],

      [self.actionsRow.topAnchor constraintEqualToAnchor:self.diffLabel.bottomAnchor constant:3.0],
      [self.actionsRow.leadingAnchor constraintEqualToAnchor:self.bubbleView.leadingAnchor constant:10.0],
      [self.actionsRow.trailingAnchor constraintEqualToAnchor:self.bubbleView.trailingAnchor constant:-10.0],
      self.actionsHeightConstraint,

      [self.mediaImageView.topAnchor constraintEqualToAnchor:self.actionsRow.bottomAnchor
                                                    constant:4.0],
      [self.mediaImageView.leadingAnchor constraintEqualToAnchor:self.bubbleView.leadingAnchor
                                                        constant:10.0],
      [self.mediaImageView.widthAnchor constraintEqualToConstant:120.0],
      self.mediaHeightConstraint,

      [self.footerLabel.topAnchor constraintEqualToAnchor:self.mediaImageView.bottomAnchor
                                                 constant:4.0],
      [self.footerLabel.leadingAnchor constraintEqualToAnchor:self.bubbleView.leadingAnchor
                                                     constant:10.0],
      [self.footerLabel.trailingAnchor constraintEqualToAnchor:self.bubbleView.trailingAnchor
                                                      constant:-10.0],
      [self.footerLabel.bottomAnchor constraintEqualToAnchor:self.bubbleView.bottomAnchor
                                                    constant:-7.0],
    ]];
  }
  return self;
}

- (void)configureWithBubble:(NSDictionary *)b palette:(pchat_ios_palette)pal {
  BOOL outgoing = [b[@"outgoing"] boolValue];
  BOOL compact = [b[@"compact"] boolValue];

  // M357: inline one-tap actions -- no ActionSheet round-trip needed.
  for (UIView *v in [self.actionsRow.arrangedSubviews copy]) {
    [self.actionsRow removeArrangedSubview:v];
    [v removeFromSuperview];
  }
  NSMutableArray<NSArray<NSString *> *> *inlineActs = [NSMutableArray array];
  if ([b[@"has_diff_card"] boolValue]) {
    [inlineActs addObject:@[ @"Apply Patch", @"diff_apply" ]];
    [inlineActs addObject:@[ @"Rollback", @"diff_discard" ]];
  }
  if ([b[@"has_pending_hitl"] boolValue]) {
    [inlineActs addObject:@[ @"Approve", @"hitl_approve" ]];
    [inlineActs addObject:@[ @"Always", @"hitl_always" ]];
    [inlineActs addObject:@[ @"Deny", @"hitl_deny" ]];
  }
  if ([b[@"is_voice_note"] boolValue])
    [inlineActs addObject:@[ @"Play Voice", @"play_voice" ]];
  if ([b[@"is_poll"] boolValue])
    [inlineActs addObject:@[ @"Vote", @"vote:opt1" ]];
  for (NSArray<NSString *> *act in inlineActs) {
    UIButton *ib = [UIButton buttonWithType:UIButtonTypeSystem];
    [ib setTitle:act[0] forState:UIControlStateNormal];
    ib.titleLabel.font = [UIFont boldSystemFontOfSize:11.5];
    ib.contentEdgeInsets = UIEdgeInsetsMake(3.0, 10.0, 3.0, 10.0);
    ib.layer.cornerRadius = 6.0;
    ib.backgroundColor = PChatColorFromARGB(pal.toolbar);
    [ib setTitleColor:PChatColorFromARGB(pal.accent) forState:UIControlStateNormal];
    ib.accessibilityIdentifier = act[1];
    ib.accessibilityLabel = act[0];
    [ib addTarget:self action:@selector(onInlineActionTapped:)
        forControlEvents:UIControlEventTouchUpInside];
    [self.actionsRow addArrangedSubview:ib];
  }
  self.actionsRow.hidden = (inlineActs.count == 0);
  self.actionsHeightConstraint.constant = inlineActs.count > 0 ? 26.0 : 0.0;

  NSInteger shieldLvl = [b[@"shield_level"] integerValue];
  uint32_t avArgb = (uint32_t)[b[@"avatar_argb"] unsignedLongLongValue];
  if (avArgb == 0)
    avArgb = pal.accent;

  NSString *dateDiv = [b[@"date_divider"] isKindOfClass:[NSString class]] ? b[@"date_divider"] : @"";
  BOOL unreadDiv = [b[@"unread_divider_before"] boolValue];
  NSMutableString *divTxt = [NSMutableString string];
  if (dateDiv.length > 0)
    [divTxt appendFormat:@"--- %@ ---", dateDiv];
  if (unreadDiv) {
    if (divTxt.length > 0) [divTxt appendString:@"\n"];
    [divTxt appendString:@"--- New Messages ---"];
  }
  self.dividerLabel.text = divTxt;
  self.dividerLabel.textColor =
      unreadDiv ? PChatColorFromARGB(pal.accent) : PChatColorFromARGB(pal.text_secondary);

  self.avatarLabel.hidden = compact;
  self.avatarLabel.backgroundColor = PChatColorFromARGB(avArgb);
  self.avatarLabel.text =
      [b[@"avatar_initials"] isKindOfClass:[NSString class]] ? b[@"avatar_initials"] : @"?";

  self.bubbleLeadingConstraint.constant = outgoing ? 64.0 : 48.0;
  self.bubbleTrailingConstraint.constant = outgoing ? -10.0 : -24.0;
  self.bubbleView.backgroundColor =
      outgoing ? [PChatColorFromARGB(pal.accent) colorWithAlphaComponent:0.20]
               : PChatColorFromARGB(pal.surface_raised);

  NSString *sender = [b[@"sender_display_name"] isKindOfClass:[NSString class]]
                         ? b[@"sender_display_name"]
                         : @"";
  NSString *shield = [b[@"shield_badge"] isKindOfClass:[NSString class]] ? b[@"shield_badge"] : @"";
  NSString *deliv = [b[@"delivery_badge"] isKindOfClass:[NSString class]] ? b[@"delivery_badge"] : @"";
  NSString *hhmm = [b[@"time_hhmm"] isKindOfClass:[NSString class]] ? b[@"time_hhmm"] : @"";
  BOOL edited = [b[@"edited"] boolValue];
  NSMutableString *hdr = [NSMutableString string];
  if (!compact)
    [hdr appendFormat:@"%@  ", sender];
  [hdr appendString:shield];
  if (edited)
    [hdr appendString:@" (edited)"];
  if (hhmm.length > 0)
    [hdr appendFormat:@"  %@", hhmm];
  if (deliv.length > 0)
    [hdr appendFormat:@" %@", deliv];
  self.headerLabel.text = hdr;
  if (shieldLvl == 2)
    self.headerLabel.textColor = [UIColor systemRedColor];
  else if (shieldLvl == 0)
    self.headerLabel.textColor = PChatColorFromARGB(pal.thought_green);
  else
    self.headerLabel.textColor = outgoing ? PChatColorFromARGB(pal.accent) : PChatColorFromARGB(avArgb);

  NSString *repSender =
      [b[@"reply_preview_sender"] isKindOfClass:[NSString class]] ? b[@"reply_preview_sender"] : @"";
  NSString *repSnip =
      [b[@"reply_preview_snippet"] isKindOfClass:[NSString class]] ? b[@"reply_preview_snippet"] : @"";
  if (repSnip.length > 0) {
    self.quoteLabel.text =
        [NSString stringWithFormat:@"| %@: %@", repSender.length ? repSender : @"Reply", repSnip];
    self.quoteLabel.textColor = PChatColorFromARGB(pal.accent);
  } else {
    self.quoteLabel.text = @"";
  }

  NSString *bodyStr = [b[@"body"] isKindOfClass:[NSString class]] ? b[@"body"] : @"";
  NSArray *richSpans = [b[@"rich_spans"] isKindOfClass:[NSArray class]] ? b[@"rich_spans"] : @[];
  self.bodyLabel.attributedText = PChatRichAttributed(richSpans, bodyStr, pal);

  if ([b[@"has_diff_card"] boolValue]) {
    NSString *fp = [b[@"diff_file_path"] isKindOfClass:[NSString class]] ? b[@"diff_file_path"] : @"patch";
    NSString *dst = [b[@"diff_status"] isKindOfClass:[NSString class]] ? b[@"diff_status"] : @"pending";
    NSArray *dlines = [b[@"diff_lines"] isKindOfClass:[NSArray class]] ? b[@"diff_lines"] : @[];
    NSMutableAttributedString *da = [[NSMutableAttributedString alloc] init];
    UIFont *mf = [UIFont monospacedSystemFontOfSize:10.5 weight:UIFontWeightRegular];
    UIFont *mfb = [UIFont monospacedSystemFontOfSize:10.5 weight:UIFontWeightSemibold];
    NSString *dh = [NSString stringWithFormat:@" %@ +%@/-%@ [%@] (Tap to Apply/Rollback)",
                                              fp, b[@"diff_added_lines"] ?: @0,
                                              b[@"diff_removed_lines"] ?: @0, dst];
    [da appendAttributedString:[[NSAttributedString alloc]
                                   initWithString:dh
                                       attributes:@{
                                         NSFontAttributeName : mfb,
                                         NSForegroundColorAttributeName :
                                             [dst isEqualToString:@"blocked"]
                                                 ? [UIColor systemRedColor]
                                                 : PChatColorFromARGB(pal.thought_green)
                                       }]];
    NSUInteger lim = MIN((NSUInteger)6, dlines.count);
    for (NSUInteger di = 0; di < lim; ++di) {
      NSString *dl = [dlines[di] isKindOfClass:[NSString class]] ? dlines[di] : @"";
      UIColor *fg = PChatColorFromARGB(pal.text_secondary);
      if ([dl hasPrefix:@"+"]) fg = PChatColorFromARGB(pal.thought_green);
      else if ([dl hasPrefix:@"-"]) fg = [UIColor systemRedColor];
      [da appendAttributedString:[[NSAttributedString alloc]
                                     initWithString:[NSString stringWithFormat:@"\n %@", dl]
                                         attributes:@{
                                           NSFontAttributeName : mf,
                                           NSForegroundColorAttributeName : fg
                                         }]];
    }
    self.diffLabel.backgroundColor = PChatColorFromARGB(pal.toolbar);
    self.diffLabel.attributedText = da;
  } else {
    self.diffLabel.backgroundColor = [UIColor clearColor];
    self.diffLabel.text = @"";
  }

  NSString *mxc = [b[@"media_mxc_url"] isKindOfClass:[NSString class]] ? b[@"media_mxc_url"] : @"";
  UIImage *decoded = nil;
  if (mxc.length > 0) {
    const char *b64 = pchat_ios_media_bytes_base64(mxc.UTF8String);
    if (b64 && *b64) {
      NSData *rawImg =
          [[NSData alloc] initWithBase64EncodedString:[NSString stringWithUTF8String:b64]
                                              options:NSDataBase64DecodingIgnoreUnknownCharacters];
      if (rawImg)
        decoded = [UIImage imageWithData:rawImg];
    }
  }
  self.mediaImageView.image = decoded;
  self.mediaHeightConstraint.constant = decoded ? 84.0 : 0.0;

  NSArray *pills = [b[@"reaction_pills"] isKindOfClass:[NSArray class]] ? b[@"reaction_pills"] : @[];
  NSInteger thrN = [b[@"thread_reply_count"] integerValue];
  NSMutableString *foot = [NSMutableString string];
  for (NSString *p in pills)
    [foot appendFormat:@"[%@] ", p];
  if (thrN > 0)
    [foot appendFormat:@"| %ld replies", (long)thrN];
  if ([b[@"is_voice_note"] boolValue]) {
    NSInteger durMs = [b[@"voice_duration_ms"] integerValue];
    [foot appendFormat:@" [Voice %.1fs - Tap to Play]", (double)durMs / 1000.0];
  } else if (mxc.length > 0 && !decoded) {
    NSString *fn = [b[@"media_filename"] isKindOfClass:[NSString class]] ? b[@"media_filename"] : mxc;
    [foot appendFormat:@" [Media: %@]", fn];
  }
  if ([b[@"has_pending_hitl"] boolValue])
    [foot appendString:@" [HITL Approval Pending - Tap]"];
  self.footerLabel.text = foot;
  self.footerLabel.textColor = PChatColorFromARGB(pal.accent);
}

- (void)onInlineActionTapped:(UIButton *)sender {
  NSString *verb = sender.accessibilityIdentifier ?: @"reply";
  if (self.onInlineAction)
    self.onInlineAction(self.bubbleIndex, verb);
}
@end

// M292: Full-Screen Native Pinch-to-Zoom UIKit Media Lightbox Controller.
@interface PChatImageLightboxController : UIViewController <UIScrollViewDelegate>
@property(strong, nonatomic) UIImage *image;
@property(copy, nonatomic) NSString *captionTitle;
@property(strong, nonatomic) UIImageView *imageView;
@end

@implementation PChatImageLightboxController
- (void)viewDidLoad {
  [super viewDidLoad];
  self.view.backgroundColor = [UIColor blackColor];
  UIScrollView *sc = [[UIScrollView alloc] initWithFrame:self.view.bounds];
  sc.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
  sc.minimumZoomScale = 1.0;
  sc.maximumZoomScale = 4.0;
  sc.delegate = self;
  self.imageView = [[UIImageView alloc] initWithFrame:sc.bounds];
  self.imageView.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
  self.imageView.contentMode = UIViewContentModeScaleAspectFit;
  self.imageView.image = self.image;
  [sc addSubview:self.imageView];
  [self.view addSubview:sc];

  UIButton *doneBtn = [UIButton buttonWithType:UIButtonTypeSystem];
  doneBtn.translatesAutoresizingMaskIntoConstraints = NO;
  [doneBtn setTitle:@"Done" forState:UIControlStateNormal];
  [doneBtn setTitleColor:[UIColor whiteColor] forState:UIControlStateNormal];
  doneBtn.backgroundColor = [[UIColor blackColor] colorWithAlphaComponent:0.65];
  doneBtn.layer.cornerRadius = 8.0;
  doneBtn.contentEdgeInsets = UIEdgeInsetsMake(6.0, 12.0, 6.0, 12.0);
  [doneBtn addTarget:self action:@selector(onDone) forControlEvents:UIControlEventTouchUpInside];
  [self.view addSubview:doneBtn];

  UILabel *cap = [[UILabel alloc] init];
  cap.translatesAutoresizingMaskIntoConstraints = NO;
  cap.text = self.captionTitle ?: @"Media Lightbox";
  cap.textColor = [UIColor whiteColor];
  cap.font = [UIFont boldSystemFontOfSize:14.0];
  [self.view addSubview:cap];

  UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
  [NSLayoutConstraint activateConstraints:@[
    [doneBtn.topAnchor constraintEqualToAnchor:safe.topAnchor constant:12.0],
    [doneBtn.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-14.0],
    [cap.centerYAnchor constraintEqualToAnchor:doneBtn.centerYAnchor],
    [cap.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:14.0],
  ]];
}

- (UIView *)viewForZoomingInScrollView:(UIScrollView *)scrollView {
  (void)scrollView;
  return self.imageView;
}

- (void)onDone {
  [self dismissViewControllerAnimated:YES completion:nil];
}
@end

// M324: Native UIKit Preferences & Privacy Sheet with real UISwitch & UISegmentedControl.
@interface PChatPreferencesSheetController : UITableViewController
@property(copy, nonatomic) void (^onDismiss)(void);
@property(strong, nonatomic) NSDictionary *prefsDoc;
@end

@implementation PChatPreferencesSheetController
- (void)reloadPrefs {
  const char *raw = pchat_ios_preferences_json();
  NSData *d = raw ? [NSData dataWithBytes:raw length:strlen(raw)] : nil;
  id obj = d ? [NSJSONSerialization JSONObjectWithData:d options:0 error:nil] : nil;
  self.prefsDoc = [obj isKindOfClass:[NSDictionary class]] ? (NSDictionary *)obj : @{};
}

- (void)viewDidLoad {
  [super viewDidLoad];
  self.title = @"Preferences & Privacy";
  self.navigationItem.rightBarButtonItem =
      [[UIBarButtonItem alloc] initWithBarButtonSystemItem:UIBarButtonSystemItemDone
                                                    target:self
                                                    action:@selector(onDoneTapped)];
  [self reloadPrefs];
}

- (void)onDoneTapped {
  [self dismissViewControllerAnimated:YES completion:self.onDismiss];
}

- (NSInteger)numberOfSectionsInTableView:(UITableView *)tableView {
  (void)tableView;
  return 2;
}

- (NSString *)tableView:(UITableView *)tableView titleForHeaderInSection:(NSInteger)section {
  (void)tableView;
  return section == 0 ? @"Privacy, E2EE & Push (UnifiedPush Default)" : @"Receipts, Keymap & Language";
}

- (NSInteger)tableView:(UITableView *)tableView numberOfRowsInSection:(NSInteger)section {
  (void)tableView;
  return section == 0 ? 5 : 3;
}

- (void)onSwitchChanged:(UISwitch *)sw {
  static const char *kKeys[5] = {
      "strip_exif", "dnd", "block_unverified", "auto_encrypt_dms", "allow_nonfree_push"};
  if (sw.tag >= 0 && sw.tag < 5) {
    (void)pchat_ios_preferences_set(kKeys[sw.tag], sw.isOn ? "true" : "false");
    [self reloadPrefs];
  }
}

- (void)onSegmentChanged:(UISegmentedControl *)seg {
  if (seg.tag == 0) {
    static const char *kRR[3] = {"public", "private", "off"};
    NSInteger idx = seg.selectedSegmentIndex;
    if (idx >= 0 && idx < 3)
      (void)pchat_ios_preferences_set("read_receipt_mode", kRR[idx]);
  } else if (seg.tag == 1) {
    static const char *kKM[3] = {"default", "vim", "emacs"};
    NSInteger idx = seg.selectedSegmentIndex;
    if (idx >= 0 && idx < 3)
      (void)pchat_ios_preferences_set("keymap", kKM[idx]);
  } else if (seg.tag == 2) {
    static const char *kLangs[5] = {"en", "de", "ru", "es", "fr"};
    NSInteger idx = seg.selectedSegmentIndex;
    if (idx >= 0 && idx < 5)
      (void)pchat_ios_preferences_set("language", kLangs[idx]);
  }
  [self reloadPrefs];
}

- (UITableViewCell *)tableView:(UITableView *)tableView
         cellForRowAtIndexPath:(NSIndexPath *)indexPath {
  UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault
                                                 reuseIdentifier:nil];
  cell.selectionStyle = UITableViewCellSelectionStyleNone;
  if (indexPath.section == 0) {
    NSArray<NSString *> *titles = @[
      @"Strip EXIF/GPS Metadata", @"Do Not Disturb (DND)", @"Block Unverified Devices",
      @"Auto-Encrypt DMs", @"Optional Non-Free Push (APNs)"
    ];
    NSArray<NSString *> *keys = @[
      @"strip_exif", @"dnd", @"block_unverified", @"auto_encrypt_dms", @"allow_nonfree_push"
    ];
    cell.textLabel.text = titles[(NSUInteger)indexPath.row];
    UISwitch *sw = [[UISwitch alloc] init];
    sw.tag = indexPath.row;
    sw.on = [self.prefsDoc[keys[(NSUInteger)indexPath.row]] boolValue];
    [sw addTarget:self action:@selector(onSwitchChanged:) forControlEvents:UIControlEventValueChanged];
    cell.accessoryView = sw;
  } else if (indexPath.row == 0) {
    cell.textLabel.text = @"Receipts";
    UISegmentedControl *seg =
        [[UISegmentedControl alloc] initWithItems:@[ @"Public", @"Private", @"Off" ]];
    seg.tag = 0;
    NSString *cur = [self.prefsDoc[@"read_receipt_mode"] isKindOfClass:[NSString class]]
                        ? self.prefsDoc[@"read_receipt_mode"]
                        : @"private";
    seg.selectedSegmentIndex = [cur isEqualToString:@"public"] ? 0 : ([cur isEqualToString:@"off"] ? 2 : 1);
    [seg addTarget:self action:@selector(onSegmentChanged:) forControlEvents:UIControlEventValueChanged];
    cell.accessoryView = seg;
  } else if (indexPath.row == 1) {
    cell.textLabel.text = @"Keymap";
    UISegmentedControl *seg =
        [[UISegmentedControl alloc] initWithItems:@[ @"Default", @"Vim", @"Emacs" ]];
    seg.tag = 1;
    NSString *cur =
        [self.prefsDoc[@"keymap"] isKindOfClass:[NSString class]] ? self.prefsDoc[@"keymap"] : @"default";
    seg.selectedSegmentIndex = [cur isEqualToString:@"vim"] ? 1 : ([cur isEqualToString:@"emacs"] ? 2 : 0);
    [seg addTarget:self action:@selector(onSegmentChanged:) forControlEvents:UIControlEventValueChanged];
    cell.accessoryView = seg;
  } else {
    cell.textLabel.text = @"Language";
    UISegmentedControl *seg =
        [[UISegmentedControl alloc] initWithItems:@[ @"EN", @"DE", @"RU", @"ES", @"FR" ]];
    seg.tag = 2;
    NSString *cur =
        [self.prefsDoc[@"language"] isKindOfClass:[NSString class]] ? self.prefsDoc[@"language"] : @"en";
    NSArray<NSString *> *codes = @[ @"en", @"de", @"ru", @"es", @"fr" ];
    NSUInteger found = [codes indexOfObject:cur];
    seg.selectedSegmentIndex = (found == NSNotFound) ? 0 : (NSInteger)found;
    [seg addTarget:self action:@selector(onSegmentChanged:) forControlEvents:UIControlEventValueChanged];
    cell.accessoryView = seg;
  }
  return cell;
}
@end

// M324: Native UIKit Live Search & Jump Sheet (UISearchBar + Scope + UITableView).
@interface PChatSearchSheetController
    : UIViewController <UISearchBarDelegate, UITableViewDataSource, UITableViewDelegate>
@property(copy, nonatomic) void (^onJumpBubble)(NSInteger bubbleIndex);
@property(strong, nonatomic) UISearchBar *searchBar;
@property(strong, nonatomic) UISegmentedControl *scopeSeg;
@property(strong, nonatomic) UITableView *tableView;
@property(strong, nonatomic) NSArray<NSDictionary *> *hits;
@end

@implementation PChatSearchSheetController
- (void)reloadHits {
  NSString *q = self.searchBar.text ?: @"";
  int allRooms = (self.scopeSeg.selectedSegmentIndex == 1) ? 1 : 0;
  const char *raw = pchat_ios_search_global_json(q.UTF8String, allRooms);
  NSData *d = raw ? [NSData dataWithBytes:raw length:strlen(raw)] : nil;
  id obj = d ? [NSJSONSerialization JSONObjectWithData:d options:0 error:nil] : nil;
  NSDictionary *doc = [obj isKindOfClass:[NSDictionary class]] ? (NSDictionary *)obj : @{};
  self.hits = [doc[@"hits"] isKindOfClass:[NSArray class]] ? doc[@"hits"] : @[];
  [self.tableView reloadData];
}

- (void)viewDidLoad {
  [super viewDidLoad];
  self.title = @"Live Search & Jump";
  self.view.backgroundColor = [UIColor systemBackgroundColor];
  self.navigationItem.rightBarButtonItem =
      [[UIBarButtonItem alloc] initWithBarButtonSystemItem:UIBarButtonSystemItemDone
                                                    target:self
                                                    action:@selector(onClose)];
  self.searchBar = [[UISearchBar alloc] init];
  self.searchBar.translatesAutoresizingMaskIntoConstraints = NO;
  self.searchBar.placeholder = @"Keyword, sender:, has:media, has:poll, has:code";
  self.searchBar.delegate = self;
  [self.view addSubview:self.searchBar];

  self.scopeSeg = [[UISegmentedControl alloc] initWithItems:@[ @"This Room", @"All Rooms" ]];
  self.scopeSeg.translatesAutoresizingMaskIntoConstraints = NO;
  self.scopeSeg.selectedSegmentIndex = 0;
  [self.scopeSeg addTarget:self action:@selector(reloadHits) forControlEvents:UIControlEventValueChanged];
  [self.view addSubview:self.scopeSeg];

  self.tableView = [[UITableView alloc] initWithFrame:CGRectZero style:UITableViewStylePlain];
  self.tableView.translatesAutoresizingMaskIntoConstraints = NO;
  self.tableView.dataSource = self;
  self.tableView.delegate = self;
  [self.view addSubview:self.tableView];

  UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
  [NSLayoutConstraint activateConstraints:@[
    [self.searchBar.topAnchor constraintEqualToAnchor:safe.topAnchor],
    [self.searchBar.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor],
    [self.searchBar.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor],
    [self.scopeSeg.topAnchor constraintEqualToAnchor:self.searchBar.bottomAnchor constant:6.0],
    [self.scopeSeg.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:12.0],
    [self.scopeSeg.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-12.0],
    [self.tableView.topAnchor constraintEqualToAnchor:self.scopeSeg.bottomAnchor constant:8.0],
    [self.tableView.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor],
    [self.tableView.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor],
    [self.tableView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
  ]];
  [self reloadHits];
}

- (void)onClose {
  [self dismissViewControllerAnimated:YES completion:nil];
}

- (void)searchBar:(UISearchBar *)searchBar textDidChange:(NSString *)searchText {
  (void)searchBar;
  (void)searchText;
  [self reloadHits];
}

- (NSInteger)tableView:(UITableView *)tableView numberOfRowsInSection:(NSInteger)section {
  (void)tableView;
  (void)section;
  return (NSInteger)self.hits.count;
}

- (UITableViewCell *)tableView:(UITableView *)tableView
         cellForRowAtIndexPath:(NSIndexPath *)indexPath {
  UITableViewCell *cell = [tableView dequeueReusableCellWithIdentifier:@"srchCell"];
  if (!cell)
    cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle
                                  reuseIdentifier:@"srchCell"];
  NSDictionary *h = self.hits[(NSUInteger)indexPath.row];
  cell.textLabel.text = [NSString stringWithFormat:@"[#%@] %@", h[@"bubble_index"] ?: @0,
                                                   h[@"sender"] ?: @""];
  cell.detailTextLabel.text = [h[@"snippet"] isKindOfClass:[NSString class]] ? h[@"snippet"] : @"";
  return cell;
}

- (void)tableView:(UITableView *)tableView didSelectRowAtIndexPath:(NSIndexPath *)indexPath {
  [tableView deselectRowAtIndexPath:indexPath animated:YES];
  NSDictionary *h = self.hits[(NSUInteger)indexPath.row];
  NSInteger bidx = [h[@"bubble_index"] integerValue];
  [self dismissViewControllerAnimated:YES
                           completion:^{
                             if (self.onJumpBubble)
                               self.onJumpBubble(bidx);
                           }];
}
@end

// M334: Native UIKit Room Tools Sheet (Pinned Messages, Members Moderation & MSC3414 Settings).
@interface PChatRoomToolsSheetController : UITableViewController
@property(copy, nonatomic) void (^onDismiss)(void);
@property(strong, nonatomic) NSDictionary *rsDoc;
@end

@implementation PChatRoomToolsSheetController
- (void)reloadRoomDoc {
  const char *raw = pchat_ios_room_settings_json("");
  NSData *d = raw ? [NSData dataWithBytes:raw length:strlen(raw)] : nil;
  id obj = d ? [NSJSONSerialization JSONObjectWithData:d options:0 error:nil] : nil;
  self.rsDoc = [obj isKindOfClass:[NSDictionary class]] ? (NSDictionary *)obj : @{};
}

- (void)viewDidLoad {
  [super viewDidLoad];
  self.title = @"Pinned, Members & Room Shield";
  self.navigationItem.rightBarButtonItem =
      [[UIBarButtonItem alloc] initWithBarButtonSystemItem:UIBarButtonSystemItemDone
                                                    target:self
                                                    action:@selector(onDoneTapped)];
  [self reloadRoomDoc];
}

- (void)onDoneTapped {
  [self dismissViewControllerAnimated:YES completion:self.onDismiss];
}

- (NSInteger)numberOfSectionsInTableView:(UITableView *)tableView {
  (void)tableView;
  return 2;
}

- (NSString *)tableView:(UITableView *)tableView titleForHeaderInSection:(NSInteger)section {
  (void)tableView;
  return section == 0 ? @"Pinned Messages & Moderation" : @"Room Security & MatrixRTC";
}

- (NSInteger)tableView:(UITableView *)tableView numberOfRowsInSection:(NSInteger)section {
  (void)tableView;
  return section == 0 ? 3 : 3;
}

- (void)onEncStateSwitch:(UISwitch *)sw {
  (void)sw;
  (void)pchat_ios_room_settings_action("toggle_enc_state", "");
  [self reloadRoomDoc];
}

- (UITableViewCell *)tableView:(UITableView *)tableView
         cellForRowAtIndexPath:(NSIndexPath *)indexPath {
  UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle
                                                 reuseIdentifier:nil];
  if (indexPath.section == 0) {
    if (indexPath.row == 0) {
      cell.textLabel.text = @"Cycle Pinned Message";
      const char *sum = pchat_ios_human_summary("pinned_members");
      cell.detailTextLabel.text = sum ? [NSString stringWithUTF8String:sum] : @"";
    } else if (indexPath.row == 1) {
      cell.textLabel.text = @"Verify Peer SAS (@peer:matrix.org)";
      cell.detailTextLabel.text = @"Start 7-Emoji Matrix SAS v1 cross-signing";
    } else {
      cell.textLabel.text = @"Kick Peer (MSC4289 Creator-Safe)";
      cell.detailTextLabel.text = @"Enforces Hydra v12 creator immutability";
    }
  } else {
    if (indexPath.row == 0) {
      cell.textLabel.text = @"MSC3414 Encrypted State";
      cell.selectionStyle = UITableViewCellSelectionStyleNone;
      UISwitch *sw = [[UISwitch alloc] init];
      sw.on = [self.rsDoc[@"msc3414_encrypted_state"] boolValue];
      [sw addTarget:self action:@selector(onEncStateSwitch:) forControlEvents:UIControlEventValueChanged];
      cell.accessoryView = sw;
    } else if (indexPath.row == 1) {
      cell.textLabel.text = @"Cycle Join Rule";
      cell.detailTextLabel.text =
          [NSString stringWithFormat:@"Current: %@", self.rsDoc[@"join_rule"] ?: @"invite"];
    } else {
      cell.textLabel.text = @"Join / Ratchet MatrixRTC Call";
      const char *cs = pchat_ios_human_summary("call");
      cell.detailTextLabel.text = cs ? [NSString stringWithUTF8String:cs] : @"";
    }
  }
  return cell;
}

- (void)tableView:(UITableView *)tableView didSelectRowAtIndexPath:(NSIndexPath *)indexPath {
  [tableView deselectRowAtIndexPath:indexPath animated:YES];
  if (indexPath.section == 0) {
    if (indexPath.row == 0)
      (void)pchat_ios_pinned_bar_action("cycle", "");
    else if (indexPath.row == 1)
      (void)pchat_ios_member_action("@peer:matrix.org", "verify_sas");
    else
      (void)pchat_ios_member_action("@peer:matrix.org", "kick");
  } else {
    if (indexPath.row == 1) {
      (void)pchat_ios_room_settings_action("cycle_join_rule", "");
    } else if (indexPath.row == 2) {
      const char *cur = pchat_ios_rtc_bar_json();
      if (cur && strstr(cur, "\"active\":true") != NULL)
        (void)pchat_ios_rtc_bar_action("ratchet", "");
      else
        (void)pchat_ios_rtc_bar_action("join", "");
    }
  }
  [self reloadRoomDoc];
  [self.tableView reloadData];
}
@end

// M349: Native iOS/iPadOS 4-Tab Coding Agent Workbench Sheet (Files | Diff | Agent | Room).
@interface PChatAgentWorkbenchController : UIViewController
@property(strong, nonatomic) UISegmentedControl *tabSeg;
@property(strong, nonatomic) UIProgressView *ctxBar;
@property(strong, nonatomic) UITextView *textView;
@property(copy, nonatomic) void (^onDismiss)(void);
@end

@implementation PChatAgentWorkbenchController
- (void)reloadTab {
  static const char *const kT[4] = {"files", "diff", "agent", "room"};
  NSInteger idx = self.tabSeg.selectedSegmentIndex;
  if (idx < 0 || idx > 3) idx = 2;
  const char *txt = pchat_ios_agent_workbench_text(kT[idx]);
  self.textView.text = (txt && *txt) ? [NSString stringWithUTF8String:txt] : @"";
  // M363: graphical agent context meter on the Agent tab.
  if (self.ctxBar) {
    const char *raw = pchat_ios_context_meter_json();
    NSData *d = raw ? [NSData dataWithBytes:raw length:strlen(raw)] : nil;
    NSDictionary *doc = d ? [NSJSONSerialization JSONObjectWithData:d options:0 error:nil] : nil;
    const BOOL avail =
        (idx == 2) && [doc isKindOfClass:[NSDictionary class]] && [doc[@"available"] boolValue];
    self.ctxBar.hidden = !avail;
    if (avail)
      [self.ctxBar setProgress:(float)([doc[@"pct"] doubleValue] / 100.0) animated:YES];
  }
}

- (void)viewDidLoad {
  [super viewDidLoad];
  pchat_ios_palette pal = pchat_ios_current_palette();
  self.title = @"Coding Agent Workbench";
  self.view.backgroundColor = PChatColorFromARGB(pal.canvas);
  self.navigationItem.rightBarButtonItem =
      [[UIBarButtonItem alloc] initWithBarButtonSystemItem:UIBarButtonSystemItemDone
                                                    target:self
                                                    action:@selector(onDone)];

  self.tabSeg = [[UISegmentedControl alloc] initWithItems:@[ @"Files", @"Diff", @"Agent", @"Room" ]];
  self.tabSeg.translatesAutoresizingMaskIntoConstraints = NO;
  self.tabSeg.selectedSegmentIndex = 2;
  [self.tabSeg addTarget:self action:@selector(reloadTab) forControlEvents:UIControlEventValueChanged];
  [self.view addSubview:self.tabSeg];

  self.ctxBar = [[UIProgressView alloc] initWithProgressViewStyle:UIProgressViewStyleBar];
  self.ctxBar.translatesAutoresizingMaskIntoConstraints = NO;
  self.ctxBar.hidden = YES;
  self.ctxBar.progressTintColor = PChatColorFromARGB(pal.accent);
  self.ctxBar.accessibilityLabel = @"Agent context window used";
  [self.view addSubview:self.ctxBar];

  self.textView = [[UITextView alloc] init];
  self.textView.translatesAutoresizingMaskIntoConstraints = NO;
  self.textView.editable = NO;
  self.textView.font = [UIFont monospacedSystemFontOfSize:12.0 weight:UIFontWeightRegular];
  self.textView.backgroundColor = PChatColorFromARGB(pal.toolbar);
  self.textView.textColor = PChatColorFromARGB(pal.text_primary);
  self.textView.layer.cornerRadius = 8.0;
  [self.view addSubview:self.textView];

  UIStackView *bar = [[UIStackView alloc] init];
  bar.translatesAutoresizingMaskIntoConstraints = NO;
  bar.axis = UILayoutConstraintAxisHorizontal;
  bar.spacing = 8.0;
  bar.distribution = UIStackViewDistributionFillEqually;
  NSArray<NSString *> *lbls = @[ @"Approve", @"Always", @"Deny", @"Refresh" ];
  SEL sels[4] = {@selector(onApprove), @selector(onAlways), @selector(onDeny), @selector(reloadTab)};
  for (NSUInteger i = 0; i < 4; ++i) {
    UIButton *b = [UIButton buttonWithType:UIButtonTypeSystem];
    [b setTitle:lbls[i] forState:UIControlStateNormal];
    b.backgroundColor = PChatColorFromARGB(pal.surface_raised);
    [b setTitleColor:PChatColorFromARGB(pal.text_primary) forState:UIControlStateNormal];
    b.layer.cornerRadius = 6.0;
    [b addTarget:self action:sels[i] forControlEvents:UIControlEventTouchUpInside];
    [bar addArrangedSubview:b];
  }
  [self.view addSubview:bar];

  UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
  [NSLayoutConstraint activateConstraints:@[
    [self.tabSeg.topAnchor constraintEqualToAnchor:safe.topAnchor constant:10.0],
    [self.tabSeg.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:12.0],
    [self.tabSeg.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-12.0],
    [self.ctxBar.topAnchor constraintEqualToAnchor:self.tabSeg.bottomAnchor constant:6.0],
    [self.ctxBar.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:14.0],
    [self.ctxBar.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-14.0],
    [self.textView.topAnchor constraintEqualToAnchor:self.ctxBar.bottomAnchor constant:8.0],
    [self.textView.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:12.0],
    [self.textView.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-12.0],
    [self.textView.bottomAnchor constraintEqualToAnchor:bar.topAnchor constant:-10.0],
    [bar.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:12.0],
    [bar.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-12.0],
    [bar.bottomAnchor constraintEqualToAnchor:safe.bottomAnchor constant:-12.0],
    [bar.heightAnchor constraintEqualToConstant:36.0],
  ]];
  [self reloadTab];
}

- (void)onApprove { (void)pchat_ios_hitl_decide(1); [self reloadTab]; }
- (void)onAlways { (void)pchat_ios_hitl_decide(2); [self reloadTab]; }
- (void)onDeny { (void)pchat_ios_hitl_decide(0); [self reloadTab]; }
- (void)onDone { [self dismissViewControllerAnimated:YES completion:self.onDismiss]; }
@end

@interface PChatViewController
    : UIViewController <UITableViewDataSource, UITableViewDelegate, UITextFieldDelegate,
                        UIDocumentPickerDelegate, UISearchBarDelegate,
                        PHPickerViewControllerDelegate, UNUserNotificationCenterDelegate>
@property(strong, nonatomic) UIView *topBar;
@property(strong, nonatomic) UILabel *titleLabel;
@property(strong, nonatomic) UILabel *statusLabel;
@property(strong, nonatomic) UIButton *roomsBtn;
@property(strong, nonatomic) UIButton *uiModeBtn;
@property(strong, nonatomic) UIButton *searchTopBtn;
@property(strong, nonatomic) UIButton *menuTopBtn;
@property(strong, nonatomic) UIButton *jumpLatestBtn;
@property(strong, nonatomic) UISearchBar *roomFilterBar;
@property(assign, nonatomic) NSInteger lastBubbleCount;
@property(assign, nonatomic) BOOL forceScrollBottom;

@property(strong, nonatomic) UITableView *roomTable;
@property(strong, nonatomic) UISegmentedControl *spaceControl;
@property(strong, nonatomic) UITableView *timelineTable;
@property(strong, nonatomic) UIView *ctxBannerView;
@property(strong, nonatomic) UILabel *ctxBannerLabel;
@property(strong, nonatomic) UIButton *ctxSendStagedBtn;
@property(strong, nonatomic) UIButton *ctxCancelBtn;
@property(strong, nonatomic) NSLayoutConstraint *ctxBannerHeightConstraint;

@property(strong, nonatomic) UIView *radioCard;
@property(strong, nonatomic) UILabel *radioStationLabel;
@property(strong, nonatomic) UILabel *radioTrackLabel;
@property(strong, nonatomic) UIButton *radioPlayBtn;
@property(strong, nonatomic) UIButton *radioEqBtn;
@property(strong, nonatomic) NSArray<UIButton *> *radioSecondaryBtns;
@property(strong, nonatomic) NSArray<UIView *> *spectrumBarViews;

@property(strong, nonatomic) UIScrollView *autocompleteScroll;
@property(strong, nonatomic) UIStackView *autocompleteStack;
@property(strong, nonatomic) NSLayoutConstraint *autocompleteHeightConstraint;

@property(strong, nonatomic) UIScrollView *attachPreviewScroll;
@property(strong, nonatomic) UIStackView *attachPreviewStack;
@property(strong, nonatomic) NSLayoutConstraint *attachPreviewHeightConstraint;
@property(strong, nonatomic) UIView *composerBar;
@property(strong, nonatomic) AVAudioPlayer *voicePlayer;
@property(strong, nonatomic) AVAudioRecorder *voiceRecorder;
@property(copy, nonatomic) NSString *voiceCapturePath;
@property(strong, nonatomic) UIButton *attachBtn;
@property(strong, nonatomic) UIButton *findBtn;
@property(strong, nonatomic) UIButton *voiceBtn;
@property(strong, nonatomic) UIButton *emojiBtn;
@property(strong, nonatomic) UITextField *composerField;
@property(copy, nonatomic) NSString *draftRoomId;
@property(assign, nonatomic) NSInteger lastUnreadNotifs;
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
  (void)pchat_ios_auto_restore_session(PChatSessionVaultPath().UTF8String, kPChatLocalVaultKey);
  [UNUserNotificationCenter currentNotificationCenter].delegate = self;
  [[UNUserNotificationCenter currentNotificationCenter]
      requestAuthorizationWithOptions:(UNAuthorizationOptionAlert | UNAuthorizationOptionSound |
                                      UNAuthorizationOptionBadge)
                    completionHandler:^(BOOL granted, NSError *err) {
                      (void)granted;
                      (void)err;
                    }];
  // M349: Radio dock starts collapsed by default to maximize mobile chat screen space!
  self.radioVisible = NO;
  self.drawerOpen = NO;
  self.forceScrollBottom = YES;

  // M349: Calm 3-action mobile top chrome bar (Chats + Active Room Title/Sub + Mode/Search/Menu).
  self.topBar = [[UIView alloc] init];
  self.topBar.translatesAutoresizingMaskIntoConstraints = NO;
  [self.view addSubview:self.topBar];

  self.roomsBtn = [self makeChip:@"Chats" action:@selector(onToggleDrawer)];
  self.titleLabel = [[UILabel alloc] init];
  self.titleLabel.translatesAutoresizingMaskIntoConstraints = NO;
  self.titleLabel.text = @"Progressive Chat";
  self.titleLabel.font = [UIFont boldSystemFontOfSize:15.5];
  self.titleLabel.lineBreakMode = NSLineBreakByTruncatingTail;

  self.statusLabel = [[UILabel alloc] init];
  self.statusLabel.translatesAutoresizingMaskIntoConstraints = NO;
  self.statusLabel.font = [UIFont systemFontOfSize:11.0];
  self.statusLabel.lineBreakMode = NSLineBreakByTruncatingTail;

  self.uiModeBtn = [self makeChip:@"Clean" action:@selector(onCycleUiMode)];
  self.uiModeBtn.accessibilityLabel = @"UI mode";
  self.searchTopBtn = [self makeChip:@"Find" action:@selector(onOpenSearchSheet)];
  self.menuTopBtn = [self makeChip:@"Menu" action:@selector(onShowMoreMenu)];

  for (UIView *v in @[
         self.roomsBtn, self.titleLabel, self.statusLabel, self.uiModeBtn, self.searchTopBtn,
         self.menuTopBtn
       ]) {
    [self.topBar addSubview:v];
  }

  // Rooms sidebar with Live UISearchBar filter + Space Filter header (M349)
  self.roomTable = [[UITableView alloc] initWithFrame:CGRectZero style:UITableViewStylePlain];
  self.roomTable.translatesAutoresizingMaskIntoConstraints = NO;
  self.roomTable.dataSource = self;
  self.roomTable.delegate = self;
  self.roomTable.accessibilityLabel = @"Chat list";
  self.roomTable.separatorStyle = UITableViewCellSeparatorStyleNone;
  self.roomFilterBar = [[UISearchBar alloc] initWithFrame:CGRectMake(0.0, 0.0, 240.0, 40.0)];
  self.roomFilterBar.placeholder = @"Filter chats...";
  self.roomFilterBar.searchBarStyle = UISearchBarStyleMinimal;
  self.roomFilterBar.delegate = self;
  self.spaceControl = [[UISegmentedControl alloc] initWithItems:@[ @"All" ]];
  self.spaceControl.frame = CGRectMake(6.0, 42.0, 228.0, 28.0);
  self.spaceControl.selectedSegmentIndex = 0;
  [self.spaceControl addTarget:self
                        action:@selector(onSpaceChanged)
              forControlEvents:UIControlEventValueChanged];
  UIView *spHdr = [[UIView alloc] initWithFrame:CGRectMake(0.0, 0.0, 240.0, 74.0)];
  [spHdr addSubview:self.roomFilterBar];
  [spHdr addSubview:self.spaceControl];
  self.roomTable.tableHeaderView = spHdr;
  [self.view addSubview:self.roomTable];

  // Live native Voyage Bubble Timeline with Pull-to-Refresh older history & Jump-to-Latest pill!
  self.timelineTable = [[UITableView alloc] initWithFrame:CGRectZero style:UITableViewStylePlain];
  self.timelineTable.translatesAutoresizingMaskIntoConstraints = NO;
  self.timelineTable.dataSource = self;
  self.timelineTable.delegate = self;
  self.timelineTable.accessibilityLabel = @"Message timeline";
  self.timelineTable.separatorStyle = UITableViewCellSeparatorStyleNone;
  self.timelineTable.rowHeight = UITableViewAutomaticDimension;
  self.timelineTable.estimatedRowHeight = 82.0;
  UIRefreshControl *rc = [[UIRefreshControl alloc] init];
  [rc addTarget:self action:@selector(onPullLoadOlder:) forControlEvents:UIControlEventValueChanged];
  self.timelineTable.refreshControl = rc;
  [self.timelineTable registerClass:[PChatBubbleCell class] forCellReuseIdentifier:@"bubble"];
  [self.view addSubview:self.timelineTable];

  self.jumpLatestBtn = [self makeChip:@"Latest v" action:@selector(onJumpLatestTapped)];
  self.jumpLatestBtn.hidden = YES;
  self.jumpLatestBtn.layer.cornerRadius = 14.0;
  [self.view addSubview:self.jumpLatestBtn];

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
  self.radioEqBtn = [self makeChip:@"EQ:flat" action:@selector(onRadioCycleEQ)];
  UIButton *volDownBtn = [self makeChip:@"V-" action:@selector(onRadioVolDown)];
  UIButton *volUpBtn = [self makeChip:@"V+" action:@selector(onRadioVolUp)];
  self.radioSecondaryBtns = @[ prevBtn, nextBtn, self.radioEqBtn, volDownBtn, volUpBtn ];

  UIStackView *radioBtns = [[UIStackView alloc] initWithArrangedSubviews:@[
    prevBtn, self.radioPlayBtn, nextBtn, self.radioEqBtn, volDownBtn, volUpBtn
  ]];
  radioBtns.translatesAutoresizingMaskIntoConstraints = NO;
  radioBtns.axis = UILayoutConstraintAxisHorizontal;
  radioBtns.spacing = 5.0;

  NSMutableArray<UIView *> *bars = [NSMutableArray arrayWithCapacity:8];
  for (NSInteger bi = 0; bi < 8; ++bi) {
    UIView *bar = [[UIView alloc] initWithFrame:CGRectMake(12.0 + bi * 10.0, 56.0, 7.0, 6.0)];
    bar.layer.cornerRadius = 2.0;
    [self.radioCard addSubview:bar];
    [bars addObject:bar];
  }
  self.spectrumBarViews = bars;

  [self.radioCard addSubview:self.radioStationLabel];
  [self.radioCard addSubview:self.radioTrackLabel];
  [self.radioCard addSubview:radioBtns];

  // M192: Live Tappable Autocomplete Chip Strip above Composer (`/`, `@`, `#`, `:`).
  self.autocompleteScroll = [[UIScrollView alloc] init];
  self.autocompleteScroll.translatesAutoresizingMaskIntoConstraints = NO;
  self.autocompleteScroll.showsHorizontalScrollIndicator = NO;
  [self.view addSubview:self.autocompleteScroll];

  self.autocompleteStack = [[UIStackView alloc] init];
  self.autocompleteStack.translatesAutoresizingMaskIntoConstraints = NO;
  self.autocompleteStack.axis = UILayoutConstraintAxisHorizontal;
  self.autocompleteStack.spacing = 6.0;
  [self.autocompleteScroll addSubview:self.autocompleteStack];

  // M359: visual staged-attachment preview strip with per-file remove buttons.
  self.attachPreviewScroll = [[UIScrollView alloc] init];
  self.attachPreviewScroll.translatesAutoresizingMaskIntoConstraints = NO;
  self.attachPreviewScroll.showsHorizontalScrollIndicator = NO;
  [self.view addSubview:self.attachPreviewScroll];

  self.attachPreviewStack = [[UIStackView alloc] init];
  self.attachPreviewStack.translatesAutoresizingMaskIntoConstraints = NO;
  self.attachPreviewStack.axis = UILayoutConstraintAxisHorizontal;
  self.attachPreviewStack.spacing = 8.0;
  [self.attachPreviewScroll addSubview:self.attachPreviewStack];

  // M292: Live Composer Reply/Edit Context, Staged Files & Typing/Receipts Banner
  self.ctxBannerView = [[UIView alloc] init];
  self.ctxBannerView.translatesAutoresizingMaskIntoConstraints = NO;
  self.ctxBannerView.clipsToBounds = YES;
  [self.view addSubview:self.ctxBannerView];

  self.ctxBannerLabel = [[UILabel alloc] init];
  self.ctxBannerLabel.translatesAutoresizingMaskIntoConstraints = NO;
  self.ctxBannerLabel.font = [UIFont systemFontOfSize:11.5 weight:UIFontWeightMedium];
  [self.ctxBannerView addSubview:self.ctxBannerLabel];

  self.ctxSendStagedBtn = [self makeChip:@"Send Files" action:@selector(onSendStagedFiles)];
  self.ctxCancelBtn = [self makeChip:@"X" action:@selector(onCancelComposerCtx)];
  [self.ctxBannerView addSubview:self.ctxSendStagedBtn];
  [self.ctxBannerView addSubview:self.ctxCancelBtn];

  // Voyage Classic Flat Composer
  self.composerBar = [[UIView alloc] init];
  self.composerBar.translatesAutoresizingMaskIntoConstraints = NO;
  [self.view addSubview:self.composerBar];

  self.attachBtn = [self makeChip:@"+" action:@selector(onAttachTray)];
  self.attachBtn.accessibilityLabel = @"Attach file";
  self.findBtn = [self makeChip:@"Find" action:@selector(onSearchTimeline)];
  self.voiceBtn = [self makeChip:@"Mic" action:@selector(onVoiceRecordToggle)];
  self.voiceBtn.accessibilityLabel = @"Record voice note";
  self.emojiBtn = [self makeChip:@":)" action:@selector(onEmojiPicker)];
  self.emojiBtn.accessibilityLabel = @"Emoji picker";
  self.composerField = [[UITextField alloc] init];
  self.composerField.translatesAutoresizingMaskIntoConstraints = NO;
  self.composerField.placeholder = @"Message or /help, /login, /e2ee, /eq, /adblock, /agent...";
  self.composerField.font = [UIFont systemFontOfSize:15.0];
  self.composerField.returnKeyType = UIReturnKeySend;
  self.composerField.autocorrectionType = UITextAutocorrectionTypeNo;
  self.composerField.autocapitalizationType = UITextAutocapitalizationTypeNone;
  self.composerField.delegate = self;
  self.composerField.accessibilityLabel = @"Message composer";
  [self.composerField addTarget:self
                         action:@selector(onComposerChanged)
               forControlEvents:UIControlEventEditingChanged];

  self.sendBtn = [self makeChip:@"Send" action:@selector(onSendTapped)];
  self.sendBtn.accessibilityLabel = @"Send message";
  [self.composerBar addSubview:self.attachBtn];
  [self.composerBar addSubview:self.findBtn];
  [self.composerBar addSubview:self.voiceBtn];
  [self.composerBar addSubview:self.emojiBtn];
  [self.composerBar addSubview:self.composerField];
  [self.composerBar addSubview:self.sendBtn];

  UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
  self.sidebarWidthConstraint = [self.roomTable.widthAnchor constraintEqualToConstant:0.0];
  self.radioHeightConstraint = [self.radioCard.heightAnchor constraintEqualToConstant:0.0];
  self.autocompleteHeightConstraint =
      [self.autocompleteScroll.heightAnchor constraintEqualToConstant:0.0];
  self.attachPreviewHeightConstraint =
      [self.attachPreviewScroll.heightAnchor constraintEqualToConstant:0.0];
  self.ctxBannerHeightConstraint = [self.ctxBannerView.heightAnchor constraintEqualToConstant:26.0];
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

    [self.menuTopBtn.trailingAnchor constraintEqualToAnchor:self.topBar.trailingAnchor constant:-10.0],
    [self.menuTopBtn.centerYAnchor constraintEqualToAnchor:self.topBar.centerYAnchor],
    [self.searchTopBtn.trailingAnchor constraintEqualToAnchor:self.menuTopBtn.leadingAnchor constant:-6.0],
    [self.searchTopBtn.centerYAnchor constraintEqualToAnchor:self.topBar.centerYAnchor],
    [self.uiModeBtn.trailingAnchor constraintEqualToAnchor:self.searchTopBtn.leadingAnchor constant:-6.0],
    [self.uiModeBtn.centerYAnchor constraintEqualToAnchor:self.topBar.centerYAnchor],
    [self.titleLabel.trailingAnchor constraintLessThanOrEqualToAnchor:self.uiModeBtn.leadingAnchor constant:-8.0],
    [self.statusLabel.trailingAnchor constraintLessThanOrEqualToAnchor:self.uiModeBtn.leadingAnchor constant:-8.0],

    [self.jumpLatestBtn.trailingAnchor constraintEqualToAnchor:self.timelineTable.trailingAnchor constant:-12.0],
    [self.jumpLatestBtn.bottomAnchor constraintEqualToAnchor:self.timelineTable.bottomAnchor constant:-10.0],

    // Sidebar + Main timeline
    [self.roomTable.topAnchor constraintEqualToAnchor:self.topBar.bottomAnchor],
    [self.roomTable.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
    [self.roomTable.bottomAnchor constraintEqualToAnchor:self.autocompleteScroll.topAnchor],
    self.sidebarWidthConstraint,

    [self.timelineTable.topAnchor constraintEqualToAnchor:self.topBar.bottomAnchor],
    [self.timelineTable.leadingAnchor constraintEqualToAnchor:self.roomTable.trailingAnchor],
    [self.timelineTable.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
    [self.timelineTable.bottomAnchor constraintEqualToAnchor:self.radioCard.topAnchor],

    // Progressive Radio dock
    [self.radioCard.leadingAnchor constraintEqualToAnchor:self.roomTable.trailingAnchor],
    [self.radioCard.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
    [self.radioCard.bottomAnchor constraintEqualToAnchor:self.autocompleteScroll.topAnchor],
    self.radioHeightConstraint,

    // Autocomplete strip above composer context banner
    [self.autocompleteScroll.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
    [self.autocompleteScroll.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
    [self.autocompleteScroll.bottomAnchor constraintEqualToAnchor:self.attachPreviewScroll.topAnchor],
    [self.attachPreviewScroll.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
    [self.attachPreviewScroll.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
    [self.attachPreviewScroll.bottomAnchor constraintEqualToAnchor:self.ctxBannerView.topAnchor],
    self.attachPreviewHeightConstraint,
    [self.attachPreviewStack.leadingAnchor constraintEqualToAnchor:self.attachPreviewScroll.leadingAnchor
                                                          constant:10.0],
    [self.attachPreviewStack.trailingAnchor constraintEqualToAnchor:self.attachPreviewScroll.trailingAnchor
                                                           constant:-10.0],
    [self.attachPreviewStack.centerYAnchor constraintEqualToAnchor:self.attachPreviewScroll.centerYAnchor],
    [self.attachPreviewStack.heightAnchor constraintEqualToConstant:54.0],
    self.autocompleteHeightConstraint,
    [self.autocompleteStack.leadingAnchor constraintEqualToAnchor:self.autocompleteScroll.leadingAnchor constant:10.0],
    [self.autocompleteStack.trailingAnchor constraintEqualToAnchor:self.autocompleteScroll.trailingAnchor constant:-10.0],
    [self.autocompleteStack.centerYAnchor constraintEqualToAnchor:self.autocompleteScroll.centerYAnchor],

    // Composer Reply/Edit Context & Typing/Receipts Banner
    [self.ctxBannerView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
    [self.ctxBannerView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
    [self.ctxBannerView.bottomAnchor constraintEqualToAnchor:self.composerBar.topAnchor],
    self.ctxBannerHeightConstraint,
    [self.ctxBannerLabel.leadingAnchor constraintEqualToAnchor:self.ctxBannerView.leadingAnchor constant:10.0],
    [self.ctxBannerLabel.centerYAnchor constraintEqualToAnchor:self.ctxBannerView.centerYAnchor],
    [self.ctxBannerLabel.trailingAnchor constraintLessThanOrEqualToAnchor:self.ctxSendStagedBtn.leadingAnchor constant:-6.0],
    [self.ctxCancelBtn.trailingAnchor constraintEqualToAnchor:self.ctxBannerView.trailingAnchor constant:-8.0],
    [self.ctxCancelBtn.centerYAnchor constraintEqualToAnchor:self.ctxBannerView.centerYAnchor],
    [self.ctxSendStagedBtn.trailingAnchor constraintEqualToAnchor:self.ctxCancelBtn.leadingAnchor constant:-6.0],
    [self.ctxSendStagedBtn.centerYAnchor constraintEqualToAnchor:self.ctxBannerView.centerYAnchor],

    [self.radioStationLabel.topAnchor constraintEqualToAnchor:self.radioCard.topAnchor constant:6.0],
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

    [self.attachBtn.leadingAnchor constraintEqualToAnchor:self.composerBar.leadingAnchor constant:8.0],
    [self.attachBtn.centerYAnchor constraintEqualToAnchor:self.composerBar.centerYAnchor],
    [self.findBtn.leadingAnchor constraintEqualToAnchor:self.attachBtn.trailingAnchor constant:5.0],
    [self.findBtn.centerYAnchor constraintEqualToAnchor:self.composerBar.centerYAnchor],
    [self.voiceBtn.leadingAnchor constraintEqualToAnchor:self.findBtn.trailingAnchor constant:6.0],
    [self.voiceBtn.centerYAnchor constraintEqualToAnchor:self.composerBar.centerYAnchor],
    [self.emojiBtn.leadingAnchor constraintEqualToAnchor:self.voiceBtn.trailingAnchor constant:6.0],
    [self.emojiBtn.centerYAnchor constraintEqualToAnchor:self.composerBar.centerYAnchor],
    [self.composerField.leadingAnchor constraintEqualToAnchor:self.emojiBtn.trailingAnchor constant:8.0],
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
  (void)pchat_ios_enqueue_async_sync();
  if (pchat_ios_poll_worker() != 0 || pchat_ios_radio_is_playing() != 0)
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

  // M349: Active Room Header title & clean human subtitle + Clean/Pro/Agent UI Mode badge.
  const char *hdrRaw = pchat_ios_active_room_header_json();
  NSData *hdrData = hdrRaw ? [NSData dataWithBytes:hdrRaw length:strlen(hdrRaw)] : nil;
  NSDictionary *hdrDoc =
      hdrData ? [NSJSONSerialization JSONObjectWithData:hdrData options:0 error:nil] : @{};
  if ([hdrDoc isKindOfClass:[NSDictionary class]]) {
    NSString *rt = [hdrDoc[@"title"] isKindOfClass:[NSString class]] ? hdrDoc[@"title"] : @"Progressive Chat";
    NSString *rs = [hdrDoc[@"subtitle"] isKindOfClass:[NSString class]] ? hdrDoc[@"subtitle"] : @"";
    self.titleLabel.text = rt;
    const char *pres = pchat_ios_presence_badge();
    self.statusLabel.text =
        (pres && *pres) ? [NSString stringWithFormat:@"%@  |  %s", rs, pres] : rs;
    if ([hdrDoc[@"e2ee_state"] isKindOfClass:[NSString class]] &&
        [hdrDoc[@"e2ee_state"] isEqualToString:@"verified"]) {
      self.statusLabel.textColor = cGreen;
    }
  }
  // M370: unread messages bump the app badge and give a haptic cue while the app runs.
  {
    const char *notifRaw = pchat_ios_pending_notifications_json();
    NSData *notifData =
        notifRaw ? [NSData dataWithBytes:notifRaw length:strlen(notifRaw)] : nil;
    NSDictionary *notifDoc =
        notifData ? [NSJSONSerialization JSONObjectWithData:notifData options:0 error:nil] : nil;
    const NSInteger unread =
        [notifDoc isKindOfClass:[NSDictionary class]] ? [notifDoc[@"unread_count"] integerValue] : 0;
    [UIApplication sharedApplication].applicationIconBadgeNumber = unread;
    if (unread > self.lastUnreadNotifs && unread > 0) {
      UIImpactFeedbackGenerator *gen =
          [[UIImpactFeedbackGenerator alloc] initWithStyle:UIImpactFeedbackStyleLight];
      [gen impactOccurred];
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
    self.lastUnreadNotifs = unread;
  }

  // M367: per-room composer drafts survive room switches and app restarts.
  {
    const char *ridRaw = pchat_ios_active_room_id();
    NSString *ridNow = ridRaw ? [NSString stringWithUTF8String:ridRaw] : @"";
    if (![ridNow isEqualToString:self.draftRoomId ?: @""]) {
      if ((self.draftRoomId ?: @"").length > 0)
        pchat_ios_store_draft(self.draftRoomId.UTF8String,
                             (self.composerField.text ?: @"").UTF8String);
      const char *saved = pchat_ios_draft_for_room(ridNow.UTF8String);
      self.composerField.text = (saved && *saved) ? [NSString stringWithUTF8String:saved] : @"";
      self.draftRoomId = ridNow;
    }
  }
  const char *um = pchat_ios_ui_mode();
  BOOL isClean = (!um || strcmp(um, "clean") == 0);
  NSString *umLbl = isClean ? @"Clean" : ((um && strcmp(um, "agent") == 0) ? @"Agent" : @"Pro");
  [self.uiModeBtn setTitle:umLbl forState:UIControlStateNormal];
  self.spaceControl.hidden = isClean;

  const char *dropRaw = pchat_ios_dropped_files_json();
  NSData *dropData = dropRaw ? [NSData dataWithBytes:dropRaw length:strlen(dropRaw)] : nil;
  NSDictionary *dropDoc =
      dropData ? [NSJSONSerialization JSONObjectWithData:dropData options:0 error:nil] : nil;
  NSString *dropSum = [dropDoc isKindOfClass:[NSDictionary class]] ? dropDoc[@"summary"] : nil;

  for (UIButton *b in @[ self.roomsBtn, self.searchTopBtn, self.menuTopBtn, self.attachBtn, self.findBtn, self.voiceBtn, self.emojiBtn ]) {
    b.backgroundColor = cRaised;
    [b setTitleColor:cText forState:UIControlStateNormal];
  }
  self.uiModeBtn.backgroundColor = isClean ? cRaised : cAccent;
  [self.uiModeBtn setTitleColor:(isClean ? cAccent : [UIColor blackColor]) forState:UIControlStateNormal];
  self.jumpLatestBtn.backgroundColor = cAccent;
  [self.jumpLatestBtn setTitleColor:[UIColor blackColor] forState:UIControlStateNormal];
  self.autocompleteScroll.backgroundColor = cSidebar;

  self.roomTable.backgroundColor = cSidebar;
  [self.roomTable reloadData];

  // Smart non-jumping auto-scroll on iOS/iPadOS!
  CGFloat maxY = self.timelineTable.contentOffset.y + self.timelineTable.bounds.size.height;
  BOOL wasNearBottom = (self.timelineTable.contentSize.height <= self.timelineTable.bounds.size.height + 60.0) ||
                       (maxY >= self.timelineTable.contentSize.height - 90.0);
  self.timelineTable.backgroundColor = cCanvas;
  [self.timelineTable reloadData];
  NSInteger bCount = (NSInteger)pchat_ios_bubble_count();
  if (bCount > 0 && (self.forceScrollBottom || (wasNearBottom && bCount != self.lastBubbleCount))) {
    NSIndexPath *last = [NSIndexPath indexPathForRow:bCount - 1 inSection:0];
    [self.timelineTable scrollToRowAtIndexPath:last
                              atScrollPosition:UITableViewScrollPositionBottom
                                      animated:NO];
    wasNearBottom = YES;
  }
  self.forceScrollBottom = NO;
  self.lastBubbleCount = bCount;
  self.jumpLatestBtn.hidden = (wasNearBottom || bCount == 0);

  self.radioCard.backgroundColor = cToolbar;
  self.radioHeightConstraint.constant = self.radioVisible ? 74.0 : 0.0;
  const char *stName = pchat_ios_radio_station_name();
  const char *track = pchat_ios_radio_now_playing();
  const char *eqName = pchat_ios_eq_preset_name();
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
  [self.radioEqBtn setTitle:[NSString stringWithFormat:@"EQ:%s", eqName ? eqName : "flat"]
                   forState:UIControlStateNormal];
  for (UIButton *b in self.radioSecondaryBtns) {
    b.backgroundColor = cRaised;
    [b setTitleColor:cText forState:UIControlStateNormal];
  }
  const char *specRaw = pchat_ios_spectrum_16_json();
  NSData *specData = specRaw ? [NSData dataWithBytes:specRaw length:strlen(specRaw)] : nil;
  NSDictionary *specDoc =
      specData ? [NSJSONSerialization JSONObjectWithData:specData options:0 error:nil] : nil;
  NSArray *specBars = [specDoc isKindOfClass:[NSDictionary class]] ? specDoc[@"bars"] : nil;
  for (NSUInteger bi = 0; bi < self.spectrumBarViews.count; ++bi) {
    UIView *bv = self.spectrumBarViews[bi];
    double lvl = (bi * 2 < specBars.count) ? [specBars[bi * 2] doubleValue] : 0.1;
    CGFloat bh = (CGFloat)MAX(3.0, MIN(22.0, lvl * 22.0));
    bv.frame = CGRectMake(12.0 + bi * 10.0, 68.0 - bh, 7.0, bh);
    bv.backgroundColor = (lvl > 0.55) ? cAccent : cGreen;
    bv.hidden = !self.radioVisible;
  }

  self.composerBar.backgroundColor = cToolbar;
  self.composerField.textColor = cText;
  self.sendBtn.backgroundColor = cAccent;
  [self.sendBtn setTitleColor:[UIColor blackColor] forState:UIControlStateNormal];

  // M292: Refresh Space Filter segments & Composer Context / Typing strip.
  size_t spN = pchat_ios_space_count();
  NSUInteger wantSegs = (NSUInteger)MIN((size_t)4, MAX((size_t)1, spN));
  if (self.spaceControl.numberOfSegments != wantSegs) {
    [self.spaceControl removeAllSegments];
    for (NSUInteger si = 0; si < wantSegs; ++si) {
      const char *sl = pchat_ios_space_label((size_t)si);
      NSString *sLbl = (sl && *sl) ? [NSString stringWithUTF8String:sl] : @"All";
      if (sLbl.length > 9)
        sLbl = [sLbl substringToIndex:9];
      [self.spaceControl insertSegmentWithTitle:sLbl atIndex:si animated:NO];
    }
    self.spaceControl.selectedSegmentIndex = 0;
  }

  [self refreshAttachmentPreviewStrip:pal];
  self.ctxBannerView.backgroundColor = cSidebar;
  const char *ctxRaw = pchat_ios_composer_context_json();
  NSData *ctxData = ctxRaw ? [NSData dataWithBytes:ctxRaw length:strlen(ctxRaw)] : nil;
  NSDictionary *ctxDoc =
      ctxData ? [NSJSONSerialization JSONObjectWithData:ctxData options:0 error:nil] : nil;
  BOOL ctxActive = [ctxDoc isKindOfClass:[NSDictionary class]] && [ctxDoc[@"active"] boolValue];
  NSString *ctxBanner = [ctxDoc isKindOfClass:[NSDictionary class]] ? ctxDoc[@"banner"] : nil;
  BOOL hasDrop = ([dropSum isKindOfClass:[NSString class]] && dropSum.length > 0);
  if (ctxActive && [ctxBanner isKindOfClass:[NSString class]] && ctxBanner.length > 0) {
    self.ctxBannerLabel.text = ctxBanner;
    self.ctxBannerLabel.textColor = cAccent;
    self.ctxCancelBtn.hidden = NO;
    self.ctxSendStagedBtn.hidden = !hasDrop;
  } else if (hasDrop) {
    self.ctxBannerLabel.text = dropSum;
    self.ctxBannerLabel.textColor = cGreen;
    self.ctxCancelBtn.hidden = NO;
    self.ctxSendStagedBtn.hidden = NO;
  } else {
    const char *tb = pchat_ios_typing_receipts_bar();
    self.ctxBannerLabel.text = tb ? [NSString stringWithUTF8String:tb] : @"";
    self.ctxBannerLabel.textColor = cSub;
    self.ctxCancelBtn.hidden = YES;
    self.ctxSendStagedBtn.hidden = YES;
  }
  self.ctxSendStagedBtn.backgroundColor = cGreen;
  [self.ctxSendStagedBtn setTitleColor:[UIColor blackColor] forState:UIControlStateNormal];
  self.ctxCancelBtn.backgroundColor = cRaised;
  [self.ctxCancelBtn setTitleColor:cText forState:UIControlStateNormal];
}


// M359: staged attachment preview strip with real thumbnails and per-file removal.
- (void)refreshAttachmentPreviewStrip:(pchat_ios_palette)pal {
  const char *raw = pchat_ios_attachment_preview_strip_json();
  NSData *d = raw ? [NSData dataWithBytes:raw length:strlen(raw)] : nil;
  NSDictionary *doc = d ? [NSJSONSerialization JSONObjectWithData:d options:0 error:nil] : nil;
  NSArray *cards = [doc isKindOfClass:[NSDictionary class]] &&
                           [doc[@"cards"] isKindOfClass:[NSArray class]]
                       ? doc[@"cards"]
                       : @[];
  const NSUInteger n = MIN((NSUInteger)6, cards.count);
  self.attachPreviewHeightConstraint.constant = (n > 0) ? 58.0 : 0.0;
  self.attachPreviewScroll.hidden = (n == 0);
  if (n > 0 && self.attachPreviewStack.arrangedSubviews.count == n)
    return;
  for (UIView *v in [self.attachPreviewStack.arrangedSubviews copy]) {
    [self.attachPreviewStack removeArrangedSubview:v];
    [v removeFromSuperview];
  }
  for (NSUInteger i = 0; i < n; ++i) {
    NSDictionary *c = [cards[i] isKindOfClass:[NSDictionary class]] ? (NSDictionary *)cards[i] : @{};
    UIView *card = [[UIView alloc] init];
    card.translatesAutoresizingMaskIntoConstraints = NO;
    card.backgroundColor = PChatColorFromARGB(pal.toolbar);
    card.layer.cornerRadius = 8.0;
    [NSLayoutConstraint activateConstraints:@[
      [card.widthAnchor constraintEqualToConstant:104.0],
      [card.heightAnchor constraintEqualToConstant:52.0],
    ]];

    UIImageView *iv = [[UIImageView alloc] init];
    iv.translatesAutoresizingMaskIntoConstraints = NO;
    iv.contentMode = UIViewContentModeScaleAspectFill;
    iv.clipsToBounds = YES;
    iv.layer.cornerRadius = 6.0;
    NSString *b64 = [c[@"thumb_b64"] isKindOfClass:[NSString class]] ? c[@"thumb_b64"] : @"";
    if (b64.length > 0) {
      NSData *td = [[NSData alloc] initWithBase64EncodedString:b64
                                                      options:NSDataBase64DecodingIgnoreUnknownCharacters];
      if (td)
        iv.image = [UIImage imageWithData:td];
    }
    [card addSubview:iv];

    UILabel *name = [[UILabel alloc] init];
    name.translatesAutoresizingMaskIntoConstraints = NO;
    name.font = [UIFont systemFontOfSize:9.0];
    name.textColor = PChatColorFromARGB(pal.text_secondary);
    name.lineBreakMode = NSLineBreakByTruncatingMiddle;
    name.text = [c[@"filename"] isKindOfClass:[NSString class]] ? c[@"filename"] : @"file";

    UIButton *xBtn = [UIButton buttonWithType:UIButtonTypeSystem];
    xBtn.translatesAutoresizingMaskIntoConstraints = NO;
    [xBtn setTitle:@"x" forState:UIControlStateNormal];
    xBtn.titleLabel.font = [UIFont boldSystemFontOfSize:10.0];
    [xBtn setTitleColor:PChatColorFromARGB(pal.text_primary) forState:UIControlStateNormal];
    xBtn.backgroundColor = [PChatColorFromARGB(pal.canvas) colorWithAlphaComponent:0.75];
    xBtn.layer.cornerRadius = 8.0;
    xBtn.tag = (NSInteger)i;
    xBtn.accessibilityLabel = [NSString stringWithFormat:@"Remove %@", name.text];
    [xBtn addTarget:self
                  action:@selector(onRemoveStagedAttachment:)
        forControlEvents:UIControlEventTouchUpInside];

    [card addSubview:name];
    [card addSubview:xBtn];
    [NSLayoutConstraint activateConstraints:@[
      [iv.leadingAnchor constraintEqualToAnchor:card.leadingAnchor constant:3.0],
      [iv.topAnchor constraintEqualToAnchor:card.topAnchor constant:3.0],
      [iv.widthAnchor constraintEqualToConstant:38.0],
      [iv.heightAnchor constraintEqualToConstant:38.0],
      [name.leadingAnchor constraintEqualToAnchor:iv.trailingAnchor constant:4.0],
      [name.trailingAnchor constraintEqualToAnchor:card.trailingAnchor constant:-4.0],
      [name.topAnchor constraintEqualToAnchor:card.topAnchor constant:4.0],
      [xBtn.trailingAnchor constraintEqualToAnchor:card.trailingAnchor constant:-2.0],
      [xBtn.bottomAnchor constraintEqualToAnchor:card.bottomAnchor constant:-2.0],
      [xBtn.widthAnchor constraintEqualToConstant:16.0],
      [xBtn.heightAnchor constraintEqualToConstant:16.0],
    ]];
    [self.attachPreviewStack addArrangedSubview:card];
  }
}

- (void)onRemoveStagedAttachment:(UIButton *)sender {
  (void)pchat_ios_remove_dropped_file((size_t)MAX(0, sender.tag));
  [self refreshUI];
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

- (void)onCycleUiMode {
  pchat_ios_haptic_light();
  const char *m = pchat_ios_cycle_ui_mode();
  if (m && strcmp(m, "agent") == 0)
    [self onOpenAgentWorkbench];
  [self refreshUI];
}

- (void)onOpenSearchSheet {
  pchat_ios_haptic_light();
  PChatSearchSheetController *sc = [[PChatSearchSheetController alloc] init];
  __weak PChatViewController *weakSelf = self;
  sc.onJumpBubble = ^(NSInteger bidx) {
    if (bidx >= 0 && bidx < (NSInteger)pchat_ios_bubble_count()) {
      [weakSelf.timelineTable scrollToRowAtIndexPath:[NSIndexPath indexPathForRow:bidx inSection:0]
                                    atScrollPosition:UITableViewScrollPositionMiddle
                                            animated:YES];
    }
  };
  UINavigationController *nav = [[UINavigationController alloc] initWithRootViewController:sc];
  [self presentViewController:nav animated:YES completion:nil];
}

- (void)onOpenAgentWorkbench {
  pchat_ios_haptic_light();
  PChatAgentWorkbenchController *wb = [[PChatAgentWorkbenchController alloc] init];
  __weak PChatViewController *weakSelf = self;
  wb.onDismiss = ^{
    [weakSelf refreshUI];
  };
  UINavigationController *nav = [[UINavigationController alloc] initWithRootViewController:wb];
  [self presentViewController:nav animated:YES completion:nil];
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
    [self refreshUI];
  }
  completionHandler();
}

- (void)onPullLoadOlder:(UIRefreshControl *)rc {
  pchat_ios_haptic_light();
  (void)pchat_ios_load_older_messages(30);
  [rc endRefreshing];
  [self refreshUI];
}

- (void)onJumpLatestTapped {
  pchat_ios_haptic_light();
  (void)pchat_ios_jump_to_latest();
  self.forceScrollBottom = YES;
  [self refreshUI];
}

- (void)searchBar:(UISearchBar *)searchBar textDidChange:(NSString *)searchText {
  if (searchBar == self.roomFilterBar) {
    pchat_ios_set_sidebar_filter((searchText ?: @"").UTF8String);
    [self refreshUI];
  }
}

- (void)onShowMoreMenu {
  pchat_ios_haptic_light();
  UIAlertController *sheet =
      [UIAlertController alertControllerWithTitle:@"Progressive Chat"
                                          message:[NSString stringWithUTF8String:pchat_ios_human_summary("sync")]
                                   preferredStyle:UIAlertControllerStyleActionSheet];
  __weak PChatViewController *weakSelf = self;
  [sheet addAction:[UIAlertAction actionWithTitle:@"Connect Account (Matrix / IRC / XMPP / AI)"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *a) {
                                            (void)a;
                                            [weakSelf onConnectWizard];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Coding Agent Workbench (Files / Diff / HITL)"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *a) {
                                            (void)a;
                                            [weakSelf onOpenAgentWorkbench];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Preferences & Privacy"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *a) {
                                            (void)a;
                                            PChatPreferencesSheetController *pc =
                                                [[PChatPreferencesSheetController alloc]
                                                    initWithStyle:UITableViewStyleInsetGrouped];
                                            pc.onDismiss = ^{ [weakSelf refreshUI]; };
                                            UINavigationController *nav =
                                                [[UINavigationController alloc] initWithRootViewController:pc];
                                            [weakSelf presentViewController:nav animated:YES completion:nil];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Pinned, Members & Room Shield"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *a) {
                                            (void)a;
                                            PChatRoomToolsSheetController *rt =
                                                [[PChatRoomToolsSheetController alloc]
                                                    initWithStyle:UITableViewStyleInsetGrouped];
                                            rt.onDismiss = ^{ [weakSelf refreshUI]; };
                                            UINavigationController *nav =
                                                [[UINavigationController alloc] initWithRootViewController:rt];
                                            [weakSelf presentViewController:nav animated:YES completion:nil];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:self.radioVisible ? @"Hide Radio Player" : @"Show Radio Player"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *a) {
                                            (void)a;
                                            [weakSelf onToggleRadioCard];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Cycle Theme (Dark / OLED / Light)"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *a) {
                                            (void)a;
                                            [weakSelf onCycleTheme];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Cycle Accent Color"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *a) {
                                            (void)a;
                                            [weakSelf onCycleAccent];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Security & E2EE Diagnostics"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *a) {
                                            (void)a;
                                            [weakSelf onShowE2EE];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Full Inspector Hub (7 Tabs)"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *a) {
                                            (void)a;
                                            [weakSelf onShowWorkspaceHub];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:nil]];
  if (sheet.popoverPresentationController) {
    sheet.popoverPresentationController.sourceView = self.menuTopBtn;
    sheet.popoverPresentationController.sourceRect = self.menuTopBtn.bounds;
  }
  [self presentViewController:sheet animated:YES completion:nil];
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
  [alert addAction:[UIAlertAction actionWithTitle:@"Post-Quantum Self-Test (ML-KEM-768+XMSS+PQDR)"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            const char *pq = pchat_ios_pq_run_self_test();
                                            NSString *ptxt =
                                                pq ? [NSString stringWithUTF8String:pq] : @"OK";
                                            UIAlertController *pa = [UIAlertController
                                                alertControllerWithTitle:@"Post-Quantum Hybrid E2EE"
                                                                 message:ptxt
                                                          preferredStyle:UIAlertControllerStyleAlert];
                                            [pa addAction:[UIAlertAction
                                                              actionWithTitle:@"Close"
                                                                        style:UIAlertActionStyleCancel
                                                                      handler:nil]];
                                            [self presentViewController:pa animated:YES completion:nil];
                                            [self refreshUI];
                                          }]];
  [alert addAction:[UIAlertAction
                       actionWithTitle:[NSString stringWithFormat:@"Keymap Mode (%s -> Cycle)",
                                                                  pchat_ios_keymap_label()]
                                 style:UIAlertActionStyleDefault
                               handler:^(UIAlertAction *action) {
                                 (void)action;
                                 (void)pchat_ios_keymap_cycle();
                                 [self refreshUI];
                               }]];
  [alert addAction:[UIAlertAction
                       actionWithTitle:[NSString stringWithFormat:@"Agent Mode (%s -> Cycle)",
                                                                  pchat_ios_agent_mode()]
                                 style:UIAlertActionStyleDefault
                               handler:^(UIAlertAction *action) {
                                 (void)action;
                                 (void)pchat_ios_cycle_agent_mode();
                                 [self refreshUI];
                               }]];
  [alert addAction:[UIAlertAction
                       actionWithTitle:@"Workspace File Explorer (M201)"
                                 style:UIAlertActionStyleDefault
                               handler:^(UIAlertAction *action) {
                                 (void)action;
                                 const char *wf = pchat_ios_human_summary("files");
                                 NSString *txt =
                                     wf ? [NSString stringWithUTF8String:wf] : @"Workspace empty";
                                 if (txt.length > 900)
                                   txt = [[txt substringToIndex:897] stringByAppendingString:@"..."];
                                 UIAlertController *fa = [UIAlertController
                                     alertControllerWithTitle:@"Workspace File Tree"
                                                      message:txt
                                               preferredStyle:UIAlertControllerStyleAlert];
                                 [fa addAction:[UIAlertAction actionWithTitle:@"Close"
                                                                        style:UIAlertActionStyleCancel
                                                                      handler:nil]];
                                 [self presentViewController:fa animated:YES completion:nil];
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
                                            const char *doc = pchat_ios_human_summary("doctor");
                                            NSString *txt = doc ? [NSString stringWithUTF8String:doc] : @"OK";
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
  (void)pchat_ios_sas_modal_action("open_sas", "@peer:matrix.org");
  const char *preview = pchat_ios_run_sas_step(-1);
  NSString *msg = [NSString
      stringWithFormat:@"Compare these 7 emojis & decimals with peer:\n\n%s",
                       preview ? preview : ""];
  UIAlertController *sasAlert =
      [UIAlertController alertControllerWithTitle:@"Matrix SAS v1 & 4S Recovery"
                                          message:msg
                                   preferredStyle:UIAlertControllerStyleAlert];
  [sasAlert addTextFieldWithConfigurationHandler:^(UITextField *tf) {
    tf.placeholder = @"Optional 4S Base58 Recovery Key (Es...)";
  }];
  __weak UIAlertController *weakSas = sasAlert;
  [sasAlert addAction:[UIAlertAction actionWithTitle:@"They Match! (Cross-Sign)"
                                               style:UIAlertActionStyleDefault
                                             handler:^(UIAlertAction *action) {
                                               (void)action;
                                               (void)pchat_ios_sas_modal_action("confirm_match", "");
                                               [self refreshUI];
                                             }]];
  [sasAlert addAction:[UIAlertAction actionWithTitle:@"Apply 4S Recovery Key"
                                               style:UIAlertActionStyleDefault
                                             handler:^(UIAlertAction *action) {
                                               (void)action;
                                               NSString *rk = weakSas.textFields.firstObject.text ?: @"";
                                               if (rk.length > 0)
                                                 (void)pchat_ios_sas_modal_action("apply_recovery_key",
                                                                                  rk.UTF8String);
                                               [self refreshUI];
                                             }]];
  [sasAlert addAction:[UIAlertAction actionWithTitle:@"Mismatch (Blacklist)"
                                               style:UIAlertActionStyleDestructive
                                             handler:^(UIAlertAction *action) {
                                               (void)action;
                                               (void)pchat_ios_sas_modal_action("cancel_mismatch", "");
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
      [UIAlertController alertControllerWithTitle:@"Search, Preferences & Room Tools"
                                          message:nil
                                   preferredStyle:UIAlertControllerStyleActionSheet];
  if (prompt.popoverPresentationController && self.findBtn) {
    prompt.popoverPresentationController.sourceView = self.findBtn;
    prompt.popoverPresentationController.sourceRect = self.findBtn.bounds;
  }
  [prompt addAction:[UIAlertAction actionWithTitle:@"Live Search & Jump Sheet"
                                             style:UIAlertActionStyleDefault
                                           handler:^(UIAlertAction *action) {
                                             (void)action;
                                             PChatSearchSheetController *sc =
                                                 [[PChatSearchSheetController alloc] init];
                                             __weak PChatViewController *weakSelf = self;
                                             sc.onJumpBubble = ^(NSInteger jumpRow) {
                                               if (jumpRow >= 0 &&
                                                   jumpRow < (NSInteger)pchat_ios_bubble_count()) {
                                                 NSIndexPath *jp =
                                                     [NSIndexPath indexPathForRow:jumpRow inSection:0];
                                                 [weakSelf.timelineTable
                                                     scrollToRowAtIndexPath:jp
                                                           atScrollPosition:UITableViewScrollPositionMiddle
                                                                   animated:YES];
                                               }
                                             };
                                             UINavigationController *nav =
                                                 [[UINavigationController alloc] initWithRootViewController:sc];
                                             [self presentViewController:nav animated:YES completion:nil];
                                           }]];
  [prompt addAction:[UIAlertAction actionWithTitle:@"Pinned Bar, Members & Room Shield"
                                             style:UIAlertActionStyleDefault
                                           handler:^(UIAlertAction *action) {
                                             (void)action;
                                             PChatRoomToolsSheetController *rt =
                                                 [[PChatRoomToolsSheetController alloc]
                                                     initWithStyle:UITableViewStyleInsetGrouped];
                                             __weak PChatViewController *weakSelf = self;
                                             rt.onDismiss = ^{
                                               [weakSelf refreshUI];
                                             };
                                             UINavigationController *nav =
                                                 [[UINavigationController alloc] initWithRootViewController:rt];
                                             [self presentViewController:nav animated:YES completion:nil];
                                           }]];
  [prompt addAction:[UIAlertAction actionWithTitle:@"Preferences & Privacy"
                                             style:UIAlertActionStyleDefault
                                           handler:^(UIAlertAction *action) {
                                             (void)action;
                                             PChatPreferencesSheetController *pc =
                                                 [[PChatPreferencesSheetController alloc]
                                                     initWithStyle:UITableViewStyleInsetGrouped];
                                             __weak PChatViewController *weakSelf = self;
                                             pc.onDismiss = ^{
                                               [weakSelf refreshUI];
                                             };
                                             UINavigationController *nav =
                                                 [[UINavigationController alloc] initWithRootViewController:pc];
                                             [self presentViewController:nav animated:YES completion:nil];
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
    [UIKeyCommand commandWithTitle:@"Attachment Staging Tray"
                             image:nil
                            action:@selector(onAttachTray)
                             input:@"u"
                     modifierFlags:UIKeyModifierCommand
                      propertyList:nil],
    [UIKeyCommand commandWithTitle:@"Spaces & Call Simulcast"
                             image:nil
                            action:@selector(onSpacesAndCallSheet)
                             input:@"g"
                     modifierFlags:UIKeyModifierCommand
                      propertyList:nil],
    [UIKeyCommand commandWithTitle:@"Connect Wizard"
                             image:nil
                            action:@selector(onConnectWizard)
                             input:@"n"
                     modifierFlags:UIKeyModifierCommand
                      propertyList:nil],
    [UIKeyCommand commandWithTitle:@"Media Lightbox & Diff"
                             image:nil
                            action:@selector(onMediaLightboxAndDiff)
                             input:@"l"
                     modifierFlags:UIKeyModifierCommand
                      propertyList:nil],
    [UIKeyCommand commandWithTitle:@"Matrix SOTA Controls"
                             image:nil
                            action:@selector(onMatrixSotaSheet)
                             input:@"m"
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
  PChatWorkspaceInspectorController *insp = [[PChatWorkspaceInspectorController alloc] init];
  __weak PChatViewController *weakSelf = self;
  insp.onDidClose = ^{
    [weakSelf refreshUI];
  };
  insp.modalPresentationStyle = UIModalPresentationPageSheet;
  [self presentViewController:insp animated:YES completion:nil];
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
  [sheet addAction:[UIAlertAction
                       actionWithTitle:[NSString stringWithFormat:@"Toggle %s",
                                                                  pchat_ios_adblock_summary()]
                                 style:UIAlertActionStyleDefault
                               handler:^(UIAlertAction *action) {
                                 (void)action;
                                 (void)pchat_ios_adblock_toggle();
                                 [self refreshUI];
                               }]];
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

- (void)onRadioCycleEQ {
  pchat_ios_haptic_light();
  (void)pchat_ios_eq_cycle_preset();
  [self refreshUI];
}

- (void)onVoiceRecordToggle {
  pchat_ios_haptic_light();
  int rec = pchat_ios_voice_record_toggle();
  if (rec) {
    NSString *tmpPath = [NSTemporaryDirectory() stringByAppendingPathComponent:@"pchat_ios_voice.wav"];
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
  [self.voiceBtn setTitle:(rec ? @"REC" : @"Mic") forState:UIControlStateNormal];
  [self refreshUI];
}

- (void)onStickerPicker {
  pchat_ios_haptic_light();
  const char *raw = pchat_ios_sticker_packs_json();
  NSData *d = raw ? [NSData dataWithBytes:raw length:strlen(raw)] : nil;
  NSDictionary *doc = d ? [NSJSONSerialization JSONObjectWithData:d options:0 error:nil] : nil;
  NSArray *stickers = [doc isKindOfClass:[NSDictionary class]] && [doc[@"stickers"] isKindOfClass:[NSArray class]]
                          ? doc[@"stickers"]
                          : @[];
  UIAlertController *sheet =
      [UIAlertController alertControllerWithTitle:
                              [NSString stringWithFormat:@"Stickers (%@)", doc[@"pack"] ?: @"Starter"]
                                          message:@"Tap to send an MSC2545 sticker"
                                   preferredStyle:UIAlertControllerStyleActionSheet];
  NSUInteger shown = 0;
  for (id item in stickers) {
    if (![item isKindOfClass:[NSDictionary class]])
      continue;
    NSDictionary *st = (NSDictionary *)item;
    NSString *code = [st[@"shortcode"] isKindOfClass:[NSString class]] ? st[@"shortcode"] : @"";
    NSString *lbl = [st[@"label"] isKindOfClass:[NSString class]] ? st[@"label"] : @"Sticker";
    if (code.length == 0)
      continue;
    [sheet addAction:[UIAlertAction actionWithTitle:lbl
                                              style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction *action) {
                                              (void)action;
                                              (void)pchat_ios_send_sticker(code.UTF8String,
                                                                           lbl.UTF8String);
                                              [self refreshUI];
                                            }]];
    if (++shown >= 6)
      break;
  }
  [sheet addAction:[UIAlertAction actionWithTitle:@"Cancel"
                                            style:UIAlertActionStyleCancel
                                          handler:nil]];
  [self presentViewController:sheet animated:YES completion:nil];
}

- (void)onEmojiPicker {
  pchat_ios_haptic_light();
  UIAlertController *sheet =
      [UIAlertController alertControllerWithTitle:@"Quick React (Voyage Emoji Picker)"
                                          message:@"Tap to react to latest message:"
                                   preferredStyle:UIAlertControllerStyleActionSheet];
  NSArray<NSString *> *codes = @[ @":+1:", @":fire:", @":rocket:", @":heart:", @":check:", @":eyes:" ];
  for (NSString *code in codes) {
    [sheet addAction:[UIAlertAction actionWithTitle:code
                                              style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction *action) {
                                              (void)action;
                                              (void)pchat_ios_pick_emoji(code.UTF8String);
                                              [self refreshUI];
                                            }]];
  }
  [sheet addAction:[UIAlertAction actionWithTitle:@"Cancel"
                                            style:UIAlertActionStyleCancel
                                          handler:nil]];
  if (sheet.popoverPresentationController) {
    sheet.popoverPresentationController.sourceView = self.emojiBtn;
    sheet.popoverPresentationController.sourceRect = self.emojiBtn.bounds;
  }
  [self presentViewController:sheet animated:YES completion:nil];
}

- (void)onPickPhotos {
  pchat_ios_haptic_light();
  if (@available(iOS 14.0, *)) {
    PHPickerConfiguration *cfg = [[PHPickerConfiguration alloc] init];
    cfg.selectionLimit = 4;
    cfg.filter = [PHPickerFilter imagesFilter];
    PHPickerViewController *picker = [[PHPickerViewController alloc] initWithConfiguration:cfg];
    picker.delegate = self;
    [self presentViewController:picker animated:YES completion:nil];
  }
}

- (void)picker:(PHPickerViewController *)picker
    didFinishPicking:(NSArray<PHPickerResult *> *)results {
  [picker dismissViewControllerAnimated:YES completion:nil];
  if (results.count == 0)
    return;
  for (PHPickerResult *res in results) {
    NSItemProvider *prov = res.itemProvider;
    if (prov == nil)
      continue;
    NSString *typeId = @"public.image";
#if __has_include(<UniformTypeIdentifiers/UniformTypeIdentifiers.h>)
    if ([prov hasItemConformingToTypeIdentifier:UTTypePNG.identifier])
      typeId = UTTypePNG.identifier;
    else if ([prov hasItemConformingToTypeIdentifier:UTTypeJPEG.identifier])
      typeId = UTTypeJPEG.identifier;
#endif
    [prov loadDataRepresentationForTypeIdentifier:typeId
                               completionHandler:^(NSData *data, NSError *err) {
                                 if (err != nil || data.length == 0)
                                   return;
                                 UIImage *img = [UIImage imageWithData:data];
                                 NSData *png = img ? UIImagePNGRepresentation(img) : data;
                                 if (png.length == 0)
                                   return;
                                 NSString *b64 = [png base64EncodedStringWithOptions:0];
                                 NSString *fname = [NSString
                                     stringWithFormat:@"photo_%.0f.png",
                                                      [[NSDate date] timeIntervalSince1970]];
                                 dispatch_async(dispatch_get_main_queue(), ^{
                                   (void)pchat_ios_stage_clipboard_png_base64(
                                       b64.UTF8String, fname.UTF8String);
                                   [self refreshUI];
                                 });
                               }];
  }
}

- (void)onAttachTray {
  pchat_ios_haptic_light();
  const char *traySummary = pchat_ios_human_summary("attachments");
  NSString *msg = traySummary ? [NSString stringWithUTF8String:traySummary] : @"";
  UIAlertController *sheet =
      [UIAlertController alertControllerWithTitle:@"E2EE Attachment Staging Tray"
                                          message:msg
                                   preferredStyle:UIAlertControllerStyleActionSheet];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Paste Clipboard Image (E2EE)"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            UIImage *img = [UIPasteboard generalPasteboard].image;
                                            if (img) {
                                              NSData *png = UIImagePNGRepresentation(img);
                                              if (png.length > 0) {
                                                NSString *b64 = [png base64EncodedStringWithOptions:0];
                                                (void)pchat_ios_stage_clipboard_png_base64(
                                                    b64.UTF8String, "clipboard_ios.png");
                                              }
                                            }
                                            [self refreshUI];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Load Older Messages (Paginate)"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            (void)pchat_ios_load_older_messages(30);
                                            [self refreshUI];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Send Sticker (MSC2545)"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            [self onStickerPicker];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Pick Photos from Library (up to 4)"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            [self onPickPhotos];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"+ Stage Photo (BlurHash + E2EE)"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            (void)pchat_ios_stage_attachment("photo_ios.png", 64000, 1);
                                            [self refreshUI];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"+ Stage Voice Note (Opus + E2EE)"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            (void)pchat_ios_stage_attachment("voice_ios.ogg", 18400, 1);
                                            [self refreshUI];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Pick File from Files App..."
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
                                            UIDocumentPickerViewController *dp =
                                                [[UIDocumentPickerViewController alloc]
                                                    initWithDocumentTypes:@[@"public.item"]
                                                                   inMode:UIDocumentPickerModeImport];
#pragma clang diagnostic pop
                                            dp.delegate = self;
                                            [self presentViewController:dp animated:YES completion:nil];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Nested Spaces & Call Simulcast (Q/H/F)"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            [self onSpacesAndCallSheet];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Connect Wizard (Matrix/IRC/XMPP/AI/Tor)"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            [self onConnectWizard];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Media Lightbox & Side-by-Side Diff"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            [self onMediaLightboxAndDiff];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Matrix SOTA (Room Shield, RTC Call, Login)"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            [self onMatrixSotaSheet];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Clear Staged Attachments"
                                            style:UIAlertActionStyleDestructive
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            pchat_ios_clear_attachments();
                                            [self refreshUI];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Cancel"
                                            style:UIAlertActionStyleCancel
                                          handler:nil]];
  if (sheet.popoverPresentationController) {
    sheet.popoverPresentationController.sourceView = self.attachBtn;
    sheet.popoverPresentationController.sourceRect = self.attachBtn.bounds;
  }
  [self presentViewController:sheet animated:YES completion:nil];
}

- (void)onSpacesAndCallSheet {
  pchat_ios_haptic_light();
  const char *sp = pchat_ios_space_tree_json();
  const char *cg = pchat_ios_call_grid_json();
  NSString *body = [NSString stringWithFormat:@"Spaces: %s\n\nCall Grid: %s",
                                              sp ? sp : "{}", cg ? cg : "{}"];
  if (body.length > 520)
    body = [[body substringToIndex:517] stringByAppendingString:@"..."];
  UIAlertController *sheet =
      [UIAlertController alertControllerWithTitle:@"Spaces Tree & Call Simulcast"
                                          message:body
                                   preferredStyle:UIAlertControllerStyleAlert];
  for (NSString *layer in @[ @"q", @"h", @"f" ]) {
    NSString *title = [NSString stringWithFormat:@"Simulcast %@", layer.uppercaseString];
    [sheet addAction:[UIAlertAction actionWithTitle:title
                                              style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction *action) {
                                              (void)action;
                                              (void)pchat_ios_call_set_simulcast(layer.UTF8String);
                                              [self refreshUI];
                                            }]];
  }
  [sheet addAction:[UIAlertAction actionWithTitle:@"Close"
                                            style:UIAlertActionStyleCancel
                                          handler:nil]];
  [self presentViewController:sheet animated:YES completion:nil];
}

- (void)onMatrixLoginPrompt {
  (void)pchat_ios_login_modal_action("open", "https://matrix.org");
  UIAlertController *dlg =
      [UIAlertController alertControllerWithTitle:@"Matrix Login"
                                          message:@"Enter homeserver, username, and password:"
                                   preferredStyle:UIAlertControllerStyleAlert];
  [dlg addTextFieldWithConfigurationHandler:^(UITextField *tf) {
    tf.text = @"https://matrix.org";
    tf.placeholder = @"Homeserver URL";
  }];
  [dlg addTextFieldWithConfigurationHandler:^(UITextField *tf) {
    tf.placeholder = @"@user:matrix.org";
  }];
  [dlg addTextFieldWithConfigurationHandler:^(UITextField *tf) {
    tf.placeholder = @"Password";
    tf.secureTextEntry = YES;
  }];
  __weak UIAlertController *weakDlg = dlg;
  [dlg addAction:[UIAlertAction actionWithTitle:@"Login"
                                          style:UIAlertActionStyleDefault
                                        handler:^(UIAlertAction *action) {
                                          (void)action;
                                          NSString *hs = weakDlg.textFields[0].text ?: @"https://matrix.org";
                                          NSString *u = weakDlg.textFields[1].text ?: @"";
                                          NSString *p = weakDlg.textFields[2].text ?: @"";
                                          (void)pchat_ios_login_modal_action("set_homeserver", hs.UTF8String);
                                          (void)pchat_ios_login_modal_action("set_username", u.UTF8String);
                                          (void)pchat_ios_login_modal_action("set_password", p.UTF8String);
                                          if (u.length > 0 && p.length > 0) {
                                            NSString *cmd = [NSString stringWithFormat:@"/login %@ %@ %@", hs, u, p];
                                            pchat_ios_submit_input(cmd.UTF8String);
                                          }
                                          [self refreshUI];
                                        }]];
  [dlg addAction:[UIAlertAction actionWithTitle:@"OIDC PKCE"
                                          style:UIAlertActionStyleDefault
                                        handler:^(UIAlertAction *action) {
                                          (void)action;
                                          NSString *hs = weakDlg.textFields[0].text ?: @"https://matrix.org";
                                          (void)pchat_ios_login_modal_action("mode_oidc", "");
                                          (void)pchat_ios_login_modal_action("set_homeserver", hs.UTF8String);
                                          NSString *cmd = [NSString stringWithFormat:@"/oidc %@", hs];
                                          pchat_ios_submit_input(cmd.UTF8String);
                                          [self refreshUI];
                                        }]];
  [dlg addAction:[UIAlertAction actionWithTitle:@"Cancel"
                                          style:UIAlertActionStyleCancel
                                        handler:nil]];
  [self presentViewController:dlg animated:YES completion:nil];
}

- (void)onMatrixSotaSheet {
  pchat_ios_haptic_light();
  const char *rs = pchat_ios_human_summary("room_settings");
  const char *rtc = pchat_ios_human_summary("call");
  NSString *body = [NSString stringWithFormat:@"%s\n\nLive Call:\n%s",
                                              rs ? rs : "", rtc ? rtc : ""];
  UIAlertController *sheet =
      [UIAlertController alertControllerWithTitle:@"Matrix SOTA Controls"
                                          message:body
                                   preferredStyle:UIAlertControllerStyleActionSheet];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Toggle MSC3414 Encrypted State"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            (void)pchat_ios_room_settings_action("toggle_enc_state", "");
                                            [self refreshUI];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Cycle Join Rule (invite/knock/restricted)"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            (void)pchat_ios_room_settings_action("cycle_join_rule", "");
                                            [self refreshUI];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"MatrixRTC Call: Join / Ratchet SFrame"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            const char *cur = pchat_ios_rtc_bar_json();
                                            if (cur && strstr(cur, "\"active\":true") != NULL)
                                              (void)pchat_ios_rtc_bar_action("ratchet", "");
                                            else
                                              (void)pchat_ios_rtc_bar_action("join", "");
                                            [self refreshUI];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Open Active Thread Drawer"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            (void)pchat_ios_open_thread("", "$root");
                                            [self refreshUI];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Matrix Login (Password / OIDC)..."
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            [self onMatrixLoginPrompt];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Cancel"
                                            style:UIAlertActionStyleCancel
                                          handler:nil]];
  if (sheet.popoverPresentationController) {
    sheet.popoverPresentationController.sourceView = self.attachBtn;
    sheet.popoverPresentationController.sourceRect = self.attachBtn.bounds;
  }
  [self presentViewController:sheet animated:YES completion:nil];
}

- (void)onConnectWizard {
  pchat_ios_haptic_light();
  const char *wiz = pchat_ios_human_summary("connect");
  NSString *msg = wiz ? [NSString stringWithUTF8String:wiz] : @"";
  UIAlertController *sheet =
      [UIAlertController alertControllerWithTitle:@"Connect Wizard (Cmd+N)"
                                          message:msg
                                   preferredStyle:UIAlertControllerStyleActionSheet];
  NSDictionary<NSString *, NSString *> *presets = @{
    @"Matrix.org (OIDC PKCE)" : @"matrix_oidc",
    @"Matrix QR Sign-In (MSC4108)" : @"matrix_qr",
    @"Libera.Chat (IRCv3 TLS)" : @"irc_libera",
    @"Conversations.im (XMPP OMEMO 2)" : @"xmpp_conv",
    @"DeepSeek Reasoner (AI Harness)" : @"ai_deepseek",
    @"Tor SOCKS5h Proxy (127.0.0.1:9050)" : @"proxy_tor",
  };
  for (NSString *title in presets) {
    NSString *pid = presets[title];
    [sheet addAction:[UIAlertAction actionWithTitle:title
                                              style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction *action) {
                                              (void)action;
                                              (void)pchat_ios_connect_wizard_apply(pid.UTF8String);
                                              [self refreshUI];
                                            }]];
  }
  [sheet addAction:[UIAlertAction actionWithTitle:@"Custom IRCv3 / XMPP / AI Setup"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            (void)pchat_ios_multi_connect_apply(
                                                "irc", "irc.libera.chat", "pchat_ios", "",
                                                "#progressive");
                                            (void)pchat_ios_multi_connect_apply(
                                                "xmpp", "conversations.im", "user@conversations.im",
                                                "", "dev@conference.conversations.im");
                                            [self refreshUI];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Cancel"
                                            style:UIAlertActionStyleCancel
                                          handler:nil]];
  if (sheet.popoverPresentationController) {
    sheet.popoverPresentationController.sourceView = self.attachBtn;
    sheet.popoverPresentationController.sourceRect = self.attachBtn.bounds;
  }
  [self presentViewController:sheet animated:YES completion:nil];
}

- (void)onMediaLightboxAndDiff {
  pchat_ios_haptic_light();
  (void)pchat_ios_open_media_lightbox("");
  const char *lb = pchat_ios_media_lightbox_json();
  const char *sbs = pchat_ios_side_by_side_diff_json();
  NSString *body =
      [NSString stringWithFormat:@"Lightbox:\n%s\n\nSide-by-Side Diff:\n%s",
                                 lb ? lb : "{}", sbs ? sbs : "{}"];
  if (body.length > 520)
    body = [[body substringToIndex:517] stringByAppendingString:@"..."];
  UIAlertController *sheet =
      [UIAlertController alertControllerWithTitle:@"Media Lightbox & Diff (Cmd+L)"
                                          message:body
                                   preferredStyle:UIAlertControllerStyleAlert];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Zoom +"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            (void)pchat_ios_lightbox_action("zoom_in");
                                            [self refreshUI];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Rotate 90"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            (void)pchat_ios_lightbox_action("rotate");
                                            [self refreshUI];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Close"
                                            style:UIAlertActionStyleCancel
                                          handler:^(UIAlertAction *action) {
                                            (void)action;
                                            (void)pchat_ios_lightbox_action("close");
                                          }]];
  [self presentViewController:sheet animated:YES completion:nil];
}

- (void)onComposerChanged {
  NSString *txt = self.composerField.text ?: @"";
  {
    const char *rid = pchat_ios_active_room_id();
    if (rid && *rid)
      pchat_ios_store_draft(rid, txt.UTF8String);
  }
  static NSTimeInterval sLastTypingAt = 0;
  NSTimeInterval now = [NSDate date].timeIntervalSince1970;
  if (txt.length > 0 && (now - sLastTypingAt) > 4.0) {
    sLastTypingAt = now;
    (void)pchat_ios_send_typing(1);
  }
  for (UIView *v in [self.autocompleteStack.arrangedSubviews copy]) {
    [self.autocompleteStack removeArrangedSubview:v];
    [v removeFromSuperview];
  }
  pchat_ios_palette pal = pchat_ios_current_palette();
  UIColor *cRaised = PChatColorFromARGB(pal.surface_raised);
  UIColor *cAccent = PChatColorFromARGB(pal.accent);
  if (txt.length > 0 && ([txt hasPrefix:@"/"] || [txt hasPrefix:@"@"] ||
                         [txt hasPrefix:@"#"] || [txt hasPrefix:@":"])) {
    const char *raw = pchat_ios_autocomplete_candidates_json(txt.UTF8String);
    NSData *d = raw ? [NSData dataWithBytes:raw length:strlen(raw)] : nil;
    NSDictionary *doc = d ? [NSJSONSerialization JSONObjectWithData:d options:0 error:nil] : nil;
    NSArray *items = [doc isKindOfClass:[NSDictionary class]] ? doc[@"items"] : @[];
    for (NSDictionary *it in items) {
      NSString *ins = it[@"insert"];
      if (![ins isKindOfClass:[NSString class]] || ins.length == 0)
        continue;
      UIButton *chip = [self makeChip:ins action:@selector(onAutocompleteChipTapped:)];
      chip.backgroundColor = cRaised;
      [chip setTitleColor:cAccent forState:UIControlStateNormal];
      [self.autocompleteStack addArrangedSubview:chip];
    }
  } else if (txt.length > 0) {
    const char *mdRaw = pchat_ios_markdown_preview_json(txt.UTF8String);
    NSData *mdData = mdRaw ? [NSData dataWithBytes:mdRaw length:strlen(mdRaw)] : nil;
    NSDictionary *mdDoc =
        mdData ? [NSJSONSerialization JSONObjectWithData:mdData options:0 error:nil] : nil;
    NSString *badges = [mdDoc isKindOfClass:[NSDictionary class]] ? mdDoc[@"badges"] : nil;
    BOOL secretWarn = [mdDoc isKindOfClass:[NSDictionary class]] && [mdDoc[@"secret_warning"] boolValue];
    if ([badges isKindOfClass:[NSString class]] && badges.length > 0 &&
        (secretWarn || [badges containsString:@"["])) {
      UIButton *chip = [self makeChip:badges action:@selector(onAttachTray)];
      chip.backgroundColor = secretWarn ? [UIColor systemRedColor] : cRaised;
      [chip setTitleColor:(secretWarn ? [UIColor whiteColor] : cAccent)
                 forState:UIControlStateNormal];
      [self.autocompleteStack addArrangedSubview:chip];
    }
  }
  self.autocompleteHeightConstraint.constant =
      (self.autocompleteStack.arrangedSubviews.count > 0) ? 34.0 : 0.0;
  [self.view layoutIfNeeded];
}

- (void)onAutocompleteChipTapped:(UIButton *)sender {
  NSString *ins = [sender titleForState:UIControlStateNormal];
  if (ins.length == 0)
    return;
  pchat_ios_haptic_light();
  self.composerField.text = [ins stringByAppendingString:@" "];
  self.autocompleteHeightConstraint.constant = 0.0;
  [self.view layoutIfNeeded];
}

- (void)onSendTapped {
  NSString *txt = [self.composerField.text
      stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
  if (txt.length == 0)
    return;
  pchat_ios_haptic_light();
  pchat_ios_submit_input(txt.UTF8String);
  self.composerField.text = @"";
  {
    const char *rid = pchat_ios_active_room_id();
    if (rid && *rid)
      pchat_ios_store_draft(rid, "");
  }
  self.autocompleteHeightConstraint.constant = 0.0;
  self.forceScrollBottom = YES;
  [self refreshUI];
}

- (BOOL)textFieldShouldReturn:(UITextField *)textField {
  (void)textField;
  [self onSendTapped];
  return YES;
}

- (void)documentPicker:(UIDocumentPickerViewController *)controller
    didPickDocumentsAtURLs:(NSArray<NSURL *> *)urls {
  (void)controller;
  NSFileManager *fm = [NSFileManager defaultManager];
  for (NSURL *u in urls) {
    NSString *path = u.path;
    if (path.length == 0)
      continue;
    NSDictionary *attrs = [fm attributesOfItemAtPath:path error:nil];
    uint64_t sz = (uint64_t)[attrs fileSize];
    (void)pchat_ios_drop_file(path.UTF8String, sz);
  }
  [self refreshUI];
}

- (NSInteger)tableView:(UITableView *)tableView numberOfRowsInSection:(NSInteger)section {
  (void)section;
  if (tableView == self.timelineTable)
    return (NSInteger)pchat_ios_bubble_count();
  return (NSInteger)pchat_ios_room_count();
}

- (UITableViewCell *)tableView:(UITableView *)tableView
         cellForRowAtIndexPath:(NSIndexPath *)indexPath {
  pchat_ios_palette pal = pchat_ios_current_palette();
  if (tableView == self.timelineTable) {
    PChatBubbleCell *cell =
        (PChatBubbleCell *)[tableView dequeueReusableCellWithIdentifier:@"bubble"
                                                           forIndexPath:indexPath];
    const char *raw = pchat_ios_bubble_json((size_t)indexPath.row);
    NSData *d = raw ? [NSData dataWithBytes:raw length:strlen(raw)] : nil;
    id obj = d ? [NSJSONSerialization JSONObjectWithData:d options:0 error:nil] : nil;
    NSDictionary *dict = [obj isKindOfClass:[NSDictionary class]] ? (NSDictionary *)obj : @{};
    cell.bubbleIndex = indexPath.row;
    __weak PChatViewController *weakBubbleSelf = self;
    cell.onInlineAction = ^(NSInteger row, NSString *verb) {
      (void)pchat_ios_bubble_action((size_t)row, verb.UTF8String);
      [weakBubbleSelf refreshUI];
    };
    [cell configureWithBubble:dict palette:pal];
    return cell;
  }
  UITableViewCell *cell = [tableView dequeueReusableCellWithIdentifier:@"room2"];
  if (!cell) {
    cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle
                                  reuseIdentifier:@"room2"];
  }
  const char *rawR = pchat_ios_room_row_json((size_t)indexPath.row);
  NSData *rd = rawR ? [NSData dataWithBytes:rawR length:strlen(rawR)] : nil;
  id robj = rd ? [NSJSONSerialization JSONObjectWithData:rd options:0 error:nil] : nil;
  NSDictionary *r = [robj isKindOfClass:[NSDictionary class]] ? (NSDictionary *)robj : @{};
  BOOL selected = ((size_t)indexPath.row == pchat_ios_active_room_index());
  cell.backgroundColor =
      selected ? PChatColorFromARGB(pal.surface_raised) : PChatColorFromARGB(pal.sidebar);
  cell.textLabel.textColor =
      selected ? PChatColorFromARGB(pal.accent) : PChatColorFromARGB(pal.text_primary);
  cell.textLabel.font = [UIFont systemFontOfSize:14.0 weight:UIFontWeightSemibold];
  NSString *rname = [r[@"name"] isKindOfClass:[NSString class]] ? r[@"name"] : @"Room";
  NSInteger unrd = [r[@"unread_count"] integerValue];
  cell.textLabel.text =
      unrd > 0 ? [NSString stringWithFormat:@"%@ (%ld)", rname, (long)unrd] : rname;
  NSString *prev = [r[@"last_preview"] isKindOfClass:[NSString class]] ? r[@"last_preview"] : @"";
  NSString *hhmm = [r[@"time_hhmm"] isKindOfClass:[NSString class]] ? r[@"time_hhmm"] : @"";
  cell.detailTextLabel.text =
      hhmm.length > 0 ? [NSString stringWithFormat:@"%@  %@", hhmm, prev] : prev;
  cell.detailTextLabel.textColor = PChatColorFromARGB(pal.text_secondary);
  cell.detailTextLabel.font = [UIFont systemFontOfSize:11.5];
  return cell;
}

- (UISwipeActionsConfiguration *)tableView:(UITableView *)tableView
    leadingSwipeActionsConfigurationForRowAtIndexPath:(NSIndexPath *)indexPath {
  if (tableView != self.timelineTable)
    return nil;
  size_t idx = (size_t)indexPath.row;
  UIContextualAction *reply = [UIContextualAction
      contextualActionWithStyle:UIContextualActionStyleNormal
                          title:@"Reply"
                        handler:^(UIContextualAction *a, UIView *v, void (^done)(BOOL)) {
                          (void)a;
                          (void)v;
                          pchat_ios_haptic_light();
                          (void)pchat_ios_bubble_action(idx, "reply");
                          [self refreshUI];
                          done(YES);
                        }];
  reply.backgroundColor = [UIColor systemTealColor];
  UIContextualAction *thr = [UIContextualAction
      contextualActionWithStyle:UIContextualActionStyleNormal
                          title:@"Thread"
                        handler:^(UIContextualAction *a, UIView *v, void (^done)(BOOL)) {
                          (void)a;
                          (void)v;
                          pchat_ios_haptic_light();
                          (void)pchat_ios_bubble_action(idx, "open_thread");
                          [self refreshUI];
                          done(YES);
                        }];
  thr.backgroundColor = [UIColor systemIndigoColor];
  return [UISwipeActionsConfiguration configurationWithActions:@[ reply, thr ]];
}

- (UISwipeActionsConfiguration *)tableView:(UITableView *)tableView
    trailingSwipeActionsConfigurationForRowAtIndexPath:(NSIndexPath *)indexPath {
  if (tableView != self.timelineTable)
    return nil;
  size_t idx = (size_t)indexPath.row;
  UIContextualAction *react = [UIContextualAction
      contextualActionWithStyle:UIContextualActionStyleNormal
                          title:@"+1"
                        handler:^(UIContextualAction *a, UIView *v, void (^done)(BOOL)) {
                          (void)a;
                          (void)v;
                          pchat_ios_haptic_light();
                          (void)pchat_ios_bubble_action(idx, "react_plus1");
                          [self refreshUI];
                          done(YES);
                        }];
  react.backgroundColor = [UIColor systemGreenColor];
  UIContextualAction *pin = [UIContextualAction
      contextualActionWithStyle:UIContextualActionStyleNormal
                          title:@"Pin"
                        handler:^(UIContextualAction *a, UIView *v, void (^done)(BOOL)) {
                          (void)a;
                          (void)v;
                          (void)pchat_ios_bubble_action(idx, "pin");
                          [self refreshUI];
                          done(YES);
                        }];
  pin.backgroundColor = [UIColor systemOrangeColor];
  return [UISwipeActionsConfiguration configurationWithActions:@[ react, pin ]];
}

- (void)onSpaceChanged {
  NSInteger idx = self.spaceControl.selectedSegmentIndex;
  if (idx >= 0) {
    pchat_ios_haptic_light();
    pchat_ios_select_space((size_t)idx);
    [self refreshUI];
  }
}

- (void)onSendStagedFiles {
  pchat_ios_haptic_light();
  NSString *cap = self.composerField.text ?: @"";
  (void)pchat_ios_send_staged_files(cap.UTF8String);
  self.composerField.text = @"";
  [self refreshUI];
}

- (void)onCancelComposerCtx {
  pchat_ios_haptic_light();
  pchat_ios_cancel_composer_context();
  pchat_ios_clear_dropped_files();
  [self refreshUI];
}

// M357: long-press context menu with native quick actions (Reply / React / Copy / Thread).
- (UIContextMenuConfiguration *)tableView:(UITableView *)tableView
    contextMenuConfigurationForRowAtIndexPath:(NSIndexPath *)indexPath
                                        point:(CGPoint)point {
  (void)point;
  if (tableView != self.timelineTable)
    return nil;
  const NSInteger row = indexPath.row;
  __weak PChatViewController *weakCtxSelf = self;
  return [UIContextMenuConfiguration
      configurationWithIdentifier:nil
                  previewProvider:^UIViewController *_Nullable {
                    return nil;
                  }
                   actionProvider:^UIMenu *_Nullable(NSArray<UIMenuElement *> *suggested) {
                     (void)suggested;
                     UIAction *replyAct = [UIAction actionWithTitle:@"Reply"
                                                              image:nil
                                                         identifier:nil
                                                            handler:^(UIAction *a) {
                                                              (void)a;
                                                              (void)pchat_ios_bubble_action((size_t)row,
                                                                                           "reply");
                                                              [weakCtxSelf refreshUI];
                                                            }];
                     UIAction *reactAct = [UIAction actionWithTitle:@"React +1"
                                                              image:nil
                                                         identifier:nil
                                                            handler:^(UIAction *a) {
                                                              (void)a;
                                                              (void)pchat_ios_bubble_action(
                                                                  (size_t)row, "react_plus1");
                                                              [weakCtxSelf refreshUI];
                                                            }];
                     UIAction *copyAct = [UIAction actionWithTitle:@"Copy"
                                                             image:nil
                                                        identifier:nil
                                                           handler:^(UIAction *a) {
                                                             (void)a;
                                                             const char *txt = pchat_ios_bubble_action(
                                                                 (size_t)row, "copy_body");
                                                             if (txt && *txt)
                                                               [UIPasteboard generalPasteboard].string =
                                                                   [NSString stringWithUTF8String:txt];
                                                           }];
                     UIAction *threadAct = [UIAction actionWithTitle:@"Thread"
                                                               image:nil
                                                          identifier:nil
                                                             handler:^(UIAction *a) {
                                                               (void)a;
                                                               (void)pchat_ios_bubble_action(
                                                                   (size_t)row, "open_thread");
                                                               [weakCtxSelf refreshUI];
                                                             }];
                     UIAction *patchAct = [UIAction actionWithTitle:@"Next Patch"
                                                             image:nil
                                                        identifier:nil
                                                           handler:^(UIAction *a) {
                                                             (void)a;
                                                             const int idx = pchat_ios_diff_nav(1);
                                                             if (idx >= 0)
                                                               [weakCtxSelf.timelineTable
                                                                   scrollToRowAtIndexPath:
                                                                       [NSIndexPath indexPathForRow:idx
                                                                                          inSection:0]
                                                                         atScrollPosition:
                                                                             UITableViewScrollPositionMiddle
                                                                                 animated:YES];
                                                             [weakCtxSelf refreshUI];
                                                           }];
                     UIAction *retryAct = [UIAction actionWithTitle:@"Retry Send"
                                                             image:nil
                                                        identifier:nil
                                                           handler:^(UIAction *a) {
                                                             (void)a;
                                                             (void)pchat_ios_bubble_action(
                                                                 (size_t)row, "retry_send");
                                                             [weakCtxSelf refreshUI];
                                                           }];
                     UIAction *discardAct = [UIAction actionWithTitle:@"Discard Send"
                                                               image:nil
                                                          identifier:nil
                                                             handler:^(UIAction *a) {
                                                               (void)a;
                                                               (void)pchat_ios_bubble_action(
                                                                   (size_t)row, "discard_send");
                                                               [weakCtxSelf refreshUI];
                                                             }];
                     return [UIMenu menuWithTitle:@""
                                         children:@[ retryAct, discardAct, replyAct, reactAct,
                                                     copyAct, threadAct, patchAct ]];
                   }];
}

- (void)tableView:(UITableView *)tableView didSelectRowAtIndexPath:(NSIndexPath *)indexPath {
  if (tableView == self.timelineTable) {
    pchat_ios_haptic_light();
    size_t idx = (size_t)indexPath.row;
    const char *raw = pchat_ios_bubble_json(idx);
    NSData *d = raw ? [NSData dataWithBytes:raw length:strlen(raw)] : nil;
    id obj = d ? [NSJSONSerialization JSONObjectWithData:d options:0 error:nil] : nil;
    NSDictionary *b = [obj isKindOfClass:[NSDictionary class]] ? (NSDictionary *)obj : @{};
    NSString *mxc = [b[@"media_mxc_url"] isKindOfClass:[NSString class]] ? b[@"media_mxc_url"] : @"";
    NSString *fn = [b[@"media_filename"] isKindOfClass:[NSString class]] ? b[@"media_filename"] : mxc;
    UIAlertController *sheet =
        [UIAlertController alertControllerWithTitle:@"Message Actions"
                                            message:b[@"sender_display_name"] ?: @""
                                     preferredStyle:UIAlertControllerStyleActionSheet];
    [sheet addAction:[UIAlertAction actionWithTitle:@"Reply"
                                              style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction *a) {
                                              (void)a;
                                              (void)pchat_ios_bubble_action(idx, "reply");
                                              [self refreshUI];
                                            }]];
    [sheet addAction:[UIAlertAction actionWithTitle:@"Edit Message"
                                              style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction *a) {
                                              (void)a;
                                              (void)pchat_ios_bubble_action(idx, "edit");
                                              const char *orig = pchat_ios_bubble_action(idx, "copy_body");
                                              if (orig && *orig)
                                                self.composerField.text = [NSString stringWithUTF8String:orig];
                                              [self refreshUI];
                                            }]];
    [sheet addAction:[UIAlertAction actionWithTitle:@"React +1"
                                              style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction *a) {
                                              (void)a;
                                              (void)pchat_ios_bubble_action(idx, "react_plus1");
                                              [self refreshUI];
                                            }]];
    [sheet addAction:[UIAlertAction actionWithTitle:@"Copy Text"
                                              style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction *a) {
                                              (void)a;
                                              const char *txt = pchat_ios_bubble_action(idx, "copy_body");
                                              if (txt && *txt)
                                                [UIPasteboard generalPasteboard].string =
                                                    [NSString stringWithUTF8String:txt];
                                            }]];
    if ([b[@"has_code_block"] boolValue]) {
      [sheet addAction:[UIAlertAction actionWithTitle:@"Copy Code Block"
                                                style:UIAlertActionStyleDefault
                                              handler:^(UIAlertAction *a) {
                                                (void)a;
                                                const char *code =
                                                    pchat_ios_bubble_action(idx, "copy_code");
                                                if (code && *code)
                                                  [UIPasteboard generalPasteboard].string =
                                                      [NSString stringWithUTF8String:code];
                                              }]];
    }
    if ([b[@"is_agent"] boolValue]) {
      [sheet addAction:[UIAlertAction actionWithTitle:@"Toggle Agent Thinking"
                                                style:UIAlertActionStyleDefault
                                              handler:^(UIAlertAction *a) {
                                                (void)a;
                                                (void)pchat_ios_bubble_action(idx, "toggle_thinking");
                                                [self refreshUI];
                                              }]];
    }
    if ([b[@"has_pending_hitl"] boolValue]) {
      [sheet addAction:[UIAlertAction actionWithTitle:@"Approve Agent HITL Tool"
                                                style:UIAlertActionStyleDefault
                                              handler:^(UIAlertAction *a) {
                                                (void)a;
                                                (void)pchat_ios_bubble_action(idx, "hitl_approve");
                                                [self refreshUI];
                                              }]];
      [sheet addAction:[UIAlertAction actionWithTitle:@"Always Allow HITL Tool"
                                                style:UIAlertActionStyleDefault
                                              handler:^(UIAlertAction *a) {
                                                (void)a;
                                                (void)pchat_ios_bubble_action(idx, "hitl_always");
                                                [self refreshUI];
                                              }]];
      [sheet addAction:[UIAlertAction actionWithTitle:@"Deny Agent HITL Tool"
                                                style:UIAlertActionStyleDestructive
                                              handler:^(UIAlertAction *a) {
                                                (void)a;
                                                (void)pchat_ios_bubble_action(idx, "hitl_deny");
                                                [self refreshUI];
                                              }]];
    }
    if ([b[@"has_diff_card"] boolValue]) {
      NSString *fp = [b[@"diff_file_path"] isKindOfClass:[NSString class]] ? b[@"diff_file_path"] : @"patch";
      NSString *apTitle = [NSString stringWithFormat:@"Apply Agent Patch (%@ +%@/-%@)", fp,
                                                     b[@"diff_added_lines"] ?: @0,
                                                     b[@"diff_removed_lines"] ?: @0];
      [sheet addAction:[UIAlertAction actionWithTitle:apTitle
                                                style:UIAlertActionStyleDefault
                                              handler:^(UIAlertAction *a) {
                                                (void)a;
                                                (void)pchat_ios_bubble_action(idx, "diff_apply");
                                                [self refreshUI];
                                              }]];
      [sheet addAction:[UIAlertAction actionWithTitle:@"Discard Agent Patch"
                                                style:UIAlertActionStyleDestructive
                                              handler:^(UIAlertAction *a) {
                                                (void)a;
                                                (void)pchat_ios_bubble_action(idx, "diff_discard");
                                                [self refreshUI];
                                              }]];
    }
    if ([b[@"is_voice_note"] boolValue]) {
      [sheet addAction:[UIAlertAction
                           actionWithTitle:@"Play / Pause Voice Note"
                                     style:UIAlertActionStyleDefault
                                   handler:^(UIAlertAction *a) {
                                     (void)a;
                                     const char *st = pchat_ios_bubble_action(idx, "play_voice");
                                     if (st && strncmp(st, "playing:", 8) == 0) {
                                       const char *b64 = pchat_ios_voice_audio_base64(st + 8);
                                       if (b64 && *b64) {
                                         NSData *wav = [[NSData alloc]
                                             initWithBase64EncodedString:[NSString stringWithUTF8String:b64]
                                                                 options:NSDataBase64DecodingIgnoreUnknownCharacters];
                                         if (wav) {
                                           [[AVAudioSession sharedInstance]
                                               setCategory:AVAudioSessionCategoryPlayback
                                                     error:nil];
                                           [[AVAudioSession sharedInstance] setActive:YES error:nil];
                                           self.voicePlayer =
                                               [[AVAudioPlayer alloc] initWithData:wav error:nil];
                                           [self.voicePlayer play];
                                         }
                                       }
                                     } else if (self.voicePlayer) {
                                       [self.voicePlayer stop];
                                     }
                                     [self refreshUI];
                                   }]];
    }
    if ([b[@"is_poll"] boolValue] && [b[@"poll_options"] isKindOfClass:[NSArray class]]) {
      for (NSDictionary *po in (NSArray *)b[@"poll_options"]) {
        if (![po isKindOfClass:[NSDictionary class]])
          continue;
        NSString *oid = [po[@"id"] isKindOfClass:[NSString class]] ? po[@"id"] : @"opt1";
        NSString *olbl = [po[@"label"] isKindOfClass:[NSString class]] ? po[@"label"] : @"Option";
        NSInteger votes = [po[@"votes"] integerValue];
        NSInteger pct = [po[@"pct"] integerValue];
        NSString *t =
            [NSString stringWithFormat:@"Vote: %@ (%ld - %ld%%)", olbl, (long)votes, (long)pct];
        [sheet addAction:[UIAlertAction
                             actionWithTitle:t
                                       style:UIAlertActionStyleDefault
                                     handler:^(UIAlertAction *a) {
                                       (void)a;
                                       NSString *act = [NSString stringWithFormat:@"vote:%@", oid];
                                       (void)pchat_ios_bubble_action(idx, act.UTF8String);
                                       [self refreshUI];
                                     }]];
      }
    }
    if (mxc.length > 0) {
      [sheet addAction:[UIAlertAction actionWithTitle:@"Open Full-Screen Image Lightbox"
                                                style:UIAlertActionStyleDefault
                                              handler:^(UIAlertAction *a) {
                                                (void)a;
                                                const char *b64 = pchat_ios_media_bytes_base64(mxc.UTF8String);
                                                UIImage *img = nil;
                                                if (b64 && *b64) {
                                                  NSData *rd = [[NSData alloc]
                                                      initWithBase64EncodedString:[NSString stringWithUTF8String:b64]
                                                                          options:NSDataBase64DecodingIgnoreUnknownCharacters];
                                                  if (rd)
                                                    img = [UIImage imageWithData:rd];
                                                }
                                                if (img) {
                                                  PChatImageLightboxController *lb =
                                                      [[PChatImageLightboxController alloc] init];
                                                  lb.image = img;
                                                  lb.captionTitle = fn;
                                                  lb.modalPresentationStyle = UIModalPresentationFullScreen;
                                                  [self presentViewController:lb animated:YES completion:nil];
                                                }
                                              }]];
    }
    [sheet addAction:[UIAlertAction actionWithTitle:@"View Event Source JSON"
                                              style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction *a) {
                                              (void)a;
                                              const char *src = pchat_ios_bubble_action(idx, "view_source");
                                              UIAlertController *al = [UIAlertController
                                                  alertControllerWithTitle:@"Event Source JSON"
                                                                   message:src ? [NSString stringWithUTF8String:src] : @"{}"
                                                            preferredStyle:UIAlertControllerStyleAlert];
                                              [al addAction:[UIAlertAction actionWithTitle:@"Close"
                                                                                     style:UIAlertActionStyleCancel
                                                                                   handler:nil]];
                                              [self presentViewController:al animated:YES completion:nil];
                                            }]];
    [sheet addAction:[UIAlertAction actionWithTitle:@"Redact Message"
                                              style:UIAlertActionStyleDestructive
                                            handler:^(UIAlertAction *a) {
                                              (void)a;
                                              (void)pchat_ios_bubble_action(idx, "redact");
                                              [self refreshUI];
                                            }]];
    [sheet addAction:[UIAlertAction actionWithTitle:@"Cancel"
                                              style:UIAlertActionStyleCancel
                                            handler:nil]];
    if (sheet.popoverPresentationController) {
      sheet.popoverPresentationController.sourceView = self.timelineTable;
      sheet.popoverPresentationController.sourceRect =
          [self.timelineTable rectForRowAtIndexPath:indexPath];
    }
    [self presentViewController:sheet animated:YES completion:nil];
    return;
  }
  pchat_ios_haptic_light();
  pchat_ios_select_room((size_t)indexPath.row);
  self.drawerOpen = NO;
  self.forceScrollBottom = YES;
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
