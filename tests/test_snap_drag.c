#include "snap_drag.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void make_env(snap_display displays[2], snap_layout_set *layouts, snap_tray_config *tray) {
    displays[0] = (snap_display){
        .id = 1,
        .full_frame = {0, 0, 1440, 900},
        .visible_frame = {0, 25, 1440, 825},
        .scale = 2.0,
        .is_primary = true,
        .descriptor = "primary"
    };
    displays[1] = (snap_display){
        .id = 2,
        .full_frame = {-1920, -200, 1920, 1080},
        .visible_frame = {-1920, -175, 1920, 1055},
        .scale = 1.0,
        .is_primary = false,
        .descriptor = "left-external"
    };
    snap_layout_set_init_defaults(layouts);
    snap_tray_config_init_defaults(tray);
    assert(snap_layout_set_duplicate(layouts, SNAP_BUILTIN_SPLIT_ID, "custom.rear", "Rear Split", NULL) == WADA_OK);
    tray->stacks[0].count = 2;
    snprintf(tray->stacks[0].layout_ids[1], SNAP_MAX_ID_BYTES, "custom.rear");
}

static void test_content_drag_and_resize_gated(void) {
    snap_display displays[2];
    static snap_layout_set layouts;
    snap_tray_config tray;
    make_env(displays, &layouts, &tray);

    snap_drag_state sm;
    snap_drag_init(&sm, NULL);

    snap_rect w0 = {200, 200, 600, 400};
    assert(snap_drag_mouse_down(&sm, 100, (snap_point){300, 300}, true, 42, w0, 1));
    assert(sm.phase == SNAP_DRAG_ARMED);

    /* Content drag: pointer moves 40pt, window origin does NOT move */
    snap_drag_mouse_move(&sm, 120, (snap_point){340, 300}, displays, 2, &layouts, &tray);
    assert(!snap_drag_window_sample(&sm, 125, sm.generation, 42, true, w0, displays, 2, &layouts, &tray));
    assert(sm.phase == SNAP_DRAG_ARMED);
    assert(!snap_drag_overlay_visible(&sm));

    /* Window resize: origin moves slightly AND size changes by 30pt -> disarms immediately */
    snap_rect w_resized = {205, 200, 630, 400};
    assert(snap_drag_window_sample(&sm, 140, sm.generation, 42, true, w_resized, displays, 2, &layouts, &tray));
    assert(sm.phase == SNAP_DRAG_IDLE);
    assert(!snap_drag_overlay_visible(&sm));

    /* Subsequent samples after resize disarm are ignored */
    assert(!snap_drag_window_sample(&sm, 145, sm.generation, 42, true, (snap_rect){260, 200, 600, 400},
                                    displays, 2, &layouts, &tray));
    assert(sm.phase == SNAP_DRAG_IDLE);

    /* Release after resize disarm -> no snap */
    snap_drag_intent intent;
    snap_drag_mouse_up(&sm, 150, (snap_point){340, 300}, displays, 2, &layouts, &tray, &intent);
    assert(!intent.should_snap);
    assert(sm.phase == SNAP_DRAG_IDLE);
}

static void test_valid_drag_display_crossing_and_dwell(void) {
    snap_display displays[2];
    static snap_layout_set layouts;
    snap_tray_config tray;
    make_env(displays, &layouts, &tray);

    snap_drag_state sm;
    snap_drag_init(&sm, NULL);

    snap_rect w0 = {200, 200, 600, 400};
    assert(snap_drag_mouse_down(&sm, 1000, (snap_point){300, 210}, true, 77, w0, 1));
    uint64_t gen = sm.generation;

    /* Stale generation sample ignored */
    assert(!snap_drag_window_sample(&sm, 1010, gen - 1, 77, true, (snap_rect){230, 210, 600, 400},
                                    displays, 2, &layouts, &tray));

    /* Real window drag confirms */
    snap_drag_mouse_move(&sm, 1020, (snap_point){320, 220}, displays, 2, &layouts, &tray);
    assert(snap_drag_window_sample(&sm, 1025, gen, 77, true, (snap_rect){220, 210, 600, 400},
                                   displays, 2, &layouts, &tray));
    assert(sm.phase == SNAP_DRAG_CONFIRMED);
    assert(snap_drag_overlay_visible(&sm));
    assert(sm.active_display_id == 1);

    /* Hover rear layout tab on stack 0 -> dwell 500ms promotes it for THIS drag only */
    assert(sm.tray_geom.rear_count == 1);
    snap_point rear_pt = {
        sm.tray_geom.rears[0].rect.x + sm.tray_geom.rears[0].rect.w * 0.5,
        sm.tray_geom.rears[0].rect.y + sm.tray_geom.rears[0].rect.h * 0.5
    };
    snap_drag_mouse_move(&sm, 1100, rear_pt, displays, 2, &layouts, &tray);
    assert(sm.dwell_active);
    assert(!snap_drag_tick(&sm, 1500, displays, 2, &layouts, &tray)); /* 400ms < 500ms */
    assert(snap_drag_tick(&sm, 1600, displays, 2, &layouts, &tray));  /* 500ms reached! */
    assert(sm.front_overrides[0] == 1);

    /* Cross to negative-origin secondary display -> relocates tray & clears dwell */
    snap_drag_mouse_move(&sm, 1700, (snap_point){-500, 100}, displays, 2, &layouts, &tray);
    assert(sm.active_display_id == 2);
    assert(!sm.dwell_active);

    /* Hover a zone tile on display 2 and release -> snap intent matches display 2 */
    const snap_tray_zone_tile *tile = &sm.tray_geom.tiles[0];
    snap_point zpt = {tile->tile_rect.x + tile->tile_rect.w * 0.5,
                      tile->tile_rect.y + tile->tile_rect.h * 0.5};
    snap_drag_mouse_move(&sm, 1750, zpt, displays, 2, &layouts, &tray);
    snap_rect preview;
    assert(snap_drag_has_target(&sm, &preview));

    snap_drag_intent intent;
    snap_drag_mouse_up(&sm, 1760, zpt, displays, 2, &layouts, &tray, &intent);
    assert(intent.should_snap);
    assert(intent.window_id == 77);
    assert(intent.display_id == 2);
    assert(intent.target_rect.x < 0.0);
    assert(sm.phase == SNAP_DRAG_IDLE);
    /* Temporary override cleared after drag */
    assert(sm.front_overrides[0] == -1);
}

static void test_timeout_cancellation(void) {
    snap_display displays[2];
    static snap_layout_set layouts;
    snap_tray_config tray;
    make_env(displays, &layouts, &tray);

    snap_drag_state sm;
    snap_drag_init(&sm, NULL);
    assert(snap_drag_mouse_down(&sm, 100, (snap_point){100, 100}, true, 9, (snap_rect){50, 50, 400, 300}, 1));
    assert(snap_drag_tick(&sm, 20000, displays, 2, &layouts, &tray));
    assert(sm.phase == SNAP_DRAG_IDLE);
}

static void test_release_outside_and_mismatch_rejected(void) {
    snap_display displays[2];
    static snap_layout_set layouts;
    snap_tray_config tray;
    make_env(displays, &layouts, &tray);

    snap_drag_state sm;
    snap_drag_init(&sm, NULL);
    snap_rect w0 = {200, 200, 600, 400};
    assert(snap_drag_mouse_down(&sm, 100, (snap_point){300, 210}, true, 55, w0, 1));
    uint64_t gen = sm.generation;
    snap_drag_mouse_move(&sm, 110, (snap_point){320, 220}, displays, 2, &layouts, &tray);
    assert(snap_drag_window_sample(&sm, 115, gen, 55, true, (snap_rect){220, 210, 600, 400},
                                   displays, 2, &layouts, &tray));
    assert(sm.phase == SNAP_DRAG_CONFIRMED);

    /* Hover tile 0, then release on tile 1 without moving first -> mismatch must NOT snap */
    assert(sm.tray_geom.tile_count >= 2);
    const snap_tray_zone_tile *t0 = &sm.tray_geom.tiles[0];
    const snap_tray_zone_tile *t1 = &sm.tray_geom.tiles[1];
    snap_point p0 = {t0->tile_rect.x + t0->tile_rect.w * 0.5, t0->tile_rect.y + t0->tile_rect.h * 0.5};
    snap_point p1 = {t1->tile_rect.x + t1->tile_rect.w * 0.5, t1->tile_rect.y + t1->tile_rect.h * 0.5};
    snap_drag_mouse_move(&sm, 120, p0, displays, 2, &layouts, &tray);
    assert(snap_drag_has_target(&sm, NULL));

    snap_drag_intent intent;
    snap_drag_mouse_up(&sm, 125, p1, displays, 2, &layouts, &tray, &intent);
    assert(!intent.should_snap);
    assert(sm.phase == SNAP_DRAG_IDLE);

    /* Release completely outside tray -> must NOT snap */
    assert(snap_drag_mouse_down(&sm, 200, (snap_point){300, 210}, true, 56, w0, 1));
    gen = sm.generation;
    snap_drag_mouse_move(&sm, 210, (snap_point){320, 220}, displays, 2, &layouts, &tray);
    assert(snap_drag_window_sample(&sm, 215, gen, 56, true, (snap_rect){220, 210, 600, 400},
                                   displays, 2, &layouts, &tray));
    snap_drag_mouse_move(&sm, 220, p0, displays, 2, &layouts, &tray);
    snap_drag_mouse_up(&sm, 225, (snap_point){10, 800}, displays, 2, &layouts, &tray, &intent);
    assert(!intent.should_snap);
}

/* Moving a window around the middle of the screen must not bring up the tray;
 * heading for the top does, and going well back down hides it again. */
static void test_tray_reveals_near_top_only(void) {
    snap_display displays[2];
    static snap_layout_set layouts;
    snap_tray_config tray;
    make_env(displays, &layouts, &tray);

    snap_drag_state sm;
    snap_drag_init(&sm, NULL);
    snap_rect w0 = {500, 550, 600, 300};
    assert(snap_drag_mouse_down(&sm, 100, (snap_point){700, 600}, true, 88, w0, 1));
    uint64_t gen = sm.generation;
    snap_drag_mouse_move(&sm, 110, (snap_point){740, 610}, displays, 2, &layouts, &tray);
    assert(snap_drag_window_sample(&sm, 115, gen, 88, true, (snap_rect){540, 560, 600, 300},
                                   displays, 2, &layouts, &tray));
    assert(sm.phase == SNAP_DRAG_CONFIRMED);
    assert(!snap_drag_overlay_visible(&sm));          /* confirmed, but far from the top */

    double bottom = sm.tray_geom.panel_rect.y + sm.tray_geom.panel_rect.h;
    double mid_x = sm.tray_geom.panel_rect.x + sm.tray_geom.panel_rect.w * 0.5;

    /* Sideways across the middle: still hidden, nothing reported as changed */
    assert(!snap_drag_mouse_move(&sm, 120, (snap_point){200, 610}, displays, 2, &layouts, &tray));
    assert(!snap_drag_overlay_visible(&sm));

    /* Just outside the reveal band: hidden */
    snap_drag_mouse_move(&sm, 130, (snap_point){mid_x, bottom + SNAP_DRAG_REVEAL_MARGIN_PT + 1.0},
                         displays, 2, &layouts, &tray);
    assert(!snap_drag_overlay_visible(&sm));

    /* Into the band: revealed, and the move reports a change so the overlay redraws */
    assert(snap_drag_mouse_move(&sm, 140, (snap_point){mid_x, bottom + 10.0}, displays, 2, &layouts, &tray));
    assert(snap_drag_overlay_visible(&sm));

    /* Between the two margins: stays up (no flicker at the edge) */
    snap_drag_mouse_move(&sm, 150, (snap_point){mid_x, bottom + SNAP_DRAG_REVEAL_MARGIN_PT + 40.0},
                         displays, 2, &layouts, &tray);
    assert(snap_drag_overlay_visible(&sm));

    /* Hover a zone, then drag well back down: hidden, and the target is gone */
    const snap_tray_zone_tile *t = &sm.tray_geom.tiles[0];
    snap_point zp = {t->tile_rect.x + t->tile_rect.w * 0.5, t->tile_rect.y + t->tile_rect.h * 0.5};
    snap_drag_mouse_move(&sm, 160, zp, displays, 2, &layouts, &tray);
    assert(snap_drag_has_target(&sm, NULL));
    assert(snap_drag_mouse_move(&sm, 170, (snap_point){mid_x, bottom + SNAP_DRAG_HIDE_MARGIN_PT + 1.0},
                                displays, 2, &layouts, &tray));
    assert(!snap_drag_overlay_visible(&sm));
    assert(!snap_drag_has_target(&sm, NULL));

    /* Released while hidden: the window stays where the user put it */
    snap_drag_intent intent;
    snap_drag_mouse_up(&sm, 180, (snap_point){mid_x, bottom + SNAP_DRAG_HIDE_MARGIN_PT + 1.0},
                       displays, 2, &layouts, &tray, &intent);
    assert(!intent.should_snap);
    assert(sm.phase == SNAP_DRAG_IDLE);
    assert(!sm.tray_revealed);
}

/* After a rear tab promotes its layout, the demoted layout's tab sits under
 * the pointer. Small moves there must not start a new dwell and swap the two
 * back; leaving the tabs and returning does. */
static void test_dwell_does_not_flip_back(void) {
    snap_display displays[2];
    static snap_layout_set layouts;
    snap_tray_config tray;
    make_env(displays, &layouts, &tray);

    snap_drag_state sm;
    snap_drag_init(&sm, NULL);
    assert(snap_drag_mouse_down(&sm, 1000, (snap_point){300, 210}, true, 5, (snap_rect){200, 200, 600, 400}, 1));
    uint64_t gen = sm.generation;
    snap_drag_mouse_move(&sm, 1020, (snap_point){320, 220}, displays, 2, &layouts, &tray);
    assert(snap_drag_window_sample(&sm, 1025, gen, 5, true, (snap_rect){220, 210, 600, 400},
                                   displays, 2, &layouts, &tray));
    assert(snap_drag_overlay_visible(&sm));

    snap_rect tab = sm.tray_geom.rears[0].rect;
    snap_point on_tab = {tab.x + tab.w * 0.5, tab.y + tab.h * 0.5};
    snap_point on_tab2 = {on_tab.x + 1.0, on_tab.y};
    snap_drag_mouse_move(&sm, 1100, on_tab, displays, 2, &layouts, &tray);
    assert(snap_drag_tick(&sm, 1600, displays, 2, &layouts, &tray));
    assert(sm.front_overrides[0] == 1);

    /* Jiggle on the (now demoted) tab well past the dwell time: no swap back */
    snap_drag_mouse_move(&sm, 1650, on_tab2, displays, 2, &layouts, &tray);
    assert(!sm.dwell_active);
    snap_drag_mouse_move(&sm, 1700, on_tab, displays, 2, &layouts, &tray);
    assert(!snap_drag_tick(&sm, 2400, displays, 2, &layouts, &tray));
    assert(sm.front_overrides[0] == 1);

    /* Leave the tabs, come back: the dwell works again */
    const snap_tray_zone_tile *t = &sm.tray_geom.tiles[0];
    snap_drag_mouse_move(&sm, 2500, (snap_point){t->tile_rect.x + 2.0, t->tile_rect.y + 2.0},
                         displays, 2, &layouts, &tray);
    tab = sm.tray_geom.rears[0].rect;
    on_tab = (snap_point){tab.x + tab.w * 0.5, tab.y + tab.h * 0.5};
    snap_drag_mouse_move(&sm, 2600, on_tab, displays, 2, &layouts, &tray);
    assert(sm.dwell_active);
    assert(snap_drag_tick(&sm, 3200, displays, 2, &layouts, &tray));
    assert(sm.front_overrides[0] == 0);
}

int main(void) {
    test_content_drag_and_resize_gated();
    test_tray_reveals_near_top_only();
    test_valid_drag_display_crossing_and_dwell();
    test_timeout_cancellation();
    test_release_outside_and_mismatch_rejected();
    test_dwell_does_not_flip_back();
    printf("snap_drag_tests: OK\n");
    return 0;
}
