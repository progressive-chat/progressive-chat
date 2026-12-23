// SPDX-License-Identifier: AGPL-3.0-only
// Pure Objective-C platform bridge for iOS/iPadOS 15+: Safe Area, Haptics, and
// real AVFoundation (AVPlayer + AVAudioSession + ICY timedMetadata) streaming
// audio engine for the compiled-in Progressive Radio applet.
#import <UIKit/UIKit.h>
#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#include "ios_bridge.h"

@interface PChatRadioAudioEngine : NSObject <AVPlayerItemMetadataOutputPushDelegate>
@property(strong, nonatomic) AVPlayer *player;
@property(strong, nonatomic) AVPlayerItemMetadataOutput *metadataOutput;
@end

@implementation PChatRadioAudioEngine

+ (instancetype)shared {
  static PChatRadioAudioEngine *inst = nil;
  static dispatch_once_t onceToken;
  dispatch_once(&onceToken, ^{
    inst = [[PChatRadioAudioEngine alloc] init];
  });
  return inst;
}

- (void)configureSession {
  AVAudioSession *session = [AVAudioSession sharedInstance];
  NSError *err = nil;
  [session setCategory:AVAudioSessionCategoryPlayback
                  mode:AVAudioSessionModeDefault
               options:AVAudioSessionCategoryOptionAllowBluetoothA2DP
                 error:&err];
  [session setActive:YES error:&err];
}

- (void)playURLString:(NSString *)urlStr volume:(float)volume {
  if (urlStr.length == 0)
    return;
  NSURL *url = [NSURL URLWithString:urlStr];
  if (!url)
    return;
  [self configureSession];

  AVPlayerItem *item = [AVPlayerItem playerItemWithURL:url];
  self.metadataOutput = [[AVPlayerItemMetadataOutput alloc] initWithIdentifiers:nil];
  [self.metadataOutput setDelegate:self queue:dispatch_get_main_queue()];
  [item addOutput:self.metadataOutput];

  if (!self.player) {
    self.player = [AVPlayer playerWithPlayerItem:item];
  } else {
    [self.player replaceCurrentItemWithPlayerItem:item];
  }
  self.player.volume = volume;
  [self.player play];
}

- (void)stop {
  [self.player pause];
  [self.player replaceCurrentItemWithPlayerItem:nil];
}

- (void)setVolume:(float)volume {
  if (self.player)
    self.player.volume = volume;
}

- (void)metadataOutput:(AVPlayerItemMetadataOutput *)output
    didOutputTimedMetadataGroups:(NSArray<AVTimedMetadataGroup *> *)groups
             fromPlayerItemTrack:(AVPlayerItemTrack *)track {
  (void)output;
  (void)track;
  for (AVTimedMetadataGroup *group in groups) {
    for (AVMetadataItem *item in group.items) {
      NSString *val = item.stringValue;
      if (val.length > 0) {
        NSString *icy = [NSString stringWithFormat:@"StreamTitle='%@';", val];
        pchat_ios_radio_apply_icy(icy.UTF8String);
      }
    }
  }
}

@end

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

void pchat_ios_audio_play_url(const char *url, float volume) {
  if (!url)
    return;
  NSString *nsUrl = [NSString stringWithUTF8String:url];
  dispatch_async(dispatch_get_main_queue(), ^{
    [[PChatRadioAudioEngine shared] playURLString:nsUrl volume:volume];
  });
}

void pchat_ios_audio_stop(void) {
  dispatch_async(dispatch_get_main_queue(), ^{
    [[PChatRadioAudioEngine shared] stop];
  });
}

void pchat_ios_audio_set_volume(float volume) {
  dispatch_async(dispatch_get_main_queue(), ^{
    [[PChatRadioAudioEngine shared] setVolume:volume];
  });
}
