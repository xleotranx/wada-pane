/* Wada Snap — CUI canvas painters for the layout editor, workspaces, and tray list thumbnails. */
#ifndef SNAP_SETTINGS_CANVAS_H
#define SNAP_SETTINGS_CANVAS_H

#include <cui.h>
#include "snap_group.h"
#include "snap_layout.h"

enum {
    SNAP_EDGE_LEFT   = 1 << 0,
    SNAP_EDGE_RIGHT  = 1 << 1,
    SNAP_EDGE_TOP    = 1 << 2,
    SNAP_EDGE_BOTTOM = 1 << 3
};

typedef struct snap_canvas_geo {
    cui_rect screen;   /* 16:10 display area */
    float cell_w;
    float cell_h;
} snap_canvas_geo;

snap_canvas_geo snap_canvas_geometry(cui_rect canvas);

typedef struct snap_tray_item_thumb_data {
    const snap_layout *layout;
    bool light_theme;
} snap_tray_item_thumb_data;

typedef struct snap_grid_canvas_data {
    snap_layout layout;
    int selected_zone;
    int hover_zone;
    int hover_edges;
    bool has_draft;
    snap_zone draft_zone;
    bool draft_valid;
    bool light_theme;
    bool readonly;
    bool dragging;
    bool can_delete;
    int delete_hover;
} snap_grid_canvas_data;

typedef struct snap_workspace_thumb_data {
    const snap_group *group;
    bool light_theme;
} snap_workspace_thumb_data;

typedef struct snap_workspace_preview_data {
    const snap_group *group;
    int selected_entry;
    int hover_entry;
    bool light_theme;
} snap_workspace_preview_data;

void snap_paint_tray_item_thumb(cui_ctx *ui, cui_rect r, void *user);
void snap_paint_grid_canvas(cui_ctx *ui, cui_rect r, void *user);
void snap_paint_workspace_thumb(cui_ctx *ui, cui_rect r, void *user);
void snap_paint_workspace_preview(cui_ctx *ui, cui_rect r, void *user);
int snap_workspace_hit_test(cui_rect canvas, const snap_group *group, float mx, float my);
int snap_detect_zone_edges(float mx, float my, float cw, float ch, const snap_zone *z);
cui_rect snap_zone_delete_rect(float cw, float ch, const snap_zone *z);
cui_rect snap_zone_resize_rect(float cw, float ch, const snap_zone *z);

#endif /* SNAP_SETTINGS_CANVAS_H */
