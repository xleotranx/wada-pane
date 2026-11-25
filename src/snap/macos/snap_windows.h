/* Wada Snap — macOS Accessibility window adapter, display coordinates, and inventory. */
#ifndef SNAP_WINDOWS_H
#define SNAP_WINDOWS_H

#import <Cocoa/Cocoa.h>
#import <ApplicationServices/ApplicationServices.h>

#include <stdbool.h>
#include <stdint.h>

#include "snap_group.h"
#include "snap_layout.h"

typedef enum snap_apply_result {
    SNAP_APPLY_OK = 0,
    SNAP_APPLY_CLAMPED = 1,
    SNAP_APPLY_RESTORED = 2,
    SNAP_APPLY_FAILED = 3
} snap_apply_result;

typedef struct snap_window_ref snap_window_ref;

/* Permissions */
bool snap_ax_is_trusted(bool prompt);
void snap_ax_open_system_settings(void);

/* Display enumeration & coordinate conversion (call display query on main thread) */
int snap_displays_query(snap_display out[SNAP_MAX_DISPLAYS]);
NSRect snap_rect_to_appkit(snap_rect r);
snap_rect snap_rect_from_appkit(NSRect r);

/* Window handle lifetime */
snap_window_ref *snap_window_retain(const snap_window_ref *ref);
void snap_window_release(snap_window_ref *ref);
uint64_t snap_window_id(const snap_window_ref *ref);

/* Synchronous AX operations (call from serial AX worker queue, never from event tap) */
snap_window_ref *snap_window_resolve_at_point(snap_point pt, snap_rect *out_frame, uint32_t *out_display_id);
snap_window_ref *snap_window_resolve_focused(snap_rect *out_frame, uint32_t *out_display_id);
bool snap_window_read_frame(const snap_window_ref *ref, snap_rect *out_frame);
snap_apply_result snap_window_apply_frame(const snap_window_ref *ref, snap_rect target, snap_rect *out_settled);

/* Live window inventory for Save/Restore groups */
typedef struct snap_inventory {
    int count;
    snap_live_window windows[SNAP_MAX_GROUP_WINDOWS];
    snap_window_ref *refs[SNAP_MAX_GROUP_WINDOWS];
} snap_inventory;

void snap_inventory_capture(const char *salt_hex,
                            const snap_display *displays,
                            int display_count,
                            snap_inventory *out_inv);
void snap_inventory_free(snap_inventory *inv);
const snap_window_ref *snap_inventory_find_ref(const snap_inventory *inv, uint64_t live_id);

#endif /* SNAP_WINDOWS_H */
