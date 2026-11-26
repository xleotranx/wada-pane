#include "snap_group.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, cap, "%s", src);
}

/* ---- Compact portable SHA-256 for locally salted title digests ---- */

typedef struct sha256_ctx {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t data[64];
    size_t datalen;
} sha256_ctx;

static const uint32_t K256[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static inline uint32_t rotr32(uint32_t x, uint32_t n) { return (x >> n) | (x << (32u - n)); }

static void sha256_transform(sha256_ctx *ctx, const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) | ((uint32_t)block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2], d = ctx->state[3];
    uint32_t e = ctx->state[4], f = ctx->state[5], g = ctx->state[6], h = ctx->state[7];

    for (int i = 0; i < 64; i++) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + S1 + ch + K256[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;

        h = g; g = f; f = e; e = d + temp1;
        d = c; c = b; b = a; a = temp1 + temp2;
    }

    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

static void sha256_init(sha256_ctx *ctx) {
    ctx->datalen = 0;
    ctx->bitlen = 0;
    ctx->state[0] = 0x6a09e667u; ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u; ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu; ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu; ctx->state[7] = 0x5be0cd19u;
}

static void sha256_update(sha256_ctx *ctx, const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        ctx->data[ctx->datalen++] = data[i];
        if (ctx->datalen == 64) {
            sha256_transform(ctx, ctx->data);
            ctx->bitlen += 512;
            ctx->datalen = 0;
        }
    }
}

static void sha256_final(sha256_ctx *ctx, uint8_t hash[32]) {
    size_t i = ctx->datalen;
    ctx->bitlen += (uint64_t)ctx->datalen * 8u;
    ctx->data[i++] = 0x80u;
    if (i > 56) {
        while (i < 64) ctx->data[i++] = 0;
        sha256_transform(ctx, ctx->data);
        i = 0;
    }
    while (i < 56) ctx->data[i++] = 0;
    for (int j = 7; j >= 0; j--) {
        ctx->data[56 + (7 - j)] = (uint8_t)((ctx->bitlen >> (j * 8)) & 0xffu);
    }
    sha256_transform(ctx, ctx->data);
    for (int j = 0; j < 8; j++) {
        hash[j * 4] = (uint8_t)((ctx->state[j] >> 24) & 0xffu);
        hash[j * 4 + 1] = (uint8_t)((ctx->state[j] >> 16) & 0xffu);
        hash[j * 4 + 2] = (uint8_t)((ctx->state[j] >> 8) & 0xffu);
        hash[j * 4 + 3] = (uint8_t)(ctx->state[j] & 0xffu);
    }
}

void snap_title_digest(const char *salt_hex, const char *title_utf8, char out_hex[SNAP_TITLE_HASH_CAP]) {
    if (!out_hex) return;
    out_hex[0] = '\0';
    if (!title_utf8 || !title_utf8[0]) return;

    sha256_ctx ctx;
    sha256_init(&ctx);
    if (salt_hex && salt_hex[0]) {
        sha256_update(&ctx, (const uint8_t *)salt_hex, strlen(salt_hex));
    }
    const uint8_t sep = ':';
    sha256_update(&ctx, &sep, 1);
    sha256_update(&ctx, (const uint8_t *)title_utf8, strlen(title_utf8));

    uint8_t digest[32];
    sha256_final(&ctx, digest);
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out_hex[i * 2] = hex[(digest[i] >> 4) & 0xf];
        out_hex[i * 2 + 1] = hex[digest[i] & 0xf];
    }
    out_hex[64] = '\0';
}

/* ---- On-screen CG <-> AX Correlation ---- */

static bool rects_match_tol(snap_rect a, snap_rect b, double tol) {
    return fabs(a.x - b.x) <= tol && fabs(a.y - b.y) <= tol &&
           fabs(a.w - b.w) <= tol && fabs(a.h - b.h) <= tol;
}

int snap_correlate_onscreen_windows(const snap_ax_candidate *ax_windows,
                                    int ax_count,
                                    const snap_onscreen_window *onscreen,
                                    int onscreen_count,
                                    double bounds_tol_pt,
                                    bool *out_matched) {
    if (!out_matched || ax_count <= 0) return 0;
    for (int i = 0; i < ax_count; i++) out_matched[i] = false;
    if (!ax_windows || !onscreen || onscreen_count <= 0) return 0;

    if (bounds_tol_pt < 0.0) bounds_tol_pt = 4.0;
    bool cg_used[512];
    memset(cg_used, 0, sizeof cg_used);
    int capped_cg = onscreen_count > 512 ? 512 : onscreen_count;
    int matched_total = 0;

    /* Pass 1: exact PID + bounds + matching non-empty title hash (unambiguous on both sides). */
    for (int i = 0; i < ax_count; i++) {
        const snap_ax_candidate *ax = &ax_windows[i];
        if (!ax->title_hash[0]) continue;

        int ax_dups = 0;
        for (int a = 0; a < ax_count; a++) {
            if (ax_windows[a].owner_pid == ax->owner_pid &&
                rects_match_tol(ax_windows[a].frame, ax->frame, bounds_tol_pt) &&
                ax_windows[a].title_hash[0] &&
                strcmp(ax_windows[a].title_hash, ax->title_hash) == 0) {
                ax_dups++;
            }
        }
        if (ax_dups != 1) continue;

        int cg_idx = -1;
        int cg_matches = 0;
        for (int j = 0; j < capped_cg; j++) {
            if (cg_used[j]) continue;
            const snap_onscreen_window *cg = &onscreen[j];
            if (cg->owner_pid != ax->owner_pid) continue;
            if (!rects_match_tol(ax->frame, cg->bounds, bounds_tol_pt)) continue;
            if (cg->title_hash[0] && strcmp(cg->title_hash, ax->title_hash) == 0) {
                cg_idx = j;
                cg_matches++;
            }
        }
        if (cg_matches == 1) {
            cg_used[cg_idx] = true;
            out_matched[i] = true;
            matched_total++;
        }
    }

    /* Pass 2: PID + bounds when exactly one remaining AX candidate matches one or more
     * unreserved on-screen CG windows at those bounds (and no title hash contradicts it).
     * Never guess when multiple remaining AX windows share identical bounds. */
    for (int i = 0; i < ax_count; i++) {
        if (out_matched[i]) continue;
        const snap_ax_candidate *ax = &ax_windows[i];

        int ax_peer_count = 0;
        for (int a = 0; a < ax_count; a++) {
            if (out_matched[a]) continue;
            if (ax_windows[a].owner_pid == ax->owner_pid &&
                rects_match_tol(ax_windows[a].frame, ax->frame, bounds_tol_pt)) {
                ax_peer_count++;
            }
        }
        if (ax_peer_count != 1) continue;

        int cg_idx = -1;
        int cg_matches = 0;
        for (int j = 0; j < capped_cg; j++) {
            if (cg_used[j]) continue;
            const snap_onscreen_window *cg = &onscreen[j];
            if (cg->owner_pid != ax->owner_pid) continue;
            if (!rects_match_tol(ax->frame, cg->bounds, bounds_tol_pt)) continue;
            if (cg->title_hash[0] && ax->title_hash[0] &&
                strcmp(cg->title_hash, ax->title_hash) != 0) {
                continue;
            }
            if (cg_idx < 0) cg_idx = j;
            cg_matches++;
        }
        if (cg_matches == 1) {
            cg_used[cg_idx] = true;
            out_matched[i] = true;
            matched_total++;
        }
    }

    return matched_total;
}

/* ---- Capture & Restore Planning ---- */

static const snap_display *find_display_for_window(const snap_display *displays,
                                                   int display_count,
                                                   uint32_t display_id,
                                                   snap_rect frame) {
    if (!displays || display_count <= 0) return NULL;
    if (display_id != 0) {
        for (int i = 0; i < display_count; i++) {
            if (displays[i].id == display_id) return &displays[i];
        }
    }
    snap_point center = {frame.x + frame.w * 0.5, frame.y + frame.h * 0.5};
    return snap_display_at_point(displays, display_count, center);
}

static void derive_app_name(const char *bundle_id, char *out, size_t cap) {
    copy_str(out, cap, bundle_id);
    size_t len = strlen(out);
    if (len > 4) {
        const char *ext = out + len - 4;
        if ((ext[0] == '.') &&
            (ext[1] == 'e' || ext[1] == 'E') &&
            (ext[2] == 'x' || ext[2] == 'X') &&
            (ext[3] == 'e' || ext[3] == 'E')) {
            out[len - 4] = '\0';
        }
    }
}

int snap_group_capture(const char *id,
                       const char *name,
                       const snap_live_window *live,
                       int live_count,
                       const snap_display *displays,
                       int display_count,
                       snap_group *out_group,
                       int *out_skipped) {
    if (out_skipped) *out_skipped = 0;
    if (!out_group) return 0;
    memset(out_group, 0, sizeof *out_group);
    copy_str(out_group->id, sizeof out_group->id, id);
    copy_str(out_group->name, sizeof out_group->name, name);

    int skipped = 0;
    int disp_order[SNAP_MAX_GROUP_WINDOWS];
    for (int i = 0; i < live_count; i++) {
        const snap_live_window *w = &live[i];
        if (!w->eligible || !w->bundle_id[0] || w->frame.w <= 0.0 || w->frame.h <= 0.0) {
            skipped++;
            continue;
        }
        if (out_group->window_count >= SNAP_MAX_GROUP_WINDOWS) {
            skipped++;
            continue;
        }
        const snap_display *disp = find_display_for_window(displays, display_count, w->display_id, w->frame);
        if (!disp) {
            skipped++;
            continue;
        }

        int d_idx = (int)(disp - displays);
        int out_i = out_group->window_count++;
        disp_order[out_i] = d_idx;
        snap_group_entry *e = &out_group->windows[out_i];
        copy_str(e->bundle_id, sizeof e->bundle_id, w->bundle_id);
        copy_str(e->role, sizeof e->role, w->role[0] ? w->role : "AXWindow");
        copy_str(e->ax_identifier, sizeof e->ax_identifier, w->ax_identifier);
        copy_str(e->title_hash, sizeof e->title_hash, w->title_hash);
        e->norm_frame = snap_rect_normalize(w->frame, disp->visible_frame);
        copy_str(e->display_descriptor, sizeof e->display_descriptor, disp->descriptor);
        e->display_id = disp->id;
        if (w->app_name[0]) {
            copy_str(e->app_name, sizeof e->app_name, w->app_name);
        } else {
            derive_app_name(w->bundle_id, e->app_name, sizeof e->app_name);
        }
        copy_str(e->app_path, sizeof e->app_path, w->app_path);
        e->launch_args[0] = '\0';
        e->launch_if_missing = true;
    }

    /* Sort captured entries spatially: display order, vertical band, left-to-right, top-to-bottom. */
    for (int i = 1; i < out_group->window_count; i++) {
        snap_group_entry key = out_group->windows[i];
        int key_d = disp_order[i];
        int key_band = (int)floor(key.norm_frame.y * 4.0);
        int j = i - 1;
        while (j >= 0) {
            const snap_group_entry *cur = &out_group->windows[j];
            int cur_d = disp_order[j];
            int cur_band = (int)floor(cur->norm_frame.y * 4.0);
            bool key_before = false;
            if (key_d != cur_d) {
                key_before = (key_d < cur_d);
            } else if (key_band != cur_band) {
                key_before = (key_band < cur_band);
            } else if (fabs(key.norm_frame.x - cur->norm_frame.x) > 1e-6) {
                key_before = (key.norm_frame.x < cur->norm_frame.x);
            } else {
                key_before = (key.norm_frame.y < cur->norm_frame.y);
            }
            if (!key_before) break;
            out_group->windows[j + 1] = out_group->windows[j];
            disp_order[j + 1] = disp_order[j];
            j--;
        }
        out_group->windows[j + 1] = key;
        disp_order[j + 1] = key_d;
    }

    if (out_skipped) *out_skipped = skipped;
    return out_group->window_count;
}

static bool role_compatible(const char *saved_role, const char *live_role) {
    if (!saved_role || !saved_role[0]) return true;
    if (!live_role || !live_role[0]) return true;
    return strcmp(saved_role, live_role) == 0;
}

static const snap_display *resolve_target_display(const snap_group_entry *e,
                                                  const snap_display *displays,
                                                  int display_count,
                                                  bool *used_fallback) {
    if (used_fallback) *used_fallback = false;
    if (!displays || display_count <= 0) return NULL;

    if (e->display_descriptor[0]) {
        for (int i = 0; i < display_count; i++) {
            if (strcmp(displays[i].descriptor, e->display_descriptor) == 0) {
                return &displays[i];
            }
        }
    }
    if (e->display_id != 0) {
        for (int i = 0; i < display_count; i++) {
            if (displays[i].id == e->display_id) {
                return &displays[i];
            }
        }
    }
    if (used_fallback) *used_fallback = true;
    return snap_display_find_primary(displays, display_count);
}

void snap_group_plan_restore(const snap_group *group,
                             const snap_live_window *live,
                             int live_count,
                             const snap_display *displays,
                             int display_count,
                             snap_restore_plan *out_plan) {
    if (!out_plan) return;
    memset(out_plan, 0, sizeof *out_plan);
    if (!group || group->window_count <= 0) return;

    bool reserved[256];
    memset(reserved, 0, sizeof reserved);
    int capped_live = live_count;
    if (capped_live > 256) capped_live = 256;

    /* Pre-initialize all plan items as unresolved (missing by default). */
    out_plan->count = group->window_count;
    bool resolved[SNAP_MAX_GROUP_WINDOWS];
    memset(resolved, 0, sizeof resolved);
    for (int i = 0; i < group->window_count; i++) {
        out_plan->items[i].entry_index = i;
        out_plan->items[i].kind = SNAP_RESTORE_SKIPPED_MISSING;
    }

    /* Pass 1: unique validated AX identifier match (also detect duplicate saved entries). */
    for (int i = 0; i < group->window_count; i++) {
        const snap_group_entry *e = &group->windows[i];
        if (!e->ax_identifier[0]) continue;

        /* If multiple saved entries claim the same bundle+ax_identifier, treat as ambiguous. */
        int saved_same = 0;
        for (int s = 0; s < group->window_count; s++) {
            if (strcmp(group->windows[s].bundle_id, e->bundle_id) == 0 &&
                strcmp(group->windows[s].ax_identifier, e->ax_identifier) == 0) {
                saved_same++;
            }
        }
        if (saved_same > 1) {
            out_plan->items[i].kind = SNAP_RESTORE_SKIPPED_AMBIGUOUS;
            resolved[i] = true;
            continue;
        }

        int match_idx = -1;
        int match_count = 0;
        for (int j = 0; j < capped_live; j++) {
            const snap_live_window *w = &live[j];
            if (!w->eligible || reserved[j]) continue;
            if (strcmp(w->bundle_id, e->bundle_id) != 0) continue;
            if (!role_compatible(e->role, w->role)) continue;
            if (w->ax_identifier[0] && strcmp(w->ax_identifier, e->ax_identifier) == 0) {
                match_idx = j;
                match_count++;
            }
        }
        if (match_count == 1) {
            bool fb = false;
            const snap_display *disp = resolve_target_display(e, displays, display_count, &fb);
            if (disp) {
                reserved[match_idx] = true;
                resolved[i] = true;
                out_plan->items[i].kind = SNAP_RESTORE_MOVE;
                out_plan->items[i].live_id = live[match_idx].live_id;
                out_plan->items[i].target_display_id = disp->id;
                out_plan->items[i].target_frame = snap_rect_denormalize_clamped(e->norm_frame, disp->visible_frame);
                out_plan->items[i].fallback_to_primary = fb;
            }
        } else if (match_count > 1) {
            out_plan->items[i].kind = SNAP_RESTORE_SKIPPED_AMBIGUOUS;
            resolved[i] = true;
        }
    }

    /* Pass 2: unique exact salted title hash match. */
    for (int i = 0; i < group->window_count; i++) {
        if (resolved[i]) continue;
        const snap_group_entry *e = &group->windows[i];
        if (!e->title_hash[0]) continue;

        int saved_same = 0;
        for (int s = 0; s < group->window_count; s++) {
            if (!resolved[s] &&
                strcmp(group->windows[s].bundle_id, e->bundle_id) == 0 &&
                strcmp(group->windows[s].title_hash, e->title_hash) == 0) {
                saved_same++;
            }
        }
        if (saved_same > 1) {
            out_plan->items[i].kind = SNAP_RESTORE_SKIPPED_AMBIGUOUS;
            resolved[i] = true;
            continue;
        }

        int match_idx = -1;
        int match_count = 0;
        for (int j = 0; j < capped_live; j++) {
            const snap_live_window *w = &live[j];
            if (!w->eligible || reserved[j]) continue;
            if (strcmp(w->bundle_id, e->bundle_id) != 0) continue;
            if (!role_compatible(e->role, w->role)) continue;
            /* Stronger identifier conflict check */
            if (e->ax_identifier[0] && w->ax_identifier[0] &&
                strcmp(e->ax_identifier, w->ax_identifier) != 0) {
                continue;
            }
            if (w->title_hash[0] && strcmp(w->title_hash, e->title_hash) == 0) {
                match_idx = j;
                match_count++;
            }
        }
        if (match_count == 1) {
            bool fb = false;
            const snap_display *disp = resolve_target_display(e, displays, display_count, &fb);
            if (disp) {
                reserved[match_idx] = true;
                resolved[i] = true;
                out_plan->items[i].kind = SNAP_RESTORE_MOVE;
                out_plan->items[i].live_id = live[match_idx].live_id;
                out_plan->items[i].target_display_id = disp->id;
                out_plan->items[i].target_frame = snap_rect_denormalize_clamped(e->norm_frame, disp->visible_frame);
                out_plan->items[i].fallback_to_primary = fb;
            }
        } else if (match_count > 1) {
            out_plan->items[i].kind = SNAP_RESTORE_SKIPPED_AMBIGUOUS;
            resolved[i] = true;
        }
    }

    /* Pass 3: single-window fallback ONLY when saved group and current inventory
     * each contain exactly one eligible window for that app and no stronger identifier conflicts. */
    for (int i = 0; i < group->window_count; i++) {
        if (resolved[i]) continue;
        const snap_group_entry *e = &group->windows[i];

        int saved_for_bundle = 0;
        for (int s = 0; s < group->window_count; s++) {
            if (strcmp(group->windows[s].bundle_id, e->bundle_id) == 0) saved_for_bundle++;
        }

        int live_for_bundle = 0;
        int unreserved_idx = -1;
        int unreserved_count = 0;
        for (int j = 0; j < capped_live; j++) {
            const snap_live_window *w = &live[j];
            if (!w->eligible) continue;
            if (strcmp(w->bundle_id, e->bundle_id) != 0) continue;
            live_for_bundle++;
            if (!reserved[j] && role_compatible(e->role, w->role)) {
                unreserved_idx = j;
                unreserved_count++;
            }
        }

        if (saved_for_bundle == 1 && live_for_bundle == 1 && unreserved_count == 1) {
            const snap_live_window *w = &live[unreserved_idx];
            bool ax_conflict = (e->ax_identifier[0] && w->ax_identifier[0] &&
                                strcmp(e->ax_identifier, w->ax_identifier) != 0);
            if (!ax_conflict) {
                bool fb = false;
                const snap_display *disp = resolve_target_display(e, displays, display_count, &fb);
                if (disp) {
                    reserved[unreserved_idx] = true;
                    resolved[i] = true;
                    out_plan->items[i].kind = SNAP_RESTORE_MOVE;
                    out_plan->items[i].live_id = w->live_id;
                    out_plan->items[i].target_display_id = disp->id;
                    out_plan->items[i].target_frame = snap_rect_denormalize_clamped(e->norm_frame, disp->visible_frame);
                    out_plan->items[i].fallback_to_primary = fb;
                }
            }
        } else if (unreserved_count > 0 && saved_for_bundle > 1) {
            /* There are unreserved windows of the same app, but we cannot safely distinguish them. */
            out_plan->items[i].kind = SNAP_RESTORE_SKIPPED_AMBIGUOUS;
            resolved[i] = true;
        }
    }

    /* Pass 4: auto-launch missing entries that have a launchable app_path and launch_if_missing enabled. */
    for (int i = 0; i < group->window_count; i++) {
        if (resolved[i] || out_plan->items[i].kind != SNAP_RESTORE_SKIPPED_MISSING) continue;
        const snap_group_entry *e = &group->windows[i];
        if (!e->launch_if_missing || !e->app_path[0]) continue;

        bool fb = false;
        const snap_display *disp = resolve_target_display(e, displays, display_count, &fb);
        if (disp) {
            out_plan->items[i].kind = SNAP_RESTORE_LAUNCH;
            out_plan->items[i].target_display_id = disp->id;
            out_plan->items[i].target_frame = snap_rect_denormalize_clamped(e->norm_frame, disp->visible_frame);
            out_plan->items[i].fallback_to_primary = fb;
            resolved[i] = true;
        }
    }

    for (int i = 0; i < out_plan->count; i++) {
        switch (out_plan->items[i].kind) {
            case SNAP_RESTORE_MOVE: out_plan->matched_count++; break;
            case SNAP_RESTORE_LAUNCH: out_plan->launch_count++; break;
            case SNAP_RESTORE_SKIPPED_MISSING: out_plan->skipped_missing++; break;
            case SNAP_RESTORE_SKIPPED_AMBIGUOUS: out_plan->skipped_ambiguous++; break;
        }
    }
}

bool snap_group_remove_entry(snap_group *group, int index) {
    if (!group || index < 0 || index >= group->window_count) return false;
    for (int i = index; i + 1 < group->window_count; i++) {
        group->windows[i] = group->windows[i + 1];
    }
    group->window_count--;
    memset(&group->windows[group->window_count], 0, sizeof group->windows[0]);
    return true;
}
