// SPDX-License-Identifier: AGPL-3.0-only
// Pure Objective-C UIKit host for iOS/iPadOS 15+ invoking the pure C++26
// Progressive Chat engine via C ABI (zero Apple libc++ ABI mixing).
#import <UIKit/UIKit.h>
#include "ios_bridge.h"

@interface PChatViewController : UIViewController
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
  title.font = [UIFont boldSystemFontOfSize:26.0];
  title.textAlignment = NSTextAlignmentCenter;

  const char *ver = pchat_ios_core_version();
  UILabel *subtitle = [[UILabel alloc] init];
  subtitle.translatesAutoresizingMaskIntoConstraints = NO;
  subtitle.text = [NSString stringWithFormat:@"Pure C++26 Modules | 0%% Rust\n%s",
                                             ver ? ver : "0.1.0"];
  subtitle.textColor = [UIColor colorWithWhite:0.88 alpha:1.0];
  subtitle.font = [UIFont monospacedSystemFontOfSize:13.0 weight:UIFontWeightRegular];
  subtitle.numberOfLines = 0;
  subtitle.textAlignment = NSTextAlignmentCenter;

  [self.view addSubview:title];
  [self.view addSubview:subtitle];
  [NSLayoutConstraint activateConstraints:@[
    [title.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
    [title.centerYAnchor constraintEqualToAnchor:self.view.centerYAnchor constant:-24.0],
    [subtitle.topAnchor constraintEqualToAnchor:title.bottomAnchor constant:12.0],
    [subtitle.leadingAnchor constraintEqualToAnchor:self.view.layoutMarginsGuide.leadingAnchor],
    [subtitle.trailingAnchor constraintEqualToAnchor:self.view.layoutMarginsGuide.trailingAnchor],
  ]];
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
