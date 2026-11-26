/* Wada Snap — portable window group capture filtering and restore planning.
 *
 * Pure C99: takes a live window inventory and display list, produces a
 * deterministic restore plan without performing any OS window mutations.
 */
#ifndef SNAP_GROUP_H
#define SNAP_GROUP_H

#include <stdbool.h>
#include <stdint.h>

#include "snap_layout.h"

#define SNAP_MAX_GROUPS             64
#define SNAP_MAX_GROUP_WINDOWS      64
#define SNAP_BUNDLE_ID_CAP          128
#define SNAP_ROLE_CAP               64
#define SNAP_AX_ID_CAP              128
#define SNAP_TITLE_HASH_CAP         65 /* 64 hex chars + NUL */
#define SNAP_APP_NAME_CAP           128
#define SNAP_APP_PATH_CAP           512
#define SNAP_LAUNCH_ARGS_CAP        256

typedef struct snap_group_entry {
    char bundle_id[SNAP_BUNDLE_ID_CAP];
    char role[SNAP_ROLE_CAP];
    char ax_identifier[SNAP_AX_ID_CAP]; /* optional stable AX identifier */
    char title_hash[SNAP_TITLE_HASH_CAP]; /* locally salted digest; never plain title */
    snap_rect norm_frame;               /* normalized [0,1] relative to display visible_frame */
    char display_descriptor[96];
    uint32_t display_id;
    char app_name[SNAP_APP_NAME_CAP];
    char app_path[SNAP_APP_PATH_CAP];
    char launch_args[SNAP_LAUNCH_ARGS_CAP];
    bool launch_if_missing;
} snap_group_entry;

typedef struct snap_group {
    char id[SNAP_MAX_ID_BYTES];
    char name[SNAP_MAX_NAME_BYTES];
    int window_count;
    snap_group_entry windows[SNAP_MAX_GROUP_WINDOWS];
} snap_group;

typedef struct snap_live_window {
    uint64_t live_id;
    char bundle_id[SNAP_BUNDLE_ID_CAP];
    char role[SNAP_ROLE_CAP];
    char ax_identifier[SNAP_AX_ID_CAP];
    char title_hash[SNAP_TITLE_HASH_CAP];
    snap_rect frame;
    uint32_t display_id;
    bool eligible;
    char app_name[SNAP_APP_NAME_CAP];
    char app_path[SNAP_APP_PATH_CAP];
} snap_live_window;

typedef enum snap_restore_action_kind {
    SNAP_RESTORE_MOVE = 0,
    SNAP_RESTORE_SKIPPED_MISSING = 1,
    SNAP_RESTORE_SKIPPED_AMBIGUOUS = 2,
    SNAP_RESTORE_LAUNCH = 3
} snap_restore_action_kind;

typedef struct snap_restore_item {
    int entry_index;
    snap_restore_action_kind kind;
    uint64_t live_id;
    uint32_t target_display_id;
    snap_rect target_frame;
    bool fallback_to_primary;
} snap_restore_item;

typedef struct snap_restore_plan {
    int count;
    int matched_count;
    int launch_count;
    int skipped_missing;
    int skipped_ambiguous;
    snap_restore_item items[SNAP_MAX_GROUP_WINDOWS];
} snap_restore_plan;

/* On-screen window entry (e.g. from CGWindowListCopyWindowInfo) for correlating
 * AX windows to the currently visible desktop context (excluding other Spaces). */
typedef struct snap_onscreen_window {
    int32_t owner_pid;
    snap_rect bounds;
    char title_hash[SNAP_TITLE_HASH_CAP]; /* optional corroboration when available */
} snap_onscreen_window;

/* Candidate AX window belonging to `owner_pid` before on-screen correlation. */
typedef struct snap_ax_candidate {
    int32_t owner_pid;
    snap_rect frame;
    char title_hash[SNAP_TITLE_HASH_CAP];
} snap_ax_candidate;

/* Correlates AX window candidates against on-screen CGWindowList entries using
 * ownership + bounds (and optional title hash corroboration). Writes `true` to
 * `out_matched[i]` only when candidate `i` unambiguously joins to an on-screen
 * entry; never guesses when overlapping candidates cannot be distinguished.
 * Returns count of unambiguously matched candidates. */
int snap_correlate_onscreen_windows(const snap_ax_candidate *ax_windows,
                                    int ax_count,
                                    const snap_onscreen_window *onscreen,
                                    int onscreen_count,
                                    double bounds_tol_pt,
                                    bool *out_matched);

/* Capture helper: populates `out_group` from eligible live windows.
 * Returns number of captured windows; sets *out_skipped if non-NULL. */
int snap_group_capture(const char *id,
                       const char *name,
                       const snap_live_window *live,
                       int live_count,
                       const snap_display *displays,
                       int display_count,
                       snap_group *out_group,
                       int *out_skipped);

/* Deterministic restore planning: builds the complete match plan before any move. */
void snap_group_plan_restore(const snap_group *group,
                             const snap_live_window *live,
                             int live_count,
                             const snap_display *displays,
                             int display_count,
                             snap_restore_plan *out_plan);

/* Removes entry at `index` and shifts remaining entries left. */
bool snap_group_remove_entry(snap_group *group, int index);

/* Salted SHA-256 hex digest helper (pure C99, no OpenSSL/CommonCrypto needed). */
void snap_title_digest(const char *salt_hex, const char *title_utf8, char out_hex[SNAP_TITLE_HASH_CAP]);

#endif /* SNAP_GROUP_H */
