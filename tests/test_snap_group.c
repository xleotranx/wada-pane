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

static void test_onscreen_window_correlation(void) {
    const char *salt = "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210";
    char h1[SNAP_TITLE_HASH_CAP], h2[SNAP_TITLE_HASH_CAP];
    snap_title_digest(salt, "Doc One", h1);
    snap_title_digest(salt, "Doc Two", h2);

    /* 1. Off-Space AX window excluded; on-screen windows matched by PID + bounds */
    snap_ax_candidate ax[3];
    memset(ax, 0, sizeof ax);
    ax[0] = (snap_ax_candidate){ .owner_pid = 100, .frame = {0, 25, 720, 800} };     /* on-screen */
    ax[1] = (snap_ax_candidate){ .owner_pid = 100, .frame = {720, 25, 720, 800} };   /* other Space (not in CG list) */
    ax[2] = (snap_ax_candidate){ .owner_pid = 200, .frame = {0, 25, 720, 800} };     /* different PID, same bounds */

    snap_onscreen_window cg[2];
    memset(cg, 0, sizeof cg);
    cg[0] = (snap_onscreen_window){ .owner_pid = 100, .bounds = {1, 25, 720, 800} }; /* within 4pt tol */
    cg[1] = (snap_onscreen_window){ .owner_pid = 200, .bounds = {0, 25, 720, 800} };

    bool matched[3] = {false};
    assert(snap_correlate_onscreen_windows(ax, 3, cg, 2, 4.0, matched) == 2);
    assert(matched[0] == true);
    assert(matched[1] == false);
    assert(matched[2] == true);

    /* 2. Two overlapping identical-bounds windows of same PID without CG title -> ambiguous, skip both */
    snap_ax_candidate overlap[2];
    memset(overlap, 0, sizeof overlap);
    overlap[0] = (snap_ax_candidate){ .owner_pid = 300, .frame = {100, 100, 600, 400} };
    overlap[1] = (snap_ax_candidate){ .owner_pid = 300, .frame = {100, 100, 600, 400} };
    snprintf(overlap[0].title_hash, sizeof overlap[0].title_hash, "%s", h1);
    snprintf(overlap[1].title_hash, sizeof overlap[1].title_hash, "%s", h2);

    snap_onscreen_window cg_no_title[1];
    memset(cg_no_title, 0, sizeof cg_no_title);
    cg_no_title[0] = (snap_onscreen_window){ .owner_pid = 300, .bounds = {100, 100, 600, 400} };

    bool ov_matched[2] = {false};
    assert(snap_correlate_onscreen_windows(overlap, 2, cg_no_title, 1, 4.0, ov_matched) == 0);
    assert(!ov_matched[0] && !ov_matched[1]);

    /* 3. With CG title corroboration, the exact on-screen window matches unambiguously */
    snprintf(cg_no_title[0].title_hash, sizeof cg_no_title[0].title_hash, "%s", h2);
    assert(snap_correlate_onscreen_windows(overlap, 2, cg_no_title, 1, 4.0, ov_matched) == 1);
    assert(!ov_matched[0] && ov_matched[1]);
}

int main(void) {
    test_same_app_restore_and_release_gate();
    test_display_fallback_and_single_window();
    test_onscreen_window_correlation();
    printf("snap_group_tests: OK\n");
    return 0;
}
