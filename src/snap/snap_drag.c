#include "snap_drag.h"

#include <math.h>
#include <string.h>

static void reset_overrides(snap_drag_state *sm) {
    for (int i = 0; i < SNAP_MAX_STACKS; i++) {
        sm->front_overrides[i] = -1;
    }
}

static bool hit_equal(const snap_tray_hit *a, const snap_tray_hit *b) {
    if (a->kind != b->kind) return false;
    if (a->kind == SNAP_HIT_NONE) return true;
    if (a->kind == SNAP_HIT_ZONE) {
        return a->stack_index == b->stack_index &&
               strcmp(a->layout_id, b->layout_id) == 0 &&
               strcmp(a->zone_id, b->zone_id) == 0;
    }
    return a->stack_index == b->stack_index && a->slot_index == b->slot_index;
}

static void recompute_tray(snap_drag_state *sm,
                           const snap_display *disp,
                           const snap_layout_set *layouts,
                           const snap_tray_config *tray_cfg) {
    if (!disp || !layouts || !tray_cfg) {
        memset(&sm->tray_geom, 0, sizeof sm->tray_geom);
        return;
    }
    sm->active_display_id = disp->id;
    snap_tray_compute_geometry(disp, layouts, tray_cfg, sm->front_overrides, &sm->tray_geom);
}

/* Show the tray when the pointer nears it from below, hide it once the pointer
 * is well clear again. Hover and dwell only exist while it is shown. Returns
 * true when visibility changed. */
static bool update_reveal(snap_drag_state *sm, snap_point pt) {
    bool was = sm->tray_revealed;
    double bottom = sm->tray_geom.panel_rect.y + sm->tray_geom.panel_rect.h;
    if (sm->tray_geom.panel_rect.h <= 0.0) {
        sm->tray_revealed = false;
    } else if (!was && pt.y <= bottom + SNAP_DRAG_REVEAL_MARGIN_PT) {
        sm->tray_revealed = true;
    } else if (was && pt.y > bottom + SNAP_DRAG_HIDE_MARGIN_PT) {
        sm->tray_revealed = false;
    }
    if (!sm->tray_revealed) {
        memset(&sm->current_hit, 0, sizeof sm->current_hit);
        sm->dwell_active = false;
        sm->dwell_stack = -1;
        sm->dwell_slot = -1;
    }
    return was != sm->tray_revealed;
}

void snap_drag_init(snap_drag_state *sm, const snap_drag_config *cfg) {
    if (!sm) return;
    memset(sm, 0, sizeof *sm);
    if (cfg) {
        sm->cfg = *cfg;
    } else {
        sm->cfg.pointer_threshold_pt = SNAP_DRAG_DEFAULT_MOVE_THRESHOLD_PT;
        sm->cfg.window_threshold_pt = SNAP_DRAG_DEFAULT_WIN_THRESHOLD_PT;
        sm->cfg.size_tolerance_pt = SNAP_DRAG_DEFAULT_SIZE_TOLERANCE_PT;
        sm->cfg.timeout_ms = SNAP_DRAG_DEFAULT_TIMEOUT_MS;
    }
    if (sm->cfg.pointer_threshold_pt <= 0.0) sm->cfg.pointer_threshold_pt = SNAP_DRAG_DEFAULT_MOVE_THRESHOLD_PT;
    if (sm->cfg.window_threshold_pt <= 0.0) sm->cfg.window_threshold_pt = SNAP_DRAG_DEFAULT_WIN_THRESHOLD_PT;
    if (sm->cfg.size_tolerance_pt <= 0.0) sm->cfg.size_tolerance_pt = SNAP_DRAG_DEFAULT_SIZE_TOLERANCE_PT;
    if (sm->cfg.timeout_ms == 0) sm->cfg.timeout_ms = SNAP_DRAG_DEFAULT_TIMEOUT_MS;
    reset_overrides(sm);
}

void snap_drag_cancel(snap_drag_state *sm) {
    if (!sm) return;
    sm->generation++;
    sm->phase = SNAP_DRAG_IDLE;
    sm->window_id = 0;
    sm->active_display_id = 0;
    sm->dwell_active = false;
    sm->dwell_stack = -1;
    sm->dwell_slot = -1;
    sm->dwell_start_ms = 0;
    sm->tray_revealed = false;
    memset(&sm->tray_geom, 0, sizeof sm->tray_geom);
    memset(&sm->current_hit, 0, sizeof sm->current_hit);
    reset_overrides(sm);
}

bool snap_drag_mouse_down(snap_drag_state *sm,
                          uint64_t now_ms,
                          snap_point pt,
                          bool candidate_valid,
                          uint64_t window_id,
                          snap_rect window_frame,
                          uint32_t display_id) {
    if (!sm) return false;
    snap_drag_cancel(sm);
    sm->down_pt = pt;
    sm->last_pt = pt;
    sm->last_event_ms = now_ms;

    if (!candidate_valid || window_id == 0) {
        return false;
    }
    sm->phase = SNAP_DRAG_ARMED;
    sm->window_id = window_id;
    sm->initial_window_frame = window_frame;
    sm->last_window_frame = window_frame;
    sm->active_display_id = display_id;
    return true;
}

bool snap_drag_window_sample(snap_drag_state *sm,
                             uint64_t now_ms,
                             uint64_t generation,
                             uint64_t window_id,
                             bool still_valid,
                             snap_rect current_frame,
                             const snap_display *displays,
                             int display_count,
                             const snap_layout_set *layouts,
                             const snap_tray_config *tray_cfg) {
    if (!sm || sm->phase == SNAP_DRAG_IDLE) return false;
    if (generation != sm->generation || window_id != sm->window_id) return false;

    if (!still_valid) {
        snap_drag_cancel(sm);
        return true;
    }

    sm->last_window_frame = current_frame;
    sm->last_event_ms = now_ms;

    if (sm->phase != SNAP_DRAG_ARMED) return false;

    double ptr_dist = hypot(sm->last_pt.x - sm->down_pt.x, sm->last_pt.y - sm->down_pt.y);
    double win_dx = current_frame.x - sm->initial_window_frame.x;
    double win_dy = current_frame.y - sm->initial_window_frame.y;
    double win_dist = hypot(win_dx, win_dy);
    double dw = fabs(current_frame.w - sm->initial_window_frame.w);
    double dh = fabs(current_frame.h - sm->initial_window_frame.h);

    /* Gate out window resizes (size changed): disarm immediately so caller stops polling AX. */
    if (dw > sm->cfg.size_tolerance_pt || dh > sm->cfg.size_tolerance_pt) {
        snap_drag_cancel(sm);
        return true;
    }
    /* Gate out clicks and content drags (pointer or window didn't move enough). */
    if (ptr_dist < sm->cfg.pointer_threshold_pt || win_dist < sm->cfg.window_threshold_pt) {
        return false;
    }

    const snap_display *disp = snap_display_at_point(displays, display_count, sm->last_pt);
    if (!disp) return false;

    sm->phase = SNAP_DRAG_CONFIRMED;
    recompute_tray(sm, disp, layouts, tray_cfg);
    if (update_reveal(sm, sm->last_pt)) {
        sm->current_hit = snap_tray_hit_test(&sm->tray_geom, layouts, sm->last_pt);
    }
    return true;
}

bool snap_drag_mouse_move(snap_drag_state *sm,
                          uint64_t now_ms,
                          snap_point pt,
                          const snap_display *displays,
                          int display_count,
                          const snap_layout_set *layouts,
                          const snap_tray_config *tray_cfg) {
    if (!sm || sm->phase == SNAP_DRAG_IDLE) return false;
    sm->last_pt = pt;
    sm->last_event_ms = now_ms;

    if (sm->phase != SNAP_DRAG_CONFIRMED) return false;

    bool changed = false;
    const snap_display *disp = snap_display_at_point(displays, display_count, pt);
    if (!disp) {
        snap_drag_cancel(sm);
        return true;
    }

    if (disp->id != sm->active_display_id) {
        /* Crossing to another display clears hover and stack dwell, relocates tray. */
        sm->dwell_active = false;
        sm->dwell_stack = -1;
        sm->dwell_slot = -1;
        memset(&sm->current_hit, 0, sizeof sm->current_hit);
        recompute_tray(sm, disp, layouts, tray_cfg);
        sm->tray_revealed = false;   /* a new display's tray earns its own reveal */
        changed = true;
    }

    if (update_reveal(sm, pt)) changed = true;
    if (!sm->tray_revealed) return changed;

    snap_tray_hit next_hit = snap_tray_hit_test(&sm->tray_geom, layouts, pt);
    if (!hit_equal(&sm->current_hit, &next_hit)) {
        sm->current_hit = next_hit;
        changed = true;
    }

    if (next_hit.kind == SNAP_HIT_REAR_LAYOUT) {
        if (!sm->dwell_active ||
            sm->dwell_stack != next_hit.stack_index ||
            sm->dwell_slot != next_hit.slot_index) {
            sm->dwell_active = true;
            sm->dwell_stack = next_hit.stack_index;
            sm->dwell_slot = next_hit.slot_index;
            sm->dwell_start_ms = now_ms;
        }
    } else {
        sm->dwell_active = false;
        sm->dwell_stack = -1;
        sm->dwell_slot = -1;
    }

    return changed;
}

bool snap_drag_tick(snap_drag_state *sm,
                    uint64_t now_ms,
                    const snap_display *displays,
                    int display_count,
                    const snap_layout_set *layouts,
                    const snap_tray_config *tray_cfg) {
    if (!sm || sm->phase == SNAP_DRAG_IDLE) return false;

    if (now_ms >= sm->last_event_ms && (now_ms - sm->last_event_ms) >= sm->cfg.timeout_ms) {
        snap_drag_cancel(sm);
        return true;
    }

    if (sm->phase == SNAP_DRAG_CONFIRMED && sm->dwell_active && tray_cfg) {
        uint64_t dwell = (uint64_t)(tray_cfg->dwell_ms > 0 ? tray_cfg->dwell_ms : 500);
        if (now_ms >= sm->dwell_start_ms && (now_ms - sm->dwell_start_ms) >= dwell) {
            if (sm->dwell_stack >= 0 && sm->dwell_stack < SNAP_MAX_STACKS) {
                sm->front_overrides[sm->dwell_stack] = sm->dwell_slot;
            }
            sm->dwell_active = false;
            sm->dwell_stack = -1;
            sm->dwell_slot = -1;

            const snap_display *disp = snap_display_at_point(displays, display_count, sm->last_pt);
            if (disp && sm->tray_revealed) {
                recompute_tray(sm, disp, layouts, tray_cfg);
                sm->current_hit = snap_tray_hit_test(&sm->tray_geom, layouts, sm->last_pt);
            }
            return true;
        }
    }
    return false;
}

void snap_drag_mouse_up(snap_drag_state *sm,
                        uint64_t now_ms,
                        snap_point pt,
                        const snap_display *displays,
                        int display_count,
                        const snap_layout_set *layouts,
                        const snap_tray_config *tray_cfg,
                        snap_drag_intent *out_intent) {
    (void)now_ms;
    (void)tray_cfg;
    if (out_intent) {
        memset(out_intent, 0, sizeof *out_intent);
    }
    if (!sm) return;

    if (sm->phase == SNAP_DRAG_CONFIRMED && sm->tray_revealed &&
        sm->current_hit.kind == SNAP_HIT_ZONE) {
        const snap_display *disp = snap_display_at_point(displays, display_count, pt);
        if (disp && disp->id == sm->active_display_id) {
            snap_tray_hit final_hit = snap_tray_hit_test(&sm->tray_geom, layouts, pt);
            if (final_hit.kind == SNAP_HIT_ZONE && hit_equal(&sm->current_hit, &final_hit)) {
                if (out_intent) {
                    out_intent->should_snap = true;
                    out_intent->generation = sm->generation;
                    out_intent->window_id = sm->window_id;
                    out_intent->display_id = sm->active_display_id;
                    out_intent->target_rect = final_hit.dest_rect;
                    memcpy(out_intent->layout_id, final_hit.layout_id, sizeof out_intent->layout_id);
                    memcpy(out_intent->zone_id, final_hit.zone_id, sizeof out_intent->zone_id);
                }
            }
        }
    }

    snap_drag_cancel(sm);
}

bool snap_drag_overlay_visible(const snap_drag_state *sm) {
    return sm && sm->phase == SNAP_DRAG_CONFIRMED && sm->tray_revealed;
}

bool snap_drag_has_target(const snap_drag_state *sm, snap_rect *out_rect) {
    if (!sm || sm->phase != SNAP_DRAG_CONFIRMED || !sm->tray_revealed ||
        sm->current_hit.kind != SNAP_HIT_ZONE) {
        return false;
    }
    if (out_rect) *out_rect = sm->current_hit.dest_rect;
    return true;
}
