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

static void draw_mini_layout(cui_ctx *ui, cui_rect r, const snap_layout *lay, bool selected, bool light) {
    cui_color bg = light ? snap_rgba(236, 240, 246, 255) : snap_rgba(32, 35, 42, 255);
    cui_color border = selected
        ? (light ? snap_rgba(32, 110, 240, 255) : snap_rgba(88, 166, 255, 255))
        : (light ? snap_rgba(205, 212, 224, 255) : snap_rgba(58, 63, 74, 255));
    cui_draw_rect_border(ui, r, snap_corners(6.0f), bg, border, selected ? 1.5f : 1.0f);

    float pad = 4.0f;
    float ix = r.x + pad;
    float iy = r.y + pad;
    float iw = r.w - pad * 2.0f;
    float ih = r.h - pad * 2.0f;

    cui_color zfill = selected
        ? (light ? snap_rgba(38, 118, 242, 72) : snap_rgba(82, 158, 255, 86))
        : (light ? snap_rgba(148, 163, 184, 105) : snap_rgba(120, 132, 154, 96));
    cui_color zstroke = selected
        ? (light ? snap_rgba(32, 110, 240, 210) : snap_rgba(110, 180, 255, 220))
        : (light ? snap_rgba(120, 134, 156, 150) : snap_rgba(148, 163, 184, 120));

    for (int i = 0; i < lay->zone_count; i++) {
        const snap_zone *z = &lay->zones[i];
        cui_rect zr = {
            ix + (iw * z->x) / (float)SNAP_GRID_SIZE + 1.0f,
            iy + (ih * z->y) / (float)SNAP_GRID_SIZE + 1.0f,
            (iw * z->w) / (float)SNAP_GRID_SIZE - 2.0f,
            (ih * z->h) / (float)SNAP_GRID_SIZE - 2.0f
        };
        if (zr.w > 2.0f && zr.h > 2.0f) {
            cui_draw_rect_border(ui, zr, snap_corners(3.0f), zfill, zstroke, 0.75f);
        }
    }
}

void snap_paint_sidebar_thumb(cui_ctx *ui, cui_rect r, void *user) {
    const snap_thumb_data *d = (const snap_thumb_data *)user;
    if (!d) return;

    cui_color cardBg = d->selected
        ? (d->light_theme ? snap_rgba(235, 243, 255, 255) : snap_rgba(36, 48, 68, 255))
        : (d->light_theme ? snap_rgba(248, 249, 252, 255) : snap_rgba(28, 30, 36, 255));
    cui_color cardBorder = d->selected
        ? (d->light_theme ? snap_rgba(38, 118, 242, 230) : snap_rgba(88, 166, 255, 230))
        : (d->light_theme ? snap_rgba(222, 226, 234, 255) : snap_rgba(46, 50, 60, 255));
    cui_draw_rect_border(ui, r, snap_corners(9.0f), cardBg, cardBorder, d->selected ? 1.5f : 1.0f);

    cui_rect thumbR = {r.x + 8.0f, r.y + 8.0f, 56.0f, r.h - 16.0f};
    draw_mini_layout(ui, thumbR, &d->layout, d->selected, d->light_theme);

    cui_color titleCol = d->light_theme ? snap_rgba(17, 24, 39, 255) : snap_rgba(241, 245, 249, 255);
    cui_color subCol = d->light_theme ? snap_rgba(100, 116, 139, 255) : snap_rgba(148, 163, 184, 255);
    const char *displayName = d->layout.builtin ? wada_tr(d->layout.name) : d->layout.name;
    cui_draw_text(ui, CUI_FONT_BODY, 13.0f, (cui_vec2){r.x + 74.0f, r.y + 11.0f}, titleCol, displayName, -1);

    char meta[64];
    char zone_txt[32];
    wada_trf(zone_txt, sizeof zone_txt, d->layout.zone_count == 1 ? "%d zone" : "%d zones", d->layout.zone_count);
    if (d->layout.builtin) {
        snprintf(meta, sizeof meta, "%s · %s", zone_txt, wada_tr("Built-in"));
    } else {
        snprintf(meta, sizeof meta, "%s", zone_txt);
    }
    cui_draw_text(ui, CUI_FONT_BODY, 11.0f, (cui_vec2){r.x + 74.0f, r.y + 29.0f}, subCol, meta, -1);

    if (d->in_tray) {
        cui_draw_circle(ui, (cui_vec2){r.x + r.w - 13.0f, r.y + 16.0f}, 3.5f, snap_rgba(34, 197, 94, 255));
    }
}

void snap_paint_stack_item_thumb(cui_ctx *ui, cui_rect r, void *user) {
    const snap_stack_item_thumb_data *d = (const snap_stack_item_thumb_data *)user;
    if (!d) return;
    draw_mini_layout(ui, r, &d->layout, d->is_front, d->light_theme);
}

void snap_paint_tray_preview_canvas(cui_ctx *ui, cui_rect r, void *user) {
    const snap_tray_preview_data *d = (const snap_tray_preview_data *)user;
    if (!d) return;

    cui_color outerBg = d->light_theme ? snap_rgba(238, 241, 247, 255) : snap_rgba(20, 22, 28, 255);
    cui_color outerBorder = d->light_theme ? snap_rgba(212, 218, 228, 255) : snap_rgba(48, 52, 62, 255);
    cui_draw_rect_border(ui, r, snap_corners(12.0f), outerBg, outerBorder, 1.0f);

    int vis = d->tray.stack_count;
    if (d->tray.visible_stacks > 0 && d->tray.visible_stacks < vis) vis = d->tray.visible_stacks;
    if (vis <= 0) return;

    float cardW = 104.0f;
    float cardH = 60.0f;
    float gap = 16.0f;
    float totalW = vis * cardW + (vis - 1) * gap;
    if (totalW > r.w - 48.0f) {
        cardW = fmaxf(56.0f, (r.w - 48.0f - (vis - 1) * gap) / (float)vis);
        totalW = vis * cardW + (vis - 1) * gap;
    }

    float pillW = totalW + 28.0f;
    float pillH = cardH + 38.0f;
    float px = r.x + (r.w - pillW) * 0.5f;
    float py = r.y + (r.h - pillH) * 0.5f;

    cui_color pillBg = d->light_theme ? snap_rgba(255, 255, 255, 242) : snap_rgba(32, 36, 44, 245);
    cui_color pillBorder = d->light_theme ? snap_rgba(202, 208, 220, 255) : snap_rgba(64, 70, 84, 255);
    cui_draw_rect_border(ui, (cui_rect){px, py, pillW, pillH}, snap_corners(14.0f), pillBg, pillBorder, 1.0f);

    cui_color labelCol = d->light_theme ? snap_rgba(71, 85, 105, 255) : snap_rgba(186, 198, 218, 255);
    cui_color rearBg = d->light_theme ? snap_rgba(226, 232, 240, 255) : snap_rgba(40, 44, 54, 255);
    cui_color rearBorder = d->light_theme ? snap_rgba(190, 199, 214, 255) : snap_rgba(72, 79, 94, 255);
    cui_color badgeBg = d->light_theme ? snap_rgba(37, 99, 235, 235) : snap_rgba(59, 130, 246, 235);
    cui_color badgeTxt = snap_rgba(255, 255, 255, 255);

    for (int s = 0; s < vis; s++) {
        if (d->tray.stacks[s].count <= 0) continue;
        int li = snap_layout_find(&d->layouts, d->tray.stacks[s].layout_ids[0]);
        if (li < 0) continue;
        float cx = px + 14.0f + s * (cardW + gap);
        float cy = py + 12.0f;

        /* Subtle rear-card peek when a stack holds multiple layouts */
        if (d->tray.stacks[s].count > 1) {
            cui_rect rearR = {cx + 4.0f, cy - 4.0f, cardW - 8.0f, 10.0f};
            cui_draw_rect_border(ui, rearR, snap_corners(4.0f), rearBg, rearBorder, 1.0f);
        }

        draw_mini_layout(ui, (cui_rect){cx, cy, cardW, cardH}, &d->layouts.items[li], false, d->light_theme);

        if (d->tray.stacks[s].count > 1) {
            char btxt[16];
            snprintf(btxt, sizeof btxt, "+%d", d->tray.stacks[s].count - 1);
            cui_rect br = {cx + cardW - 25.0f, cy + 4.0f, 21.0f, 16.0f};
            cui_draw_rect_border(ui, br, snap_corners(8.0f), badgeBg, badgeBg, 0.0f);
            cui_draw_text(ui, CUI_FONT_MEDIUM, 9.5f, (cui_vec2){br.x + 4.5f, br.y + 2.5f}, badgeTxt, btxt, -1);
        }

        const char *nm = d->layouts.items[li].builtin ? wada_tr(d->layouts.items[li].name) : d->layouts.items[li].name;
        cui_draw_text(ui, CUI_FONT_BODY, 11.0f, (cui_vec2){cx + 2.0f, cy + cardH + 6.0f}, labelCol, nm, -1);
    }
}

static void draw_zone_label(cui_ctx *ui, cui_rect zr, const snap_zone *z, bool light) {
    char lbl[48];
    snprintf(lbl, sizeof lbl, "%s · %d×%d", z->id, z->w, z->h);
    cui_color tc = light ? snap_rgba(24, 34, 52, 235) : snap_rgba(236, 242, 252, 240);
    if (zr.w >= 54.0f && zr.h >= 24.0f) {
        cui_draw_text(ui, CUI_FONT_BODY, 11.5f, (cui_vec2){zr.x + 8.0f, zr.y + 7.0f}, tc, lbl, -1);
    }
}

void snap_paint_grid_canvas(cui_ctx *ui, cui_rect r, void *user) {
    const snap_grid_canvas_data *d = (const snap_grid_canvas_data *)user;
    if (!d) return;

    cui_color bg = d->light_theme ? snap_rgba(245, 247, 250, 255) : snap_rgba(22, 24, 30, 255);
    cui_color border = d->light_theme ? snap_rgba(210, 216, 226, 255) : snap_rgba(52, 57, 68, 255);
    cui_color gridLine = d->light_theme ? snap_rgba(226, 231, 240, 255) : snap_rgba(36, 40, 49, 255);
    cui_color majorLine = d->light_theme ? snap_rgba(212, 219, 230, 255) : snap_rgba(46, 51, 63, 255);

    cui_draw_rect_border(ui, r, snap_corners(12.0f), bg, border, 1.0f);

    float pad = 12.0f;
    float gx = r.x + pad;
    float gy = r.y + pad;
    float gw = r.w - pad * 2.0f;
    float gh = r.h - pad * 2.0f;
    float cw = gw / (float)SNAP_GRID_SIZE;
    float ch = gh / (float)SNAP_GRID_SIZE;

    for (int i = 1; i < SNAP_GRID_SIZE; i++) {
        cui_color lc = (i % 3 == 0) ? majorLine : gridLine;
        cui_draw_line(ui, (cui_vec2){gx + cw * i, gy}, (cui_vec2){gx + cw * i, gy + gh}, 1.0f, lc);
        cui_draw_line(ui, (cui_vec2){gx, gy + ch * i}, (cui_vec2){gx + gw, gy + ch * i}, 1.0f, lc);
    }

    for (int i = 0; i < d->layout.zone_count; i++) {
        const snap_zone *z = &d->layout.zones[i];
        bool is_sel = (i == d->selected_zone);
        bool is_hov = (i == d->hover_zone);
        if (d->has_draft && !d->draft_is_new && is_sel) continue;

        cui_rect zr = {gx + z->x * cw + 3.0f, gy + z->y * ch + 3.0f,
                       z->w * cw - 6.0f, z->h * ch - 6.0f};
        cui_color fill = is_sel
            ? (d->light_theme ? snap_rgba(37, 117, 245, 58) : snap_rgba(72, 152, 255, 76))
            : (is_hov
                ? (d->light_theme ? snap_rgba(148, 163, 184, 72) : snap_rgba(100, 116, 139, 88))
                : (d->light_theme ? snap_rgba(186, 198, 214, 72) : snap_rgba(74, 84, 102, 86)));
        cui_color stroke = is_sel
            ? (d->light_theme ? snap_rgba(29, 104, 236, 255) : snap_rgba(96, 174, 255, 255))
            : (d->light_theme ? snap_rgba(148, 163, 184, 210) : snap_rgba(116, 128, 148, 195));

        cui_draw_rect_border(ui, zr, snap_corners(8.0f), fill, stroke, is_sel ? 2.0f : 1.0f);
        draw_zone_label(ui, zr, z, d->light_theme);

        if (is_sel || is_hov) {
            cui_color grip = is_sel ? stroke : snap_rgba(160, 175, 200, 220);
            float hs = 7.0f;
            cui_draw_rect_border(ui, (cui_rect){zr.x - 1, zr.y - 1, hs, hs}, snap_corners(2.5f), grip, bg, 1.0f);
            cui_draw_rect_border(ui, (cui_rect){zr.x + zr.w - hs + 1, zr.y - 1, hs, hs}, snap_corners(2.5f), grip, bg, 1.0f);
            cui_draw_rect_border(ui, (cui_rect){zr.x - 1, zr.y + zr.h - hs + 1, hs, hs}, snap_corners(2.5f), grip, bg, 1.0f);
            cui_draw_rect_border(ui, (cui_rect){zr.x + zr.w - hs + 1, zr.y + zr.h - hs + 1, hs, hs}, snap_corners(2.5f), grip, bg, 1.0f);

            if (is_hov && d->hover_edges != 0) {
                cui_color eh = snap_rgba(245, 158, 11, 255);
                if (d->hover_edges & SNAP_EDGE_LEFT) {
                    cui_draw_line(ui, (cui_vec2){zr.x + 1, zr.y + 6}, (cui_vec2){zr.x + 1, zr.y + zr.h - 6}, 3.0f, eh);
                }
                if (d->hover_edges & SNAP_EDGE_RIGHT) {
                    cui_draw_line(ui, (cui_vec2){zr.x + zr.w - 1, zr.y + 6}, (cui_vec2){zr.x + zr.w - 1, zr.y + zr.h - 6}, 3.0f, eh);
                }
                if (d->hover_edges & SNAP_EDGE_TOP) {
                    cui_draw_line(ui, (cui_vec2){zr.x + 6, zr.y + 1}, (cui_vec2){zr.x + zr.w - 6, zr.y + 1}, 3.0f, eh);
                }
                if (d->hover_edges & SNAP_EDGE_BOTTOM) {
                    cui_draw_line(ui, (cui_vec2){zr.x + 6, zr.y + zr.h - 1}, (cui_vec2){zr.x + zr.w - 6, zr.y + zr.h - 1}, 3.0f, eh);
                }
            }
        }
    }

    if (d->has_draft) {
        const snap_zone *z = &d->draft_zone;
        cui_rect zr = {gx + z->x * cw + 3.0f, gy + z->y * ch + 3.0f,
                       z->w * cw - 6.0f, z->h * ch - 6.0f};
        cui_color fill = d->draft_valid ? snap_rgba(34, 197, 94, 84) : snap_rgba(239, 68, 68, 92);
        cui_color stroke = d->draft_valid ? snap_rgba(34, 197, 94, 255) : snap_rgba(239, 68, 68, 255);
        cui_draw_rect_border(ui, zr, snap_corners(8.0f), fill, stroke, 2.5f);
        draw_zone_label(ui, zr, z, d->light_theme);
    }
}

int snap_detect_zone_edges(float mx, float my, float cw, float ch, const snap_zone *z) {
    float x0 = z->x * cw;
    float y0 = z->y * ch;
    float x1 = (z->x + z->w) * cw;
    float y1 = (z->y + z->h) * ch;
    if (mx < x0 - 4.0f || mx > x1 + 4.0f || my < y0 - 4.0f || my > y1 + 4.0f) return -1;

    float m_x = fminf(12.0f, (x1 - x0) * 0.28f);
    float m_y = fminf(12.0f, (y1 - y0) * 0.28f);
    int edges = 0;
    if (mx - x0 <= m_x) edges |= SNAP_EDGE_LEFT;
    else if (x1 - mx <= m_x) edges |= SNAP_EDGE_RIGHT;
    if (my - y0 <= m_y) edges |= SNAP_EDGE_TOP;
    else if (y1 - my <= m_y) edges |= SNAP_EDGE_BOTTOM;
    return edges;
}
