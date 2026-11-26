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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WM_SNAP_TRAY       (WM_APP + 1)
#define WM_SNAP_INPUT      (WM_APP + 2)
#define WM_SNAP_ACTIVATE   (WM_APP + 3)

#define TIMER_DRAG_TICK    1
#define TIMER_APPLY_SNAP   2

#define IDM_UNDO           1001
#define IDM_PAUSE          1002
#define IDM_SETTINGS       1003
#define IDM_QUIT           1004

static const WCHAR kAgentClass[] = L"WadaSnapAgentWindow";
static const WCHAR kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const WCHAR kRunValue[] = L"WadaSnap";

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

    uint64_t last_sample_ms;
    bool tick_timer_on;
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

static void win32_system_lang(char *out, size_t cap) {
    LANGID lid = GetUserDefaultUILanguage();
    if (PRIMARYLANGID(lid) == LANG_VIETNAMESE) {
        snprintf(out, cap, "vi");
    } else {
        snprintf(out, cap, "en");
    }
}

/* ---- Procedural 2x2 Grid Tray Icon (16x16 32-bit ARGB) ---- */

static HICON create_grid_icon(bool active, bool light_taskbar) {
    const int sz = 16;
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
    if (!color || !bits) return LoadIconW(NULL, IDI_APPLICATION);

    memset(bits, 0, (size_t)(sz * sz) * sizeof(uint32_t));
    uint8_t c = light_taskbar ? 30 : 240;
    uint8_t a = active ? 245 : 110;
    uint32_t fg = ((uint32_t)a << 24) | ((uint32_t)c << 16) | ((uint32_t)c << 8) | c;
    uint32_t accent = active ? 0xFF2878FAu : fg;

    /* Four 5x5 panes arranged 2x2 with a 2px gutter */
    const int boxes[4][4] = {
        { 2, 2, 7, 7 },
        { 9, 2, 14, 7 },
        { 2, 9, 7, 14 },
        { 9, 9, 14, 14 }
    };
    for (int b = 0; b < 4; b++) {
        uint32_t col = (b == 0) ? accent : fg;
        for (int y = boxes[b][1]; y < boxes[b][3]; y++) {
            for (int x = boxes[b][0]; x < boxes[b][2]; x++) {
                bits[y * sz + x] = col;
            }
        }
    }

    HBITMAP mask = CreateBitmap(sz, sz, 1, 1, NULL);
    ICONINFO ii;
    memset(&ii, 0, sizeof ii);
    ii.fIcon = TRUE;
    ii.hbmMask = mask;
    ii.hbmColor = color;
    HICON hicon = CreateIconIndirect(&ii);
    DeleteObject(color);
    DeleteObject(mask);
    return hicon ? hicon : LoadIconW(NULL, IDI_APPLICATION);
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

static void cancel_active_drag(snap_agent *ag) {
    snap_drag_cancel(&ag->drag);
    ensure_tick_timer(ag, false);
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

/* ---- Tray Context Menu ---- */

static void show_tray_menu(snap_agent *ag) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    WCHAR buf[128];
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

    switch (cmd) {
        case IDM_UNDO:     snap_agent_undo_last_snap(ag); break;
        case IDM_PAUSE:    snap_agent_set_paused(ag, !ag->snapshot.prefs.paused); break;
        case IDM_SETTINGS: snap_agent_open_settings(ag, SNAP_SETTINGS_TAB_SNAPPING); break;
        case IDM_QUIT:     PostQuitMessage(0); break;
        default: break;
    }
}

/* ---- Agent Window Proc ---- */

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

        case WM_HOTKEY:
            snap_hotkeys_dispatch(ag->hotkeys, wp);
            return 0;

        case WM_DISPLAYCHANGE:
            cancel_active_drag(ag);
            ag->display_count = snap_displays_query(ag->displays);
            return 0;

        case WM_SETTINGCHANGE: {
            bool light = win32_system_prefers_light();
            if (light != ag->snapshot.prefs.light_theme) {
                ag->snapshot.prefs.light_theme = light;
                snap_overlay_set_light_theme(ag->overlay, light);
                snap_settings_reload(ag->settings);
                if (ag->icon_active) DestroyIcon(ag->icon_active);
                if (ag->icon_paused) DestroyIcon(ag->icon_paused);
                ag->icon_active = create_grid_icon(true, light);
                ag->icon_paused = create_grid_icon(false, light);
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
                KillTimer(hwnd, TIMER_APPLY_SNAP);
                if (ag->has_pending_snap && ag->pending_snap_win) {
                    snap_rect settled;
                    snap_apply_result res = snap_window_apply_frame(ag->pending_snap_win,
                                                                    ag->pending_snap_target, &settled);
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

snap_login_status snap_agent_login_status(const snap_agent *ag) {
    (void)ag;
    HKEY key = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return SNAP_LOGIN_DISABLED;
    }
    DWORD type = 0, sz = 0;
    LONG rc = RegQueryValueExW(key, kRunValue, NULL, &type, NULL, &sz);
    RegCloseKey(key);
    return (rc == ERROR_SUCCESS && type == REG_SZ && sz > 2) ? SNAP_LOGIN_ENABLED : SNAP_LOGIN_DISABLED;
}

void snap_agent_set_login_enabled(snap_agent *ag, bool enabled) {
    HKEY key = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
        if (enabled) {
            WCHAR exe[MAX_PATH] = {0};
            DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);
            if (n > 0 && n < MAX_PATH) {
                WCHAR quoted[MAX_PATH + 4];
                _snwprintf(quoted, MAX_PATH + 4, L"\"%ls\"", exe);
                RegSetValueExW(key, kRunValue, 0, REG_SZ, (const BYTE *)quoted,
                               (DWORD)((wcslen(quoted) + 1) * sizeof(WCHAR)));
            }
        } else {
            RegDeleteValueW(key, kRunValue);
        }
        RegCloseKey(key);
    }
    if (ag) snap_settings_reload(ag->settings);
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
}

bool snap_agent_save_custom_layout(snap_agent *ag, const snap_layout *layout, wada_err *err) {
    if (!ag || !layout) return false;
    if (snap_layout_validate(layout, err) != WADA_OK) return false;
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

    snap_tray_config next_tray = ag->snapshot.tray;
    if (next_tray.stack_count < SNAP_MAX_STACKS) {
        next_tray.stacks[next_tray.stack_count].count = 1;
        snprintf(next_tray.stacks[next_tray.stack_count].layout_ids[0], SNAP_MAX_ID_BYTES, "%s", new_id);
        next_tray.stack_count++;
    }
    if (ag->storage &&
        snap_storage_save_layout_and_tray(ag->storage, &next_layouts->items[idx], &next_tray, err) != WADA_OK) {
        free(next_layouts);
        return false;
    }
    ag->snapshot.layouts = *next_layouts;
    ag->snapshot.tray = next_tray;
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

void snap_agent_export_config_interactive(snap_agent *ag) {
    if (!ag || !ag->storage) return;
    WCHAR file[MAX_PATH] = L"wada-snap-config.json";
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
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

void snap_agent_import_config_interactive(snap_agent *ag) {
    if (!ag || !ag->storage) return;
    WCHAR file[MAX_PATH] = {0};
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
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
    if (MessageBoxW(NULL, wbody, wtitle, MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return;

    if (snap_storage_import_config(ag->storage, utf8, &err) == WADA_OK) {
        snap_storage_load_snapshot(ag->storage, &ag->snapshot, NULL);
        ag->snapshot.prefs.light_theme = win32_system_prefers_light();
        win32_system_lang(ag->snapshot.prefs.lang, sizeof ag->snapshot.prefs.lang);
        agent_show_toast(ag, wada_tr("Imported configuration."));
    } else {
        agent_show_toast(ag, wada_err_msg(&err));
    }
}

void snap_agent_open_settings(snap_agent *ag, int tab_index) {
    if (ag && ag->settings) snap_settings_show(ag->settings, tab_index);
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
        if (snap_storage_load_snapshot(ag->storage, &ag->snapshot, &err) != WADA_OK) {
            ag->snapshot.prefs.paused = true;
            snprintf(ag->last_status, sizeof ag->last_status, "Storage load error: %s", wada_err_msg(&err));
        }
    } else {
        ag->snapshot.prefs.paused = true;
        snprintf(ag->last_status, sizeof ag->last_status, "Storage unavailable: %s", wada_err_msg(&err));
    }

    win32_system_lang(ag->snapshot.prefs.lang, sizeof ag->snapshot.prefs.lang);
    ag->snapshot.prefs.light_theme = win32_system_prefers_light();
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

    ag->icon_active = create_grid_icon(true, ag->snapshot.prefs.light_theme);
    ag->icon_paused = create_grid_icon(false, ag->snapshot.prefs.light_theme);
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
