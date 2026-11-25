/* Wada Snap — CUI canvas painters for the 12x12 layout editor, sidebar thumbnails, and tray preview. */
#ifndef SNAP_SETTINGS_CANVAS_H
#define SNAP_SETTINGS_CANVAS_H

#include <cui.h>
#include "snap_layout.h"

enum {
    SNAP_EDGE_LEFT   = 1 << 0,
    SNAP_EDGE_RIGHT  = 1 << 1,
    SNAP_EDGE_TOP    = 1 << 2,
    SNAP_EDGE_BOTTOM = 1 << 3
};

typedef struct snap_grid_canvas_data {
    snap_layout layout;
    int selected_zone;
    int hover_zone;
    int hover_edges;
    bool has_draft;
    bool draft_is_new;
    snap_zone draft_zone;
    bool draft_valid;
    bool light_theme;
} snap_grid_canvas_data;

typedef struct snap_thumb_data {
    snap_layout layout;
    bool selected;
    bool in_tray;
    bool light_theme;
} snap_thumb_data;

typedef struct snap_tray_preview_data {
    snap_layout_set layouts;
    snap_tray_config tray;
    bool light_theme;
} snap_tray_preview_data;

typedef struct snap_stack_item_thumb_data {
    snap_layout layout;
    bool is_front;
    bool light_theme;
} snap_stack_item_thumb_data;

void snap_paint_sidebar_thumb(cui_ctx *ui, cui_rect r, void *user);
void snap_paint_tray_preview_canvas(cui_ctx *ui, cui_rect r, void *user);
void snap_paint_stack_item_thumb(cui_ctx *ui, cui_rect r, void *user);
void snap_paint_grid_canvas(cui_ctx *ui, cui_rect r, void *user);
int snap_detect_zone_edges(float mx, float my, float cw, float ch, const snap_zone *z);

#endif /* SNAP_SETTINGS_CANVAS_H */
