#include "snap_layout.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static double clamp_d(double v, double lo, double hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, cap, "%s", src);
}

void snap_layout_builtin_fill(snap_layout *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    copy_str(out->id, sizeof out->id, SNAP_BUILTIN_FILL_ID);
    copy_str(out->name, sizeof out->name, "Fill");
    out->builtin = true;
    out->zone_count = 1;
    copy_str(out->zones[0].id, sizeof out->zones[0].id, "z1");
    out->zones[0].x = 0;
    out->zones[0].y = 0;
    out->zones[0].w = SNAP_GRID_SIZE;
    out->zones[0].h = SNAP_GRID_SIZE;
}

void snap_layout_builtin_split(snap_layout *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    copy_str(out->id, sizeof out->id, SNAP_BUILTIN_SPLIT_ID);
    copy_str(out->name, sizeof out->name, "Split");
    out->builtin = true;
    out->zone_count = 2;
    copy_str(out->zones[0].id, sizeof out->zones[0].id, "z1");
    out->zones[0].x = 0;
    out->zones[0].y = 0;
    out->zones[0].w = SNAP_GRID_SIZE / 2;
    out->zones[0].h = SNAP_GRID_SIZE;
    copy_str(out->zones[1].id, sizeof out->zones[1].id, "z2");
    out->zones[1].x = SNAP_GRID_SIZE / 2;
    out->zones[1].y = 0;
    out->zones[1].w = SNAP_GRID_SIZE / 2;
    out->zones[1].h = SNAP_GRID_SIZE;
}

void snap_layout_set_init_defaults(snap_layout_set *set) {
    if (!set) return;
    memset(set, 0, sizeof *set);
    snap_layout_builtin_fill(&set->items[0]);
    snap_layout_builtin_split(&set->items[1]);
    set->count = 2;
}

void snap_tray_config_init_defaults(snap_tray_config *cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof *cfg);
    cfg->stack_count = 2;
    cfg->stacks[0].count = 1;
    copy_str(cfg->stacks[0].layout_ids[0], SNAP_MAX_ID_BYTES, SNAP_BUILTIN_FILL_ID);
    cfg->stacks[1].count = 1;
    copy_str(cfg->stacks[1].layout_ids[0], SNAP_MAX_ID_BYTES, SNAP_BUILTIN_SPLIT_ID);
    cfg->visible_stacks = 4;
    cfg->vertical_fraction = 0.06;
#ifdef _WIN32
    cfg->gap_px = 0.0;
#else
    cfg->gap_px = 8.0;
#endif
    cfg->dwell_ms = 500;
}

bool snap_zones_overlap(const snap_zone *a, const snap_zone *b) {
    if (!a || !b) return false;
    return (a->x < b->x + b->w) && (b->x < a->x + a->w) &&
           (a->y < b->y + b->h) && (b->y < a->y + a->h);
}

wada_status snap_layout_validate(const snap_layout *layout, wada_err *err) {
    if (!layout) return wada_err_set(err, WADA_ERR_INVALID, "layout is NULL");
    if (!layout->id[0]) return wada_err_set(err, WADA_ERR_INVALID, "layout id is empty");
    if (strlen(layout->id) >= SNAP_MAX_ID_BYTES) {
        return wada_err_set(err, WADA_ERR_INVALID, "layout id too long");
    }
    if (!layout->name[0]) return wada_err_set(err, WADA_ERR_INVALID, "layout name is empty");
    if (strlen(layout->name) >= SNAP_MAX_NAME_BYTES) {
        return wada_err_set(err, WADA_ERR_INVALID, "layout name exceeds 128 bytes");
    }
    if (layout->zone_count <= 0 || layout->zone_count > SNAP_MAX_ZONES) {
        return wada_err_set(err, WADA_ERR_INVALID, "zone count out of range (%d)", layout->zone_count);
    }

    for (int i = 0; i < layout->zone_count; i++) {
        const snap_zone *z = &layout->zones[i];
        if (!z->id[0]) {
            return wada_err_set(err, WADA_ERR_INVALID, "zone %d has empty id", i);
        }
        if (z->w <= 0 || z->h <= 0) {
            return wada_err_set(err, WADA_ERR_INVALID, "zone %s has non-positive area", z->id);
        }
        if (z->x < 0 || z->y < 0 || z->x + z->w > SNAP_GRID_SIZE || z->y + z->h > SNAP_GRID_SIZE) {
            return wada_err_set(err, WADA_ERR_INVALID, "zone %s out of 12x12 grid bounds", z->id);
        }
        for (int j = i + 1; j < layout->zone_count; j++) {
            const snap_zone *o = &layout->zones[j];
            if (strcmp(z->id, o->id) == 0) {
                return wada_err_set(err, WADA_ERR_INVALID, "duplicate zone id %s", z->id);
            }
            if (snap_zones_overlap(z, o)) {
                return wada_err_set(err, WADA_ERR_INVALID, "zones %s and %s overlap", z->id, o->id);
            }
        }
    }
    return WADA_OK;
}

int snap_layout_find(const snap_layout_set *set, const char *id) {
    if (!set || !id || !id[0]) return -1;
    for (int i = 0; i < set->count; i++) {
        if (strcmp(set->items[i].id, id) == 0) return i;
    }
    return -1;
}

wada_status snap_tray_config_validate(const snap_tray_config *cfg,
                                      const snap_layout_set *layouts,
                                      wada_err *err) {
    if (!cfg || !layouts) return wada_err_set(err, WADA_ERR_INVALID, "tray config or layouts is NULL");
    if (cfg->stack_count < 0 || cfg->stack_count > SNAP_MAX_STACKS) {
        return wada_err_set(err, WADA_ERR_INVALID, "stack count out of range");
    }
    if (cfg->visible_stacks < 1 || cfg->visible_stacks > SNAP_MAX_STACKS) {
        return wada_err_set(err, WADA_ERR_INVALID, "visible_stacks out of range");
    }
    if (!(cfg->vertical_fraction >= 0.0 && cfg->vertical_fraction <= 1.0)) {
        return wada_err_set(err, WADA_ERR_INVALID, "vertical_fraction out of range");
    }
    if (!(cfg->gap_px >= 0.0 && cfg->gap_px <= 64.0)) {
        return wada_err_set(err, WADA_ERR_INVALID, "gap_px out of range");
    }
    if (cfg->dwell_ms < 50 || cfg->dwell_ms > 5000) {
        return wada_err_set(err, WADA_ERR_INVALID, "dwell_ms out of range");
    }
    for (int s = 0; s < cfg->stack_count; s++) {
        const snap_tray_stack *st = &cfg->stacks[s];
        if (st->count <= 0 || st->count > SNAP_MAX_STACK_ITEMS) {
            return wada_err_set(err, WADA_ERR_INVALID, "stack %d has invalid count %d", s, st->count);
        }
        for (int k = 0; k < st->count; k++) {
            if (snap_layout_find(layouts, st->layout_ids[k]) < 0) {
                return wada_err_set(err, WADA_ERR_NOT_FOUND, "tray references unknown layout %s",
                                    st->layout_ids[k]);
            }
        }
    }
    return WADA_OK;
}

wada_status snap_layout_set_upsert(snap_layout_set *set, const snap_layout *layout, wada_err *err) {
    if (!set || !layout) return wada_err_set(err, WADA_ERR_INVALID, "upsert args");
    wada_status st = snap_layout_validate(layout, err);
    if (st != WADA_OK) return st;

    int idx = snap_layout_find(set, layout->id);
    if (idx >= 0) {
        if (set->items[idx].builtin) {
            return wada_err_set(err, WADA_ERR_INVALID, "built-in layout %s is read-only", layout->id);
        }
        set->items[idx] = *layout;
        set->items[idx].builtin = false;
        return WADA_OK;
    }
    if (set->count >= SNAP_MAX_LAYOUTS) {
        return wada_err_set(err, WADA_ERR_STATE, "maximum layout count (%d) reached", SNAP_MAX_LAYOUTS);
    }
    set->items[set->count] = *layout;
    set->items[set->count].builtin = false;
    set->count++;
    return WADA_OK;
}

wada_status snap_layout_set_duplicate(snap_layout_set *set, const char *src_id,
                                      const char *new_id, const char *new_name, wada_err *err) {
    if (!set || !src_id || !new_id || !new_name) {
        return wada_err_set(err, WADA_ERR_INVALID, "duplicate args");
    }
    int src_idx = snap_layout_find(set, src_id);
    if (src_idx < 0) {
        return wada_err_set(err, WADA_ERR_NOT_FOUND, "source layout %s not found", src_id);
    }
    if (snap_layout_find(set, new_id) >= 0) {
        return wada_err_set(err, WADA_ERR_EXISTS, "layout %s already exists", new_id);
    }
    snap_layout copy = set->items[src_idx];
    copy_str(copy.id, sizeof copy.id, new_id);
    copy_str(copy.name, sizeof copy.name, new_name);
    copy.builtin = false;
    return snap_layout_set_upsert(set, &copy, err);
}

wada_status snap_layout_set_delete(snap_layout_set *set, snap_tray_config *tray,
                                   const char *id, wada_err *err) {
    if (!set || !id) return wada_err_set(err, WADA_ERR_INVALID, "delete args");
    int idx = snap_layout_find(set, id);
    if (idx < 0) return wada_err_set(err, WADA_ERR_NOT_FOUND, "layout %s not found", id);
    if (set->items[idx].builtin) {
        return wada_err_set(err, WADA_ERR_INVALID, "built-in layout %s cannot be deleted", id);
    }

    for (int i = idx; i + 1 < set->count; i++) {
        set->items[i] = set->items[i + 1];
    }
    set->count--;

    if (tray) {
        int out_s = 0;
        for (int s = 0; s < tray->stack_count; s++) {
            snap_tray_stack *st = &tray->stacks[s];
            int out_k = 0;
            for (int k = 0; k < st->count; k++) {
                if (strcmp(st->layout_ids[k], id) != 0) {
                    if (out_k != k) {
                        copy_str(st->layout_ids[out_k], SNAP_MAX_ID_BYTES, st->layout_ids[k]);
                    }
                    out_k++;
                }
            }
            st->count = out_k;
            if (st->count > 0) {
                if (out_s != s) tray->stacks[out_s] = *st;
                out_s++;
            }
        }
        tray->stack_count = out_s;
        if (tray->stack_count == 0) {
            tray->stack_count = 1;
            tray->stacks[0].count = 1;
            copy_str(tray->stacks[0].layout_ids[0], SNAP_MAX_ID_BYTES, SNAP_BUILTIN_FILL_ID);
        }
    }
    return WADA_OK;
}

wada_status snap_layout_add_zone(snap_layout *layout, const snap_zone *zone, wada_err *err) {
    if (!layout || !zone) return wada_err_set(err, WADA_ERR_INVALID, "add_zone args");
    if (layout->builtin) return wada_err_set(err, WADA_ERR_INVALID, "built-in layout is read-only");
    if (layout->zone_count >= SNAP_MAX_ZONES) {
        return wada_err_set(err, WADA_ERR_STATE, "zone limit reached");
    }
    snap_layout draft = *layout;
    draft.zones[draft.zone_count++] = *zone;
    wada_status st = snap_layout_validate(&draft, err);
    if (st != WADA_OK) return st;
    *layout = draft;
    return WADA_OK;
}

wada_status snap_layout_update_zone(snap_layout *layout, int index, const snap_zone *zone, wada_err *err) {
    if (!layout || !zone) return wada_err_set(err, WADA_ERR_INVALID, "update_zone args");
    if (layout->builtin) return wada_err_set(err, WADA_ERR_INVALID, "built-in layout is read-only");
    if (index < 0 || index >= layout->zone_count) {
        return wada_err_set(err, WADA_ERR_INVALID, "zone index out of bounds");
    }
    snap_layout draft = *layout;
    draft.zones[index] = *zone;
    wada_status st = snap_layout_validate(&draft, err);
    if (st != WADA_OK) return st;
    *layout = draft;
    return WADA_OK;
}

wada_status snap_layout_remove_zone(snap_layout *layout, int index, wada_err *err) {
    if (!layout) return wada_err_set(err, WADA_ERR_INVALID, "remove_zone args");
    if (layout->builtin) return wada_err_set(err, WADA_ERR_INVALID, "built-in layout is read-only");
    if (index < 0 || index >= layout->zone_count) {
        return wada_err_set(err, WADA_ERR_INVALID, "zone index out of bounds");
    }
    if (layout->zone_count <= 1) {
        return wada_err_set(err, WADA_ERR_INVALID, "layout must keep at least one zone");
    }
    for (int i = index; i + 1 < layout->zone_count; i++) {
        layout->zones[i] = layout->zones[i + 1];
    }
    layout->zone_count--;
    return WADA_OK;
}

bool snap_layout_find_free_zone(const snap_layout *layout, snap_zone *out_zone) {
    if (!layout || !out_zone) return false;
    bool occ[SNAP_GRID_SIZE][SNAP_GRID_SIZE];
    memset(occ, 0, sizeof occ);
    int max_n = layout->zone_count;
    for (int i = 0; i < layout->zone_count; i++) {
        const snap_zone *z = &layout->zones[i];
        int n = 0;
        if (sscanf(z->id, "z%d", &n) == 1 && n > max_n) max_n = n;
        for (int yy = z->y; yy < z->y + z->h && yy < SNAP_GRID_SIZE; yy++) {
            for (int xx = z->x; xx < z->x + z->w && xx < SNAP_GRID_SIZE; xx++) {
                if (xx >= 0 && yy >= 0) occ[yy][xx] = true;
            }
        }
    }

    /* Try comfortable default sizes first (4x4, 3x3, 2x2, 1x1) scanning top-to-bottom, left-to-right. */
    static const int sizes[4] = {4, 3, 2, 1};
    for (int si = 0; si < 4; si++) {
        int sz = sizes[si];
        for (int y = 0; y <= SNAP_GRID_SIZE - sz; y++) {
            for (int x = 0; x <= SNAP_GRID_SIZE - sz; x++) {
                bool free_box = true;
                for (int dy = 0; dy < sz && free_box; dy++) {
                    for (int dx = 0; dx < sz; dx++) {
                        if (occ[y + dy][x + dx]) { free_box = false; break; }
                    }
                }
                if (free_box) {
                    memset(out_zone, 0, sizeof *out_zone);
                    snprintf(out_zone->id, sizeof out_zone->id, "z%d", max_n + 1);
                    out_zone->x = x;
                    out_zone->y = y;
                    out_zone->w = sz;
                    out_zone->h = sz;
                    return true;
                }
            }
        }
    }
    return false;
}

wada_status snap_tray_stack_add_layout(snap_tray_config *cfg, int stack_idx, const char *layout_id,
                                       const snap_layout_set *layouts, wada_err *err) {
    if (!cfg || !layout_id || !layout_id[0] || !layouts) {
        return wada_err_set(err, WADA_ERR_INVALID, "stack_add_layout args");
    }
    if (stack_idx < 0 || stack_idx >= cfg->stack_count) {
        return wada_err_set(err, WADA_ERR_INVALID, "stack index out of range");
    }
    if (snap_layout_find(layouts, layout_id) < 0) {
        return wada_err_set(err, WADA_ERR_NOT_FOUND, "layout %s not found", layout_id);
    }
    snap_tray_stack *st = &cfg->stacks[stack_idx];
    for (int k = 0; k < st->count; k++) {
        if (strcmp(st->layout_ids[k], layout_id) == 0) {
            return wada_err_set(err, WADA_ERR_EXISTS, "Already in this stack");
        }
    }
    if (st->count >= SNAP_MAX_STACK_ITEMS) {
        return wada_err_set(err, WADA_ERR_STATE, "stack item limit reached");
    }
    copy_str(st->layout_ids[st->count], SNAP_MAX_ID_BYTES, layout_id);
    st->count++;
    return WADA_OK;
}

wada_status snap_tray_stack_remove_item(snap_tray_config *cfg, int stack_idx, int slot_idx, wada_err *err) {
    if (!cfg) return wada_err_set(err, WADA_ERR_INVALID, "stack_remove_item args");
    if (stack_idx < 0 || stack_idx >= cfg->stack_count) {
        return wada_err_set(err, WADA_ERR_INVALID, "stack index out of range");
    }
    snap_tray_stack *st = &cfg->stacks[stack_idx];
    if (slot_idx < 0 || slot_idx >= st->count) {
        return wada_err_set(err, WADA_ERR_INVALID, "slot index out of range");
    }
    if (st->count == 1) {
        if (cfg->stack_count <= 1) {
            return wada_err_set(err, WADA_ERR_INVALID, "tray must keep at least one stack");
        }
        for (int s = stack_idx; s + 1 < cfg->stack_count; s++) {
            cfg->stacks[s] = cfg->stacks[s + 1];
        }
        cfg->stack_count--;
        return WADA_OK;
    }
    for (int k = slot_idx; k + 1 < st->count; k++) {
        copy_str(st->layout_ids[k], SNAP_MAX_ID_BYTES, st->layout_ids[k + 1]);
    }
    st->count--;
    return WADA_OK;
}

wada_status snap_tray_stack_promote_item(snap_tray_config *cfg, int stack_idx, int slot_idx, wada_err *err) {
    if (!cfg) return wada_err_set(err, WADA_ERR_INVALID, "stack_promote_item args");
    if (stack_idx < 0 || stack_idx >= cfg->stack_count) {
        return wada_err_set(err, WADA_ERR_INVALID, "stack index out of range");
    }
    snap_tray_stack *st = &cfg->stacks[stack_idx];
    if (slot_idx < 0 || slot_idx >= st->count) {
        return wada_err_set(err, WADA_ERR_INVALID, "slot index out of range");
    }
    if (slot_idx == 0) return WADA_OK;
    char promoted[SNAP_MAX_ID_BYTES];
    copy_str(promoted, sizeof promoted, st->layout_ids[slot_idx]);
    for (int k = slot_idx; k > 0; k--) {
        copy_str(st->layout_ids[k], SNAP_MAX_ID_BYTES, st->layout_ids[k - 1]);
    }
    copy_str(st->layout_ids[0], SNAP_MAX_ID_BYTES, promoted);
    return WADA_OK;
}

int snap_tray_ids(const snap_tray_config *cfg, const snap_layout_set *layouts,
                  char ids[][SNAP_MAX_ID_BYTES], int cap) {
    if (!cfg || !layouts || !ids || cap <= 0) return 0;
    int n = 0;
    for (int s = 0; s < cfg->stack_count && n < cap; s++) {
        for (int k = 0; k < cfg->stacks[s].count && n < cap; k++) {
            const char *id = cfg->stacks[s].layout_ids[k];
            if (snap_layout_find(layouts, id) < 0) continue;
            bool seen = false;
            for (int i = 0; i < n; i++) {
                if (strcmp(ids[i], id) == 0) { seen = true; break; }
            }
            if (seen) continue;
            copy_str(ids[n], SNAP_MAX_ID_BYTES, id);
            n++;
        }
    }
    return n;
}

wada_status snap_tray_set_ids(snap_tray_config *cfg, const snap_layout_set *layouts,
                              char ids[][SNAP_MAX_ID_BYTES], int count, wada_err *err) {
    if (!cfg || !layouts || !ids) return wada_err_set(err, WADA_ERR_INVALID, "tray_set_ids args");
    if (count < 0 || count > SNAP_MAX_STACKS) {
        return wada_err_set(err, WADA_ERR_INVALID, "tray list holds %d layouts, max %d",
                            count, SNAP_MAX_STACKS);
    }
    for (int i = 0; i < count; i++) {
        if (snap_layout_find(layouts, ids[i]) < 0) {
            return wada_err_set(err, WADA_ERR_NOT_FOUND, "tray list names unknown layout %s", ids[i]);
        }
        for (int j = 0; j < i; j++) {
            if (strcmp(ids[i], ids[j]) == 0) {
                return wada_err_set(err, WADA_ERR_EXISTS, "tray list repeats %s", ids[i]);
            }
        }
    }

    snap_tray_config next = *cfg;
    next.stack_count = count;
    for (int i = 0; i < count; i++) {
        next.stacks[i].count = 1;
        copy_str(next.stacks[i].layout_ids[0], SNAP_MAX_ID_BYTES, ids[i]);
    }
    int visible = count > 0 ? count : 1;
    if (visible > 8) visible = 8;
    next.visible_stacks = visible;

    wada_status st = snap_tray_config_validate(&next, layouts, err);
    if (st != WADA_OK) return st;
    *cfg = next;
    return WADA_OK;
}

bool snap_rect_contains(snap_rect r, snap_point pt) {
    return pt.x >= r.x && pt.x < (r.x + r.w) && pt.y >= r.y && pt.y < (r.y + r.h);
}

bool snap_zone_to_rect(const snap_zone *zone, snap_rect visible_frame, double gap_px, snap_rect *out) {
    if (!zone || !out) return false;
    if (visible_frame.w <= 0.0 || visible_frame.h <= 0.0) return false;
    if (zone->w <= 0 || zone->h <= 0) return false;
    if (zone->x < 0 || zone->y < 0 ||
        zone->x + zone->w > SNAP_GRID_SIZE || zone->y + zone->h > SNAP_GRID_SIZE) {
        return false;
    }

    /* Compute neighboring edges from identical grid boundaries so shared edges align cleanly. */
    double gx0 = floor(visible_frame.x + (visible_frame.w * (double)zone->x) / (double)SNAP_GRID_SIZE + 0.5);
    double gx1 = floor(visible_frame.x + (visible_frame.w * (double)(zone->x + zone->w)) / (double)SNAP_GRID_SIZE + 0.5);
    double gy0 = floor(visible_frame.y + (visible_frame.h * (double)zone->y) / (double)SNAP_GRID_SIZE + 0.5);
    double gy1 = floor(visible_frame.y + (visible_frame.h * (double)(zone->y + zone->h)) / (double)SNAP_GRID_SIZE + 0.5);

    double gap = clamp_d(gap_px, 0.0, 64.0);
    double half_gap = floor(gap * 0.5 + 0.5);
    double inset_l = (zone->x == 0) ? gap : half_gap;
    double inset_r = (zone->x + zone->w == SNAP_GRID_SIZE) ? gap : (gap - half_gap);
    double inset_t = (zone->y == 0) ? gap : half_gap;
    double inset_b = (zone->y + zone->h == SNAP_GRID_SIZE) ? gap : (gap - half_gap);

    double x = gx0 + inset_l;
    double y = gy0 + inset_t;
    double w = (gx1 - inset_r) - x;
    double h = (gy1 - inset_b) - y;

    if (w <= 0.0 || h <= 0.0) return false;
    out->x = x;
    out->y = y;
    out->w = w;
    out->h = h;
    return true;
}

const snap_display *snap_display_at_point(const snap_display *displays, int count, snap_point pt) {
    if (!displays || count <= 0) return NULL;
    for (int i = 0; i < count; i++) {
        if (snap_rect_contains(displays[i].full_frame, pt)) {
            return &displays[i];
        }
    }
    /* Fallback: nearest display by clamped distance to full_frame */
    int best = 0;
    double best_d2 = 1e30;
    for (int i = 0; i < count; i++) {
        snap_rect r = displays[i].full_frame;
        double cx = clamp_d(pt.x, r.x, r.x + r.w);
        double cy = clamp_d(pt.y, r.y, r.y + r.h);
        double dx = pt.x - cx;
        double dy = pt.y - cy;
        double d2 = dx * dx + dy * dy;
        if (d2 < best_d2) {
            best_d2 = d2;
            best = i;
        }
    }
    return &displays[best];
}

const snap_display *snap_display_find_primary(const snap_display *displays, int count) {
    if (!displays || count <= 0) return NULL;
    for (int i = 0; i < count; i++) {
        if (displays[i].is_primary) return &displays[i];
    }
    return &displays[0];
}

snap_rect snap_rect_normalize(snap_rect frame, snap_rect visible_frame) {
    snap_rect n = {0.0, 0.0, 1.0, 1.0};
    if (visible_frame.w <= 0.0 || visible_frame.h <= 0.0) return n;
    n.x = (frame.x - visible_frame.x) / visible_frame.w;
    n.y = (frame.y - visible_frame.y) / visible_frame.h;
    n.w = frame.w / visible_frame.w;
    n.h = frame.h / visible_frame.h;
    return n;
}

snap_rect snap_rect_denormalize_clamped(snap_rect norm, snap_rect visible_frame) {
    snap_rect r;
    double w = clamp_d(norm.w * visible_frame.w, 120.0, visible_frame.w);
    double h = clamp_d(norm.h * visible_frame.h, 80.0, visible_frame.h);
    double x = visible_frame.x + norm.x * visible_frame.w;
    double y = visible_frame.y + norm.y * visible_frame.h;

    if (x < visible_frame.x) x = visible_frame.x;
    if (y < visible_frame.y) y = visible_frame.y;
    if (x + w > visible_frame.x + visible_frame.w) {
        x = visible_frame.x + visible_frame.w - w;
    }
    if (y + h > visible_frame.y + visible_frame.h) {
        y = visible_frame.y + visible_frame.h - h;
    }

    r.x = floor(x + 0.5);
    r.y = floor(y + 0.5);
    r.w = floor(w + 0.5);
    r.h = floor(h + 0.5);
    return r;
}

void snap_tray_compute_geometry(const snap_display *display,
                                const snap_layout_set *layouts,
                                const snap_tray_config *cfg,
                                const int *front_overrides,
                                snap_tray_geometry *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!display || !layouts || !cfg) return;

    out->display_id = display->id;
    out->display_visible = display->visible_frame;

    int max_stacks = cfg->stack_count;
    if (cfg->visible_stacks > 0 && cfg->visible_stacks < max_stacks) {
        max_stacks = cfg->visible_stacks;
    }
    if (max_stacks <= 0) return;

    double vis_w = display->visible_frame.w;
    double vis_h = display->visible_frame.h;
    if (vis_w <= 60.0 || vis_h <= 60.0) return;

    double aspect = clamp_d(vis_w / vis_h, 1.15, 2.2);
    double pad_x = 14.0;
    double pad_y = 12.0;
    double card_gap = 12.0;
    double card_h = 68.0;
    double card_w = floor(card_h * aspect + 0.5);
    double rear_tab_h = 18.0;
    double rear_tab_gap = 4.0;

    /* Check if any visible stack has rear layouts so we reserve bottom tab strip height. */
    bool any_rears = false;
    for (int s = 0; s < max_stacks; s++) {
        if (cfg->stacks[s].count > 1) {
            any_rears = true;
            break;
        }
    }

    /* Shrink cards proportionally if total width would exceed 92% of display width. */
    double max_panel_w = floor(vis_w * 0.92);
    double raw_panel_w = pad_x * 2.0 + max_stacks * card_w + (max_stacks - 1) * card_gap;
    if (raw_panel_w > max_panel_w && raw_panel_w > 1.0) {
        double avail = max_panel_w - pad_x * 2.0 - (max_stacks - 1) * card_gap;
        if (avail < max_stacks * 44.0) avail = max_stacks * 44.0;
        card_w = floor(avail / (double)max_stacks);
        card_h = floor(clamp_d(card_w / aspect, 36.0, 68.0));
    }

    double panel_w = pad_x * 2.0 + max_stacks * card_w + (max_stacks - 1) * card_gap;
    double panel_h = pad_y * 2.0 + card_h + (any_rears ? (rear_tab_gap + rear_tab_h) : 0.0);

    double vfrac = clamp_d(cfg->vertical_fraction, 0.02, 0.80);
    double panel_x = floor(display->visible_frame.x + (vis_w - panel_w) * 0.5 + 0.5);
    double panel_y = floor(display->visible_frame.y + vis_h * vfrac + 0.5);

    /* Clamp strictly inside visible_frame */
    if (panel_x < display->visible_frame.x + 8.0) panel_x = display->visible_frame.x + 8.0;
    if (panel_x + panel_w > display->visible_frame.x + vis_w - 8.0) {
        panel_x = display->visible_frame.x + vis_w - panel_w - 8.0;
    }
    if (panel_y < display->visible_frame.y + 8.0) panel_y = display->visible_frame.y + 8.0;
    if (panel_y + panel_h > display->visible_frame.y + vis_h - 8.0) {
        panel_y = display->visible_frame.y + vis_h - panel_h - 8.0;
    }

    out->panel_rect = (snap_rect){panel_x, panel_y, panel_w, panel_h};

    const int max_tiles = (int)(sizeof(out->tiles) / sizeof(out->tiles[0]));
    const int max_rears = (int)(sizeof(out->rears) / sizeof(out->rears[0]));

    for (int s = 0; s < max_stacks; s++) {
        const snap_tray_stack *st = &cfg->stacks[s];
        if (st->count <= 0) continue;

        int active_slot = 0;
        if (front_overrides && front_overrides[s] >= 0 && front_overrides[s] < st->count) {
            active_slot = front_overrides[s];
        }
        int layout_idx = snap_layout_find(layouts, st->layout_ids[active_slot]);
        if (layout_idx < 0) continue;

        double cx = panel_x + pad_x + s * (card_w + card_gap);
        double cy = panel_y + pad_y;

        snap_tray_card *card = &out->cards[out->card_count];
        card->stack_index = s;
        card->active_slot = active_slot;
        card->layout_index = layout_idx;
        card->card_rect = (snap_rect){cx, cy, card_w, card_h};
        card->zone_start = out->tile_count;
        card->zone_count = 0;
        card->rear_start = out->rear_count;
        card->rear_count = 0;

        const snap_layout *lay = &layouts->items[layout_idx];
        double inner_pad = 3.0;
        double inner_x = cx + inner_pad;
        double inner_y = cy + inner_pad;
        double inner_w = card_w - inner_pad * 2.0;
        double inner_h = card_h - inner_pad * 2.0;
        double tile_gap = 2.0;

        for (int z = 0; z < lay->zone_count && out->tile_count < max_tiles; z++) {
            const snap_zone *zone = &lay->zones[z];
            snap_rect dest;
            if (!snap_zone_to_rect(zone, display->visible_frame, cfg->gap_px, &dest)) {
                continue;
            }
            double tx0 = inner_x + (inner_w * (double)zone->x) / (double)SNAP_GRID_SIZE;
            double tx1 = inner_x + (inner_w * (double)(zone->x + zone->w)) / (double)SNAP_GRID_SIZE;
            double ty0 = inner_y + (inner_h * (double)zone->y) / (double)SNAP_GRID_SIZE;
            double ty1 = inner_y + (inner_h * (double)(zone->y + zone->h)) / (double)SNAP_GRID_SIZE;

            double t_l = (zone->x == 0) ? 0.0 : tile_gap * 0.5;
            double t_r = (zone->x + zone->w == SNAP_GRID_SIZE) ? 0.0 : tile_gap * 0.5;
            double t_t = (zone->y == 0) ? 0.0 : tile_gap * 0.5;
            double t_b = (zone->y + zone->h == SNAP_GRID_SIZE) ? 0.0 : tile_gap * 0.5;

            double tw = (tx1 - t_r) - (tx0 + t_l);
            double th = (ty1 - t_b) - (ty0 + t_t);
            if (tw <= 1.0 || th <= 1.0) continue;

            snap_tray_zone_tile *tile = &out->tiles[out->tile_count++];
            tile->stack_index = s;
            tile->layout_index = layout_idx;
            tile->zone_index = z;
            tile->tile_rect = (snap_rect){tx0 + t_l, ty0 + t_t, tw, th};
            tile->dest_rect = dest;
            card->zone_count++;
        }

        /* Rear layout selector tabs below the card for stacks with >1 layout */
        int rear_slots = st->count - 1;
        if (rear_slots > 0) {
            double tab_y = cy + card_h + rear_tab_gap;
            double tab_gap = 4.0;
            double tab_w = floor((card_w - tab_gap * (rear_slots - 1)) / (double)rear_slots);
            if (tab_w < 14.0) tab_w = 14.0;
            int placed = 0;
            for (int k = 0; k < st->count && out->rear_count < max_rears; k++) {
                if (k == active_slot) continue;
                snap_tray_rear_tab *tab = &out->rears[out->rear_count++];
                tab->stack_index = s;
                tab->slot_index = k;
                copy_str(tab->layout_id, sizeof tab->layout_id, st->layout_ids[k]);
                tab->rect = (snap_rect){cx + placed * (tab_w + tab_gap), tab_y, tab_w, rear_tab_h};
                card->rear_count++;
                placed++;
            }
        }

        out->card_count++;
    }
}

snap_tray_hit snap_tray_hit_test(const snap_tray_geometry *geom,
                                 const snap_layout_set *layouts,
                                 snap_point pt) {
    snap_tray_hit hit;
    memset(&hit, 0, sizeof hit);
    hit.kind = SNAP_HIT_NONE;
    hit.stack_index = -1;
    hit.slot_index = -1;
    hit.layout_index = -1;
    hit.zone_index = -1;

    if (!geom || !layouts) return hit;
    if (!snap_rect_contains(geom->panel_rect, pt)) return hit;

    for (int i = 0; i < geom->tile_count; i++) {
        const snap_tray_zone_tile *t = &geom->tiles[i];
        if (snap_rect_contains(t->tile_rect, pt)) {
            hit.kind = SNAP_HIT_ZONE;
            hit.stack_index = t->stack_index;
            hit.layout_index = t->layout_index;
            hit.zone_index = t->zone_index;
            hit.dest_rect = t->dest_rect;
            if (t->layout_index >= 0 && t->layout_index < layouts->count) {
                const snap_layout *lay = &layouts->items[t->layout_index];
                copy_str(hit.layout_id, sizeof hit.layout_id, lay->id);
                if (t->zone_index >= 0 && t->zone_index < lay->zone_count) {
                    copy_str(hit.zone_id, sizeof hit.zone_id, lay->zones[t->zone_index].id);
                }
            }
            return hit;
        }
    }

    for (int i = 0; i < geom->rear_count; i++) {
        const snap_tray_rear_tab *tab = &geom->rears[i];
        if (snap_rect_contains(tab->rect, pt)) {
            hit.kind = SNAP_HIT_REAR_LAYOUT;
            hit.stack_index = tab->stack_index;
            hit.slot_index = tab->slot_index;
            copy_str(hit.layout_id, sizeof hit.layout_id, tab->layout_id);
            return hit;
        }
    }

    return hit;
}
