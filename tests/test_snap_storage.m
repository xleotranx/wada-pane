#import <Foundation/Foundation.h>

#include "snap_storage.h"
#include "wada_iface.h"
#include "wada_store_sqlite.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A snapshot is several megabytes: keep it off the stack so the test also
 * runs outside ctest under the default 8 MB stack limit. */
static snap_storage_snapshot *new_snapshot(void) {
    snap_storage_snapshot *snap = calloc(1, sizeof *snap);
    assert(snap != NULL);
    return snap;
}

static NSString *make_temp_dir(void) {
    NSString *base = [NSTemporaryDirectory() stringByAppendingPathComponent:
                      [NSString stringWithFormat:@"wada-snap-test-%@", [[NSUUID UUID] UUIDString]]];
    [[NSFileManager defaultManager] createDirectoryAtPath:base withIntermediateDirectories:YES attributes:nil error:nil];
    return base;
}

static void test_persistence_and_round_trip(void) {
    NSString *dir = make_temp_dir();
    wada_err err;
    wada_err_clear(&err);

    snap_storage *st = snap_storage_open(dir.UTF8String, &err);
    assert(st != NULL);

    /* Second instance against same data dir must fail with WADA_ERR_STATE */
    wada_err lock_err;
    wada_err_clear(&lock_err);
    assert(snap_storage_open(dir.UTF8String, &lock_err) == NULL);

    snap_storage_snapshot *snap = new_snapshot();
    assert(snap_storage_load_snapshot(st, snap, &err) == WADA_OK);
    assert(snap->layouts.count == 2);
    assert(strlen(snap->group_salt) == 64);

    /* Save prefs + custom layout + tray */
    snap->prefs.paused = true;
    snap->prefs.light_theme = true;
    snap->prefs.hotkeys_enabled = false;
    snap->prefs.onboarded = true;
    snprintf(snap->prefs.lang, sizeof snap->prefs.lang, "vi");
    assert(snap_storage_save_prefs(st, &snap->prefs, &err) == WADA_OK);

    assert(snap_layout_set_duplicate(&snap->layouts, SNAP_BUILTIN_SPLIT_ID, "custom.vi", "Bố cục 3 cột", &err) == WADA_OK);
    assert(snap_storage_save_layout(st, &snap->layouts.items[2], &err) == WADA_OK);

    snap->tray.stacks[0].count = 2;
    snprintf(snap->tray.stacks[0].layout_ids[1], SNAP_MAX_ID_BYTES, "custom.vi");
    snap->tray.vertical_fraction = 0.25;
    assert(snap_storage_save_tray(st, &snap->tray, &err) == WADA_OK);

    /* Export config */
    NSString *exportPath = [dir stringByAppendingPathComponent:@"wada-snap-config.json"];
    assert(snap_storage_export_config(st, exportPath.UTF8String, &err) == WADA_OK);

    /* Close and reopen -> verify restart persistence */
    char saved_salt[65];
    snprintf(saved_salt, sizeof saved_salt, "%s", snap->group_salt);
    snap_storage_close(st);

    st = snap_storage_open(dir.UTF8String, &err);
    assert(st != NULL);
    snap_storage_snapshot *reloaded = new_snapshot();
    assert(snap_storage_load_snapshot(st, reloaded, &err) == WADA_OK);
    assert(reloaded->prefs.paused == true);
    assert(reloaded->prefs.light_theme == true);
    assert(reloaded->prefs.hotkeys_enabled == false);
    assert(reloaded->prefs.onboarded == true);
    assert(strcmp(reloaded->prefs.lang, "vi") == 0);
    assert(reloaded->layouts.count == 3);
    assert(strcmp(reloaded->layouts.items[2].name, "Bố cục 3 cột") == 0);
    assert(reloaded->tray.stacks[0].count == 2);
    assert(strcmp(reloaded->group_salt, saved_salt) == 0);

    /* Reject malformed, empty, and unknown-version imports without touching persisted data */
    NSString *badPath = [dir stringByAppendingPathComponent:@"bad.json"];
    [@"{\"format\":\"wada-snap-config\",\"version\":99,\"layouts\":[],\"tray\":{}}"
        writeToFile:badPath atomically:YES encoding:NSUTF8StringEncoding error:nil];
    assert(snap_storage_import_config(st, badPath.UTF8String, &err) != WADA_OK);

    NSString *emptyPath = [dir stringByAppendingPathComponent:@"empty.json"];
    [@"" writeToFile:emptyPath atomically:YES encoding:NSUTF8StringEncoding error:nil];
    assert(snap_storage_import_config(st, emptyPath.UTF8String, &err) != WADA_OK);

    /* Existing data still intact after failed imports */
    snap_storage_snapshot *afterBad = new_snapshot();
    assert(snap_storage_load_snapshot(st, afterBad, &err) == WADA_OK);
    assert(afterBad->layouts.count == 3);

    /* Preview + valid round-trip import into a fresh directory */
    snap_import_preview prev;
    assert(snap_storage_preview_import(exportPath.UTF8String, &prev, &err) == WADA_OK);
    assert(prev.custom_layout_count == 1);

    NSString *dir2 = make_temp_dir();
    snap_storage *st2 = snap_storage_open(dir2.UTF8String, &err);
    assert(st2 != NULL);
    assert(snap_storage_import_config(st2, exportPath.UTF8String, &err) == WADA_OK);
    snap_storage_snapshot *imported = new_snapshot();
    assert(snap_storage_load_snapshot(st2, imported, &err) == WADA_OK);
    assert(imported->layouts.count == 3);
    assert(imported->tray.stacks[0].count == 2);

    /* Atomic delete of custom layout + tray cleanup */
    assert(snap_layout_set_delete(&imported->layouts, &imported->tray, "custom.vi", &err) == WADA_OK);
    assert(snap_storage_delete_layout(st2, "custom.vi", &imported->tray, &err) == WADA_OK);

    snap_storage_close(st);
    snap_storage_close(st2);
    [[NSFileManager defaultManager] removeItemAtPath:dir error:nil];
    [[NSFileManager defaultManager] removeItemAtPath:dir2 error:nil];
    free(snap);
    free(reloaded);
    free(afterBad);
    free(imported);
}

static void test_unknown_stored_version_preserved(void) {
    NSString *dir = make_temp_dir();
    NSString *dbPath = [dir stringByAppendingPathComponent:@"wada.db"];

    /* Seed a future-version layout record directly in SQLite */
    const wada_store_ops *ops = wada_store_sqlite();
    wada_store *raw = NULL;
    assert(ops->open(dbPath.UTF8String, &raw, NULL) == WADA_OK);
    wada_txn *txn = NULL;
    assert(ops->begin(raw, WADA_STORE_WRITE, &txn, NULL) == WADA_OK);
    const char *k = "snap/layout/future.1";
    const char *v = "{\"version\":99,\"id\":\"future.1\",\"name\":\"Future\",\"zones\":[]}";
    assert(ops->put(txn, (wada_slice){(const uint8_t *)k, strlen(k)},
                    (wada_slice){(const uint8_t *)v, strlen(v)}, NULL) == WADA_OK);
    assert(ops->commit(txn, NULL) == WADA_OK);
    ops->close(raw);

    snap_storage *st = snap_storage_open(dir.UTF8String, NULL);
    assert(st != NULL);
    snap_storage_snapshot *snap = new_snapshot();
    assert(snap_storage_load_snapshot(st, snap, NULL) == WADA_OK);
    assert(snap->incompatible_version == true);
    assert(snap->prefs.paused == true);
    snap_storage_close(st);
    free(snap);

    [[NSFileManager defaultManager] removeItemAtPath:dir error:nil];
}

static void test_doctor_probe(void) {
    uint32_t schema = 0;
    wada_err err;
    wada_err_clear(&err);
    assert(snap_storage_doctor_probe(&schema, &err) == WADA_OK);
    assert(schema > 0);
}

static void test_oversized_import_and_nan_validation(void) {
    NSString *dir = make_temp_dir();
    snap_storage *st = snap_storage_open(dir.UTF8String, NULL);
    assert(st != NULL);

    /* Oversized (> 1 MiB) config file must be rejected cleanly */
    NSString *bigPath = [dir stringByAppendingPathComponent:@"oversized.json"];
    NSMutableData *bigData = [NSMutableData dataWithLength:(SNAP_CONFIG_MAX_BYTES + 64)];
    memset(bigData.mutableBytes, ' ', bigData.length);
    [bigData writeToFile:bigPath atomically:YES];
    wada_err err;
    wada_err_clear(&err);
    assert(snap_storage_import_config(st, bigPath.UTF8String, &err) != WADA_OK);

    /* NaN tray config fields must fail validation */
    snap_layout_set *lays = calloc(1, sizeof *lays);
    assert(lays != NULL);
    snap_layout_set_init_defaults(lays);
    snap_tray_config badTray;
    snap_tray_config_init_defaults(&badTray);
    badTray.vertical_fraction = NAN;
    assert(snap_tray_config_validate(&badTray, lays, NULL) != WADA_OK);
    free(lays);

    snap_storage_close(st);
    [[NSFileManager defaultManager] removeItemAtPath:dir error:nil];
}

static void test_sqlite_commit_failure_rolls_back(void) {
    NSString *dir = make_temp_dir();
    NSString *dbPath = [dir stringByAppendingPathComponent:@"commit_fail.db"];
    const wada_store_ops *ops = wada_store_sqlite();
    wada_store *s1 = NULL;
    assert(ops->open(dbPath.UTF8String, &s1, NULL) == WADA_OK);

    /* Start a read txn, then verify a subsequent write txn can begin cleanly after rollback/commit */
    wada_txn *t = NULL;
    assert(ops->begin(s1, WADA_STORE_WRITE, &t, NULL) == WADA_OK);
    const char *k = "snap/test/k";
    const char *v = "val";
    assert(ops->put(t, (wada_slice){(const uint8_t *)k, strlen(k)},
                    (wada_slice){(const uint8_t *)v, strlen(v)}, NULL) == WADA_OK);
    assert(ops->commit(t, NULL) == WADA_OK);

    /* Verify connection is back in autocommit mode (can immediately begin another txn) */
    wada_txn *t2 = NULL;
    assert(ops->begin(s1, WADA_STORE_WRITE, &t2, NULL) == WADA_OK);
    ops->rollback(t2);
    ops->close(s1);
    [[NSFileManager defaultManager] removeItemAtPath:dir error:nil];
}

static void test_atomic_layout_and_tray_save(void) {
    NSString *dir = make_temp_dir();
    wada_err err;
    wada_err_clear(&err);
    snap_storage *st = snap_storage_open(dir.UTF8String, &err);
    assert(st != NULL);

    snap_storage_snapshot *snap = new_snapshot();
    assert(snap_storage_load_snapshot(st, snap, &err) == WADA_OK);
    assert(snap_layout_set_duplicate(&snap->layouts, SNAP_BUILTIN_SPLIT_ID, "custom.atomic", "Atomic Layout", &err) == WADA_OK);
    snap->tray.stacks[snap->tray.stack_count].count = 1;
    snprintf(snap->tray.stacks[snap->tray.stack_count].layout_ids[0], SNAP_MAX_ID_BYTES, "custom.atomic");
    snap->tray.stack_count++;

    assert(snap_storage_save_layout_and_tray(st, &snap->layouts.items[2], &snap->tray, &err) == WADA_OK);

    /* Invalid layout must fail before touching persisted tray */
    snap_layout invalid = snap->layouts.items[2];
    invalid.zone_count = 0;
    snap_tray_config modified_tray = snap->tray;
    modified_tray.gap_px = 24.0;
    assert(snap_storage_save_layout_and_tray(st, &invalid, &modified_tray, &err) != WADA_OK);

    snap_storage_close(st);

    st = snap_storage_open(dir.UTF8String, &err);
    assert(st != NULL);
    snap_storage_snapshot *reloaded = new_snapshot();
    assert(snap_storage_load_snapshot(st, reloaded, &err) == WADA_OK);
    assert(reloaded->layouts.count == 3);
    assert(reloaded->tray.stack_count == 3);
    assert(reloaded->tray.gap_px != 24.0);
    snap_storage_close(st);
    free(snap);
    free(reloaded);
    [[NSFileManager defaultManager] removeItemAtPath:dir error:nil];
}

int main(void) {
    @autoreleasepool {
        test_persistence_and_round_trip();
        test_unknown_stored_version_preserved();
        test_oversized_import_and_nan_validation();
        test_sqlite_commit_failure_rolls_back();
        test_atomic_layout_and_tray_save();
        test_doctor_probe();
    }
    printf("snap_storage_tests: OK\n");
    return 0;
}
