/* Wada Snap — portable layout grid, validation, display mapping, and tray geometry.
 *
 * Pure C99: no AppKit, no CUI. Coordinates are global screen points with a
 * top-left origin so platform adapters convert once at the boundary.
 */
#ifndef SNAP_LAYOUT_H
#define SNAP_LAYOUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "wada.h"

#define SNAP_GRID_SIZE          12
#define SNAP_MAX_LAYOUTS        128
#define SNAP_MAX_ZONES          144
#define SNAP_MAX_NAME_BYTES     128
#define SNAP_MAX_ID_BYTES       64
#define SNAP_MAX_STACKS         32
#define SNAP_MAX_STACK_ITEMS    16
#define SNAP_MAX_DISPLAYS       16
#define SNAP_CONFIG_MAX_BYTES   (1024u * 1024u)

#define SNAP_BUILTIN_FILL_ID    "builtin.fill"
#define SNAP_BUILTIN_SPLIT_ID   "builtin.split"

typedef struct snap_point {
    double x;
    double y;
} snap_point;

typedef struct snap_rect {
    double x;
    double y;
    double w;
    double h;
} snap_rect;

typedef struct snap_display {
    uint32_t id;
    snap_rect full_frame;
    snap_rect visible_frame;
    double scale;
    bool is_primary;
    char descriptor[96];
} snap_display;

typedef struct snap_zone {
    char id[SNAP_MAX_ID_BYTES];
    int x;
    int y;
    int w;
    int h;
} snap_zone;

typedef struct snap_layout {
    char id[SNAP_MAX_ID_BYTES];
    char name[SNAP_MAX_NAME_BYTES];
    bool builtin;
    int zone_count;
    snap_zone zones[SNAP_MAX_ZONES];
} snap_layout;

typedef struct snap_layout_set {
    int count;
    snap_layout items[SNAP_MAX_LAYOUTS];
} snap_layout_set;

typedef struct snap_tray_stack {
    int count;
    char layout_ids[SNAP_MAX_STACK_ITEMS][SNAP_MAX_ID_BYTES];
} snap_tray_stack;

typedef struct snap_tray_config {
    int stack_count;
    snap_tray_stack stacks[SNAP_MAX_STACKS];
    int visible_stacks;
    double vertical_fraction; /* bounded [0.02, 0.80] of visible height */
    double gap_px;            /* gap between snapped windows, [0, 48] */
    int dwell_ms;             /* rear-layout hover dwell, default 500 ms */
} snap_tray_config;

typedef struct snap_tray_rear_tab {
    int stack_index;
    int slot_index;
    char layout_id[SNAP_MAX_ID_BYTES];
    snap_rect rect;
} snap_tray_rear_tab;

typedef struct snap_tray_zone_tile {
    int stack_index;
    int layout_index;
    int zone_index;
    snap_rect tile_rect;
    snap_rect dest_rect;
} snap_tray_zone_tile;

typedef struct snap_tray_card {
    int stack_index;
    int active_slot;
    int layout_index;
    snap_rect card_rect;
    int zone_start;
    int zone_count;
    int rear_start;
    int rear_count;
} snap_tray_card;

typedef struct snap_tray_geometry {
    uint32_t display_id;
    snap_rect display_visible;
    snap_rect panel_rect;
    int card_count;
    snap_tray_card cards[SNAP_MAX_STACKS];
    int tile_count;
    snap_tray_zone_tile tiles[SNAP_MAX_STACKS * 24];
    int rear_count;
    snap_tray_rear_tab rears[SNAP_MAX_STACKS * SNAP_MAX_STACK_ITEMS];
} snap_tray_geometry;

typedef enum snap_hit_kind {
    SNAP_HIT_NONE = 0,
    SNAP_HIT_ZONE = 1,
    SNAP_HIT_REAR_LAYOUT = 2
} snap_hit_kind;

typedef struct snap_tray_hit {
    snap_hit_kind kind;
    int stack_index;
    int slot_index;
    int layout_index;
    int zone_index;
    snap_rect dest_rect;
    char layout_id[SNAP_MAX_ID_BYTES];
    char zone_id[SNAP_MAX_ID_BYTES];
} snap_tray_hit;

/* Built-ins & defaults */
void snap_layout_builtin_fill(snap_layout *out);
void snap_layout_builtin_split(snap_layout *out);
void snap_layout_set_init_defaults(snap_layout_set *set);
void snap_tray_config_init_defaults(snap_tray_config *cfg);

/* Validation */
bool snap_zones_overlap(const snap_zone *a, const snap_zone *b);
wada_status snap_layout_validate(const snap_layout *layout, wada_err *err);
wada_status snap_tray_config_validate(const snap_tray_config *cfg,
                                      const snap_layout_set *layouts,
                                      wada_err *err);

/* Lookup & CRUD helpers (in-memory) */
int snap_layout_find(const snap_layout_set *set, const char *id);
wada_status snap_layout_set_upsert(snap_layout_set *set, const snap_layout *layout, wada_err *err);
wada_status snap_layout_set_duplicate(snap_layout_set *set, const char *src_id,
                                      const char *new_id, const char *new_name, wada_err *err);
wada_status snap_layout_set_delete(snap_layout_set *set, snap_tray_config *tray,
                                   const char *id, wada_err *err);

/* Zone editing helpers */
wada_status snap_layout_add_zone(snap_layout *layout, const snap_zone *zone, wada_err *err);
wada_status snap_layout_update_zone(snap_layout *layout, int index, const snap_zone *zone, wada_err *err);
wada_status snap_layout_remove_zone(snap_layout *layout, int index, wada_err *err);
bool snap_layout_find_free_zone(const snap_layout *layout, snap_zone *out_zone);

/* The tray as one ordered list.
 *
 * snap_tray_ids flattens stacks into the order the tray shows them: front of
 * stack 0, then the rest of stack 0, then stack 1, and so on. Ids that no
 * longer resolve are skipped and a layout repeated across stacks appears once.
 * Writes at most `cap` ids and returns how many it wrote.
 *
 * snap_tray_set_ids replaces the tray with one single-item stack per id, in
 * order. It validates first, so a rejected list leaves `cfg` untouched. */
int snap_tray_ids(const snap_tray_config *cfg, const snap_layout_set *layouts,
                  char ids[][SNAP_MAX_ID_BYTES], int cap);
wada_status snap_tray_set_ids(snap_tray_config *cfg, const snap_layout_set *layouts,
                              char ids[][SNAP_MAX_ID_BYTES], int count, wada_err *err);

/* Tray stack editing helpers */
wada_status snap_tray_stack_add_layout(snap_tray_config *cfg, int stack_idx, const char *layout_id,
                                       const snap_layout_set *layouts, wada_err *err);
wada_status snap_tray_stack_remove_item(snap_tray_config *cfg, int stack_idx, int slot_idx, wada_err *err);
wada_status snap_tray_stack_promote_item(snap_tray_config *cfg, int stack_idx, int slot_idx, wada_err *err);

/* Coordinate & geometry helpers */
bool snap_rect_contains(snap_rect r, snap_point pt);
bool snap_zone_to_rect(const snap_zone *zone, snap_rect visible_frame, double gap_px, snap_rect *out);
const snap_display *snap_display_at_point(const snap_display *displays, int count, snap_point pt);
const snap_display *snap_display_find_primary(const snap_display *displays, int count);

/* Normalized frame helpers for groups */
snap_rect snap_rect_normalize(snap_rect frame, snap_rect visible_frame);
snap_rect snap_rect_denormalize_clamped(snap_rect norm, snap_rect visible_frame);

/* Tray layout & hit-testing (shared between Settings preview and desktop overlay) */
void snap_tray_compute_geometry(const snap_display *display,
                                const snap_layout_set *layouts,
                                const snap_tray_config *cfg,
                                const int *front_overrides, /* optional array[SNAP_MAX_STACKS], -1 for default 0 */
                                snap_tray_geometry *out);

snap_tray_hit snap_tray_hit_test(const snap_tray_geometry *geom,
                                 const snap_layout_set *layouts,
                                 snap_point pt);

#endif /* SNAP_LAYOUT_H */
