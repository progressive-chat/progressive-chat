// SPDX-License-Identifier: AGPL-3.0-only
// Minimal Objective-C++ platform bridge for iOS/iPadOS 15+ (Safe Area, Haptics,
// AudioSession). UI rendering stays 100% in pure C++26 via SDL3 + Skia/Metal + skiff.
#import <UIKit/UIKit.h>
#import <AVFoundation/AVFoundation.h>
#include "ios_bridge.h"

pchat_safe_area pchat_ios_safe_area(void) {
  pchat_safe_area out = {0.0f, 0.0f, 0.0f, 0.0f};
  if (@available(iOS 15.0, *)) {
    for (UIScene *scene in UIApplication.sharedApplication.connectedScenes) {
      if (scene.activationState != UISceneActivationStateForegroundActive)
        continue;
      if ([scene isKindOfClass:[UIWindowScene class]]) {
        UIWindowScene *ws = (UIWindowScene *)scene;
        UIWindow *win = ws.keyWindow;
        if (win) {
          UIEdgeInsets insets = win.safeAreaInsets;
          out.top = (float)insets.top;
          out.bottom = (float)insets.bottom;
          out.left = (float)insets.left;
          out.right = (float)insets.right;
          break;
        }
      }
    }
  }
  return out;
}

void pchat_ios_haptic_light(void) {
  UIImpactFeedbackGenerator *gen =
      [[UIImpactFeedbackGenerator alloc] initWithStyle:UIImpactFeedbackStyleLight];
  [gen prepare];
  [gen impactOccurred];
}
