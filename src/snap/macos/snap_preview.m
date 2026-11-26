/* Wada Snap — --preview-tray: the drag tray on screen, no drag needed.
 *
 * Reading the mouse position (CGEventCreate) needs no permission and no window
 * is moved, so this works on any fresh build, signed or not. The user's own
 * layouts and tray are used when the data directory is free; when an installed
 * copy holds it, the built-in defaults stand in. */
#import "snap_preview.h"
#import "snap_overlay.h"
#import "snap_storage.h"
#import "snap_windows.h"

#include "snap_drag.h"
#include "snap_i18n.h"
#include "wada.h"

#include <stdio.h>
#include <string.h>

@interface SnapTrayPreview : NSObject <NSApplicationDelegate>
@end

@implementation SnapTrayPreview {
    snap_storage_snapshot _snap;
    SnapOverlayController *_overlay;
    NSStatusItem *_status;
    NSTimer *_tick;
    BOOL _light;
    BOOL _revealed;
}

- (void)loadSnapshot {
    memset(&_snap, 0, sizeof _snap);
    snap_layout_set_init_defaults(&_snap.layouts);
    snap_tray_config_init_defaults(&_snap.tray);

    wada_err err;
    wada_err_clear(&err);
    snap_storage *st = snap_storage_open(NULL, &err);
    if (!st) {
        fprintf(stderr, "preview: using built-in layouts (%s)\n",
                err.code == WADA_ERR_STATE ? "another Wada Snap is running" : wada_err_msg(&err));
        return;
    }
    snap_storage_snapshot loaded;
    if (snap_storage_load_snapshot(st, &loaded, &err) == WADA_OK) {
        _snap = loaded;
        fprintf(stderr, "preview: using your layouts (%d in the tray)\n", _snap.tray.stack_count);
    } else {
        fprintf(stderr, "preview: using built-in layouts (%s)\n", wada_err_msg(&err));
    }
    /* Release the lock at once: the preview never writes. */
    snap_storage_close(st);
}

- (void)buildMenu {
    NSMenu *menu = [[NSMenu alloc] init];
    NSMenuItem *theme = [[NSMenuItem alloc] initWithTitle:(_light ? @"Dark Tray" : @"Light Tray")
                                                   action:@selector(toggleTheme:)
                                            keyEquivalent:@""];
    theme.target = self;
    [menu addItem:theme];
    [menu addItem:[NSMenuItem separatorItem]];
    NSMenuItem *quit = [[NSMenuItem alloc] initWithTitle:@"Quit Tray Preview"
                                                  action:@selector(terminate:)
                                           keyEquivalent:@"q"];
    [menu addItem:quit];
    _status.menu = menu;
}

- (void)applicationDidFinishLaunching:(NSNotification *)note {
    (void)note;
    [self loadSnapshot];
    NSAppearanceName look = [NSApp.effectiveAppearance
        bestMatchFromAppearancesWithNames:@[NSAppearanceNameAqua, NSAppearanceNameDarkAqua]];
    _light = ![look isEqualToString:NSAppearanceNameDarkAqua];
    _overlay = [[SnapOverlayController alloc] initWithLightTheme:_light];

    _status = [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
    _status.button.title = @"Tray Preview";
    [self buildMenu];

    __weak typeof(self) weakSelf = self;
    _tick = [NSTimer scheduledTimerWithTimeInterval:1.0 / 60.0 repeats:YES block:^(NSTimer *t) {
        (void)t;
        [weakSelf tick];
    }];
}

- (void)toggleTheme:(id)sender {
    (void)sender;
    _light = !_light;
    [_overlay setLightTheme:_light];
    [self buildMenu];
}

/* Same steps as a confirmed drag: tray on the display under the pointer,
 * hit-test the pointer, show the destination for a zone. */
- (void)tick {
    CGEventRef ev = CGEventCreate(NULL);
    CGPoint loc = ev ? CGEventGetLocation(ev) : CGPointZero;
    if (ev) CFRelease(ev);
    snap_point pt = {loc.x, loc.y};

    snap_display displays[SNAP_MAX_DISPLAYS];
    int count = snap_displays_query(displays);
    const snap_display *disp = snap_display_at_point(displays, count, pt);
    if (!disp) disp = snap_display_find_primary(displays, count);
    if (!disp) return;

    snap_tray_geometry geom;
    snap_tray_compute_geometry(disp, &_snap.layouts, &_snap.tray, NULL, &geom);
    /* The same reveal rule as a real drag: up near the tray shows it, well
     * below hides it. */
    double bottom = geom.panel_rect.y + geom.panel_rect.h;
    if (!_revealed && pt.y <= bottom + SNAP_DRAG_REVEAL_MARGIN_PT) _revealed = YES;
    else if (_revealed && pt.y > bottom + SNAP_DRAG_HIDE_MARGIN_PT) _revealed = NO;
    if (!_revealed) {
        [_overlay hideAll];
        return;
    }

    snap_tray_hit hit = snap_tray_hit_test(&geom, &_snap.layouts, pt);
    [_overlay showTray:&geom layouts:&_snap.layouts activeHit:&hit dwellProgress:0.0];
    if (hit.kind == SNAP_HIT_ZONE) {
        [_overlay showDestination:hit.dest_rect];
    } else {
        [_overlay hideDestination];
    }
}

- (void)applicationWillTerminate:(NSNotification *)note {
    (void)note;
    [_tick invalidate];
    [_overlay hideAll];
}

@end

int snap_preview_tray_run(void) {
    @autoreleasepool {
        wada_scope *sc = wada_scope_create(NULL, "preview");
        snap_i18n_register(sc);
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
        SnapTrayPreview *preview = [[SnapTrayPreview alloc] init];
        app.delegate = preview;
        fprintf(stderr, "preview: move the pointer to the top of the screen to bring up the tray. "
                        "Quit from \"Tray Preview\" in the menu bar or with Ctrl+C.\n");
        [app run];
        wada_scope_destroy(sc);
    }
    return 0;
}
