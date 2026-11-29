/* Wada Snap (Windows) — Win32 window adapter, monitor coordinates, and inventory. */
#ifndef SNAP_WINDOWS_H
#define SNAP_WINDOWS_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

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

/* Display enumeration (physical screen pixels, top-left origin) */
int snap_displays_query(snap_display out[SNAP_MAX_DISPLAYS]);

/* Window handle lifetime */
snap_window_ref *snap_window_retain(const snap_window_ref *ref);
void snap_window_release(snap_window_ref *ref);
uint64_t snap_window_id(const snap_window_ref *ref);
uint32_t snap_window_pid(const snap_window_ref *ref);
HWND snap_window_hwnd(const snap_window_ref *ref);

/* Launch an app (exe path or shell:AppsFolder\AUMID / URL) with optional args. */
bool snap_window_launch_app(const char *app_path, const char *launch_args, uint32_t *out_pid);

/* Window lookup & manipulation */
snap_window_ref *snap_window_resolve_at_point(snap_point pt, snap_rect *out_frame, uint32_t *out_display_id);
snap_window_ref *snap_window_resolve_focused(snap_rect *out_frame, uint32_t *out_display_id);
bool snap_window_read_frame(const snap_window_ref *ref, snap_rect *out_frame);
snap_apply_result snap_window_apply_frame(const snap_window_ref *ref, snap_rect target, snap_rect *out_settled);

/* Live window inventory for Save/Restore groups. Holds more windows than a
 * group so a busy desktop does not push saved windows out of view. Heap only. */
#define SNAP_INVENTORY_MAX 256

typedef struct snap_inventory {
    int count;
    snap_live_window windows[SNAP_INVENTORY_MAX];
    snap_window_ref *refs[SNAP_INVENTORY_MAX];
} snap_inventory;

/* Visible, non-minimized windows: what Save captures. */
void snap_inventory_capture(const char *salt_hex,
                            const snap_display *displays,
                            int display_count,
                            snap_inventory *out_inv);

/* Same, optionally including minimized windows (with their restored frame),
 * so restoring a workspace moves them instead of launching another copy. */
void snap_inventory_capture_ex(const char *salt_hex,
                               const snap_display *displays,
                               int display_count,
                               bool include_minimized,
                               snap_inventory *out_inv);
void snap_inventory_free(snap_inventory *inv);
const snap_window_ref *snap_inventory_find_ref(const snap_inventory *inv, uint64_t live_id);

#endif /* SNAP_WINDOWS_H */
