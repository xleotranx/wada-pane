#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dwmapi.h>
#include <psapi.h>
#include <shellscalingapi.h>

#include "snap_windows.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct snap_window_ref {
    HWND hwnd;
    uint64_t id;
    volatile LONG refcount;
};

/* ---- Display Enumeration ---- */

typedef struct disp_enum_ctx {
    snap_display *out;
    int count;
} disp_enum_ctx;

typedef HRESULT (WINAPI *GetDpiForMonitorFn)(HMONITOR, MONITOR_DPI_TYPE, UINT *, UINT *);

static double query_monitor_scale(HMONITOR hmon) {
    static GetDpiForMonitorFn pGetDpiForMonitor = NULL;
    static bool resolved = false;
    if (!resolved) {
        resolved = true;
        HMODULE shcore = LoadLibraryW(L"shcore.dll");
        if (shcore) {
            pGetDpiForMonitor = (GetDpiForMonitorFn)(void *)GetProcAddress(shcore, "GetDpiForMonitor");
        }
    }
    if (pGetDpiForMonitor) {
        UINT dx = 96, dy = 96;
        if (SUCCEEDED(pGetDpiForMonitor(hmon, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx > 0) {
            return (double)dx / 96.0;
        }
    }
    HDC hdc = GetDC(NULL);
    int dpi = hdc ? GetDeviceCaps(hdc, LOGPIXELSX) : 96;
    if (hdc) ReleaseDC(NULL, hdc);
    return dpi > 0 ? (double)dpi / 96.0 : 1.0;
}

static uint32_t hash_device_name(const WCHAR *name) {
    uint32_t h = 2166136261u;
    if (!name) return 1u;
    for (const WCHAR *p = name; *p; p++) {
        h ^= (uint32_t)(*p);
        h *= 16777619u;
    }
    return h ? h : 1u;
}

static BOOL CALLBACK enum_monitor_cb(HMONITOR hmon, HDC hdc, LPRECT lprc, LPARAM data) {
    (void)hdc;
    (void)lprc;
    disp_enum_ctx *ctx = (disp_enum_ctx *)data;
    if (!ctx || ctx->count >= SNAP_MAX_DISPLAYS) return FALSE;

    MONITORINFOEXW mi;
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    if (!GetMonitorInfoW(hmon, (MONITORINFO *)&mi)) return TRUE;

    snap_display *d = &ctx->out[ctx->count++];
    memset(d, 0, sizeof *d);
    d->id = hash_device_name(mi.szDevice);
    d->full_frame.x = (double)mi.rcMonitor.left;
    d->full_frame.y = (double)mi.rcMonitor.top;
    d->full_frame.w = (double)(mi.rcMonitor.right - mi.rcMonitor.left);
    d->full_frame.h = (double)(mi.rcMonitor.bottom - mi.rcMonitor.top);
    d->visible_frame.x = (double)mi.rcWork.left;
    d->visible_frame.y = (double)mi.rcWork.top;
    d->visible_frame.w = (double)(mi.rcWork.right - mi.rcWork.left);
    d->visible_frame.h = (double)(mi.rcWork.bottom - mi.rcWork.top);
    d->scale = query_monitor_scale(hmon);
    d->is_primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;

    char dev[64] = {0};
    WideCharToMultiByte(CP_UTF8, 0, mi.szDevice, -1, dev, (int)sizeof dev, NULL, NULL);
    snprintf(d->descriptor, sizeof d->descriptor, "%s:%dx%d",
             dev[0] ? dev : "monitor", (int)d->full_frame.w, (int)d->full_frame.h);
    return TRUE;
}

int snap_displays_query(snap_display out[SNAP_MAX_DISPLAYS]) {
    if (!out) return 0;
    disp_enum_ctx ctx = { out, 0 };
    EnumDisplayMonitors(NULL, NULL, enum_monitor_cb, (LPARAM)&ctx);
    return ctx.count;
}

/* ---- Window Reference Lifetime ---- */

static snap_window_ref *window_ref_create(HWND hwnd) {
    if (!hwnd) return NULL;
    snap_window_ref *r = (snap_window_ref *)calloc(1, sizeof *r);
    if (!r) return NULL;
    r->hwnd = hwnd;
    r->id = (uint64_t)(uintptr_t)hwnd;
    r->refcount = 1;
    return r;
}

snap_window_ref *snap_window_retain(const snap_window_ref *ref) {
    if (!ref) return NULL;
    snap_window_ref *m = (snap_window_ref *)ref;
    InterlockedIncrement(&m->refcount);
    return m;
}

void snap_window_release(snap_window_ref *ref) {
    if (!ref) return;
    if (InterlockedDecrement(&ref->refcount) == 0) {
        free(ref);
    }
}

uint64_t snap_window_id(const snap_window_ref *ref) {
    return ref ? ref->id : 0;
}

HWND snap_window_hwnd(const snap_window_ref *ref) {
    return ref ? ref->hwnd : NULL;
}

/* ---- Window Eligibility & Frame Geometry ---- */

static bool is_shell_class(HWND hwnd) {
    WCHAR cls[128] = {0};
    if (GetClassNameW(hwnd, cls, 128) <= 0) return false;
    if (wcscmp(cls, L"Progman") == 0 ||
        wcscmp(cls, L"WorkerW") == 0 ||
        wcscmp(cls, L"Shell_TrayWnd") == 0 ||
        wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
        wcscmp(cls, L"Windows.UI.Core.CoreWindow") == 0 ||
        wcscmp(cls, L"ApplicationFrameInputSinkWindow") == 0) {
        return true;
    }
    return false;
}

static bool is_window_cloaked(HWND hwnd) {
    DWORD cloaked = 0;
    HRESULT hr = DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
    return SUCCEEDED(hr) && cloaked != 0;
}

static bool read_visual_rect(HWND hwnd, RECT *out_rect) {
    if (!hwnd || !out_rect) return false;
    RECT r;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r))) {
        if (r.right > r.left && r.bottom > r.top) {
            *out_rect = r;
            return true;
        }
    }
    if (GetWindowRect(hwnd, &r) && r.right > r.left && r.bottom > r.top) {
        *out_rect = r;
        return true;
    }
    return false;
}

static bool is_window_eligible(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return false;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0 || pid == GetCurrentProcessId()) return false;

    if (GetAncestor(hwnd, GA_ROOT) != hwnd) return false;
    if (GetWindow(hwnd, GW_OWNER) != NULL) return false;

    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (ex & WS_EX_TOOLWINDOW) return false;
    if (ex & WS_EX_NOACTIVATE) return false;

    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if (style & WS_CHILD) return false;
    if (!(style & (WS_THICKFRAME | WS_CAPTION | WS_OVERLAPPEDWINDOW))) return false;

    if (is_shell_class(hwnd)) return false;
    if (is_window_cloaked(hwnd)) return false;

    RECT vr;
    if (!read_visual_rect(hwnd, &vr)) return false;
    if ((vr.right - vr.left) < 80 || (vr.bottom - vr.top) < 60) return false;

    return true;
}

static snap_rect rect_to_snap(RECT r) {
    snap_rect sr;
    sr.x = (double)r.left;
    sr.y = (double)r.top;
    sr.w = (double)(r.right - r.left);
    sr.h = (double)(r.bottom - r.top);
    return sr;
}

static uint32_t display_id_for_hwnd(HWND hwnd) {
    HMONITOR hmon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFOEXW mi;
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    if (hmon && GetMonitorInfoW(hmon, (MONITORINFO *)&mi)) {
        return hash_device_name(mi.szDevice);
    }
    return 0;
}

snap_window_ref *snap_window_resolve_at_point(snap_point pt, snap_rect *out_frame, uint32_t *out_display_id) {
    POINT wp = { (LONG)llround(pt.x), (LONG)llround(pt.y) };
    HWND h = WindowFromPoint(wp);
    if (!h) return NULL;
    HWND root = GetAncestor(h, GA_ROOT);
    if (!root) root = h;
    if (!is_window_eligible(root)) return NULL;

    RECT vr;
    if (!read_visual_rect(root, &vr)) return NULL;
    if (out_frame) *out_frame = rect_to_snap(vr);
    if (out_display_id) *out_display_id = display_id_for_hwnd(root);
    return window_ref_create(root);
}

snap_window_ref *snap_window_resolve_focused(snap_rect *out_frame, uint32_t *out_display_id) {
    HWND fg = GetForegroundWindow();
    if (!fg) return NULL;
    HWND root = GetAncestor(fg, GA_ROOT);
    if (!root) root = fg;
    if (!is_window_eligible(root)) return NULL;

    RECT vr;
    if (!read_visual_rect(root, &vr)) return NULL;
    if (out_frame) *out_frame = rect_to_snap(vr);
    if (out_display_id) *out_display_id = display_id_for_hwnd(root);
    return window_ref_create(root);
}

bool snap_window_read_frame(const snap_window_ref *ref, snap_rect *out_frame) {
    if (!ref || !ref->hwnd || !IsWindow(ref->hwnd) || !IsWindowVisible(ref->hwnd)) return false;
    RECT vr;
    if (!read_visual_rect(ref->hwnd, &vr)) return false;
    if (out_frame) *out_frame = rect_to_snap(vr);
    return true;
}

static void compute_dwm_insets(HWND hwnd, int *pad_l, int *pad_t, int *pad_r, int *pad_b) {
    *pad_l = *pad_t = *pad_r = *pad_b = 0;
    RECT win_r, ext_r;
    if (GetWindowRect(hwnd, &win_r) &&
        SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &ext_r, sizeof ext_r))) {
        int l = ext_r.left - win_r.left;
        int t = ext_r.top - win_r.top;
        int r = win_r.right - ext_r.right;
        int b = win_r.bottom - ext_r.bottom;
        if (l >= 0 && l <= 32) *pad_l = l;
        if (t >= 0 && t <= 32) *pad_t = t;
        if (r >= 0 && r <= 32) *pad_r = r;
        if (b >= 0 && b <= 32) *pad_b = b;
    }
}

snap_apply_result snap_window_apply_frame(const snap_window_ref *ref, snap_rect target, snap_rect *out_settled) {
    if (!ref || !ref->hwnd || !IsWindow(ref->hwnd)) return SNAP_APPLY_FAILED;
    if (target.w < 40.0 || target.h < 40.0) return SNAP_APPLY_FAILED;

    HWND hwnd = ref->hwnd;
    if (IsIconic(hwnd) || IsZoomed(hwnd)) {
        ShowWindow(hwnd, SW_RESTORE);
    }

    /* Pass 1: compensate for invisible DWM shadow borders and move synchronously. */
    int pad_l = 0, pad_t = 0, pad_r = 0, pad_b = 0;
    compute_dwm_insets(hwnd, &pad_l, &pad_t, &pad_r, &pad_b);

    int x = (int)llround(target.x) - pad_l;
    int y = (int)llround(target.y) - pad_t;
    int w = (int)llround(target.w) + pad_l + pad_r;
    int h = (int)llround(target.h) + pad_t + pad_b;

    if (!SetWindowPos(hwnd, NULL, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE)) {
        return SNAP_APPLY_FAILED;
    }

    /* Pass 2: if DPI or restored-state DWM borders changed after moving, correct once. */
    int pad_l2 = 0, pad_t2 = 0, pad_r2 = 0, pad_b2 = 0;
    compute_dwm_insets(hwnd, &pad_l2, &pad_t2, &pad_r2, &pad_b2);
    if (pad_l2 != pad_l || pad_t2 != pad_t || pad_r2 != pad_r || pad_b2 != pad_b) {
        int x2 = (int)llround(target.x) - pad_l2;
        int y2 = (int)llround(target.y) - pad_t2;
        int w2 = (int)llround(target.w) + pad_l2 + pad_r2;
        int h2 = (int)llround(target.h) + pad_t2 + pad_b2;
        SetWindowPos(hwnd, NULL, x2, y2, w2, h2, SWP_NOZORDER | SWP_NOACTIVATE);
    }

    RECT settled_r;
    if (!read_visual_rect(hwnd, &settled_r)) return SNAP_APPLY_OK;
    snap_rect settled = rect_to_snap(settled_r);
    if (out_settled) *out_settled = settled;

    const double tol = 10.0;
    if (fabs(settled.x - target.x) > tol || fabs(settled.y - target.y) > tol ||
        fabs(settled.w - target.w) > tol || fabs(settled.h - target.h) > tol) {
        return SNAP_APPLY_CLAMPED;
    }
    return SNAP_APPLY_OK;
}

/* ---- Live Window Inventory ---- */

typedef struct inv_enum_ctx {
    const char *salt_hex;
    const snap_display *displays;
    int display_count;
    snap_inventory *inv;
} inv_enum_ctx;

static void query_process_name(HWND hwnd, char *out, size_t cap) {
    out[0] = '\0';
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) return;
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return;
    WCHAR path[MAX_PATH] = {0};
    DWORD len = MAX_PATH;
    if (QueryFullProcessImageNameW(proc, 0, path, &len)) {
        const WCHAR *base = wcsrchr(path, L'\\');
        const WCHAR *name = base ? base + 1 : path;
        WideCharToMultiByte(CP_UTF8, 0, name, -1, out, (int)cap, NULL, NULL);
    }
    CloseHandle(proc);
}

static BOOL CALLBACK enum_inv_cb(HWND hwnd, LPARAM data) {
    inv_enum_ctx *ctx = (inv_enum_ctx *)data;
    if (!ctx || ctx->inv->count >= SNAP_MAX_GROUP_WINDOWS) return FALSE;
    if (!is_window_eligible(hwnd)) return TRUE;

    RECT vr;
    if (!read_visual_rect(hwnd, &vr)) return TRUE;
    snap_rect frame = rect_to_snap(vr);

    int idx = ctx->inv->count;
    snap_live_window *lw = &ctx->inv->windows[idx];
    memset(lw, 0, sizeof *lw);

    snap_window_ref *ref = window_ref_create(hwnd);
    if (!ref) return TRUE;

    lw->live_id = ref->id;
    query_process_name(hwnd, lw->bundle_id, sizeof lw->bundle_id);
    if (!lw->bundle_id[0]) snprintf(lw->bundle_id, sizeof lw->bundle_id, "win32.app");
    snprintf(lw->role, sizeof lw->role, "Win32Window");

    WCHAR title_w[256] = {0};
    GetWindowTextW(hwnd, title_w, 256);
    char title_utf8[512] = {0};
    WideCharToMultiByte(CP_UTF8, 0, title_w, -1, title_utf8, (int)sizeof title_utf8, NULL, NULL);
    snap_title_digest(ctx->salt_hex ? ctx->salt_hex : "", title_utf8, lw->title_hash);

    lw->frame = frame;
    snap_point center = { frame.x + frame.w * 0.5, frame.y + frame.h * 0.5 };
    const snap_display *d = snap_display_at_point(ctx->displays, ctx->display_count, center);
    lw->display_id = d ? d->id : display_id_for_hwnd(hwnd);
    lw->eligible = true;

    ctx->inv->refs[idx] = ref;
    ctx->inv->count++;
    return TRUE;
}

void snap_inventory_capture(const char *salt_hex,
                            const snap_display *displays,
                            int display_count,
                            snap_inventory *out_inv) {
    if (!out_inv) return;
    memset(out_inv, 0, sizeof *out_inv);
    inv_enum_ctx ctx = { salt_hex, displays, display_count, out_inv };
    EnumWindows(enum_inv_cb, (LPARAM)&ctx);
}

void snap_inventory_free(snap_inventory *inv) {
    if (!inv) return;
    for (int i = 0; i < inv->count; i++) {
        if (inv->refs[i]) {
            snap_window_release(inv->refs[i]);
            inv->refs[i] = NULL;
        }
    }
    inv->count = 0;
}

const snap_window_ref *snap_inventory_find_ref(const snap_inventory *inv, uint64_t live_id) {
    if (!inv) return NULL;
    for (int i = 0; i < inv->count; i++) {
        if (inv->windows[i].live_id == live_id) return inv->refs[i];
    }
    return NULL;
}
