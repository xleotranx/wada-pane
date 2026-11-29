#include "snap_layout.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static void test_builtins_and_validation(void) {
    static snap_layout_set set;
    snap_layout_set_init_defaults(&set);
    assert(set.count == 2);
    assert(snap_layout_validate(&set.items[0], NULL) == WADA_OK);
    assert(snap_layout_validate(&set.items[1], NULL) == WADA_OK);

    /* Built-ins are read-only */
    snap_layout mod = set.items[0];
    assert(snap_layout_set_upsert(&set, &mod, NULL) != WADA_OK);
    assert(snap_layout_set_delete(&set, NULL, SNAP_BUILTIN_FILL_ID, NULL) != WADA_OK);

    /* Shared edges and empty grid cells are valid */
    snap_layout custom;
    memset(&custom, 0, sizeof custom);
    snprintf(custom.id, sizeof custom.id, "custom.thirds");
    snprintf(custom.name, sizeof custom.name, "Thirds");
    custom.zone_count = 2;
    custom.zones[0] = (snap_zone){"left", 0, 0, 4, 12};
    custom.zones[1] = (snap_zone){"mid", 4, 0, 4, 12};
    assert(snap_layout_validate(&custom, NULL) == WADA_OK);

    /* Overlapping interiors are rejected */
    custom.zones[1] = (snap_zone){"mid", 3, 0, 4, 12};
    assert(snap_layout_validate(&custom, NULL) != WADA_OK);

    /* Out of bounds rejected */
    custom.zones[1] = (snap_zone){"mid", 10, 0, 4, 12};
    assert(snap_layout_validate(&custom, NULL) != WADA_OK);

    /* Duplicate zone IDs rejected */
    custom.zones[1] = (snap_zone){"left", 4, 0, 4, 12};
    assert(snap_layout_validate(&custom, NULL) != WADA_OK);
}

static void test_odd_display_and_negative_origins(void) {
    /* Odd display dimensions + negative origin (display to left and above primary) */
    snap_rect vis = {-1920.0, -1055.0, 1919.0, 1055.0};
    snap_zone left = {"z1", 0, 0, 6, 12};
    snap_zone right = {"z2", 6, 0, 6, 12};

    snap_rect rl, rr;
    assert(snap_zone_to_rect(&left, vis, 8.0, &rl));
    assert(snap_zone_to_rect(&right, vis, 8.0, &rr));

    /* Left and right must not overlap and must have exact 8px gap between them */
    assert(rl.x >= vis.x);
    assert(rl.x + rl.w < rr.x);
    assert(fabs((rr.x - (rl.x + rl.w)) - 8.0) <= 1.0);
    assert(rr.x + rr.w <= vis.x + vis.w);

    /* Collapsed target rejected when gap exceeds tiny visible rect */
    snap_rect tiny = {0, 0, 10, 10};
    snap_rect collapsed;
    assert(!snap_zone_to_rect(&left, tiny, 32.0, &collapsed));
}

static void test_tray_geometry_and_delete_cleanup(void) {
    static snap_layout_set set;
    snap_layout_set_init_defaults(&set);
    snap_tray_config tray;
    snap_tray_config_init_defaults(&tray);

    assert(snap_layout_set_duplicate(&set, SNAP_BUILTIN_SPLIT_ID, "custom.1", "Custom 1", NULL) == WADA_OK);
    /* Put custom.1 as rear layout in stack 0 */
    tray.stacks[0].count = 2;
    snprintf(tray.stacks[0].layout_ids[1], SNAP_MAX_ID_BYTES, "custom.1");
    assert(snap_tray_config_validate(&tray, &set, NULL) == WADA_OK);

    snap_display disp = {
        .id = 1,
        .full_frame = {0, 0, 1512, 982},
        .visible_frame = {0, 38, 1512, 880},
        .scale = 2.0,
        .is_primary = true,
        .descriptor = "0610-a042-00000000"
    };

    snap_tray_geometry geom;
    snap_tray_compute_geometry(&disp, &set, &tray, NULL, &geom);
    assert(geom.card_count == 2);
    assert(geom.tile_count == 3); /* Fill (1) + Split (2) */
    assert(geom.rear_count == 1); /* custom.1 rear tab */

    /* Hit test center of first Split zone tile */
    const snap_tray_zone_tile *t = &geom.tiles[1];
    snap_point center = {t->tile_rect.x + t->tile_rect.w * 0.5, t->tile_rect.y + t->tile_rect.h * 0.5};
    snap_tray_hit hit = snap_tray_hit_test(&geom, &set, center);
    assert(hit.kind == SNAP_HIT_ZONE);
    assert(strcmp(hit.layout_id, SNAP_BUILTIN_SPLIT_ID) == 0);
    assert(strcmp(hit.zone_id, "z1") == 0);
    assert(fabs(hit.dest_rect.x - t->dest_rect.x) < 0.01);

    /* Hit test rear tab */
    snap_point rc = {geom.rears[0].rect.x + geom.rears[0].rect.w * 0.5,
                     geom.rears[0].rect.y + geom.rears[0].rect.h * 0.5};
    snap_tray_hit rhit = snap_tray_hit_test(&geom, &set, rc);
    assert(rhit.kind == SNAP_HIT_REAR_LAYOUT);
    assert(rhit.stack_index == 0 && rhit.slot_index == 1);

    /* Deleting custom.1 strips it from tray cleanly */
    assert(snap_layout_set_delete(&set, &tray, "custom.1", NULL) == WADA_OK);
    assert(tray.stacks[0].count == 1);
    assert(snap_tray_config_validate(&tray, &set, NULL) == WADA_OK);
}

static void test_free_zone_and_stack_editing(void) {
    static snap_layout_set set;
    snap_layout_set_init_defaults(&set);
    assert(snap_layout_set_duplicate(&set, SNAP_BUILTIN_SPLIT_ID, "custom.ed", "Editor", NULL) == WADA_OK);
    snap_layout *lay = &set.items[2];

    /* Split fills entire 12x12 grid -> no free zone */
    snap_zone free_z;
    assert(!snap_layout_find_free_zone(lay, &free_z));

    /* Remove right half -> free zone found cleanly in right half and validates */
    assert(snap_layout_remove_zone(lay, 1, NULL) == WADA_OK);
    assert(snap_layout_find_free_zone(lay, &free_z));
    assert(free_z.x >= 6 && free_z.w == 4 && free_z.h == 4);
    assert(snap_layout_add_zone(lay, &free_z, NULL) == WADA_OK);
    assert(lay->zone_count == 2);

    /* Stack add, duplicate rejection, promote to front, and item removal */
    snap_tray_config tray;
    snap_tray_config_init_defaults(&tray);
    assert(snap_tray_stack_add_layout(&tray, 0, "custom.ed", &set, NULL) == WADA_OK);
    assert(tray.stacks[0].count == 2);
    /* Duplicate in same stack rejected */
    assert(snap_tray_stack_add_layout(&tray, 0, "custom.ed", &set, NULL) == WADA_ERR_EXISTS);
    /* Promote slot 1 to front (slot 0) */
    assert(snap_tray_stack_promote_item(&tray, 0, 1, NULL) == WADA_OK);
    assert(strcmp(tray.stacks[0].layout_ids[0], "custom.ed") == 0);
    assert(strcmp(tray.stacks[0].layout_ids[1], SNAP_BUILTIN_FILL_ID) == 0);
    /* Remove slot 1 leaves stack intact */
    assert(snap_tray_stack_remove_item(&tray, 0, 1, NULL) == WADA_OK);
    assert(tray.stacks[0].count == 1);
    /* Removing the sole item in stack 1 removes that stack */
    assert(snap_tray_stack_remove_item(&tray, 1, 0, NULL) == WADA_OK);
    assert(tray.stack_count == 1);
    /* Removing the last remaining stack is rejected */
    assert(snap_tray_stack_remove_item(&tray, 0, 0, NULL) != WADA_OK);
}

static void test_tray_flatten_and_round_trip(void) {
    static snap_layout_set set;
    snap_layout_set_init_defaults(&set);

    snap_layout custom;
    memset(&custom, 0, sizeof custom);
    snprintf(custom.id, sizeof custom.id, "custom.third");
    snprintf(custom.name, sizeof custom.name, "Third");
    custom.zone_count = 3;
    custom.zones[0] = (snap_zone){"a", 0, 0, 4, 12};
    custom.zones[1] = (snap_zone){"b", 4, 0, 4, 12};
    custom.zones[2] = (snap_zone){"c", 8, 0, 4, 12};
    assert(snap_layout_set_upsert(&set, &custom, NULL) == WADA_OK);

    /* Order runs stack by stack, and a layout repeated across stacks appears once. */
    snap_tray_config tray;
    snap_tray_config_init_defaults(&tray);
    tray.stacks[0].count = 2;
    snprintf(tray.stacks[0].layout_ids[0], SNAP_MAX_ID_BYTES, "%s", SNAP_BUILTIN_SPLIT_ID);
    snprintf(tray.stacks[0].layout_ids[1], SNAP_MAX_ID_BYTES, "%s", SNAP_BUILTIN_FILL_ID);
    tray.stacks[1].count = 1;
    snprintf(tray.stacks[1].layout_ids[0], SNAP_MAX_ID_BYTES, "custom.third");
    tray.stacks[2].count = 1;
    snprintf(tray.stacks[2].layout_ids[0], SNAP_MAX_ID_BYTES, "%s", SNAP_BUILTIN_FILL_ID);
    tray.stack_count = 3;

    char ids[SNAP_MAX_STACKS][SNAP_MAX_ID_BYTES];
    int n = snap_tray_ids(&tray, &set, ids, SNAP_MAX_STACKS);
    assert(n == 3);
    assert(strcmp(ids[0], SNAP_BUILTIN_SPLIT_ID) == 0);
    assert(strcmp(ids[1], SNAP_BUILTIN_FILL_ID) == 0);
    assert(strcmp(ids[2], "custom.third") == 0);

    /* An id that no longer resolves is skipped, not listed. */
    snprintf(tray.stacks[0].layout_ids[0], SNAP_MAX_ID_BYTES, "gone.missing");
    n = snap_tray_ids(&tray, &set, ids, SNAP_MAX_STACKS);
    assert(n == 2);
    assert(strcmp(ids[0], SNAP_BUILTIN_FILL_ID) == 0);

    /* cap is respected */
    n = snap_tray_ids(&tray, &set, ids, 1);
    assert(n == 1);

    /* A flat list round-trips: one single-item stack each, in order. */
    char want[SNAP_MAX_STACKS][SNAP_MAX_ID_BYTES];
    snprintf(want[0], SNAP_MAX_ID_BYTES, "custom.third");
    snprintf(want[1], SNAP_MAX_ID_BYTES, "%s", SNAP_BUILTIN_FILL_ID);
    snap_tray_config flat;
    snap_tray_config_init_defaults(&flat);
    assert(snap_tray_set_ids(&flat, &set, want, 2, NULL) == WADA_OK);
    assert(flat.stack_count == 2);
    assert(flat.stacks[0].count == 1);
    assert(flat.stacks[1].count == 1);
    assert(flat.visible_stacks == 2);
    assert(snap_tray_config_validate(&flat, &set, NULL) == WADA_OK);

    char back[SNAP_MAX_STACKS][SNAP_MAX_ID_BYTES];
    int m = snap_tray_ids(&flat, &set, back, SNAP_MAX_STACKS);
    assert(m == 2);
    assert(strcmp(back[0], want[0]) == 0);
    assert(strcmp(back[1], want[1]) == 0);

    /* An empty tray is legal and still validates. */
    assert(snap_tray_set_ids(&flat, &set, want, 0, NULL) == WADA_OK);
    assert(flat.stack_count == 0);
    assert(flat.visible_stacks == 1);
    assert(snap_tray_config_validate(&flat, &set, NULL) == WADA_OK);

    /* A rejected list leaves the tray exactly as it was. */
    snap_tray_config before = flat;
    char bad[SNAP_MAX_STACKS][SNAP_MAX_ID_BYTES];
    snprintf(bad[0], SNAP_MAX_ID_BYTES, "%s", SNAP_BUILTIN_FILL_ID);
    snprintf(bad[1], SNAP_MAX_ID_BYTES, "%s", SNAP_BUILTIN_FILL_ID);
    assert(snap_tray_set_ids(&flat, &set, bad, 2, NULL) != WADA_OK);
    assert(memcmp(&flat, &before, sizeof flat) == 0);

    snprintf(bad[0], SNAP_MAX_ID_BYTES, "nope.none");
    assert(snap_tray_set_ids(&flat, &set, bad, 1, NULL) != WADA_OK);
    assert(memcmp(&flat, &before, sizeof flat) == 0);

    /* More ids than the tray can hold is rejected. */
    char many[SNAP_MAX_STACKS + 1][SNAP_MAX_ID_BYTES];
    memset(many, 0, sizeof many);
    assert(snap_tray_set_ids(&flat, &set, many, SNAP_MAX_STACKS + 1, NULL) != WADA_OK);
}

int main(void) {
    test_builtins_and_validation();
    test_odd_display_and_negative_origins();
    test_tray_geometry_and_delete_cleanup();
    test_free_zone_and_stack_editing();
    test_tray_flatten_and_round_trip();
    printf("snap_layout_tests: OK\n");
    return 0;
}
