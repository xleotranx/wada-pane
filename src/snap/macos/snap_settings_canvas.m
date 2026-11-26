#include "snap_settings_canvas.h"
#include "wada_i18n.h"

#include <math.h>
#include <stdio.h>

static inline cui_color snap_rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    cui_color c = {r, g, b, a};
    return c;
}

static inline cui_corners snap_corners(float rad) {
    cui_corners c = {rad, rad, rad, rad};
    return c;
}

/* A 16:10 display area centred inside the canvas, with a small margin. */
snap_canvas_geo snap_canvas_geometry(cui_rect canvas) {
    const float aspect = 1.6f;
    float pad = 14.0f;
    float aw = canvas.w - pad * 2.0f;
    float ah = canvas.h - pad * 2.0f;
    if (aw < 40.0f) aw = 40.0f;
    if (ah < 25.0f) ah = 25.0f;

    float w, h;
    if (aw / aspect <= ah) {
        w = aw;
        h = aw / aspect;
    } else {
        h = ah;
        w = ah * aspect;
    }

    snap_canvas_geo g;
    g.screen.x = canvas.x + (canvas.w - w) * 0.5f;
    g.screen.y = canvas.y + (canvas.h - h) * 0.5f;
    g.screen.w = w;
    g.screen.h = h;
    g.cell_w = w / (float)SNAP_GRID_SIZE;
    g.cell_h = h / (float)SNAP_GRID_SIZE;
    return g;
}

static void draw_mini_layout(cui_ctx *ui, cui_rect r, const snap_layout *lay,
                             bool emphasised, bool light) {
    cui_color bg = light ? snap_rgba(240, 243, 248, 255) : snap_rgba(34, 37, 45, 255);
    cui_color border = light ? snap_rgba(205, 212, 224, 255) : snap_rgba(60, 66, 78, 255);
    cui_draw_rect_border(ui, r, snap_corners(5.0f), bg, border, 1.0f);

    float pad = 3.0f;
    float ix = r.x + pad;
    float iy = r.y + pad;
    float iw = r.w - pad * 2.0f;
    float ih = r.h - pad * 2.0f;

    cui_color zfill = emphasised
        ? (light ? snap_rgba(38, 118, 242, 60) : snap_rgba(82, 158, 255, 72))
        : (light ? snap_rgba(148, 163, 184, 96) : snap_rgba(120, 132, 154, 88));
    cui_color zstroke = emphasised
        ? (light ? snap_rgba(32, 110, 240, 200) : snap_rgba(110, 180, 255, 210))
        : (light ? snap_rgba(120, 134, 156, 140) : snap_rgba(148, 163, 184, 110));

    for (int i = 0; i < lay->zone_count; i++) {
        const snap_zone *z = &lay->zones[i];
        cui_rect zr = {
            ix + (iw * z->x) / (float)SNAP_GRID_SIZE + 0.75f,
            iy + (ih * z->y) / (float)SNAP_GRID_SIZE + 0.75f,
            (iw * z->w) / (float)SNAP_GRID_SIZE - 1.5f,
            (ih * z->h) / (float)SNAP_GRID_SIZE - 1.5f
        };
        if (zr.w > 1.5f && zr.h > 1.5f) {
            cui_draw_rect_border(ui, zr, snap_corners(2.0f), zfill, zstroke, 0.75f);
        }
    }
}

void snap_paint_tray_item_thumb(cui_ctx *ui, cui_rect r, void *user) {
    const snap_tray_item_thumb_data *d = (const snap_tray_item_thumb_data *)user;
    if (!d) return;
    if (!d->layout) return;
    draw_mini_layout(ui, r, d->layout, false, d->light_theme);
}

void snap_paint_grid_canvas(cui_ctx *ui, cui_rect r, void *user) {
    const snap_grid_canvas_data *d = (const snap_grid_canvas_data *)user;
    if (!d) return;

    bool light = d->light_theme;
    cui_color bg = light ? snap_rgba(244, 246, 250, 255) : snap_rgba(22, 24, 30, 255);
    cui_color border = light ? snap_rgba(214, 220, 230, 255) : snap_rgba(50, 55, 66, 255);
    cui_draw_rect_border(ui, r, snap_corners(12.0f), bg, border, 1.0f);

    snap_canvas_geo g = snap_canvas_geometry(r);
    cui_rect sc = g.screen;

    /* The display the layout is arranged on. */
    cui_color screenFill = light ? snap_rgba(255, 255, 255, 255) : snap_rgba(17, 19, 24, 255);
    cui_color screenEdge = light ? snap_rgba(219, 224, 233, 255) : snap_rgba(52, 57, 68, 255);
    cui_draw_rect_border(ui, sc, snap_corners(8.0f), screenFill, screenEdge, 1.0f);

    /* The 12×12 cells zones snap to, always shown so every drag lands where
     * you can see it will. */
    {
        cui_color cell = light ? snap_rgba(241, 243, 248, 255) : snap_rgba(27, 30, 37, 255);
        for (int i = 1; i < SNAP_GRID_SIZE; i++) {
            float fx = sc.x + sc.w * (float)i / (float)SNAP_GRID_SIZE;
            float fy = sc.y + sc.h * (float)i / (float)SNAP_GRID_SIZE;
            cui_draw_line(ui, (cui_vec2){fx, sc.y}, (cui_vec2){fx, sc.y + sc.h}, 1.0f, cell);
            cui_draw_line(ui, (cui_vec2){sc.x, fy}, (cui_vec2){sc.x + sc.w, fy}, 1.0f, cell);
        }
    }

    /* Guides at the divisions people actually use — thirds and halves. */
    cui_color guide = light ? snap_rgba(233, 237, 244, 255) : snap_rgba(32, 36, 44, 255);
    const float cuts[3] = {1.0f / 3.0f, 0.5f, 2.0f / 3.0f};
    for (int i = 0; i < 3; i++) {
        cui_draw_line(ui, (cui_vec2){sc.x + sc.w * cuts[i], sc.y},
                      (cui_vec2){sc.x + sc.w * cuts[i], sc.y + sc.h}, 1.0f, guide);
        cui_draw_line(ui, (cui_vec2){sc.x, sc.y + sc.h * cuts[i]},
                      (cui_vec2){sc.x + sc.w, sc.y + sc.h * cuts[i]}, 1.0f, guide);
    }

    float cw = g.cell_w;
    float ch = g.cell_h;

    for (int i = 0; i < d->layout.zone_count; i++) {
        const snap_zone *z = &d->layout.zones[i];
        bool is_sel = (i == d->selected_zone);
        bool is_hov = (i == d->hover_zone);
        if (d->has_draft && is_sel) continue;

        cui_rect zr = {sc.x + z->x * cw + 2.0f, sc.y + z->y * ch + 2.0f,
                       z->w * cw - 4.0f, z->h * ch - 4.0f};

        cui_color fill, stroke;
        if (d->readonly) {
            fill = light ? snap_rgba(148, 163, 184, 64) : snap_rgba(120, 132, 154, 72);
            stroke = light ? snap_rgba(148, 163, 184, 180) : snap_rgba(120, 132, 154, 170);
        } else if (is_sel) {
            fill = light ? snap_rgba(37, 117, 245, 54) : snap_rgba(72, 152, 255, 68);
            stroke = light ? snap_rgba(29, 104, 236, 255) : snap_rgba(96, 174, 255, 255);
        } else if (is_hov) {
            fill = light ? snap_rgba(148, 163, 184, 68) : snap_rgba(100, 116, 139, 82);
            stroke = light ? snap_rgba(148, 163, 184, 210) : snap_rgba(116, 128, 148, 195);
        } else {
            fill = light ? snap_rgba(186, 198, 214, 64) : snap_rgba(74, 84, 102, 80);
            stroke = light ? snap_rgba(148, 163, 184, 200) : snap_rgba(116, 128, 148, 185);
        }

        cui_draw_rect_border(ui, zr, snap_corners(6.0f), fill, stroke, is_sel ? 2.0f : 1.0f);

        /* The tile's number, so a layout can be talked about ("drop it in 2"). */
        {
            char num[8];
            int len = snprintf(num, sizeof num, "%d", i + 1);
            cui_color nc = d->readonly
                ? (light ? snap_rgba(100, 116, 139, 255) : snap_rgba(148, 163, 184, 255))
                : (is_sel ? stroke : (light ? snap_rgba(71, 85, 105, 255) : snap_rgba(203, 213, 225, 255)));
            if (zr.w > 22.0f && zr.h > 22.0f) {
                cui_draw_text(ui, CUI_FONT_MEDIUM, 12.0f, (cui_vec2){zr.x + 8.0f, zr.y + 6.0f}, nc, num, len);
            }
        }

        /* The one resize handle: an L in the lower-right corner. */
        if (!d->readonly) {
            cui_rect lr = snap_zone_resize_rect(cw, ch, z);
            float hx1 = sc.x + lr.x + lr.w - 5.0f, hy1 = sc.y + lr.y + lr.h - 5.0f;
            float arm = fminf(10.0f, lr.w - 6.0f);
            bool hot = is_hov && d->hover_edges != 0;
            cui_color hc = hot ? (light ? snap_rgba(29, 104, 236, 255) : snap_rgba(96, 174, 255, 255))
                               : (is_sel ? stroke
                                         : (light ? snap_rgba(100, 116, 139, 220) : snap_rgba(203, 213, 225, 200)));
            float t = hot ? 2.2f : 1.6f;
            cui_draw_line(ui, (cui_vec2){hx1 - arm, hy1}, (cui_vec2){hx1, hy1}, t, hc);
            cui_draw_line(ui, (cui_vec2){hx1, hy1 - arm}, (cui_vec2){hx1, hy1}, t, hc);
        }

        if (d->can_delete && !d->readonly && !d->dragging && (is_hov || is_sel)) {
            cui_rect lr = snap_zone_delete_rect(cw, ch, z);
            cui_rect xr = {sc.x + lr.x, sc.y + lr.y, lr.w, lr.h};
            bool hot = (d->delete_hover == i);
            cui_color disc = hot ? snap_rgba(220, 38, 38, 255) : snap_rgba(239, 68, 68, 235);
            cui_draw_rect_border(ui, xr, snap_corners(xr.w * 0.5f), disc, snap_rgba(255, 255, 255, 200), 1.0f);
            float cx = xr.x + xr.w * 0.5f, cy = xr.y + xr.h * 0.5f, k = 3.5f;
            cui_color white = snap_rgba(255, 255, 255, 255);
            cui_draw_line(ui, (cui_vec2){cx - k, cy - k}, (cui_vec2){cx + k, cy + k}, 1.6f, white);
            cui_draw_line(ui, (cui_vec2){cx - k, cy + k}, (cui_vec2){cx + k, cy - k}, 1.6f, white);
        }

    }

    if (d->has_draft) {
        const snap_zone *z = &d->draft_zone;
        cui_rect zr = {sc.x + z->x * cw + 2.0f, sc.y + z->y * ch + 2.0f,
                       z->w * cw - 4.0f, z->h * ch - 4.0f};
        cui_color fill = d->draft_valid ? snap_rgba(34, 197, 94, 70) : snap_rgba(239, 68, 68, 78);
        cui_color stroke = d->draft_valid ? snap_rgba(34, 197, 94, 255) : snap_rgba(239, 68, 68, 255);
        cui_draw_rect_border(ui, zr, snap_corners(6.0f), fill, stroke, 2.0f);
    }
}

/* A zone has two parts: its body, which moves it, and one handle in the
 * lower-right corner, which resizes it with the top-left corner fixed. Returns
 * -1 outside, 0 on the body, SNAP_EDGE_RIGHT | SNAP_EDGE_BOTTOM on the handle. */
int snap_detect_zone_edges(float mx, float my, float cw, float ch, const snap_zone *z) {
    float x0 = z->x * cw;
    float y0 = z->y * ch;
    float x1 = (z->x + z->w) * cw;
    float y1 = (z->y + z->h) * ch;
    if (mx < x0 || mx > x1 + 3.0f || my < y0 || my > y1 + 3.0f) return -1;
    cui_rect h = snap_zone_resize_rect(cw, ch, z);
    if (mx >= h.x - 3.0f && my >= h.y - 3.0f) return SNAP_EDGE_RIGHT | SNAP_EDGE_BOTTOM;
    return 0;
}

cui_rect snap_zone_delete_rect(float cw, float ch, const snap_zone *z) {
    float zx = z->x * cw + 2.0f, zy = z->y * ch + 2.0f;
    float zw = z->w * cw - 4.0f, zh = z->h * ch - 4.0f;
    float size = fminf(18.0f, fminf(zw, zh) - 8.0f);
    if (size < 10.0f) size = 10.0f;
    float inset = 6.0f;
    return (cui_rect){zx + zw - inset - size, zy + inset, size, size};
}

cui_rect snap_zone_resize_rect(float cw, float ch, const snap_zone *z) {
    float zx = z->x * cw + 2.0f, zy = z->y * ch + 2.0f;
    float zw = z->w * cw - 4.0f, zh = z->h * ch - 4.0f;
    float size = fminf(18.0f, fminf(zw, zh) * 0.45f);
    return (cui_rect){zx + zw - size, zy + zh - size, size, size};
}
