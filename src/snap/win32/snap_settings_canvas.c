#include "snap_settings_canvas.h"
#include "wada_i18n.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static inline cui_color snap_rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    cui_color c = {r, g, b, a};
    return c;
}

static inline cui_corners snap_corners(float rad) {
    cui_corners c = {rad, rad, rad, rad};
    return c;
}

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
    if (!d || !d->layout) return;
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

    cui_color screenFill = light ? snap_rgba(255, 255, 255, 255) : snap_rgba(17, 19, 24, 255);
    cui_color screenEdge = light ? snap_rgba(219, 224, 233, 255) : snap_rgba(52, 57, 68, 255);
    cui_draw_rect_border(ui, sc, snap_corners(8.0f), screenFill, screenEdge, 1.0f);

    {
        cui_color cell = light ? snap_rgba(241, 243, 248, 255) : snap_rgba(27, 30, 37, 255);
        for (int i = 1; i < SNAP_GRID_SIZE; i++) {
            float fx = sc.x + sc.w * (float)i / (float)SNAP_GRID_SIZE;
            float fy = sc.y + sc.h * (float)i / (float)SNAP_GRID_SIZE;
            cui_draw_line(ui, (cui_vec2){fx, sc.y}, (cui_vec2){fx, sc.y + sc.h}, 1.0f, cell);
            cui_draw_line(ui, (cui_vec2){sc.x, fy}, (cui_vec2){sc.x + sc.w, fy}, 1.0f, cell);
        }
    }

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

/* ---- Workspace Thumbnails & Multi-Display Preview ---- */

static int collect_workspace_displays(const snap_group *group, uint32_t out_ids[4],
                                      char out_desc[4][96]) {
    int count = 0;
    if (!group) return 0;
    for (int i = 0; i < group->window_count; i++) {
        const snap_group_entry *e = &group->windows[i];
        bool found = false;
        for (int d = 0; d < count; d++) {
            if (out_ids[d] == e->display_id &&
                strcmp(out_desc[d], e->display_descriptor) == 0) {
                found = true;
                break;
            }
        }
        if (!found && count < 4) {
            out_ids[count] = e->display_id;
            snprintf(out_desc[count], 96, "%s", e->display_descriptor);
            count++;
        }
    }
    if (count == 0) {
        out_ids[0] = 0;
        out_desc[0][0] = '\0';
        count = 1;
    }
    return count;
}

static int find_workspace_display_slot(const snap_group_entry *e,
                                       const uint32_t ids[4],
                                       const char desc[4][96],
                                       int dcount) {
    for (int d = 0; d < dcount; d++) {
        if (ids[d] == e->display_id && strcmp(desc[d], e->display_descriptor) == 0) {
            return d;
        }
    }
    return 0;
}

static void compute_workspace_screens(cui_rect canvas, int dcount, cui_rect out_screens[4]) {
    if (dcount < 1) dcount = 1;
    if (dcount > 4) dcount = 4;

    float pad = 10.0f;
    float gap = (dcount > 1) ? 10.0f : 0.0f;
    float aw = canvas.w - pad * 2.0f - gap * (float)(dcount - 1);
    float ah = canvas.h - pad * 2.0f;
    if (aw < 40.0f) aw = 40.0f;
    if (ah < 25.0f) ah = 25.0f;

    const float aspect = 1.78f;
    float sw = aw / (float)dcount;
    float sh = sw / aspect;
    if (sh > ah) {
        sh = ah;
        sw = sh * aspect;
    }

    float total_w = sw * (float)dcount + gap * (float)(dcount - 1);
    float start_x = canvas.x + (canvas.w - total_w) * 0.5f;
    float start_y = canvas.y + (canvas.h - sh) * 0.5f;
    for (int d = 0; d < dcount; d++) {
        out_screens[d] = (cui_rect){start_x + (float)d * (sw + gap), start_y, sw, sh};
    }
}

static void fit_label_to_width(cui_ctx *ui, cui_font font, float size, const char *src,
                               float max_w, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!src || !src[0] || max_w <= 6.0f) return;

    int slen = (int)strlen(src);
    cui_text_metrics m = cui_measure_text(ui, font, size, src, slen);
    if (m.width <= max_w) {
        snprintf(out, cap, "%s", src);
        return;
    }

    const char *ell = "\xe2\x80\xa6"; /* UTF-8 '…' */
    char tmp[128];
    int best = 0;
    int pos = 0;
    while (pos < slen && pos + 4 < (int)sizeof(tmp)) {
        unsigned char c = (unsigned char)src[pos];
        int step = 1;
        if ((c & 0xE0) == 0xC0) step = 2;
        else if ((c & 0xF0) == 0xE0) step = 3;
        else if ((c & 0xF8) == 0xF0) step = 4;
        if (pos + step > slen) break;

        memcpy(tmp, src, (size_t)(pos + step));
        snprintf(tmp + pos + step, sizeof(tmp) - (size_t)(pos + step), "%s", ell);
        cui_text_metrics tm = cui_measure_text(ui, font, size, tmp, (int)strlen(tmp));
        if (tm.width > max_w) break;
        best = pos + step;
        pos += step;
    }

    if (best > 0) {
        size_t copy_n = (size_t)best;
        if (copy_n + 4 > cap) copy_n = cap > 4 ? cap - 4 : 0;
        memcpy(out, src, copy_n);
        snprintf(out + copy_n, cap - copy_n, "%s", ell);
    }
}

static cui_rect entry_rect_in_screen(cui_rect sc, const snap_group_entry *e) {
    float x = (float)e->norm_frame.x;
    float y = (float)e->norm_frame.y;
    float w = (float)e->norm_frame.w;
    float h = (float)e->norm_frame.h;
    if (x < 0.0f) x = 0.0f;
    if (y < 0.0f) y = 0.0f;
    if (x + w > 1.0f) w = 1.0f - x;
    if (y + h > 1.0f) h = 1.0f - y;
    if (w < 0.04f) w = 0.04f;
    if (h < 0.04f) h = 0.04f;
    return (cui_rect){
        sc.x + x * sc.w + 1.5f,
        sc.y + y * sc.h + 1.5f,
        fmaxf(6.0f, w * sc.w - 3.0f),
        fmaxf(6.0f, h * sc.h - 3.0f)
    };
}

void snap_paint_workspace_thumb(cui_ctx *ui, cui_rect r, void *user) {
    const snap_workspace_thumb_data *d = (const snap_workspace_thumb_data *)user;
    if (!d || !d->group) return;
    bool light = d->light_theme;
    cui_color bg = light ? snap_rgba(240, 243, 248, 255) : snap_rgba(34, 37, 45, 255);
    cui_color border = light ? snap_rgba(205, 212, 224, 255) : snap_rgba(60, 66, 78, 255);
    cui_draw_rect_border(ui, r, snap_corners(5.0f), bg, border, 1.0f);

    uint32_t ids[4];
    char desc[4][96];
    collect_workspace_displays(d->group, ids, desc);

    float pad = 3.0f;
    float ix = r.x + pad;
    float iy = r.y + pad;
    float iw = r.w - pad * 2.0f;
    float ih = r.h - pad * 2.0f;

    cui_color zfill = light ? snap_rgba(38, 118, 242, 65) : snap_rgba(82, 158, 255, 75);
    cui_color zstroke = light ? snap_rgba(32, 110, 240, 190) : snap_rgba(110, 180, 255, 200);

    for (int i = 0; i < d->group->window_count; i++) {
        const snap_group_entry *e = &d->group->windows[i];
        if (e->display_id != ids[0] || strcmp(e->display_descriptor, desc[0]) != 0) continue;
        cui_rect wr = {
            ix + (float)e->norm_frame.x * iw + 0.5f,
            iy + (float)e->norm_frame.y * ih + 0.5f,
            (float)e->norm_frame.w * iw - 1.0f,
            (float)e->norm_frame.h * ih - 1.0f
        };
        if (wr.w > 1.5f && wr.h > 1.5f) {
            cui_draw_rect_border(ui, wr, snap_corners(2.0f), zfill, zstroke, 0.75f);
        }
    }
}

int snap_workspace_hit_test(cui_rect canvas, const snap_group *group, float mx, float my) {
    if (!group || group->window_count <= 0) return -1;
    uint32_t ids[4];
    char desc[4][96];
    int dcount = collect_workspace_displays(group, ids, desc);
    cui_rect screens[4];
    compute_workspace_screens(canvas, dcount, screens);

    for (int i = group->window_count - 1; i >= 0; i--) {
        const snap_group_entry *e = &group->windows[i];
        int di = find_workspace_display_slot(e, ids, desc, dcount);
        cui_rect wr = entry_rect_in_screen(screens[di], e);
        if (mx >= wr.x && mx < wr.x + wr.w && my >= wr.y && my < wr.y + wr.h) {
            return i;
        }
    }
    return -1;
}

void snap_paint_workspace_preview(cui_ctx *ui, cui_rect r, void *user) {
    const snap_workspace_preview_data *d = (const snap_workspace_preview_data *)user;
    if (!d || !d->group) return;

    bool light = d->light_theme;
    cui_color bg = light ? snap_rgba(244, 246, 250, 255) : snap_rgba(22, 24, 30, 255);
    cui_color border = light ? snap_rgba(214, 220, 230, 255) : snap_rgba(50, 55, 66, 255);
    cui_draw_rect_border(ui, r, snap_corners(12.0f), bg, border, 1.0f);

    uint32_t ids[4];
    char desc[4][96];
    int dcount = collect_workspace_displays(d->group, ids, desc);
    cui_rect screens[4];
    compute_workspace_screens(r, dcount, screens);

    cui_color screenFill = light ? snap_rgba(255, 255, 255, 255) : snap_rgba(17, 19, 24, 255);
    cui_color screenEdge = light ? snap_rgba(216, 222, 232, 255) : snap_rgba(52, 57, 68, 255);
    cui_color shadowCol = light ? snap_rgba(15, 23, 42, 16) : snap_rgba(0, 0, 0, 70);
    cui_color taskbarCol = light ? snap_rgba(226, 232, 240, 210) : snap_rgba(44, 50, 62, 210);

    for (int s = 0; s < dcount; s++) {
        cui_draw_shadow(ui, screens[s], snap_corners(8.0f), 10.0f, 0.0f, (cui_vec2){0.0f, 2.0f}, shadowCol);
        cui_draw_rect_border(ui, screens[s], snap_corners(8.0f), screenFill, screenEdge, 1.0f);
        cui_rect tb = {screens[s].x + 6.0f, screens[s].y + screens[s].h - 5.0f,
                       fmaxf(12.0f, screens[s].w - 12.0f), 2.5f};
        cui_draw_rect(ui, tb, snap_corners(1.25f), taskbarCol);
        if (dcount > 1) {
            char dlabel[32];
            int len = snprintf(dlabel, sizeof dlabel, wada_tr("Display %d"), s + 1);
            cui_color dc = light ? snap_rgba(148, 163, 184, 255) : snap_rgba(100, 116, 139, 255);
            cui_draw_text(ui, CUI_FONT_BODY, 10.0f,
                          (cui_vec2){screens[s].x + 8.0f, screens[s].y + screens[s].h - 19.0f},
                          dc, dlabel, len);
        }
    }

    for (int i = 0; i < d->group->window_count; i++) {
        const snap_group_entry *e = &d->group->windows[i];
        int di = find_workspace_display_slot(e, ids, desc, dcount);
        cui_rect wr = entry_rect_in_screen(screens[di], e);
        bool is_sel = (i == d->selected_entry);
        bool is_hov = (i == d->hover_entry);

        cui_color fill, stroke;
        if (is_sel) {
            fill = light ? snap_rgba(37, 117, 245, 42) : snap_rgba(72, 152, 255, 58);
            stroke = light ? snap_rgba(29, 104, 236, 255) : snap_rgba(96, 174, 255, 255);
        } else if (is_hov) {
            fill = light ? snap_rgba(148, 163, 184, 52) : snap_rgba(100, 116, 139, 72);
            stroke = light ? snap_rgba(100, 116, 139, 210) : snap_rgba(148, 163, 184, 195);
        } else {
            fill = light ? snap_rgba(226, 232, 240, 120) : snap_rgba(51, 59, 74, 120);
            stroke = light ? snap_rgba(182, 193, 209, 210) : snap_rgba(88, 99, 118, 190);
        }
        cui_draw_rect_border(ui, wr, snap_corners(6.0f), fill, stroke, is_sel ? 1.5f : 1.0f);

        cui_push_clip(ui, wr);
        if (wr.w >= 26.0f && wr.h >= 24.0f) {
            cui_rect pill = {wr.x + 7.0f, wr.y + 7.0f, 18.0f, 18.0f};
            cui_color pill_bg = is_sel
                ? stroke
                : (light ? snap_rgba(241, 245, 249, 240) : snap_rgba(38, 43, 54, 235));
            cui_color pill_fg = is_sel
                ? snap_rgba(255, 255, 255, 255)
                : (light ? snap_rgba(71, 85, 105, 255) : snap_rgba(203, 213, 225, 255));
            cui_draw_rect(ui, pill, snap_corners(5.0f), pill_bg);

            char num[8];
            int nlen = snprintf(num, sizeof num, "%d", i + 1);
            cui_text_metrics nm = cui_measure_text(ui, CUI_FONT_MEDIUM, 11.0f, num, nlen);
            cui_draw_text(ui, CUI_FONT_MEDIUM, 11.0f,
                          (cui_vec2){pill.x + (pill.w - nm.width) * 0.5f, pill.y + 3.0f},
                          pill_fg, num, nlen);

            const char *name = e->app_name[0] ? e->app_name : e->bundle_id;
            char fitted[128] = {0};
            cui_color tc = is_sel ? (light ? snap_rgba(23, 86, 208, 255) : snap_rgba(147, 197, 253, 255))
                                  : (light ? snap_rgba(51, 65, 85, 255) : snap_rgba(226, 232, 240, 255));
            if (wr.h >= 52.0f) {
                fit_label_to_width(ui, CUI_FONT_MEDIUM, 11.5f, name, wr.w - 16.0f, fitted, sizeof fitted);
                if (fitted[0]) {
                    cui_draw_text(ui, CUI_FONT_MEDIUM, 11.5f,
                                  (cui_vec2){wr.x + 8.0f, wr.y + 31.0f},
                                  tc, fitted, (int)strlen(fitted));
                }
            } else if (wr.w >= 64.0f) {
                fit_label_to_width(ui, CUI_FONT_MEDIUM, 11.0f, name, wr.w - 36.0f, fitted, sizeof fitted);
                if (fitted[0]) {
                    cui_draw_text(ui, CUI_FONT_MEDIUM, 11.0f,
                                  (cui_vec2){wr.x + 30.0f, wr.y + 9.0f},
                                  tc, fitted, (int)strlen(fitted));
                }
            }
        }
        if (wr.w >= 28.0f && wr.h >= 28.0f) {
            bool auto_on = (e->launch_if_missing && e->app_path[0] != '\0');
            cui_color dot = auto_on
                ? (light ? snap_rgba(22, 163, 74, 210) : snap_rgba(74, 222, 128, 210))
                : (light ? snap_rgba(148, 163, 184, 150) : snap_rgba(100, 116, 139, 150));
            cui_draw_circle(ui, (cui_vec2){wr.x + wr.w - 10.0f, wr.y + wr.h - 10.0f}, 3.0f, dot);
        }
        cui_pop_clip(ui);
    }
}
