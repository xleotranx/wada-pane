#import "snap_agent.h"
#import "snap_hotkeys.h"
#import "snap_input.h"
#import "snap_overlay.h"
#import "snap_settings.h"
#import "snap_windows.h"

#import <ServiceManagement/ServiceManagement.h>

#include "snap_drag.h"
#include "snap_i18n.h"
#include "wada_i18n.h"
#include "wada_id.h"
#include "wada_log.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static NSString *const kSnapActivateNotification = @"dev.wadalabs.wada-snap.activate";

@implementation SnapAgent {
    /* Wada core lifetime objects */
    wada_scope *_rootScope;
    wada_bus *_bus;

    /* Storage & in-memory read-only snapshot on main thread */
    snap_storage *_storage;
    snap_storage_snapshot _snapshot;
    NSTimer *_traySaveTimer;
    BOOL _traySaveDirty;

    /* Displays & drag state machine */
    snap_display _displays[SNAP_MAX_DISPLAYS];
    int _displayCount;
    snap_drag_state _drag;
    snap_input *_input;
    snap_hotkeys *_hotkeys;
    dispatch_queue_t _axQueue;
    snap_window_ref *_activeWindow;
    snap_window_ref *_undoWindow;   /* owned on _axQueue */
    snap_rect _undoFrame;           /* owned on _axQueue */
    _Atomic bool _hasUndo;
    uint64_t _dragToken;            /* main-thread monotonic token to reject stale async arming */
    BOOL _pendingArm;
    BOOL _pendingDragValid;
    snap_point _pendingDragPt;
    uint64_t _pendingDragMs;
    BOOL _axSampleInFlight;
    uint64_t _lastAxSampleMs;
    _Atomic uint64_t _restoreGen;   /* bumped on pause, Space change, sleep, shutdown */
    NSTimer *_tickTimer;
    BOOL _trayPreviewVisible;

    /* UI */
    NSStatusItem *_statusItem;
    SnapOverlayController *_overlay;
    SnapSettingsController *_settings;
    char _lastStatus[256];
}

- (const snap_storage_snapshot *)snapshot { return &_snapshot; }
- (BOOL)isAccessibilityTrusted { return snap_ax_is_trusted(false); }
- (BOOL)hasInputMonitoringAccess { return snap_input_has_listen_access(); }
- (BOOL)isEventMonitorRunning { return snap_input_is_running(_input); }
- (const char *)lastStatusMessage { return _lastStatus; }
- (BOOL)isTrayPreviewVisible { return _trayPreviewVisible; }

- (snap_login_status)loginItemStatus {
    if (@available(macOS 13.0, *)) {
        SMAppServiceStatus st = [SMAppService mainAppService].status;
        if (st == SMAppServiceStatusEnabled) return SNAP_LOGIN_ENABLED;
        if (st == SMAppServiceStatusRequiresApproval) return SNAP_LOGIN_PENDING;
    }
    return SNAP_LOGIN_DISABLED;
}

- (void)setLoginItemEnabled:(BOOL)enabled {
    if (@available(macOS 13.0, *)) {
        NSError *err = nil;
        SMAppService *svc = [SMAppService mainAppService];
        if (enabled) [svc registerAndReturnError:&err];
        else [svc unregisterAndReturnError:&err];
        if (err) {
            snprintf(_lastStatus, sizeof _lastStatus, "%s", err.localizedDescription.UTF8String);
        }
    }
    [_settings reloadFromAgent];
}

- (void)setStatusMsg:(const char *)msg {
    snprintf(_lastStatus, sizeof _lastStatus, "%s", msg ? msg : "");
    [_settings reloadFromAgent];
}

- (void)showToastMsg:(const char *)msg {
    [self setStatusMsg:msg];
    if (!msg || !msg[0] || !_overlay) return;
    _displayCount = snap_displays_query(_displays);
    const snap_display *primary = snap_display_find_primary(_displays, _displayCount);
    if (primary) {
        [_overlay showToast:msg onDisplay:primary->visible_frame];
    }
}

/* ---- Application Lifecycle ---- */

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    (void)notification;

    _rootScope = wada_scope_create(NULL, "wada-snap");
    _bus = wada_bus_create();
    atomic_init(&_restoreGen, 1);
    atomic_init(&_hasUndo, false);
    snap_i18n_register(_rootScope);

    snap_layout_set_init_defaults(&_snapshot.layouts);
    snap_tray_config_init_defaults(&_snapshot.tray);
    _snapshot.prefs.hotkeys_enabled = true;
    snprintf(_snapshot.prefs.lang, sizeof _snapshot.prefs.lang, "en");

    wada_err err;
    wada_err_clear(&err);
    _storage = snap_storage_open(NULL, &err);
    if (!_storage && err.code == WADA_ERR_STATE) {
        /* Another Wada Snap instance already owns this data directory: hand off and exit cleanly. */
        NSString *bid = [[NSBundle mainBundle] bundleIdentifier] ?: @"dev.wadalabs.wada-snap";
        [[NSDistributedNotificationCenter defaultCenter] postNotificationName:kSnapActivateNotification
                                                                       object:bid
                                                                     userInfo:nil
                                                           deliverImmediately:YES];
        pid_t myPid = getpid();
        for (NSRunningApplication *app in [NSRunningApplication runningApplicationsWithBundleIdentifier:bid]) {
            if (app.processIdentifier != myPid) {
                [app activateWithOptions:0];
                break;
            }
        }
        [NSApp terminate:nil];
        return;
    }
    if (_storage) {
        if (snap_storage_load_snapshot(_storage, &_snapshot, &err) != WADA_OK) {
            _snapshot.prefs.paused = true;
            snprintf(_lastStatus, sizeof _lastStatus, "Storage load error: %s", wada_err_msg(&err));
        }
    } else {
        _snapshot.prefs.paused = true;
        snprintf(_lastStatus, sizeof _lastStatus, "Storage unavailable: %s", wada_err_msg(&err));
    }

    wada_i18n_set_lang_code(_snapshot.prefs.lang);

    _axQueue = dispatch_queue_create("dev.wadalabs.wada-snap.ax", DISPATCH_QUEUE_SERIAL);
    snap_drag_init(&_drag, NULL);
    _displayCount = snap_displays_query(_displays);

    _overlay = [[SnapOverlayController alloc] initWithLightTheme:_snapshot.prefs.light_theme];
    _settings = [[SnapSettingsController alloc] initWithAgent:self];

    _input = snap_input_create(agent_input_cb, (__bridge void *)self);
    [self syncEventMonitor];

    _hotkeys = snap_hotkeys_create(agent_hotkey_cb, (__bridge void *)self);
    [self syncHotkeys];

    [self setupStatusItem];
    [self registerSystemObservers];

    /* First-launch permission onboarding: open General tab once if permissions are missing. */
    if (!_snapshot.prefs.onboarded && (!snap_ax_is_trusted(false) || !snap_input_has_listen_access())) {
        _snapshot.prefs.onboarded = true;
        if (_storage) snap_storage_save_prefs(_storage, &_snapshot.prefs, NULL);
        [self openSettingsOnTab:SNAP_SETTINGS_TAB_GENERAL];
    }
}

- (void)applicationWillTerminate:(NSNotification *)notification {
    (void)notification;
    atomic_fetch_add(&_restoreGen, 1);
    [self flushPendingTraySave];
    [self cancelActiveDrag];
    [_tickTimer invalidate];
    _tickTimer = nil;

    if (_hotkeys) {
        snap_hotkeys_destroy(_hotkeys);
        _hotkeys = NULL;
    }
    if (_input) {
        snap_input_destroy(_input);
        _input = NULL;
    }

    [[NSNotificationCenter defaultCenter] removeObserver:self];
    [[[NSWorkspace sharedWorkspace] notificationCenter] removeObserver:self];
    [[NSDistributedNotificationCenter defaultCenter] removeObserver:self];

    [_settings closeAndRelease];
    [_overlay hideAll];
    [_overlay hideToast];

    /* Drain pending AX work and release any captured window handle */
    if (_axQueue) {
        dispatch_sync(_axQueue, ^{
            if (_activeWindow) {
                snap_window_release(_activeWindow);
                _activeWindow = NULL;
            }
            if (_undoWindow) {
                snap_window_release(_undoWindow);
                _undoWindow = NULL;
            }
            atomic_store(&_hasUndo, false);
        });
    }

    if (_storage) {
        snap_storage_close(_storage);
        _storage = NULL;
    }
    wada_scope_destroy(_rootScope);
    wada_bus_destroy(_bus);
    _rootScope = NULL;
    _bus = NULL;
}

/* ---- System Observers ---- */

- (void)registerSystemObservers {
    [[NSNotificationCenter defaultCenter] addObserver:self
                                             selector:@selector(handleScreenChange:)
                                                 name:NSApplicationDidChangeScreenParametersNotification
                                               object:nil];

    NSNotificationCenter *ws = [[NSWorkspace sharedWorkspace] notificationCenter];
    [ws addObserver:self selector:@selector(handleSpaceOrSleep:)
               name:NSWorkspaceActiveSpaceDidChangeNotification object:nil];
    [ws addObserver:self selector:@selector(handleSpaceOrSleep:)
               name:NSWorkspaceWillSleepNotification object:nil];
    [ws addObserver:self selector:@selector(handleAppActivated:)
               name:NSWorkspaceDidActivateApplicationNotification object:nil];

    NSString *bid = [[NSBundle mainBundle] bundleIdentifier] ?: @"dev.wadalabs.wada-snap";
    [[NSDistributedNotificationCenter defaultCenter] addObserver:self
                                                        selector:@selector(handleRemoteActivate:)
                                                            name:kSnapActivateNotification
                                                          object:bid];
}

- (void)handleRemoteActivate:(NSNotification *)n {
    (void)n;
    [self openSettingsOnTab:SNAP_SETTINGS_TAB_SNAPPING];
}

- (void)handleScreenChange:(NSNotification *)n {
    (void)n;
    [self cancelActiveDrag];
    _displayCount = snap_displays_query(_displays);
    if (_trayPreviewVisible) [self updateTrayPreview];
}

- (void)handleSpaceOrSleep:(NSNotification *)n {
    (void)n;
    atomic_fetch_add(&_restoreGen, 1);
    [self cancelActiveDrag];
}

- (void)handleAppActivated:(NSNotification *)n {
    (void)n;
    /* Recheck trust when user returns from System Settings */
    if (!snap_input_is_running(_input) && !_snapshot.prefs.paused && snap_ax_is_trusted(false)) {
        [self syncEventMonitor];
        [self rebuildMenu];
        [_settings reloadFromAgent];
    }
}

/* ---- Menu Bar ---- */

- (void)updateStatusItemIcon {
    if (!_statusItem || !_statusItem.button) return;
    BOOL active = !_snapshot.prefs.paused && snap_ax_is_trusted(false);
    NSString *symbolName = @"rectangle.split.2x2";
    NSImage *img = [NSImage imageWithSystemSymbolName:symbolName accessibilityDescription:@"Wada Snap"];
    if (img) {
        NSImageSymbolConfiguration *cfg = [NSImageSymbolConfiguration configurationWithPointSize:14.0
                                                                                          weight:NSFontWeightMedium];
        NSImage *sized = [img imageWithSymbolConfiguration:cfg];
        if (sized) img = sized;
        img.template = YES;
        _statusItem.button.image = img;
        _statusItem.button.title = @"";
    } else {
        _statusItem.button.title = @"⊞";
    }
    _statusItem.button.appearsDisabled = !active;
    _statusItem.button.toolTip = active
        ? @"Wada Snap"
        : [NSString stringWithFormat:@"Wada Snap (%s)",
           wada_tr(_snapshot.prefs.paused ? "Paused" : "Not Granted")];
}

- (void)setupStatusItem {
    _statusItem = [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
    [self updateStatusItemIcon];
    [self rebuildMenu];
}

- (void)rebuildMenu {
    [self updateStatusItemIcon];
    NSMenu *menu = [[NSMenu alloc] initWithTitle:@"Wada Snap"];

    NSString *pauseTitle = [NSString stringWithUTF8String:wada_tr(_snapshot.prefs.paused ? "Resume Snapping" : "Pause Snapping")];
    NSMenuItem *pauseItem = [[NSMenuItem alloc] initWithTitle:pauseTitle action:@selector(menuTogglePause:) keyEquivalent:@""];
    pauseItem.target = self;
    [menu addItem:pauseItem];

    [menu addItem:[NSMenuItem separatorItem]];

    /* Quick Snap submenu + Undo Last Snap */
    NSMenuItem *quickMenuItem = [[NSMenuItem alloc] initWithTitle:[NSString stringWithUTF8String:wada_tr("Quick Snap")]
                                                           action:nil keyEquivalent:@""];
    NSMenu *qsub = [[NSMenu alloc] init];

    NSMenuItem *fillItem = [[NSMenuItem alloc] initWithTitle:[NSString stringWithUTF8String:wada_tr("Snap Focused Window (Fill)")]
                                                      action:@selector(menuSnapFocusedFill:) keyEquivalent:@""];
    fillItem.target = self;
    [qsub addItem:fillItem];

    NSMenuItem *leftItem = [[NSMenuItem alloc] initWithTitle:[NSString stringWithUTF8String:wada_tr("Snap Focused Window (Left Half)")]
                                                      action:@selector(menuSnapFocusedLeft:) keyEquivalent:@""];
    leftItem.target = self;
    [qsub addItem:leftItem];

    NSMenuItem *rightItem = [[NSMenuItem alloc] initWithTitle:[NSString stringWithUTF8String:wada_tr("Snap Focused Window (Right Half)")]
                                                       action:@selector(menuSnapFocusedRight:) keyEquivalent:@""];
    rightItem.target = self;
    [qsub addItem:rightItem];

    NSMenuItem *topItem = [[NSMenuItem alloc] initWithTitle:[NSString stringWithUTF8String:wada_tr("Snap Focused Window (Top Half)")]
                                                     action:@selector(menuSnapFocusedTop:) keyEquivalent:@""];
    topItem.target = self;
    [qsub addItem:topItem];

    NSMenuItem *botItem = [[NSMenuItem alloc] initWithTitle:[NSString stringWithUTF8String:wada_tr("Snap Focused Window (Bottom Half)")]
                                                     action:@selector(menuSnapFocusedBottom:) keyEquivalent:@""];
    botItem.target = self;
    [qsub addItem:botItem];

    NSMenuItem *centerItem = [[NSMenuItem alloc] initWithTitle:[NSString stringWithUTF8String:wada_tr("Center Focused Window")]
                                                        action:@selector(menuSnapFocusedCenter:) keyEquivalent:@""];
    centerItem.target = self;
    [qsub addItem:centerItem];

    [qsub addItem:[NSMenuItem separatorItem]];

    NSMenuItem *nextDispItem = [[NSMenuItem alloc] initWithTitle:[NSString stringWithUTF8String:wada_tr("Move Focused Window to Next Display")]
                                                          action:@selector(menuMoveNextDisplay:) keyEquivalent:@""];
    nextDispItem.target = self;
    [qsub addItem:nextDispItem];

    quickMenuItem.submenu = qsub;
    [menu addItem:quickMenuItem];

    NSMenuItem *undoItem = [[NSMenuItem alloc] initWithTitle:[NSString stringWithUTF8String:wada_tr("Undo Last Snap")]
                                                      action:atomic_load(&_hasUndo) ? @selector(menuUndoLastSnap:) : nil
                                               keyEquivalent:@""];
    undoItem.target = self;
    undoItem.enabled = atomic_load(&_hasUndo) ? YES : NO;
    [menu addItem:undoItem];

    [menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem *saveGrp = [[NSMenuItem alloc] initWithTitle:[NSString stringWithUTF8String:wada_tr("Save Window Group")]
                                                     action:@selector(menuCaptureGroup:) keyEquivalent:@""];
    saveGrp.target = self;
    [menu addItem:saveGrp];

    NSMenuItem *restoreMenuItem = [[NSMenuItem alloc] initWithTitle:[NSString stringWithUTF8String:wada_tr("Restore Window Group")]
                                                             action:nil keyEquivalent:@""];
    NSMenu *sub = [[NSMenu alloc] init];
    if (_snapshot.groups.count == 0) {
        NSMenuItem *none = [[NSMenuItem alloc] initWithTitle:[NSString stringWithUTF8String:wada_tr("No Saved Groups")]
                                                      action:nil keyEquivalent:@""];
        none.enabled = NO;
        [sub addItem:none];
    } else {
        for (int i = 0; i < _snapshot.groups.count; i++) {
            const snap_group *g = &_snapshot.groups.items[i];
            NSMenuItem *gi = [[NSMenuItem alloc] initWithTitle:[NSString stringWithUTF8String:g->name]
                                                        action:@selector(menuRestoreGroup:) keyEquivalent:@""];
            gi.target = self;
            gi.representedObject = [NSString stringWithUTF8String:g->id];
            [sub addItem:gi];
        }

        /* Deleting a group is a menu action, not a settings pane. */
        [sub addItem:[NSMenuItem separatorItem]];
        for (int i = 0; i < _snapshot.groups.count; i++) {
            const snap_group *g = &_snapshot.groups.items[i];
            NSString *title = [NSString stringWithFormat:@"%@ %@",
                               [NSString stringWithUTF8String:wada_tr("Delete")],
                               [NSString stringWithUTF8String:g->name]];
            NSMenuItem *di = [[NSMenuItem alloc] initWithTitle:title
                                                        action:@selector(menuDeleteGroup:) keyEquivalent:@""];
            di.target = self;
            di.representedObject = [NSString stringWithUTF8String:g->id];
            [sub addItem:di];
        }
    }
    restoreMenuItem.submenu = sub;
    [menu addItem:restoreMenuItem];

    [menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem *settingsItem = [[NSMenuItem alloc] initWithTitle:[NSString stringWithUTF8String:wada_tr("Settings…")]
                                                          action:@selector(menuOpenSettings:) keyEquivalent:@","];
    settingsItem.target = self;
    [menu addItem:settingsItem];

    if (!snap_ax_is_trusted(false)) {
        NSMenuItem *permItem = [[NSMenuItem alloc] initWithTitle:[NSString stringWithUTF8String:wada_tr("Permissions…")]
                                                          action:@selector(menuOpenPermissions:) keyEquivalent:@""];
        permItem.target = self;
        [menu addItem:permItem];
    }

    [menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem *quitItem = [[NSMenuItem alloc] initWithTitle:[NSString stringWithUTF8String:wada_tr("Quit Wada Snap")]
                                                      action:@selector(menuQuit:) keyEquivalent:@"q"];
    quitItem.target = self;
    [menu addItem:quitItem];

    _statusItem.menu = menu;
}

- (void)menuTogglePause:(id)sender { (void)sender; [self setPaused:!_snapshot.prefs.paused]; }
- (void)menuOpenSettings:(id)sender { (void)sender; [self openSettingsOnTab:SNAP_SETTINGS_TAB_SNAPPING]; }
- (void)menuCaptureGroup:(id)sender {
    (void)sender;
    char name[64];
    wada_trf(name, sizeof name, "Workspace %d", _snapshot.groups.count + 1);
    [self captureGroupWithName:name];
}

- (void)menuDeleteGroup:(NSMenuItem *)sender {
    NSString *gid = sender.representedObject;
    if (gid) [self deleteGroupWithId:gid.UTF8String];
    [self rebuildMenu];
}
- (void)menuOpenPermissions:(id)sender { (void)sender; [self openSettingsOnTab:SNAP_SETTINGS_TAB_GENERAL]; }
- (void)menuQuit:(id)sender { (void)sender; [NSApp terminate:nil]; }

- (void)menuRestoreGroup:(NSMenuItem *)sender {
    NSString *gid = sender.representedObject;
    if (gid.length) [self restoreGroupWithId:gid.UTF8String];
}

- (void)recordUndoOnAxQueue:(const snap_window_ref *)ref originalFrame:(snap_rect)origFrame {
    if (_undoWindow) {
        snap_window_release(_undoWindow);
        _undoWindow = NULL;
    }
    _undoWindow = snap_window_retain(ref);
    _undoFrame = origFrame;
    atomic_store(&_hasUndo, _undoWindow != NULL);
}

- (void)snapFocusedWithZone:(snap_zone)zone {
    if (!snap_ax_is_trusted(false)) {
        [self openSettingsOnTab:SNAP_SETTINGS_TAB_GENERAL];
        return;
    }
    typedef struct { int count; snap_display items[SNAP_MAX_DISPLAYS]; } disp_snap;
    disp_snap ds;
    ds.count = snap_displays_query(ds.items);
    double gap = _snapshot.tray.gap_px;

    dispatch_async(_axQueue, ^{
        snap_rect curFrame;
        uint32_t did = 0;
        snap_window_ref *ref = snap_window_resolve_focused(&curFrame, &did);
        if (!ref) return;
        snap_point center = {curFrame.x + curFrame.w * 0.5, curFrame.y + curFrame.h * 0.5};
        const snap_display *disp = snap_display_at_point(ds.items, ds.count, center);
        snap_rect target;
        if (disp && snap_zone_to_rect(&zone, disp->visible_frame, gap, &target)) {
            snap_rect settled;
            snap_apply_result res = snap_window_apply_frame(ref, target, &settled);
            if (res == SNAP_APPLY_OK || res == SNAP_APPLY_CLAMPED) {
                [self recordUndoOnAxQueue:ref originalFrame:curFrame];
            }
            dispatch_async(dispatch_get_main_queue(), ^{
                [self rebuildMenu];
                if (res == SNAP_APPLY_CLAMPED) {
                    [self showToastMsg:wada_tr("Window could only be partly arranged (clamped by app).")];
                } else if (res == SNAP_APPLY_FAILED) {
                    [self showToastMsg:wada_tr("Window arrangement failed and could not be fully restored.")];
                }
            });
        }
        snap_window_release(ref);
    });
}

- (void)moveFocusedToNextDisplay {
    if (!snap_ax_is_trusted(false)) {
        [self openSettingsOnTab:SNAP_SETTINGS_TAB_GENERAL];
        return;
    }
    typedef struct { int count; snap_display items[SNAP_MAX_DISPLAYS]; } disp_snap;
    disp_snap ds;
    ds.count = snap_displays_query(ds.items);
    if (ds.count < 2) {
        [self showToastMsg:wada_tr("Need at least two displays to move window.")];
        return;
    }

    dispatch_async(_axQueue, ^{
        snap_rect curFrame;
        uint32_t did = 0;
        snap_window_ref *ref = snap_window_resolve_focused(&curFrame, &did);
        if (!ref) return;
        snap_point center = {curFrame.x + curFrame.w * 0.5, curFrame.y + curFrame.h * 0.5};
        const snap_display *curDisp = snap_display_at_point(ds.items, ds.count, center);
        int curIdx = 0;
        if (curDisp) {
            for (int i = 0; i < ds.count; i++) {
                if (ds.items[i].id == curDisp->id) { curIdx = i; break; }
            }
        }
        const snap_display *nextDisp = &ds.items[(curIdx + 1) % ds.count];
        snap_rect norm = curDisp ? snap_rect_normalize(curFrame, curDisp->visible_frame)
                                 : (snap_rect){0.05, 0.05, 0.8, 0.8};
        snap_rect target = snap_rect_denormalize_clamped(norm, nextDisp->visible_frame);
        snap_rect settled;
        snap_apply_result res = snap_window_apply_frame(ref, target, &settled);
        if (res == SNAP_APPLY_OK || res == SNAP_APPLY_CLAMPED) {
            [self recordUndoOnAxQueue:ref originalFrame:curFrame];
        }
        snap_window_release(ref);
        dispatch_async(dispatch_get_main_queue(), ^{
            [self rebuildMenu];
            if (res == SNAP_APPLY_OK) {
                [self showToastMsg:wada_tr("Moved window to next display.")];
            } else if (res == SNAP_APPLY_CLAMPED) {
                [self showToastMsg:wada_tr("Window could only be partly arranged (clamped by app).")];
            } else if (res == SNAP_APPLY_FAILED) {
                [self showToastMsg:wada_tr("Window arrangement failed and could not be fully restored.")];
            }
        });
    });
}

- (void)undoLastSnap {
    if (!atomic_load(&_hasUndo)) {
        [self showToastMsg:wada_tr("No previous snap to undo.")];
        return;
    }
    dispatch_async(_axQueue, ^{
        if (!_undoWindow) {
            atomic_store(&_hasUndo, false);
            dispatch_async(dispatch_get_main_queue(), ^{
                [self rebuildMenu];
                [self showToastMsg:wada_tr("No previous snap to undo.")];
            });
            return;
        }
        snap_rect settled;
        snap_apply_result res = snap_window_apply_frame(_undoWindow, _undoFrame, &settled);
        snap_window_release(_undoWindow);
        _undoWindow = NULL;
        atomic_store(&_hasUndo, false);
        dispatch_async(dispatch_get_main_queue(), ^{
            [self rebuildMenu];
            if (res == SNAP_APPLY_OK || res == SNAP_APPLY_CLAMPED) {
                [self showToastMsg:wada_tr("Restored window to pre-snap position.")];
            } else {
                [self showToastMsg:wada_tr("Could not undo last snap (window closed or unavailable).")];
            }
        });
    });
}

- (void)menuSnapFocusedFill:(id)sender { (void)sender; snap_zone z = {"z1", 0, 0, 12, 12}; [self snapFocusedWithZone:z]; }
- (void)menuSnapFocusedLeft:(id)sender { (void)sender; snap_zone z = {"z1", 0, 0, 6, 12}; [self snapFocusedWithZone:z]; }
- (void)menuSnapFocusedRight:(id)sender { (void)sender; snap_zone z = {"z2", 6, 0, 6, 12}; [self snapFocusedWithZone:z]; }
- (void)menuSnapFocusedTop:(id)sender { (void)sender; snap_zone z = {"z1", 0, 0, 12, 6}; [self snapFocusedWithZone:z]; }
- (void)menuSnapFocusedBottom:(id)sender { (void)sender; snap_zone z = {"z2", 0, 6, 12, 6}; [self snapFocusedWithZone:z]; }
- (void)menuSnapFocusedCenter:(id)sender { (void)sender; snap_zone z = {"z1", 2, 1, 8, 10}; [self snapFocusedWithZone:z]; }
- (void)menuMoveNextDisplay:(id)sender { (void)sender; [self moveFocusedToNextDisplay]; }
- (void)menuUndoLastSnap:(id)sender { (void)sender; [self undoLastSnap]; }

/* ---- Global Hotkeys ---- */

- (void)syncHotkeys {
    if (!_hotkeys) return;
    if (_snapshot.prefs.paused || !_snapshot.prefs.hotkeys_enabled) {
        snap_hotkeys_stop(_hotkeys);
        return;
    }
    if (!snap_hotkeys_is_running(_hotkeys)) {
        snap_hotkeys_start(_hotkeys);
    }
}

static void agent_hotkey_cb(snap_hotkey_action action, void *user) {
    SnapAgent *self = (__bridge SnapAgent *)user;
    if (!self) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        [self handleHotkeyAction:action];
    });
}

- (void)handleHotkeyAction:(snap_hotkey_action)action {
    if (_snapshot.prefs.paused || !_snapshot.prefs.hotkeys_enabled) return;
    switch (action) {
        case SNAP_HOTKEY_FILL:         [self menuSnapFocusedFill:nil]; break;
        case SNAP_HOTKEY_LEFT:         [self menuSnapFocusedLeft:nil]; break;
        case SNAP_HOTKEY_RIGHT:        [self menuSnapFocusedRight:nil]; break;
        case SNAP_HOTKEY_TOP:          [self menuSnapFocusedTop:nil]; break;
        case SNAP_HOTKEY_BOTTOM:       [self menuSnapFocusedBottom:nil]; break;
        case SNAP_HOTKEY_CENTER:       [self menuSnapFocusedCenter:nil]; break;
        case SNAP_HOTKEY_NEXT_DISPLAY: [self moveFocusedToNextDisplay]; break;
        case SNAP_HOTKEY_UNDO:         [self undoLastSnap]; break;
    }
}

/* ---- Event Monitor & Drag Flow ---- */

- (void)syncEventMonitor {
    if (_snapshot.prefs.paused || !snap_ax_is_trusted(false)) {
        [self cancelActiveDrag];
        snap_input_stop(_input);
        return;
    }
    if (!snap_input_is_running(_input)) {
        snap_input_start(_input);
    }
}

static void agent_input_cb(snap_input_event_kind kind, snap_point pt, uint64_t ts, void *user) {
    SnapAgent *self = (__bridge SnapAgent *)user;
    if (!self) return;
    [self handleInputKind:kind point:pt timestampMs:ts];
}

- (void)ensureTickTimer:(BOOL)active {
    if (!active) {
        [_tickTimer invalidate];
        _tickTimer = nil;
        return;
    }
    if (_tickTimer) return;
    __weak typeof(self) weakSelf = self;
    _tickTimer = [NSTimer scheduledTimerWithTimeInterval:0.05 repeats:YES block:^(NSTimer * _Nonnull t) {
        (void)t;
        [weakSelf handleDragTick];
    }];
}

- (void)cancelActiveDrag {
    _dragToken++;
    _pendingArm = NO;
    _pendingDragValid = NO;
    _axSampleInFlight = NO;
    _lastAxSampleMs = 0;
    snap_drag_cancel(&_drag);
    [self ensureTickTimer:NO];
    if (!_trayPreviewVisible) {
        [_overlay hideAll];
    }
    if (_axQueue) {
        dispatch_async(_axQueue, ^{
            if (_activeWindow) {
                snap_window_release(_activeWindow);
                _activeWindow = NULL;
            }
        });
    }
}

- (void)requestArmedWindowSample:(uint64_t)nowMs {
    if (_drag.phase != SNAP_DRAG_ARMED || _axSampleInFlight || !_axQueue) return;
    if (_lastAxSampleMs != 0 && nowMs >= _lastAxSampleMs && (nowMs - _lastAxSampleMs) < 20u) {
        return;
    }
    _axSampleInFlight = YES;
    _lastAxSampleMs = nowMs;
    uint64_t gen = _drag.generation;
    uint64_t wid = _drag.window_id;
    dispatch_async(_axQueue, ^{
        if (!_activeWindow || snap_window_id(_activeWindow) != wid) {
            dispatch_async(dispatch_get_main_queue(), ^{
                _axSampleInFlight = NO;
            });
            return;
        }
        snap_rect frame;
        bool ok = snap_window_read_frame(_activeWindow, &frame);
        dispatch_async(dispatch_get_main_queue(), ^{
            _axSampleInFlight = NO;
            if (snap_drag_window_sample(&_drag, snap_monotonic_ms(), gen, wid, ok, frame,
                                        _displays, _displayCount, &_snapshot.layouts, &_snapshot.tray)) {
                if (_drag.phase == SNAP_DRAG_IDLE) {
                    /* Window vanished or user resized instead of moving: stop polling cleanly. */
                    [self ensureTickTimer:NO];
                    if (!_trayPreviewVisible) [_overlay hideAll];
                    dispatch_async(_axQueue, ^{
                        if (_activeWindow && snap_window_id(_activeWindow) == wid) {
                            snap_window_release(_activeWindow);
                            _activeWindow = NULL;
                        }
                    });
                } else {
                    [self refreshOverlayForDrag];
                }
            }
        });
    });
}

- (void)refreshOverlayForDrag {
    if (!snap_drag_overlay_visible(&_drag)) {
        [_overlay hideAll];
        return;
    }
    double dwellProg = 0.0;
    if (_drag.dwell_active && _snapshot.tray.dwell_ms > 0) {
        uint64_t elapsed = snap_monotonic_ms() - _drag.dwell_start_ms;
        dwellProg = (double)elapsed / (double)_snapshot.tray.dwell_ms;
    }
    [_overlay showTray:&_drag.tray_geom layouts:&_snapshot.layouts activeHit:&_drag.current_hit dwellProgress:dwellProg];
    snap_rect dest;
    if (snap_drag_has_target(&_drag, &dest)) {
        [_overlay showDestination:dest];
    } else {
        [_overlay hideDestination];
    }
}

- (void)handleDragTick {
    if (_drag.phase == SNAP_DRAG_IDLE) {
        [self ensureTickTimer:NO];
        return;
    }
    uint64_t now = snap_monotonic_ms();
    if (snap_drag_tick(&_drag, now, _displays, _displayCount, &_snapshot.layouts, &_snapshot.tray)) {
        [self refreshOverlayForDrag];
        if (_drag.phase == SNAP_DRAG_IDLE) [self ensureTickTimer:NO];
    } else if (_drag.dwell_active) {
        [self refreshOverlayForDrag];
    }
}

- (void)handleInputKind:(snap_input_event_kind)kind point:(snap_point)pt timestampMs:(uint64_t)ts {
    if (_snapshot.prefs.paused) return;

    if (kind == SNAP_INPUT_TAP_DISABLED) {
        [self cancelActiveDrag];
        if (!snap_ax_is_trusted(false) || !snap_input_has_listen_access()) {
            snap_input_stop(_input);
            [self rebuildMenu];
            [_settings reloadFromAgent];
        }
        return;
    }

    if (kind == SNAP_INPUT_MOUSE_DOWN) {
        /* Close live tray placement preview when a real drag begins */
        if (_trayPreviewVisible) {
            _trayPreviewVisible = NO;
            [_overlay hideAll];
            [_settings reloadFromAgent];
        }
        if (_displayCount <= 0) {
            _displayCount = snap_displays_query(_displays);
        }
        uint64_t token = ++_dragToken;
        _pendingArm = YES;
        _pendingDragValid = NO;
        _axSampleInFlight = NO;
        _lastAxSampleMs = 0;

        /* Resolve candidate window asynchronously on serial AX worker */
        dispatch_async(_axQueue, ^{
            if (_activeWindow) {
                snap_window_release(_activeWindow);
                _activeWindow = NULL;
            }
            snap_rect frame;
            uint32_t did = 0;
            snap_window_ref *ref = snap_window_resolve_at_point(pt, &frame, &did);
            if (!ref) {
                dispatch_async(dispatch_get_main_queue(), ^{
                    if (_dragToken == token) _pendingArm = NO;
                });
                return;
            }
            _activeWindow = ref;
            uint64_t wid = snap_window_id(ref);
            dispatch_async(dispatch_get_main_queue(), ^{
                if (_dragToken != token) return;
                _pendingArm = NO;
                const snap_display *disp = snap_display_at_point(_displays, _displayCount, pt);
                if (snap_drag_mouse_down(&_drag, ts, pt, true, wid, frame, disp ? disp->id : 0)) {
                    [self ensureTickTimer:YES];
                    if (_pendingDragValid) {
                        snap_drag_mouse_move(&_drag, _pendingDragMs, _pendingDragPt,
                                             _displays, _displayCount, &_snapshot.layouts, &_snapshot.tray);
                        [self requestArmedWindowSample:_pendingDragMs];
                    }
                }
            });
        });
    } else if (kind == SNAP_INPUT_MOUSE_DRAGGED) {
        if (_pendingArm) {
            _pendingDragValid = YES;
            _pendingDragPt = pt;
            _pendingDragMs = ts;
        } else if (_drag.phase == SNAP_DRAG_ARMED) {
            snap_drag_mouse_move(&_drag, ts, pt, _displays, _displayCount, &_snapshot.layouts, &_snapshot.tray);
            [self requestArmedWindowSample:ts];
        } else if (_drag.phase == SNAP_DRAG_CONFIRMED) {
            if (snap_drag_mouse_move(&_drag, ts, pt, _displays, _displayCount, &_snapshot.layouts, &_snapshot.tray)) {
                [self refreshOverlayForDrag];
            }
        }
    } else if (kind == SNAP_INPUT_MOUSE_UP) {
        _dragToken++;
        _pendingArm = NO;
        _pendingDragValid = NO;
        _axSampleInFlight = NO;
        _lastAxSampleMs = 0;
        snap_rect preDragFrame = _drag.initial_window_frame;
        snap_drag_intent intent;
        snap_drag_mouse_up(&_drag, ts, pt, _displays, _displayCount, &_snapshot.layouts, &_snapshot.tray, &intent);
        [self ensureTickTimer:NO];
        [_overlay hideAll];

        if (intent.should_snap) {
            snap_rect target = intent.target_rect;
            uint64_t wid = intent.window_id;
            /* Queue single window operation after native drag ends */
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(25 * NSEC_PER_MSEC)), _axQueue, ^{
                if (!_activeWindow || snap_window_id(_activeWindow) != wid) return;
                snap_rect settled;
                snap_apply_result res = snap_window_apply_frame(_activeWindow, target, &settled);
                if (res == SNAP_APPLY_OK || res == SNAP_APPLY_CLAMPED) {
                    [self recordUndoOnAxQueue:_activeWindow originalFrame:preDragFrame];
                }
                snap_window_release(_activeWindow);
                _activeWindow = NULL;
                dispatch_async(dispatch_get_main_queue(), ^{
                    [self rebuildMenu];
                    if (res == SNAP_APPLY_CLAMPED) {
                        [self showToastMsg:wada_tr("Window could only be partly arranged (clamped by app).")];
                    } else if (res == SNAP_APPLY_FAILED) {
                        [self showToastMsg:wada_tr("Window arrangement failed and could not be fully restored.")];
                    }
                });
            });
        } else {
            dispatch_async(_axQueue, ^{
                if (_activeWindow) {
                    snap_window_release(_activeWindow);
                    _activeWindow = NULL;
                }
            });
        }
    }
}

/* ---- Preferences & Permissions ---- */

- (void)setPaused:(BOOL)paused {
    _snapshot.prefs.paused = paused;
    if (paused) atomic_fetch_add(&_restoreGen, 1);
    if (_storage) snap_storage_save_prefs(_storage, &_snapshot.prefs, NULL);
    if (_bus) wada_bus_publish(_bus, "snap/paused", &_snapshot.prefs.paused, sizeof _snapshot.prefs.paused);
    [self syncEventMonitor];
    [self syncHotkeys];
    [self rebuildMenu];
    [_settings reloadFromAgent];
}

- (void)setLightTheme:(BOOL)lightTheme {
    _snapshot.prefs.light_theme = lightTheme;
    if (_storage) snap_storage_save_prefs(_storage, &_snapshot.prefs, NULL);
    [_overlay setLightTheme:lightTheme];
    [_settings reloadFromAgent];
}

- (void)setHotkeysEnabled:(BOOL)enabled {
    _snapshot.prefs.hotkeys_enabled = enabled;
    if (_storage) snap_storage_save_prefs(_storage, &_snapshot.prefs, NULL);
    [self syncHotkeys];
    [_settings reloadFromAgent];
}

- (void)setLanguageCode:(const char *)langCode {
    if (!langCode || !langCode[0]) return;
    snprintf(_snapshot.prefs.lang, sizeof _snapshot.prefs.lang, "%s", langCode);
    wada_i18n_set_lang_code(_snapshot.prefs.lang);
    if (_storage) snap_storage_save_prefs(_storage, &_snapshot.prefs, NULL);
    [self rebuildMenu];
    [_settings reloadFromAgent];
}

- (void)requestAccessibilityPrompt {
    snap_ax_is_trusted(true);
    [self recheckPermissions];
}

- (void)openAccessibilitySettings {
    snap_ax_open_system_settings();
}

- (void)openInputMonitoringSettings {
    snap_input_open_system_settings();
}

- (void)recheckPermissions {
    [self syncEventMonitor];
    [self rebuildMenu];
    [_settings reloadFromAgent];
}

/* ---- Layouts & Tray ---- */

- (void)flushPendingTraySave {
    [_traySaveTimer invalidate];
    _traySaveTimer = nil;
    if (_traySaveDirty && _storage) {
        _traySaveDirty = NO;
        snap_storage_save_tray(_storage, &_snapshot.tray, NULL);
    }
}

- (BOOL)saveCustomLayout:(const snap_layout *)layout errorOut:(wada_err *)err {
    if (!layout) return NO;
    [self flushPendingTraySave];
    snap_layout_set next = _snapshot.layouts;
    if (snap_layout_set_upsert(&next, layout, err) != WADA_OK) return NO;
    if (_storage && snap_storage_save_layout(_storage, layout, err) != WADA_OK) return NO;
    _snapshot.layouts = next;
    if (_trayPreviewVisible) [self updateTrayPreview];
    [_settings reloadFromAgent];
    return YES;
}

- (BOOL)duplicateLayout:(const char *)srcId newName:(const char *)newName errorOut:(wada_err *)err {
    [self flushPendingTraySave];
    char newId[SNAP_MAX_ID_BYTES];
    char rawId[32];
    wada_id_make(rawId, sizeof rawId);
    snprintf(newId, sizeof newId, "lay-%s", rawId);

    snap_layout_set next = _snapshot.layouts;
    if (snap_layout_set_duplicate(&next, srcId, newId, newName, err) != WADA_OK) return NO;
    int idx = snap_layout_find(&next, newId);
    if (idx < 0) return NO;

    /* Automatically add the new custom layout to the tray in the same atomic transaction. */
    snap_tray_config nextTray = _snapshot.tray;
    bool updateTray = false;
    if (nextTray.stack_count < SNAP_MAX_STACKS) {
        snap_tray_stack *st = &nextTray.stacks[nextTray.stack_count++];
        st->count = 1;
        snprintf(st->layout_ids[0], SNAP_MAX_ID_BYTES, "%s", newId);
        if (nextTray.visible_stacks < nextTray.stack_count && nextTray.stack_count <= 8) {
            nextTray.visible_stacks = nextTray.stack_count;
        }
        if (snap_tray_config_validate(&nextTray, &next, NULL) == WADA_OK) {
            updateTray = true;
        }
    }

    if (_storage && snap_storage_save_layout_and_tray(_storage, &next.items[idx],
                                                      updateTray ? &nextTray : NULL, err) != WADA_OK) {
        return NO;
    }
    _snapshot.layouts = next;
    if (updateTray) _snapshot.tray = nextTray;

    if (_trayPreviewVisible) [self updateTrayPreview];
    [_settings reloadFromAgent];
    return YES;
}

- (BOOL)deleteLayout:(const char *)layoutId errorOut:(wada_err *)err {
    [self flushPendingTraySave];
    snap_layout_set nextL = _snapshot.layouts;
    snap_tray_config nextT = _snapshot.tray;
    if (snap_layout_set_delete(&nextL, &nextT, layoutId, err) != WADA_OK) return NO;
    if (_storage && snap_storage_delete_layout(_storage, layoutId, &nextT, err) != WADA_OK) return NO;
    _snapshot.layouts = nextL;
    _snapshot.tray = nextT;
    if (_trayPreviewVisible) [self updateTrayPreview];
    [_settings reloadFromAgent];
    return YES;
}

- (BOOL)saveTrayConfig:(const snap_tray_config *)tray errorOut:(wada_err *)err {
    if (!tray) return NO;
    [_traySaveTimer invalidate];
    _traySaveTimer = nil;
    _traySaveDirty = NO;
    if (snap_tray_config_validate(tray, &_snapshot.layouts, err) != WADA_OK) return NO;
    if (_storage && snap_storage_save_tray(_storage, tray, err) != WADA_OK) return NO;
    _snapshot.tray = *tray;
    if (_trayPreviewVisible) [self updateTrayPreview];
    [_settings reloadFromAgent];
    return YES;
}

- (void)updateTrayConfigDraft:(const snap_tray_config *)tray {
    if (!tray) return;
    if (snap_tray_config_validate(tray, &_snapshot.layouts, NULL) != WADA_OK) return;
    _snapshot.tray = *tray;
    if (_trayPreviewVisible) [self updateTrayPreview];

    _traySaveDirty = YES;
    [_traySaveTimer invalidate];
    __weak typeof(self) weakSelf = self;
    _traySaveTimer = [NSTimer scheduledTimerWithTimeInterval:0.30
                                                     repeats:NO
                                                       block:^(NSTimer * _Nonnull t) {
        (void)t;
        [weakSelf flushPendingTraySave];
    }];
}

- (void)updateTrayPreview {
    if (!_trayPreviewVisible || _drag.phase != SNAP_DRAG_IDLE) return;
    _displayCount = snap_displays_query(_displays);
    const snap_display *primary = snap_display_find_primary(_displays, _displayCount);
    if (!primary) return;
    snap_tray_geometry geom;
    snap_tray_compute_geometry(primary, &_snapshot.layouts, &_snapshot.tray, NULL, &geom);
    [_overlay showTray:&geom layouts:&_snapshot.layouts activeHit:NULL dwellProgress:0.0];
}

- (void)setTrayPreviewVisible:(BOOL)visible {
    _trayPreviewVisible = visible;
    if (visible && _drag.phase == SNAP_DRAG_IDLE) {
        [self updateTrayPreview];
    } else if (!visible && _drag.phase == SNAP_DRAG_IDLE) {
        [_overlay hideAll];
    }
    [_settings reloadFromAgent];
}

/* ---- Window Groups ---- */

- (void)captureGroupWithName:(const char *)name {
    if (!name || !name[0]) return;
    char rawId[32];
    wada_id_make(rawId, sizeof rawId);
    NSString *nsGid = [NSString stringWithFormat:@"grp-%s", rawId];
    NSString *nsGname = [NSString stringWithUTF8String:name];
    NSString *nsSalt = [NSString stringWithUTF8String:_snapshot.group_salt];

    typedef struct { int count; snap_display items[SNAP_MAX_DISPLAYS]; } disp_snap;
    disp_snap ds;
    ds.count = snap_displays_query(ds.items);

    dispatch_async(_axQueue, ^{
        snap_inventory inv;
        snap_inventory_capture(nsSalt.UTF8String, ds.items, ds.count, &inv);
        snap_group grp;
        int skipped = 0;
        int captured = snap_group_capture(nsGid.UTF8String, nsGname.UTF8String, inv.windows, inv.count,
                                          ds.items, ds.count, &grp, &skipped);
        snap_inventory_free(&inv);

        dispatch_async(dispatch_get_main_queue(), ^{
            if (captured > 0 && _snapshot.groups.count < SNAP_MAX_GROUPS) {
                if (!_storage || snap_storage_save_group(_storage, &grp, NULL) == WADA_OK) {
                    _snapshot.groups.items[_snapshot.groups.count++] = grp;
                    [self rebuildMenu];
                }
            }
            char msg[160];
            wada_trf(msg, sizeof msg, "Captured %d windows (%d skipped)", captured, skipped);
            [self showToastMsg:msg];
        });
    });
}

- (void)restoreGroupWithId:(const char *)groupId {
    if (!groupId || !groupId[0]) return;
    int idx = -1;
    for (int i = 0; i < _snapshot.groups.count; i++) {
        if (strcmp(_snapshot.groups.items[i].id, groupId) == 0) {
            idx = i;
            break;
        }
    }
    if (idx < 0) return;
    snap_group grp = _snapshot.groups.items[idx];
    NSString *nsSalt = [NSString stringWithUTF8String:_snapshot.group_salt];
    typedef struct { int count; snap_display items[SNAP_MAX_DISPLAYS]; } disp_snap;
    disp_snap ds;
    ds.count = snap_displays_query(ds.items);

    uint64_t expectedRestoreGen = atomic_load(&_restoreGen);

    dispatch_async(_axQueue, ^{
        snap_inventory inv;
        snap_inventory_capture(nsSalt.UTF8String, ds.items, ds.count, &inv);
        snap_restore_plan plan;
        snap_group_plan_restore(&grp, inv.windows, inv.count, ds.items, ds.count, &plan);

        int moved = 0, failed = 0;
        int skipped = plan.skipped_missing + plan.skipped_ambiguous;

        for (int i = 0; i < plan.count; i++) {
            if (atomic_load(&_restoreGen) != expectedRestoreGen) break;
            const snap_restore_item *it = &plan.items[i];
            if (it->kind != SNAP_RESTORE_MOVE) continue;
            const snap_window_ref *ref = snap_inventory_find_ref(&inv, it->live_id);
            if (!ref) { skipped++; continue; }
            snap_rect settled;
            snap_apply_result res = snap_window_apply_frame(ref, it->target_frame, &settled);
            if (res == SNAP_APPLY_OK || res == SNAP_APPLY_CLAMPED) moved++;
            else failed++;
        }
        snap_inventory_free(&inv);

        dispatch_async(dispatch_get_main_queue(), ^{
            char msg[160];
            wada_trf(msg, sizeof msg, "Restored %d, skipped %d, failed %d", moved, skipped, failed);
            [self showToastMsg:msg];
        });
    });
}

- (void)deleteGroupWithId:(const char *)groupId {
    if (!groupId) return;
    if (_storage && snap_storage_delete_group(_storage, groupId, NULL) != WADA_OK) return;
    for (int i = 0; i < _snapshot.groups.count; i++) {
        if (strcmp(_snapshot.groups.items[i].id, groupId) == 0) {
            for (int j = i; j + 1 < _snapshot.groups.count; j++) {
                _snapshot.groups.items[j] = _snapshot.groups.items[j + 1];
            }
            _snapshot.groups.count--;
            break;
        }
    }
    [self rebuildMenu];
    [_settings reloadFromAgent];
}

/* ---- Native Import / Export Dialogs ---- */

- (void)exportConfigInteractive {
    if (!_storage) return;
    [self flushPendingTraySave];
    NSSavePanel *panel = [NSSavePanel savePanel];
    panel.nameFieldStringValue = @"wada-snap-config.json";
    if ([panel runModal] == NSModalResponseOK && panel.URL.path.length) {
        wada_err err;
        wada_err_clear(&err);
        if (snap_storage_export_config(_storage, panel.URL.path.UTF8String, &err) == WADA_OK) {
            [self showToastMsg:wada_tr("Exported configuration.")];
        } else {
            [self showToastMsg:wada_err_msg(&err)];
        }
    }
}

- (void)importConfigInteractive {
    if (!_storage) return;
    [self flushPendingTraySave];
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.canChooseFiles = YES;
    panel.canChooseDirectories = NO;
    panel.allowsMultipleSelection = NO;
    if ([panel runModal] == NSModalResponseOK && panel.URL.path.length) {
        const char *path = panel.URL.path.UTF8String;
        snap_import_preview prev;
        wada_err err;
        wada_err_clear(&err);
        if (snap_storage_preview_import(path, &prev, &err) != WADA_OK) {
            [self showToastMsg:wada_err_msg(&err)];
            return;
        }

        char infoBuf[320];
        wada_trf(infoBuf, sizeof infoBuf, "Replace saved layouts and tray with %s?", prev.summary);
        NSAlert *alert = [[NSAlert alloc] init];
        alert.messageText = [NSString stringWithUTF8String:wada_tr("Import Wada Snap Configuration?")];
        alert.informativeText = [NSString stringWithUTF8String:infoBuf];
        [alert addButtonWithTitle:[NSString stringWithUTF8String:wada_tr("Import")]];
        [alert addButtonWithTitle:[NSString stringWithUTF8String:wada_tr("Cancel")]];
        if ([alert runModal] == NSAlertFirstButtonReturn) {
            if (snap_storage_import_config(_storage, path, &err) == WADA_OK) {
                snap_storage_load_snapshot(_storage, &_snapshot, NULL);
                [self showToastMsg:wada_tr("Imported configuration.")];
            } else {
                [self showToastMsg:wada_err_msg(&err)];
            }
        }
    }
}

/* ---- Settings Lifecycle ---- */

- (void)openSettingsOnTab:(int)tabIndex {
    [_settings showOnTab:tabIndex];
}

- (void)settingsDidClose {
    [self flushPendingTraySave];
    if (_trayPreviewVisible) {
        _trayPreviewVisible = NO;
        if (_drag.phase == SNAP_DRAG_IDLE) [_overlay hideAll];
    }
}

@end
