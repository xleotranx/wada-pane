#import "snap_settings.h"
#import "snap_agent.h"
#import "snap_cui_view.h"
#import "snap_settings_canvas.h"

#include "snap_layout.h"
#include "wada_i18n.h"
#include "wada_id.h"

#include <cui.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static inline cui_color cui_rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    cui_color c = {r, g, b, a};
    return c;
}

typedef enum snap_grid_drag_mode {
    SNAP_GRID_DRAG_NONE = 0,
    SNAP_GRID_DRAG_MOVE = 1,
    SNAP_GRID_DRAG_RESIZE = 2,
    SNAP_GRID_DRAG_CREATE = 3
} snap_grid_drag_mode;

typedef struct snap_settings_ui_state {
    __unsafe_unretained id<SnapSettingsDataSource> agent;
    int active_tab;
    int selected_layout_idx;
    int selected_zone_idx;

    snap_grid_drag_mode drag_mode;
    int drag_zone_idx;
    int drag_edges;
    int drag_anchor_cx;
    int drag_anchor_cy;
    snap_zone drag_orig;
    snap_zone drag_draft;
    bool drag_draft_valid;

    int hover_zone_idx;
    int hover_edges;

    char rename_buf[SNAP_MAX_NAME_BYTES];
    char rename_for_id[SNAP_MAX_ID_BYTES];
    char group_name_buf[SNAP_MAX_NAME_BYTES];
    char error_banner[192];
} snap_settings_ui_state;

/* ---- Editor Logic Helpers ---- */

static int next_zone_number(const snap_layout *lay) {
    int max_n = lay->zone_count;
    for (int i = 0; i < lay->zone_count; i++) {
        int n = 0;
        if (sscanf(lay->zones[i].id, "z%d", &n) == 1 && n > max_n) max_n = n;
    }
    return max_n + 1;
}

static bool layout_is_in_tray(const snap_tray_config *tray, const char *layout_id) {
    if (!tray || !layout_id) return false;
    for (int s = 0; s < tray->stack_count; s++) {
        for (int k = 0; k < tray->stacks[s].count; k++) {
            if (strcmp(tray->stacks[s].layout_ids[k], layout_id) == 0) return true;
        }
    }
    return false;
}

static void toggle_layout_in_tray(id<SnapSettingsDataSource> agent, const snap_tray_config *curTray, const char *layout_id) {
    snap_tray_config next = *curTray;
    if (layout_is_in_tray(&next, layout_id)) {
        int out_s = 0;
        for (int s = 0; s < next.stack_count; s++) {
            int out_k = 0;
            for (int k = 0; k < next.stacks[s].count; k++) {
                if (strcmp(next.stacks[s].layout_ids[k], layout_id) != 0) {
                    if (out_k != k) {
                        snprintf(next.stacks[s].layout_ids[out_k], SNAP_MAX_ID_BYTES, "%s",
                                 next.stacks[s].layout_ids[k]);
                    }
                    out_k++;
                }
            }
            next.stacks[s].count = out_k;
            if (out_k > 0) {
                if (out_s != s) next.stacks[out_s] = next.stacks[s];
                out_s++;
            }
        }
        if (out_s > 0) {
            next.stack_count = out_s;
            [agent saveTrayConfig:&next errorOut:NULL];
        }
    } else if (next.stack_count < SNAP_MAX_STACKS) {
        next.stacks[next.stack_count].count = 1;
        snprintf(next.stacks[next.stack_count].layout_ids[0], SNAP_MAX_ID_BYTES, "%s", layout_id);
        next.stack_count++;
        if (next.visible_stacks < next.stack_count && next.stack_count <= 8) {
            next.visible_stacks = next.stack_count;
        }
        [agent saveTrayConfig:&next errorOut:NULL];
    }
}

static void apply_quick_template(snap_settings_ui_state *s, const snap_layout *cur, int tpl) {
    snap_layout edited = *cur;
    if (edited.builtin) return;
    edited.zone_count = 0;
    if (tpl == 0) { /* Halves */
        edited.zones[edited.zone_count++] = (snap_zone){"z1", 0, 0, 6, 12};
        edited.zones[edited.zone_count++] = (snap_zone){"z2", 6, 0, 6, 12};
    } else if (tpl == 1) { /* Thirds */
        edited.zones[edited.zone_count++] = (snap_zone){"z1", 0, 0, 4, 12};
        edited.zones[edited.zone_count++] = (snap_zone){"z2", 4, 0, 4, 12};
        edited.zones[edited.zone_count++] = (snap_zone){"z3", 8, 0, 4, 12};
    } else if (tpl == 2) { /* Main + Side (8 + 4 stacked) */
        edited.zones[edited.zone_count++] = (snap_zone){"z1", 0, 0, 8, 12};
        edited.zones[edited.zone_count++] = (snap_zone){"z2", 8, 0, 4, 6};
        edited.zones[edited.zone_count++] = (snap_zone){"z3", 8, 6, 4, 6};
    } else { /* Quarters */
        edited.zones[edited.zone_count++] = (snap_zone){"z1", 0, 0, 6, 6};
        edited.zones[edited.zone_count++] = (snap_zone){"z2", 6, 0, 6, 6};
        edited.zones[edited.zone_count++] = (snap_zone){"z3", 0, 6, 6, 6};
        edited.zones[edited.zone_count++] = (snap_zone){"z4", 6, 6, 6, 6};
    }
    wada_err err;
    wada_err_clear(&err);
    if ([s->agent saveCustomLayout:&edited errorOut:&err]) {
        s->selected_zone_idx = 0;
        s->error_banner[0] = '\0';
    }
}

static void sync_rename_buffer(snap_settings_ui_state *s, const snap_layout *lay) {
    if (!lay) return;
    if (strcmp(s->rename_for_id, lay->id) != 0) {
        snprintf(s->rename_for_id, sizeof s->rename_for_id, "%s", lay->id);
        snprintf(s->rename_buf, sizeof s->rename_buf, "%s", lay->name);
    }
}

/* ---- Tabs ---- */

static void compose_layouts_tab(cui_ctx *ui, snap_settings_ui_state *s, const snap_storage_snapshot *snap) {
    if (s->selected_layout_idx < 0 || s->selected_layout_idx >= snap->layouts.count) {
        s->selected_layout_idx = 0;
    }
    const snap_layout *cur = &snap->layouts.items[s->selected_layout_idx];
    if (s->selected_zone_idx < 0 || s->selected_zone_idx >= cur->zone_count) {
        s->selected_zone_idx = 0;
    }
    sync_rename_buffer(s, cur);

    cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 16) {
        /* Left sidebar: visual thumbnail cards */
        cui_column(ui, .width = CUI_PX(224), .height = CUI_FILL, .gap = 8, .scroll_y = true) {
            cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_BETWEEN, .align = CUI_ALIGN_CENTER) {
                cui_label(ui, wada_tr("Layouts"));
                if (cui_button(ui, wada_tr("New Layout"), .icon = CUI_ICON_PLUS,
                               .variant = CUI_BUTTON_PRIMARY, .size = CUI_SIZE_SM)) {
                    wada_err err;
                    wada_err_clear(&err);
                    if (![s->agent duplicateLayout:SNAP_BUILTIN_SPLIT_ID newName:"Custom Layout" errorOut:&err]) {
                        snprintf(s->error_banner, sizeof s->error_banner, "%s", wada_err_msg(&err));
                    } else {
                        s->error_banner[0] = '\0';
                        s->selected_layout_idx = [s->agent snapshot]->layouts.count - 1;
                    }
                }
            }

            for (int i = 0; i < snap->layouts.count; i++) {
                const snap_layout *lay = &snap->layouts.items[i];
                snap_thumb_data td;
                td.layout = *lay;
                td.selected = (i == s->selected_layout_idx);
                td.in_tray = layout_is_in_tray(&snap->tray, lay->id);
                td.light_theme = snap->prefs.light_theme;

                char cid[96];
                snprintf(cid, sizeof cid, "thumb_%s", lay->id);
                cui_canvas_result tres = cui_canvas(ui, cid, CUI_FILL, CUI_PX(54),
                                                    snap_paint_sidebar_thumb, &td, sizeof td);
                if (tres.clicked) {
                    s->selected_layout_idx = i;
                    s->selected_zone_idx = 0;
                    s->drag_mode = SNAP_GRID_DRAG_NONE;
                    s->error_banner[0] = '\0';
                }
            }
        }

        /* Right editor workspace */
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 12) {
            /* Action header row */
            cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_BETWEEN, .align = CUI_ALIGN_CENTER, .gap = 8) {
                cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER) {
                    if (!cur->builtin) {
                        int flags = cui_input(ui, "##lay_name", s->rename_buf, sizeof s->rename_buf,
                                              .width = CUI_PX(210), .size = CUI_SIZE_SM);
                        if ((flags & CUI_SUBMITTED) ||
                            cui_button(ui, wada_tr("Rename"), .variant = CUI_BUTTON_SECONDARY, .size = CUI_SIZE_SM)) {
                            snap_layout edited = *cur;
                            snprintf(edited.name, sizeof edited.name, "%s", s->rename_buf);
                            wada_err err;
                            wada_err_clear(&err);
                            if (![s->agent saveCustomLayout:&edited errorOut:&err]) {
                                snprintf(s->error_banner, sizeof s->error_banner, "%s", wada_err_msg(&err));
                            } else {
                                s->error_banner[0] = '\0';
                            }
                        }
                    } else {
                        cui_heading(ui, wada_tr(cur->name), 3);
                        cui_badge(ui, wada_tr("Built-in"));
                    }
                }

                cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER) {
                    bool inTray = layout_is_in_tray(&snap->tray, cur->id);
                    if (cui_button(ui, wada_tr(inTray ? "In Tray" : "Add to Tray"),
                                   .icon = inTray ? CUI_ICON_CHECK : CUI_ICON_PLUS,
                                   .variant = inTray ? CUI_BUTTON_SECONDARY : CUI_BUTTON_PRIMARY,
                                   .size = CUI_SIZE_SM)) {
                        toggle_layout_in_tray(s->agent, &snap->tray, cur->id);
                    }
                    if (cui_button(ui, wada_tr("Duplicate"), .icon = CUI_ICON_COPY,
                                   .variant = CUI_BUTTON_SECONDARY, .size = CUI_SIZE_SM)) {
                        char dupName[SNAP_MAX_NAME_BYTES];
                        snprintf(dupName, sizeof dupName, "%s Copy", cur->name);
                        wada_err err;
                        wada_err_clear(&err);
                        if ([s->agent duplicateLayout:cur->id newName:dupName errorOut:&err]) {
                            s->selected_layout_idx = [s->agent snapshot]->layouts.count - 1;
                            s->error_banner[0] = '\0';
                        } else {
                            snprintf(s->error_banner, sizeof s->error_banner, "%s", wada_err_msg(&err));
                        }
                    }
                    if (!cur->builtin) {
                        if (cui_icon_button_ex(ui, CUI_ICON_TRASH_2,
                                               &(cui_button_opts){.variant = CUI_BUTTON_GHOST,
                                                                  .size = CUI_SIZE_SM,
                                                                  .tooltip = wada_tr("Delete")})) {
                            wada_err err;
                            wada_err_clear(&err);
                            if ([s->agent deleteLayout:cur->id errorOut:&err]) {
                                s->selected_layout_idx = 0;
                                s->selected_zone_idx = 0;
                                s->error_banner[0] = '\0';
                                return;
                            }
                        }
                    }
                }
            }

            /* Quick template starter bar for custom layouts */
            if (!cur->builtin) {
                cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER) {
                    cui_muted(ui, wada_tr("Quick Templates:"));
                    if (cui_button(ui, wada_tr("Halves"), .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM)) apply_quick_template(s, cur, 0);
                    if (cui_button(ui, wada_tr("Thirds"), .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM)) apply_quick_template(s, cur, 1);
                    if (cui_button(ui, wada_tr("Main + Side"), .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM)) apply_quick_template(s, cur, 2);
                    if (cui_button(ui, wada_tr("Quarters"), .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM)) apply_quick_template(s, cur, 3);
                }
            } else {
                cui_muted(ui, wada_tr("Dragging a built-in layout automatically creates an editable copy."));
            }

            if (s->error_banner[0]) {
                cui_text(ui, s->error_banner, .color = cui_rgba(235, 75, 75, 255));
            }

            /* Hero 12x12 visual canvas */
            snap_grid_canvas_data cd;
            cd.layout = *cur;
            cd.selected_zone = s->selected_zone_idx;
            cd.hover_zone = s->hover_zone_idx;
            cd.hover_edges = s->hover_edges;
            cd.has_draft = (s->drag_mode != SNAP_GRID_DRAG_NONE);
            cd.draft_is_new = (s->drag_mode == SNAP_GRID_DRAG_CREATE);
            cd.draft_zone = s->drag_draft;
            cd.draft_valid = s->drag_draft_valid;
            cd.light_theme = snap->prefs.light_theme;

            cui_canvas_result cres = cui_canvas(ui, "snap_grid_canvas",
                                                CUI_FILL, CUI_PX(316),
                                                snap_paint_grid_canvas, &cd, sizeof cd);

            float pad = 12.0f;
            float gw = cres.rect.w - pad * 2.0f;
            float gh = cres.rect.h - pad * 2.0f;
            float cw = (gw > 12.0f) ? (gw / (float)SNAP_GRID_SIZE) : 1.0f;
            float ch = (gh > 12.0f) ? (gh / (float)SNAP_GRID_SIZE) : 1.0f;
            float mx = cres.mouse.x - pad;
            float my = cres.mouse.y - pad;

            int cell_x = (int)floorf(mx / cw);
            int cell_y = (int)floorf(my / ch);
            if (cell_x < 0) cell_x = 0;
            if (cell_x >= SNAP_GRID_SIZE) cell_x = SNAP_GRID_SIZE - 1;
            if (cell_y < 0) cell_y = 0;
            if (cell_y >= SNAP_GRID_SIZE) cell_y = SNAP_GRID_SIZE - 1;

            s->hover_zone_idx = -1;
            s->hover_edges = 0;
            if (cres.hovered && s->drag_mode == SNAP_GRID_DRAG_NONE && gw > 12.0f && gh > 12.0f) {
                for (int i = 0; i < cur->zone_count; i++) {
                    int edges = snap_detect_zone_edges(mx, my, cw, ch, &cur->zones[i]);
                    if (edges >= 0) {
                        s->hover_zone_idx = i;
                        s->hover_edges = edges;
                        break;
                    }
                }
            }

            if (cres.pressed && s->drag_mode == SNAP_GRID_DRAG_NONE && gw > 12.0f && gh > 12.0f) {
                int hit_i = -1, hit_edges = 0;
                for (int i = 0; i < cur->zone_count; i++) {
                    int edges = snap_detect_zone_edges(mx, my, cw, ch, &cur->zones[i]);
                    if (edges >= 0) { hit_i = i; hit_edges = edges; break; }
                }

                if (cur->builtin) {
                    char copyName[SNAP_MAX_NAME_BYTES];
                    snprintf(copyName, sizeof copyName, "%s Custom", cur->name);
                    wada_err dupErr;
                    wada_err_clear(&dupErr);
                    if ([s->agent duplicateLayout:cur->id newName:copyName errorOut:&dupErr]) {
                        snap = [s->agent snapshot];
                        s->selected_layout_idx = snap->layouts.count - 1;
                        cur = &snap->layouts.items[s->selected_layout_idx];
                        sync_rename_buffer(s, cur);
                        s->error_banner[0] = '\0';
                    }
                }

                if (!cur->builtin) {
                    if (hit_i >= 0) {
                        s->selected_zone_idx = hit_i;
                        s->drag_zone_idx = hit_i;
                        s->drag_edges = hit_edges;
                        s->drag_mode = (hit_edges != 0) ? SNAP_GRID_DRAG_RESIZE : SNAP_GRID_DRAG_MOVE;
                        s->drag_anchor_cx = cell_x;
                        s->drag_anchor_cy = cell_y;
                        s->drag_orig = cur->zones[hit_i];
                        s->drag_draft = cur->zones[hit_i];
                        s->drag_draft_valid = true;
                    } else {
                        s->drag_mode = SNAP_GRID_DRAG_CREATE;
                        s->drag_zone_idx = -1;
                        s->drag_anchor_cx = cell_x;
                        s->drag_anchor_cy = cell_y;
                        memset(&s->drag_draft, 0, sizeof s->drag_draft);
                        snprintf(s->drag_draft.id, sizeof s->drag_draft.id, "z%d", next_zone_number(cur));
                        s->drag_draft.x = cell_x;
                        s->drag_draft.y = cell_y;
                        s->drag_draft.w = 1;
                        s->drag_draft.h = 1;
                        snap_layout test_lay = *cur;
                        s->drag_draft_valid = (snap_layout_add_zone(&test_lay, &s->drag_draft, NULL) == WADA_OK);
                    }
                }
            } else if (cres.pressed && s->drag_mode != SNAP_GRID_DRAG_NONE && !cur->builtin) {
                snap_zone draft = s->drag_orig;
                if (s->drag_mode == SNAP_GRID_DRAG_MOVE) {
                    int nx = s->drag_orig.x + (cell_x - s->drag_anchor_cx);
                    int ny = s->drag_orig.y + (cell_y - s->drag_anchor_cy);
                    if (nx < 0) nx = 0;
                    if (ny < 0) ny = 0;
                    if (nx + draft.w > SNAP_GRID_SIZE) nx = SNAP_GRID_SIZE - draft.w;
                    if (ny + draft.h > SNAP_GRID_SIZE) ny = SNAP_GRID_SIZE - draft.h;
                    draft.x = nx; draft.y = ny;
                } else if (s->drag_mode == SNAP_GRID_DRAG_RESIZE) {
                    int x0 = s->drag_orig.x, y0 = s->drag_orig.y;
                    int x1 = x0 + s->drag_orig.w, y1 = y0 + s->drag_orig.h;
                    int edge_x = (int)llroundf(mx / cw);
                    int edge_y = (int)llroundf(my / ch);
                    if (edge_x < 0) edge_x = 0;
                    if (edge_x > SNAP_GRID_SIZE) edge_x = SNAP_GRID_SIZE;
                    if (edge_y < 0) edge_y = 0;
                    if (edge_y > SNAP_GRID_SIZE) edge_y = SNAP_GRID_SIZE;
                    if (s->drag_edges & SNAP_EDGE_LEFT) { x0 = edge_x; if (x0 >= x1) x0 = x1 - 1; }
                    if (s->drag_edges & SNAP_EDGE_RIGHT) { x1 = edge_x; if (x1 <= x0) x1 = x0 + 1; }
                    if (s->drag_edges & SNAP_EDGE_TOP) { y0 = edge_y; if (y0 >= y1) y0 = y1 - 1; }
                    if (s->drag_edges & SNAP_EDGE_BOTTOM) { y1 = edge_y; if (y1 <= y0) y1 = y0 + 1; }
                    draft.x = x0; draft.y = y0; draft.w = x1 - x0; draft.h = y1 - y0;
                } else if (s->drag_mode == SNAP_GRID_DRAG_CREATE) {
                    draft = s->drag_draft;
                    int x0 = (cell_x < s->drag_anchor_cx) ? cell_x : s->drag_anchor_cx;
                    int y0 = (cell_y < s->drag_anchor_cy) ? cell_y : s->drag_anchor_cy;
                    int x1 = ((cell_x > s->drag_anchor_cx) ? cell_x : s->drag_anchor_cx) + 1;
                    int y1 = ((cell_y > s->drag_anchor_cy) ? cell_y : s->drag_anchor_cy) + 1;
                    draft.x = x0; draft.y = y0; draft.w = x1 - x0; draft.h = y1 - y0;
                }
                s->drag_draft = draft;
                snap_layout test_lay = *cur;
                s->drag_draft_valid = (s->drag_mode == SNAP_GRID_DRAG_CREATE)
                    ? (snap_layout_add_zone(&test_lay, &draft, NULL) == WADA_OK)
                    : (snap_layout_update_zone(&test_lay, s->drag_zone_idx, &draft, NULL) == WADA_OK);
            } else if (!cres.pressed && s->drag_mode != SNAP_GRID_DRAG_NONE) {
                if (s->drag_draft_valid && !cur->builtin) {
                    snap_layout edited = *cur;
                    wada_err err;
                    wada_err_clear(&err);
                    wada_status st = (s->drag_mode == SNAP_GRID_DRAG_CREATE)
                        ? snap_layout_add_zone(&edited, &s->drag_draft, &err)
                        : snap_layout_update_zone(&edited, s->drag_zone_idx, &s->drag_draft, &err);
                    if (st == WADA_OK && [s->agent saveCustomLayout:&edited errorOut:&err]) {
                        if (s->drag_mode == SNAP_GRID_DRAG_CREATE) s->selected_zone_idx = edited.zone_count - 1;
                        s->error_banner[0] = '\0';
                    }
                } else {
                    snprintf(s->error_banner, sizeof s->error_banner, "%s",
                             wada_tr("Invalid zone placement (overlaps or out of 12×12 grid)"));
                }
                s->drag_mode = SNAP_GRID_DRAG_NONE;
            }

            /* Calm compact inspector bar */
            if (!cur->builtin && cur->zone_count > 0) {
                const snap_zone *sz = &cur->zones[s->selected_zone_idx];
                cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_BETWEEN, .align = CUI_ALIGN_CENTER) {
                    char zinfo[96];
                    snprintf(zinfo, sizeof zinfo, "%s  ·  X:%d  Y:%d  W:%d  H:%d",
                             sz->id, sz->x, sz->y, sz->w, sz->h);
                    cui_muted(ui, zinfo);

                    cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER) {
                        if (cur->zone_count > 1 &&
                            cui_button(ui, wada_tr("Delete Zone"), .icon = CUI_ICON_TRASH_2,
                                       .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM)) {
                            snap_layout edited = *cur;
                            if (snap_layout_remove_zone(&edited, s->selected_zone_idx, NULL) == WADA_OK) {
                                [s->agent saveCustomLayout:&edited errorOut:NULL];
                                if (s->selected_zone_idx >= edited.zone_count) s->selected_zone_idx = edited.zone_count - 1;
                            }
                        }
                    }
                }
            }
            cui_muted(ui, wada_tr("Drag zone to move • Drag edges/corners to resize • Drag empty grid to create"));
        }
    }
}

static void compose_tray_tab(cui_ctx *ui, snap_settings_ui_state *s, const snap_storage_snapshot *snap) {
    snap_tray_config tray = snap->tray;
    bool changed = false;

    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 14, .scroll_y = true) {
        /* Visual tray preview card */
        snap_tray_preview_data pv;
        pv.layouts = snap->layouts;
        pv.tray = tray;
        pv.light_theme = snap->prefs.light_theme;
        cui_canvas(ui, "tray_visual_preview", CUI_FILL, CUI_PX(126), snap_paint_tray_preview_canvas, &pv, sizeof pv);

        cui_row(ui, .width = CUI_FILL, .gap = 16, .align = CUI_ALIGN_START) {
            /* Left card: geometry sliders */
            cui_card(ui, .width = CUI_FILL, .pad = 16, .gap = 12) {
                cui_label(ui, wada_tr("Tray Placement"));

                float vfrac = (float)tray.vertical_fraction * 100.0f;
                if (cui_slider(ui, wada_tr("Vertical Position"), &vfrac, 2.0f, 80.0f,
                               .show_value = true, .format = "%.0f%%")) {
                    tray.vertical_fraction = (double)vfrac / 100.0;
                    changed = true;
                }

                float gap = (float)tray.gap_px;
                if (cui_slider(ui, wada_tr("Window Gap (px)"), &gap, 0.0f, 32.0f,
                               .show_value = true, .format = "%.0f px")) {
                    tray.gap_px = floor((double)gap + 0.5);
                    changed = true;
                }

                float dwell = (float)tray.dwell_ms;
                if (cui_slider(ui, wada_tr("Stack Dwell (ms)"), &dwell, 150.0f, 1200.0f,
                               .show_value = true, .format = "%.0f ms")) {
                    tray.dwell_ms = (int)llround(dwell);
                    changed = true;
                }

                bool preview = [s->agent isTrayPreviewVisible];
                if (cui_switch(ui, wada_tr("Preview Tray on Desktop"), &preview)) {
                    [s->agent setTrayPreviewVisible:preview];
                }
            }

            /* Right card: stack order & rear stacking */
            cui_card(ui, .width = CUI_FILL, .pad = 16, .gap = 10) {
                cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_BETWEEN, .align = CUI_ALIGN_CENTER) {
                    cui_label(ui, wada_tr("Tray Stacks"));
                    if (cui_button(ui, wada_tr("Add Stack"), .icon = CUI_ICON_PLUS,
                                   .variant = CUI_BUTTON_SECONDARY, .size = CUI_SIZE_SM)) {
                        if (tray.stack_count < SNAP_MAX_STACKS) {
                            tray.stacks[tray.stack_count].count = 1;
                            snprintf(tray.stacks[tray.stack_count].layout_ids[0], SNAP_MAX_ID_BYTES,
                                     "%s", SNAP_BUILTIN_FILL_ID);
                            tray.stack_count++;
                            if (tray.visible_stacks < tray.stack_count && tray.stack_count <= 8) {
                                tray.visible_stacks = tray.stack_count;
                            }
                            changed = true;
                        }
                    }
                }

                for (int st = 0; st < tray.stack_count; st++) {
                    char row_label[220];
                    snprintf(row_label, sizeof row_label, "%d. ", st + 1);
                    for (int k = 0; k < tray.stacks[st].count; k++) {
                        int li = snap_layout_find(&snap->layouts, tray.stacks[st].layout_ids[k]);
                        const char *lname = (li >= 0)
                            ? (snap->layouts.items[li].builtin ? wada_tr(snap->layouts.items[li].name)
                                                               : snap->layouts.items[li].name)
                            : tray.stacks[st].layout_ids[k];
                        strncat(row_label, lname, sizeof(row_label) - strlen(row_label) - 1);
                        if (k + 1 < tray.stacks[st].count) {
                            strncat(row_label, " / ", sizeof(row_label) - strlen(row_label) - 1);
                        }
                    }

                    cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_BETWEEN, .align = CUI_ALIGN_CENTER) {
                        cui_text(ui, row_label, .nowrap = true);
                        cui_row(ui, .gap = 4) {
                            char id_up[32], id_dn[32], id_add[32], id_rm[32];
                            snprintf(id_up, sizeof id_up, "%s##su%d", CUI_ICON_ARROW_UP, st);
                            snprintf(id_dn, sizeof id_dn, "%s##sd%d", CUI_ICON_ARROW_DOWN, st);
                            snprintf(id_add, sizeof id_add, "+##sa%d", st);
                            snprintf(id_rm, sizeof id_rm, "%s##sr%d", CUI_ICON_X, st);
                            if (st > 0 && cui_button(ui, id_up, .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM)) {
                                snap_tray_stack tmp = tray.stacks[st - 1];
                                tray.stacks[st - 1] = tray.stacks[st];
                                tray.stacks[st] = tmp;
                                changed = true;
                            }
                            if (st + 1 < tray.stack_count &&
                                cui_button(ui, id_dn, .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM)) {
                                snap_tray_stack tmp = tray.stacks[st + 1];
                                tray.stacks[st + 1] = tray.stacks[st];
                                tray.stacks[st] = tmp;
                                changed = true;
                            }
                            if (tray.stacks[st].count < SNAP_MAX_STACK_ITEMS && snap->layouts.count > 0 &&
                                cui_button(ui, id_add, .variant = CUI_BUTTON_SECONDARY, .size = CUI_SIZE_SM)) {
                                int next_li = tray.stacks[st].count % snap->layouts.count;
                                snprintf(tray.stacks[st].layout_ids[tray.stacks[st].count], SNAP_MAX_ID_BYTES,
                                         "%s", snap->layouts.items[next_li].id);
                                tray.stacks[st].count++;
                                changed = true;
                            }
                            if (tray.stack_count > 1 &&
                                cui_button(ui, id_rm, .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM)) {
                                for (int j = st; j + 1 < tray.stack_count; j++) tray.stacks[j] = tray.stacks[j + 1];
                                tray.stack_count--;
                                changed = true;
                                break;
                            }
                        }
                    }
                }
            }
        }
    }

    if (changed) {
        [s->agent saveTrayConfig:&tray errorOut:NULL];
    }
}

static void compose_groups_tab(cui_ctx *ui, snap_settings_ui_state *s, const snap_storage_snapshot *snap) {
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 14) {
        cui_card(ui, .width = CUI_FILL, .pad = 16, .gap = 10) {
            cui_label(ui, wada_tr("Window Groups"));
            cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER) {
                cui_input(ui, "##group_name", s->group_name_buf, sizeof s->group_name_buf,
                          .placeholder = wada_tr("Group Name"), .width = CUI_PX(280));
                if (cui_button(ui, wada_tr("Capture Current Windows"), .icon = CUI_ICON_SAVE,
                               .variant = CUI_BUTTON_PRIMARY)) {
                    const char *name = s->group_name_buf[0] ? s->group_name_buf : "Workspace";
                    [s->agent captureGroupWithName:name];
                    s->group_name_buf[0] = '\0';
                }
            }
        }

        cui_card(ui, .width = CUI_FILL, .height = CUI_FILL, .pad = 16, .gap = 10) {
            if (snap->groups.count == 0) {
                cui_muted(ui, wada_tr("No Saved Groups"));
            } else {
                for (int i = 0; i < snap->groups.count; i++) {
                    const snap_group *g = &snap->groups.items[i];
                    char label[180];
                    snprintf(label, sizeof label, "%s  ·  %d windows", g->name, g->window_count);
                    char btn_res[64], btn_del[64];
                    snprintf(btn_res, sizeof btn_res, "%s##gr_%s", wada_tr("Restore"), g->id);
                    snprintf(btn_del, sizeof btn_del, "%s##gd_%s", wada_tr("Remove"), g->id);
                    cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_BETWEEN, .align = CUI_ALIGN_CENTER) {
                        cui_text(ui, label);
                        cui_row(ui, .gap = 6) {
                            if (cui_button(ui, btn_res, .icon = CUI_ICON_PLAY,
                                           .variant = CUI_BUTTON_PRIMARY, .size = CUI_SIZE_SM)) {
                                [s->agent restoreGroupWithId:g->id];
                            }
                            if (cui_button(ui, btn_del, .icon = CUI_ICON_TRASH_2,
                                           .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM)) {
                                [s->agent deleteGroupWithId:g->id];
                            }
                        }
                    }
                }
            }
        }
    }
}

static void compose_general_tab(cui_ctx *ui, snap_settings_ui_state *s, const snap_storage_snapshot *snap) {
    BOOL trusted = [s->agent isAccessibilityTrusted];
    BOOL monitoring = [s->agent isEventMonitorRunning];
    snap_login_status loginSt = [s->agent loginItemStatus];

    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 14, .scroll_y = true) {
        cui_card(ui, .width = CUI_FILL, .pad = 16, .gap = 10) {
            cui_label(ui, wada_tr("Permissions & Monitoring"));
            cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_BETWEEN, .align = CUI_ALIGN_CENTER) {
                cui_text(ui, wada_tr("Accessibility Permission"));
                cui_badge(ui, wada_tr(trusted ? "Granted" : "Not Granted"),
                          .tone = trusted ? CUI_TONE_SUCCESS : CUI_TONE_WARNING);
            }
            cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_BETWEEN, .align = CUI_ALIGN_CENTER) {
                cui_text(ui, wada_tr("Event Monitor"));
                const char *mstatus = snap->prefs.paused
                    ? wada_tr("Paused")
                    : (monitoring ? wada_tr("Active")
                                  : wada_tr("Unavailable (check Accessibility / Input Monitoring)"));
                cui_badge(ui, mstatus, .tone = monitoring ? CUI_TONE_SUCCESS : CUI_TONE_NEUTRAL);
            }
            cui_row(ui, .gap = 8) {
                if (!trusted) {
                    if (cui_button(ui, wada_tr("Request Accessibility Access"), .variant = CUI_BUTTON_PRIMARY, .size = CUI_SIZE_SM)) {
                        [s->agent requestAccessibilityPrompt];
                    }
                    if (cui_button(ui, wada_tr("Open System Settings"), .variant = CUI_BUTTON_SECONDARY, .size = CUI_SIZE_SM)) {
                        [s->agent openAccessibilitySettings];
                    }
                }
                if (cui_button(ui, wada_tr("Recheck Permissions"), .icon = CUI_ICON_REFRESH_CW,
                               .variant = CUI_BUTTON_SECONDARY, .size = CUI_SIZE_SM)) {
                    [s->agent recheckPermissions];
                }
            }
        }

        cui_card(ui, .width = CUI_FILL, .pad = 16, .gap = 12) {
            cui_label(ui, wada_tr("Appearance & System"));
            cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_BETWEEN, .align = CUI_ALIGN_CENTER) {
                cui_text(ui, wada_tr("Theme"));
                cui_row(ui, .gap = 6) {
                    if (cui_button(ui, wada_tr("Dark"), .icon = CUI_ICON_MOON,
                                   .variant = !snap->prefs.light_theme ? CUI_BUTTON_PRIMARY : CUI_BUTTON_SECONDARY,
                                   .size = CUI_SIZE_SM)) {
                        [s->agent setLightTheme:NO];
                    }
                    if (cui_button(ui, wada_tr("Light"), .icon = CUI_ICON_SUN,
                                   .variant = snap->prefs.light_theme ? CUI_BUTTON_PRIMARY : CUI_BUTTON_SECONDARY,
                                   .size = CUI_SIZE_SM)) {
                        [s->agent setLightTheme:YES];
                    }
                }
            }
            cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_BETWEEN, .align = CUI_ALIGN_CENTER) {
                cui_text(ui, wada_tr("Language"));
                bool is_vi = (strcmp(snap->prefs.lang, "vi") == 0);
                cui_row(ui, .gap = 6) {
                    if (cui_button(ui, "English",
                                   .variant = !is_vi ? CUI_BUTTON_PRIMARY : CUI_BUTTON_SECONDARY,
                                   .size = CUI_SIZE_SM)) {
                        [s->agent setLanguageCode:"en"];
                    }
                    if (cui_button(ui, "Tiếng Việt",
                                   .variant = is_vi ? CUI_BUTTON_PRIMARY : CUI_BUTTON_SECONDARY,
                                   .size = CUI_SIZE_SM)) {
                        [s->agent setLanguageCode:"vi"];
                    }
                }
            }
            bool loginOn = (loginSt == SNAP_LOGIN_ENABLED);
            cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_BETWEEN, .align = CUI_ALIGN_CENTER) {
                if (cui_switch(ui, wada_tr("Launch at Login"), &loginOn)) {
                    [s->agent setLoginItemEnabled:loginOn];
                }
                const char *ltext = (loginSt == SNAP_LOGIN_ENABLED)
                    ? wada_tr("Enabled")
                    : (loginSt == SNAP_LOGIN_PENDING ? wada_tr("Pending Approval") : wada_tr("Disabled"));
                cui_badge(ui, ltext);
            }
        }

        cui_card(ui, .width = CUI_FILL, .pad = 16, .gap = 10) {
            cui_label(ui, wada_tr("Backup & Transfer"));
            cui_row(ui, .gap = 8) {
                if (cui_button(ui, wada_tr("Export Config…"), .icon = CUI_ICON_UPLOAD,
                               .variant = CUI_BUTTON_SECONDARY, .size = CUI_SIZE_SM)) {
                    [s->agent exportConfigInteractive];
                }
                if (cui_button(ui, wada_tr("Import Config…"), .icon = CUI_ICON_DOWNLOAD,
                               .variant = CUI_BUTTON_SECONDARY, .size = CUI_SIZE_SM)) {
                    [s->agent importConfigInteractive];
                }
            }
            if (snap->incompatible_version && snap->diagnostic[0]) {
                cui_text(ui, snap->diagnostic, .color = cui_rgba(235, 75, 75, 255));
            }
        }
    }
}

static void settings_compose(cui_ctx *ui, void *user) {
    snap_settings_ui_state *s = (snap_settings_ui_state *)user;
    if (!s || !s->agent) return;
    const snap_storage_snapshot *snap = [s->agent snapshot];
    if (!snap) return;

    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad = 20, .gap = 16) {
        /* Top segmented navigation bar */
        cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_BETWEEN, .align = CUI_ALIGN_CENTER) {
            const char *tabs[4] = {
                wada_tr("Layouts"),
                wada_tr("Tray"),
                wada_tr("Window Groups"),
                wada_tr("General")
            };
            const char *icons[4] = {
                CUI_ICON_LAYOUT_DASHBOARD,
                CUI_ICON_LAYERS,
                CUI_ICON_MONITOR,
                CUI_ICON_SETTINGS
            };
            if (cui_segmented_ex(ui, "snap_nav", tabs, 4, &s->active_tab,
                                 &(cui_segmented_opts){.size = CUI_SIZE_MD, .icons = icons})) {
                s->error_banner[0] = '\0';
            }

            const char *status = [s->agent lastStatusMessage];
            if (status && status[0]) {
                cui_muted(ui, status);
            }
        }

        switch (s->active_tab) {
            case SNAP_SETTINGS_TAB_LAYOUTS: compose_layouts_tab(ui, s, snap); break;
            case SNAP_SETTINGS_TAB_TRAY: compose_tray_tab(ui, s, snap); break;
            case SNAP_SETTINGS_TAB_GROUPS: compose_groups_tab(ui, s, snap); break;
            default: compose_general_tab(ui, s, snap); break;
        }
    }
}

@implementation SnapSettingsController {
    __weak SnapAgent *_agent;
    NSWindow *_window;
    SnapCuiView *_cuiView;
    snap_settings_ui_state _uiState;
}

- (instancetype)initWithAgent:(SnapAgent *)agent {
    self = [super init];
    if (!self) return nil;
    _agent = agent;
    memset(&_uiState, 0, sizeof _uiState);
    _uiState.agent = agent;
    return self;
}

- (void)applyWindowAppearance:(BOOL)light {
    if (!_window) return;
    _window.appearance = [NSAppearance appearanceNamed:(light ? NSAppearanceNameAqua : NSAppearanceNameDarkAqua)];
}

- (void)showOnTab:(int)tabIndex {
    _uiState.active_tab = tabIndex;
    _uiState.agent = _agent;

    if (!_window) {
        NSRect rect = NSMakeRect(0, 0, 900, 620);
        _window = [[NSWindow alloc]
            initWithContentRect:rect
                      styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                 NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                        backing:NSBackingStoreBuffered
                          defer:NO];
        _window.title = [NSString stringWithUTF8String:wada_tr("Wada Snap")];
        _window.minSize = NSMakeSize(780, 540);
        _window.releasedWhenClosed = NO;
        _window.delegate = self;
        [_window center];

        BOOL light = _agent ? [_agent snapshot]->prefs.light_theme : NO;
        [self applyWindowAppearance:light];
        _cuiView = [[SnapCuiView alloc] initWithFrame:rect
                                           lightTheme:light
                                            composeFn:settings_compose
                                             userData:&_uiState];
        _cuiView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        _window.contentView = _cuiView;
    }

    [_window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    [_cuiView requestRedraw];
}

- (void)reloadFromAgent {
    if (!_window || !_cuiView || !_agent) return;
    BOOL light = [_agent snapshot]->prefs.light_theme;
    [self applyWindowAppearance:light];
    [_cuiView setLightTheme:light];
    [_cuiView requestRedraw];
}

- (void)closeAndRelease {
    if (_cuiView) {
        [_cuiView shutdown];
        _cuiView = nil;
    }
    if (_window) {
        _window.delegate = nil;
        [_window orderOut:nil];
        _window = nil;
    }
}

- (void)windowWillClose:(NSNotification *)notification {
    (void)notification;
    [self closeAndRelease];
    [_agent settingsDidClose];
}

@end

/* ---- Offscreen Screenshot Helper (exact CUI software renderer output) ---- */

@interface SnapPreviewAgentStub : NSObject <SnapSettingsDataSource> {
    snap_storage_snapshot _snap;
}
@end

@implementation SnapPreviewAgentStub
- (instancetype)initWithLight:(BOOL)light {
    self = [super init];
    if (!self) return nil;
    memset(&_snap, 0, sizeof _snap);
    snap_layout_set_init_defaults(&_snap.layouts);
    snap_tray_config_init_defaults(&_snap.tray);
    _snap.prefs.light_theme = light;
    snprintf(_snap.prefs.lang, sizeof _snap.prefs.lang, "en");

    snap_layout custom;
    memset(&custom, 0, sizeof custom);
    snprintf(custom.id, sizeof custom.id, "custom.dev");
    snprintf(custom.name, sizeof custom.name, "Dev Workspace");
    custom.zone_count = 3;
    custom.zones[0] = (snap_zone){"z1", 0, 0, 8, 12};
    custom.zones[1] = (snap_zone){"z2", 8, 0, 4, 6};
    custom.zones[2] = (snap_zone){"z3", 8, 6, 4, 6};
    snap_layout_set_upsert(&_snap.layouts, &custom, NULL);

    _snap.tray.stacks[2].count = 1;
    snprintf(_snap.tray.stacks[2].layout_ids[0], SNAP_MAX_ID_BYTES, "custom.dev");
    _snap.tray.stack_count = 3;
    return self;
}
- (const snap_storage_snapshot *)snapshot { return &_snap; }
- (BOOL)isAccessibilityTrusted { return YES; }
- (BOOL)isEventMonitorRunning { return YES; }
- (snap_login_status)loginItemStatus { return SNAP_LOGIN_DISABLED; }
- (const char *)lastStatusMessage { return ""; }
- (BOOL)isTrayPreviewVisible { return NO; }
@end

BOOL snap_settings_render_screenshots(const char *outDir, BOOL lightTheme) {
    if (!outDir || !outDir[0]) return NO;
    [[NSFileManager defaultManager] createDirectoryAtPath:[NSString stringWithUTF8String:outDir]
                              withIntermediateDirectories:YES attributes:nil error:nil];

    cui_sw_renderer *sw = cui_sw_create();
    cui_ctx_desc desc;
    memset(&desc, 0, sizeof desc);
    desc.renderer = cui_sw_iface(sw);
    desc.theme = lightTheme ? CUI_THEME_LIGHT : CUI_THEME_DARK;
    desc.accent = CUI_ACCENT_BLUE;
    cui_ctx *ui = cui_create(&desc);
    if (!ui) { cui_sw_destroy(sw); return NO; }
    cui_font fb = cui_font_load_file(ui, "/System/Library/Fonts/Supplemental/Arial.ttf");
    if (fb >= 0) {
        for (int role = CUI_FONT_BODY; role <= CUI_FONT_MONO; role++) cui_font_add_fallback(ui, role, fb);
    }

    int w = 900, h = 620, scale = 2;
    int pw = w * scale, ph = h * scale;
    uint8_t *pixels = (uint8_t *)calloc((size_t)pw * (size_t)ph * 4u, 1);

    SnapPreviewAgentStub *stub = [[SnapPreviewAgentStub alloc] initWithLight:lightTheme];
    snap_settings_ui_state st;
    memset(&st, 0, sizeof st);
    st.agent = stub;
    st.selected_layout_idx = 2; /* Show Dev Workspace custom layout */

    const char *names[4] = {"layouts", "tray", "groups", "general"};
    for (int t = 0; t < 4; t++) {
        st.active_tab = t;
        /* Settle segmented-control gliding highlight + canvas prev_rect */
        for (int f = 0; f < 30; f++) {
            cui_set_viewport(ui, (float)w, (float)h, (float)scale);
            cui_begin_frame(ui, 1.0f / 60.0f);
            settings_compose(ui, &st);
            cui_end_frame(ui);
        }
        cui_sw_render(sw, cui_get_draw_data(ui), pixels, pw, ph, pw * 4, CUI_SW_RGBA);
        char path[512];
        snprintf(path, sizeof path, "%s/settings-%s-%s.png", outDir, names[t], lightTheme ? "light" : "dark");
        cui_write_png(path, pixels, pw, ph, pw * 4);
    }

    free(pixels);
    cui_destroy(ui);
    cui_sw_destroy(sw);
    return YES;
}
