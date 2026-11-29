/* Wada Snap — portable drag-to-snap state machine.
 *
 * Pure C99: deterministic given events, monotonic timestamps (ms), window
 * snapshots, displays, and layout/tray state.
 */
#ifndef SNAP_DRAG_H
#define SNAP_DRAG_H

#include <stdbool.h>
#include <stdint.h>

#include "snap_layout.h"

#define SNAP_DRAG_DEFAULT_MOVE_THRESHOLD_PT   6.0
#define SNAP_DRAG_DEFAULT_WIN_THRESHOLD_PT    4.0
#define SNAP_DRAG_DEFAULT_SIZE_TOLERANCE_PT   2.0
#define SNAP_DRAG_DEFAULT_TIMEOUT_MS          15000u

/* A confirmed drag shows the tray only once the pointer comes within this
 * distance below the tray, and hides it again past the larger one. The gap
 * keeps it from flickering at the edge. */
#define SNAP_DRAG_REVEAL_MARGIN_PT            64.0
#define SNAP_DRAG_HIDE_MARGIN_PT              160.0

typedef enum snap_drag_phase {
    SNAP_DRAG_IDLE = 0,
    SNAP_DRAG_ARMED = 1,
    SNAP_DRAG_CONFIRMED = 2
} snap_drag_phase;

typedef struct snap_drag_config {
    double pointer_threshold_pt;
    double window_threshold_pt;
    double size_tolerance_pt;
    uint64_t timeout_ms;
} snap_drag_config;

typedef struct snap_drag_intent {
    bool should_snap;
    uint64_t generation;
    uint64_t window_id;
    uint32_t display_id;
    snap_rect target_rect;
    char layout_id[SNAP_MAX_ID_BYTES];
    char zone_id[SNAP_MAX_ID_BYTES];
} snap_drag_intent;

typedef struct snap_drag_state {
    snap_drag_config cfg;
    snap_drag_phase phase;
    uint64_t generation;

    /* Candidate window tracked while armed/confirmed */
    uint64_t window_id;
    snap_rect initial_window_frame;
    snap_rect last_window_frame;

    /* Pointer tracking */
    snap_point down_pt;
    snap_point last_pt;
    uint64_t last_event_ms;

    /* Active display & tray geometry (valid when CONFIRMED) */
    uint32_t active_display_id;
    snap_tray_geometry tray_geom;
    snap_tray_hit current_hit;
    bool tray_revealed;   /* pointer has come up to the tray during this drag */

    /* Per-drag temporary front-of-stack overrides (-1 = stack's default 0) */
    int front_overrides[SNAP_MAX_STACKS];

    /* Rear layout hover dwell timer */
    bool dwell_active;
    int dwell_stack;
    int dwell_slot;
    uint64_t dwell_start_ms;

    /* Stack whose rear tabs just promoted a layout (-1 = none). Its tabs
     * re-arm only after the pointer leaves them, so the demoted layout's tab
     * landing under the cursor cannot swap the layouts straight back. */
    int dwell_block_stack;
} snap_drag_state;

void snap_drag_init(snap_drag_state *sm, const snap_drag_config *cfg);
void snap_drag_cancel(snap_drag_state *sm);

/* Returns true if the drag became ARMED. */
bool snap_drag_mouse_down(snap_drag_state *sm,
                          uint64_t now_ms,
                          snap_point pt,
                          bool candidate_valid,
                          uint64_t window_id,
                          snap_rect window_frame,
                          uint32_t display_id);

/* Feed an async or synchronous window-frame sample for `generation`.
 * Stale generations are ignored. Returns true if phase changed (e.g. confirmed or cancelled). */
bool snap_drag_window_sample(snap_drag_state *sm,
                             uint64_t now_ms,
                             uint64_t generation,
                             uint64_t window_id,
                             bool still_valid,
                             snap_rect current_frame,
                             const snap_display *displays,
                             int display_count,
                             const snap_layout_set *layouts,
                             const snap_tray_config *tray_cfg);

/* Feed pointer motion. Returns true if overlay/highlight state changed. */
bool snap_drag_mouse_move(snap_drag_state *sm,
                          uint64_t now_ms,
                          snap_point pt,
                          const snap_display *displays,
                          int display_count,
                          const snap_layout_set *layouts,
                          const snap_tray_config *tray_cfg);

/* Advance timers (dwell promotion and missed-mouse-up timeout).
 * Returns true if overlay or phase changed. */
bool snap_drag_tick(snap_drag_state *sm,
                    uint64_t now_ms,
                    const snap_display *displays,
                    int display_count,
                    const snap_layout_set *layouts,
                    const snap_tray_config *tray_cfg);

/* Complete the drag on mouse-up. Always transitions to IDLE and fills `out_intent`. */
void snap_drag_mouse_up(snap_drag_state *sm,
                        uint64_t now_ms,
                        snap_point pt,
                        const snap_display *displays,
                        int display_count,
                        const snap_layout_set *layouts,
                        const snap_tray_config *tray_cfg,
                        snap_drag_intent *out_intent);

/* Query whether the overlay should be visible and whether a destination outline is active. */
bool snap_drag_overlay_visible(const snap_drag_state *sm);
bool snap_drag_has_target(const snap_drag_state *sm, snap_rect *out_rect);

#endif /* SNAP_DRAG_H */
