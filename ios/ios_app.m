// SPDX-License-Identifier: AGPL-3.0-only
// Pure Objective-C UIKit host for iOS/iPadOS 15+ invoking the pure C++26
// Progressive Chat engine via C ABI (zero Apple libc++ ABI mixing).
#import <UIKit/UIKit.h>
#include "ios_bridge.h"

@interface PChatViewController : UIViewController
@property(strong, nonatomic) UILabel *diagLabel;
@end

@implementation PChatViewController
- (void)viewDidLoad {
  [super viewDidLoad];
  // Voyage default Dark (#212121) + Cyan (#00BCD4) surface.
  self.view.backgroundColor = [UIColor colorWithRed:0x21 / 255.0
                                              green:0x21 / 255.0
                                               blue:0x21 / 255.0
                                              alpha:1.0];

  UILabel *title = [[UILabel alloc] init];
  title.translatesAutoresizingMaskIntoConstraints = NO;
  title.text = @"Progressive Chat";
  title.textColor = [UIColor colorWithRed:0x00 / 255.0
                                    green:0xBC / 255.0
                                     blue:0xD4 / 255.0
                                    alpha:1.0];
  title.font = [UIFont boldSystemFontOfSize:28.0];
  title.textAlignment = NSTextAlignmentCenter;

  const char *ver = pchat_ios_core_version();
  UILabel *subtitle = [[UILabel alloc] init];
  subtitle.translatesAutoresizingMaskIntoConstraints = NO;
  subtitle.text = [NSString stringWithFormat:@"Pure C++26 Modules | 0%% Rust\n%s",
                                             ver ? ver : "0.1.0"];
  subtitle.textColor = [UIColor colorWithWhite:0.86 alpha:1.0];
  subtitle.font = [UIFont monospacedSystemFontOfSize:13.0 weight:UIFontWeightRegular];
  subtitle.numberOfLines = 0;
  subtitle.textAlignment = NSTextAlignmentCenter;

  self.diagLabel = [[UILabel alloc] init];
  self.diagLabel.translatesAutoresizingMaskIntoConstraints = NO;
  const char *e2ee = pchat_ios_run_e2ee_diagnostics();
  self.diagLabel.text = [NSString stringWithUTF8String:(e2ee ? e2ee : "")];
  self.diagLabel.textColor = [UIColor colorWithRed:0x8B / 255.0
                                             green:0xC3 / 255.0
                                              blue:0x4A / 255.0
                                             alpha:1.0];
  self.diagLabel.font = [UIFont monospacedSystemFontOfSize:12.0 weight:UIFontWeightRegular];
  self.diagLabel.numberOfLines = 0;
  self.diagLabel.textAlignment = NSTextAlignmentCenter;

  UIButton *retestBtn = [UIButton buttonWithType:UIButtonTypeSystem];
  retestBtn.translatesAutoresizingMaskIntoConstraints = NO;
  [retestBtn setTitle:@"Run Pure C++26 E2EE + TLS Self-Test" forState:UIControlStateNormal];
  [retestBtn setTitleColor:[UIColor blackColor] forState:UIControlStateNormal];
  retestBtn.backgroundColor = [UIColor colorWithRed:0x00 / 255.0
                                              green:0xBC / 255.0
                                               blue:0xD4 / 255.0
                                              alpha:1.0];
  retestBtn.layer.cornerRadius = 8.0;
  retestBtn.contentEdgeInsets = UIEdgeInsetsMake(10.0, 18.0, 10.0, 18.0);
  retestBtn.titleLabel.font = [UIFont boldSystemFontOfSize:14.0];
  [retestBtn addTarget:self action:@selector(onRetestTapped) forControlEvents:UIControlEventTouchUpInside];

  [self.view addSubview:title];
  [self.view addSubview:subtitle];
  [self.view addSubview:self.diagLabel];
  [self.view addSubview:retestBtn];

  [NSLayoutConstraint activateConstraints:@[
    [title.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
    [title.centerYAnchor constraintEqualToAnchor:self.view.centerYAnchor constant:-100.0],
    [subtitle.topAnchor constraintEqualToAnchor:title.bottomAnchor constant:12.0],
    [subtitle.leadingAnchor constraintEqualToAnchor:self.view.layoutMarginsGuide.leadingAnchor],
    [subtitle.trailingAnchor constraintEqualToAnchor:self.view.layoutMarginsGuide.trailingAnchor],
    [self.diagLabel.topAnchor constraintEqualToAnchor:subtitle.bottomAnchor constant:18.0],
    [self.diagLabel.leadingAnchor constraintEqualToAnchor:self.view.layoutMarginsGuide.leadingAnchor],
    [self.diagLabel.trailingAnchor constraintEqualToAnchor:self.view.layoutMarginsGuide.trailingAnchor],
    [retestBtn.topAnchor constraintEqualToAnchor:self.diagLabel.bottomAnchor constant:22.0],
    [retestBtn.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
  ]];
}

- (void)onRetestTapped {
  pchat_ios_haptic_light();
  const char *e2ee = pchat_ios_run_e2ee_diagnostics();
  self.diagLabel.text = [NSString stringWithUTF8String:(e2ee ? e2ee : "")];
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
@end

int main(int argc, char *argv[]) {
  @autoreleasepool {
    return UIApplicationMain(argc, argv, nil, NSStringFromClass([PChatAppDelegate class]));
  }
}
