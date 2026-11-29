#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>

#include "snap_cui_window.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

#define SNAP_CUI_ANIM_TIMER 201

struct snap_cui_window {
    HWND hwnd;
    cui_ctx *ui;
    cui_sw_renderer *sw;
    snap_cui_compose_fn compose;
    snap_cui_close_fn on_close;
    void *user;

    bool light_theme;
    int min_w;
    int min_h;
    float scale;

    HDC mem_dc;
    HBITMAP dib;
    HBITMAP old_bmp;
    uint8_t *pixels;
    int px_w;
    int px_h;

    uint64_t last_frame_ms;
    bool tracking_mouse;
    bool anim_timer_on;
    WCHAR high_surrogate;
};

static const WCHAR kCuiWndClass[] = L"WadaSnapCuiWindow";
static bool g_cui_class_reg = false;
static LPCWSTR g_cursor_override = NULL;

void snap_cui_set_cursor_override(LPCWSTR cursor_id) {
    g_cursor_override = cursor_id;
}

static float query_window_scale(HWND hwnd) {
    typedef UINT (WINAPI *GetDpiForWindowFn)(HWND);
    static GetDpiForWindowFn pGetDpiForWindow = NULL;
    static bool resolved = false;
    if (!resolved) {
        resolved = true;
        HMODULE u32 = GetModuleHandleW(L"user32.dll");
        if (u32) pGetDpiForWindow = (GetDpiForWindowFn)(void *)GetProcAddress(u32, "GetDpiForWindow");
    }
    if (pGetDpiForWindow && hwnd) {
        UINT dpi = pGetDpiForWindow(hwnd);
        if (dpi > 0) return (float)dpi / 96.0f;
    }
    return 1.0f;
}

static void adjust_rect_for_dpi(RECT *r, DWORD style, DWORD ex, UINT dpi) {
    typedef BOOL (WINAPI *AdjustWindowRectExForDpiFn)(LPRECT, DWORD, BOOL, DWORD, UINT);
    static AdjustWindowRectExForDpiFn pAdjustForDpi = NULL;
    static bool resolved = false;
    if (!resolved) {
        resolved = true;
        HMODULE u32 = GetModuleHandleW(L"user32.dll");
        if (u32) {
            pAdjustForDpi = (AdjustWindowRectExForDpiFn)(void *)GetProcAddress(u32, "AdjustWindowRectExForDpi");
        }
    }
    if (pAdjustForDpi && dpi > 0 && pAdjustForDpi(r, style, FALSE, ex, dpi)) {
        return;
    }
    AdjustWindowRectEx(r, style, FALSE, ex);
}

static void apply_dwm_theme(HWND hwnd, bool light) {
    if (!hwnd) return;
    BOOL dark = light ? FALSE : TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof dark);
}

static void free_dib(snap_cui_window *w) {
    if (w->mem_dc) {
        if (w->old_bmp) SelectObject(w->mem_dc, w->old_bmp);
        DeleteDC(w->mem_dc);
        w->mem_dc = NULL;
    }
    if (w->dib) {
        DeleteObject(w->dib);
        w->dib = NULL;
    }
    w->old_bmp = NULL;
    w->pixels = NULL;
    w->px_w = 0;
    w->px_h = 0;
}

static bool ensure_dib(snap_cui_window *w, int pw, int ph) {
    if (pw < 1) pw = 1;
    if (ph < 1) ph = 1;
    if (w->px_w == pw && w->px_h == ph && w->pixels) return true;
    free_dib(w);

    HDC hdc = GetDC(w->hwnd);
    w->mem_dc = CreateCompatibleDC(hdc);
    ReleaseDC(w->hwnd, hdc);
    if (!w->mem_dc) return false;

    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof bmi);
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = pw;
    bmi.bmiHeader.biHeight = -ph;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void *bits = NULL;
    w->dib = CreateDIBSection(w->mem_dc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!w->dib || !bits) {
        free_dib(w);
        return false;
    }
    w->old_bmp = (HBITMAP)SelectObject(w->mem_dc, w->dib);
    w->pixels = (uint8_t *)bits;
    w->px_w = pw;
    w->px_h = ph;
    return true;
}

static int current_mods(void) {
    int m = 0;
    if (GetKeyState(VK_SHIFT) & 0x8000) m |= CUI_MOD_SHIFT;
    if (GetKeyState(VK_CONTROL) & 0x8000) m |= CUI_MOD_CTRL;
    if (GetKeyState(VK_MENU) & 0x8000) m |= CUI_MOD_ALT;
    if ((GetKeyState(VK_LWIN) & 0x8000) || (GetKeyState(VK_RWIN) & 0x8000)) m |= CUI_MOD_SUPER;
    return m;
}

static cui_key translate_vk(WPARAM vk) {
    if (vk >= 'A' && vk <= 'Z') return (cui_key)(CUI_KEY_A + (vk - 'A'));
    if (vk >= '0' && vk <= '9') return (cui_key)(CUI_KEY_0 + (vk - '0'));
    if (vk >= VK_F1 && vk <= VK_F12) return (cui_key)(CUI_KEY_F1 + (vk - VK_F1));
    switch (vk) {
        case VK_TAB:    return CUI_KEY_TAB;
        case VK_RETURN: return CUI_KEY_ENTER;
        case VK_ESCAPE: return CUI_KEY_ESCAPE;
        case VK_BACK:   return CUI_KEY_BACKSPACE;
        case VK_DELETE: return CUI_KEY_DELETE;
        case VK_SPACE:  return CUI_KEY_SPACE;
        case VK_LEFT:   return CUI_KEY_LEFT;
        case VK_RIGHT:  return CUI_KEY_RIGHT;
        case VK_UP:     return CUI_KEY_UP;
        case VK_DOWN:   return CUI_KEY_DOWN;
        case VK_HOME:   return CUI_KEY_HOME;
        case VK_END:    return CUI_KEY_END;
        case VK_PRIOR:  return CUI_KEY_PAGE_UP;
        case VK_NEXT:   return CUI_KEY_PAGE_DOWN;
        case VK_OEM_MINUS:  return CUI_KEY_MINUS;
        case VK_OEM_PLUS:   return CUI_KEY_EQUAL;
        case VK_OEM_COMMA:  return CUI_KEY_COMMA;
        case VK_OEM_PERIOD: return CUI_KEY_PERIOD;
        case VK_OEM_2:      return CUI_KEY_SLASH;
        default:            return CUI_KEY_NONE;
    }
}

static LPCWSTR cui_cursor_to_win32(cui_cursor c) {
    switch (c) {
        case CUI_CURSOR_HAND:        return IDC_HAND;
        case CUI_CURSOR_TEXT:        return IDC_IBEAM;
        case CUI_CURSOR_RESIZE_EW:   return IDC_SIZEWE;
        case CUI_CURSOR_RESIZE_NS:   return IDC_SIZENS;
        case CUI_CURSOR_MOVE:        return IDC_SIZEALL;
        case CUI_CURSOR_NOT_ALLOWED: return IDC_NO;
        default:                     return IDC_ARROW;
    }
}

static void render_frame(snap_cui_window *w, HDC paint_dc) {
    RECT rc;
    GetClientRect(w->hwnd, &rc);
    int pw = rc.right - rc.left;
    int ph = rc.bottom - rc.top;
    if (pw < 1 || ph < 1) return;
    if (!ensure_dib(w, pw, ph)) return;

    w->scale = query_window_scale(w->hwnd);
    if (w->scale < 1.0f) w->scale = 1.0f;

    uint64_t now = GetTickCount64();
    float dt = w->last_frame_ms ? (float)(now - w->last_frame_ms) / 1000.0f : 0.016f;
    if (dt < 0.001f) dt = 0.001f;
    if (dt > 0.1f) dt = 0.1f;
    w->last_frame_ms = now;

    cui_set_theme(w->ui, w->light_theme ? CUI_THEME_LIGHT : CUI_THEME_DARK);

    g_cursor_override = NULL;
    cui_set_viewport(w->ui, (float)pw / w->scale, (float)ph / w->scale, w->scale);
    cui_begin_frame(w->ui, dt);
    if (w->compose) w->compose(w->ui, w->user);
    cui_end_frame(w->ui);
    const cui_draw_data *dd = cui_get_draw_data(w->ui);

    cui_sw_render(w->sw, dd, w->pixels, pw, ph, pw * 4, CUI_SW_BGRA);
    BitBlt(paint_dc, 0, 0, pw, ph, w->mem_dc, 0, 0, SRCCOPY);

    bool need_anim = cui_needs_redraw(w->ui);
    if (need_anim && !w->anim_timer_on) {
        SetTimer(w->hwnd, SNAP_CUI_ANIM_TIMER, 16, NULL);
        w->anim_timer_on = true;
    } else if (!need_anim && w->anim_timer_on) {
        KillTimer(w->hwnd, SNAP_CUI_ANIM_TIMER);
        w->anim_timer_on = false;
    }
}

static LRESULT CALLBACK cui_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    snap_cui_window *w = (snap_cui_window *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    if (msg == WM_NCCREATE) {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return TRUE;
    }
    if (!w) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            render_frame(w, dc);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_TIMER:
            if (wp == SNAP_CUI_ANIM_TIMER) {
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
            break;

        case WM_GETMINMAXINFO: {
            MINMAXINFO *mmi = (MINMAXINFO *)lp;
            float sc = query_window_scale(hwnd);
            RECT r = { 0, 0, (LONG)(w->min_w * sc), (LONG)(w->min_h * sc) };
            UINT dpi = (UINT)llroundf(sc * 96.0f);
            adjust_rect_for_dpi(&r, (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE),
                                (DWORD)GetWindowLongPtrW(hwnd, GWL_EXSTYLE), dpi);
            mmi->ptMinTrackSize.x = r.right - r.left;
            mmi->ptMinTrackSize.y = r.bottom - r.top;
            return 0;
        }

        case WM_SIZE:
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_DPICHANGED: {
            const RECT *suggested = (const RECT *)lp;
            if (suggested) {
                SetWindowPos(hwnd, NULL, suggested->left, suggested->top,
                             suggested->right - suggested->left,
                             suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_MOUSEMOVE: {
            if (!w->tracking_mouse) {
                TRACKMOUSEEVENT tme;
                tme.cbSize = sizeof tme;
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                tme.dwHoverTime = 0;
                TrackMouseEvent(&tme);
                w->tracking_mouse = true;
            }
            float x = (float)GET_X_LPARAM(lp) / w->scale;
            float y = (float)GET_Y_LPARAM(lp) / w->scale;
            cui_input_mouse_move(w->ui, x, y);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_MOUSELEAVE:
            w->tracking_mouse = false;
            cui_input_mouse_leave(w->ui);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_LBUTTONDOWN:
            SetCapture(hwnd);
            cui_input_mouse_move(w->ui, (float)GET_X_LPARAM(lp) / w->scale, (float)GET_Y_LPARAM(lp) / w->scale);
            cui_input_mouse_button(w->ui, CUI_MOUSE_LEFT, true);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_LBUTTONUP:
            if (GetCapture() == hwnd) ReleaseCapture();
            cui_input_mouse_move(w->ui, (float)GET_X_LPARAM(lp) / w->scale, (float)GET_Y_LPARAM(lp) / w->scale);
            cui_input_mouse_button(w->ui, CUI_MOUSE_LEFT, false);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_CAPTURECHANGED:
            if ((HWND)lp != hwnd) {
                cui_input_mouse_button(w->ui, CUI_MOUSE_LEFT, false);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;

        case WM_RBUTTONDOWN:
            cui_input_mouse_button(w->ui, CUI_MOUSE_RIGHT, true);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_RBUTTONUP:
            cui_input_mouse_button(w->ui, CUI_MOUSE_RIGHT, false);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_MOUSEWHEEL: {
            float delta = (float)GET_WHEEL_DELTA_WPARAM(wp) / (float)WHEEL_DELTA * 3.0f;
            cui_input_scroll(w->ui, 0.0f, delta);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                LPCWSTR cid = g_cursor_override ? g_cursor_override : cui_cursor_to_win32(cui_get_cursor(w->ui));
                SetCursor(LoadCursorW(NULL, cid));
                return TRUE;
            }
            break;

        case WM_KEYDOWN: {
            cui_key k = translate_vk(wp);
            if (k != CUI_KEY_NONE) {
                cui_input_key(w->ui, k, true, current_mods());
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_SYSKEYDOWN: {
            cui_key k = translate_vk(wp);
            if (k != CUI_KEY_NONE) {
                cui_input_key(w->ui, k, true, current_mods());
                InvalidateRect(hwnd, NULL, FALSE);
            }
            break;
        }

        case WM_KEYUP: {
            cui_key k = translate_vk(wp);
            if (k != CUI_KEY_NONE) {
                cui_input_key(w->ui, k, false, current_mods());
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_SYSKEYUP: {
            cui_key k = translate_vk(wp);
            if (k != CUI_KEY_NONE) {
                cui_input_key(w->ui, k, false, current_mods());
                InvalidateRect(hwnd, NULL, FALSE);
            }
            break;
        }

        case WM_CHAR: {
            WCHAR ch = (WCHAR)wp;
            if (ch < 0x20 || ch == 0x7F) return 0;
            WCHAR pair[2];
            int n = 0;
            if (ch >= 0xD800 && ch <= 0xDBFF) {
                w->high_surrogate = ch;
                return 0;
            } else if (ch >= 0xDC00 && ch <= 0xDFFF && w->high_surrogate) {
                pair[0] = w->high_surrogate;
                pair[1] = ch;
                w->high_surrogate = 0;
                n = 2;
            } else {
                w->high_surrogate = 0;
                pair[0] = ch;
                n = 1;
            }
            char utf8[8] = {0};
            int len = WideCharToMultiByte(CP_UTF8, 0, pair, n, utf8, (int)sizeof(utf8) - 1, NULL, NULL);
            if (len > 0) {
                utf8[len] = '\0';
                cui_input_text(w->ui, utf8);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_SETFOCUS:
            cui_input_focus(w->ui, true);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_KILLFOCUS:
            cui_input_focus(w->ui, false);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_CLOSE:
            ShowWindow(hwnd, SW_HIDE);
            if (w->anim_timer_on) {
                KillTimer(hwnd, SNAP_CUI_ANIM_TIMER);
                w->anim_timer_on = false;
            }
            if (w->on_close) w->on_close(w->user);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

snap_cui_window *snap_cui_window_create(const char *title,
                                        int width,
                                        int height,
                                        int min_width,
                                        int min_height,
                                        bool light_theme,
                                        snap_cui_compose_fn compose,
                                        snap_cui_close_fn on_close,
                                        void *user) {
    if (!g_cui_class_reg) {
        WNDCLASSEXW wc;
        memset(&wc, 0, sizeof wc);
        wc.cbSize = sizeof wc;
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = cui_wnd_proc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        /* Must match the icon resource in wada_snap.rc. */
        wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(101));
        wc.hIconSm = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(101));
        wc.lpszClassName = kCuiWndClass;
        RegisterClassExW(&wc);
        g_cui_class_reg = true;
    }

    snap_cui_window *w = (snap_cui_window *)calloc(1, sizeof *w);
    if (!w) return NULL;
    w->compose = compose;
    w->on_close = on_close;
    w->user = user;
    w->light_theme = light_theme;
    w->min_w = min_width > 0 ? min_width : 640;
    w->min_h = min_height > 0 ? min_height : 480;
    w->scale = 1.0f;

    w->sw = cui_sw_create();
    if (!w->sw) { free(w); return NULL; }
    cui_sw_set_incremental(w->sw, true);
    cui_ctx_desc desc;
    memset(&desc, 0, sizeof desc);
    desc.renderer = cui_sw_iface(w->sw);
    desc.theme = light_theme ? CUI_THEME_LIGHT : CUI_THEME_DARK;
    w->ui = cui_create(&desc);
    if (!w->ui) { cui_sw_destroy(w->sw); free(w); return NULL; }

    WCHAR wtitle[128] = L"Settings";
    if (title && title[0]) {
        MultiByteToWideChar(CP_UTF8, 0, title, -1, wtitle, 128);
    }

    DWORD style = WS_OVERLAPPEDWINDOW;
    RECT r = { 0, 0, width, height };
    AdjustWindowRectEx(&r, style, FALSE, 0);
    int ww = r.right - r.left;
    int wh = r.bottom - r.top;

    int sx = GetSystemMetrics(SM_CXSCREEN);
    int sy = GetSystemMetrics(SM_CYSCREEN);
    int wx = (sx - ww) / 2;
    int wy = (sy - wh) / 2;
    if (wx < 20) wx = 20;
    if (wy < 20) wy = 20;

    w->hwnd = CreateWindowExW(0, kCuiWndClass, wtitle, style,
                              wx, wy, ww, wh, NULL, NULL, GetModuleHandleW(NULL), w);
    if (!w->hwnd) {
        cui_destroy(w->ui);
        cui_sw_destroy(w->sw);
        free(w);
        return NULL;
    }

    w->scale = query_window_scale(w->hwnd);
    if (w->scale > 1.01f) {
        RECT sr = { 0, 0, (LONG)(width * w->scale), (LONG)(height * w->scale) };
        UINT dpi = (UINT)llroundf(w->scale * 96.0f);
        adjust_rect_for_dpi(&sr, style, 0, dpi);
        int sw_w = sr.right - sr.left;
        int sw_h = sr.bottom - sr.top;

        RECT work = { 0, 0, sx, sy };
        HMONITOR hmon = MonitorFromWindow(w->hwnd, MONITOR_DEFAULTTONEAREST);
        if (hmon) {
            MONITORINFO mi;
            memset(&mi, 0, sizeof mi);
            mi.cbSize = sizeof mi;
            if (GetMonitorInfoW(hmon, &mi)) work = mi.rcWork;
        }
        int work_w = work.right - work.left;
        int work_h = work.bottom - work.top;
        if (sw_w > work_w - 16 && work_w > 32) sw_w = work_w - 16;
        if (sw_h > work_h - 16 && work_h > 32) sw_h = work_h - 16;

        int nx = work.left + (work_w - sw_w) / 2;
        int ny = work.top + (work_h - sw_h) / 2;
        if (nx < work.left + 8) nx = work.left + 8;
        if (ny < work.top + 8) ny = work.top + 8;
        SetWindowPos(w->hwnd, NULL, nx, ny, sw_w, sw_h,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }

    apply_dwm_theme(w->hwnd, light_theme);
    return w;
}

void snap_cui_window_destroy(snap_cui_window *w) {
    if (!w) return;
    if (w->hwnd) {
        if (w->anim_timer_on) KillTimer(w->hwnd, SNAP_CUI_ANIM_TIMER);
        DestroyWindow(w->hwnd);
        w->hwnd = NULL;
    }
    free_dib(w);
    if (w->ui) cui_destroy(w->ui);
    if (w->sw) cui_sw_destroy(w->sw);
    free(w);
}

void snap_cui_window_show(snap_cui_window *w) {
    if (!w || !w->hwnd) return;
    if (IsIconic(w->hwnd)) ShowWindow(w->hwnd, SW_RESTORE);
    else ShowWindow(w->hwnd, SW_SHOW);
    SetForegroundWindow(w->hwnd);
    InvalidateRect(w->hwnd, NULL, FALSE);
}

void snap_cui_window_set_title(snap_cui_window *w, const char *title) {
    if (!w || !w->hwnd || !title) return;
    WCHAR wtitle[128] = {0};
    MultiByteToWideChar(CP_UTF8, 0, title, -1, wtitle, 128);
    SetWindowTextW(w->hwnd, wtitle);
}

void snap_cui_window_set_light_theme(snap_cui_window *w, bool light_theme) {
    if (!w) return;
    w->light_theme = light_theme;
    apply_dwm_theme(w->hwnd, light_theme);
    if (w->hwnd) InvalidateRect(w->hwnd, NULL, FALSE);
}

void snap_cui_window_request_redraw(snap_cui_window *w) {
    if (w && w->hwnd && IsWindowVisible(w->hwnd)) {
        InvalidateRect(w->hwnd, NULL, FALSE);
    }
}

HWND snap_cui_window_hwnd(const snap_cui_window *w) {
    return w ? w->hwnd : NULL;
}
