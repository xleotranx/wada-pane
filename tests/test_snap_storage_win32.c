#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "snap_storage.h"
#include "wada.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void make_temp_dir(char *out, size_t cap) {
    char tmp[MAX_PATH] = {0};
    GetTempPathA(MAX_PATH, tmp);
    snprintf(out, cap, "%swada-snap-test-%lu-%llu",
             tmp, (unsigned long)GetCurrentProcessId(), (unsigned long long)GetTickCount64());
    CreateDirectoryA(out, NULL);
}

int main(void) {
    wada_err err;
    wada_err_clear(&err);

    /* 1. Doctor probe */
    uint32_t schema = 0;
    assert(snap_storage_doctor_probe(&schema, &err) == WADA_OK);
    assert(schema > 0);

    /* 2. Open fresh data dir and load defaults */
    char dir[MAX_PATH];
    make_temp_dir(dir, sizeof dir);

    snap_storage *st = snap_storage_open(dir, &err);
    assert(st != NULL);

    /* Second open on same dir must fail with WADA_ERR_STATE (instance lock) */
    wada_err lock_err;
    wada_err_clear(&lock_err);
    assert(snap_storage_open(dir, &lock_err) == NULL);
    assert(lock_err.code == WADA_ERR_STATE);

    snap_storage_snapshot *snap = (snap_storage_snapshot *)calloc(1, sizeof *snap);
    assert(snap != NULL);
    assert(snap_storage_load_snapshot(st, snap, &err) == WADA_OK);
    assert(snap->layouts.count == 2);
    assert(strlen(snap->group_salt) == 64);

    /* 3. Save custom layout and tray, reload, verify */
    snap_layout custom;
    memset(&custom, 0, sizeof custom);
    snprintf(custom.id, sizeof custom.id, "custom.thirds");
    snprintf(custom.name, sizeof custom.name, "Thirds");
    custom.zone_count = 3;
    custom.zones[0] = (snap_zone){"z1", 0, 0, 4, 12};
    custom.zones[1] = (snap_zone){"z2", 4, 0, 4, 12};
    custom.zones[2] = (snap_zone){"z3", 8, 0, 4, 12};

    snap->tray.stacks[snap->tray.stack_count].count = 1;
    snprintf(snap->tray.stacks[snap->tray.stack_count].layout_ids[0], SNAP_MAX_ID_BYTES, "custom.thirds");
    snap->tray.stack_count++;

    assert(snap_storage_save_layout_and_tray(st, &custom, &snap->tray, &err) == WADA_OK);

    /* 4. Export & preview & re-import JSON config */
    char cfg_path[MAX_PATH];
    snprintf(cfg_path, sizeof cfg_path, "%s\\export.json", dir);
    wada_status exp_rc = snap_storage_export_config(st, cfg_path, &err);
    if (exp_rc != WADA_OK) {
        fprintf(stderr, "export failed (%d): %s (path=%s)\n", (int)exp_rc, wada_err_msg(&err), cfg_path);
    }
    assert(exp_rc == WADA_OK);

    snap_import_preview prev;
    assert(snap_storage_preview_import(cfg_path, &prev, &err) == WADA_OK);
    assert(prev.custom_layout_count == 1);
    assert(prev.stack_count == 3);

    assert(snap_storage_import_config(st, cfg_path, &err) == WADA_OK);

    snap_storage_snapshot *reloaded = (snap_storage_snapshot *)calloc(1, sizeof *reloaded);
    assert(reloaded != NULL);
    assert(snap_storage_load_snapshot(st, reloaded, &err) == WADA_OK);
    assert(reloaded->layouts.count == 3);
    assert(snap_layout_find(&reloaded->layouts, "custom.thirds") >= 0);
    assert(reloaded->tray.stack_count == 3);

    free(reloaded);
    free(snap);
    snap_storage_close(st);
    printf("snap_storage_win32_tests: PASS\n");
    return 0;
}
