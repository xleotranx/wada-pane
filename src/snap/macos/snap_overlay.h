/* Wada Snap — click-through floating tray and destination preview panels. */
#ifndef SNAP_OVERLAY_H
#define SNAP_OVERLAY_H

#import <Cocoa/Cocoa.h>

#include "snap_layout.h"

@interface SnapOverlayController : NSObject
- (instancetype)initWithLightTheme:(BOOL)lightTheme;
- (void)setLightTheme:(BOOL)lightTheme;
- (void)showTray:(const snap_tray_geometry *)geom
         layouts:(const snap_layout_set *)layouts
       activeHit:(const snap_tray_hit *)hit
   dwellProgress:(double)dwellProgress;
- (void)showDestination:(snap_rect)destRect;
- (void)hideDestination;
- (void)hideAll;

/* Non-intrusive floating status toast (click-through, auto-dismisses). */
- (void)showToast:(const char *)message onDisplay:(snap_rect)visibleFrame;
- (void)hideToast;
@end

#endif /* SNAP_OVERLAY_H */
