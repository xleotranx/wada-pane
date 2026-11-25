#include "snap_group.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_same_app_restore_and_release_gate(void) {
    snap_display displays[2] = {
        {1, {0, 0, 1440, 900}, {0, 25, 1440, 825}, 2.0, true, "disp-primary"},
        {2, {1440, 0, 1920, 1080}, {1440, 25, 1920, 1055}, 1.0, false, "disp-ext"}
    };

    const char *salt = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    char h_alpha[SNAP_TITLE_HASH_CAP], h_beta[SNAP_TITLE_HASH_CAP], h_renamed[SNAP_TITLE_HASH_CAP];
    snap_title_digest(salt, "Project Alpha", h_alpha);
    snap_title_digest(salt, "Project Beta", h_beta);
    snap_title_digest(salt, "Project Gamma", h_renamed);
    assert(strcmp(h_alpha, h_beta) != 0);

    /* Capture two visually similar windows from the same app + one ineligible window */
    snap_live_window initial[3];
    memset(initial, 0, sizeof initial);
    initial[0] = (snap_live_window){
        .live_id = 10, .bundle_id = "com.apple.Safari", .role = "AXWindow",
        .frame = {0, 25, 720, 825}, .display_id = 1, .eligible = true
    };
    snprintf(initial[0].title_hash, sizeof initial[0].title_hash, "%s", h_alpha);

    initial[1] = (snap_live_window){
        .live_id = 11, .bundle_id = "com.apple.Safari", .role = "AXWindow",
        .frame = {720, 25, 720, 825}, .display_id = 1, .eligible = true
    };
    snprintf(initial[1].title_hash, sizeof initial[1].title_hash, "%s", h_beta);

    initial[2] = (snap_live_window){
        .live_id = 12, .bundle_id = "com.apple.Safari", .role = "AXSheet",
        .frame = {100, 100, 300, 200}, .display_id = 1, .eligible = false
    };

    snap_group grp;
    int skipped = 0;
    assert(snap_group_capture("g1", "Work", initial, 3, displays, 2, &grp, &skipped) == 2);
    assert(skipped == 1);

    /* Restore in reversed live order -> must NOT swap them */
    snap_live_window live_rev[2] = {initial[1], initial[0]};
    live_rev[0].live_id = 201; /* Beta */
    live_rev[1].live_id = 200; /* Alpha */
    snap_restore_plan plan;
    snap_group_plan_restore(&grp, live_rev, 2, displays, 2, &plan);
    assert(plan.matched_count == 2);
    assert(plan.items[0].live_id == 200); /* Alpha -> left half */
    assert(plan.items[1].live_id == 201); /* Beta -> right half */

    /* Release gate: rename Beta -> Alpha still matches, Beta is skipped as ambiguous/unmatched without swapping */
    snprintf(live_rev[0].title_hash, sizeof live_rev[0].title_hash, "%s", h_renamed);
    snap_group_plan_restore(&grp, live_rev, 2, displays, 2, &plan);
    assert(plan.matched_count == 1);
    assert(plan.items[0].kind == SNAP_RESTORE_MOVE && plan.items[0].live_id == 200);
    assert(plan.items[1].kind != SNAP_RESTORE_MOVE);
}

static void test_display_fallback_and_single_window(void) {
    snap_display two[2] = {
        {1, {0, 0, 1440, 900}, {0, 25, 1440, 825}, 2.0, true, "disp-primary"},
        {2, {1440, 0, 1920, 1080}, {1440, 25, 1920, 1055}, 1.0, false, "disp-ext"}
    };

    snap_live_window orig = {
        .live_id = 1, .bundle_id = "com.apple.Terminal", .role = "AXWindow",
        .frame = {1440, 25, 960, 1055}, .display_id = 2, .eligible = true
    };
    snap_group grp;
    assert(snap_group_capture("g2", "Dev", &orig, 1, two, 2, &grp, NULL) == 1);

    /* Unplug external display -> restore falls back to primary and clamps */
    snap_live_window cur = orig;
    cur.live_id = 99;
    cur.display_id = 1;
    snap_restore_plan plan;
    snap_group_plan_restore(&grp, &cur, 1, two, 1, &plan);
    assert(plan.matched_count == 1);
    assert(plan.items[0].fallback_to_primary);
    assert(plan.items[0].target_display_id == 1);
    assert(plan.items[0].target_frame.x >= 0 && plan.items[0].target_frame.x + plan.items[0].target_frame.w <= 1440);
}

int main(void) {
    test_same_app_restore_and_release_gate();
    test_display_fallback_and_single_window();
    printf("snap_group_tests: OK\n");
    return 0;
}
