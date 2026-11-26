/* Wada Snap — CUI canvas painters for the layout editor, tray list thumbnails, and tray preview. */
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

/* The screen rectangle a layout is arranged on, letterboxed inside the canvas.
 * Painter and hit-testing share this so a drag lands where the pixels are. */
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

typedef struct snap_tray_hero_data {
    const snap_layout_set *layouts;      /* borrowed from the snapshot */
    const snap_tray_config *tray;        /* borrowed from the snapshot */
    const char *const *ids;              /* ordered tray ids, borrowed */
    int id_count;
    bool light_theme;
} snap_tray_hero_data;

typedef struct snap_grid_canvas_data {
    snap_layout layout;
    int selected_zone;
    int hover_zone;
    int hover_edges;
    bool has_draft;
    snap_zone draft_zone;
    bool draft_valid;
    bool light_theme;
    bool readonly;               /* built-in: no grips, no edits */
    bool dragging;               /* a zone is being moved or resized */
    bool can_delete;             /* more than one zone: hovered/selected zones show a × */
    int delete_hover;            /* zone whose × is under the pointer, or -1 */
} snap_grid_canvas_data;

void snap_paint_tray_item_thumb(cui_ctx *ui, cui_rect r, void *user);
void snap_paint_tray_hero(cui_ctx *ui, cui_rect r, void *user);
void snap_paint_grid_canvas(cui_ctx *ui, cui_rect r, void *user);
int snap_detect_zone_edges(float mx, float my, float cw, float ch, const snap_zone *z);
/* The × that deletes a zone, top-right inside it, in the same screen-local
 * coordinates as snap_detect_zone_edges. */
cui_rect snap_zone_delete_rect(float cw, float ch, const snap_zone *z);
/* The lower-right handle that resizes a zone, in the same coordinates. */
cui_rect snap_zone_resize_rect(float cw, float ch, const snap_zone *z);

#endif /* SNAP_SETTINGS_CANVAS_H */
