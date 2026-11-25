#import "snap_agent.h"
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

@implementation SnapAgent {
    /* Wada core lifetime objects */
    wada_scope *_rootScope;
    wada_bus *_bus;

    /* Storage & in-memory read-only snapshot on main thread */
    snap_storage *_storage;
    snap_storage_snapshot _snapshot;

    /* Displays & drag state machine */
    snap_display _displays[SNAP_MAX_DISPLAYS];
    int _displayCount;
    snap_drag_state _drag;
    snap_input *_input;
    dispatch_queue_t _axQueue;
    snap_window_ref *_activeWindow;
    uint64_t _dragToken;            /* main-thread monotonic token to reject stale async arming */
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

/* ---- Application Lifecycle ---- */

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    (void)notification;

    _rootScope = wada_scope_create(NULL, "wada-snap");
    _bus = wada_bus_create();
    atomic_init(&_restoreGen, 1);
    snap_i18n_register(_rootScope);

    snap_layout_set_init_defaults(&_snapshot.layouts);
    snap_tray_config_init_defaults(&_snapshot.tray);
    snprintf(_snapshot.prefs.lang, sizeof _snapshot.prefs.lang, "en");

    wada_err err;
    wada_err_clear(&err);
    _storage = snap_storage_open(NULL, &err);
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

    [self setupStatusItem];
    [self registerSystemObservers];
}

- (void)applicationWillTerminate:(NSNotification *)notification {
    (void)notification;
    atomic_fetch_add(&_restoreGen, 1);
    [self cancelActiveDrag];
    [_tickTimer invalidate];
    _tickTimer = nil;

    if (_input) {
        snap_input_destroy(_input);
        _input = NULL;
    }

    [[NSNotificationCenter defaultCenter] removeObserver:self];
    [[[NSWorkspace sharedWorkspace] notificationCenter] removeObserver:self];

    [_settings closeAndRelease];
    [_overlay hideAll];

    /* Drain pending AX work and release any captured window handle */
    if (_axQueue) {
        dispatch_sync(_axQueue, ^{
            if (_activeWindow) {
                snap_window_release(_activeWindow);
                _activeWindow = NULL;
            }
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

- (void)setupStatusItem {
    _statusItem = [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
    _statusItem.button.title = @"⊞";
    _statusItem.button.toolTip = @"Wada Snap";
    [self rebuildMenu];
}

- (void)rebuildMenu {
    NSMenu *menu = [[NSMenu alloc] initWithTitle:@"Wada Snap"];

    NSString *pauseTitle = [NSString stringWithUTF8String:wada_tr(_snapshot.prefs.paused ? "Resume Snapping" : "Pause Snapping")];
    NSMenuItem *pauseItem = [[NSMenuItem alloc] initWithTitle:pauseTitle action:@selector(menuTogglePause:) keyEquivalent:@""];
    pauseItem.target = self;
    [menu addItem:pauseItem];

    [menu addItem:[NSMenuItem separatorItem]];

    /* Quick snap focused window (helpful for keyboard/menu use & spike debugging) */
    NSMenuItem *fillItem = [[NSMenuItem alloc] initWithTitle:[NSString stringWithUTF8String:wada_tr("Snap Focused Window (Fill)")]
                                                      action:@selector(menuSnapFocusedFill:) keyEquivalent:@""];
    fillItem.target = self;
    [menu addItem:fillItem];

    NSMenuItem *leftItem = [[NSMenuItem alloc] initWithTitle:[NSString stringWithUTF8String:wada_tr("Snap Focused Window (Left Half)")]
                                                      action:@selector(menuSnapFocusedLeft:) keyEquivalent:@""];
    leftItem.target = self;
    [menu addItem:leftItem];

    NSMenuItem *rightItem = [[NSMenuItem alloc] initWithTitle:[NSString stringWithUTF8String:wada_tr("Snap Focused Window (Right Half)")]
                                                       action:@selector(menuSnapFocusedRight:) keyEquivalent:@""];
    rightItem.target = self;
    [menu addItem:rightItem];

    [menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem *saveGrp = [[NSMenuItem alloc] initWithTitle:[NSString stringWithUTF8String:wada_tr("Save Window Group…")]
                                                     action:@selector(menuOpenGroups:) keyEquivalent:@""];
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
- (void)menuOpenSettings:(id)sender { (void)sender; [self openSettingsOnTab:SNAP_SETTINGS_TAB_LAYOUTS]; }
- (void)menuOpenGroups:(id)sender { (void)sender; [self openSettingsOnTab:SNAP_SETTINGS_TAB_GROUPS]; }
- (void)menuOpenPermissions:(id)sender { (void)sender; [self openSettingsOnTab:SNAP_SETTINGS_TAB_GENERAL]; }
- (void)menuQuit:(id)sender { (void)sender; [NSApp terminate:nil]; }

- (void)menuRestoreGroup:(NSMenuItem *)sender {
    NSString *gid = sender.representedObject;
    if (gid.length) [self restoreGroupWithId:gid.UTF8String];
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
            dispatch_async(dispatch_get_main_queue(), ^{
                if (res == SNAP_APPLY_CLAMPED) {
                    [self setStatusMsg:wada_tr("Window could only be partly arranged (clamped by app).")];
                } else if (res == SNAP_APPLY_FAILED) {
                    [self setStatusMsg:wada_tr("Window arrangement failed and could not be fully restored.")];
                }
            });
        }
        snap_window_release(ref);
    });
}

- (void)menuSnapFocusedFill:(id)sender { (void)sender; snap_zone z = {"z1", 0, 0, 12, 12}; [self snapFocusedWithZone:z]; }
- (void)menuSnapFocusedLeft:(id)sender { (void)sender; snap_zone z = {"z1", 0, 0, 6, 12}; [self snapFocusedWithZone:z]; }
- (void)menuSnapFocusedRight:(id)sender { (void)sender; snap_zone z = {"z2", 6, 0, 6, 12}; [self snapFocusedWithZone:z]; }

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
    snap_drag_cancel(&_drag);
    [self ensureTickTimer:NO];
    if (!_trayPreviewVisible) {
        [_overlay hideAll];
    }
    dispatch_async(_axQueue, ^{
        if (_activeWindow) {
            snap_window_release(_activeWindow);
            _activeWindow = NULL;
        }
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
        if (!snap_ax_is_trusted(false)) {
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
        _displayCount = snap_displays_query(_displays);
        uint64_t token = ++_dragToken;

        /* Resolve candidate window asynchronously on serial AX worker */
        dispatch_async(_axQueue, ^{
            if (_activeWindow) {
                snap_window_release(_activeWindow);
                _activeWindow = NULL;
            }
            snap_rect frame;
            uint32_t did = 0;
            snap_window_ref *ref = snap_window_resolve_at_point(pt, &frame, &did);
            if (!ref) return;
            _activeWindow = ref;
            uint64_t wid = snap_window_id(ref);
            dispatch_async(dispatch_get_main_queue(), ^{
                if (_dragToken != token) return;
                const snap_display *disp = snap_display_at_point(_displays, _displayCount, pt);
                if (snap_drag_mouse_down(&_drag, ts, pt, true, wid, frame, disp ? disp->id : 0)) {
                    [self ensureTickTimer:YES];
                }
            });
        });
    } else if (kind == SNAP_INPUT_MOUSE_DRAGGED) {
        if (_drag.phase == SNAP_DRAG_ARMED) {
            snap_drag_mouse_move(&_drag, ts, pt, _displays, _displayCount, &_snapshot.layouts, &_snapshot.tray);
            uint64_t gen = _drag.generation;
            uint64_t wid = _drag.window_id;
            dispatch_async(_axQueue, ^{
                if (!_activeWindow || snap_window_id(_activeWindow) != wid) return;
                snap_rect frame;
                bool ok = snap_window_read_frame(_activeWindow, &frame);
                dispatch_async(dispatch_get_main_queue(), ^{
                    if (snap_drag_window_sample(&_drag, snap_monotonic_ms(), gen, wid, ok, frame,
                                                _displays, _displayCount, &_snapshot.layouts, &_snapshot.tray)) {
                        [self refreshOverlayForDrag];
                    }
                });
            });
        } else if (_drag.phase == SNAP_DRAG_CONFIRMED) {
            if (snap_drag_mouse_move(&_drag, ts, pt, _displays, _displayCount, &_snapshot.layouts, &_snapshot.tray)) {
                [self refreshOverlayForDrag];
            }
        }
    } else if (kind == SNAP_INPUT_MOUSE_UP) {
        _dragToken++;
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
                snap_window_release(_activeWindow);
                _activeWindow = NULL;
                dispatch_async(dispatch_get_main_queue(), ^{
                    if (res == SNAP_APPLY_CLAMPED) {
                        [self setStatusMsg:wada_tr("Window could only be partly arranged (clamped by app).")];
                    } else if (res == SNAP_APPLY_FAILED) {
                        [self setStatusMsg:wada_tr("Window arrangement failed and could not be fully restored.")];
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
    [self rebuildMenu];
    [_settings reloadFromAgent];
}

- (void)setLightTheme:(BOOL)lightTheme {
    _snapshot.prefs.light_theme = lightTheme;
    if (_storage) snap_storage_save_prefs(_storage, &_snapshot.prefs, NULL);
    [_overlay setLightTheme:lightTheme];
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

- (void)recheckPermissions {
    [self syncEventMonitor];
    [self rebuildMenu];
    [_settings reloadFromAgent];
}

/* ---- Layouts & Tray ---- */

- (BOOL)saveCustomLayout:(const snap_layout *)layout errorOut:(wada_err *)err {
    if (!layout) return NO;
    snap_layout_set next = _snapshot.layouts;
    if (snap_layout_set_upsert(&next, layout, err) != WADA_OK) return NO;
    if (_storage && snap_storage_save_layout(_storage, layout, err) != WADA_OK) return NO;
    _snapshot.layouts = next;
    if (_trayPreviewVisible) [self updateTrayPreview];
    [_settings reloadFromAgent];
    return YES;
}

- (BOOL)duplicateLayout:(const char *)srcId newName:(const char *)newName errorOut:(wada_err *)err {
    char newId[SNAP_MAX_ID_BYTES];
    char rawId[32];
    wada_id_make(rawId, sizeof rawId);
    snprintf(newId, sizeof newId, "lay-%s", rawId);

    snap_layout_set next = _snapshot.layouts;
    if (snap_layout_set_duplicate(&next, srcId, newId, newName, err) != WADA_OK) return NO;
    int idx = snap_layout_find(&next, newId);
    if (idx < 0) return NO;
    if (_storage && snap_storage_save_layout(_storage, &next.items[idx], err) != WADA_OK) return NO;
    _snapshot.layouts = next;

    /* Automatically add the new custom layout to the tray so it appears immediately on drag. */
    if (_snapshot.tray.stack_count < SNAP_MAX_STACKS) {
        snap_tray_config nextTray = _snapshot.tray;
        snap_tray_stack *st = &nextTray.stacks[nextTray.stack_count++];
        st->count = 1;
        snprintf(st->layout_ids[0], SNAP_MAX_ID_BYTES, "%s", newId);
        if (nextTray.visible_stacks < nextTray.stack_count && nextTray.stack_count <= 8) {
            nextTray.visible_stacks = nextTray.stack_count;
        }
        if (snap_tray_config_validate(&nextTray, &_snapshot.layouts, NULL) == WADA_OK) {
            if (!_storage || snap_storage_save_tray(_storage, &nextTray, NULL) == WADA_OK) {
                _snapshot.tray = nextTray;
            }
        }
    }

    if (_trayPreviewVisible) [self updateTrayPreview];
    [_settings reloadFromAgent];
    return YES;
}

- (BOOL)deleteLayout:(const char *)layoutId errorOut:(wada_err *)err {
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
    if (snap_tray_config_validate(tray, &_snapshot.layouts, err) != WADA_OK) return NO;
    if (_storage && snap_storage_save_tray(_storage, tray, err) != WADA_OK) return NO;
    _snapshot.tray = *tray;
    if (_trayPreviewVisible) [self updateTrayPreview];
    [_settings reloadFromAgent];
    return YES;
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
            [self setStatusMsg:msg];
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
            [self setStatusMsg:msg];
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
    NSSavePanel *panel = [NSSavePanel savePanel];
    panel.nameFieldStringValue = @"wada-snap-config.json";
    if ([panel runModal] == NSModalResponseOK && panel.URL.path.length) {
        wada_err err;
        wada_err_clear(&err);
        if (snap_storage_export_config(_storage, panel.URL.path.UTF8String, &err) == WADA_OK) {
            [self setStatusMsg:"Exported configuration."];
        } else {
            [self setStatusMsg:wada_err_msg(&err)];
        }
    }
}

- (void)importConfigInteractive {
    if (!_storage) return;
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
            [self setStatusMsg:wada_err_msg(&err)];
            return;
        }

        NSAlert *alert = [[NSAlert alloc] init];
        alert.messageText = @"Import Wada Snap Configuration?";
        alert.informativeText = [NSString stringWithFormat:@"Replace saved layouts and tray with %s?", prev.summary];
        [alert addButtonWithTitle:@"Import"];
        [alert addButtonWithTitle:@"Cancel"];
        if ([alert runModal] == NSAlertFirstButtonReturn) {
            if (snap_storage_import_config(_storage, path, &err) == WADA_OK) {
                snap_storage_load_snapshot(_storage, &_snapshot, NULL);
                [self setStatusMsg:"Imported configuration."];
            } else {
                [self setStatusMsg:wada_err_msg(&err)];
            }
        }
    }
}

/* ---- Settings Lifecycle ---- */

- (void)openSettingsOnTab:(int)tabIndex {
    [_settings showOnTab:tabIndex];
}

- (void)settingsDidClose {
    if (_trayPreviewVisible) {
        _trayPreviewVisible = NO;
        if (_drag.phase == SNAP_DRAG_IDLE) [_overlay hideAll];
    }
}

@end
