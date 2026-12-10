#pragma once
// The on-screen controls (touch.mm): a view laid over the game that turns
// touches into a pad, as the Android app's overlay does.
#if defined(PES17_ANDROID) && defined(PES17_IOS)
#import <UIKit/UIKit.h>

@interface PESTouchControls : UIView
// Lays the controls out for the view's current bounds.
- (void)layOut;
// Reload live control options after the in-app settings page changes them.
- (void)reloadSettings;
// Set the controls' opacity live (0.2-1.0) and remember it as "opacity".
- (void)setControlOpacity:(CGFloat)opacity;
// START pressed and let go (pause on leaving the app); works hidden too.
+ (void)tapStart;
@end
#endif
