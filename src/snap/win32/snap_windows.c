#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dwmapi.h>
#include <psapi.h>
#include <shellapi.h>
#include <shellscalingapi.h>

#include "snap_windows.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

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

uint32_t snap_window_pid(const snap_window_ref *ref) {
    if (!ref || !ref->hwnd || !IsWindow(ref->hwnd)) return 0;
    DWORD pid = 0;
    GetWindowThreadProcessId(ref->hwnd, &pid);
    return (uint32_t)pid;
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

/* A minimized window's visual rect is the parked caption off-screen; its
 * restored frame lives in the placement, in workspace coordinates. */
static bool read_restored_rect(HWND hwnd, RECT *out_rect) {
    WINDOWPLACEMENT wpl;
    memset(&wpl, 0, sizeof wpl);
    wpl.length = sizeof wpl;
    if (!GetWindowPlacement(hwnd, &wpl)) return false;
    RECT r = wpl.rcNormalPosition;
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (!(ex & WS_EX_TOOLWINDOW)) {
        HMONITOR hmon = MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi;
        memset(&mi, 0, sizeof mi);
        mi.cbSize = sizeof mi;
        if (hmon && GetMonitorInfoW(hmon, &mi)) {
            LONG dx = mi.rcWork.left - mi.rcMonitor.left;
            LONG dy = mi.rcWork.top - mi.rcMonitor.top;
            OffsetRect(&r, dx, dy);
        }
    }
    if (r.right <= r.left || r.bottom <= r.top) return false;
    *out_rect = r;
    return true;
}

/* Visual rect for a normal window, restored rect for a minimized one. */
static bool read_window_rect(HWND hwnd, RECT *out_rect) {
    return IsIconic(hwnd) ? read_restored_rect(hwnd, out_rect) : read_visual_rect(hwnd, out_rect);
}

static bool is_window_eligible_ex(HWND hwnd, bool allow_minimized) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    if (!IsWindowVisible(hwnd)) return false;
    if (IsIconic(hwnd) && !allow_minimized) return false;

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
    if (!read_window_rect(hwnd, &vr)) return false;
    if ((vr.right - vr.left) < 80 || (vr.bottom - vr.top) < 60) return false;

    return true;
}

static bool is_window_eligible(HWND hwnd) {
    return is_window_eligible_ex(hwnd, false);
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
    if (out_settled) *out_settled = target;

    HWND hwnd = ref->hwnd;
    if (IsIconic(hwnd) || IsZoomed(hwnd)) {
        ShowWindow(hwnd, SW_RESTORE);
    }

    /* Pass 1: compensate for invisible DWM shadow borders and move synchronously. */
    int pad_l = 0, pad_t = 0, pad_r = 0, pad_b = 0;
    compute_dwm_insets(hwnd, &pad_l, &pad_t, &pad_r, &pad_b);

    int tx = (int)llround(target.x);
    int ty = (int)llround(target.y);
    int tw = (int)llround(target.w);
    int th = (int)llround(target.h);

    int x = tx - pad_l;
    int y = ty - pad_t;
    int w = tw + pad_l + pad_r;
    int h = th + pad_t + pad_b;

    if (!SetWindowPos(hwnd, NULL, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE)) {
        return SNAP_APPLY_FAILED;
    }

    /* Pass 2: if DPI or restored-state DWM borders changed after moving, correct once. */
    int pad_l2 = 0, pad_t2 = 0, pad_r2 = 0, pad_b2 = 0;
    compute_dwm_insets(hwnd, &pad_l2, &pad_t2, &pad_r2, &pad_b2);
    RECT cur_vr;
    bool have_vr = read_visual_rect(hwnd, &cur_vr);
    bool pos_drift = have_vr &&
        (abs(cur_vr.left - tx) > 2 || abs(cur_vr.top - ty) > 2 ||
         abs((cur_vr.right - cur_vr.left) - tw) > 2 ||
         abs((cur_vr.bottom - cur_vr.top) - th) > 2);
    if (pad_l2 != pad_l || pad_t2 != pad_t || pad_r2 != pad_r || pad_b2 != pad_b || pos_drift) {
        int x2 = tx - pad_l2;
        int y2 = ty - pad_t2;
        int w2 = tw + pad_l2 + pad_r2;
        int h2 = th + pad_t2 + pad_b2;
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
    bool include_minimized;
    snap_inventory *inv;
} inv_enum_ctx;

typedef LONG (WINAPI *GetApplicationUserModelIdFn)(HANDLE, UINT32 *, PWSTR);

static bool query_process_aumid(HANDLE proc, WCHAR *out_aumid, UINT32 cap) {
    static GetApplicationUserModelIdFn pGetAumid = NULL;
    static bool resolved = false;
    if (!resolved) {
        resolved = true;
        HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
        if (k32) {
            pGetAumid = (GetApplicationUserModelIdFn)(void *)GetProcAddress(k32, "GetApplicationUserModelId");
        }
    }
    if (!pGetAumid || !proc || !out_aumid || cap == 0) return false;
    UINT32 len = cap;
    return pGetAumid(proc, &len, out_aumid) == ERROR_SUCCESS && out_aumid[0] != L'\0';
}

typedef struct uwp_child_ctx {
    DWORD host_pid;
    DWORD child_pid;
} uwp_child_ctx;

static BOOL CALLBACK enum_uwp_child_cb(HWND child, LPARAM data) {
    uwp_child_ctx *ctx = (uwp_child_ctx *)data;
    DWORD pid = 0;
    GetWindowThreadProcessId(child, &pid);
    if (pid != 0 && pid != ctx->host_pid) {
        ctx->child_pid = pid;
        return FALSE;
    }
    return TRUE;
}

static void trim_utf8(char *s) {
    if (!s || !s[0]) return;
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) {
        s[--len] = '\0';
    }
    size_t start = 0;
    while (s[start] == ' ' || s[start] == '\t') start++;
    if (start > 0) memmove(s, s + start, len - start + 1);
}

static void query_exe_friendly_name(const WCHAR *exe_path, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!exe_path || !exe_path[0]) return;

    DWORD dummy = 0;
    DWORD sz = GetFileVersionInfoSizeW(exe_path, &dummy);
    if (sz == 0) return;

    void *buf = malloc(sz);
    if (!buf) return;
    if (GetFileVersionInfoW(exe_path, 0, sz, buf)) {
        struct lang_cp { WORD lang; WORD cp; } *trans = NULL;
        UINT trans_len = 0;
        WORD langs[4][2] = { { 0x0409, 0x04B0 }, { 0x0409, 0x04E4 }, { 0x0000, 0x04B0 }, { 0, 0 } };
        int tries = 3;
        if (VerQueryValueW(buf, L"\\VarFileInfo\\Translation", (LPVOID *)&trans, &trans_len) &&
            trans && trans_len >= sizeof(*trans)) {
            langs[3][0] = langs[2][0]; langs[3][1] = langs[2][1];
            langs[2][0] = langs[1][0]; langs[2][1] = langs[1][1];
            langs[1][0] = langs[0][0]; langs[1][1] = langs[0][1];
            langs[0][0] = trans[0].lang;
            langs[0][1] = trans[0].cp;
            tries = 4;
        }

        static const WCHAR *const k_keys[2] = { L"FileDescription", L"ProductName" };
        for (int k = 0; k < 2 && !out[0]; k++) {
            for (int t = 0; t < tries && !out[0]; t++) {
                WCHAR sub[96];
                swprintf(sub, 96, L"\\StringFileInfo\\%04x%04x\\%ls",
                         langs[t][0], langs[t][1], k_keys[k]);
                LPWSTR val = NULL;
                UINT vlen = 0;
                if (VerQueryValueW(buf, sub, (LPVOID *)&val, &vlen) && val && vlen > 0 && val[0]) {
                    WideCharToMultiByte(CP_UTF8, 0, val, -1, out, (int)cap, NULL, NULL);
                    trim_utf8(out);
                }
            }
        }
    }
    free(buf);
}

static void strip_exe_suffix(char *s) {
    size_t len = strlen(s);
    if (len > 4 && _stricmp(s + len - 4, ".exe") == 0) {
        s[len - 4] = '\0';
    }
}

static void query_window_app_info(HWND hwnd,
                                  char *bundle_id, size_t bid_cap,
                                  char *app_path, size_t path_cap,
                                  char *app_name, size_t name_cap) {
    if (bundle_id && bid_cap) bundle_id[0] = '\0';
    if (app_path && path_cap) app_path[0] = '\0';
    if (app_name && name_cap) app_name[0] = '\0';

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) return;

    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return;

    WCHAR path_w[MAX_PATH * 2] = {0};
    DWORD len = (DWORD)(sizeof(path_w) / sizeof(path_w[0]));
    if (!QueryFullProcessImageNameW(proc, 0, path_w, &len)) {
        CloseHandle(proc);
        return;
    }

    const WCHAR *base = wcsrchr(path_w, L'\\');
    const WCHAR *exe_name = base ? base + 1 : path_w;

    if (_wcsicmp(exe_name, L"ApplicationFrameHost.exe") == 0) {
        uwp_child_ctx uctx = { pid, 0 };
        EnumChildWindows(hwnd, enum_uwp_child_cb, (LPARAM)&uctx);
        if (uctx.child_pid != 0) {
            HANDLE cproc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, uctx.child_pid);
            if (cproc) {
                WCHAR aumid[256] = {0};
                WCHAR cpath[MAX_PATH * 2] = {0};
                DWORD clen = (DWORD)(sizeof(cpath) / sizeof(cpath[0]));
                bool has_cpath = QueryFullProcessImageNameW(cproc, 0, cpath, &clen) != 0;

                if (query_process_aumid(cproc, aumid, 256)) {
                    if (bundle_id && bid_cap) {
                        WideCharToMultiByte(CP_UTF8, 0, aumid, -1, bundle_id, (int)bid_cap, NULL, NULL);
                    }
                    if (app_path && path_cap) {
                        WCHAR shell_uri[300];
                        swprintf(shell_uri, 300, L"shell:AppsFolder\\%ls", aumid);
                        WideCharToMultiByte(CP_UTF8, 0, shell_uri, -1, app_path, (int)path_cap, NULL, NULL);
                    }
                    if (has_cpath && app_name && name_cap) {
                        query_exe_friendly_name(cpath, app_name, name_cap);
                    }
                    if (app_name && name_cap && !app_name[0]) {
                        WCHAR title_w[128] = {0};
                        if (GetWindowTextW(hwnd, title_w, 128) > 0) {
                            WideCharToMultiByte(CP_UTF8, 0, title_w, -1, app_name, (int)name_cap, NULL, NULL);
                            trim_utf8(app_name);
                        }
                    }
                    CloseHandle(cproc);
                    CloseHandle(proc);
                    return;
                }
                if (has_cpath) {
                    wcscpy_s(path_w, sizeof(path_w) / sizeof(path_w[0]), cpath);
                    base = wcsrchr(path_w, L'\\');
                    exe_name = base ? base + 1 : path_w;
                }
                CloseHandle(cproc);
            }
        }
        /* Suspended/empty ApplicationFrameHost: leave app_path empty so restore won't launch the host exe. */
        if (bundle_id && bid_cap) {
            WideCharToMultiByte(CP_UTF8, 0, exe_name, -1, bundle_id, (int)bid_cap, NULL, NULL);
        }
        if (app_name && name_cap) {
            WCHAR title_w[128] = {0};
            if (GetWindowTextW(hwnd, title_w, 128) > 0) {
                WideCharToMultiByte(CP_UTF8, 0, title_w, -1, app_name, (int)name_cap, NULL, NULL);
                trim_utf8(app_name);
            }
            if (!app_name[0] && bundle_id && bundle_id[0]) {
                snprintf(app_name, name_cap, "%s", bundle_id);
                strip_exe_suffix(app_name);
            }
        }
        CloseHandle(proc);
        return;
    }

    if (bundle_id && bid_cap) {
        WideCharToMultiByte(CP_UTF8, 0, exe_name, -1, bundle_id, (int)bid_cap, NULL, NULL);
    }
    if (app_path && path_cap) {
        WideCharToMultiByte(CP_UTF8, 0, path_w, -1, app_path, (int)path_cap, NULL, NULL);
    }
    if (app_name && name_cap) {
        query_exe_friendly_name(path_w, app_name, name_cap);
        if (!app_name[0] && bundle_id && bundle_id[0]) {
            snprintf(app_name, name_cap, "%s", bundle_id);
            strip_exe_suffix(app_name);
        }
    }
    CloseHandle(proc);
}

static bool starts_with_ci(const char *s, const char *prefix) {
    size_t n = strlen(prefix);
    return _strnicmp(s, prefix, n) == 0;
}

bool snap_window_launch_app(const char *app_path, const char *launch_args, uint32_t *out_pid) {
    if (out_pid) *out_pid = 0;
    if (!app_path || !app_path[0]) return false;

    WCHAR wpath[1024] = {0};
    if (MultiByteToWideChar(CP_UTF8, 0, app_path, -1, wpath, 1024) <= 0) return false;

    WCHAR wargs[512] = {0};
    if (launch_args && launch_args[0]) {
        MultiByteToWideChar(CP_UTF8, 0, launch_args, -1, wargs, 512);
    }

    bool is_uri = starts_with_ci(app_path, "shell:") ||
                  starts_with_ci(app_path, "http://") ||
                  starts_with_ci(app_path, "https://") ||
                  starts_with_ci(app_path, "ms-");

    WCHAR wdir[1024] = {0};
    if (!is_uri) {
        DWORD attrs = GetFileAttributesW(wpath);
        if (attrs == INVALID_FILE_ATTRIBUTES) return false;
        wcscpy_s(wdir, 1024, wpath);
        WCHAR *sep = wcsrchr(wdir, L'\\');
        if (!sep) sep = wcsrchr(wdir, L'/');
        if (sep) *sep = L'\0';
        else wdir[0] = L'\0';
    }

    SHELLEXECUTEINFOW sei;
    memset(&sei, 0, sizeof sei);
    sei.cbSize = sizeof sei;
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    sei.lpVerb = L"open";
    sei.lpFile = wpath;
    sei.lpParameters = wargs[0] ? wargs : NULL;
    sei.lpDirectory = wdir[0] ? wdir : NULL;
    sei.nShow = SW_SHOWNORMAL;

    if (!ShellExecuteExW(&sei)) return false;
    if (sei.hProcess) {
        if (out_pid) *out_pid = (uint32_t)GetProcessId(sei.hProcess);
        CloseHandle(sei.hProcess);
    }
    return true;
}

static BOOL CALLBACK enum_inv_cb(HWND hwnd, LPARAM data) {
    inv_enum_ctx *ctx = (inv_enum_ctx *)data;
    if (!ctx || ctx->inv->count >= SNAP_INVENTORY_MAX) return FALSE;
    if (!is_window_eligible_ex(hwnd, ctx->include_minimized)) return TRUE;

    RECT vr;
    if (!read_window_rect(hwnd, &vr)) return TRUE;
    snap_rect frame = rect_to_snap(vr);

    int idx = ctx->inv->count;
    snap_live_window *lw = &ctx->inv->windows[idx];
    memset(lw, 0, sizeof *lw);

    snap_window_ref *ref = window_ref_create(hwnd);
    if (!ref) return TRUE;

    lw->live_id = ref->id;
    query_window_app_info(hwnd, lw->bundle_id, sizeof lw->bundle_id,
                          lw->app_path, sizeof lw->app_path,
                          lw->app_name, sizeof lw->app_name);
    if (!lw->bundle_id[0]) snprintf(lw->bundle_id, sizeof lw->bundle_id, "win32.app");
    if (!lw->app_name[0]) {
        snprintf(lw->app_name, sizeof lw->app_name, "%s", lw->bundle_id);
        strip_exe_suffix(lw->app_name);
    }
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

void snap_inventory_capture_ex(const char *salt_hex,
                               const snap_display *displays,
                               int display_count,
                               bool include_minimized,
                               snap_inventory *out_inv) {
    if (!out_inv) return;
    memset(out_inv, 0, sizeof *out_inv);
    inv_enum_ctx ctx = { salt_hex, displays, display_count, include_minimized, out_inv };
    EnumWindows(enum_inv_cb, (LPARAM)&ctx);
}

void snap_inventory_capture(const char *salt_hex,
                            const snap_display *displays,
                            int display_count,
                            snap_inventory *out_inv) {
    snap_inventory_capture_ex(salt_hex, displays, display_count, false, out_inv);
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
