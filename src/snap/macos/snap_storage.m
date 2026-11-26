#import <Foundation/Foundation.h>
#import <Security/Security.h>
#import <sys/stat.h>

#include "snap_storage.h"
#include "wada_iface.h"
#include "wada_instance.h"
#include "wada_store_sqlite.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct snap_storage {
    dispatch_queue_t queue;
    char data_dir[512];
    char db_path[640];
    wada_instance *lock;
    const wada_store_ops *ops;
    wada_store *store;
};

static void copy_cstr(char *dst, size_t cap, NSString *src) {
    if (!dst || cap == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    const char *utf8 = [src UTF8String];
    snprintf(dst, cap, "%s", utf8 ? utf8 : "");
}

static wada_slice slice_from_str(const char *s) {
    wada_slice sl = {(const uint8_t *)s, s ? strlen(s) : 0};
    return sl;
}

static wada_slice slice_from_data(NSData *d) {
    wada_slice sl = {(const uint8_t *)d.bytes, d.length};
    return sl;
}

static bool generate_salt_hex(char out[65]) {
    uint8_t bytes[32];
    if (SecRandomCopyBytes(kSecRandomDefault, sizeof bytes, bytes) != errSecSuccess) {
        arc4random_buf(bytes, sizeof bytes);
    }
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[i * 2] = hex[(bytes[i] >> 4) & 0xf];
        out[i * 2 + 1] = hex[bytes[i] & 0xf];
    }
    out[64] = '\0';
    return true;
}

bool snap_storage_resolve_dir(char *out, size_t cap, wada_err *err) {
    if (!out || cap == 0) {
        wada_err_set(err, WADA_ERR_INVALID, "resolve_dir: invalid buffer");
        return false;
    }
    const char *env_dir = getenv("WADA_SNAP_DATA_DIR");
    if (env_dir && env_dir[0]) {
        snprintf(out, cap, "%s", env_dir);
        return true;
    }
    @autoreleasepool {
        NSArray<NSURL *> *urls = [[NSFileManager defaultManager]
            URLsForDirectory:NSApplicationSupportDirectory
                   inDomains:NSUserDomainMask];
        NSURL *base = urls.firstObject;
        if (!base) {
            wada_err_set(err, WADA_ERR_IO, "cannot resolve Application Support directory");
            return false;
        }
        NSURL *dir = [base URLByAppendingPathComponent:@"Wada Snap" isDirectory:YES];
        snprintf(out, cap, "%s", dir.path.UTF8String);
        return true;
    }
}

static bool ensure_private_dir(const char *path, wada_err *err) {
    @autoreleasepool {
        NSString *nsPath = [NSString stringWithUTF8String:path];
        NSError *nsErr = nil;
        NSDictionary *attrs = @{NSFilePosixPermissions: @(0700)};
        BOOL ok = [[NSFileManager defaultManager] createDirectoryAtPath:nsPath
                                            withIntermediateDirectories:YES
                                                             attributes:attrs
                                                                  error:&nsErr];
        if (!ok) {
            wada_err_set(err, WADA_ERR_IO, "cannot create data directory: %s",
                         nsErr ? nsErr.localizedDescription.UTF8String : "unknown");
            return false;
        }
        chmod(path, 0700);
        return true;
    }
}

/* ---- JSON encoding/decoding helpers ---- */

static NSDictionary *encode_layout_dict(const snap_layout *l) {
    NSMutableArray *zones = [NSMutableArray arrayWithCapacity:(NSUInteger)l->zone_count];
    for (int i = 0; i < l->zone_count; i++) {
        const snap_zone *z = &l->zones[i];
        [zones addObject:@{
            @"id": [NSString stringWithUTF8String:z->id],
            @"x": @(z->x),
            @"y": @(z->y),
            @"w": @(z->w),
            @"h": @(z->h)
        }];
    }
    return @{
        @"version": @(SNAP_RECORD_VERSION),
        @"id": [NSString stringWithUTF8String:l->id],
        @"name": [NSString stringWithUTF8String:l->name],
        @"zones": zones
    };
}

static wada_status decode_layout_dict(NSDictionary *dict, bool require_version,
                                      snap_layout *out, bool *out_unknown_ver, wada_err *err) {
    if (![dict isKindOfClass:[NSDictionary class]]) {
        return wada_err_set(err, WADA_ERR_INVALID, "layout record is not a JSON object");
    }
    if (require_version) {
        NSNumber *ver = dict[@"version"];
        if (![ver isKindOfClass:[NSNumber class]]) {
            return wada_err_set(err, WADA_ERR_INVALID, "layout missing version");
        }
        if (ver.intValue > SNAP_RECORD_VERSION) {
            if (out_unknown_ver) *out_unknown_ver = true;
            return wada_err_set(err, WADA_ERR_UNSUPPORTED, "layout version %d is newer than supported (%d)",
                                ver.intValue, SNAP_RECORD_VERSION);
        }
        if (ver.intValue < 1) {
            return wada_err_set(err, WADA_ERR_INVALID, "layout version %d invalid", ver.intValue);
        }
    }
    NSString *lid = dict[@"id"];
    NSString *name = dict[@"name"];
    NSArray *zones = dict[@"zones"];
    if (![lid isKindOfClass:[NSString class]] || ![name isKindOfClass:[NSString class]] ||
        ![zones isKindOfClass:[NSArray class]]) {
        return wada_err_set(err, WADA_ERR_INVALID, "layout missing id, name, or zones");
    }
    if (strlen(lid.UTF8String) >= SNAP_MAX_ID_BYTES) {
        return wada_err_set(err, WADA_ERR_INVALID, "layout id exceeds limit");
    }
    if (strlen(name.UTF8String) >= SNAP_MAX_NAME_BYTES) {
        return wada_err_set(err, WADA_ERR_INVALID, "layout name exceeds 128 bytes");
    }
    if ((int)zones.count <= 0 || (int)zones.count > SNAP_MAX_ZONES) {
        return wada_err_set(err, WADA_ERR_INVALID, "layout zone count %lu out of bounds",
                            (unsigned long)zones.count);
    }

    memset(out, 0, sizeof *out);
    copy_cstr(out->id, sizeof out->id, lid);
    copy_cstr(out->name, sizeof out->name, name);
    out->builtin = false;
    out->zone_count = (int)zones.count;

    for (int i = 0; i < out->zone_count; i++) {
        NSDictionary *zd = zones[(NSUInteger)i];
        if (![zd isKindOfClass:[NSDictionary class]]) {
            return wada_err_set(err, WADA_ERR_INVALID, "zone %d is not an object", i);
        }
        NSString *zid = zd[@"id"];
        NSNumber *zx = zd[@"x"], *zy = zd[@"y"], *zw = zd[@"w"], *zh = zd[@"h"];
        if (![zid isKindOfClass:[NSString class]] ||
            ![zx isKindOfClass:[NSNumber class]] || ![zy isKindOfClass:[NSNumber class]] ||
            ![zw isKindOfClass:[NSNumber class]] || ![zh isKindOfClass:[NSNumber class]]) {
            return wada_err_set(err, WADA_ERR_INVALID, "zone %d has invalid fields", i);
        }
        copy_cstr(out->zones[i].id, sizeof out->zones[i].id, zid);
        out->zones[i].x = zx.intValue;
        out->zones[i].y = zy.intValue;
        out->zones[i].w = zw.intValue;
        out->zones[i].h = zh.intValue;
    }
    return snap_layout_validate(out, err);
}

static NSDictionary *encode_tray_dict(const snap_tray_config *cfg) {
    NSMutableArray *stacks = [NSMutableArray arrayWithCapacity:(NSUInteger)cfg->stack_count];
    for (int s = 0; s < cfg->stack_count; s++) {
        NSMutableArray *ids = [NSMutableArray arrayWithCapacity:(NSUInteger)cfg->stacks[s].count];
        for (int k = 0; k < cfg->stacks[s].count; k++) {
            [ids addObject:[NSString stringWithUTF8String:cfg->stacks[s].layout_ids[k]]];
        }
        [stacks addObject:ids];
    }
    return @{
        @"version": @(SNAP_RECORD_VERSION),
        @"stacks": stacks,
        @"visible_stacks": @(cfg->visible_stacks),
        @"vertical_fraction": @(cfg->vertical_fraction),
        @"gap_px": @(cfg->gap_px),
        @"dwell_ms": @(cfg->dwell_ms)
    };
}

static wada_status decode_tray_dict(NSDictionary *dict, bool require_version,
                                    snap_tray_config *out, bool *out_unknown_ver, wada_err *err) {
    if (![dict isKindOfClass:[NSDictionary class]]) {
        return wada_err_set(err, WADA_ERR_INVALID, "tray record is not a JSON object");
    }
    if (require_version) {
        NSNumber *ver = dict[@"version"];
        if (![ver isKindOfClass:[NSNumber class]]) {
            return wada_err_set(err, WADA_ERR_INVALID, "tray missing version");
        }
        if (ver.intValue > SNAP_RECORD_VERSION) {
            if (out_unknown_ver) *out_unknown_ver = true;
            return wada_err_set(err, WADA_ERR_UNSUPPORTED, "tray version %d is newer than supported (%d)",
                                ver.intValue, SNAP_RECORD_VERSION);
        }
        if (ver.intValue < 1) {
            return wada_err_set(err, WADA_ERR_INVALID, "tray version invalid");
        }
    }
    NSArray *stacks = dict[@"stacks"];
    if (![stacks isKindOfClass:[NSArray class]] || stacks.count > SNAP_MAX_STACKS) {
        return wada_err_set(err, WADA_ERR_INVALID, "tray stacks invalid");
    }

    snap_tray_config_init_defaults(out);
    out->stack_count = (int)stacks.count;
    for (int s = 0; s < out->stack_count; s++) {
        NSArray *ids = stacks[(NSUInteger)s];
        if (![ids isKindOfClass:[NSArray class]] || ids.count == 0 || ids.count > SNAP_MAX_STACK_ITEMS) {
            return wada_err_set(err, WADA_ERR_INVALID, "tray stack %d invalid", s);
        }
        out->stacks[s].count = (int)ids.count;
        for (int k = 0; k < out->stacks[s].count; k++) {
            NSString *lid = ids[(NSUInteger)k];
            if (![lid isKindOfClass:[NSString class]] || lid.length == 0) {
                return wada_err_set(err, WADA_ERR_INVALID, "tray stack %d item %d invalid", s, k);
            }
            copy_cstr(out->stacks[s].layout_ids[k], SNAP_MAX_ID_BYTES, lid);
        }
    }

    if ([dict[@"visible_stacks"] isKindOfClass:[NSNumber class]]) {
        out->visible_stacks = [dict[@"visible_stacks"] intValue];
    }
    if ([dict[@"vertical_fraction"] isKindOfClass:[NSNumber class]]) {
        out->vertical_fraction = [dict[@"vertical_fraction"] doubleValue];
    }
    if ([dict[@"gap_px"] isKindOfClass:[NSNumber class]]) {
        out->gap_px = [dict[@"gap_px"] doubleValue];
    }
    if ([dict[@"dwell_ms"] isKindOfClass:[NSNumber class]]) {
        out->dwell_ms = [dict[@"dwell_ms"] intValue];
    }
    return WADA_OK;
}

static NSDictionary *encode_group_dict(const snap_group *g) {
    NSMutableArray *wins = [NSMutableArray arrayWithCapacity:(NSUInteger)g->window_count];
    for (int i = 0; i < g->window_count; i++) {
        const snap_group_entry *e = &g->windows[i];
        [wins addObject:@{
            @"bundle_id": [NSString stringWithUTF8String:e->bundle_id],
            @"role": [NSString stringWithUTF8String:e->role],
            @"ax_identifier": [NSString stringWithUTF8String:e->ax_identifier],
            @"title_hash": [NSString stringWithUTF8String:e->title_hash],
            @"norm_frame": @{
                @"x": @(e->norm_frame.x),
                @"y": @(e->norm_frame.y),
                @"w": @(e->norm_frame.w),
                @"h": @(e->norm_frame.h)
            },
            @"display_descriptor": [NSString stringWithUTF8String:e->display_descriptor],
            @"display_id": @(e->display_id),
            @"app_name": [NSString stringWithUTF8String:e->app_name],
            @"app_path": [NSString stringWithUTF8String:e->app_path],
            @"launch_args": [NSString stringWithUTF8String:e->launch_args],
            @"launch_if_missing": @(e->launch_if_missing)
        }];
    }
    return @{
        @"version": @(SNAP_RECORD_VERSION),
        @"id": [NSString stringWithUTF8String:g->id],
        @"name": [NSString stringWithUTF8String:g->name],
        @"windows": wins
    };
}

static wada_status decode_group_dict(NSDictionary *dict, snap_group *out,
                                     bool *out_unknown_ver, wada_err *err) {
    if (![dict isKindOfClass:[NSDictionary class]]) {
        return wada_err_set(err, WADA_ERR_INVALID, "group record is not an object");
    }
    NSNumber *ver = dict[@"version"];
    if (![ver isKindOfClass:[NSNumber class]]) {
        return wada_err_set(err, WADA_ERR_INVALID, "group missing version");
    }
    if (ver.intValue > SNAP_RECORD_VERSION) {
        if (out_unknown_ver) *out_unknown_ver = true;
        return wada_err_set(err, WADA_ERR_UNSUPPORTED, "group version %d newer than supported", ver.intValue);
    }
    NSString *gid = dict[@"id"];
    NSString *name = dict[@"name"];
    NSArray *wins = dict[@"windows"];
    if (![gid isKindOfClass:[NSString class]] || ![name isKindOfClass:[NSString class]] ||
        ![wins isKindOfClass:[NSArray class]] || wins.count > SNAP_MAX_GROUP_WINDOWS) {
        return wada_err_set(err, WADA_ERR_INVALID, "group fields invalid");
    }

    memset(out, 0, sizeof *out);
    copy_cstr(out->id, sizeof out->id, gid);
    copy_cstr(out->name, sizeof out->name, name);
    out->window_count = (int)wins.count;
    for (int i = 0; i < out->window_count; i++) {
        NSDictionary *wd = wins[(NSUInteger)i];
        if (![wd isKindOfClass:[NSDictionary class]]) continue;
        snap_group_entry *e = &out->windows[i];
        e->launch_if_missing = true;
        if ([wd[@"bundle_id"] isKindOfClass:[NSString class]]) copy_cstr(e->bundle_id, sizeof e->bundle_id, wd[@"bundle_id"]);
        if ([wd[@"role"] isKindOfClass:[NSString class]]) copy_cstr(e->role, sizeof e->role, wd[@"role"]);
        if ([wd[@"ax_identifier"] isKindOfClass:[NSString class]]) copy_cstr(e->ax_identifier, sizeof e->ax_identifier, wd[@"ax_identifier"]);
        if ([wd[@"title_hash"] isKindOfClass:[NSString class]]) copy_cstr(e->title_hash, sizeof e->title_hash, wd[@"title_hash"]);
        if ([wd[@"display_descriptor"] isKindOfClass:[NSString class]]) copy_cstr(e->display_descriptor, sizeof e->display_descriptor, wd[@"display_descriptor"]);
        if ([wd[@"display_id"] isKindOfClass:[NSNumber class]]) e->display_id = [wd[@"display_id"] unsignedIntValue];
        if ([wd[@"app_name"] isKindOfClass:[NSString class]]) copy_cstr(e->app_name, sizeof e->app_name, wd[@"app_name"]);
        if ([wd[@"app_path"] isKindOfClass:[NSString class]]) copy_cstr(e->app_path, sizeof e->app_path, wd[@"app_path"]);
        if ([wd[@"launch_args"] isKindOfClass:[NSString class]]) copy_cstr(e->launch_args, sizeof e->launch_args, wd[@"launch_args"]);
        if ([wd[@"launch_if_missing"] isKindOfClass:[NSNumber class]]) e->launch_if_missing = [wd[@"launch_if_missing"] boolValue];
        NSDictionary *nf = wd[@"norm_frame"];
        if ([nf isKindOfClass:[NSDictionary class]]) {
            e->norm_frame.x = [nf[@"x"] doubleValue];
            e->norm_frame.y = [nf[@"y"] doubleValue];
            e->norm_frame.w = [nf[@"w"] doubleValue];
            e->norm_frame.h = [nf[@"h"] doubleValue];
        }
    }
    return WADA_OK;
}

static NSData *json_bytes(id obj, bool pretty, wada_err *err) {
    NSError *nsErr = nil;
    NSJSONWritingOptions opts = pretty ? (NSJSONWritingPrettyPrinted | NSJSONWritingSortedKeys) : 0;
    NSData *data = [NSJSONSerialization dataWithJSONObject:obj options:opts error:&nsErr];
    if (!data) {
        wada_err_set(err, WADA_ERR_INVALID, "JSON encode failed: %s",
                     nsErr ? nsErr.localizedDescription.UTF8String : "unknown");
    }
    return data;
}

static id parse_json_slice(wada_slice sl, wada_err *err) {
    if (!sl.p || sl.n == 0) {
        wada_err_set(err, WADA_ERR_INVALID, "empty JSON payload");
        return nil;
    }
    NSData *d = [NSData dataWithBytesNoCopy:(void *)sl.p length:sl.n freeWhenDone:NO];
    NSError *nsErr = nil;
    id obj = [NSJSONSerialization JSONObjectWithData:d options:0 error:&nsErr];
    if (!obj) {
        wada_err_set(err, WADA_ERR_INVALID, "JSON parse failed: %s",
                     nsErr ? nsErr.localizedDescription.UTF8String : "unknown");
    }
    return obj;
}

/* ---- Open / Close ---- */

snap_storage *snap_storage_open(const char *data_dir_override, wada_err *err) {
    char dir[512];
    if (data_dir_override && data_dir_override[0]) {
        snprintf(dir, sizeof dir, "%s", data_dir_override);
    } else if (!snap_storage_resolve_dir(dir, sizeof dir, err)) {
        return NULL;
    }

    if (!ensure_private_dir(dir, err)) return NULL;

    wada_instance *lock = wada_instance_acquire(dir, err);
    if (!lock) return NULL;

    const wada_store_ops *ops = wada_store_sqlite();
    if (!wada_ops_ok(&ops->hdr, WADA_STORE_OPS_SIZE, WADA_STORE_ABI)) {
        wada_instance_release(lock);
        wada_err_set(err, WADA_ERR_ABI, "store provider ABI mismatch");
        return NULL;
    }

    char db_path[640];
    snprintf(db_path, sizeof db_path, "%s/wada.db", dir);

    wada_store *store = NULL;
    if (ops->open(db_path, &store, err) != WADA_OK) {
        wada_instance_release(lock);
        return NULL;
    }

    snap_storage *st = (snap_storage *)calloc(1, sizeof *st);
    if (!st) {
        ops->close(store);
        wada_instance_release(lock);
        wada_err_set(err, WADA_ERR_NOMEM, "snap_storage_open");
        return NULL;
    }
    st->queue = dispatch_queue_create("dev.wadalabs.wada-snap.storage", DISPATCH_QUEUE_SERIAL);
    snprintf(st->data_dir, sizeof st->data_dir, "%s", dir);
    snprintf(st->db_path, sizeof st->db_path, "%s", db_path);
    st->lock = lock;
    st->ops = ops;
    st->store = store;
    return st;
}

void snap_storage_close(snap_storage *st) {
    if (!st) return;
    dispatch_sync(st->queue, ^{
        if (st->store) {
            st->ops->close(st->store);
            st->store = NULL;
        }
    });
    if (st->lock) {
        wada_instance_release(st->lock);
        st->lock = NULL;
    }
    st->queue = nil;
    free(st);
}

/* ---- Load Snapshot ---- */

static bool read_setting_str_in_txn(const wada_store_ops *ops, wada_txn *txn,
                                    const char *key, char *out, size_t cap) {
    if (out && cap) out[0] = '\0';
    wada_slice val = {0};
    if (ops->get(txn, slice_from_str(key), &val, NULL) != WADA_OK) return false;
    size_t n = val.n < cap - 1 ? val.n : cap - 1;
    memcpy(out, val.p, n);
    out[n] = '\0';
    return true;
}

static int read_setting_int_in_txn(const wada_store_ops *ops, wada_txn *txn,
                                   const char *key, int fallback) {
    char buf[32];
    if (!read_setting_str_in_txn(ops, txn, key, buf, sizeof buf) || !buf[0]) {
        return fallback;
    }
    return atoi(buf);
}

wada_status snap_storage_load_snapshot(snap_storage *st, snap_storage_snapshot *out, wada_err *err) {
    if (!st || !out) return wada_err_set(err, WADA_ERR_INVALID, "load_snapshot args");

    __block wada_status result = WADA_OK;
    __block wada_err local_err;
    wada_err_clear(&local_err);

    dispatch_sync(st->queue, ^{
        @autoreleasepool {
            memset(out, 0, sizeof *out);
            snap_layout_set_init_defaults(&out->layouts);
            snap_tray_config_init_defaults(&out->tray);

            out->schema_version = st->ops->schema_version(st->store);
            const char *bk = st->ops->last_backup(st->store);
            if (bk) snprintf(out->last_backup, sizeof out->last_backup, "%s", bk);

            wada_txn *txn = NULL;
            result = st->ops->begin(st->store, WADA_STORE_READ, &txn, &local_err);
            if (result != WADA_OK) return;

            /* 0. Prefs & group salt in the same read transaction */
            out->prefs.paused = read_setting_int_in_txn(st->ops, txn, "settings/snap/paused", 0) != 0;
            out->prefs.hotkeys_enabled = read_setting_int_in_txn(st->ops, txn, "settings/snap/hotkeys", 1) != 0;
            out->prefs.onboarded = read_setting_int_in_txn(st->ops, txn, "settings/snap/onboarded", 0) != 0;
            char theme_buf[32] = {0};
            if (read_setting_str_in_txn(st->ops, txn, "settings/snap/theme", theme_buf, sizeof theme_buf)) {
                out->prefs.light_theme = (strcmp(theme_buf, "light") == 0);
            }
            if (!read_setting_str_in_txn(st->ops, txn, "settings/snap/lang", out->prefs.lang, sizeof out->prefs.lang) ||
                !out->prefs.lang[0]) {
                snprintf(out->prefs.lang, sizeof out->prefs.lang, "en");
            }

            bool has_salt = false;
            wada_slice salt_val = {0};
            if (st->ops->get(txn, slice_from_str("snap/local/group-salt"), &salt_val, NULL) == WADA_OK &&
                salt_val.n == 64) {
                memcpy(out->group_salt, salt_val.p, 64);
                out->group_salt[64] = '\0';
                has_salt = true;
            }

            /* 1. Custom layouts under snap/layout/ */
            wada_iter *it = NULL;
            if (st->ops->list(txn, slice_from_str("snap/layout/"), &it, &local_err) == WADA_OK) {
                wada_slice k = {0}, v = {0};
                while (st->ops->next(it, &k, &v, &local_err) == WADA_OK) {
                    wada_err rec_err;
                    wada_err_clear(&rec_err);
                    id obj = parse_json_slice(v, &rec_err);
                    bool unknown_ver = false;
                    snap_layout lay;
                    wada_status dst = decode_layout_dict(obj, true, &lay, &unknown_ver, &rec_err);
                    if (unknown_ver) {
                        out->incompatible_version = true;
                        snprintf(out->diagnostic, sizeof out->diagnostic, "%s", wada_err_msg(&rec_err));
                    } else if (dst == WADA_OK) {
                        snap_layout_set_upsert(&out->layouts, &lay, NULL);
                    }
                }
                st->ops->iter_close(it);
            }

            /* 2. Tray config at snap/tray/config */
            wada_slice tray_val = {0};
            if (st->ops->get(txn, slice_from_str("snap/tray/config"), &tray_val, NULL) == WADA_OK) {
                wada_err rec_err;
                wada_err_clear(&rec_err);
                id obj = parse_json_slice(tray_val, &rec_err);
                bool unknown_ver = false;
                snap_tray_config loaded_tray;
                wada_status dst = decode_tray_dict(obj, true, &loaded_tray, &unknown_ver, &rec_err);
                if (unknown_ver) {
                    out->incompatible_version = true;
                    snprintf(out->diagnostic, sizeof out->diagnostic, "%s", wada_err_msg(&rec_err));
                } else if (dst == WADA_OK) {
                    /* Strip any stale references cleanly in memory without mutating DB */
                    if (snap_tray_config_validate(&loaded_tray, &out->layouts, NULL) == WADA_OK) {
                        out->tray = loaded_tray;
                    } else {
                        /* Prune dangling layout IDs from stacks */
                        int out_s = 0;
                        for (int s = 0; s < loaded_tray.stack_count; s++) {
                            int out_k = 0;
                            for (int k = 0; k < loaded_tray.stacks[s].count; k++) {
                                if (snap_layout_find(&out->layouts, loaded_tray.stacks[s].layout_ids[k]) >= 0) {
                                    if (out_k != k) {
                                        snprintf(loaded_tray.stacks[s].layout_ids[out_k], SNAP_MAX_ID_BYTES,
                                                 "%s", loaded_tray.stacks[s].layout_ids[k]);
                                    }
                                    out_k++;
                                }
                            }
                            loaded_tray.stacks[s].count = out_k;
                            if (out_k > 0) {
                                if (out_s != s) loaded_tray.stacks[out_s] = loaded_tray.stacks[s];
                                out_s++;
                            }
                        }
                        loaded_tray.stack_count = out_s;
                        if (loaded_tray.stack_count > 0 &&
                            snap_tray_config_validate(&loaded_tray, &out->layouts, NULL) == WADA_OK) {
                            out->tray = loaded_tray;
                        }
                    }
                }
            }

            /* 3. Window groups under snap/group/ */
            wada_iter *git = NULL;
            if (st->ops->list(txn, slice_from_str("snap/group/"), &git, &local_err) == WADA_OK) {
                wada_slice k = {0}, v = {0};
                while (st->ops->next(git, &k, &v, &local_err) == WADA_OK) {
                    if (out->groups.count >= SNAP_MAX_GROUPS) break;
                    wada_err rec_err;
                    wada_err_clear(&rec_err);
                    id obj = parse_json_slice(v, &rec_err);
                    bool unknown_ver = false;
                    snap_group grp;
                    wada_status dst = decode_group_dict(obj, &grp, &unknown_ver, &rec_err);
                    if (unknown_ver) {
                        out->incompatible_version = true;
                        snprintf(out->diagnostic, sizeof out->diagnostic, "%s", wada_err_msg(&rec_err));
                    } else if (dst == WADA_OK) {
                        out->groups.items[out->groups.count++] = grp;
                    }
                }
                st->ops->iter_close(git);
            }

            st->ops->rollback(txn);

            if (!has_salt) {
                generate_salt_hex(out->group_salt);
                wada_txn *wtxn = NULL;
                wada_status wrc = st->ops->begin(st->store, WADA_STORE_WRITE, &wtxn, &local_err);
                if (wrc != WADA_OK) {
                    result = WADA_ERR_IO;
                    return;
                }
                wrc = st->ops->put(wtxn, slice_from_str("snap/local/group-salt"),
                                   slice_from_str(out->group_salt), &local_err);
                if (wrc != WADA_OK) {
                    st->ops->rollback(wtxn);
                    result = WADA_ERR_IO;
                    return;
                }
                if (st->ops->commit(wtxn, &local_err) != WADA_OK) {
                    result = WADA_ERR_IO;
                    return;
                }
            }

            if (out->incompatible_version) {
                out->prefs.paused = true;
            }
        }
    });

    if (result != WADA_OK && err) *err = local_err;
    return result;
}

/* ---- Mutations ---- */

wada_status snap_storage_save_prefs(snap_storage *st, const snap_prefs *prefs, wada_err *err) {
    if (!st || !prefs) return wada_err_set(err, WADA_ERR_INVALID, "save_prefs args");
    __block wada_status rc = WADA_OK;
    __block wada_err local_err;
    wada_err_clear(&local_err);

    dispatch_sync(st->queue, ^{
        wada_txn *txn = NULL;
        rc = st->ops->begin(st->store, WADA_STORE_WRITE, &txn, &local_err);
        if (rc != WADA_OK) return;

        const char *paused_s = prefs->paused ? "1" : "0";
        const char *hotkeys_s = prefs->hotkeys_enabled ? "1" : "0";
        const char *onboarded_s = prefs->onboarded ? "1" : "0";
        const char *theme_s = prefs->light_theme ? "light" : "dark";
        const char *lang_s = prefs->lang[0] ? prefs->lang : "en";

        rc = st->ops->put(txn, slice_from_str("settings/snap/paused"), slice_from_str(paused_s), &local_err);
        if (rc == WADA_OK) {
            rc = st->ops->put(txn, slice_from_str("settings/snap/hotkeys"), slice_from_str(hotkeys_s), &local_err);
        }
        if (rc == WADA_OK) {
            rc = st->ops->put(txn, slice_from_str("settings/snap/onboarded"), slice_from_str(onboarded_s), &local_err);
        }
        if (rc == WADA_OK) {
            rc = st->ops->put(txn, slice_from_str("settings/snap/theme"), slice_from_str(theme_s), &local_err);
        }
        if (rc == WADA_OK) {
            rc = st->ops->put(txn, slice_from_str("settings/snap/lang"), slice_from_str(lang_s), &local_err);
        }

        if (rc == WADA_OK) {
            rc = st->ops->commit(txn, &local_err);
        } else {
            st->ops->rollback(txn);
        }
    });
    if (rc != WADA_OK && err) *err = local_err;
    return rc;
}

wada_status snap_storage_save_layout(snap_storage *st, const snap_layout *layout, wada_err *err) {
    return snap_storage_save_layout_and_tray(st, layout, NULL, err);
}

wada_status snap_storage_save_layout_and_tray(snap_storage *st, const snap_layout *layout,
                                              const snap_tray_config *updated_tray, wada_err *err) {
    if (!st || !layout) return wada_err_set(err, WADA_ERR_INVALID, "save_layout args");
    if (layout->builtin) return wada_err_set(err, WADA_ERR_INVALID, "built-in layouts are not persisted");
    wada_status vst = snap_layout_validate(layout, err);
    if (vst != WADA_OK) return vst;

    __block wada_status rc = WADA_OK;
    __block wada_err local_err;
    wada_err_clear(&local_err);

    dispatch_sync(st->queue, ^{
        @autoreleasepool {
            NSData *data = json_bytes(encode_layout_dict(layout), false, &local_err);
            if (!data) { rc = WADA_ERR_INVALID; return; }
            NSData *tray_data = nil;
            if (updated_tray) {
                tray_data = json_bytes(encode_tray_dict(updated_tray), false, &local_err);
                if (!tray_data) { rc = WADA_ERR_INVALID; return; }
            }
            char key[128];
            snprintf(key, sizeof key, "snap/layout/%s", layout->id);

            wada_txn *txn = NULL;
            rc = st->ops->begin(st->store, WADA_STORE_WRITE, &txn, &local_err);
            if (rc != WADA_OK) return;
            rc = st->ops->put(txn, slice_from_str(key), slice_from_data(data), &local_err);
            if (rc == WADA_OK && tray_data) {
                rc = st->ops->put(txn, slice_from_str("snap/tray/config"), slice_from_data(tray_data), &local_err);
            }
            if (rc != WADA_OK) {
                st->ops->rollback(txn);
                return;
            }
            rc = st->ops->commit(txn, &local_err);
        }
    });
    if (rc != WADA_OK && err) *err = local_err;
    return rc;
}

wada_status snap_storage_delete_layout(snap_storage *st, const char *layout_id,
                                       const snap_tray_config *updated_tray, wada_err *err) {
    if (!st || !layout_id || !layout_id[0]) {
        return wada_err_set(err, WADA_ERR_INVALID, "delete_layout args");
    }
    if (strcmp(layout_id, SNAP_BUILTIN_FILL_ID) == 0 || strcmp(layout_id, SNAP_BUILTIN_SPLIT_ID) == 0) {
        return wada_err_set(err, WADA_ERR_INVALID, "cannot delete built-in layout");
    }

    __block wada_status rc = WADA_OK;
    __block wada_err local_err;
    wada_err_clear(&local_err);

    dispatch_sync(st->queue, ^{
        @autoreleasepool {
            NSData *tray_data = nil;
            if (updated_tray) {
                tray_data = json_bytes(encode_tray_dict(updated_tray), false, &local_err);
                if (!tray_data) { rc = WADA_ERR_INVALID; return; }
            }
            char key[128];
            snprintf(key, sizeof key, "snap/layout/%s", layout_id);

            wada_txn *txn = NULL;
            rc = st->ops->begin(st->store, WADA_STORE_WRITE, &txn, &local_err);
            if (rc != WADA_OK) return;
            rc = st->ops->del(txn, slice_from_str(key), &local_err);
            if (rc == WADA_OK && tray_data) {
                rc = st->ops->put(txn, slice_from_str("snap/tray/config"), slice_from_data(tray_data), &local_err);
            }
            if (rc != WADA_OK) {
                st->ops->rollback(txn);
                return;
            }
            rc = st->ops->commit(txn, &local_err);
        }
    });
    if (rc != WADA_OK && err) *err = local_err;
    return rc;
}

wada_status snap_storage_save_tray(snap_storage *st, const snap_tray_config *tray, wada_err *err) {
    if (!st || !tray) return wada_err_set(err, WADA_ERR_INVALID, "save_tray args");
    __block wada_status rc = WADA_OK;
    __block wada_err local_err;
    wada_err_clear(&local_err);

    dispatch_sync(st->queue, ^{
        @autoreleasepool {
            NSData *data = json_bytes(encode_tray_dict(tray), false, &local_err);
            if (!data) { rc = WADA_ERR_INVALID; return; }
            wada_txn *txn = NULL;
            rc = st->ops->begin(st->store, WADA_STORE_WRITE, &txn, &local_err);
            if (rc != WADA_OK) return;
            rc = st->ops->put(txn, slice_from_str("snap/tray/config"), slice_from_data(data), &local_err);
            if (rc != WADA_OK) {
                st->ops->rollback(txn);
                return;
            }
            rc = st->ops->commit(txn, &local_err);
        }
    });
    if (rc != WADA_OK && err) *err = local_err;
    return rc;
}

wada_status snap_storage_save_group(snap_storage *st, const snap_group *group, wada_err *err) {
    if (!st || !group || !group->id[0] || !group->name[0]) {
        return wada_err_set(err, WADA_ERR_INVALID, "save_group args");
    }
    __block wada_status rc = WADA_OK;
    __block wada_err local_err;
    wada_err_clear(&local_err);

    dispatch_sync(st->queue, ^{
        @autoreleasepool {
            NSData *data = json_bytes(encode_group_dict(group), false, &local_err);
            if (!data) { rc = WADA_ERR_INVALID; return; }
            char key[128];
            snprintf(key, sizeof key, "snap/group/%s", group->id);
            wada_txn *txn = NULL;
            rc = st->ops->begin(st->store, WADA_STORE_WRITE, &txn, &local_err);
            if (rc != WADA_OK) return;
            rc = st->ops->put(txn, slice_from_str(key), slice_from_data(data), &local_err);
            if (rc != WADA_OK) {
                st->ops->rollback(txn);
                return;
            }
            rc = st->ops->commit(txn, &local_err);
        }
    });
    if (rc != WADA_OK && err) *err = local_err;
    return rc;
}

wada_status snap_storage_delete_group(snap_storage *st, const char *group_id, wada_err *err) {
    if (!st || !group_id || !group_id[0]) return wada_err_set(err, WADA_ERR_INVALID, "delete_group args");
    __block wada_status rc = WADA_OK;
    __block wada_err local_err;
    wada_err_clear(&local_err);

    dispatch_sync(st->queue, ^{
        char key[128];
        snprintf(key, sizeof key, "snap/group/%s", group_id);
        wada_txn *txn = NULL;
        rc = st->ops->begin(st->store, WADA_STORE_WRITE, &txn, &local_err);
        if (rc != WADA_OK) return;
        rc = st->ops->del(txn, slice_from_str(key), &local_err);
        if (rc != WADA_OK) {
            st->ops->rollback(txn);
            return;
        }
        rc = st->ops->commit(txn, &local_err);
    });
    if (rc != WADA_OK && err) *err = local_err;
    return rc;
}

/* ---- Bounded JSON Config Import / Export ---- */

static wada_status parse_interchange_file(const char *path,
                                          snap_layout_set *out_layouts,
                                          snap_tray_config *out_tray,
                                          int *out_custom_count,
                                          wada_err *err) {
    if (!path || !path[0]) return wada_err_set(err, WADA_ERR_INVALID, "empty path");
    @autoreleasepool {
        NSString *nsPath = [NSString stringWithUTF8String:path];
        NSError *nsErr = nil;
        NSDictionary *attrs = [[NSFileManager defaultManager] attributesOfItemAtPath:nsPath error:&nsErr];
        if (!attrs) {
            return wada_err_set(err, WADA_ERR_IO, "cannot stat config file: %s",
                                nsErr ? nsErr.localizedDescription.UTF8String : "not found");
        }
        unsigned long long fileSize = [attrs fileSize];
        if (fileSize == 0 || fileSize > SNAP_CONFIG_MAX_BYTES) {
            return wada_err_set(err, WADA_ERR_INVALID, "config file size (%llu bytes) out of bounds (max %u)",
                                fileSize, SNAP_CONFIG_MAX_BYTES);
        }

        NSData *data = [NSData dataWithContentsOfFile:nsPath options:0 error:&nsErr];
        if (!data) {
            return wada_err_set(err, WADA_ERR_IO, "cannot read config file");
        }
        id root = [NSJSONSerialization JSONObjectWithData:data options:0 error:&nsErr];
        if (![root isKindOfClass:[NSDictionary class]]) {
            return wada_err_set(err, WADA_ERR_INVALID, "config root must be a JSON object");
        }

        NSString *fmt = root[@"format"];
        NSNumber *ver = root[@"version"];
        if (![fmt isKindOfClass:[NSString class]] || ![fmt isEqualToString:@SNAP_CONFIG_FORMAT_ID]) {
            return wada_err_set(err, WADA_ERR_INVALID, "unrecognized config format identifier");
        }
        if (![ver isKindOfClass:[NSNumber class]] || ver.intValue != SNAP_CONFIG_FORMAT_VERSION) {
            return wada_err_set(err, WADA_ERR_UNSUPPORTED, "unsupported config version %d (expected %d)",
                                [ver isKindOfClass:[NSNumber class]] ? ver.intValue : -1,
                                SNAP_CONFIG_FORMAT_VERSION);
        }

        NSArray *layoutsArr = root[@"layouts"];
        NSDictionary *trayDict = root[@"tray"];
        if (![layoutsArr isKindOfClass:[NSArray class]] || ![trayDict isKindOfClass:[NSDictionary class]]) {
            return wada_err_set(err, WADA_ERR_INVALID, "config missing layouts array or tray object");
        }
        if ((int)layoutsArr.count > SNAP_MAX_LAYOUTS - 2) {
            return wada_err_set(err, WADA_ERR_INVALID, "too many custom layouts (%lu)",
                                (unsigned long)layoutsArr.count);
        }

        snap_layout_set_init_defaults(out_layouts);
        for (NSUInteger i = 0; i < layoutsArr.count; i++) {
            snap_layout lay;
            wada_status st = decode_layout_dict(layoutsArr[i], false, &lay, NULL, err);
            if (st != WADA_OK) return st;
            if (snap_layout_find(out_layouts, lay.id) >= 0) {
                return wada_err_set(err, WADA_ERR_EXISTS, "duplicate or built-in layout id: %s", lay.id);
            }
            st = snap_layout_set_upsert(out_layouts, &lay, err);
            if (st != WADA_OK) return st;
        }

        wada_status tst = decode_tray_dict(trayDict, false, out_tray, NULL, err);
        if (tst != WADA_OK) return tst;
        tst = snap_tray_config_validate(out_tray, out_layouts, err);
        if (tst != WADA_OK) return tst;

        if (out_custom_count) *out_custom_count = (int)layoutsArr.count;
        return WADA_OK;
    }
}

wada_status snap_storage_preview_import(const char *path, snap_import_preview *out, wada_err *err) {
    if (!out) return wada_err_set(err, WADA_ERR_INVALID, "preview_import args");
    memset(out, 0, sizeof *out);
    snap_layout_set layouts;
    snap_tray_config tray;
    int custom_count = 0;
    wada_status rc = parse_interchange_file(path, &layouts, &tray, &custom_count, err);
    if (rc != WADA_OK) return rc;
    out->custom_layout_count = custom_count;
    out->stack_count = tray.stack_count;
    snprintf(out->summary, sizeof out->summary, "%d custom layouts, %d tray stacks",
             custom_count, tray.stack_count);
    return WADA_OK;
}

wada_status snap_storage_export_config(snap_storage *st, const char *path, wada_err *err) {
    if (!st || !path || !path[0]) return wada_err_set(err, WADA_ERR_INVALID, "export_config args");
    snap_storage_snapshot snap;
    wada_status rc = snap_storage_load_snapshot(st, &snap, err);
    if (rc != WADA_OK) return rc;

    @autoreleasepool {
        NSMutableArray *custom = [NSMutableArray array];
        for (int i = 0; i < snap.layouts.count; i++) {
            if (!snap.layouts.items[i].builtin) {
                [custom addObject:encode_layout_dict(&snap.layouts.items[i])];
            }
        }
        NSDictionary *doc = @{
            @"format": @SNAP_CONFIG_FORMAT_ID,
            @"version": @(SNAP_CONFIG_FORMAT_VERSION),
            @"layouts": custom,
            @"tray": encode_tray_dict(&snap.tray)
        };
        NSData *data = json_bytes(doc, true, err);
        if (!data) return WADA_ERR_INVALID;
        NSError *nsErr = nil;
        NSString *nsPath = [NSString stringWithUTF8String:path];
        if (![data writeToFile:nsPath options:NSDataWritingAtomic error:&nsErr]) {
            return wada_err_set(err, WADA_ERR_IO, "export write failed: %s",
                                nsErr ? nsErr.localizedDescription.UTF8String : "unknown");
        }
        return WADA_OK;
    }
}

wada_status snap_storage_import_config(snap_storage *st, const char *path, wada_err *err) {
    if (!st || !path || !path[0]) return wada_err_set(err, WADA_ERR_INVALID, "import_config args");

    snap_layout_set new_layouts;
    snap_tray_config new_tray;
    int custom_count = 0;
    wada_status vrc = parse_interchange_file(path, &new_layouts, &new_tray, &custom_count, err);
    if (vrc != WADA_OK) return vrc;

    __block wada_status rc = WADA_OK;
    __block wada_err local_err;
    wada_err_clear(&local_err);

    dispatch_sync(st->queue, ^{
        @autoreleasepool {
            wada_txn *txn = NULL;
            rc = st->ops->begin(st->store, WADA_STORE_WRITE, &txn, &local_err);
            if (rc != WADA_OK) return;

            /* Collect existing custom layout keys to delete inside this transaction. */
            NSMutableArray<NSString *> *oldKeys = [NSMutableArray array];
            wada_iter *it = NULL;
            if (st->ops->list(txn, slice_from_str("snap/layout/"), &it, &local_err) == WADA_OK) {
                wada_slice k = {0}, v = {0};
                while (st->ops->next(it, &k, &v, &local_err) == WADA_OK) {
                    NSString *ks = [[NSString alloc] initWithBytes:k.p length:k.n encoding:NSUTF8StringEncoding];
                    if (ks) [oldKeys addObject:ks];
                }
                st->ops->iter_close(it);
            }

            for (NSString *oldKey in oldKeys) {
                rc = st->ops->del(txn, slice_from_str(oldKey.UTF8String), &local_err);
                if (rc != WADA_OK) {
                    st->ops->rollback(txn);
                    return;
                }
            }

            /* Insert validated custom layouts. */
            for (int i = 0; i < new_layouts.count; i++) {
                if (new_layouts.items[i].builtin) continue;
                NSData *ldata = json_bytes(encode_layout_dict(&new_layouts.items[i]), false, &local_err);
                if (!ldata) {
                    st->ops->rollback(txn);
                    rc = WADA_ERR_INVALID;
                    return;
                }
                char key[128];
                snprintf(key, sizeof key, "snap/layout/%s", new_layouts.items[i].id);
                rc = st->ops->put(txn, slice_from_str(key), slice_from_data(ldata), &local_err);
                if (rc != WADA_OK) {
                    st->ops->rollback(txn);
                    return;
                }
            }

            /* Write tray config. */
            NSData *tdata = json_bytes(encode_tray_dict(&new_tray), false, &local_err);
            if (!tdata) {
                st->ops->rollback(txn);
                rc = WADA_ERR_INVALID;
                return;
            }
            rc = st->ops->put(txn, slice_from_str("snap/tray/config"), slice_from_data(tdata), &local_err);
            if (rc != WADA_OK) {
                st->ops->rollback(txn);
                return;
            }

            rc = st->ops->commit(txn, &local_err);
        }
    });

    if (rc != WADA_OK && err) *err = local_err;
    return rc;
}

wada_status snap_storage_doctor_probe(uint32_t *out_schema_version, wada_err *err) {
    const wada_store_ops *ops = wada_store_sqlite();
    if (!wada_ops_ok(&ops->hdr, WADA_STORE_OPS_SIZE, WADA_STORE_ABI)) {
        return wada_err_set(err, WADA_ERR_ABI, "SQLite store ABI mismatch");
    }
    wada_store *tmp = NULL;
    wada_status rc = ops->open(":memory:", &tmp, err);
    if (rc != WADA_OK) return rc;
    if (out_schema_version) *out_schema_version = ops->schema_version(tmp);

    wada_txn *txn = NULL;
    rc = ops->begin(tmp, WADA_STORE_WRITE, &txn, err);
    if (rc == WADA_OK) {
        rc = ops->put(txn, slice_from_str("probe/k"), slice_from_str("ok"), err);
        if (rc == WADA_OK) rc = ops->commit(txn, err);
        else ops->rollback(txn);
    }
    ops->close(tmp);
    return rc;
}
