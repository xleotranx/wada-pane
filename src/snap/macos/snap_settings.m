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
    int tray_add_layout_idx;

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

static const snap_layout *ensure_editable_layout(snap_settings_ui_state *s,
                                                 const snap_storage_snapshot **snap_io,
                                                 const snap_layout *cur) {
    if (!cur || !cur->builtin) return cur;
    char copyName[SNAP_MAX_NAME_BYTES];
    snprintf(copyName, sizeof copyName, "%s Custom", cur->name);
    wada_err dupErr;
    wada_err_clear(&dupErr);
    if ([s->agent duplicateLayout:cur->id newName:copyName errorOut:&dupErr]) {
        const snap_storage_snapshot *nextSnap = [s->agent snapshot];
        if (snap_io) *snap_io = nextSnap;
        s->selected_layout_idx = nextSnap->layouts.count - 1;
        cur = &nextSnap->layouts.items[s->selected_layout_idx];
        sync_rename_buffer(s, cur);
        s->error_banner[0] = '\0';
        return cur;
    }
    snprintf(s->error_banner, sizeof s->error_banner, "%s", wada_err_msg(&dupErr));
    return cur;
}

static void apply_canvas_cursor(int hover_zone, int hover_edges, snap_grid_drag_mode drag_mode, int drag_edges) {
    int edges = (drag_mode == SNAP_GRID_DRAG_RESIZE) ? drag_edges : hover_edges;
    bool on_zone = (drag_mode != SNAP_GRID_DRAG_NONE) || (hover_zone >= 0);
    if (!on_zone) {
        [[NSCursor arrowCursor] set];
        return;
    }
    if (drag_mode == SNAP_GRID_DRAG_MOVE) {
        [[NSCursor closedHandCursor] set];
        return;
    }
    if (drag_mode == SNAP_GRID_DRAG_CREATE) {
        [[NSCursor crosshairCursor] set];
        return;
    }
    bool horiz = (edges & (SNAP_EDGE_LEFT | SNAP_EDGE_RIGHT)) != 0;
    bool vert = (edges & (SNAP_EDGE_TOP | SNAP_EDGE_BOTTOM)) != 0;
    if (horiz && vert) [[NSCursor crosshairCursor] set];
    else if (horiz) [[NSCursor resizeLeftRightCursor] set];
    else if (vert) [[NSCursor resizeUpDownCursor] set];
    else [[NSCursor openHandCursor] set];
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
                                                CUI_FILL, CUI_PX(288),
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
                apply_canvas_cursor(s->hover_zone_idx, s->hover_edges, s->drag_mode, s->drag_edges);
            } else if (s->drag_mode != SNAP_GRID_DRAG_NONE) {
                apply_canvas_cursor(s->hover_zone_idx, s->hover_edges, s->drag_mode, s->drag_edges);
            }

            /* Keyboard zone editing when no text field is focused */
            if (!cui_wants_keyboard(ui) && s->drag_mode == SNAP_GRID_DRAG_NONE && cur->zone_count > 0) {
                int mods = cui_key_mods(ui);
                if (cui_key_pressed(ui, CUI_KEY_TAB)) {
                    int delta = (mods & CUI_MOD_SHIFT) ? -1 : 1;
                    s->selected_zone_idx = (s->selected_zone_idx + delta + cur->zone_count) % cur->zone_count;
                } else if (cui_key_pressed(ui, CUI_KEY_LEFT) || cui_key_pressed(ui, CUI_KEY_RIGHT) ||
                           cui_key_pressed(ui, CUI_KEY_UP) || cui_key_pressed(ui, CUI_KEY_DOWN)) {
                    int dx = cui_key_pressed(ui, CUI_KEY_RIGHT) ? 1 : (cui_key_pressed(ui, CUI_KEY_LEFT) ? -1 : 0);
                    int dy = cui_key_pressed(ui, CUI_KEY_DOWN) ? 1 : (cui_key_pressed(ui, CUI_KEY_UP) ? -1 : 0);
                    cur = ensure_editable_layout(s, &snap, cur);
                    if (!cur->builtin && s->selected_zone_idx >= 0 && s->selected_zone_idx < cur->zone_count) {
                        snap_zone z = cur->zones[s->selected_zone_idx];
                        if (mods & CUI_MOD_SHIFT) {
                            z.w += dx;
                            z.h += dy;
                        } else {
                            z.x += dx;
                            z.y += dy;
                        }
                        snap_layout edited = *cur;
                        wada_err kerr;
                        wada_err_clear(&kerr);
                        if (snap_layout_update_zone(&edited, s->selected_zone_idx, &z, &kerr) == WADA_OK &&
                            [s->agent saveCustomLayout:&edited errorOut:&kerr]) {
                            snap = [s->agent snapshot];
                            cur = &snap->layouts.items[s->selected_layout_idx];
                            s->error_banner[0] = '\0';
                        } else {
                            snprintf(s->error_banner, sizeof s->error_banner, "%s",
                                     wada_tr("Invalid zone placement (overlaps or out of 12×12 grid)"));
                        }
                    }
                } else if ((cui_key_pressed(ui, CUI_KEY_BACKSPACE) || cui_key_pressed(ui, CUI_KEY_DELETE)) &&
                           !cur->builtin && cur->zone_count > 1) {
                    snap_layout edited = *cur;
                    if (snap_layout_remove_zone(&edited, s->selected_zone_idx, NULL) == WADA_OK &&
                        [s->agent saveCustomLayout:&edited errorOut:NULL]) {
                        snap = [s->agent snapshot];
                        cur = &snap->layouts.items[s->selected_layout_idx];
                        if (s->selected_zone_idx >= cur->zone_count) s->selected_zone_idx = cur->zone_count - 1;
                        s->error_banner[0] = '\0';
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

            /* Numeric inspector bar + Add/Delete zone actions */
            if (cur->zone_count > 0) {
                const snap_zone *sz = &cur->zones[s->selected_zone_idx];
                double vx = (double)sz->x;
                double vy = (double)sz->y;
                double vw = (double)sz->w;
                double vh = (double)sz->h;
                bool numChanged = false;

                cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_BETWEEN, .align = CUI_ALIGN_CENTER, .gap = 10) {
                    cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER) {
                        cui_badge(ui, sz->id);
                        cui_muted(ui, "X");
                        if (cui_number(ui, "##zx", &vx, 0.0, (double)(SNAP_GRID_SIZE - 1),
                                       .step = 1.0, .decimals = 0, .width = CUI_PX(96))) numChanged = true;
                        cui_muted(ui, "Y");
                        if (cui_number(ui, "##zy", &vy, 0.0, (double)(SNAP_GRID_SIZE - 1),
                                       .step = 1.0, .decimals = 0, .width = CUI_PX(96))) numChanged = true;
                        cui_muted(ui, "W");
                        if (cui_number(ui, "##zw", &vw, 1.0, (double)SNAP_GRID_SIZE,
                                       .step = 1.0, .decimals = 0, .width = CUI_PX(96))) numChanged = true;
                        cui_muted(ui, "H");
                        if (cui_number(ui, "##zh", &vh, 1.0, (double)SNAP_GRID_SIZE,
                                       .step = 1.0, .decimals = 0, .width = CUI_PX(96))) numChanged = true;
                    }
                }

                cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_BETWEEN, .align = CUI_ALIGN_CENTER, .gap = 8) {
                    cui_muted(ui, wada_tr("Arrows move • Shift+Arrows resize • Tab cycle • Delete remove"));
                    cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER) {
                        if (cui_button(ui, wada_tr("Add Zone"), .icon = CUI_ICON_PLUS,
                                       .variant = CUI_BUTTON_SECONDARY, .size = CUI_SIZE_SM)) {
                            cur = ensure_editable_layout(s, &snap, cur);
                            if (!cur->builtin) {
                                snap_zone nz;
                                if (snap_layout_find_free_zone(cur, &nz)) {
                                    snap_layout edited = *cur;
                                    wada_err aerr;
                                    wada_err_clear(&aerr);
                                    if (snap_layout_add_zone(&edited, &nz, &aerr) == WADA_OK &&
                                        [s->agent saveCustomLayout:&edited errorOut:&aerr]) {
                                        s->selected_zone_idx = edited.zone_count - 1;
                                        s->error_banner[0] = '\0';
                                    } else {
                                        snprintf(s->error_banner, sizeof s->error_banner, "%s", wada_err_msg(&aerr));
                                    }
                                } else {
                                    snprintf(s->error_banner, sizeof s->error_banner, "%s",
                                             wada_tr("No free space left on 12×12 grid"));
                                }
                            }
                        }
                        if (!cur->builtin && cur->zone_count > 1 &&
                            cui_button(ui, wada_tr("Delete Zone"), .icon = CUI_ICON_TRASH_2,
                                       .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM)) {
                            snap_layout edited = *cur;
                            if (snap_layout_remove_zone(&edited, s->selected_zone_idx, NULL) == WADA_OK) {
                                [s->agent saveCustomLayout:&edited errorOut:NULL];
                                if (s->selected_zone_idx >= edited.zone_count) s->selected_zone_idx = edited.zone_count - 1;
                                s->error_banner[0] = '\0';
                            }
                        }
                    }
                }

                if (numChanged) {
                    cur = ensure_editable_layout(s, &snap, cur);
                    if (!cur->builtin && s->selected_zone_idx >= 0 && s->selected_zone_idx < cur->zone_count) {
                        snap_zone updated = cur->zones[s->selected_zone_idx];
                        updated.x = (int)llround(vx);
                        updated.y = (int)llround(vy);
                        updated.w = (int)llround(vw);
                        updated.h = (int)llround(vh);
                        snap_layout edited = *cur;
                        wada_err uerr;
                        wada_err_clear(&uerr);
                        if (snap_layout_update_zone(&edited, s->selected_zone_idx, &updated, &uerr) == WADA_OK &&
                            [s->agent saveCustomLayout:&edited errorOut:&uerr]) {
                            s->error_banner[0] = '\0';
                        } else {
                            snprintf(s->error_banner, sizeof s->error_banner, "%s",
                                     wada_tr("Invalid zone placement (overlaps or out of 12×12 grid)"));
                        }
                    }
                }
            }
        }
    }
}

static bool stack_contains_layout(const snap_tray_stack *st, const char *layout_id) {
    if (!st || !layout_id) return false;
    for (int k = 0; k < st->count; k++) {
        if (strcmp(st->layout_ids[k], layout_id) == 0) return true;
    }
    return false;
}

static void compose_tray_tab(cui_ctx *ui, snap_settings_ui_state *s, const snap_storage_snapshot *snap) {
    snap_tray_config tray = snap->tray;
    bool draftChanged = false;
    bool immediateChanged = false;

    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 16, .scroll_y = true) {
        /* Visual tray preview card */
        snap_tray_preview_data pv;
        pv.layouts = snap->layouts;
        pv.tray = tray;
        pv.light_theme = snap->prefs.light_theme;
        cui_canvas(ui, "tray_visual_preview", CUI_FILL, CUI_PX(116), snap_paint_tray_preview_canvas, &pv, sizeof pv);

        cui_row(ui, .width = CUI_FILL, .gap = 16, .align = CUI_ALIGN_START) {
            /* Left card: geometry & preview controls */
            cui_card(ui, .width = CUI_GROW(0.90f), .pad = 16, .gap = 12) {
                cui_row(ui, .width = CUI_FILL, .min_height = 30.0f, .align = CUI_ALIGN_CENTER) {
                    cui_text(ui, wada_tr("Tray Placement"), .font = CUI_FONT_MEDIUM, .size = 15,
                             .color = CUI_COLOR_FOREGROUND);
                }
                cui_separator(ui);

                float vfrac = (float)tray.vertical_fraction * 100.0f;
                if (cui_slider(ui, wada_tr("Vertical Position"), &vfrac, 2.0f, 80.0f,
                               .show_value = true, .format = "%.0f%%")) {
                    tray.vertical_fraction = (double)vfrac / 100.0;
                    draftChanged = true;
                }

                float gap = (float)tray.gap_px;
                if (cui_slider(ui, wada_tr("Window Gap (px)"), &gap, 0.0f, 32.0f,
                               .show_value = true, .format = "%.0f px")) {
                    tray.gap_px = floor((double)gap + 0.5);
                    draftChanged = true;
                }

                float dwell = (float)tray.dwell_ms;
                if (cui_slider(ui, wada_tr("Stack Dwell (ms)"), &dwell, 150.0f, 1200.0f,
                               .show_value = true, .format = "%.0f ms")) {
                    tray.dwell_ms = (int)llround(dwell);
                    draftChanged = true;
                }

                float visStacks = (float)tray.visible_stacks;
                if (cui_slider(ui, wada_tr("Visible Stacks"), &visStacks, 1.0f, 8.0f,
                               .show_value = true, .format = "%.0f")) {
                    tray.visible_stacks = (int)llround(visStacks);
                    draftChanged = true;
                }

                cui_separator(ui);

                bool preview = [s->agent isTrayPreviewVisible];
                if (cui_switch(ui, wada_tr("Preview Tray on Desktop"), &preview)) {
                    [s->agent setTrayPreviewVisible:preview];
                }
            }

            /* Right card: grouped tray stack slots with thumbnails & contextual layout pickers */
            cui_card(ui, .width = CUI_GROW(1.15f), .pad = 16, .gap = 10) {
                int layCount = snap->layouts.count;

                cui_row(ui, .width = CUI_FILL, .min_height = 30.0f, .justify = CUI_JUSTIFY_BETWEEN,
                        .align = CUI_ALIGN_CENTER, .gap = 8) {
                    cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER) {
                        cui_text(ui, wada_tr("Tray Stacks"), .font = CUI_FONT_MEDIUM, .size = 15,
                                 .color = CUI_COLOR_FOREGROUND);
                        char countBadge[24];
                        snprintf(countBadge, sizeof countBadge, "%d", tray.stack_count);
                        cui_badge(ui, countBadge, .tone = CUI_TONE_NEUTRAL, .size = CUI_SIZE_SM);
                    }

                    bool canAddStack = (tray.stack_count < SNAP_MAX_STACKS && layCount > 0);
                    if (cui_button(ui, wada_tr("Add Stack"), .icon = CUI_ICON_PLUS,
                                   .variant = CUI_BUTTON_PRIMARY, .size = CUI_SIZE_SM,
                                   .disabled = !canAddStack)) {
                        cui_popover_toggle(ui, "tray_add_stack_pop");
                    }
                    cui_popover(ui, "tray_add_stack_pop", .placement = CUI_PLACE_BOTTOM_END,
                                .width = 216, .pad = 6, .gap = 2) {
                        cui_text(ui, wada_tr("Choose layout to add"), .size = 11, .font = CUI_FONT_MEDIUM,
                                 .color = CUI_COLOR_TEXT_MUTED);
                        cui_gap(ui, 4);
                        for (int i = 0; i < layCount; i++) {
                            const snap_layout *lay = &snap->layouts.items[i];
                            const char *lname = lay->builtin ? wada_tr(lay->name) : lay->name;
                            cui_push_id_int(ui, i);
                            if (cui_menu_item_ex(ui, lname, &(cui_menu_item_opts){.icon = CUI_ICON_LAYERS})) {
                                if (tray.stack_count < SNAP_MAX_STACKS) {
                                    tray.stacks[tray.stack_count].count = 1;
                                    snprintf(tray.stacks[tray.stack_count].layout_ids[0], SNAP_MAX_ID_BYTES,
                                             "%s", lay->id);
                                    tray.stack_count++;
                                    if (tray.visible_stacks < tray.stack_count && tray.stack_count <= 8) {
                                        tray.visible_stacks = tray.stack_count;
                                    }
                                    s->error_banner[0] = '\0';
                                    immediateChanged = true;
                                }
                                cui_popover_close(ui, "tray_add_stack_pop");
                            }
                            cui_pop_id(ui);
                        }
                    }
                }

                cui_separator(ui);

                if (s->error_banner[0]) {
                    cui_text(ui, s->error_banner, .size = 12, .color = CUI_COLOR_DANGER);
                }

                for (int st = 0; st < tray.stack_count; st++) {
                    cui_push_id_int(ui, st);
                    bool stackHidden = (st >= tray.visible_stacks);
                    int itemCount = tray.stacks[st].count;

                    cui_box(ui, .width = CUI_FILL, .bg = CUI_COLOR_SURFACE_MUTED,
                            .border = 1.0f, .border_color = CUI_COLOR_BORDER_SUBTLE,
                            .radius = 12.0f, .pad_x = 12.0f, .pad_y = 8.0f, .gap = 4.0f) {
                        /* Stack header: de-emphasized slot label + aligned action controls */
                        cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_BETWEEN,
                                .align = CUI_ALIGN_CENTER, .gap = 8) {
                            cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER) {
                                char stackTitle[32];
                                wada_trf(stackTitle, sizeof stackTitle, "Stack %d", st + 1);
                                cui_text(ui, stackTitle, .font = CUI_FONT_MEDIUM, .size = 11,
                                         .color = CUI_COLOR_TEXT_MUTED);
                                if (itemCount > 1) {
                                    char stMeta[32];
                                    wada_trf(stMeta, sizeof stMeta, "%d stacked", itemCount);
                                    cui_text(ui, stMeta, .size = 11, .color = CUI_COLOR_TEXT_MUTED);
                                }
                                if (stackHidden) {
                                    cui_badge(ui, wada_tr("Hidden"), .tone = CUI_TONE_WARNING, .size = CUI_SIZE_SM);
                                }
                            }

                            cui_row(ui, .gap = 2, .align = CUI_ALIGN_CENTER) {
                                if (cui_icon_button(ui, CUI_ICON_ARROW_UP, .variant = CUI_BUTTON_GHOST,
                                                    .size = CUI_SIZE_SM, .disabled = (st == 0),
                                                    .tooltip = wada_tr("Move Up"))) {
                                    snap_tray_stack tmp = tray.stacks[st - 1];
                                    tray.stacks[st - 1] = tray.stacks[st];
                                    tray.stacks[st] = tmp;
                                    immediateChanged = true;
                                }
                                if (cui_icon_button(ui, CUI_ICON_ARROW_DOWN, .variant = CUI_BUTTON_GHOST,
                                                    .size = CUI_SIZE_SM, .disabled = (st + 1 >= tray.stack_count),
                                                    .tooltip = wada_tr("Move Down"))) {
                                    snap_tray_stack tmp = tray.stacks[st + 1];
                                    tray.stacks[st + 1] = tray.stacks[st];
                                    tray.stacks[st] = tmp;
                                    immediateChanged = true;
                                }

                                char popId[40];
                                snprintf(popId, sizeof popId, "tray_stack_add_%d", st);
                                bool canStackMore = (itemCount < SNAP_MAX_STACK_ITEMS && layCount > 0);
                                if (cui_icon_button(ui, CUI_ICON_PLUS, .variant = CUI_BUTTON_GHOST,
                                                    .size = CUI_SIZE_SM, .disabled = !canStackMore,
                                                    .tooltip = wada_tr("Stack another layout"))) {
                                    cui_popover_toggle(ui, popId);
                                }
                                cui_popover(ui, popId, .placement = CUI_PLACE_BOTTOM_END,
                                            .width = 216, .pad = 6, .gap = 2) {
                                    cui_text(ui, wada_tr("Stack another layout"), .size = 11, .font = CUI_FONT_MEDIUM,
                                             .color = CUI_COLOR_TEXT_MUTED);
                                    cui_gap(ui, 4);
                                    for (int i = 0; i < layCount; i++) {
                                        const snap_layout *lay = &snap->layouts.items[i];
                                        const char *lname = lay->builtin ? wada_tr(lay->name) : lay->name;
                                        bool exists = stack_contains_layout(&tray.stacks[st], lay->id);
                                        cui_push_id_int(ui, i);
                                        if (cui_menu_item_ex(ui, lname,
                                                             &(cui_menu_item_opts){.checked = exists,
                                                                                   .disabled = exists})) {
                                            wada_err serr;
                                            wada_err_clear(&serr);
                                            if (snap_tray_stack_add_layout(&tray, st, lay->id, &snap->layouts, &serr) == WADA_OK) {
                                                s->error_banner[0] = '\0';
                                                immediateChanged = true;
                                            } else {
                                                snprintf(s->error_banner, sizeof s->error_banner, "%s",
                                                         wada_tr(wada_err_msg(&serr)));
                                            }
                                            cui_popover_close(ui, popId);
                                        }
                                        cui_pop_id(ui);
                                    }
                                }
                            }
                        }

                        /* Layout items inside this stack */
                        for (int k = 0; k < tray.stacks[st].count; k++) {
                            if (k > 0) cui_separator(ui);
                            cui_push_id_int(ui, k);

                            int li = snap_layout_find(&snap->layouts, tray.stacks[st].layout_ids[k]);
                            const char *lname = (li >= 0)
                                ? (snap->layouts.items[li].builtin ? wada_tr(snap->layouts.items[li].name)
                                                                   : snap->layouts.items[li].name)
                                : tray.stacks[st].layout_ids[k];

                            cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_BETWEEN,
                                    .align = CUI_ALIGN_CENTER, .gap = 8) {
                                cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 10) {
                                    if (li >= 0) {
                                        snap_stack_item_thumb_data td;
                                        td.layout = snap->layouts.items[li];
                                        td.is_front = (k == 0);
                                        td.light_theme = snap->prefs.light_theme;
                                        char tid[48];
                                        snprintf(tid, sizeof tid, "st_thumb_%d_%d", st, k);
                                        cui_canvas(ui, tid, CUI_PX(38), CUI_PX(24),
                                                   snap_paint_stack_item_thumb, &td, sizeof td);
                                    }

                                    cui_text(ui, lname,
                                             .font = (k == 0) ? CUI_FONT_MEDIUM : CUI_FONT_BODY,
                                             .size = 13,
                                             .color = (k == 0) ? CUI_COLOR_FOREGROUND : CUI_COLOR_TEXT_SECONDARY,
                                             .nowrap = true);

                                    if (itemCount > 1 && k == 0) {
                                        cui_badge(ui, wada_tr("Front"), .tone = CUI_TONE_ACCENT, .size = CUI_SIZE_SM);
                                    }
                                }

                                cui_row(ui, .gap = 2, .align = CUI_ALIGN_CENTER) {
                                    if (k > 0) {
                                        char id_front[48];
                                        snprintf(id_front, sizeof id_front, "%s##sf_%d_%d", wada_tr("Set Front"), st, k);
                                        if (cui_button(ui, id_front, .icon = CUI_ICON_ARROW_UP,
                                                       .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM,
                                                       .tooltip = wada_tr("Move to front"))) {
                                            if (snap_tray_stack_promote_item(&tray, st, k, NULL) == WADA_OK) {
                                                immediateChanged = true;
                                            }
                                        }
                                    }

                                    bool canRemove = (tray.stacks[st].count > 1 || tray.stack_count > 1);
                                    if (cui_icon_button(ui, CUI_ICON_X, .variant = CUI_BUTTON_GHOST,
                                                        .size = CUI_SIZE_SM, .disabled = !canRemove,
                                                        .tooltip = wada_tr("Remove"))) {
                                        if (snap_tray_stack_remove_item(&tray, st, k, NULL) == WADA_OK) {
                                            immediateChanged = true;
                                        }
                                    }
                                }
                            }

                            cui_pop_id(ui);
                            if (immediateChanged) break;
                        }
                    }

                    cui_pop_id(ui);
                    if (immediateChanged) break;
                }
            }
        }
    }

    if (immediateChanged) {
        [s->agent saveTrayConfig:&tray errorOut:NULL];
    } else if (draftChanged) {
        if ([s->agent respondsToSelector:@selector(updateTrayConfigDraft:)]) {
            [s->agent updateTrayConfigDraft:&tray];
        } else {
            [s->agent saveTrayConfig:&tray errorOut:NULL];
        }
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
                    wada_trf(label, sizeof label, "%s  ·  %d windows", g->name, g->window_count);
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
    BOOL listenAccess = [s->agent hasInputMonitoringAccess];
    BOOL monitoring = [s->agent isEventMonitorRunning];
    snap_login_status loginSt = [s->agent loginItemStatus];

    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 14, .scroll_y = true) {
        if (!trusted || !listenAccess) {
            cui_card(ui, .width = CUI_FILL, .pad = 16, .gap = 8) {
                cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_BETWEEN, .align = CUI_ALIGN_CENTER) {
                    cui_label(ui, wada_tr("Setup Required"));
                    cui_badge(ui, wada_tr("Action Needed"), .tone = CUI_TONE_WARNING);
                }
                cui_muted(ui, wada_tr("Grant Accessibility (and Input Monitoring if prompted) in System Settings so Wada Snap can detect window drags and arrange windows."));
            }
        }

        cui_card(ui, .width = CUI_FILL, .pad = 16, .gap = 10) {
            cui_label(ui, wada_tr("Permissions & Monitoring"));
            cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_BETWEEN, .align = CUI_ALIGN_CENTER) {
                cui_text(ui, wada_tr("Accessibility Permission"));
                cui_badge(ui, wada_tr(trusted ? "Granted" : "Not Granted"),
                          .tone = trusted ? CUI_TONE_SUCCESS : CUI_TONE_WARNING);
            }
            cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_BETWEEN, .align = CUI_ALIGN_CENTER) {
                cui_text(ui, wada_tr("Input Monitoring"));
                cui_badge(ui, wada_tr(listenAccess ? "Granted" : "Not Granted"),
                          .tone = listenAccess ? CUI_TONE_SUCCESS : CUI_TONE_WARNING);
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
                if (!listenAccess && [s->agent respondsToSelector:@selector(openInputMonitoringSettings)]) {
                    if (cui_button(ui, wada_tr("Open Input Monitoring"), .variant = CUI_BUTTON_SECONDARY, .size = CUI_SIZE_SM)) {
                        [s->agent openInputMonitoringSettings];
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
            cui_label(ui, wada_tr("Global Keyboard Shortcuts"));
            bool hkOn = snap->prefs.hotkeys_enabled;
            if (cui_switch(ui, wada_tr("Enable Global Shortcuts"), &hkOn)) {
                if ([s->agent respondsToSelector:@selector(setHotkeysEnabled:)]) {
                    [s->agent setHotkeysEnabled:hkOn];
                }
            }
            cui_muted(ui, "Ctrl+Opt+Return Fill  ·  Ctrl+Opt+Arrows Halves  ·  Ctrl+Opt+C Center  ·  Ctrl+Opt+N Next Display  ·  Ctrl+Opt+Z Undo");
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
    _snap.prefs.hotkeys_enabled = true;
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

    /* Stack 2 holds two layouts so screenshots verify both single and stacked states */
    _snap.tray.stacks[1].count = 2;
    snprintf(_snap.tray.stacks[1].layout_ids[1], SNAP_MAX_ID_BYTES, "custom.dev");

    _snap.tray.stacks[2].count = 1;
    snprintf(_snap.tray.stacks[2].layout_ids[0], SNAP_MAX_ID_BYTES, "custom.dev");
    _snap.tray.stack_count = 3;
    return self;
}
- (const snap_storage_snapshot *)snapshot { return &_snap; }
- (BOOL)isAccessibilityTrusted { return YES; }
- (BOOL)hasInputMonitoringAccess { return YES; }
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
