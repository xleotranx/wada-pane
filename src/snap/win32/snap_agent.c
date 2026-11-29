/* Wada Snap (Windows) — system-tray agent, drag-to-snap coordinator, and hotkeys. */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#include <commdlg.h>

#include "snap_agent.h"
#include "snap_drag.h"
#include "snap_hotkeys.h"
#include "snap_i18n.h"
#include "snap_input.h"
#include "snap_overlay.h"
#include "snap_settings.h"
#include "snap_windows.h"

#include "wada_i18n.h"
#include "wada_id.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WM_SNAP_TRAY       (WM_APP + 1)
#define WM_SNAP_INPUT      (WM_APP + 2)
#define WM_SNAP_ACTIVATE   (WM_APP + 3)
#define WM_SNAP_EXPORT_CFG (WM_APP + 4)
#define WM_SNAP_IMPORT_CFG (WM_APP + 5)

#define TIMER_DRAG_TICK         1
#define TIMER_APPLY_SNAP        2
#define TIMER_WORKSPACE_RESTORE 3

#define IDM_UNDO           1001
#define IDM_PAUSE          1002
#define IDM_SETTINGS       1003
#define IDM_QUIT           1004
#define IDM_WS_SAVE        1010
#define IDM_WS_MANAGE      1011
#define IDM_WS_RESTORE_BASE 2000

static const WCHAR kAgentClass[] = L"WadaSnapAgentWindow";
static const WCHAR kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const WCHAR kRunValue[] = L"WadaSnap";

typedef enum snap_launch_slot_state {
    SNAP_SLOT_PENDING = 0,
    SNAP_SLOT_SETTLING = 1,
    SNAP_SLOT_DONE = 2,
    SNAP_SLOT_FAILED = 3
} snap_launch_slot_state;

typedef struct snap_launch_slot {
    snap_launch_slot_state state;
    char bundle_id[SNAP_BUNDLE_ID_CAP];
    char app_path[SNAP_APP_PATH_CAP];
    snap_rect target_frame;
    uint32_t launched_pid;
    uint64_t matched_ms;
    snap_window_ref *matched_ref;
} snap_launch_slot;

typedef struct snap_restore_session {
    bool active;
    char workspace_name[SNAP_MAX_NAME_BYTES];
    uint64_t start_ms;
    int moved_ok;
    int launched_ok;
    int skipped_count;
    int failed_count;
    int slot_count;
    snap_launch_slot slots[SNAP_MAX_GROUP_WINDOWS];
    uint64_t known_ids[SNAP_INVENTORY_MAX];
    int known_count;
} snap_restore_session;

struct snap_agent {
    HWND hwnd;
    NOTIFYICONDATAW nid;
    HICON icon_active;
    HICON icon_paused;
    UINT msg_taskbar_created;

    wada_scope *root_scope;
    snap_storage *storage;
    snap_storage_snapshot snapshot;

    snap_display displays[SNAP_MAX_DISPLAYS];
    int display_count;
    snap_drag_state drag;
    snap_input *input;
    snap_hotkeys *hotkeys;
    snap_overlay *overlay;
    snap_settings *settings;

    snap_window_ref *active_window;
    snap_window_ref *undo_window;
    snap_rect undo_frame;
    bool has_undo;

    /* Deferred snap after native drag release */
    bool has_pending_snap;
    snap_window_ref *pending_snap_win;
    snap_rect pending_snap_target;
    snap_rect pending_snap_pre_frame;

    snap_restore_session restore;

    uint64_t last_sample_ms;
    bool tick_timer_on;
    bool modal_dialog_open;
    bool taskbar_light;
    snap_login_status login_status;
    char last_status[256];
};

/* ---- System Theme & Language ---- */

static bool win32_system_prefers_light(void) {
    HKEY key = NULL;
    DWORD val = 1, sz = sizeof val;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      0, KEY_READ, &key) == ERROR_SUCCESS) {
        RegQueryValueExW(key, L"AppsUseLightTheme", NULL, NULL, (LPBYTE)&val, &sz);
        RegCloseKey(key);
    }
    return val != 0;
}

static bool win32_taskbar_prefers_light(void) {
    HKEY key = NULL;
    DWORD val = 1, sz = sizeof val;
    bool found = false;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      0, KEY_READ, &key) == ERROR_SUCCESS) {
        if (RegQueryValueExW(key, L"SystemUsesLightTheme", NULL, NULL, (LPBYTE)&val, &sz) == ERROR_SUCCESS) {
            found = true;
        }
        RegCloseKey(key);
    }
    return found ? (val != 0) : win32_system_prefers_light();
}

static void win32_system_lang(char *out, size_t cap) {
    LANGID lid = GetUserDefaultUILanguage();
    if (PRIMARYLANGID(lid) == LANG_VIETNAMESE) {
        snprintf(out, cap, "vi");
    } else {
        snprintf(out, cap, "en");
    }
}

/* ---- Procedural 2x2 Grid Tray Icon (SM_CXSMICON 32-bit ARGB) ---- */

static HICON create_grid_icon(bool active, bool light_taskbar) {
    int sz = GetSystemMetrics(SM_CXSMICON);
    if (sz < 16) sz = 16;
    if (sz > 64) sz = 64;

    BITMAPV5HEADER bi;
    memset(&bi, 0, sizeof bi);
    bi.bV5Size = sizeof bi;
    bi.bV5Width = sz;
    bi.bV5Height = -sz;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask   = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask  = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    uint32_t *bits = NULL;
    HDC hdc = GetDC(NULL);
    HBITMAP color = CreateDIBSection(hdc, (BITMAPINFO *)&bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    ReleaseDC(NULL, hdc);
    if (!color || !bits) return CopyIcon(LoadIconW(NULL, IDI_APPLICATION));

    memset(bits, 0, (size_t)(sz * sz) * sizeof(uint32_t));
    uint8_t c = light_taskbar ? 30 : 240;
    uint8_t a = active ? 245 : 110;
    uint8_t pc = (uint8_t)(((unsigned)c * a + 127u) / 255u);
    uint32_t fg = ((uint32_t)a << 24) | ((uint32_t)pc << 16) | ((uint32_t)pc << 8) | pc;
    uint32_t accent = active ? 0xFF2878FAu : fg;

    int pad = sz / 8;
    if (pad < 2) pad = 2;
    int gut = sz / 8;
    if (gut < 2) gut = 2;
    int pane = (sz - 2 * pad - gut) / 2;
    if (pane < 2) pane = 2;
    int c1 = pad + pane + gut;

    const int boxes[4][4] = {
        { pad, pad, pad + pane, pad + pane },
        { c1,  pad, c1 + pane,  pad + pane },
        { pad, c1,  pad + pane, c1 + pane },
        { c1,  c1,  c1 + pane,  c1 + pane }
    };
    for (int b = 0; b < 4; b++) {
        uint32_t col = (b == 0) ? accent : fg;
        for (int y = boxes[b][1]; y < boxes[b][3] && y < sz; y++) {
            for (int x = boxes[b][0]; x < boxes[b][2] && x < sz; x++) {
                bits[y * sz + x] = col;
            }
        }
    }

    uint8_t mask_bits[64 * 8] = {0};
    HBITMAP mask = CreateBitmap(sz, sz, 1, 1, mask_bits);
    ICONINFO ii;
    memset(&ii, 0, sizeof ii);
    ii.fIcon = TRUE;
    ii.hbmMask = mask;
    ii.hbmColor = color;
    HICON hicon = CreateIconIndirect(&ii);
    DeleteObject(color);
    DeleteObject(mask);
    return hicon ? hicon : CopyIcon(LoadIconW(NULL, IDI_APPLICATION));
}

static void utf8_to_wide(const char *s, WCHAR *out, int cap) {
    if (!out || cap <= 0) return;
    out[0] = 0;
    if (s && s[0]) MultiByteToWideChar(CP_UTF8, 0, s, -1, out, cap);
}

static void update_tray_icon(snap_agent *ag) {
    if (!ag || !ag->hwnd) return;
    ag->nid.hIcon = ag->snapshot.prefs.paused ? ag->icon_paused : ag->icon_active;
    if (ag->snapshot.prefs.paused) {
        char tip[128];
        snprintf(tip, sizeof tip, "Wada Snap (%s)", wada_tr("Paused"));
        utf8_to_wide(tip, ag->nid.szTip, (int)(sizeof(ag->nid.szTip) / sizeof(WCHAR)));
    } else {
        utf8_to_wide("Wada Snap", ag->nid.szTip, (int)(sizeof(ag->nid.szTip) / sizeof(WCHAR)));
    }
    Shell_NotifyIconW(NIM_MODIFY, &ag->nid);
}

static void add_tray_icon(snap_agent *ag) {
    memset(&ag->nid, 0, sizeof ag->nid);
    ag->nid.cbSize = sizeof ag->nid;
    ag->nid.hWnd = ag->hwnd;
    ag->nid.uID = 1;
    ag->nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    ag->nid.uCallbackMessage = WM_SNAP_TRAY;
    ag->nid.hIcon = ag->snapshot.prefs.paused ? ag->icon_paused : ag->icon_active;
    utf8_to_wide("Wada Snap", ag->nid.szTip, (int)(sizeof(ag->nid.szTip) / sizeof(WCHAR)));
    Shell_NotifyIconW(NIM_ADD, &ag->nid);
}

/* ---- Status & Toast ---- */

static void agent_show_toast(snap_agent *ag, const char *msg) {
    if (!ag) return;
    snprintf(ag->last_status, sizeof ag->last_status, "%s", msg ? msg : "");
    snap_settings_reload(ag->settings);
    if (!msg || !msg[0] || !ag->overlay) return;
    ag->display_count = snap_displays_query(ag->displays);
    const snap_display *primary = snap_display_find_primary(ag->displays, ag->display_count);
    if (primary) {
        snap_overlay_show_toast(ag->overlay, msg, primary->visible_frame);
    }
}

/* ---- Undo & Window Snapping ---- */

static void record_undo(snap_agent *ag, const snap_window_ref *ref, snap_rect orig_frame) {
    if (ag->undo_window) {
        snap_window_release(ag->undo_window);
        ag->undo_window = NULL;
    }
    ag->undo_window = snap_window_retain(ref);
    ag->undo_frame = orig_frame;
    ag->has_undo = (ag->undo_window != NULL);
}

static void snap_focused_with_zone(snap_agent *ag, snap_zone zone) {
    ag->display_count = snap_displays_query(ag->displays);
    snap_rect cur_frame;
    uint32_t did = 0;
    snap_window_ref *ref = snap_window_resolve_focused(&cur_frame, &did);
    if (!ref) return;

    snap_point center = { cur_frame.x + cur_frame.w * 0.5, cur_frame.y + cur_frame.h * 0.5 };
    const snap_display *disp = snap_display_at_point(ag->displays, ag->display_count, center);
    snap_rect target;
    if (disp && snap_zone_to_rect(&zone, disp->visible_frame, ag->snapshot.tray.gap_px, &target)) {
        snap_rect settled;
        snap_apply_result res = snap_window_apply_frame(ref, target, &settled);
        if (res == SNAP_APPLY_OK || res == SNAP_APPLY_CLAMPED) {
            record_undo(ag, ref, cur_frame);
        }
        if (res == SNAP_APPLY_CLAMPED) {
            agent_show_toast(ag, wada_tr("Window could only be partly arranged (clamped by app)."));
        } else if (res == SNAP_APPLY_FAILED) {
            agent_show_toast(ag, wada_tr("Window arrangement failed and could not be fully restored."));
        }
    }
    snap_window_release(ref);
}

void snap_agent_move_next_display(snap_agent *ag) {
    if (!ag) return;
    ag->display_count = snap_displays_query(ag->displays);
    if (ag->display_count < 2) {
        agent_show_toast(ag, wada_tr("Need at least two displays to move window."));
        return;
    }
    snap_rect cur_frame;
    uint32_t did = 0;
    snap_window_ref *ref = snap_window_resolve_focused(&cur_frame, &did);
    if (!ref) return;

    snap_point center = { cur_frame.x + cur_frame.w * 0.5, cur_frame.y + cur_frame.h * 0.5 };
    const snap_display *cur_disp = snap_display_at_point(ag->displays, ag->display_count, center);
    int cur_idx = 0;
    if (cur_disp) {
        for (int i = 0; i < ag->display_count; i++) {
            if (ag->displays[i].id == cur_disp->id) { cur_idx = i; break; }
        }
    }
    const snap_display *next_disp = &ag->displays[(cur_idx + 1) % ag->display_count];
    snap_rect norm = cur_disp ? snap_rect_normalize(cur_frame, cur_disp->visible_frame)
                              : (snap_rect){ 0.05, 0.05, 0.8, 0.8 };
    snap_rect target = snap_rect_denormalize_clamped(norm, next_disp->visible_frame);
    snap_rect settled;
    snap_apply_result res = snap_window_apply_frame(ref, target, &settled);
    if (res == SNAP_APPLY_OK || res == SNAP_APPLY_CLAMPED) {
        record_undo(ag, ref, cur_frame);
    }
    snap_window_release(ref);
    if (res == SNAP_APPLY_OK) {
        agent_show_toast(ag, wada_tr("Moved window to next display."));
    } else if (res == SNAP_APPLY_CLAMPED) {
        agent_show_toast(ag, wada_tr("Window could only be partly arranged (clamped by app)."));
    } else if (res == SNAP_APPLY_FAILED) {
        agent_show_toast(ag, wada_tr("Window arrangement failed and could not be fully restored."));
    }
}

void snap_agent_undo_last_snap(snap_agent *ag) {
    if (!ag || !ag->has_undo || !ag->undo_window) {
        if (ag) agent_show_toast(ag, wada_tr("No previous snap to undo."));
        return;
    }
    snap_rect settled;
    snap_apply_result res = snap_window_apply_frame(ag->undo_window, ag->undo_frame, &settled);
    snap_window_release(ag->undo_window);
    ag->undo_window = NULL;
    ag->has_undo = false;
    if (res == SNAP_APPLY_OK || res == SNAP_APPLY_CLAMPED) {
        agent_show_toast(ag, wada_tr("Restored window to pre-snap position."));
    } else {
        agent_show_toast(ag, wada_tr("Could not undo last snap (window closed or unavailable)."));
    }
}

/* ---- Drag-to-Snap Flow ---- */

static void ensure_tick_timer(snap_agent *ag, bool active) {
    if (active && !ag->tick_timer_on) {
        SetTimer(ag->hwnd, TIMER_DRAG_TICK, 50, NULL);
        ag->tick_timer_on = true;
    } else if (!active && ag->tick_timer_on) {
        KillTimer(ag->hwnd, TIMER_DRAG_TICK);
        ag->tick_timer_on = false;
    }
}

static void refresh_overlay_for_drag(snap_agent *ag) {
    if (!snap_drag_overlay_visible(&ag->drag)) {
        snap_overlay_hide_all(ag->overlay);
        return;
    }
    double dwell_prog = 0.0;
    if (ag->drag.dwell_active && ag->snapshot.tray.dwell_ms > 0) {
        uint64_t elapsed = snap_monotonic_ms() - ag->drag.dwell_start_ms;
        dwell_prog = (double)elapsed / (double)ag->snapshot.tray.dwell_ms;
    }
    snap_overlay_show_tray(ag->overlay, &ag->drag.tray_geom, &ag->snapshot.layouts,
                           &ag->drag.current_hit, dwell_prog);
    snap_rect dest;
    if (snap_drag_has_target(&ag->drag, &dest)) {
        snap_overlay_show_destination(ag->overlay, dest);
    } else {
        snap_overlay_hide_destination(ag->overlay);
    }
}

/* Applies the snap a drop scheduled (normally from TIMER_APPLY_SNAP, 25 ms
 * after release so the native drag has ended). Also called early when the
 * next press arrives first, so a quick click cannot throw the snap away. */
static void apply_pending_snap(snap_agent *ag) {
    if (ag->hwnd) KillTimer(ag->hwnd, TIMER_APPLY_SNAP);
    if (!ag->has_pending_snap || !ag->pending_snap_win) {
        ag->has_pending_snap = false;
        return;
    }
    snap_rect settled;
    snap_apply_result res = snap_window_apply_frame(ag->pending_snap_win, ag->pending_snap_target, &settled);
    if (res == SNAP_APPLY_OK || res == SNAP_APPLY_CLAMPED) {
        record_undo(ag, ag->pending_snap_win, ag->pending_snap_pre_frame);
    }
    snap_window_release(ag->pending_snap_win);
    ag->pending_snap_win = NULL;
    ag->has_pending_snap = false;
    if (res == SNAP_APPLY_CLAMPED) {
        agent_show_toast(ag, wada_tr("Window could only be partly arranged (clamped by app)."));
    } else if (res == SNAP_APPLY_FAILED) {
        agent_show_toast(ag, wada_tr("Window arrangement failed and could not be fully restored."));
    }
}

static void cancel_active_drag(snap_agent *ag) {
    snap_drag_cancel(&ag->drag);
    ensure_tick_timer(ag, false);
    if (ag->hwnd) KillTimer(ag->hwnd, TIMER_APPLY_SNAP);
    if (ag->pending_snap_win) {
        snap_window_release(ag->pending_snap_win);
        ag->pending_snap_win = NULL;
    }
    ag->has_pending_snap = false;
    if (ag->overlay) snap_overlay_hide_all(ag->overlay);
    if (ag->active_window) {
        snap_window_release(ag->active_window);
        ag->active_window = NULL;
    }
    ag->last_sample_ms = 0;
}

static void sample_armed_window(snap_agent *ag, uint64_t now_ms) {
    if (ag->drag.phase != SNAP_DRAG_ARMED || !ag->active_window) return;
    if (ag->last_sample_ms != 0 && now_ms >= ag->last_sample_ms && (now_ms - ag->last_sample_ms) < 20u) {
        return;
    }
    ag->last_sample_ms = now_ms;
    snap_rect frame;
    bool ok = snap_window_read_frame(ag->active_window, &frame);
    if (snap_drag_window_sample(&ag->drag, now_ms, ag->drag.generation, snap_window_id(ag->active_window),
                                ok, frame, ag->displays, ag->display_count,
                                &ag->snapshot.layouts, &ag->snapshot.tray)) {
        if (ag->drag.phase == SNAP_DRAG_IDLE) {
            ensure_tick_timer(ag, false);
            snap_overlay_hide_all(ag->overlay);
            snap_window_release(ag->active_window);
            ag->active_window = NULL;
        } else {
            refresh_overlay_for_drag(ag);
        }
    }
}

static void agent_input_cb(snap_input_event_kind kind, snap_point pt, uint64_t ts, void *user) {
    snap_agent *ag = (snap_agent *)user;
    if (!ag || ag->snapshot.prefs.paused) return;

    if (kind == SNAP_INPUT_MOUSE_DOWN) {
        apply_pending_snap(ag);
        cancel_active_drag(ag);
        ag->display_count = snap_displays_query(ag->displays);
        snap_rect frame;
        uint32_t did = 0;
        snap_window_ref *ref = snap_window_resolve_at_point(pt, &frame, &did);
        if (!ref) return;
        ag->active_window = ref;
        const snap_display *disp = snap_display_at_point(ag->displays, ag->display_count, pt);
        if (snap_drag_mouse_down(&ag->drag, ts, pt, true, snap_window_id(ref), frame, disp ? disp->id : 0)) {
            ensure_tick_timer(ag, true);
        }
    } else if (kind == SNAP_INPUT_MOUSE_DRAGGED) {
        if (ag->drag.phase == SNAP_DRAG_ARMED) {
            snap_drag_mouse_move(&ag->drag, ts, pt, ag->displays, ag->display_count,
                                 &ag->snapshot.layouts, &ag->snapshot.tray);
            sample_armed_window(ag, ts);
        } else if (ag->drag.phase == SNAP_DRAG_CONFIRMED) {
            if (snap_drag_mouse_move(&ag->drag, ts, pt, ag->displays, ag->display_count,
                                     &ag->snapshot.layouts, &ag->snapshot.tray)) {
                refresh_overlay_for_drag(ag);
            }
        }
    } else if (kind == SNAP_INPUT_MOUSE_UP) {
        snap_rect pre_frame = ag->drag.initial_window_frame;
        snap_drag_intent intent;
        snap_drag_mouse_up(&ag->drag, ts, pt, ag->displays, ag->display_count,
                           &ag->snapshot.layouts, &ag->snapshot.tray, &intent);
        ensure_tick_timer(ag, false);
        snap_overlay_hide_all(ag->overlay);

        if (intent.should_snap && ag->active_window && snap_window_id(ag->active_window) == intent.window_id) {
            if (ag->pending_snap_win) snap_window_release(ag->pending_snap_win);
            ag->pending_snap_win = snap_window_retain(ag->active_window);
            ag->pending_snap_target = intent.target_rect;
            ag->pending_snap_pre_frame = pre_frame;
            ag->has_pending_snap = true;
            SetTimer(ag->hwnd, TIMER_APPLY_SNAP, 25, NULL);
        }
        if (ag->active_window) {
            snap_window_release(ag->active_window);
            ag->active_window = NULL;
        }
    }
}

static void agent_hotkey_cb(snap_hotkey_action action, void *user) {
    snap_agent *ag = (snap_agent *)user;
    if (!ag || ag->snapshot.prefs.paused || !ag->snapshot.prefs.hotkeys_enabled) return;
    switch (action) {
        case SNAP_HOTKEY_FILL:         snap_focused_with_zone(ag, (snap_zone){"z1", 0, 0, 12, 12}); break;
        case SNAP_HOTKEY_LEFT:         snap_focused_with_zone(ag, (snap_zone){"z1", 0, 0, 6, 12}); break;
        case SNAP_HOTKEY_RIGHT:        snap_focused_with_zone(ag, (snap_zone){"z2", 6, 0, 6, 12}); break;
        case SNAP_HOTKEY_TOP:          snap_focused_with_zone(ag, (snap_zone){"z1", 0, 0, 12, 6}); break;
        case SNAP_HOTKEY_BOTTOM:       snap_focused_with_zone(ag, (snap_zone){"z2", 0, 6, 12, 6}); break;
        case SNAP_HOTKEY_CENTER:       snap_focused_with_zone(ag, (snap_zone){"z1", 2, 1, 8, 10}); break;
        case SNAP_HOTKEY_NEXT_DISPLAY: snap_agent_move_next_display(ag); break;
        case SNAP_HOTKEY_UNDO:         snap_agent_undo_last_snap(ag); break;
    }
}

/* ---- Sync Helpers ---- */

static void sync_input(snap_agent *ag) {
    if (!ag->input) return;
    if (ag->snapshot.prefs.paused) {
        cancel_active_drag(ag);
        snap_input_stop(ag->input);
    } else if (!snap_input_is_running(ag->input)) {
        snap_input_start(ag->input);
    }
}

static void sync_hotkeys(snap_agent *ag) {
    if (!ag->hotkeys) return;
    if (ag->snapshot.prefs.paused || !ag->snapshot.prefs.hotkeys_enabled) {
        snap_hotkeys_stop(ag->hotkeys);
    } else if (!snap_hotkeys_is_running(ag->hotkeys)) {
        snap_hotkeys_start(ag->hotkeys);
    }
}

/* ---- Workspaces: Save, Restore & Auto-Launch ---- */

static int find_group_index(const snap_agent *ag, const char *group_id) {
    if (!ag || !group_id || !group_id[0]) return -1;
    for (int i = 0; i < ag->snapshot.groups.count; i++) {
        if (strcmp(ag->snapshot.groups.items[i].id, group_id) == 0) return i;
    }
    return -1;
}

static void default_workspace_name(const snap_agent *ag, char *out, size_t cap) {
    for (int n = 1; n <= 99; n++) {
        char cand[SNAP_MAX_NAME_BYTES];
        snprintf(cand, sizeof cand, "%s %d", wada_tr("Workspace"), n);
        bool used = false;
        for (int i = 0; i < ag->snapshot.groups.count; i++) {
            if (strcmp(ag->snapshot.groups.items[i].name, cand) == 0) {
                used = true;
                break;
            }
        }
        if (!used) {
            snprintf(out, cap, "%s", cand);
            return;
        }
    }
    snprintf(out, cap, "%s", wada_tr("Workspace"));
}

static const char *default_new_window_args(const char *bundle_id) {
    if (!bundle_id || !bundle_id[0]) return "";
    if (_stricmp(bundle_id, "chrome.exe") == 0 ||
        _stricmp(bundle_id, "msedge.exe") == 0 ||
        _stricmp(bundle_id, "brave.exe") == 0 ||
        _stricmp(bundle_id, "vivaldi.exe") == 0 ||
        _stricmp(bundle_id, "opera.exe") == 0 ||
        _stricmp(bundle_id, "code.exe") == 0 ||
        _stricmp(bundle_id, "cursor.exe") == 0) {
        return "--new-window";
    }
    if (_stricmp(bundle_id, "firefox.exe") == 0) {
        return "-new-window";
    }
    return "";
}

static bool known_ids_contains(const snap_restore_session *rs, uint64_t id) {
    for (int i = 0; i < rs->known_count; i++) {
        if (rs->known_ids[i] == id) return true;
    }
    return false;
}

static void known_ids_add(snap_restore_session *rs, uint64_t id) {
    if (id != 0 && rs->known_count < SNAP_INVENTORY_MAX && !known_ids_contains(rs, id)) {
        rs->known_ids[rs->known_count++] = id;
    }
}

static void format_restore_summary(const snap_restore_session *rs, char *out, size_t cap) {
    int total_ok = rs->moved_ok + rs->launched_ok;
    if (rs->launched_ok > 0 && rs->failed_count == 0 && rs->skipped_count == 0) {
        wada_trf(out, cap, "Restored \"%s\": %d windows (%d launched).",
                 rs->workspace_name, total_ok, rs->launched_ok);
    } else if (rs->failed_count == 0 && rs->skipped_count == 0) {
        wada_trf(out, cap, "Restored \"%s\": %d windows.",
                 rs->workspace_name, total_ok);
    } else {
        wada_trf(out, cap, "Restored \"%s\": %d windows (%d launched, %d unavailable).",
                 rs->workspace_name, total_ok, rs->launched_ok,
                 rs->failed_count + rs->skipped_count);
    }
}

static void release_restore_session(snap_restore_session *rs) {
    for (int i = 0; i < rs->slot_count; i++) {
        if (rs->slots[i].matched_ref) {
            snap_window_release(rs->slots[i].matched_ref);
            rs->slots[i].matched_ref = NULL;
        }
    }
    memset(rs, 0, sizeof *rs);
}

static void workspace_restore_tick(snap_agent *ag) {
    if (!ag || !ag->restore.active) return;

    uint64_t now = snap_monotonic_ms();
    ag->display_count = snap_displays_query(ag->displays);
    snap_inventory *inv = (snap_inventory *)calloc(1, sizeof *inv);
    if (!inv) return;
    snap_inventory_capture_ex(ag->snapshot.group_salt, ag->displays, ag->display_count, true, inv);

    for (int i = 0; i < ag->restore.slot_count; i++) {
        snap_launch_slot *sl = &ag->restore.slots[i];
        if (sl->state == SNAP_SLOT_SETTLING && sl->matched_ref) {
            if (now >= sl->matched_ms && (now - sl->matched_ms) >= 350u) {
                snap_rect cur;
                if (snap_window_read_frame(sl->matched_ref, &cur)) {
                    if (fabs(cur.x - sl->target_frame.x) > 12.0 ||
                        fabs(cur.y - sl->target_frame.y) > 12.0 ||
                        fabs(cur.w - sl->target_frame.w) > 12.0 ||
                        fabs(cur.h - sl->target_frame.h) > 12.0) {
                        snap_rect settled;
                        snap_window_apply_frame(sl->matched_ref, sl->target_frame, &settled);
                    }
                }
                snap_window_release(sl->matched_ref);
                sl->matched_ref = NULL;
                sl->state = SNAP_SLOT_DONE;
            }
        }
    }

    for (int i = 0; i < ag->restore.slot_count; i++) {
        snap_launch_slot *sl = &ag->restore.slots[i];
        if (sl->state != SNAP_SLOT_PENDING) continue;

        int match_j = -1;
        if (sl->launched_pid != 0) {
            for (int j = 0; j < inv->count; j++) {
                if (known_ids_contains(&ag->restore, inv->windows[j].live_id)) continue;
                if (snap_window_pid(inv->refs[j]) == sl->launched_pid) {
                    match_j = j;
                    break;
                }
            }
        }
        if (match_j < 0) {
            for (int j = 0; j < inv->count; j++) {
                if (known_ids_contains(&ag->restore, inv->windows[j].live_id)) continue;
                bool same_bid = (_stricmp(inv->windows[j].bundle_id, sl->bundle_id) == 0);
                bool same_path = (sl->app_path[0] && inv->windows[j].app_path[0] &&
                                  _stricmp(inv->windows[j].app_path, sl->app_path) == 0);
                if (same_bid || same_path) {
                    match_j = j;
                    break;
                }
            }
        }

        if (match_j >= 0) {
            known_ids_add(&ag->restore, inv->windows[match_j].live_id);
            snap_rect settled;
            snap_apply_result res = snap_window_apply_frame(inv->refs[match_j], sl->target_frame, &settled);
            if (res == SNAP_APPLY_OK || res == SNAP_APPLY_CLAMPED) {
                sl->matched_ref = snap_window_retain(inv->refs[match_j]);
                sl->matched_ms = now;
                sl->state = SNAP_SLOT_SETTLING;
                ag->restore.launched_ok++;
            } else {
                sl->state = SNAP_SLOT_FAILED;
                ag->restore.failed_count++;
            }
        }
    }

    snap_inventory_free(inv);
    free(inv);

    bool pending_left = false;
    for (int i = 0; i < ag->restore.slot_count; i++) {
        if (ag->restore.slots[i].state == SNAP_SLOT_PENDING ||
            ag->restore.slots[i].state == SNAP_SLOT_SETTLING) {
            pending_left = true;
            break;
        }
    }

    bool timed_out = (now >= ag->restore.start_ms && (now - ag->restore.start_ms) >= 12000u);
    if (!pending_left || timed_out) {
        if (timed_out) {
            for (int i = 0; i < ag->restore.slot_count; i++) {
                if (ag->restore.slots[i].state == SNAP_SLOT_PENDING) {
                    ag->restore.failed_count++;
                }
            }
        }
        char msg[256];
        format_restore_summary(&ag->restore, msg, sizeof msg);
        KillTimer(ag->hwnd, TIMER_WORKSPACE_RESTORE);
        release_restore_session(&ag->restore);
        agent_show_toast(ag, msg);
    }
}

bool snap_agent_is_restoring_workspace(const snap_agent *ag) {
    return ag && ag->restore.active;
}

void snap_agent_cancel_workspace_restore(snap_agent *ag) {
    if (!ag) return;
    if (ag->hwnd) KillTimer(ag->hwnd, TIMER_WORKSPACE_RESTORE);
    if (ag->restore.active) {
        release_restore_session(&ag->restore);
        snap_settings_reload(ag->settings);
    }
}

bool snap_agent_capture_workspace(snap_agent *ag, const char *name, char *out_id, size_t out_id_cap, wada_err *err) {
    if (!ag) return false;
    if (ag->snapshot.groups.count >= SNAP_MAX_GROUPS) {
        const char *msg = "Maximum number of workspaces reached.";
        wada_err_set(err, WADA_ERR_STATE, "%s", msg);
        agent_show_toast(ag, msg);
        return false;
    }

    ag->display_count = snap_displays_query(ag->displays);
    snap_inventory *inv = (snap_inventory *)calloc(1, sizeof *inv);
    snap_group *grp = (snap_group *)calloc(1, sizeof *grp);
    if (!inv || !grp) {
        free(inv);
        free(grp);
        return false;
    }

    snap_inventory_capture(ag->snapshot.group_salt, ag->displays, ag->display_count, inv);

    char raw_id[48];
    wada_id_make(raw_id, sizeof raw_id);
    char id[SNAP_MAX_ID_BYTES];
    snprintf(id, sizeof id, "ws.%s", raw_id);

    char wname[SNAP_MAX_NAME_BYTES];
    if (name && name[0]) {
        snprintf(wname, sizeof wname, "%s", name);
    } else {
        default_workspace_name(ag, wname, sizeof wname);
    }

    int captured = snap_group_capture(id, wname, inv->windows, inv->count,
                                      ag->displays, ag->display_count, grp, NULL);
    snap_inventory_free(inv);
    free(inv);

    if (captured <= 0) {
        free(grp);
        const char *msg = wada_tr("No open windows to save.");
        wada_err_set(err, WADA_ERR_STATE, "%s", msg);
        agent_show_toast(ag, msg);
        return false;
    }

    if (ag->storage && snap_storage_save_group(ag->storage, grp, err) != WADA_OK) {
        free(grp);
        return false;
    }

    ag->snapshot.groups.items[ag->snapshot.groups.count++] = *grp;
    if (out_id && out_id_cap > 0) snprintf(out_id, out_id_cap, "%s", grp->id);

    char msg[256];
    wada_trf(msg, sizeof msg, "Saved workspace \"%s\" (%d windows).", grp->name, grp->window_count);
    free(grp);
    agent_show_toast(ag, msg);
    return true;
}

bool snap_agent_update_workspace_from_live(snap_agent *ag, const char *group_id, wada_err *err) {
    if (!ag || !group_id) return false;
    int idx = find_group_index(ag, group_id);
    if (idx < 0) {
        wada_err_set(err, WADA_ERR_NOT_FOUND, "Workspace not found.");
        return false;
    }

    ag->display_count = snap_displays_query(ag->displays);
    snap_inventory *inv = (snap_inventory *)calloc(1, sizeof *inv);
    snap_group *grp = (snap_group *)calloc(1, sizeof *grp);
    if (!inv || !grp) {
        free(inv);
        free(grp);
        return false;
    }

    snap_inventory_capture(ag->snapshot.group_salt, ag->displays, ag->display_count, inv);
    const snap_group *old_grp = &ag->snapshot.groups.items[idx];
    int captured = snap_group_capture(old_grp->id, old_grp->name, inv->windows, inv->count,
                                      ag->displays, ag->display_count, grp, NULL);
    snap_inventory_free(inv);
    free(inv);

    if (captured <= 0) {
        free(grp);
        const char *msg = wada_tr("No open windows to save.");
        wada_err_set(err, WADA_ERR_STATE, "%s", msg);
        agent_show_toast(ag, msg);
        return false;
    }

    /* Preserve per-app launch flags/args when an entry uniquely matches the previous snapshot. */
    for (int i = 0; i < grp->window_count; i++) {
        snap_group_entry *ne = &grp->windows[i];
        int match_old = -1, matches = 0;
        for (int o = 0; o < old_grp->window_count; o++) {
            const snap_group_entry *oe = &old_grp->windows[o];
            if (_stricmp(oe->bundle_id, ne->bundle_id) == 0 &&
                _stricmp(oe->app_path, ne->app_path) == 0) {
                match_old = o;
                matches++;
            }
        }
        if (matches == 1 && match_old >= 0) {
            ne->launch_if_missing = old_grp->windows[match_old].launch_if_missing;
            snprintf(ne->launch_args, sizeof ne->launch_args, "%s", old_grp->windows[match_old].launch_args);
        }
    }

    if (ag->storage && snap_storage_save_group(ag->storage, grp, err) != WADA_OK) {
        free(grp);
        return false;
    }

    ag->snapshot.groups.items[idx] = *grp;
    char msg[256];
    wada_trf(msg, sizeof msg, "Updated workspace \"%s\" (%d windows).", grp->name, grp->window_count);
    free(grp);
    agent_show_toast(ag, msg);
    return true;
}

bool snap_agent_save_workspace(snap_agent *ag, const snap_group *group, wada_err *err) {
    if (!ag || !group || !group->id[0] || !group->name[0]) {
        wada_err_set(err, WADA_ERR_INVALID, "Invalid workspace.");
        return false;
    }
    int idx = find_group_index(ag, group->id);
    if (idx < 0 && ag->snapshot.groups.count >= SNAP_MAX_GROUPS) {
        wada_err_set(err, WADA_ERR_STATE, "Maximum number of workspaces reached.");
        return false;
    }
    if (ag->storage && snap_storage_save_group(ag->storage, group, err) != WADA_OK) {
        return false;
    }
    if (idx >= 0) {
        ag->snapshot.groups.items[idx] = *group;
    } else {
        ag->snapshot.groups.items[ag->snapshot.groups.count++] = *group;
    }
    snap_settings_reload(ag->settings);
    return true;
}

bool snap_agent_delete_workspace(snap_agent *ag, const char *group_id, wada_err *err) {
    if (!ag || !group_id) return false;
    int idx = find_group_index(ag, group_id);
    if (idx < 0) return false;

    if (ag->storage && snap_storage_delete_group(ag->storage, group_id, err) != WADA_OK) {
        return false;
    }
    for (int i = idx; i + 1 < ag->snapshot.groups.count; i++) {
        ag->snapshot.groups.items[i] = ag->snapshot.groups.items[i + 1];
    }
    ag->snapshot.groups.count--;
    memset(&ag->snapshot.groups.items[ag->snapshot.groups.count], 0, sizeof ag->snapshot.groups.items[0]);
    snap_settings_reload(ag->settings);
    return true;
}

bool snap_agent_restore_workspace(snap_agent *ag, const char *group_id) {
    if (!ag || !group_id) return false;
    int idx = find_group_index(ag, group_id);
    if (idx < 0) return false;

    snap_agent_cancel_workspace_restore(ag);

    const snap_group *grp = &ag->snapshot.groups.items[idx];
    ag->display_count = snap_displays_query(ag->displays);

    snap_inventory *inv = (snap_inventory *)calloc(1, sizeof *inv);
    snap_restore_plan *plan = (snap_restore_plan *)calloc(1, sizeof *plan);
    if (!inv || !plan) {
        free(inv);
        free(plan);
        return false;
    }

    /* Minimized windows count as open: restore un-minimizes and moves them
     * rather than launching a second copy of the app. */
    snap_inventory_capture_ex(ag->snapshot.group_salt, ag->displays, ag->display_count, true, inv);
    snap_group_plan_restore(grp, inv->windows, inv->count, ag->displays, ag->display_count, plan);

    snprintf(ag->restore.workspace_name, sizeof ag->restore.workspace_name, "%s", grp->name);
    for (int j = 0; j < inv->count; j++) {
        known_ids_add(&ag->restore, inv->windows[j].live_id);
    }

    for (int i = 0; i < plan->count; i++) {
        const snap_restore_item *it = &plan->items[i];
        if (it->kind == SNAP_RESTORE_MOVE) {
            const snap_window_ref *ref = snap_inventory_find_ref(inv, it->live_id);
            snap_rect settled;
            if (ref && snap_window_apply_frame(ref, it->target_frame, &settled) != SNAP_APPLY_FAILED) {
                ag->restore.moved_ok++;
            } else {
                ag->restore.failed_count++;
            }
        } else if (it->kind == SNAP_RESTORE_SKIPPED_MISSING ||
                   it->kind == SNAP_RESTORE_SKIPPED_AMBIGUOUS) {
            ag->restore.skipped_count++;
        }
    }

    for (int i = 0; i < plan->count; i++) {
        const snap_restore_item *it = &plan->items[i];
        if (it->kind != SNAP_RESTORE_LAUNCH) continue;
        const snap_group_entry *e = &grp->windows[it->entry_index];

        bool already_running = false;
        for (int j = 0; j < inv->count; j++) {
            if (_stricmp(inv->windows[j].bundle_id, e->bundle_id) == 0) {
                already_running = true;
                break;
            }
        }
        if (!already_running) {
            for (int k = 0; k < ag->restore.slot_count; k++) {
                if (_stricmp(ag->restore.slots[k].bundle_id, e->bundle_id) == 0) {
                    already_running = true;
                    break;
                }
            }
        }

        const char *args = e->launch_args[0] ? e->launch_args
                         : (already_running ? default_new_window_args(e->bundle_id) : "");

        uint32_t pid = 0;
        if (snap_window_launch_app(e->app_path, args, &pid) &&
            ag->restore.slot_count < SNAP_MAX_GROUP_WINDOWS) {
            snap_launch_slot *sl = &ag->restore.slots[ag->restore.slot_count++];
            memset(sl, 0, sizeof *sl);
            sl->state = SNAP_SLOT_PENDING;
            snprintf(sl->bundle_id, sizeof sl->bundle_id, "%s", e->bundle_id);
            snprintf(sl->app_path, sizeof sl->app_path, "%s", e->app_path);
            sl->target_frame = it->target_frame;
            sl->launched_pid = pid;
        } else {
            ag->restore.failed_count++;
        }
    }

    snap_inventory_free(inv);
    free(inv);
    free(plan);

    if (ag->restore.slot_count == 0) {
        char msg[256];
        format_restore_summary(&ag->restore, msg, sizeof msg);
        release_restore_session(&ag->restore);
        agent_show_toast(ag, msg);
        return true;
    }

    ag->restore.active = true;
    ag->restore.start_ms = snap_monotonic_ms();
    SetTimer(ag->hwnd, TIMER_WORKSPACE_RESTORE, 250, NULL);

    char msg[256];
    wada_trf(msg, sizeof msg, "Restoring \"%s\" (launching %d apps)…",
             ag->restore.workspace_name, ag->restore.slot_count);
    agent_show_toast(ag, msg);
    return true;
}

/* ---- Tray Context Menu ---- */

static void show_tray_menu(snap_agent *ag) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    WCHAR buf[128];

    HMENU ws_menu = CreatePopupMenu();
    if (ws_menu) {
        for (int i = 0; i < ag->snapshot.groups.count && i < SNAP_MAX_GROUPS; i++) {
            utf8_to_wide(ag->snapshot.groups.items[i].name, buf, 128);
            AppendMenuW(ws_menu, MF_STRING, (UINT_PTR)(IDM_WS_RESTORE_BASE + i), buf);
        }
        if (ag->snapshot.groups.count > 0) {
            AppendMenuW(ws_menu, MF_SEPARATOR, 0, NULL);
        }
        utf8_to_wide(wada_tr("Save Current Windows…"), buf, 128);
        AppendMenuW(ws_menu, MF_STRING, IDM_WS_SAVE, buf);

        utf8_to_wide(wada_tr("Manage Workspaces…"), buf, 128);
        AppendMenuW(ws_menu, MF_STRING, IDM_WS_MANAGE, buf);

        utf8_to_wide(wada_tr("Workspaces"), buf, 128);
        AppendMenuW(menu, MF_POPUP, (UINT_PTR)ws_menu, buf);
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    }

    utf8_to_wide(wada_tr("Undo Last Snap"), buf, 128);
    AppendMenuW(menu, MF_STRING | (ag->has_undo ? MF_ENABLED : MF_GRAYED), IDM_UNDO, buf);

    utf8_to_wide(wada_tr(ag->snapshot.prefs.paused ? "Resume Snapping" : "Pause Snapping"), buf, 128);
    AppendMenuW(menu, MF_STRING, IDM_PAUSE, buf);

    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);

    utf8_to_wide(wada_tr("Settings…"), buf, 128);
    AppendMenuW(menu, MF_STRING, IDM_SETTINGS, buf);

    utf8_to_wide(wada_tr("Quit Wada Snap"), buf, 128);
    AppendMenuW(menu, MF_STRING, IDM_QUIT, buf);

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(ag->hwnd);
    UINT cmd = (UINT)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
                                    pt.x, pt.y, 0, ag->hwnd, NULL);
    DestroyMenu(menu);
    PostMessageW(ag->hwnd, WM_NULL, 0, 0);

    if (cmd >= IDM_WS_RESTORE_BASE &&
        cmd < (UINT)(IDM_WS_RESTORE_BASE + ag->snapshot.groups.count)) {
        snap_agent_restore_workspace(ag, ag->snapshot.groups.items[cmd - IDM_WS_RESTORE_BASE].id);
        return;
    }

    switch (cmd) {
        case IDM_WS_SAVE: {
            char new_id[SNAP_MAX_ID_BYTES] = {0};
            wada_err err;
            wada_err_clear(&err);
            if (snap_agent_capture_workspace(ag, NULL, new_id, sizeof new_id, &err)) {
                snap_settings_select_workspace(ag->settings, new_id);
                snap_agent_open_settings(ag, SNAP_SETTINGS_TAB_WORKSPACES);
            }
            break;
        }
        case IDM_WS_MANAGE: snap_agent_open_settings(ag, SNAP_SETTINGS_TAB_WORKSPACES); break;
        case IDM_UNDO:      snap_agent_undo_last_snap(ag); break;
        case IDM_PAUSE:     snap_agent_set_paused(ag, !ag->snapshot.prefs.paused); break;
        case IDM_SETTINGS:  snap_agent_open_settings(ag, SNAP_SETTINGS_TAB_SNAPPING); break;
        case IDM_QUIT:      PostQuitMessage(0); break;
        default: break;
    }
}

/* ---- Agent Window Proc ---- */

static void do_export_config_interactive(snap_agent *ag);
static void do_import_config_interactive(snap_agent *ag);

static LRESULT CALLBACK agent_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    snap_agent *ag = (snap_agent *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return TRUE;
    }
    if (!ag) return DefWindowProcW(hwnd, msg, wp, lp);

    if (ag->msg_taskbar_created && msg == ag->msg_taskbar_created) {
        add_tray_icon(ag);
        return 0;
    }

    switch (msg) {
        case WM_SNAP_TRAY:
            if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) {
                show_tray_menu(ag);
            } else if (lp == WM_LBUTTONDBLCLK) {
                snap_agent_open_settings(ag, SNAP_SETTINGS_TAB_SNAPPING);
            }
            return 0;

        case WM_SNAP_INPUT:
            snap_input_dispatch(ag->input, wp, lp);
            return 0;

        case WM_SNAP_ACTIVATE:
            snap_agent_open_settings(ag, SNAP_SETTINGS_TAB_SNAPPING);
            return 0;

        case WM_SNAP_EXPORT_CFG:
            if (!ag->modal_dialog_open) {
                ag->modal_dialog_open = true;
                do_export_config_interactive(ag);
                ag->modal_dialog_open = false;
            }
            return 0;

        case WM_SNAP_IMPORT_CFG:
            if (!ag->modal_dialog_open) {
                ag->modal_dialog_open = true;
                do_import_config_interactive(ag);
                ag->modal_dialog_open = false;
            }
            return 0;

        case WM_HOTKEY:
            snap_hotkeys_dispatch(ag->hotkeys, wp);
            return 0;

        case WM_DISPLAYCHANGE:
            cancel_active_drag(ag);
            ag->display_count = snap_displays_query(ag->displays);
            return 0;

        case WM_SETTINGCHANGE: {
            bool light = win32_system_prefers_light();
            bool tb_light = win32_taskbar_prefers_light();
            if (light != ag->snapshot.prefs.light_theme) {
                ag->snapshot.prefs.light_theme = light;
                snap_overlay_set_light_theme(ag->overlay, light);
                snap_settings_reload(ag->settings);
            }
            if (tb_light != ag->taskbar_light) {
                ag->taskbar_light = tb_light;
                if (ag->icon_active) DestroyIcon(ag->icon_active);
                if (ag->icon_paused) DestroyIcon(ag->icon_paused);
                ag->icon_active = create_grid_icon(true, tb_light);
                ag->icon_paused = create_grid_icon(false, tb_light);
                update_tray_icon(ag);
            }
            return 0;
        }

        case WM_TIMER:
            if (wp == TIMER_DRAG_TICK) {
                if (ag->drag.phase == SNAP_DRAG_IDLE) {
                    ensure_tick_timer(ag, false);
                } else {
                    uint64_t now = snap_monotonic_ms();
                    if (snap_drag_tick(&ag->drag, now, ag->displays, ag->display_count,
                                       &ag->snapshot.layouts, &ag->snapshot.tray)) {
                        refresh_overlay_for_drag(ag);
                        if (ag->drag.phase == SNAP_DRAG_IDLE) ensure_tick_timer(ag, false);
                    } else if (ag->drag.dwell_active) {
                        refresh_overlay_for_drag(ag);
                    }
                }
                return 0;
            }
            if (wp == TIMER_APPLY_SNAP) {
                apply_pending_snap(ag);
                return 0;
            }
            if (wp == TIMER_WORKSPACE_RESTORE) {
                workspace_restore_tick(ag);
                return 0;
            }
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ---- Public Agent API ---- */

const snap_storage_snapshot *snap_agent_snapshot(const snap_agent *ag) {
    return ag ? &ag->snapshot : NULL;
}

const char *snap_agent_last_status(const snap_agent *ag) {
    return ag ? ag->last_status : "";
}

static snap_login_status query_login_status_registry(void) {
    HKEY key = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return SNAP_LOGIN_DISABLED;
    }
    DWORD type = 0, sz = 0;
    LONG rc = RegQueryValueExW(key, kRunValue, NULL, &type, NULL, &sz);
    RegCloseKey(key);
    return (rc == ERROR_SUCCESS && type == REG_SZ && sz > 2) ? SNAP_LOGIN_ENABLED : SNAP_LOGIN_DISABLED;
}

snap_login_status snap_agent_login_status(const snap_agent *ag) {
    return ag ? ag->login_status : SNAP_LOGIN_DISABLED;
}

void snap_agent_set_login_enabled(snap_agent *ag, bool enabled) {
    HKEY key = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
        if (enabled) {
            WCHAR exe[MAX_PATH] = {0};
            DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);
            if (n > 0 && n < MAX_PATH) {
                WCHAR quoted[MAX_PATH + 4];
                swprintf(quoted, MAX_PATH + 4, L"\"%ls\"", exe);
                RegSetValueExW(key, kRunValue, 0, REG_SZ, (const BYTE *)quoted,
                               (DWORD)((wcslen(quoted) + 1) * sizeof(WCHAR)));
            }
        } else {
            RegDeleteValueW(key, kRunValue);
        }
        RegCloseKey(key);
    }
    if (ag) {
        ag->login_status = query_login_status_registry();
        snap_settings_reload(ag->settings);
    }
}

void snap_agent_set_paused(snap_agent *ag, bool paused) {
    if (!ag) return;
    ag->snapshot.prefs.paused = paused;
    if (ag->storage) snap_storage_save_prefs(ag->storage, &ag->snapshot.prefs, NULL);
    sync_input(ag);
    sync_hotkeys(ag);
    update_tray_icon(ag);
    snap_settings_reload(ag->settings);
}

void snap_agent_set_hotkeys_enabled(snap_agent *ag, bool enabled) {
    if (!ag) return;
    ag->snapshot.prefs.hotkeys_enabled = enabled;
    if (ag->storage) snap_storage_save_prefs(ag->storage, &ag->snapshot.prefs, NULL);
    sync_hotkeys(ag);
    snap_settings_reload(ag->settings);
    if (enabled && !ag->snapshot.prefs.paused && ag->hotkeys &&
        snap_hotkeys_registered_count(ag->hotkeys) < snap_hotkeys_total_count()) {
        agent_show_toast(ag, wada_tr("Some keyboard shortcuts could not be registered (in use by another app)."));
    }
}

bool snap_agent_save_custom_layout(snap_agent *ag, const snap_layout *layout, wada_err *err) {
    if (!ag || !layout) return false;
    if (snap_layout_validate(layout, err) != WADA_OK) return false;
    int idx = snap_layout_find(&ag->snapshot.layouts, layout->id);
    if (idx >= 0 && ag->snapshot.layouts.items[idx].builtin) {
        wada_err_set(err, WADA_ERR_INVALID, "built-in layout %s is read-only", layout->id);
        return false;
    }
    if (idx < 0 && ag->snapshot.layouts.count >= SNAP_MAX_LAYOUTS) {
        wada_err_set(err, WADA_ERR_STATE, "maximum layout count (%d) reached", SNAP_MAX_LAYOUTS);
        return false;
    }
    if (ag->storage && snap_storage_save_layout(ag->storage, layout, err) != WADA_OK) return false;
    if (snap_layout_set_upsert(&ag->snapshot.layouts, layout, err) != WADA_OK) return false;
    snap_settings_reload(ag->settings);
    return true;
}

bool snap_agent_duplicate_layout(snap_agent *ag, const char *src_id, const char *new_name, wada_err *err) {
    if (!ag || !src_id || !new_name) return false;
    char new_id[SNAP_MAX_ID_BYTES];
    char raw_id[48];
    wada_id_make(raw_id, sizeof raw_id);
    snprintf(new_id, sizeof new_id, "custom.%s", raw_id);

    snap_layout_set *next_layouts = (snap_layout_set *)malloc(sizeof *next_layouts);
    if (!next_layouts) return false;
    *next_layouts = ag->snapshot.layouts;
    if (snap_layout_set_duplicate(next_layouts, src_id, new_id, new_name, err) != WADA_OK) {
        free(next_layouts);
        return false;
    }
    int idx = snap_layout_find(next_layouts, new_id);
    if (idx < 0) { free(next_layouts); return false; }

    /* Add the new layout to the tray while the tray has a visible slot for it,
     * and widen the visible count so the drag overlay actually draws it. */
    snap_tray_config next_tray = ag->snapshot.tray;
    bool update_tray = false;
    if (next_tray.stack_count < SNAP_TRAY_MAX_VISIBLE) {
        next_tray.stacks[next_tray.stack_count].count = 1;
        snprintf(next_tray.stacks[next_tray.stack_count].layout_ids[0], SNAP_MAX_ID_BYTES, "%s", new_id);
        next_tray.stack_count++;
        if (next_tray.visible_stacks < next_tray.stack_count) {
            next_tray.visible_stacks = next_tray.stack_count;
        }
        update_tray = (snap_tray_config_validate(&next_tray, next_layouts, NULL) == WADA_OK);
    }
    if (ag->storage &&
        snap_storage_save_layout_and_tray(ag->storage, &next_layouts->items[idx],
                                          update_tray ? &next_tray : NULL, err) != WADA_OK) {
        free(next_layouts);
        return false;
    }
    ag->snapshot.layouts = *next_layouts;
    if (update_tray) ag->snapshot.tray = next_tray;
    free(next_layouts);
    snap_settings_reload(ag->settings);
    return true;
}

bool snap_agent_delete_layout(snap_agent *ag, const char *layout_id, wada_err *err) {
    if (!ag || !layout_id) return false;
    snap_layout_set *next_layouts = (snap_layout_set *)malloc(sizeof *next_layouts);
    if (!next_layouts) return false;
    *next_layouts = ag->snapshot.layouts;
    snap_tray_config next_tray = ag->snapshot.tray;
    if (snap_layout_set_delete(next_layouts, &next_tray, layout_id, err) != WADA_OK) {
        free(next_layouts);
        return false;
    }
    if (ag->storage && snap_storage_delete_layout(ag->storage, layout_id, &next_tray, err) != WADA_OK) {
        free(next_layouts);
        return false;
    }
    ag->snapshot.layouts = *next_layouts;
    ag->snapshot.tray = next_tray;
    free(next_layouts);
    snap_settings_reload(ag->settings);
    return true;
}

bool snap_agent_save_tray_config(snap_agent *ag, const snap_tray_config *tray, wada_err *err) {
    if (!ag || !tray) return false;
    if (snap_tray_config_validate(tray, &ag->snapshot.layouts, err) != WADA_OK) return false;
    if (ag->storage && snap_storage_save_tray(ag->storage, tray, err) != WADA_OK) return false;
    ag->snapshot.tray = *tray;
    snap_settings_reload(ag->settings);
    return true;
}

/* Loads storage into a scratch snapshot and only replaces the live one when
 * the whole load succeeds, so a failed read never wipes in-memory state.
 * Appearance and language always come from the system, not from storage. */
static bool reload_snapshot(snap_agent *ag, wada_err *err) {
    if (!ag || !ag->storage) return false;
    snap_storage_snapshot *fresh = (snap_storage_snapshot *)calloc(1, sizeof *fresh);
    if (!fresh) {
        wada_err_set(err, WADA_ERR_NOMEM, "reload snapshot");
        return false;
    }
    bool ok = snap_storage_load_snapshot(ag->storage, fresh, err) == WADA_OK;
    if (ok) {
        fresh->prefs.light_theme = win32_system_prefers_light();
        win32_system_lang(fresh->prefs.lang, sizeof fresh->prefs.lang);
        ag->snapshot = *fresh;
    }
    free(fresh);
    return ok;
}

static void do_export_config_interactive(snap_agent *ag) {
    if (!ag || !ag->storage) return;
    HWND owner = snap_settings_hwnd(ag->settings);
    WCHAR file[MAX_PATH] = L"wada-snap-config.json";
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"JSON Files (*.json)\0*.json\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"json";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameW(&ofn)) return;

    char utf8[MAX_PATH * 3] = {0};
    WideCharToMultiByte(CP_UTF8, 0, file, -1, utf8, (int)sizeof utf8, NULL, NULL);
    wada_err err;
    wada_err_clear(&err);
    if (snap_storage_export_config(ag->storage, utf8, &err) == WADA_OK) {
        agent_show_toast(ag, wada_tr("Exported configuration."));
    } else {
        agent_show_toast(ag, wada_err_msg(&err));
    }
}

static void do_import_config_interactive(snap_agent *ag) {
    if (!ag || !ag->storage) return;
    HWND owner = snap_settings_hwnd(ag->settings);
    WCHAR file[MAX_PATH] = {0};
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"JSON Files (*.json)\0*.json\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (!GetOpenFileNameW(&ofn)) return;

    char utf8[MAX_PATH * 3] = {0};
    WideCharToMultiByte(CP_UTF8, 0, file, -1, utf8, (int)sizeof utf8, NULL, NULL);

    snap_import_preview prev;
    wada_err err;
    wada_err_clear(&err);
    if (snap_storage_preview_import(utf8, &prev, &err) != WADA_OK) {
        agent_show_toast(ag, wada_err_msg(&err));
        return;
    }

    char body[320];
    wada_trf(body, sizeof body, "Replace saved layouts and tray with %s?", prev.summary);
    WCHAR wtitle[128], wbody[320];
    utf8_to_wide(wada_tr("Import Wada Snap Configuration?"), wtitle, 128);
    utf8_to_wide(body, wbody, 320);
    if (MessageBoxW(owner, wbody, wtitle, MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return;

    if (snap_storage_import_config(ag->storage, utf8, &err) == WADA_OK) {
        /* The drag holds tray geometry built from the old layouts. */
        cancel_active_drag(ag);
        if (reload_snapshot(ag, &err)) {
            snap_overlay_set_light_theme(ag->overlay, ag->snapshot.prefs.light_theme);
            sync_input(ag);
            sync_hotkeys(ag);
            update_tray_icon(ag);
            agent_show_toast(ag, wada_tr("Imported configuration."));
        } else {
            agent_show_toast(ag, wada_err_msg(&err));
        }
    } else {
        agent_show_toast(ag, wada_err_msg(&err));
    }
}

void snap_agent_export_config_interactive(snap_agent *ag) {
    if (ag && ag->hwnd && !ag->modal_dialog_open) {
        PostMessageW(ag->hwnd, WM_SNAP_EXPORT_CFG, 0, 0);
    }
}

void snap_agent_import_config_interactive(snap_agent *ag) {
    if (ag && ag->hwnd && !ag->modal_dialog_open) {
        PostMessageW(ag->hwnd, WM_SNAP_IMPORT_CFG, 0, 0);
    }
}

void snap_agent_open_settings(snap_agent *ag, int tab_index) {
    if (!ag) return;
    ag->login_status = query_login_status_registry();
    if (ag->settings) snap_settings_show(ag->settings, tab_index);
}

void snap_agent_settings_closed(snap_agent *ag) {
    (void)ag;
}

/* ---- Main Agent Entry ---- */

int snap_agent_run(void) {
    snap_agent *ag = (snap_agent *)calloc(1, sizeof *ag);
    if (!ag) return 1;

    ag->root_scope = wada_scope_create(NULL, "wada-snap");
    snap_i18n_register(ag->root_scope);
    snap_layout_set_init_defaults(&ag->snapshot.layouts);
    snap_tray_config_init_defaults(&ag->snapshot.tray);
    ag->snapshot.prefs.hotkeys_enabled = true;
    snprintf(ag->snapshot.prefs.lang, sizeof ag->snapshot.prefs.lang, "en");

    wada_err err;
    wada_err_clear(&err);
    ag->storage = snap_storage_open(NULL, &err);
    if (!ag->storage && err.code == WADA_ERR_STATE) {
        HWND existing = FindWindowW(kAgentClass, NULL);
        if (existing) PostMessageW(existing, WM_SNAP_ACTIVATE, 0, 0);
        wada_scope_destroy(ag->root_scope);
        free(ag);
        return 0;
    }
    if (ag->storage) {
        if (!reload_snapshot(ag, &err)) {
            /* Keep the defaults above; just stay paused until storage works. */
            ag->snapshot.prefs.paused = true;
            snprintf(ag->last_status, sizeof ag->last_status, "Storage load error: %s", wada_err_msg(&err));
        }
    } else {
        ag->snapshot.prefs.paused = true;
        snprintf(ag->last_status, sizeof ag->last_status, "Storage unavailable: %s", wada_err_msg(&err));
    }

    win32_system_lang(ag->snapshot.prefs.lang, sizeof ag->snapshot.prefs.lang);
    ag->snapshot.prefs.light_theme = win32_system_prefers_light();
    ag->taskbar_light = win32_taskbar_prefers_light();
    ag->login_status = query_login_status_registry();
    wada_i18n_set_lang_code(ag->snapshot.prefs.lang);

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = agent_wnd_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = kAgentClass;
    RegisterClassExW(&wc);

    ag->msg_taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    ag->hwnd = CreateWindowExW(0, kAgentClass, L"Wada Snap", 0, 0, 0, 0, 0,
                               NULL, NULL, GetModuleHandleW(NULL), ag);
    if (!ag->hwnd) {
        if (ag->storage) snap_storage_close(ag->storage);
        wada_scope_destroy(ag->root_scope);
        free(ag);
        return 1;
    }

    snap_drag_init(&ag->drag, NULL);
    ag->display_count = snap_displays_query(ag->displays);
    ag->overlay = snap_overlay_create(ag->snapshot.prefs.light_theme);
    ag->settings = snap_settings_create(ag);

    ag->icon_active = create_grid_icon(true, ag->taskbar_light);
    ag->icon_paused = create_grid_icon(false, ag->taskbar_light);
    add_tray_icon(ag);

    ag->input = snap_input_create(ag->hwnd, WM_SNAP_INPUT, agent_input_cb, ag);
    sync_input(ag);

    ag->hotkeys = snap_hotkeys_create(ag->hwnd, agent_hotkey_cb, ag);
    sync_hotkeys(ag);

    /* Open Settings on first launch so the user immediately sees Wada Snap is running. */
    if (!ag->snapshot.prefs.onboarded) {
        ag->snapshot.prefs.onboarded = true;
        if (ag->storage) snap_storage_save_prefs(ag->storage, &ag->snapshot.prefs, NULL);
        snap_agent_open_settings(ag, SNAP_SETTINGS_TAB_SNAPPING);
    }

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    cancel_active_drag(ag);
    snap_agent_cancel_workspace_restore(ag);
    if (ag->pending_snap_win) snap_window_release(ag->pending_snap_win);
    if (ag->undo_window) snap_window_release(ag->undo_window);
    if (ag->hotkeys) snap_hotkeys_destroy(ag->hotkeys);
    if (ag->input) snap_input_destroy(ag->input);
    if (ag->settings) snap_settings_destroy(ag->settings);
    if (ag->overlay) snap_overlay_destroy(ag->overlay);
    Shell_NotifyIconW(NIM_DELETE, &ag->nid);
    if (ag->icon_active) DestroyIcon(ag->icon_active);
    if (ag->icon_paused) DestroyIcon(ag->icon_paused);
    DestroyWindow(ag->hwnd);
    if (ag->storage) snap_storage_close(ag->storage);
    wada_scope_destroy(ag->root_scope);
    free(ag);
    return 0;
}
