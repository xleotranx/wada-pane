/* Wada Snap (Windows) — click-through layered tray, destination preview, and toast overlays. */
#ifndef SNAP_OVERLAY_H
#define SNAP_OVERLAY_H

#include <stdbool.h>
#include "snap_layout.h"

typedef struct snap_overlay snap_overlay;

snap_overlay *snap_overlay_create(bool light_theme);
void snap_overlay_destroy(snap_overlay *ov);
void snap_overlay_set_light_theme(snap_overlay *ov, bool light_theme);

void snap_overlay_show_tray(snap_overlay *ov,
                            const snap_tray_geometry *geom,
                            const snap_layout_set *layouts,
                            const snap_tray_hit *hit,
                            double dwell_progress);
void snap_overlay_show_destination(snap_overlay *ov, snap_rect dest_rect);
void snap_overlay_hide_destination(snap_overlay *ov);
void snap_overlay_hide_all(snap_overlay *ov);

void snap_overlay_show_toast(snap_overlay *ov, const char *message, snap_rect visible_frame);
void snap_overlay_hide_toast(snap_overlay *ov);

#endif /* SNAP_OVERLAY_H */
