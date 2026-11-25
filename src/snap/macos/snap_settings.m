/* Wada Snap — Settings: two panes. Snapping (what happens when you drag a
 * window, and the layouts in the tray) and General. */
#import "snap_settings.h"
#import "snap_agent.h"
#import "snap_cui_view.h"
#import "snap_settings_canvas.h"

#include "snap_layout.h"
#include "wada_i18n.h"

#include <cui.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef enum snap_settings_screen {
    SNAP_SCREEN_MAIN = 0,
    SNAP_SCREEN_EDITOR = 1
} snap_settings_screen;

typedef enum snap_grid_drag_mode {
    SNAP_GRID_DRAG_NONE = 0,
    SNAP_GRID_DRAG_MOVE = 1,
    SNAP_GRID_DRAG_RESIZE = 2,
    SNAP_GRID_DRAG_CREATE = 3
} snap_grid_drag_mode;

typedef struct snap_settings_ui_state {
    __unsafe_unretained id<SnapSettingsDataSource> agent;
    int active_tab;
    int screen;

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
    char rename_buf[SNAP_MAX_NAME_BYTES];
    char rename_for_id[SNAP_MAX_ID_BYTES];

    /* Tray order as shown in Snapping */
    char tray_ids[SNAP_MAX_STACKS][SNAP_MAX_ID_BYTES];
    const char *tray_id_ptrs[SNAP_MAX_STACKS];
    int tray_count;
    int tray_order[SNAP_MAX_STACKS];
    cui_rect tray_row_rect[SNAP_MAX_STACKS];   /* last frame's row, for reading order */

    bool advanced_open;
    bool want_add_popover;      /* set by a control drawn after its popover */
    char error_banner[192];
} snap_settings_ui_state;

/* Accessibility: register the control that was just drawn. CUI knows the rect
 * and nothing else, so the role, name and state come from here. */
static void a11y_reg(cui_ctx *ui, int role, const char *label, const char *value,
                     bool enabled, bool selected) {
    snap_a11y_add(role, label, value, cui_last_rect(ui), enabled, selected);
}

static void a11y_regf(cui_ctx *ui, int role, const char *value, bool enabled, bool selected,
                      const char *fmt, ...) {
    char label[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(label, sizeof label, fmt, ap);
    va_end(ap);
    a11y_reg(ui, role, label, value, enabled, selected);
}

/* ---- Names ---- */

static const char *layout_display_name(const snap_layout *lay) {
    if (!lay) return "";
    return lay->builtin ? wada_tr(lay->name) : lay->name;
}

static int next_zone_number(const snap_layout *lay) {
    int max_n = lay->zone_count;
    for (int i = 0; i < lay->zone_count; i++) {
        int n = 0;
        if (sscanf(lay->zones[i].id, "z%d", &n) == 1 && n > max_n) max_n = n;
    }
    return max_n + 1;
}

/* ---- Tray: one ordered list of layouts ---- */

/* Re-read the tray when the stored set of layouts changes, so an edit made
 * elsewhere (a new layout, an import) shows up without losing a drag. */
static void tray_sync(snap_settings_ui_state *s, const snap_storage_snapshot *snap) {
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

static void tray_persist(snap_settings_ui_state *s) {
    const snap_storage_snapshot *snap = [s->agent snapshot];
    if (!snap) return;
    snap_tray_config tray = snap->tray;
    if (snap_tray_set_ids(&tray, &snap->layouts, s->tray_ids, s->tray_count, NULL) != WADA_OK) {
        return;
    }
    [s->agent saveTrayConfig:&tray errorOut:NULL];
}

static bool tray_has_id(const snap_settings_ui_state *s, const char *id) {
    for (int i = 0; i < s->tray_count; i++) {
        if (strcmp(s->tray_ids[i], id) == 0) return true;
    }
    return false;
}

/* ---- Layout templates ---- */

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

/* Duplicate the split built-in (which also puts the copy in the tray), reshape
 * it, and open it. One click, one new layout. */
static bool create_layout(snap_settings_ui_state *s, int tpl) {
    wada_err err;
    wada_err_clear(&err);
    if (![s->agent duplicateLayout:SNAP_BUILTIN_SPLIT_ID
                           newName:wada_tr("Custom Layout")
                          errorOut:&err]) {
        snprintf(s->error_banner, sizeof s->error_banner, "%s", wada_err_msg(&err));
        return false;
    }
    const snap_storage_snapshot *snap = [s->agent snapshot];
    if (!snap || snap->layouts.count <= 0) return false;
    int idx = snap->layouts.count - 1;
    snap_layout lay = snap->layouts.items[idx];
    layout_apply_template(&lay, tpl);
    if (![s->agent saveCustomLayout:&lay errorOut:&err]) {
        snprintf(s->error_banner, sizeof s->error_banner, "%s", wada_err_msg(&err));
        return false;
    }
    snprintf(s->edit_id, sizeof s->edit_id, "%s", lay.id);
    s->selected_zone_idx = 0;
    s->drag_mode = SNAP_GRID_DRAG_NONE;
    s->screen = SNAP_SCREEN_EDITOR;
    s->error_banner[0] = '\0';
    return true;
}

static void open_editor(snap_settings_ui_state *s, const snap_layout *lay) {
    if (!lay) return;
    snprintf(s->edit_id, sizeof s->edit_id, "%s", lay->id);
    s->screen = SNAP_SCREEN_EDITOR;
    s->selected_zone_idx = 0;
    s->drag_mode = SNAP_GRID_DRAG_NONE;
    s->hover_zone_idx = -1;
    s->hover_edges = 0;
    s->error_banner[0] = '\0';
}

static void sync_rename_buffer(snap_settings_ui_state *s, const snap_layout *lay) {
    if (!lay) return;
    if (strcmp(s->rename_for_id, lay->id) != 0) {
        snprintf(s->rename_for_id, sizeof s->rename_for_id, "%s", lay->id);
        snprintf(s->rename_buf, sizeof s->rename_buf, "%s", lay->name);
    }
}

static void apply_canvas_cursor(snap_grid_drag_mode drag_mode, int hover_zone, int hover_edges, int drag_edges) {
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

/* ---- Editor ---- */

static void compose_editor(cui_ctx *ui, snap_settings_ui_state *s, const snap_storage_snapshot *snap) {
    int idx = snap_layout_find(&snap->layouts, s->edit_id);
    if (idx < 0) {
        s->screen = SNAP_SCREEN_MAIN;
        return;
    }
    snap_layout lay = snap->layouts.items[idx];
    if (s->selected_zone_idx < 0 || s->selected_zone_idx >= lay.zone_count) s->selected_zone_idx = 0;
    sync_rename_buffer(s, &lay);

    bool request_back = false;
    bool request_duplicate = false;
    bool request_delete_layout = false;
    bool request_delete_zone = false;
    bool request_add_zone = false;
    bool name_committed = false;

    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 12) {
        /* Toolbar */
        cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 8) {
            bool back_hit = cui_button(ui, wada_tr("Snapping"), .icon = CUI_ICON_ARROW_LEFT,
                                       .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM);
            a11y_regf(ui, SNAP_A11Y_BUTTON, NULL, true, false, "%s %s",
                      wada_tr("Back to"), wada_tr("Snapping"));
            if (back_hit) request_back = true;
            cui_spacer(ui);
            /* Duplicating is the only way to change a built-in, so it is the
             * primary action there rather than a missing control. */
            bool dup_hit = cui_button(ui, wada_tr("Duplicate"), .icon = CUI_ICON_COPY,
                                      .variant = lay.builtin ? CUI_BUTTON_PRIMARY : CUI_BUTTON_SECONDARY,
                                      .size = CUI_SIZE_SM);
            a11y_regf(ui, SNAP_A11Y_BUTTON, NULL, true, false, "%s %s",
                      wada_tr("Duplicate"), layout_display_name(&lay));
            if (dup_hit) request_duplicate = true;
            if (!lay.builtin) {
                bool del_hit = cui_icon_button_ex(ui, CUI_ICON_TRASH_2,
                                                  &(cui_button_opts){.variant = CUI_BUTTON_GHOST,
                                                                     .size = CUI_SIZE_SM,
                                                                     .tooltip = wada_tr("Delete")});
                a11y_regf(ui, SNAP_A11Y_BUTTON, NULL, true, false, "%s %s",
                          wada_tr("Delete"), layout_display_name(&lay));
                if (del_hit) request_delete_layout = true;
            }
        }

        /* Name */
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
                a11y_reg(ui, SNAP_A11Y_TEXTFIELD, wada_tr("Layout Name"), s->rename_buf, true, false);
            }
        }

        if (lay.builtin) {
            cui_muted(ui, wada_tr("Built-in layouts can't be changed. Duplicate one to make it yours."));
        }

        if (s->error_banner[0]) {
            cui_text(ui, s->error_banner, .size = 12, .color = CUI_COLOR_DANGER);
        }

        /* The screen you are arranging windows on */
        snap_grid_canvas_data cd;
        memset(&cd, 0, sizeof cd);
        cd.layout = lay;
        cd.selected_zone = s->selected_zone_idx;
        cd.hover_zone = s->hover_zone_idx;
        cd.hover_edges = s->hover_edges;
        cd.has_draft = (s->drag_mode != SNAP_GRID_DRAG_NONE);
        cd.draft_is_new = (s->drag_mode == SNAP_GRID_DRAG_CREATE);
        cd.draft_zone = s->drag_draft;
        cd.draft_valid = s->drag_draft_valid;
        cd.light_theme = snap->prefs.light_theme;
        cd.readonly = lay.builtin;
        cd.dragging = (s->drag_mode != SNAP_GRID_DRAG_NONE);

        cui_canvas_result cres = cui_canvas(ui, "snap_grid_canvas", CUI_FILL, CUI_FILL,
                                            snap_paint_grid_canvas, &cd, sizeof cd);
        /* The canvas is drag-edited; describe it so the layout is not a void. */
        {
            char zones[96];
            wada_trf(zones, sizeof zones,
                     lay.zone_count == 1 ? "%d zone" : "%d zones", lay.zone_count);
            char desc[220];
            if (lay.builtin) {
                wada_trf(desc, sizeof desc, "%s, %s, %s",
                         layout_display_name(&lay), zones, wada_tr("Built-in"));
            } else {
                wada_trf(desc, sizeof desc, "%s, %s", layout_display_name(&lay), zones);
            }
            a11y_reg(ui, SNAP_A11Y_TEXT, desc, NULL, true, false);
            if (!lay.builtin && lay.zone_count > 0 &&
                s->selected_zone_idx >= 0 && s->selected_zone_idx < lay.zone_count) {
                char sel[160];
                wada_trf(sel, sizeof sel, "%s %d %s %d", wada_tr("Selected zone"),
                         s->selected_zone_idx + 1, wada_tr("of"), lay.zone_count);
                snap_a11y_add(SNAP_A11Y_TEXT, sel, NULL,
                              (cui_rect){cres.rect.x + 8.0f, cres.rect.y + 8.0f, 260.0f, 22.0f},
                              true, false);
            }
        }

        snap_canvas_geo g = snap_canvas_geometry(cres.rect);
        float origin_x = g.screen.x - cres.rect.x;
        float origin_y = g.screen.y - cres.rect.y;
        float mx = cres.mouse.x - origin_x;
        float my = cres.mouse.y - origin_y;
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
        apply_canvas_cursor(s->drag_mode, s->hover_zone_idx, s->hover_edges, s->drag_edges);

        if (!lay.builtin) {
            /* Keyboard path, so the canvas is not drag-only: Tab cycles the
             * selected zone, arrows nudge it, Shift+arrows resize it. */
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
                        if (mods & CUI_MOD_SHIFT) {
                            z.w += dx;
                            z.h += dy;
                        } else {
                            z.x += dx;
                            z.y += dy;
                        }
                        snap_layout edited = lay;
                        wada_err kerr;
                        wada_err_clear(&kerr);
                        if (snap_layout_update_zone(&edited, s->selected_zone_idx, &z, &kerr) == WADA_OK &&
                            [s->agent saveCustomLayout:&edited errorOut:&kerr]) {
                            lay = edited;
                            s->error_banner[0] = '\0';
                        } else {
                            s->error_banner[0] = '\0';
                        }
                    }
                }
            }
            if (!cui_wants_keyboard(ui) && s->drag_mode == SNAP_GRID_DRAG_NONE && lay.zone_count > 1 &&
                (cui_key_pressed(ui, CUI_KEY_BACKSPACE) || cui_key_pressed(ui, CUI_KEY_DELETE))) {
                request_delete_zone = true;
            }

            if (cres.pressed && inside && s->drag_mode == SNAP_GRID_DRAG_NONE) {
                int hit_i = -1, hit_edges = 0;
                for (int i = 0; i < lay.zone_count; i++) {
                    int edges = snap_detect_zone_edges(mx, my, cw, ch, &lay.zones[i]);
                    if (edges >= 0) { hit_i = i; hit_edges = edges; break; }
                }
                if (hit_i >= 0) {
                    s->selected_zone_idx = hit_i;
                    s->drag_zone_idx = hit_i;
                    s->drag_edges = hit_edges;
                    s->drag_mode = (hit_edges != 0) ? SNAP_GRID_DRAG_RESIZE : SNAP_GRID_DRAG_MOVE;
                    s->drag_anchor_cx = cell_x;
                    s->drag_anchor_cy = cell_y;
                    s->drag_orig = lay.zones[hit_i];
                    s->drag_draft = lay.zones[hit_i];
                    s->drag_draft_valid = true;
                } else {
                    s->drag_mode = SNAP_GRID_DRAG_CREATE;
                    s->drag_zone_idx = -1;
                    s->drag_anchor_cx = cell_x;
                    s->drag_anchor_cy = cell_y;
                    memset(&s->drag_draft, 0, sizeof s->drag_draft);
                    snprintf(s->drag_draft.id, sizeof s->drag_draft.id, "z%d", next_zone_number(&lay));
                    s->drag_draft.x = cell_x;
                    s->drag_draft.y = cell_y;
                    s->drag_draft.w = 1;
                    s->drag_draft.h = 1;
                    s->drag_draft_valid = false;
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
                } else if (s->drag_mode == SNAP_GRID_DRAG_CREATE) {
                    draft = s->drag_draft;
                    int x0 = (cell_x < s->drag_anchor_cx) ? cell_x : s->drag_anchor_cx;
                    int y0 = (cell_y < s->drag_anchor_cy) ? cell_y : s->drag_anchor_cy;
                    int x1 = ((cell_x > s->drag_anchor_cx) ? cell_x : s->drag_anchor_cx) + 1;
                    int y1 = ((cell_y > s->drag_anchor_cy) ? cell_y : s->drag_anchor_cy) + 1;
                    draft.x = x0; draft.y = y0; draft.w = x1 - x0; draft.h = y1 - y0;
                }
                s->drag_draft = draft;
                snap_layout test_lay = lay;
                s->drag_draft_valid = (s->drag_mode == SNAP_GRID_DRAG_CREATE)
                    ? (snap_layout_add_zone(&test_lay, &draft, NULL) == WADA_OK)
                    : (snap_layout_update_zone(&test_lay, s->drag_zone_idx, &draft, NULL) == WADA_OK);
            } else if (!cres.pressed && s->drag_mode != SNAP_GRID_DRAG_NONE) {
                if (s->drag_draft_valid) {
                    snap_layout edited = lay;
                    wada_err err;
                    wada_err_clear(&err);
                    wada_status st = (s->drag_mode == SNAP_GRID_DRAG_CREATE)
                        ? snap_layout_add_zone(&edited, &s->drag_draft, &err)
                        : snap_layout_update_zone(&edited, s->drag_zone_idx, &s->drag_draft, &err);
                    if (st == WADA_OK && [s->agent saveCustomLayout:&edited errorOut:&err]) {
                        if (s->drag_mode == SNAP_GRID_DRAG_CREATE) s->selected_zone_idx = edited.zone_count - 1;
                        s->error_banner[0] = '\0';
                        lay = edited;
                    } else {
                        snprintf(s->error_banner, sizeof s->error_banner, "%s", wada_err_msg(&err));
                    }
                }
                s->drag_mode = SNAP_GRID_DRAG_NONE;
            }
        }

        /* Hint line, with the one contextual action */
        if (!lay.builtin) {
            /* Wraps instead of squeezing the two buttons when the pane is narrow
             * or the language is long. */
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 8, .wrap = true) {
                cui_text(ui, wada_tr("Drag a zone to move it, drag its edge to resize, drag empty space to add one."),
                         .size = 12, .color = CUI_COLOR_TEXT_MUTED);
                bool add_zone_hit = cui_button(ui, wada_tr("Add zone"), .icon = CUI_ICON_PLUS,
                                               .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM);
                a11y_reg(ui, SNAP_A11Y_BUTTON, wada_tr("Add zone"), NULL, true, false);
                if (add_zone_hit) request_add_zone = true;

                if (lay.zone_count > 1) {
                    bool zone_hit = cui_button(ui, wada_tr("Delete zone"), .icon = CUI_ICON_TRASH_2,
                                               .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM);
                    a11y_reg(ui, SNAP_A11Y_BUTTON, wada_tr("Delete zone"), NULL, true, false);
                    if (zone_hit) request_delete_zone = true;
                }
            }
        }
    }

    if (name_committed) {
        snap_layout edited = lay;
        if (s->rename_buf[0]) {
            snprintf(edited.name, sizeof edited.name, "%s", s->rename_buf);
            wada_err err;
            wada_err_clear(&err);
            if (![s->agent saveCustomLayout:&edited errorOut:&err]) {
                snprintf(s->error_banner, sizeof s->error_banner, "%s", wada_err_msg(&err));
            } else {
                s->error_banner[0] = '\0';
            }
        }
    }

    if (request_add_zone) {
        snap_zone fresh;
        if (snap_layout_find_free_zone(&lay, &fresh)) {
            snap_layout edited = lay;
            wada_err aerr;
            wada_err_clear(&aerr);
            if (snap_layout_add_zone(&edited, &fresh, &aerr) == WADA_OK &&
                [s->agent saveCustomLayout:&edited errorOut:&aerr]) {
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
            [s->agent saveCustomLayout:&edited errorOut:NULL]) {
            if (s->selected_zone_idx >= edited.zone_count) s->selected_zone_idx = edited.zone_count - 1;
            s->error_banner[0] = '\0';
        }
    }

    if (request_duplicate) {
        char dupName[SNAP_MAX_NAME_BYTES];
        snprintf(dupName, sizeof dupName, "%s 2", layout_display_name(&lay));
        wada_err err;
        wada_err_clear(&err);
        if ([s->agent duplicateLayout:lay.id newName:dupName errorOut:&err]) {
            const snap_storage_snapshot *next = [s->agent snapshot];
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
        if ([s->agent deleteLayout:lay.id errorOut:&err]) {
            s->screen = SNAP_SCREEN_MAIN;
            s->tray_count = 0; /* force a resync */
            s->error_banner[0] = '\0';
        } else {
            snprintf(s->error_banner, sizeof s->error_banner, "%s", wada_err_msg(&err));
        }
    }

    if (request_back) {
        s->screen = SNAP_SCREEN_MAIN;
        s->drag_mode = SNAP_GRID_DRAG_NONE;
    }
}

/* ---- Snapping ---- */

static void compose_snapping(cui_ctx *ui, snap_settings_ui_state *s, const snap_storage_snapshot *snap) {
    tray_sync(s, snap);

    int pending_template = -1;
    bool pending_new_popover = false;
    bool pending_add_popover = false;
    if (s->want_add_popover) {
        s->want_add_popover = false;
        pending_add_popover = true;
    }
    char pending_add[SNAP_MAX_ID_BYTES] = {0};
    char pending_remove[SNAP_MAX_ID_BYTES] = {0};
    const char *pending_open = NULL;

    /* Layouts that exist but are not in the tray: the way back for anything
     * removed by mistake, and for built-ins, which can never be recreated. */
    int available_count = 0;
    for (int i = 0; i < snap->layouts.count; i++) {
        if (!tray_has_id(s, snap->layouts.items[i].id)) available_count++;
    }

    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 12) {
        /* What happens when you drag a window */
        snap_tray_hero_data hd;
        memset(&hd, 0, sizeof hd);
        for (int i = 0; i < s->tray_count; i++) s->tray_id_ptrs[i] = s->tray_ids[i];
        hd.layouts = &snap->layouts;
        hd.tray = &snap->tray;
        hd.ids = s->tray_id_ptrs;
        hd.id_count = s->tray_count;
        hd.light_theme = snap->prefs.light_theme;
        cui_canvas(ui, "tray_hero", CUI_FILL, CUI_PX(150), snap_paint_tray_hero, &hd, sizeof hd);

        /* The one sentence that teaches the gesture. The old pane never said it. */
        cui_text(ui, wada_tr("Drag a window toward the edge of the screen. The tray appears and you drop the window on a layout."),
                 .size = 12, .color = CUI_COLOR_TEXT_MUTED);

        /* Header */
        cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 8) {
            cui_label(ui, wada_tr("In your tray"));
            cui_spacer(ui);
            if (available_count > 0 && s->tray_count > 0) {
                bool pressed = cui_button(ui, wada_tr("Add layout…"), .icon = CUI_ICON_LIST,
                                          .variant = CUI_BUTTON_SECONDARY, .size = CUI_SIZE_SM);
                a11y_reg(ui, SNAP_A11Y_BUTTON, wada_tr("Add layout…"), NULL, true, false);
                if (pressed) pending_add_popover = true;
            }
            /* The empty state carries New Layout when there is nothing yet: one
             * next step, not two buttons for the same one. */
            if (s->tray_count > 0) {
                bool pressed = cui_button(ui, wada_tr("New Layout"), .icon = CUI_ICON_PLUS,
                                          .variant = CUI_BUTTON_PRIMARY, .size = CUI_SIZE_SM);
                a11y_reg(ui, SNAP_A11Y_BUTTON, wada_tr("New Layout"), NULL, true, false);
                if (pressed) pending_new_popover = true;
            }
        }

        if (pending_new_popover) cui_popover_toggle(ui, "new_layout_pop");
        cui_popover(ui, "new_layout_pop", .placement = CUI_PLACE_BOTTOM_END, .width = 208, .pad = 6, .gap = 2) {
            cui_text(ui, wada_tr("Start from"), .size = 11, .font = CUI_FONT_MEDIUM,
                     .color = CUI_COLOR_TEXT_MUTED);
            cui_gap(ui, 4);
            for (int t = 0; t < SNAP_TPL_COUNT; t++) {
                cui_push_id_int(ui, t);
                /* Overlay children do not report a rect, so the item sits in a
                 * box with an id and the box gives the frame. */
                char box_id[40];
                snprintf(box_id, sizeof box_id, "tpl_item_%d", t);
                bool hit = false;
                cui_box(ui, .id = box_id, .width = CUI_FILL) {
                    hit = cui_menu_item_ex(ui, wada_tr(k_template_keys[t]),
                                           &(cui_menu_item_opts){.icon = CUI_ICON_LAYOUT_DASHBOARD});
                }
                snap_a11y_add(SNAP_A11Y_BUTTON, wada_tr(k_template_keys[t]), NULL,
                              cui_get_rect(ui, cui_make_id(ui, box_id)), true, false);
                if (hit) {
                    pending_template = t;
                    cui_popover_close(ui, "new_layout_pop");
                }
                cui_pop_id(ui);
            }
        }

        if (pending_add_popover) cui_popover_toggle(ui, "add_existing_pop");
        cui_popover(ui, "add_existing_pop", .placement = CUI_PLACE_BOTTOM_END, .width = 232, .pad = 6, .gap = 2) {
            cui_text(ui, wada_tr("Add back to the tray"), .size = 11, .font = CUI_FONT_MEDIUM,
                     .color = CUI_COLOR_TEXT_MUTED);
            cui_gap(ui, 4);
            for (int i = 0; i < snap->layouts.count; i++) {
                const snap_layout *lay = &snap->layouts.items[i];
                if (tray_has_id(s, lay->id)) continue;
                char label[160];
                wada_trf(label, sizeof label,
                         lay->zone_count == 1 ? "%s  ·  %d zone" : "%s  ·  %d zones",
                         layout_display_name(lay), lay->zone_count);
                cui_push_id_int(ui, i);
                char box_id[40];
                snprintf(box_id, sizeof box_id, "add_item_%d", i);
                bool hit = false;
                cui_box(ui, .id = box_id, .width = CUI_FILL) {
                    hit = cui_menu_item_ex(ui, label,
                                           &(cui_menu_item_opts){.icon = CUI_ICON_LAYOUT_DASHBOARD});
                }
                {
                    char item_label2[200];
                    wada_trf(item_label2, sizeof item_label2, "%s %s",
                             wada_tr("Add layout"), layout_display_name(lay));
                    snap_a11y_add(SNAP_A11Y_BUTTON, item_label2, NULL,
                                  cui_get_rect(ui, cui_make_id(ui, box_id)), true, false);
                }
                if (hit) {
                    snprintf(pending_add, sizeof pending_add, "%s", lay->id);
                    cui_popover_close(ui, "add_existing_pop");
                }
                cui_pop_id(ui);
            }
        }

        /* The tray itself */
        if (s->tray_count == 0) {
            cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .radius = 14.0f,
                    .border = 1.0f, .border_color = CUI_COLOR_BORDER_SUBTLE) {
                const char *empty_action = available_count > 0 ? wada_tr("Add layout…")
                                                               : wada_tr("New Layout");
                bool empty_hit = cui_empty_state_ex(ui, wada_tr("Your tray is empty"), &(cui_empty_opts){
                        .icon = CUI_ICON_LAYOUT_DASHBOARD,
                        .description = wada_tr("Add a layout and it appears while you drag a window."),
                        .action = empty_action});
                a11y_reg(ui, SNAP_A11Y_BUTTON, empty_action, NULL, true, false);
                if (empty_hit) {
                    if (available_count > 0) s->want_add_popover = true;
                    else pending_new_popover = true;
                }
            }
        } else {
            /* The rows are cards already; a card around them would only add a
             * box that is mostly empty when the tray is short. */
            cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .scroll_y = true, .gap = 6) {
                    cui_reorder_begin(ui, "tray_list", s->tray_order, s->tray_count);
                    for (int pos = 0; pos < s->tray_count; pos++) {
                        int ididx = s->tray_order[pos];
                        if (ididx < 0 || ididx >= s->tray_count) continue;
                        int li = snap_layout_find(&snap->layouts, s->tray_ids[ididx]);
                        if (li < 0) continue;
                        const snap_layout *lay = &snap->layouts.items[li];

                        /* The reorder widget already draws the row: grip, surface and
                         * padding. Content goes straight in, no nested row. */
                        cui_reorder_item_begin(ui, pos);
                        char meta[96];
                        wada_trf(meta, sizeof meta,
                                 lay->zone_count == 1 ? "%d zone" : "%d zones", lay->zone_count);
                        char item_label[200];
                        wada_trf(item_label, sizeof item_label, "%s, %s", layout_display_name(lay), meta);
                        /* Register the row before its buttons so it is read first;
                         * the rect comes from last frame, which is stable here. */
                        snap_a11y_add(SNAP_A11Y_TEXT, item_label, NULL,
                                      s->tray_row_rect[pos], true, false);
                        char row_box[48];
                        snprintf(row_box, sizeof row_box, "tray_row_%s", lay->id);
                        cui_box(ui, .id = row_box, .width = CUI_FILL, .dir = CUI_ROW,
                                .align = CUI_ALIGN_CENTER, .gap = 10) {
                        snap_tray_item_thumb_data td;
                        td.layout = lay;
                        td.light_theme = snap->prefs.light_theme;
                        char cid[64];
                        snprintf(cid, sizeof cid, "t_thumb_%s", lay->id);
                        cui_canvas(ui, cid, CUI_PX(46), CUI_PX(28), snap_paint_tray_item_thumb, &td, sizeof td);


                        cui_column(ui, .gap = 0) {
                            cui_text(ui, layout_display_name(lay), .font = CUI_FONT_MEDIUM, .size = 13);
                            cui_muted(ui, meta);
                        }
                        cui_spacer(ui);
                        bool edit_hit = cui_icon_button_ex(ui, CUI_ICON_PENCIL,
                                                           &(cui_button_opts){.variant = CUI_BUTTON_GHOST,
                                                                              .size = CUI_SIZE_SM,
                                                                              .tooltip = wada_tr("Edit")});
                        a11y_regf(ui, SNAP_A11Y_BUTTON, NULL, true, false, "%s %s",
                                  wada_tr("Edit"), item_label);
                        if (edit_hit) pending_open = lay->id;

                        bool remove_hit = cui_icon_button_ex(ui, CUI_ICON_X,
                                                             &(cui_button_opts){.variant = CUI_BUTTON_GHOST,
                                                                                .size = CUI_SIZE_SM,
                                                                                .tooltip = wada_tr("Remove from tray")});
                        a11y_regf(ui, SNAP_A11Y_BUTTON, NULL, true, false, "%s %s",
                                  wada_tr("Remove from tray"), layout_display_name(lay));
                        if (remove_hit) snprintf(pending_remove, sizeof pending_remove, "%s", lay->id);
                        }
                        s->tray_row_rect[pos] = cui_get_rect(ui, cui_make_id(ui, row_box));
                        cui_reorder_item_end(ui);
                    }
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

        if (s->error_banner[0]) {
            cui_text(ui, s->error_banner, .size = 12, .color = CUI_COLOR_DANGER);
        }
    }

    if (pending_template >= 0) {
        create_layout(s, pending_template);
        return;
    }
    if (pending_add[0]) {
        if (s->tray_count < SNAP_MAX_STACKS && !tray_has_id(s, pending_add)) {
            snprintf(s->tray_ids[s->tray_count], SNAP_MAX_ID_BYTES, "%s", pending_add);
            s->tray_count++;
            for (int i = 0; i < s->tray_count; i++) s->tray_order[i] = i;
            tray_persist(s);
        }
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

/* ---- General ---- */

typedef struct snap_hotkey_row {
    const char *action;
    const char *keys;
} snap_hotkey_row;

/* Five rows, not eight: one family per row keeps the list scannable and the
 * pane short enough to fit without scrolling. Words come from the menu items. */
static const snap_hotkey_row k_hotkeys[] = {
    {"Snap Focused Window (Fill)", "Ctrl Opt Return"},
    {"Snap Focused Window (Halves)", "Ctrl Opt ← → ↑ ↓"},
    {"Center Focused Window", "Ctrl Opt C"},
    {"Move Focused Window to Next Display", "Ctrl Opt N"},
    {"Undo Last Snap", "Ctrl Opt Z"},
};

static void compose_general(cui_ctx *ui, snap_settings_ui_state *s, const snap_storage_snapshot *snap) {
    BOOL trusted = [s->agent isAccessibilityTrusted];
    BOOL listen = [s->agent hasInputMonitoringAccess];
    snap_login_status loginSt = [s->agent loginItemStatus];

    bool want_accessibility = false;
    bool want_input_monitoring = false;
    bool set_light = snap->prefs.light_theme;
    int lang_index = (strcmp(snap->prefs.lang, "vi") == 0) ? 1 : 0;
    bool lang_changed = false;
    bool login_on = (loginSt == SNAP_LOGIN_ENABLED);
    bool login_changed = false;
    bool hotkeys_on = snap->prefs.hotkeys_enabled;
    bool hotkeys_changed = false;
    bool do_export = false, do_import = false;

    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 10, .scroll_y = true) {
        if (!trusted || !listen) {
            const char *msg = !trusted
                ? wada_tr("Wada Snap needs Accessibility to arrange windows.")
                : wada_tr("Wada Snap needs Input Monitoring to see window drags.");
            bool open = true;
            bool banner_hit = cui_banner_ex(ui, msg, &open,
                                            &(cui_banner_opts){.tone = CUI_TONE_WARNING,
                                                               .icon = CUI_ICON_SHIELD,
                                                               .action = wada_tr("Open System Settings")});
            a11y_reg(ui, SNAP_A11Y_TEXT, msg, NULL, true, false);
            a11y_reg(ui, SNAP_A11Y_BUTTON, wada_tr("Open System Settings"), NULL, true, false);
            if (banner_hit) {
                if (!trusted) want_accessibility = true;
                else want_input_monitoring = true;
            }
        }

        cui_card(ui, .width = CUI_FILL, .pad = 14, .gap = 12) {
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 12) {
                cui_text(ui, wada_tr("Theme"));
                cui_spacer(ui);
                const char *themes[2] = {wada_tr("Dark"), wada_tr("Light")};
                const char *themeIcons[2] = {CUI_ICON_MOON, CUI_ICON_SUN};
                int chosen = set_light ? 1 : 0;
                if (cui_segmented_ex(ui, "theme_seg", themes, 2, &chosen,
                                     &(cui_segmented_opts){.size = CUI_SIZE_SM, .icons = themeIcons})) {
                    set_light = (chosen == 1);
                }
                cui_rect seg = cui_last_rect(ui);
                float segw = seg.w / 2.0f;
                for (int t = 0; t < 2; t++) {
                    char radio[96];
                    snprintf(radio, sizeof radio, "%s: %s", wada_tr("Theme"), themes[t]);
                    snap_a11y_add(SNAP_A11Y_RADIO, radio, NULL,
                                  (cui_rect){seg.x + segw * (float)t, seg.y, segw, seg.h},
                                  true, (set_light ? 1 : 0) == t);
                }
            }

            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 12) {
                cui_text(ui, wada_tr("Language"));
                cui_spacer(ui);
                const char *langs[2] = {"English", "Tiếng Việt"};
                int chosen = lang_index;
                if (cui_segmented_ex(ui, "lang_seg", langs, 2, &chosen,
                                     &(cui_segmented_opts){.size = CUI_SIZE_SM})) {
                    lang_index = chosen;
                    lang_changed = true;
                }
                cui_rect seg = cui_last_rect(ui);
                float segw = seg.w / 2.0f;
                for (int t = 0; t < 2; t++) {
                    char radio[96];
                    snprintf(radio, sizeof radio, "%s: %s", wada_tr("Language"), langs[t]);
                    snap_a11y_add(SNAP_A11Y_RADIO, radio, NULL,
                                  (cui_rect){seg.x + segw * (float)t, seg.y, segw, seg.h},
                                  true, lang_index == t);
                }
            }

            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 12) {
                cui_text(ui, wada_tr("Launch at Login"));
                if (loginSt == SNAP_LOGIN_PENDING) {
                    cui_badge(ui, wada_tr("Pending Approval"), .tone = CUI_TONE_WARNING);
                }
                cui_spacer(ui);
                cui_push_id(ui, "switch_login");
                bool login_hit = cui_switch(ui, "", &login_on);
                a11y_reg(ui, SNAP_A11Y_CHECKBOX, wada_tr("Launch at Login"), NULL, true, login_on);
                if (login_hit) login_changed = true;
                cui_pop_id(ui);
            }
        }

        cui_card(ui, .width = CUI_FILL, .pad = 16, .gap = 12) {
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 12) {
                cui_text(ui, wada_tr("Enable Global Shortcuts"));
                cui_spacer(ui);
                cui_push_id(ui, "switch_hotkeys");
                bool hk_hit = cui_switch(ui, "", &hotkeys_on);
                a11y_reg(ui, SNAP_A11Y_CHECKBOX, wada_tr("Enable Global Shortcuts"), NULL,
                         true, hotkeys_on);
                if (hk_hit) hotkeys_changed = true;
                cui_pop_id(ui);
            }
            cui_separator(ui);
            for (size_t i = 0; i < sizeof(k_hotkeys) / sizeof(k_hotkeys[0]); i++) {
                char row_id[32];
                snprintf(row_id, sizeof row_id, "hk_row_%zu", i);
                cui_row(ui, .id = row_id, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 10) {
                    cui_text(ui, wada_tr(k_hotkeys[i].action), .size = 13,
                             .color = hotkeys_on ? CUI_COLOR_FOREGROUND : CUI_COLOR_TEXT_MUTED);
                    cui_spacer(ui);
                    cui_kbd(ui, k_hotkeys[i].keys);
                }
                /* Text has no interactive rect of its own, so take the row's. */
                {
                    cui_rect rr = cui_get_rect(ui, cui_make_id(ui, row_id));
                    snap_a11y_add(SNAP_A11Y_TEXT, wada_tr(k_hotkeys[i].action), k_hotkeys[i].keys,
                                  rr, hotkeys_on, false);
                }
            }
        }

        cui_card(ui, .width = CUI_FILL, .pad = 16, .gap = 10) {
            cui_accordion(ui, wada_tr("Advanced"), &s->advanced_open) {
                a11y_reg(ui, SNAP_A11Y_BUTTON, wada_tr("Advanced"), NULL, true, true);
                cui_row(ui, .width = CUI_FILL, .gap = 8) {
                    bool exp_hit = cui_button(ui, wada_tr("Export Config…"), .icon = CUI_ICON_UPLOAD,
                                              .variant = CUI_BUTTON_SECONDARY, .size = CUI_SIZE_SM);
                    a11y_reg(ui, SNAP_A11Y_BUTTON, wada_tr("Export Config…"), NULL, true, false);
                    if (exp_hit) do_export = true;

                    bool imp_hit = cui_button(ui, wada_tr("Import Config…"), .icon = CUI_ICON_DOWNLOAD,
                                              .variant = CUI_BUTTON_SECONDARY, .size = CUI_SIZE_SM);
                    a11y_reg(ui, SNAP_A11Y_BUTTON, wada_tr("Import Config…"), NULL, true, false);
                    if (imp_hit) do_import = true;
                }
                if (snap->incompatible_version && snap->diagnostic[0]) {
                    cui_text(ui, snap->diagnostic, .size = 12, .color = CUI_COLOR_DANGER);
                }
            }
        }

        cui_spacer(ui);
    }

    if (set_light != snap->prefs.light_theme) {
        if ([s->agent respondsToSelector:@selector(setLightTheme:)]) {
            [s->agent setLightTheme:set_light ? YES : NO];
        }
    }
    if (lang_changed) {
        if ([s->agent respondsToSelector:@selector(setLanguageCode:)]) {
            [s->agent setLanguageCode:(lang_index == 1) ? "vi" : "en"];
        }
    }
    if (login_changed) {
        if ([s->agent respondsToSelector:@selector(setLoginItemEnabled:)]) {
            [s->agent setLoginItemEnabled:login_on ? YES : NO];
        }
    }
    if (hotkeys_changed) {
        if ([s->agent respondsToSelector:@selector(setHotkeysEnabled:)]) {
            [s->agent setHotkeysEnabled:hotkeys_on ? YES : NO];
        }
    }
    if (want_accessibility && [s->agent respondsToSelector:@selector(openAccessibilitySettings)]) {
        [s->agent openAccessibilitySettings];
    }
    if (want_input_monitoring && [s->agent respondsToSelector:@selector(openInputMonitoringSettings)]) {
        [s->agent openInputMonitoringSettings];
    }
    if (do_export) [s->agent exportConfigInteractive];
    if (do_import) [s->agent importConfigInteractive];
}

/* ---- Shell ---- */

static void settings_compose(cui_ctx *ui, void *user) {
    snap_settings_ui_state *s = (snap_settings_ui_state *)user;
    if (!s || !s->agent) return;
    const snap_storage_snapshot *snap = [s->agent snapshot];
    if (!snap) return;

    if (s->screen == SNAP_SCREEN_EDITOR) {
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad = 20, .gap = 14) {
            compose_editor(ui, s, snap);
        }
        return;
    }

    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad = 20, .gap = 14) {
        const char *tabs[2] = {wada_tr("Snapping"), wada_tr("General")};
        const char *icons[2] = {CUI_ICON_LAYOUT_DASHBOARD, CUI_ICON_SETTINGS};
        if (cui_segmented_ex(ui, "snap_nav", tabs, 2, &s->active_tab,
                             &(cui_segmented_opts){.size = CUI_SIZE_SM, .icons = icons})) {
            s->error_banner[0] = '\0';
        }
        {
            /* One radio per segment: equal widths, so the frame is exact. */
            cui_rect seg = cui_last_rect(ui);
            float w = seg.w / 2.0f;
            for (int t = 0; t < 2; t++) {
                snap_a11y_add(SNAP_A11Y_RADIO, tabs[t], NULL,
                              (cui_rect){seg.x + w * (float)t, seg.y, w, seg.h},
                              true, s->active_tab == t);
            }
        }

        if (s->active_tab == SNAP_SETTINGS_TAB_GENERAL) {
            compose_general(ui, s, snap);
        } else {
            compose_snapping(ui, s, snap);
        }
    }
}

/* ---- Window ---- */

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
    _uiState.screen = SNAP_SCREEN_MAIN;
    _uiState.agent = _agent;

    if (!_window) {
        NSRect rect = NSMakeRect(0, 0, 780, 640);
        _window = [[NSWindow alloc]
            initWithContentRect:rect
                      styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                 NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                        backing:NSBackingStoreBuffered
                          defer:NO];
        _window.title = [NSString stringWithUTF8String:wada_tr("Settings")];
        _window.minSize = NSMakeSize(720, 600);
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

- (void)windowDidBecomeKey:(NSNotification *)notification {
    (void)notification;
    /* Come back from System Settings and the banner is already gone. */
    if (_agent && [_agent respondsToSelector:@selector(recheckPermissions)]) {
        [_agent recheckPermissions];
    }
    [_cuiView requestRedraw];
}

- (void)windowWillClose:(NSNotification *)notification {
    (void)notification;
    [self closeAndRelease];
    [_agent settingsDidClose];
}

@end

/* ---- Offscreen screenshots (exact CUI software renderer output) ---- */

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

    const char *langEnv = getenv("WADA_SHOT_LANG");
    snprintf(_snap.prefs.lang, sizeof _snap.prefs.lang, "%s",
             (langEnv && langEnv[0]) ? langEnv : "en");
    wada_i18n_set_lang_code(_snap.prefs.lang);

    if (getenv("WADA_SHOT_EMPTY")) {
        _snap.tray.stack_count = 0;
        return self;
    }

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
    _snap.tray.visible_stacks = 3;

    /* A layout that exists but is not in the tray: the restore path. */
    if (getenv("WADA_SHOT_ORPHAN")) {
        snap_layout orphan;
        memset(&orphan, 0, sizeof orphan);
        snprintf(orphan.id, sizeof orphan.id, "custom.orphan");
        snprintf(orphan.name, sizeof orphan.name, "Focus");
        orphan.zone_count = 1;
        orphan.zones[0] = (snap_zone){"z1", 0, 0, 12, 12};
        snap_layout_set_upsert(&_snap.layouts, &orphan, NULL);
    }

    /* Stress the list with many long-named layouts */
    const char *manyEnv = getenv("WADA_SHOT_MANY");
    int many = (manyEnv && manyEnv[0]) ? atoi(manyEnv) : 0;
    for (int i = 0; i < many; i++) {
        snap_layout extra;
        memset(&extra, 0, sizeof extra);
        snprintf(extra.id, sizeof extra.id, "custom.many%d", i);
        snprintf(extra.name, sizeof extra.name,
                 "Engineering Review Workspace %d with a long name", i + 1);
        extra.zone_count = 2;
        extra.zones[0] = (snap_zone){"z1", 0, 0, 6, 12};
        extra.zones[1] = (snap_zone){"z2", 6, 0, 6, 12};
        snap_layout_set_upsert(&_snap.layouts, &extra, NULL);
        if (_snap.tray.stack_count < SNAP_MAX_STACKS) {
            snap_tray_stack *st = &_snap.tray.stacks[_snap.tray.stack_count++];
            st->count = 1;
            snprintf(st->layout_ids[0], SNAP_MAX_ID_BYTES, "%s", extra.id);
        }
    }
    return self;
}
- (const snap_storage_snapshot *)snapshot { return &_snap; }
/* The optional setters, so the accessibility probe can observe a click landing. */
- (void)setLightTheme:(BOOL)lightTheme { _snap.prefs.light_theme = lightTheme ? true : false; }
- (void)setHotkeysEnabled:(BOOL)enabled { _snap.prefs.hotkeys_enabled = enabled ? true : false; }
- (void)setLanguageCode:(const char *)langCode {
    if (!langCode) return;
    snprintf(_snap.prefs.lang, sizeof _snap.prefs.lang, "%s", langCode);
    wada_i18n_set_lang_code(_snap.prefs.lang);
}
- (BOOL)saveCustomLayout:(const snap_layout *)layout errorOut:(wada_err *)err {
    if (!layout) return NO;
    return snap_layout_set_upsert(&_snap.layouts, layout, err) == WADA_OK;
}
- (BOOL)saveTrayConfig:(const snap_tray_config *)tray errorOut:(wada_err *)err {
    (void)err;
    if (!tray) return NO;
    _snap.tray = *tray;
    return YES;
}
- (BOOL)isAccessibilityTrusted { return getenv("WADA_SHOT_UNTRUSTED") == NULL; }
- (BOOL)hasInputMonitoringAccess { return YES; }
- (BOOL)isEventMonitorRunning { return YES; }
- (snap_login_status)loginItemStatus { return SNAP_LOGIN_DISABLED; }
- (const char *)lastStatusMessage { return ""; }
- (BOOL)isTrayPreviewVisible { return NO; }
@end


void snap_settings_a11y_probe(const char *script, int screenIndex) {
    @autoreleasepool {
        NSWindow *win = [[NSWindow alloc]
            initWithContentRect:NSMakeRect(0, 0, 780, 640)
                      styleMask:NSWindowStyleMaskBorderless
                        backing:NSBackingStoreBuffered
                          defer:NO];
        SnapPreviewAgentStub *stub = [[SnapPreviewAgentStub alloc] initWithLight:NO];
        snap_settings_ui_state st;
        memset(&st, 0, sizeof st);
        st.agent = stub;
        st.active_tab = (screenIndex == 1) ? SNAP_SETTINGS_TAB_GENERAL : SNAP_SETTINGS_TAB_SNAPPING;
        if (screenIndex >= 2) {
            st.screen = SNAP_SCREEN_EDITOR;
            const char *which = getenv("WADA_SHOT_EDIT");
            snprintf(st.edit_id, sizeof st.edit_id, "%s",
                     (which && which[0]) ? which : "custom.dev");
        }

        SnapCuiView *view = [[SnapCuiView alloc] initWithFrame:NSMakeRect(0, 0, 780, 640)
                                                    lightTheme:NO
                                                     composeFn:settings_compose
                                                      userData:&st];
        win.contentView = view;
        /* Render offscreen: no window flashes up, and drawRect still runs the
         * compose function that records the tree. */
        NSBitmapImageRep *rep = [view bitmapImageRepForCachingDisplayInRect:view.bounds];
        for (int i = 0; i < 6; i++) {
            [view cacheDisplayInRect:view.bounds toBitmapImageRep:rep];
        }

        NSArray<NSDictionary *> *tree = [view accessibilityTreeSnapshot];
        printf("a11y: %lu elements\n", (unsigned long)tree.count);
        for (NSUInteger i = 0; i < tree.count; i++) {
            NSDictionary *e = tree[i];
            printf("[%2lu] %-16s %-46s value=%-18s sel=%d  %s\n",
                   (unsigned long)i,
                   [e[@"role"] UTF8String],
                   [e[@"label"] UTF8String],
                   [e[@"value"] UTF8String],
                   [e[@"selected"] boolValue],
                   [e[@"frame"] UTF8String]);
        }

        if (script && script[0]) {
            NSBitmapImageRep *rep2 = [view bitmapImageRepForCachingDisplayInRect:view.bounds];
            const char *cursor = script;
            int step = 0;
            while (*cursor && step < 12) {
                int idx = -1;
                float dy = 0.0f;
                bool drag = false;
                if (strncmp(cursor, "drag:", 5) == 0) {
                    drag = true;
                    cursor += 5;
                    idx = atoi(cursor);
                    const char *c2 = strchr(cursor, ':');
                    if (c2) dy = strtof(c2 + 1, NULL);
                } else if (strncmp(cursor, "click:", 6) == 0) {
                    cursor += 6;
                    idx = atoi(cursor);
                } else {
                    idx = atoi(cursor);
                }

                printf("\n--- step %d: %s %d%s%.0f\n", step++, drag ? "drag" : "click", idx,
                       drag ? " by " : "", drag ? dy : 0.0f);
                printf("order before: ");
                for (int i = 0; i < st.tray_count; i++) printf("%s ", st.tray_ids[i]);
                printf("\nstored tray:  ");
                for (int i = 0; i < stub.snapshot->tray.stack_count; i++) {
                    printf("%s ", stub.snapshot->tray.stacks[i].layout_ids[0]);
                }
                printf("\n");

                if (drag) [view a11yDragItemAtIndex:idx byY:dy];
                else {
                    NSArray *kids = [view accessibilityChildren];
                    NSAccessibilityElement *el = (NSUInteger)idx < kids.count ? kids[(NSUInteger)idx] : nil;
                    if (!el) { printf("  no element %d\n", idx); break; }
                    printf("  pressing %s\n", [el.accessibilityLabel UTF8String]);
                    [el accessibilityPerformPress];
                }
                for (int i = 0; i < 14; i++) {
                    [view cacheDisplayInRect:view.bounds toBitmapImageRep:rep2];
                }

                printf("state: tab=%d screen=%d light=%d tray=%d\n", st.active_tab,
                       st.screen, stub.snapshot->prefs.light_theme, st.tray_count);
                printf("order after:  ");
                for (int i = 0; i < st.tray_count; i++) printf("%s ", st.tray_ids[i]);
                printf("\nstored tray:  ");
                for (int i = 0; i < stub.snapshot->tray.stack_count; i++) {
                    printf("%s ", stub.snapshot->tray.stacks[i].layout_ids[0]);
                }
                printf("\n");

                const char *comma = strchr(cursor, ',');
                if (!comma) break;
                cursor = comma + 1;
            }
            printf("\nfinal tree:\n");
            for (NSDictionary *e in [view accessibilityTreeSnapshot]) {
                printf("  %-14s %-44s %s\n", [e[@"role"] UTF8String],
                       [e[@"label"] UTF8String], [e[@"value"] UTF8String]);
            }
        }
    }
}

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

    int w = 780, h = 640, scale = 2;
    const char *wEnv = getenv("WADA_SHOT_W");
    const char *hEnv = getenv("WADA_SHOT_H");
    if (wEnv && wEnv[0]) w = atoi(wEnv);
    if (hEnv && hEnv[0]) h = atoi(hEnv);
    if (w < 400) w = 400;
    if (h < 300) h = 300;
    int pw = w * scale, ph = h * scale;
    uint8_t *pixels = (uint8_t *)calloc((size_t)pw * (size_t)ph * 4u, 1);

    SnapPreviewAgentStub *stub = [[SnapPreviewAgentStub alloc] initWithLight:lightTheme];
    snap_settings_ui_state st;
    memset(&st, 0, sizeof st);
    st.agent = stub;

    const char *names[3] = {"snapping", "general", "editor"};
    for (int t = 0; t < 3; t++) {
        st.active_tab = (t == 1) ? SNAP_SETTINGS_TAB_GENERAL : SNAP_SETTINGS_TAB_SNAPPING;
        st.screen = (t == 2) ? SNAP_SCREEN_EDITOR : SNAP_SCREEN_MAIN;
        memset(st.edit_id, 0, sizeof st.edit_id);
        if (t == 2) {
            const char *which = getenv("WADA_SHOT_EDIT");
            snprintf(st.edit_id, sizeof st.edit_id, "%s",
                     (which && which[0]) ? which : "custom.dev");
        }
        st.selected_zone_idx = 0;
        st.drag_mode = SNAP_GRID_DRAG_NONE;
        /* Settle the segmented glide and canvas rects. */
        for (int f = 0; f < 24; f++) {
            cui_set_viewport(ui, (float)w, (float)h, (float)scale);
            cui_begin_frame(ui, 1.0f / 60.0f);
            settings_compose(ui, &st);
            cui_end_frame(ui);
        }
        cui_sw_render(sw, cui_get_draw_data(ui), pixels, pw, ph, pw * 4, CUI_SW_RGBA);
        char path[512];
        snprintf(path, sizeof path, "%s/settings-%s-%s-%dx%d.png", outDir, names[t],
                 lightTheme ? "light" : "dark", w, h);
        cui_write_png(path, pixels, pw, ph, pw * 4);
    }

    free(pixels);
    cui_destroy(ui);
    cui_sw_destroy(sw);
    return YES;
}
