/* Wada Snap — Settings window with embedded CUI 1.4.0 layout editor & controls. */
#ifndef SNAP_SETTINGS_H
#define SNAP_SETTINGS_H

#import <Cocoa/Cocoa.h>

@class SnapAgent;

enum {
    SNAP_SETTINGS_TAB_LAYOUTS = 0,
    SNAP_SETTINGS_TAB_TRAY = 1,
    SNAP_SETTINGS_TAB_GROUPS = 2,
    SNAP_SETTINGS_TAB_GENERAL = 3
};

@interface SnapSettingsController : NSObject <NSWindowDelegate>
- (instancetype)initWithAgent:(SnapAgent *)agent;
- (void)showOnTab:(int)tabIndex;
- (void)reloadFromAgent;
- (void)closeAndRelease;
@end

/* Renders all 4 Settings tabs to PNGs in `outDir` using the exact CUI software renderer. */
BOOL snap_settings_render_screenshots(const char *outDir, BOOL lightTheme);

#endif /* SNAP_SETTINGS_H */
