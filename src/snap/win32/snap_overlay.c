/* Wada Snap (Windows) — click-through layered overlay windows rendered via CUI software rasterizer. */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellscalingapi.h>

#include "snap_overlay.h"

#include <cui.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SNAP_TOAST_TIMER_ID 101

typedef struct layered_surface {
    HWND hwnd;
    HDC mem_dc;
    HBITMAP dib;
    HBITMAP old_bmp;
    uint8_t *pixels; /* 32-bit BGRA */
    int w;
    int h;
    bool visible;
} layered_surface;

struct snap_overlay {
    bool light_theme;
    cui_ctx *ui;
    cui_sw_renderer *sw;
    layered_surface tray;
    layered_surface dest;
    layered_surface toast;
};

static const WCHAR kOverlayClass[] = L"WadaSnapOverlayWnd";
static bool g_overlay_class_reg = false;

static LRESULT CALLBACK overlay_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_TIMER && wp == SNAP_TOAST_TIMER_ID) {
        snap_overlay *ov = (snap_overlay *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
        KillTimer(hwnd, SNAP_TOAST_TIMER_ID);
        if (ov) snap_overlay_hide_toast(ov);
        return 0;
    }
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void register_overlay_class(void) {
    if (g_overlay_class_reg) return;
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = overlay_wnd_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = kOverlayClass;
    RegisterClassExW(&wc);
    g_overlay_class_reg = true;
}

static bool surface_init(layered_surface *s, snap_overlay *owner, HWND insert_after) {
    (void)insert_after;
    register_overlay_class();
    DWORD ex = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE;
    s->hwnd = CreateWindowExW(ex, kOverlayClass, L"", WS_POPUP,
                              0, 0, 1, 1, NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (!s->hwnd) return false;
    SetWindowLongPtrW(s->hwnd, GWLP_USERDATA, (LONG_PTR)owner);
    return true;
}

static void surface_free_dib(layered_surface *s) {
    if (s->mem_dc) {
        if (s->old_bmp) SelectObject(s->mem_dc, s->old_bmp);
        DeleteDC(s->mem_dc);
        s->mem_dc = NULL;
    }
    if (s->dib) {
        DeleteObject(s->dib);
        s->dib = NULL;
    }
    s->old_bmp = NULL;
    s->pixels = NULL;
    s->w = 0;
    s->h = 0;
}

static void surface_destroy(layered_surface *s) {
    surface_free_dib(s);
    if (s->hwnd) {
        DestroyWindow(s->hwnd);
        s->hwnd = NULL;
    }
    s->visible = false;
}

static bool surface_ensure_size(layered_surface *s, int w, int h) {
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (s->w == w && s->h == h && s->pixels) return true;
    surface_free_dib(s);

    HDC screen = GetDC(NULL);
    s->mem_dc = CreateCompatibleDC(screen);
    ReleaseDC(NULL, screen);
    if (!s->mem_dc) return false;

    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof bmi);
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h; /* top-down */
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void *bits = NULL;
    s->dib = CreateDIBSection(s->mem_dc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!s->dib || !bits) {
        surface_free_dib(s);
        return false;
    }
    s->old_bmp = (HBITMAP)SelectObject(s->mem_dc, s->dib);
    s->pixels = (uint8_t *)bits;
    s->w = w;
    s->h = h;
    return true;
}

static void surface_present(layered_surface *s, int x, int y, int w, int h) {
    if (!s->hwnd || !s->mem_dc || !s->pixels) return;

    POINT dst = { x, y };
    SIZE sz = { w, h };
    POINT src = { 0, 0 };
    BLENDFUNCTION bf;
    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;

    UpdateLayeredWindow(s->hwnd, NULL, &dst, &sz, s->mem_dc, &src, 0, &bf, ULW_ALPHA);
    if (!s->visible) {
        ShowWindow(s->hwnd, SW_SHOWNOACTIVATE);
        s->visible = true;
    }
    SetWindowPos(s->hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

static void surface_hide(layered_surface *s) {
    if (!s->hwnd) return;
    if (s->visible) {
        ShowWindow(s->hwnd, SW_HIDE);
        s->visible = false;
    }
}

static inline cui_color rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    cui_color c = { r, g, b, a };
    return c;
}

static inline cui_corners rad(float r) {
    cui_corners c = { r, r, r, r };
    return c;
}

static float overlay_scale_at(int x, int y) {
    typedef HRESULT (WINAPI *GetDpiForMonitorFn)(HMONITOR, MONITOR_DPI_TYPE, UINT *, UINT *);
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
        POINT pt = { x, y };
        HMONITOR hmon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
        UINT dx = 96, dy = 96;
        if (hmon && SUCCEEDED(pGetDpiForMonitor(hmon, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx > 0) {
            float sc = (float)dx / 96.0f;
            return sc >= 1.0f ? sc : 1.0f;
        }
    }
    HDC hdc = GetDC(NULL);
    int dpi = hdc ? GetDeviceCaps(hdc, LOGPIXELSX) : 96;
    if (hdc) ReleaseDC(NULL, hdc);
    float sc = dpi > 0 ? (float)dpi / 96.0f : 1.0f;
    return sc >= 1.0f ? sc : 1.0f;
}

static void render_begin(snap_overlay *ov, int pw, int ph, float scale) {
    if (scale < 1.0f) scale = 1.0f;
    cui_set_theme(ov->ui, ov->light_theme ? CUI_THEME_LIGHT : CUI_THEME_DARK);
    cui_theme *t = cui_theme_get(ov->ui);
    if (t) t->colors[CUI_TOKEN_BACKGROUND] = rgba(0, 0, 0, 0);
    cui_set_viewport(ov->ui, (float)pw / scale, (float)ph / scale, scale);
    cui_begin_frame(ov->ui, 0.016f);
}

static void render_end(snap_overlay *ov, layered_surface *s) {
    cui_end_frame(ov->ui);
    const cui_draw_data *dd = cui_get_draw_data(ov->ui);
    cui_sw_render(ov->sw, dd, s->pixels, s->w, s->h, s->w * 4, CUI_SW_BGRA);
}

/* ---- Public API ---- */

snap_overlay *snap_overlay_create(bool light_theme) {
    snap_overlay *ov = (snap_overlay *)calloc(1, sizeof *ov);
    if (!ov) return NULL;
    ov->light_theme = light_theme;
    ov->sw = cui_sw_create();
    if (!ov->sw) { free(ov); return NULL; }
    cui_sw_set_threads(ov->sw, 1);
    cui_sw_set_incremental(ov->sw, false);
    cui_ctx_desc desc;
    memset(&desc, 0, sizeof desc);
    desc.renderer = cui_sw_iface(ov->sw);
    desc.theme = light_theme ? CUI_THEME_LIGHT : CUI_THEME_DARK;
    ov->ui = cui_create(&desc);
    if (!ov->ui) { cui_sw_destroy(ov->sw); free(ov); return NULL; }

    if (!surface_init(&ov->dest, ov, HWND_TOPMOST) ||
        !surface_init(&ov->tray, ov, HWND_TOPMOST) ||
        !surface_init(&ov->toast, ov, HWND_TOPMOST)) {
        snap_overlay_destroy(ov);
        return NULL;
    }
    return ov;
}

void snap_overlay_destroy(snap_overlay *ov) {
    if (!ov) return;
    if (ov->toast.hwnd) KillTimer(ov->toast.hwnd, SNAP_TOAST_TIMER_ID);
    surface_destroy(&ov->toast);
    surface_destroy(&ov->tray);
    surface_destroy(&ov->dest);
    if (ov->ui) cui_destroy(ov->ui);
    if (ov->sw) cui_sw_destroy(ov->sw);
    free(ov);
}

void snap_overlay_set_light_theme(snap_overlay *ov, bool light_theme) {
    if (ov) ov->light_theme = light_theme;
}

void snap_overlay_show_tray(snap_overlay *ov,
                            const snap_tray_geometry *geom,
                            const snap_layout_set *layouts,
                            const snap_tray_hit *hit,
                            double dwell_progress) {
    if (!ov || !geom || !layouts || geom->panel_rect.w < 10.0 || geom->panel_rect.h < 10.0) {
        if (ov) surface_hide(&ov->tray);
        return;
    }

    int x = (int)llround(geom->panel_rect.x);
    int y = (int)llround(geom->panel_rect.y);
    int w = (int)llround(geom->panel_rect.w);
    int h = (int)llround(geom->panel_rect.h);
    if (!surface_ensure_size(&ov->tray, w, h)) return;

    bool light = ov->light_theme;
    double ox = geom->panel_rect.x;
    double oy = geom->panel_rect.y;

    render_begin(ov, w, h, 1.0f);

    /* Translucent glass pill background + crisp rim */
    cui_color glass_bg = light ? rgba(248, 250, 253, 232) : rgba(24, 27, 34, 232);
    cui_color rim = light ? rgba(15, 23, 42, 34) : rgba(255, 255, 255, 42);
    cui_draw_rect_border(ov->ui, (cui_rect){ 0.5f, 0.5f, (float)w - 1.0f, (float)h - 1.0f },
                         rad(17.5f), glass_bg, rim, 1.0f);

    cui_color tile_bg = light ? rgba(15, 23, 42, 22) : rgba(255, 255, 255, 28);
    cui_color tile_bd = light ? rgba(15, 23, 42, 48) : rgba(255, 255, 255, 62);
    cui_color active_bg = light ? rgba(26, 120, 250, 236) : rgba(66, 153, 255, 240);
    cui_color active_bd = rgba(255, 255, 255, 170);

    cui_color rear_bg = light ? rgba(15, 23, 42, 20) : rgba(255, 255, 255, 26);
    cui_color rear_hov = light ? rgba(26, 120, 250, 62) : rgba(66, 153, 255, 72);
    cui_color rear_txt = light ? rgba(45, 55, 72, 235) : rgba(226, 232, 240, 235);

    for (int c = 0; c < geom->card_count; c++) {
        const snap_tray_card *card = &geom->cards[c];
        for (int i = 0; i < card->zone_count; i++) {
            const snap_tray_zone_tile *t = &geom->tiles[card->zone_start + i];
            cui_rect tr = {
                (float)(t->tile_rect.x - ox) + 0.75f,
                (float)(t->tile_rect.y - oy) + 0.75f,
                (float)t->tile_rect.w - 1.5f,
                (float)t->tile_rect.h - 1.5f
            };
            bool hovered = hit && hit->kind == SNAP_HIT_ZONE &&
                           hit->stack_index == t->stack_index &&
                           hit->layout_index == t->layout_index &&
                           hit->zone_index == t->zone_index;
            cui_draw_rect_border(ov->ui, tr, rad(5.0f),
                                 hovered ? active_bg : tile_bg,
                                 hovered ? active_bd : tile_bd,
                                 hovered ? 1.5f : 0.75f);
        }

        for (int r = 0; r < card->rear_count; r++) {
            int idx = card->rear_start + r;
            const snap_tray_rear_tab *tab = &geom->rears[idx];
            cui_rect rr = {
                (float)(tab->rect.x - ox),
                (float)(tab->rect.y - oy),
                (float)tab->rect.w,
                (float)tab->rect.h
            };
            bool hovered = hit && hit->kind == SNAP_HIT_REAR_LAYOUT &&
                           hit->stack_index == tab->stack_index &&
                           hit->slot_index == tab->slot_index;
            cui_draw_rect_border(ov->ui, rr, rad(5.0f), hovered ? rear_hov : rear_bg, tile_bd, 0.75f);

            if (hovered && dwell_progress > 0.0) {
                double p = dwell_progress < 0.0 ? 0.0 : (dwell_progress > 1.0 ? 1.0 : dwell_progress);
                cui_rect pr = rr;
                pr.w = (float)(rr.w * p);
                cui_draw_rect(ov->ui, pr, rad(5.0f), active_bg);
            }

            int li = snap_layout_find(layouts, tab->layout_id);
            if (li >= 0 && layouts->items[li].name[0]) {
                const char *title = layouts->items[li].name;
                cui_push_clip(ov->ui, rr);
                cui_draw_text(ov->ui, CUI_FONT_MEDIUM, 10.0f,
                              (cui_vec2){ rr.x + 5.0f, rr.y + 2.0f },
                              hovered ? rgba(255, 255, 255, 255) : rear_txt,
                              title, (int)strlen(title));
                cui_pop_clip(ov->ui);
            }
        }
    }

    render_end(ov, &ov->tray);
    surface_present(&ov->tray, x, y, w, h);
}

void snap_overlay_show_destination(snap_overlay *ov, snap_rect dest_rect) {
    if (!ov || dest_rect.w < 20.0 || dest_rect.h < 20.0) {
        if (ov) surface_hide(&ov->dest);
        return;
    }

    int x = (int)llround(dest_rect.x);
    int y = (int)llround(dest_rect.y);
    int w = (int)llround(dest_rect.w);
    int h = (int)llround(dest_rect.h);
    if (!surface_ensure_size(&ov->dest, w, h)) return;

    float sc = overlay_scale_at(x + w / 2, y + h / 2);
    float lw = (float)w / sc;
    float lh = (float)h / sc;
    bool light = ov->light_theme;
    render_begin(ov, w, h, sc);

    cui_color tint = light ? rgba(30, 118, 250, 44) : rgba(62, 148, 255, 56);
    cui_color border = light ? rgba(26, 112, 245, 224) : rgba(108, 184, 255, 236);
    cui_color inner = rgba(255, 255, 255, light ? 115 : 48);

    cui_draw_rect_border(ov->ui, (cui_rect){ 1.5f, 1.5f, lw - 3.0f, lh - 3.0f },
                         rad(12.0f), tint, border, 2.0f);
    if (lw > 12.0f && lh > 12.0f) {
        cui_draw_rect_border(ov->ui, (cui_rect){ 3.5f, 3.5f, lw - 7.0f, lh - 7.0f },
                             rad(10.0f), rgba(0, 0, 0, 0), inner, 1.0f);
    }

    render_end(ov, &ov->dest);
    surface_present(&ov->dest, x, y, w, h);

    /* Keep tray above destination preview if both are visible. */
    if (ov->tray.visible && ov->tray.hwnd) {
        SetWindowPos(ov->tray.hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

void snap_overlay_hide_destination(snap_overlay *ov) {
    if (ov) surface_hide(&ov->dest);
}

void snap_overlay_hide_all(snap_overlay *ov) {
    if (!ov) return;
    surface_hide(&ov->tray);
    surface_hide(&ov->dest);
}

void snap_overlay_show_toast(snap_overlay *ov, const char *message, snap_rect visible_frame) {
    if (!ov || !message || !message[0]) return;
    int len = (int)strlen(message);
    int cx = (int)llround(visible_frame.x + visible_frame.w * 0.5);
    int cy = (int)llround(visible_frame.y + visible_frame.h * 0.5);
    float sc = overlay_scale_at(cx, cy);

    cui_set_viewport(ov->ui, 540.0f, 40.0f, sc);
    cui_text_metrics tm = cui_measure_text(ov->ui, CUI_FONT_MEDIUM, 13.0f, message, len);
    float lw = ceilf(tm.width) + 36.0f;
    if (lw < 200.0f) lw = 200.0f;
    if (lw > 540.0f) lw = 540.0f;
    float lh = 40.0f;

    int w = (int)llroundf(lw * sc);
    int h = (int)llroundf(lh * sc);
    int x = (int)llround(visible_frame.x + (visible_frame.w - (double)w) * 0.5);
    int y = (int)llround(visible_frame.y + visible_frame.h - (double)h - 28.0 * (double)sc);
    if (!surface_ensure_size(&ov->toast, w, h)) return;

    bool light = ov->light_theme;
    render_begin(ov, w, h, sc);

    cui_color bg = light ? rgba(250, 252, 255, 240) : rgba(26, 30, 38, 240);
    cui_color rim = light ? rgba(15, 23, 42, 34) : rgba(255, 255, 255, 44);
    cui_color fg = light ? rgba(18, 24, 34, 245) : rgba(241, 245, 249, 245);
    cui_draw_rect_border(ov->ui, (cui_rect){ 0.5f, 0.5f, lw - 1.0f, lh - 1.0f },
                         rad(14.0f), bg, rim, 1.0f);
    cui_push_clip(ov->ui, (cui_rect){ 12.0f, 0.0f, lw - 24.0f, lh });
    cui_draw_text(ov->ui, CUI_FONT_MEDIUM, 13.0f, (cui_vec2){ 18.0f, 11.0f }, fg, message, len);
    cui_pop_clip(ov->ui);

    render_end(ov, &ov->toast);
    surface_present(&ov->toast, x, y, w, h);

    if (ov->toast.hwnd) {
        KillTimer(ov->toast.hwnd, SNAP_TOAST_TIMER_ID);
        SetTimer(ov->toast.hwnd, SNAP_TOAST_TIMER_ID, 2500, NULL);
    }
}

void snap_overlay_hide_toast(snap_overlay *ov) {
    if (!ov) return;
    if (ov->toast.hwnd) KillTimer(ov->toast.hwnd, SNAP_TOAST_TIMER_ID);
    surface_hide(&ov->toast);
}
