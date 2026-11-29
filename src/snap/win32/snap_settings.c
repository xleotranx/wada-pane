/* Wada Snap (Windows) — Settings: Snapping, Workspaces, and General, drawn with CUI. */
#include "snap_settings.h"
#include "snap_cui_window.h"
#include "snap_settings_canvas.h"

#include "snap_layout.h"
#include "wada_i18n.h"

#include <cui.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum snap_grid_drag_mode {
    SNAP_GRID_DRAG_NONE = 0,
    SNAP_GRID_DRAG_MOVE = 1,
    SNAP_GRID_DRAG_RESIZE = 2
} snap_grid_drag_mode;

struct snap_settings {
    snap_agent *agent;
    snap_cui_window *win;
    int active_tab;

    /* Editor */
    char edit_id[SNAP_MAX_ID_BYTES];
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
    int hover_delete;
    bool press_consumed;
    char rename_buf[SNAP_MAX_NAME_BYTES];
    char rename_for_id[SNAP_MAX_ID_BYTES];

    /* Tray list */
    char tray_ids[SNAP_MAX_STACKS][SNAP_MAX_ID_BYTES];
    int tray_count;
    int tray_order[SNAP_MAX_STACKS];
    cui_rect tray_row_rect[SNAP_MAX_STACKS];
    cui_rect tray_x_rect[SNAP_MAX_STACKS];
    int row_press;
    cui_vec2 row_press_at;

    bool want_add_popover;
    char error_banner[192];
    float gap_draft;
    bool gap_dirty;

    /* Workspaces */
    char ws_selected_id[SNAP_MAX_ID_BYTES];
    char ws_rename_buf[SNAP_MAX_NAME_BYTES];
    char ws_rename_for_id[SNAP_MAX_ID_BYTES];
    int ws_selected_entry;
    int ws_hover_entry;
    char ws_args_buf[SNAP_LAUNCH_ARGS_CAP];
    char ws_args_for_id[SNAP_MAX_ID_BYTES];
    int ws_args_for_idx;
    bool ws_args_dirty;
    cui_rect ws_row_rect[SNAP_MAX_GROUPS];
    cui_rect ws_play_rect[SNAP_MAX_GROUPS];
    cui_rect ws_entry_row_rect[SNAP_MAX_GROUP_WINDOWS];
    cui_rect ws_entry_ctrl_rect[SNAP_MAX_GROUP_WINDOWS];
};

static bool cui_rect_contains_pt(cui_rect r, cui_vec2 p) {
    return r.w > 0.0f && p.x >= r.x && p.y >= r.y && p.x < r.x + r.w && p.y < r.y + r.h;
}

static const char *layout_display_name(const snap_layout *lay) {
    if (!lay) return "";
    return lay->builtin ? wada_tr(lay->name) : lay->name;
}

static void tray_sync(snap_settings *s, const snap_storage_snapshot *snap) {
    char ids[SNAP_MAX_STACKS][SNAP_MAX_ID_BYTES];
    int n = snap_tray_ids(&snap->tray, &snap->layouts, ids, SNAP_MAX_STACKS);

    bool same = (n == s->tray_count);
    if (same) {
        for (int i = 0; i < n; i++) {
            if (strcmp(ids[i], s->tray_ids[i]) != 0) { same = false; break; }
        }
    }
    if (same) return;

    memcpy(s->tray_ids, ids, sizeof(ids));
    s->tray_count = n;
    for (int i = 0; i < n; i++) s->tray_order[i] = i;
}

static void tray_persist(snap_settings *s) {
    const snap_storage_snapshot *snap = snap_agent_snapshot(s->agent);
    if (!snap) return;
    snap_tray_config tray = snap->tray;
    if (snap_tray_set_ids(&tray, &snap->layouts, s->tray_ids, s->tray_count, NULL) != WADA_OK) {
        return;
    }
    snap_agent_save_tray_config(s->agent, &tray, NULL);
}

static bool tray_has_id(const snap_settings *s, const char *id) {
    for (int i = 0; i < s->tray_count; i++) {
        if (strcmp(s->tray_ids[i], id) == 0) return true;
    }
    return false;
}

enum { SNAP_TPL_FULL = 0, SNAP_TPL_HALVES, SNAP_TPL_THIRDS, SNAP_TPL_MAIN_SIDE, SNAP_TPL_QUARTERS, SNAP_TPL_COUNT };

static const char *const k_template_keys[SNAP_TPL_COUNT] = {
    "Full", "Halves", "Thirds", "Main + Side", "Quarters"
};

static void layout_apply_template(snap_layout *lay, int tpl) {
    lay->zone_count = 0;
    switch (tpl) {
        case SNAP_TPL_FULL:
            lay->zones[lay->zone_count++] = (snap_zone){"z1", 0, 0, 12, 12};
            break;
        case SNAP_TPL_HALVES:
            lay->zones[lay->zone_count++] = (snap_zone){"z1", 0, 0, 6, 12};
            lay->zones[lay->zone_count++] = (snap_zone){"z2", 6, 0, 6, 12};
            break;
        case SNAP_TPL_THIRDS:
            lay->zones[lay->zone_count++] = (snap_zone){"z1", 0, 0, 4, 12};
            lay->zones[lay->zone_count++] = (snap_zone){"z2", 4, 0, 4, 12};
            lay->zones[lay->zone_count++] = (snap_zone){"z3", 8, 0, 4, 12};
            break;
        case SNAP_TPL_MAIN_SIDE:
            lay->zones[lay->zone_count++] = (snap_zone){"z1", 0, 0, 8, 12};
            lay->zones[lay->zone_count++] = (snap_zone){"z2", 8, 0, 4, 6};
            lay->zones[lay->zone_count++] = (snap_zone){"z3", 8, 6, 4, 6};
            break;
        default:
            lay->zones[lay->zone_count++] = (snap_zone){"z1", 0, 0, 6, 6};
            lay->zones[lay->zone_count++] = (snap_zone){"z2", 6, 0, 6, 6};
            lay->zones[lay->zone_count++] = (snap_zone){"z3", 0, 6, 6, 6};
            lay->zones[lay->zone_count++] = (snap_zone){"z4", 6, 6, 6, 6};
            break;
    }
}

static void tray_full_banner(snap_settings *s) {
    wada_trf(s->error_banner, sizeof s->error_banner,
             "Your tray holds up to %d layouts. Remove one to add another.", SNAP_TRAY_MAX_VISIBLE);
}

static bool create_layout(snap_settings *s, int tpl) {
    wada_err err;
    wada_err_clear(&err);
    if (!snap_agent_duplicate_layout(s->agent, SNAP_BUILTIN_SPLIT_ID, wada_tr("Custom Layout"), &err)) {
        snprintf(s->error_banner, sizeof s->error_banner, "%s", wada_err_msg(&err));
        return false;
    }
    const snap_storage_snapshot *snap = snap_agent_snapshot(s->agent);
    if (!snap || snap->layouts.count <= 0) return false;
    snap_layout lay = snap->layouts.items[snap->layouts.count - 1];
    layout_apply_template(&lay, tpl);
    if (!snap_agent_save_custom_layout(s->agent, &lay, &err)) {
        snprintf(s->error_banner, sizeof s->error_banner, "%s", wada_err_msg(&err));
        return false;
    }
    snprintf(s->edit_id, sizeof s->edit_id, "%s", lay.id);
    s->selected_zone_idx = 0;
    s->drag_mode = SNAP_GRID_DRAG_NONE;
    s->hover_delete = -1;
    s->error_banner[0] = '\0';
    return true;
}

static void open_editor(snap_settings *s, const snap_layout *lay) {
    if (!lay) return;
    snprintf(s->edit_id, sizeof s->edit_id, "%s", lay->id);
    s->selected_zone_idx = 0;
    s->drag_mode = SNAP_GRID_DRAG_NONE;
    s->hover_zone_idx = -1;
    s->hover_edges = 0;
    s->hover_delete = -1;
    s->error_banner[0] = '\0';
}

static void sync_rename_buffer(snap_settings *s, const snap_layout *lay) {
    if (!lay) return;
    if (strcmp(s->rename_for_id, lay->id) != 0) {
        snprintf(s->rename_for_id, sizeof s->rename_for_id, "%s", lay->id);
        snprintf(s->rename_buf, sizeof s->rename_buf, "%s", lay->name);
    }
}

static void apply_canvas_cursor(snap_grid_drag_mode drag_mode, int hover_zone, int hover_edges, int drag_edges) {
    int edges = (drag_mode == SNAP_GRID_DRAG_RESIZE) ? drag_edges : hover_edges;
    bool on_zone = (drag_mode != SNAP_GRID_DRAG_NONE) || (hover_zone >= 0);
    LPCWSTR c = IDC_ARROW;
    if (drag_mode == SNAP_GRID_DRAG_MOVE) {
        c = IDC_SIZEALL;
    } else if (on_zone) {
        bool horiz = (edges & (SNAP_EDGE_LEFT | SNAP_EDGE_RIGHT)) != 0;
        bool vert = (edges & (SNAP_EDGE_TOP | SNAP_EDGE_BOTTOM)) != 0;
        if (horiz && vert) c = IDC_SIZENWSE;
        else if (horiz) c = IDC_SIZEWE;
        else if (vert) c = IDC_SIZENS;
        else c = IDC_HAND;
    }
    snap_cui_set_cursor_override(c);
}

static void compose_editor(cui_ctx *ui, snap_settings *s, const snap_storage_snapshot *snap) {
    int idx = snap_layout_find(&snap->layouts, s->edit_id);
    if (idx < 0) {
        const char *first = (s->tray_count > 0) ? s->tray_ids[0]
                          : (snap->layouts.count > 0 ? snap->layouts.items[0].id : NULL);
        if (!first) return;
        int fi = snap_layout_find(&snap->layouts, first);
        if (fi < 0) return;
        open_editor(s, &snap->layouts.items[fi]);
        idx = snap_layout_find(&snap->layouts, s->edit_id);
        if (idx < 0) return;
    }
    snap_layout lay = snap->layouts.items[idx];
    if (s->selected_zone_idx < 0 || s->selected_zone_idx >= lay.zone_count) s->selected_zone_idx = 0;
    sync_rename_buffer(s, &lay);

    bool request_duplicate = false;
    bool request_delete_layout = false;
    bool request_delete_zone = false;
    bool request_add_zone = false;
    bool name_committed = false;

    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 12) {
        cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 8) {
            if (lay.builtin) {
                cui_heading(ui, wada_tr(lay.name), 3);
                cui_badge(ui, wada_tr("Built-in"));
            } else {
                if (cui_inline_edit_ex(ui, "lay_name", s->rename_buf, sizeof s->rename_buf,
                                       &(cui_inline_edit_opts){.font = CUI_FONT_MEDIUM, .size = 20.0f,
                                                               .placeholder = wada_tr("Layout Name")})) {
                    name_committed = true;
                }
            }
            cui_spacer(ui);
            if (cui_button(ui, wada_tr("Duplicate"), .icon = CUI_ICON_COPY,
                           .variant = lay.builtin ? CUI_BUTTON_PRIMARY : CUI_BUTTON_SECONDARY,
                           .size = CUI_SIZE_SM)) {
                request_duplicate = true;
            }
            if (!lay.builtin) {
                if (cui_icon_button_ex(ui, CUI_ICON_TRASH_2,
                                       &(cui_button_opts){.variant = CUI_BUTTON_GHOST,
                                                          .size = CUI_SIZE_SM,
                                                          .tooltip = wada_tr("Delete")})) {
                    request_delete_layout = true;
                }
            }
        }

        if (lay.builtin) {
            cui_muted(ui, wada_tr("Built-in layouts can't be changed. Duplicate one to make it yours."));
        }
        if (s->error_banner[0]) {
            cui_text(ui, s->error_banner, .size = 12, .color = CUI_COLOR_DANGER);
        }

        snap_grid_canvas_data cd;
        memset(&cd, 0, sizeof cd);
        cd.layout = lay;
        cd.selected_zone = s->selected_zone_idx;
        cd.hover_zone = s->hover_zone_idx;
        cd.hover_edges = s->hover_edges;
        cd.has_draft = (s->drag_mode != SNAP_GRID_DRAG_NONE);
        cd.draft_zone = s->drag_draft;
        cd.draft_valid = s->drag_draft_valid;
        cd.light_theme = snap->prefs.light_theme;
        cd.readonly = lay.builtin;
        cd.dragging = (s->drag_mode != SNAP_GRID_DRAG_NONE);
        cd.can_delete = (lay.zone_count > 1);
        cd.delete_hover = s->hover_delete;

        cui_canvas_result cres = cui_canvas(ui, "snap_grid_canvas", CUI_FILL, CUI_FILL,
                                            snap_paint_grid_canvas, &cd, sizeof cd);

        snap_canvas_geo g = snap_canvas_geometry(cres.rect);
        float mx = cres.mouse.x - (g.screen.x - cres.rect.x);
        float my = cres.mouse.y - (g.screen.y - cres.rect.y);
        float cw = g.cell_w;
        float ch = g.cell_h;

        int cell_x = (int)floorf(mx / cw);
        int cell_y = (int)floorf(my / ch);
        if (cell_x < 0) cell_x = 0;
        if (cell_x >= SNAP_GRID_SIZE) cell_x = SNAP_GRID_SIZE - 1;
        if (cell_y < 0) cell_y = 0;
        if (cell_y >= SNAP_GRID_SIZE) cell_y = SNAP_GRID_SIZE - 1;

        bool inside = (mx >= 0.0f && my >= 0.0f && mx <= g.screen.w && my <= g.screen.h);

        s->hover_zone_idx = -1;
        s->hover_edges = 0;
        if (cres.hovered && inside && !lay.builtin && s->drag_mode == SNAP_GRID_DRAG_NONE) {
            for (int i = 0; i < lay.zone_count; i++) {
                int edges = snap_detect_zone_edges(mx, my, cw, ch, &lay.zones[i]);
                if (edges >= 0) {
                    s->hover_zone_idx = i;
                    s->hover_edges = edges;
                    break;
                }
            }
        }

        s->hover_delete = -1;
        if (cres.hovered && inside && !lay.builtin && lay.zone_count > 1 &&
            s->drag_mode == SNAP_GRID_DRAG_NONE) {
            int cands[2] = {s->hover_zone_idx, s->selected_zone_idx};
            for (int k = 0; k < 2; k++) {
                int zi = cands[k];
                if (zi < 0 || zi >= lay.zone_count) continue;
                cui_rect xr = snap_zone_delete_rect(cw, ch, &lay.zones[zi]);
                if (mx >= xr.x && my >= xr.y && mx < xr.x + xr.w && my < xr.y + xr.h) {
                    s->hover_delete = zi;
                    s->hover_zone_idx = zi;
                    s->hover_edges = 0;
                    break;
                }
            }
        }

        if (s->hover_delete >= 0) {
            snap_cui_set_cursor_override(IDC_HAND);
        } else if (cres.hovered || s->drag_mode != SNAP_GRID_DRAG_NONE) {
            apply_canvas_cursor(s->drag_mode, s->hover_zone_idx, s->hover_edges, s->drag_edges);
        }

        if (!lay.builtin) {
            if (!cui_wants_keyboard(ui) && s->drag_mode == SNAP_GRID_DRAG_NONE && lay.zone_count > 0) {
                int mods = cui_key_mods(ui);
                if (cui_key_pressed(ui, CUI_KEY_TAB)) {
                    int delta = (mods & CUI_MOD_SHIFT) ? -1 : 1;
                    s->selected_zone_idx = (s->selected_zone_idx + delta + lay.zone_count) % lay.zone_count;
                } else {
                    int dx = cui_key_pressed(ui, CUI_KEY_RIGHT) ? 1 : (cui_key_pressed(ui, CUI_KEY_LEFT) ? -1 : 0);
                    int dy = cui_key_pressed(ui, CUI_KEY_DOWN) ? 1 : (cui_key_pressed(ui, CUI_KEY_UP) ? -1 : 0);
                    if ((dx || dy) && s->selected_zone_idx >= 0 && s->selected_zone_idx < lay.zone_count) {
                        snap_zone z = lay.zones[s->selected_zone_idx];
                        if (mods & CUI_MOD_SHIFT) { z.w += dx; z.h += dy; }
                        else { z.x += dx; z.y += dy; }
                        snap_layout edited = lay;
                        wada_err kerr;
                        wada_err_clear(&kerr);
                        if (snap_layout_update_zone(&edited, s->selected_zone_idx, &z, &kerr) == WADA_OK &&
                            snap_agent_save_custom_layout(s->agent, &edited, &kerr)) {
                            lay = edited;
                            s->error_banner[0] = '\0';
                        }
                    }
                }
            }
            if (!cui_wants_keyboard(ui) && s->drag_mode == SNAP_GRID_DRAG_NONE && lay.zone_count > 1 &&
                (cui_key_pressed(ui, CUI_KEY_BACKSPACE) || cui_key_pressed(ui, CUI_KEY_DELETE))) {
                request_delete_zone = true;
            }

            if (!cres.pressed) s->press_consumed = false;
            if (cres.pressed && inside && s->drag_mode == SNAP_GRID_DRAG_NONE && !s->press_consumed) {
                s->press_consumed = true;
                int hit_i = -1, hit_edges = 0;
                for (int i = 0; i < lay.zone_count; i++) {
                    int edges = snap_detect_zone_edges(mx, my, cw, ch, &lay.zones[i]);
                    if (edges >= 0) { hit_i = i; hit_edges = edges; break; }
                }
                if (s->hover_delete >= 0) {
                    s->selected_zone_idx = s->hover_delete;
                    request_delete_zone = true;
                } else if (hit_i >= 0) {
                    s->selected_zone_idx = hit_i;
                    s->drag_zone_idx = hit_i;
                    s->drag_edges = hit_edges;
                    s->drag_mode = (hit_edges != 0) ? SNAP_GRID_DRAG_RESIZE : SNAP_GRID_DRAG_MOVE;
                    s->drag_anchor_cx = cell_x;
                    s->drag_anchor_cy = cell_y;
                    s->drag_orig = lay.zones[hit_i];
                    s->drag_draft = lay.zones[hit_i];
                    s->drag_draft_valid = true;
                }
            } else if (cres.pressed && s->drag_mode != SNAP_GRID_DRAG_NONE) {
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
                }
                s->drag_draft = draft;
                snap_layout test_lay = lay;
                s->drag_draft_valid =
                    (snap_layout_update_zone(&test_lay, s->drag_zone_idx, &draft, NULL) == WADA_OK);
            } else if (!cres.pressed && s->drag_mode != SNAP_GRID_DRAG_NONE) {
                if (s->drag_draft_valid) {
                    snap_layout edited = lay;
                    wada_err err;
                    wada_err_clear(&err);
                    wada_status st = snap_layout_update_zone(&edited, s->drag_zone_idx, &s->drag_draft, &err);
                    if (st == WADA_OK && snap_agent_save_custom_layout(s->agent, &edited, &err)) {
                        s->error_banner[0] = '\0';
                        lay = edited;
                    } else {
                        snprintf(s->error_banner, sizeof s->error_banner, "%s", wada_err_msg(&err));
                    }
                }
                s->drag_mode = SNAP_GRID_DRAG_NONE;
            }
        }

        if (!lay.builtin) {
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 8, .wrap = true) {
                cui_text(ui, wada_tr("Drag a zone to move it, or its corner to resize it."),
                         .size = 12, .color = CUI_COLOR_TEXT_MUTED);
                if (cui_button(ui, wada_tr("Add zone"), .icon = CUI_ICON_PLUS,
                               .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM)) {
                    request_add_zone = true;
                }
            }
        }
    }

    if (name_committed && s->rename_buf[0]) {
        snap_layout edited = lay;
        snprintf(edited.name, sizeof edited.name, "%s", s->rename_buf);
        wada_err err;
        wada_err_clear(&err);
        if (!snap_agent_save_custom_layout(s->agent, &edited, &err)) {
            snprintf(s->error_banner, sizeof s->error_banner, "%s", wada_err_msg(&err));
        } else {
            s->error_banner[0] = '\0';
        }
    }

    if (request_add_zone) {
        snap_zone fresh;
        if (snap_layout_find_free_zone(&lay, &fresh)) {
            snap_layout edited = lay;
            wada_err aerr;
            wada_err_clear(&aerr);
            if (snap_layout_add_zone(&edited, &fresh, &aerr) == WADA_OK &&
                snap_agent_save_custom_layout(s->agent, &edited, &aerr)) {
                s->selected_zone_idx = edited.zone_count - 1;
                s->error_banner[0] = '\0';
            } else {
                snprintf(s->error_banner, sizeof s->error_banner, "%s", wada_tr("No free space left on 12×12 grid"));
            }
        } else {
            snprintf(s->error_banner, sizeof s->error_banner, "%s", wada_tr("No free space left on 12×12 grid"));
        }
    }

    if (request_delete_zone && lay.zone_count > 1) {
        snap_layout edited = lay;
        if (snap_layout_remove_zone(&edited, s->selected_zone_idx, NULL) == WADA_OK &&
            snap_agent_save_custom_layout(s->agent, &edited, NULL)) {
            if (s->selected_zone_idx >= edited.zone_count) s->selected_zone_idx = edited.zone_count - 1;
            s->error_banner[0] = '\0';
        }
    }

    if (request_duplicate) {
        char dup_name[SNAP_MAX_NAME_BYTES];
        snprintf(dup_name, sizeof dup_name, "%s 2", layout_display_name(&lay));
        wada_err err;
        wada_err_clear(&err);
        if (snap_agent_duplicate_layout(s->agent, lay.id, dup_name, &err)) {
            const snap_storage_snapshot *next = snap_agent_snapshot(s->agent);
            if (next && next->layouts.count > 0) {
                open_editor(s, &next->layouts.items[next->layouts.count - 1]);
            }
        } else {
            snprintf(s->error_banner, sizeof s->error_banner, "%s", wada_err_msg(&err));
        }
    }

    if (request_delete_layout) {
        wada_err err;
        wada_err_clear(&err);
        if (snap_agent_delete_layout(s->agent, lay.id, &err)) {
            s->edit_id[0] = '\0';
            s->tray_count = 0;
            s->error_banner[0] = '\0';
        } else {
            snprintf(s->error_banner, sizeof s->error_banner, "%s", wada_err_msg(&err));
        }
    }
}

static void compose_add_menu(cui_ctx *ui, snap_settings *s, const snap_storage_snapshot *snap,
                             int *pending_template, char *pending_add) {
    cui_popover(ui, "add_pop", .placement = CUI_PLACE_BOTTOM_END, .width = 220, .pad = 6, .gap = 2) {
        cui_menu_label(ui, wada_tr("Start from"));
        for (int t = 0; t < SNAP_TPL_COUNT; t++) {
            cui_push_id_int(ui, t);
            if (cui_menu_item_ex(ui, wada_tr(k_template_keys[t]),
                                 &(cui_menu_item_opts){.icon = CUI_ICON_LAYOUT_DASHBOARD})) {
                *pending_template = t;
                cui_popover_close(ui, "add_pop");
            }
            cui_pop_id(ui);
        }

        bool header = false;
        for (int i = 0; i < snap->layouts.count; i++) {
            const snap_layout *lay = &snap->layouts.items[i];
            if (tray_has_id(s, lay->id)) continue;
            if (!header) {
                cui_menu_separator(ui);
                cui_menu_label(ui, wada_tr("Add back to the tray"));
                header = true;
            }
            cui_push_id_int(ui, 100 + i);
            if (cui_menu_item_ex(ui, layout_display_name(lay),
                                 &(cui_menu_item_opts){.icon = CUI_ICON_LAYOUT_DASHBOARD})) {
                snprintf(pending_add, SNAP_MAX_ID_BYTES, "%s", lay->id);
                cui_popover_close(ui, "add_pop");
            }
            cui_pop_id(ui);
        }
    }
}

static void compose_tray_list(cui_ctx *ui, snap_settings *s, const snap_storage_snapshot *snap,
                              char *pending_remove, const char **pending_open) {
    cui_vec2 mouse = cui_mouse_pos(ui);
    bool mouse_down = cui_mouse_down(ui, CUI_MOUSE_LEFT);
    bool press_now = cui_mouse_clicked(ui, CUI_MOUSE_LEFT);
    bool release_now = !mouse_down && s->row_press >= 0;

    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .scroll_y = true, .gap = 6) {
        cui_reorder_begin(ui, "tray_list", s->tray_order, s->tray_count);
        for (int pos = 0; pos < s->tray_count; pos++) {
            int ididx = s->tray_order[pos];
            if (ididx < 0 || ididx >= s->tray_count) continue;
            int li = snap_layout_find(&snap->layouts, s->tray_ids[ididx]);
            if (li < 0) continue;
            const snap_layout *lay = &snap->layouts.items[li];
            bool selected = strcmp(lay->id, s->edit_id) == 0;

            cui_reorder_item_begin(ui, pos);
            bool row_hover = cui_rect_contains_pt(s->tray_row_rect[pos], mouse);
            char row_box[96];
            snprintf(row_box, sizeof row_box, "tray_row_%s", lay->id);
            cui_box(ui, .id = row_box, .width = CUI_FILL, .dir = CUI_ROW, .align = CUI_ALIGN_CENTER, .gap = 8) {
                snap_tray_item_thumb_data td = { lay, snap->prefs.light_theme };
                char cid[96];
                snprintf(cid, sizeof cid, "t_thumb_%s", lay->id);
                cui_canvas(ui, cid, CUI_PX(38), CUI_PX(24), snap_paint_tray_item_thumb, &td, sizeof td);
                cui_text(ui, layout_display_name(lay), .font = CUI_FONT_MEDIUM, .size = 13,
                         .nowrap = true, .width = CUI_FILL,
                         .color = selected ? CUI_COLOR_ACCENT : CUI_COLOR_FOREGROUND);
                bool remove_hit = cui_icon_button_ex(ui, CUI_ICON_X,
                    &(cui_button_opts){.variant = CUI_BUTTON_GHOST,
                                       .size = CUI_SIZE_SM,
                                       .color = row_hover ? CUI_COLOR_FOREGROUND : CUI_COLOR_BORDER,
                                       .tooltip = wada_tr("Remove from tray")});
                s->tray_x_rect[pos] = cui_last_rect(ui);
                if (remove_hit) snprintf(pending_remove, SNAP_MAX_ID_BYTES, "%s", lay->id);
            }
            if (press_now && row_hover && !cui_rect_contains_pt(s->tray_x_rect[pos], mouse)) {
                s->row_press = pos;
                s->row_press_at = mouse;
            }
            if (release_now && s->row_press == pos && row_hover &&
                fabsf(mouse.x - s->row_press_at.x) < 4.0f &&
                fabsf(mouse.y - s->row_press_at.y) < 4.0f) {
                *pending_open = lay->id;
            }
            s->tray_row_rect[pos] = cui_get_rect(ui, cui_make_id(ui, row_box));
            cui_reorder_item_end(ui);
        }
        if (release_now) s->row_press = -1;
        if (cui_reorder_end(ui)) {
            char next[SNAP_MAX_STACKS][SNAP_MAX_ID_BYTES];
            for (int i = 0; i < s->tray_count; i++) {
                int src = s->tray_order[i];
                if (src < 0 || src >= s->tray_count) src = i;
                snprintf(next[i], SNAP_MAX_ID_BYTES, "%s", s->tray_ids[src]);
            }
            memcpy(s->tray_ids, next, sizeof(next));
            for (int i = 0; i < s->tray_count; i++) s->tray_order[i] = i;
            tray_persist(s);
        }
    }
}

static void compose_snapping(cui_ctx *ui, snap_settings *s, const snap_storage_snapshot *snap) {
    tray_sync(s, snap);

    int pending_template = -1;
    bool pending_add_popover = s->want_add_popover;
    s->want_add_popover = false;
    char pending_add[SNAP_MAX_ID_BYTES] = {0};
    char pending_remove[SNAP_MAX_ID_BYTES] = {0};
    const char *pending_open = NULL;

    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 12) {
        cui_text(ui, wada_tr("Drag a window to the top of the screen, then drop it on a layout."),
                 .size = 12, .color = CUI_COLOR_TEXT_MUTED);

        cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 16) {
            cui_column(ui, .width = CUI_PX(236), .height = CUI_FILL, .gap = 8) {
                cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 8) {
                    cui_label(ui, wada_tr("In your tray"));
                    cui_spacer(ui);
                    if (cui_icon_button_ex(ui, CUI_ICON_PLUS,
                        &(cui_button_opts){.variant = CUI_BUTTON_SECONDARY, .size = CUI_SIZE_SM,
                                           .tooltip = wada_tr("Add layout")})) {
                        pending_add_popover = true;
                    }
                }
                if (pending_add_popover) cui_popover_toggle(ui, "add_pop");
                compose_add_menu(ui, s, snap, &pending_template, pending_add);

                if (s->tray_count == 0) {
                    cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .radius = 12.0f,
                            .border = 1.0f, .border_color = CUI_COLOR_BORDER_SUBTLE) {
                        if (cui_empty_state_ex(ui, wada_tr("Your tray is empty"), &(cui_empty_opts){
                                .icon = CUI_ICON_LAYOUT_DASHBOARD,
                                .description = wada_tr("Add a layout and it appears while you drag a window."),
                                .action = wada_tr("Add layout")})) {
                            s->want_add_popover = true;
                        }
                    }
                } else {
                    compose_tray_list(ui, s, snap, pending_remove, &pending_open);
                }
            }

            cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) {
                compose_editor(ui, s, snap);
            }
        }
    }

    if (pending_template >= 0) {
        bool tray_full = s->tray_count >= SNAP_TRAY_MAX_VISIBLE;
        /* A full tray still gets the new layout; it just waits outside it. */
        if (create_layout(s, pending_template) && tray_full) tray_full_banner(s);
        return;
    }
    if (pending_add[0]) {
        /* The drag tray draws at most SNAP_TRAY_MAX_VISIBLE cards; a longer
         * list would hold layouts that never appear while dragging. */
        bool tray_full = s->tray_count >= SNAP_TRAY_MAX_VISIBLE;
        if (!tray_full && !tray_has_id(s, pending_add)) {
            snprintf(s->tray_ids[s->tray_count], SNAP_MAX_ID_BYTES, "%s", pending_add);
            s->tray_count++;
            for (int i = 0; i < s->tray_count; i++) s->tray_order[i] = i;
            tray_persist(s);
        }
        int li = snap_layout_find(&snap->layouts, pending_add);
        if (li >= 0) open_editor(s, &snap->layouts.items[li]);
        if (tray_full) tray_full_banner(s);
    }
    if (pending_remove[0]) {
        int out = 0;
        for (int i = 0; i < s->tray_count; i++) {
            if (strcmp(s->tray_ids[i], pending_remove) != 0) {
                snprintf(s->tray_ids[out], SNAP_MAX_ID_BYTES, "%s", s->tray_ids[i]);
                out++;
            }
        }
        s->tray_count = out;
        for (int i = 0; i < out; i++) s->tray_order[i] = i;
        tray_persist(s);
    }
    if (pending_open) {
        int li = snap_layout_find(&snap->layouts, pending_open);
        if (li >= 0) open_editor(s, &snap->layouts.items[li]);
    }
}

typedef struct snap_hotkey_row {
    const char *action;
    const char *keys;
} snap_hotkey_row;

static const snap_hotkey_row k_hotkeys[] = {
    {"Fill", "Ctrl Alt Enter"},
    {"Halves", "Ctrl Alt ← → ↑ ↓"},
    {"Center", "Ctrl Alt C"},
    {"Next Display", "Ctrl Alt N"},
    {"Undo", "Ctrl Alt Z"},
};

static void flush_gap_draft(snap_settings *s) {
    if (!s || !s->gap_dirty || !s->agent) return;
    const snap_storage_snapshot *snap = snap_agent_snapshot(s->agent);
    if (snap) {
        snap_tray_config tray = snap->tray;
        tray.gap_px = floor((double)s->gap_draft + 0.5);
        snap_agent_save_tray_config(s->agent, &tray, NULL);
    }
    s->gap_dirty = false;
}

static void compose_general(cui_ctx *ui, snap_settings *s, const snap_storage_snapshot *snap) {
    snap_login_status login_st = snap_agent_login_status(s->agent);
    bool login_on = (login_st == SNAP_LOGIN_ENABLED);
    bool login_changed = false;
    bool hotkeys_on = snap->prefs.hotkeys_enabled;
    bool hotkeys_changed = false;
    if (!s->gap_dirty) s->gap_draft = (float)snap->tray.gap_px;
    float gap_px = s->gap_draft;
    bool do_export = false, do_import = false;

    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 10, .scroll_y = true) {
        cui_card(ui, .width = CUI_FILL, .pad = 16, .gap = 12) {
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 12) {
                cui_text(ui, wada_tr("Window Gap"));
                cui_spacer(ui);
                char gap_label[24];
                snprintf(gap_label, sizeof gap_label, "%.0f px", gap_px);
                cui_text(ui, gap_label, .size = 13, .color = CUI_COLOR_TEXT_MUTED);
            }
            if (cui_slider(ui, "##window_gap", &s->gap_draft, 0.0f, 24.0f, .step = 1.0f, .width = CUI_FILL)) {
                s->gap_dirty = true;
            }
        }

        cui_card(ui, .width = CUI_FILL, .pad = 16, .gap = 12) {
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 12) {
                cui_text(ui, wada_tr("Launch at Login"));
                cui_spacer(ui);
                cui_push_id(ui, "switch_login");
                if (cui_switch(ui, "", &login_on)) login_changed = true;
                cui_pop_id(ui);
            }
        }

        cui_card(ui, .width = CUI_FILL, .pad = 16, .gap = 12) {
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 12) {
                cui_text(ui, wada_tr("Keyboard Shortcuts"));
                cui_spacer(ui);
                cui_push_id(ui, "switch_hotkeys");
                if (cui_switch(ui, "", &hotkeys_on)) hotkeys_changed = true;
                cui_pop_id(ui);
            }
            cui_separator(ui);
            for (size_t i = 0; i < sizeof(k_hotkeys) / sizeof(k_hotkeys[0]); i++) {
                cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 10) {
                    cui_text(ui, wada_tr(k_hotkeys[i].action), .size = 13,
                             .color = hotkeys_on ? CUI_COLOR_FOREGROUND : CUI_COLOR_TEXT_MUTED);
                    cui_spacer(ui);
                    cui_kbd(ui, k_hotkeys[i].keys);
                }
            }
        }

        cui_spacer(ui);

        cui_row(ui, .width = CUI_FILL, .gap = 4) {
            if (cui_button(ui, wada_tr("Export Config…"), .variant = CUI_BUTTON_GHOST,
                           .color = CUI_COLOR_TEXT_MUTED, .size = CUI_SIZE_SM)) {
                do_export = true;
            }
            if (cui_button(ui, wada_tr("Import Config…"), .variant = CUI_BUTTON_GHOST,
                           .color = CUI_COLOR_TEXT_MUTED, .size = CUI_SIZE_SM)) {
                do_import = true;
            }
        }
        if (snap->incompatible_version && snap->diagnostic[0]) {
            cui_text(ui, snap->diagnostic, .size = 12, .color = CUI_COLOR_DANGER);
        }
    }

    if (s->gap_dirty && !cui_mouse_down(ui, CUI_MOUSE_LEFT)) {
        flush_gap_draft(s);
    }
    if (login_changed) snap_agent_set_login_enabled(s->agent, login_on);
    if (hotkeys_changed) snap_agent_set_hotkeys_enabled(s->agent, hotkeys_on);
    if (do_export) snap_agent_export_config_interactive(s->agent);
    if (do_import) snap_agent_import_config_interactive(s->agent);
}

/* ---- Workspaces Tab ---- */

static int find_ws_idx(const snap_storage_snapshot *snap, const char *id) {
    if (!snap || !id || !id[0]) return -1;
    for (int i = 0; i < snap->groups.count; i++) {
        if (strcmp(snap->groups.items[i].id, id) == 0) return i;
    }
    return -1;
}

static void sync_ws_buffers(snap_settings *s, const snap_group *grp) {
    if (!grp) return;
    if (strcmp(s->ws_rename_for_id, grp->id) != 0) {
        snprintf(s->ws_rename_for_id, sizeof s->ws_rename_for_id, "%s", grp->id);
        snprintf(s->ws_rename_buf, sizeof s->ws_rename_buf, "%s", grp->name);
        s->ws_selected_entry = 0;
        s->ws_hover_entry = -1;
        s->ws_args_for_id[0] = '\0';
        s->ws_args_for_idx = -1;
        s->ws_args_dirty = false;
    }
    if (s->ws_selected_entry < 0 || s->ws_selected_entry >= grp->window_count) {
        s->ws_selected_entry = 0;
    }
    if (grp->window_count > 0 &&
        (strcmp(s->ws_args_for_id, grp->id) != 0 || s->ws_args_for_idx != s->ws_selected_entry)) {
        snprintf(s->ws_args_for_id, sizeof s->ws_args_for_id, "%s", grp->id);
        s->ws_args_for_idx = s->ws_selected_entry;
        snprintf(s->ws_args_buf, sizeof s->ws_args_buf, "%s",
                 grp->windows[s->ws_selected_entry].launch_args);
        s->ws_args_dirty = false;
    }
}

static void commit_ws_args(snap_settings *s, const snap_group *grp, int entry_idx) {
    if (!s || !grp || entry_idx < 0 || entry_idx >= grp->window_count) return;
    snap_group *edited = (snap_group *)calloc(1, sizeof *edited);
    if (!edited) return;
    *edited = *grp;
    snprintf(edited->windows[entry_idx].launch_args,
             sizeof edited->windows[entry_idx].launch_args, "%s", s->ws_args_buf);
    wada_err err;
    wada_err_clear(&err);
    snap_agent_save_workspace(s->agent, edited, &err);
    free(edited);
    s->ws_args_dirty = false;
}

static void compose_workspaces(cui_ctx *ui, snap_settings *s, const snap_storage_snapshot *snap) {
    int sel_idx = find_ws_idx(snap, s->ws_selected_id);
    if (sel_idx < 0 && snap->groups.count > 0) {
        snprintf(s->ws_selected_id, sizeof s->ws_selected_id, "%s", snap->groups.items[0].id);
        sel_idx = 0;
    }
    const snap_group *sel_grp = (sel_idx >= 0) ? &snap->groups.items[sel_idx] : NULL;
    if (sel_grp) sync_ws_buffers(s, sel_grp);

    bool request_capture = false;
    char pending_select[SNAP_MAX_ID_BYTES] = {0};
    char pending_restore[SNAP_MAX_ID_BYTES] = {0};
    bool pending_cancel_restore = false;
    char pending_update[SNAP_MAX_ID_BYTES] = {0};
    char pending_delete[SNAP_MAX_ID_BYTES] = {0};
    bool name_committed = false;
    int toggle_entry_idx = -1;
    bool toggle_entry_val = false;
    int remove_entry_idx = -1;
    int select_entry_idx = -1;
    bool commit_args_now = false;
    bool restoring = snap_agent_is_restoring_workspace(s->agent);

    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 12) {
        cui_text(ui, wada_tr("Save your open apps and window positions, then restore and launch them anytime."),
                 .size = 12, .color = CUI_COLOR_TEXT_MUTED);

        cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 16) {
            /* Left pane: Saved workspaces list */
            cui_column(ui, .width = CUI_PX(236), .height = CUI_FILL, .gap = 8) {
                cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 8) {
                    cui_label(ui, wada_tr("Saved workspaces"));
                    cui_spacer(ui);
                    if (cui_icon_button_ex(ui, CUI_ICON_PLUS,
                        &(cui_button_opts){.variant = CUI_BUTTON_SECONDARY, .size = CUI_SIZE_SM,
                                           .tooltip = wada_tr("Save current windows")})) {
                        request_capture = true;
                    }
                }

                if (snap->groups.count == 0) {
                    cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .radius = 12.0f,
                            .border = 1.0f, .border_color = CUI_COLOR_BORDER_SUBTLE) {
                        if (cui_empty_state_ex(ui, wada_tr("No workspaces yet"), &(cui_empty_opts){
                                .icon = CUI_ICON_LAYERS,
                                .description = wada_tr("Arrange your apps, then capture them to restore later."),
                                .action = wada_tr("Save current windows")})) {
                            request_capture = true;
                        }
                    }
                } else {
                    cui_vec2 mouse = cui_mouse_pos(ui);
                    bool clicked = cui_mouse_clicked(ui, CUI_MOUSE_LEFT);
                    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .scroll_y = true, .gap = 4) {
                        for (int i = 0; i < snap->groups.count; i++) {
                            const snap_group *g = &snap->groups.items[i];
                            bool selected = (i == sel_idx);
                            bool row_hover = cui_rect_contains_pt(s->ws_row_rect[i], mouse);
                            char row_id[48];
                            snprintf(row_id, sizeof row_id, "ws_row_%d", i);
                            cui_push_id_int(ui, i);
                            cui_box(ui, .id = row_id, .width = CUI_FILL, .dir = CUI_ROW,
                                    .align = CUI_ALIGN_CENTER, .gap = 8,
                                    .pad_x = 8.0f, .pad_y = 6.0f, .radius = 8.0f,
                                    .bg = selected ? CUI_COLOR_ACCENT_SUBTLE
                                                   : (row_hover ? CUI_COLOR_HOVER : (cui_color){0})) {
                                snap_workspace_thumb_data td = { g, snap->prefs.light_theme };
                                char cid[96];
                                snprintf(cid, sizeof cid, "ws_thumb_%s", g->id);
                                cui_canvas(ui, cid, CUI_PX(38), CUI_PX(24),
                                           snap_paint_workspace_thumb, &td, sizeof td);
                                cui_column(ui, .width = CUI_FILL, .gap = 1) {
                                    cui_text(ui, g->name, .font = CUI_FONT_MEDIUM, .size = 13,
                                             .nowrap = true, .width = CUI_FILL,
                                             .color = selected ? CUI_COLOR_ACCENT : CUI_COLOR_FOREGROUND);
                                    char cnt_buf[32];
                                    snprintf(cnt_buf, sizeof cnt_buf, "%d %s", g->window_count,
                                             g->window_count == 1 ? wada_tr("App") : wada_tr("Apps"));
                                    cui_text(ui, cnt_buf, .size = 11, .color = CUI_COLOR_TEXT_MUTED);
                                }
                                if (cui_icon_button_ex(ui, CUI_ICON_PLAY,
                                    &(cui_button_opts){.variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM,
                                                       .color = row_hover ? CUI_COLOR_FOREGROUND : CUI_COLOR_TEXT_MUTED,
                                                       .tooltip = wada_tr("Restore")})) {
                                    snprintf(pending_restore, sizeof pending_restore, "%s", g->id);
                                }
                                s->ws_play_rect[i] = cui_last_rect(ui);
                            }
                            s->ws_row_rect[i] = cui_get_rect(ui, cui_make_id(ui, row_id));
                            if (clicked && row_hover && !cui_rect_contains_pt(s->ws_play_rect[i], mouse)) {
                                snprintf(pending_select, sizeof pending_select, "%s", g->id);
                            }
                            cui_pop_id(ui);
                        }
                    }
                }
            }

            /* Right pane: Selected workspace editor */
            cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 10) {
                if (!sel_grp) {
                    cui_spacer(ui);
                    cui_text(ui, wada_tr("Arrange your apps, then capture them to restore later."),
                             .size = 13, .color = CUI_COLOR_TEXT_MUTED);
                    cui_spacer(ui);
                } else {
                    cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 8) {
                        if (cui_inline_edit_ex(ui, "ws_name", s->ws_rename_buf, sizeof s->ws_rename_buf,
                                               &(cui_inline_edit_opts){.font = CUI_FONT_MEDIUM, .size = 20.0f,
                                                                       .placeholder = wada_tr("Workspace Name")})) {
                            name_committed = true;
                        }
                        cui_spacer(ui);
                        if (restoring) {
                            if (cui_button(ui, wada_tr("Cancel"), .variant = CUI_BUTTON_SECONDARY,
                                           .size = CUI_SIZE_SM)) {
                                pending_cancel_restore = true;
                            }
                        } else {
                            if (cui_button(ui, wada_tr("Restore"), .icon = CUI_ICON_PLAY,
                                           .variant = CUI_BUTTON_PRIMARY, .size = CUI_SIZE_SM)) {
                                snprintf(pending_restore, sizeof pending_restore, "%s", sel_grp->id);
                            }
                        }
                        if (cui_icon_button_ex(ui, CUI_ICON_REFRESH_CW,
                            &(cui_button_opts){.variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM,
                                               .tooltip = wada_tr("Update from current windows")})) {
                            snprintf(pending_update, sizeof pending_update, "%s", sel_grp->id);
                        }
                        if (cui_icon_button_ex(ui, CUI_ICON_TRASH_2,
                            &(cui_button_opts){.variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM,
                                               .tooltip = wada_tr("Delete")})) {
                            snprintf(pending_delete, sizeof pending_delete, "%s", sel_grp->id);
                        }
                    }

                    if (s->error_banner[0]) {
                        cui_text(ui, s->error_banner, .size = 12, .color = CUI_COLOR_DANGER);
                    }

                    snap_workspace_preview_data pd = {
                        sel_grp, s->ws_selected_entry, s->ws_hover_entry, snap->prefs.light_theme
                    };
                    cui_canvas_result cres = cui_canvas(ui, "ws_preview_canvas", CUI_FILL, CUI_PX(216),
                                                        snap_paint_workspace_preview, &pd, sizeof pd);
                    float hit_x = cres.rect.x + cres.mouse.x;
                    float hit_y = cres.rect.y + cres.mouse.y;
                    if (cres.hovered) {
                        s->ws_hover_entry = snap_workspace_hit_test(cres.rect, sel_grp, hit_x, hit_y);
                        if (s->ws_hover_entry >= 0) snap_cui_set_cursor_override(IDC_HAND);
                    } else {
                        s->ws_hover_entry = -1;
                    }
                    if (cres.clicked) {
                        int hit = snap_workspace_hit_test(cres.rect, sel_grp, hit_x, hit_y);
                        if (hit >= 0) select_entry_idx = hit;
                    }

                    cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 8, .pad_x = 2.0f) {
                        cui_label(ui, wada_tr("Apps"));
                        char count_str[24];
                        snprintf(count_str, sizeof count_str, "%d", sel_grp->window_count);
                        cui_badge(ui, count_str, .size = CUI_SIZE_SM);
                        cui_spacer(ui);
                        cui_text(ui, wada_tr("Auto-launch"), .size = 11, .color = CUI_COLOR_TEXT_MUTED);
                        if (sel_grp->window_count > 1) cui_gap(ui, 34.0f);
                    }

                    cui_vec2 emouse = cui_mouse_pos(ui);
                    bool eclicked = cui_mouse_clicked(ui, CUI_MOUSE_LEFT);
                    cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .scroll_y = true,
                            .bg = CUI_COLOR_SURFACE, .border = 1.0f,
                            .border_color = CUI_COLOR_BORDER_SUBTLE, .radius = 12.0f, .clip = true) {
                        for (int i = 0; i < sel_grp->window_count; i++) {
                            if (i > 0) cui_separator(ui);
                            const snap_group_entry *e = &sel_grp->windows[i];
                            bool esel = (i == s->ws_selected_entry);
                            bool erow_hover = cui_rect_contains_pt(s->ws_entry_row_rect[i], emouse);

                            char hdr_id[48];
                            snprintf(hdr_id, sizeof hdr_id, "ws_entry_hdr_%d", i);
                            cui_push_id_int(ui, 1000 + i);
                            cui_column(ui, .width = CUI_FILL,
                                       .bg = esel ? CUI_COLOR_ACCENT_SUBTLE
                                                  : (erow_hover ? CUI_COLOR_HOVER : (cui_color){0})) {
                                cui_row(ui, .id = hdr_id, .width = CUI_FILL, .align = CUI_ALIGN_CENTER,
                                        .gap = 10, .pad_x = 12.0f, .pad_y = 8.0f) {
                                    char num[8];
                                    snprintf(num, sizeof num, "%d", i + 1);
                                    cui_badge(ui, num, .size = CUI_SIZE_SM,
                                              .tone = esel ? CUI_TONE_ACCENT : CUI_TONE_NEUTRAL);

                                    const char *title = e->app_name[0] ? e->app_name : e->bundle_id;
                                    cui_text(ui, title, .font = CUI_FONT_MEDIUM, .size = 13,
                                             .nowrap = true, .width = CUI_FILL);

                                    if (!esel && e->launch_args[0]) {
                                        cui_box(ui, .max_width = 140.0f, .clip = true) {
                                            cui_text(ui, e->launch_args, .size = 11,
                                                     .color = CUI_COLOR_TEXT_MUTED, .nowrap = true);
                                        }
                                    }

                                    cui_row(ui, .id = "ws_ctrl_grp", .align = CUI_ALIGN_CENTER, .gap = 6) {
                                        bool launch_val = e->launch_if_missing;
                                        cui_push_id(ui, "ws_launch_sw");
                                        if (cui_switch(ui, "", &launch_val,
                                                       .disabled = (e->app_path[0] == '\0'))) {
                                            toggle_entry_idx = i;
                                            toggle_entry_val = launch_val;
                                        }
                                        cui_pop_id(ui);

                                        if (sel_grp->window_count > 1) {
                                            if (cui_icon_button_ex(ui, CUI_ICON_X,
                                                &(cui_button_opts){.variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM,
                                                                   .color = erow_hover ? CUI_COLOR_FOREGROUND : CUI_COLOR_TEXT_MUTED,
                                                                   .tooltip = wada_tr("Remove app")})) {
                                                remove_entry_idx = i;
                                            }
                                        }
                                    }
                                    s->ws_entry_ctrl_rect[i] = cui_get_rect(ui, cui_make_id(ui, "ws_ctrl_grp"));
                                }
                                s->ws_entry_row_rect[i] = cui_get_rect(ui, cui_make_id(ui, hdr_id));
                                if (eclicked && erow_hover && !cui_rect_contains_pt(s->ws_entry_ctrl_rect[i], emouse)) {
                                    select_entry_idx = i;
                                }

                                if (esel) {
                                    cui_column(ui, .width = CUI_FILL, .gap = 6,
                                               .pad_left = 38.0f, .pad_right = 12.0f, .pad_bottom = 10.0f) {
                                        cui_text(ui, e->app_path[0] ? e->app_path : wada_tr("Path unavailable (rearrange only)"),
                                                 .size = 11, .nowrap = true, .width = CUI_FILL,
                                                 .color = CUI_COLOR_TEXT_MUTED);
                                        if (e->app_path[0]) {
                                            int ev = cui_input_ex(ui, "ws_launch_args", s->ws_args_buf, sizeof s->ws_args_buf,
                                                                  &(cui_input_opts){.placeholder = wada_tr("Launch arguments or URL"),
                                                                                    .size = CUI_SIZE_SM, .width = CUI_FILL});
                                            if (ev & CUI_CHANGED) s->ws_args_dirty = true;
                                            if ((ev & (CUI_SUBMITTED | CUI_BLURRED)) && s->ws_args_dirty) {
                                                commit_args_now = true;
                                            }
                                        }
                                    }
                                }
                            }
                            cui_pop_id(ui);
                        }
                    }
                }
            }
        }
    }

    if (sel_grp && commit_args_now) {
        commit_ws_args(s, sel_grp, s->ws_selected_entry);
    }
    if (sel_grp && s->ws_args_dirty && (pending_restore[0] || pending_select[0] || select_entry_idx >= 0)) {
        commit_ws_args(s, sel_grp, s->ws_selected_entry);
        sel_idx = find_ws_idx(snap, s->ws_selected_id);
        sel_grp = (sel_idx >= 0) ? &snap->groups.items[sel_idx] : NULL;
    }

    if (request_capture) {
        char new_id[SNAP_MAX_ID_BYTES] = {0};
        wada_err err;
        wada_err_clear(&err);
        if (snap_agent_capture_workspace(s->agent, NULL, new_id, sizeof new_id, &err)) {
            snprintf(s->ws_selected_id, sizeof s->ws_selected_id, "%s", new_id);
            s->ws_rename_for_id[0] = '\0';
            s->error_banner[0] = '\0';
        } else if (err.msg[0]) {
            snprintf(s->error_banner, sizeof s->error_banner, "%s", wada_err_msg(&err));
        }
        return;
    }

    if (pending_cancel_restore) {
        snap_agent_cancel_workspace_restore(s->agent);
        return;
    }

    if (pending_restore[0]) {
        snap_agent_restore_workspace(s->agent, pending_restore);
        return;
    }

    if (pending_update[0]) {
        wada_err err;
        wada_err_clear(&err);
        if (!snap_agent_update_workspace_from_live(s->agent, pending_update, &err)) {
            snprintf(s->error_banner, sizeof s->error_banner, "%s", wada_err_msg(&err));
        } else {
            s->ws_args_for_idx = -1;
            s->ws_args_dirty = false;
            s->error_banner[0] = '\0';
        }
        return;
    }

    if (pending_delete[0]) {
        wada_err err;
        wada_err_clear(&err);
        if (snap_agent_delete_workspace(s->agent, pending_delete, &err)) {
            s->ws_selected_id[0] = '\0';
            s->ws_rename_for_id[0] = '\0';
            s->error_banner[0] = '\0';
        } else {
            snprintf(s->error_banner, sizeof s->error_banner, "%s", wada_err_msg(&err));
        }
        return;
    }

    if (sel_grp && name_committed && s->ws_rename_buf[0]) {
        snap_group *edited = (snap_group *)calloc(1, sizeof *edited);
        if (edited) {
            *edited = *sel_grp;
            snprintf(edited->name, sizeof edited->name, "%s", s->ws_rename_buf);
            wada_err err;
            wada_err_clear(&err);
            if (!snap_agent_save_workspace(s->agent, edited, &err)) {
                snprintf(s->error_banner, sizeof s->error_banner, "%s", wada_err_msg(&err));
            } else {
                s->error_banner[0] = '\0';
            }
            free(edited);
        }
        return;
    }

    if (sel_grp && toggle_entry_idx >= 0 && toggle_entry_idx < sel_grp->window_count) {
        snap_group *edited = (snap_group *)calloc(1, sizeof *edited);
        if (edited) {
            *edited = *sel_grp;
            edited->windows[toggle_entry_idx].launch_if_missing = toggle_entry_val;
            wada_err err;
            wada_err_clear(&err);
            snap_agent_save_workspace(s->agent, edited, &err);
            free(edited);
        }
        return;
    }

    if (sel_grp && remove_entry_idx >= 0 && remove_entry_idx < sel_grp->window_count) {
        snap_group *edited = (snap_group *)calloc(1, sizeof *edited);
        if (edited) {
            *edited = *sel_grp;
            if (snap_group_remove_entry(edited, remove_entry_idx)) {
                wada_err err;
                wada_err_clear(&err);
                snap_agent_save_workspace(s->agent, edited, &err);
                if (s->ws_selected_entry >= edited->window_count) {
                    s->ws_selected_entry = edited->window_count > 0 ? edited->window_count - 1 : 0;
                }
                s->ws_args_for_idx = -1;
            }
            free(edited);
        }
        return;
    }

    if (pending_select[0]) {
        snprintf(s->ws_selected_id, sizeof s->ws_selected_id, "%s", pending_select);
        s->error_banner[0] = '\0';
    }
    if (select_entry_idx >= 0) {
        s->ws_selected_entry = select_entry_idx;
    }
}

static void settings_compose(cui_ctx *ui, void *user) {
    snap_settings *s = (snap_settings *)user;
    if (!s || !s->agent) return;
    const snap_storage_snapshot *snap = snap_agent_snapshot(s->agent);
    if (!snap) return;

    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad = 20, .gap = 14) {
        const char *tabs[3] = {wada_tr("Snapping"), wada_tr("Workspaces"), wada_tr("General")};
        const char *icons[3] = {CUI_ICON_LAYOUT_DASHBOARD, CUI_ICON_LAYERS, CUI_ICON_SETTINGS};
        if (cui_segmented_ex(ui, "snap_nav", tabs, 3, &s->active_tab,
                             &(cui_segmented_opts){.size = CUI_SIZE_SM, .icons = icons})) {
            flush_gap_draft(s);
            s->error_banner[0] = '\0';
        }

        if (s->active_tab == SNAP_SETTINGS_TAB_GENERAL) {
            compose_general(ui, s, snap);
        } else if (s->active_tab == SNAP_SETTINGS_TAB_WORKSPACES) {
            compose_workspaces(ui, s, snap);
        } else {
            compose_snapping(ui, s, snap);
        }
    }
}

static void settings_on_close(void *user) {
    snap_settings *s = (snap_settings *)user;
    if (s) flush_gap_draft(s);
    if (s && s->agent) snap_agent_settings_closed(s->agent);
}

snap_settings *snap_settings_create(snap_agent *agent) {
    snap_settings *s = (snap_settings *)calloc(1, sizeof *s);
    if (!s) return NULL;
    s->agent = agent;
    s->row_press = -1;
    s->hover_delete = -1;
    s->ws_hover_entry = -1;
    s->ws_args_for_idx = -1;
    return s;
}

void snap_settings_destroy(snap_settings *s) {
    if (!s) return;
    if (s->win) {
        snap_cui_window_destroy(s->win);
        s->win = NULL;
    }
    free(s);
}

void snap_settings_show(snap_settings *s, int tab_index) {
    if (!s || !s->agent) return;
    s->active_tab = tab_index;
    const snap_storage_snapshot *snap = snap_agent_snapshot(s->agent);
    bool light = snap ? snap->prefs.light_theme : false;

    if (!s->win) {
        s->win = snap_cui_window_create(wada_tr("Settings"), 880, 640, 720, 600,
                                        light, settings_compose, settings_on_close, s);
    } else {
        snap_cui_window_set_title(s->win, wada_tr("Settings"));
        snap_cui_window_set_light_theme(s->win, light);
    }
    if (s->win) snap_cui_window_show(s->win);
}

void snap_settings_select_workspace(snap_settings *s, const char *group_id) {
    if (!s || !group_id) return;
    snprintf(s->ws_selected_id, sizeof s->ws_selected_id, "%s", group_id);
    s->ws_rename_for_id[0] = '\0';
    s->ws_selected_entry = 0;
    s->ws_args_for_idx = -1;
    if (s->win) snap_cui_window_request_redraw(s->win);
}

void snap_settings_reload(snap_settings *s) {
    if (!s || !s->win || !s->agent) return;
    const snap_storage_snapshot *snap = snap_agent_snapshot(s->agent);
    if (snap) {
        snap_cui_window_set_light_theme(s->win, snap->prefs.light_theme);
    }
    snap_cui_window_request_redraw(s->win);
}

HWND snap_settings_hwnd(const snap_settings *s) {
    return (s && s->win) ? snap_cui_window_hwnd(s->win) : NULL;
}
