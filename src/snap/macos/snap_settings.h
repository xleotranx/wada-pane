/* Wada Snap — Settings: two panes, Snapping and General, drawn with CUI. */
#ifndef SNAP_SETTINGS_H
#define SNAP_SETTINGS_H

#import <Cocoa/Cocoa.h>

@class SnapAgent;

enum {
    SNAP_SETTINGS_TAB_SNAPPING = 0,
    SNAP_SETTINGS_TAB_GENERAL = 1
};

@interface SnapSettingsController : NSObject <NSWindowDelegate>
- (instancetype)initWithAgent:(SnapAgent *)agent;
- (void)showOnTab:(int)tabIndex;
- (void)reloadFromAgent;
- (void)closeAndRelease;
@end

/* Renders every Settings screen to PNGs in `outDir` using the exact CUI
 * software renderer. */
BOOL snap_settings_render_screenshots(const char *outDir, BOOL lightTheme);

/* Prints what the accessibility system sees for the Snapping pane, then (when
 * `pressIndex` is in range) presses that element and presses again to report
 * whether the click landed. Diagnostics only: never called by the app. */
void snap_settings_a11y_probe(const int *presses, int pressCount, int screenIndex);

#endif /* SNAP_SETTINGS_H */
