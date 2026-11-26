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

static void write_text_file_utf8(const char *path, const char *text) {
    WCHAR wpath[1024] = {0};
    assert(MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 1024) > 0);
    HANDLE h = CreateFileW(wpath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    assert(h != INVALID_HANDLE_VALUE);
    DWORD written = 0;
    DWORD len = (DWORD)strlen(text);
    assert(WriteFile(h, text, len, &written, NULL) && written == len);
    CloseHandle(h);
}

static void remove_dir_recursive_wide(const WCHAR *wdir) {
    WCHAR pattern[1088];
    _snwprintf(pattern, 1088, L"%ls\\*", wdir);
    pattern[1087] = L'\0';
    WIN32_FIND_DATAW ffd;
    HANDLE h = FindFirstFileW(pattern, &ffd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(ffd.cFileName, L".") == 0 || wcscmp(ffd.cFileName, L"..") == 0) continue;
            WCHAR child[1088];
            _snwprintf(child, 1088, L"%ls\\%ls", wdir, ffd.cFileName);
            child[1087] = L'\0';
            if (ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                remove_dir_recursive_wide(child);
            } else {
                DeleteFileW(child);
            }
        } while (FindNextFileW(h, &ffd));
        FindClose(h);
    }
    RemoveDirectoryW(wdir);
}

static void remove_dir_recursive_utf8(const char *utf8_dir) {
    WCHAR wdir[1024] = {0};
    if (MultiByteToWideChar(CP_UTF8, 0, utf8_dir, -1, wdir, 1024) > 0) {
        remove_dir_recursive_wide(wdir);
    }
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

    /* 5. Workspace (group) save, reload, verify app_name/app_path/launch_args/launch_if_missing, delete */
    snap_group *ws = (snap_group *)calloc(1, sizeof *ws);
    assert(ws != NULL);
    snprintf(ws->id, sizeof ws->id, "ws.dev");
    snprintf(ws->name, sizeof ws->name, "Coding");
    ws->window_count = 2;
    snprintf(ws->windows[0].bundle_id, sizeof ws->windows[0].bundle_id, "Code.exe");
    snprintf(ws->windows[0].role, sizeof ws->windows[0].role, "Win32Window");
    snprintf(ws->windows[0].app_name, sizeof ws->windows[0].app_name, "Visual Studio Code");
    snprintf(ws->windows[0].app_path, sizeof ws->windows[0].app_path, "C:\\Apps\\Code.exe");
    snprintf(ws->windows[0].launch_args, sizeof ws->windows[0].launch_args, "--new-window");
    ws->windows[0].launch_if_missing = true;
    ws->windows[0].norm_frame = (snap_rect){0.0, 0.0, 0.5, 1.0};

    snprintf(ws->windows[1].bundle_id, sizeof ws->windows[1].bundle_id, "chrome.exe");
    snprintf(ws->windows[1].role, sizeof ws->windows[1].role, "Win32Window");
    snprintf(ws->windows[1].app_name, sizeof ws->windows[1].app_name, "Google Chrome");
    snprintf(ws->windows[1].app_path, sizeof ws->windows[1].app_path, "C:\\Apps\\chrome.exe");
    ws->windows[1].launch_if_missing = false;
    ws->windows[1].norm_frame = (snap_rect){0.5, 0.0, 0.5, 1.0};

    assert(snap_storage_save_group(st, ws, &err) == WADA_OK);
    free(ws);

    memset(reloaded, 0, sizeof *reloaded);
    assert(snap_storage_load_snapshot(st, reloaded, &err) == WADA_OK);
    assert(reloaded->groups.count == 1);
    assert(strcmp(reloaded->groups.items[0].name, "Coding") == 0);
    assert(reloaded->groups.items[0].window_count == 2);
    assert(strcmp(reloaded->groups.items[0].windows[0].app_name, "Visual Studio Code") == 0);
    assert(strcmp(reloaded->groups.items[0].windows[0].app_path, "C:\\Apps\\Code.exe") == 0);
    assert(strcmp(reloaded->groups.items[0].windows[0].launch_args, "--new-window") == 0);
    assert(reloaded->groups.items[0].windows[0].launch_if_missing == true);
    assert(reloaded->groups.items[0].windows[1].launch_if_missing == false);

    assert(snap_storage_delete_group(st, "ws.dev", &err) == WADA_OK);
    memset(reloaded, 0, sizeof *reloaded);
    assert(snap_storage_load_snapshot(st, reloaded, &err) == WADA_OK);
    assert(reloaded->groups.count == 0);

    free(reloaded);
    free(snap);
    snap_storage_close(st);

    /* 6. Non-ASCII UTF-8 directory path (instance lock + SQLite + config import/export) */
    char u_dir[MAX_PATH * 2];
    snprintf(u_dir, sizeof u_dir, "%s\\wada-unicode-Nguy\xc3\xaan-\xc4\x90\xe1\xbb\xa9" "c", dir);
    WCHAR wu_dir[1024] = {0};
    assert(MultiByteToWideChar(CP_UTF8, 0, u_dir, -1, wu_dir, 1024) > 0);
    CreateDirectoryW(wu_dir, NULL);

    wada_err_clear(&err);
    snap_storage *ust = snap_storage_open(u_dir, &err);
    assert(ust != NULL);

    wada_err_clear(&lock_err);
    assert(snap_storage_open(u_dir, &lock_err) == NULL);
    assert(lock_err.code == WADA_ERR_STATE);

    snap_storage_snapshot *usnap = (snap_storage_snapshot *)calloc(1, sizeof *usnap);
    assert(usnap != NULL);
    wada_err_clear(&err);
    assert(snap_storage_load_snapshot(ust, usnap, &err) == WADA_OK);
    assert(err.code == WADA_OK);
    assert(usnap->layouts.count == 2);

    char u_cfg[MAX_PATH * 2];
    snprintf(u_cfg, sizeof u_cfg, "%s\\export-t\xe1\xba\xbfp.json", u_dir);
    wada_err_clear(&err);
    assert(snap_storage_export_config(ust, u_cfg, &err) == WADA_OK);
    assert(snap_storage_export_config(ust, u_cfg, &err) == WADA_OK);
    wada_err_clear(&err);
    assert(snap_storage_import_config(ust, u_cfg, &err) == WADA_OK);
    assert(err.code == WADA_OK);

    /* Ensure atomic export cleaned up its sibling .tmp.* file */
    char tmp_glob[MAX_PATH * 2];
    snprintf(tmp_glob, sizeof tmp_glob, "%s.tmp.*", u_cfg);
    WCHAR wtmp_glob[1088] = {0};
    assert(MultiByteToWideChar(CP_UTF8, 0, tmp_glob, -1, wtmp_glob, 1088) > 0);
    WIN32_FIND_DATAW fd;
    HANDLE fh = FindFirstFileW(wtmp_glob, &fd);
    assert(fh == INVALID_HANDLE_VALUE);

    free(usnap);
    snap_storage_close(ust);

    /* 7. Malformed / invalid JSON import rejection */
    snap_import_preview bad_prev;
    char bad_path[MAX_PATH];

    snprintf(bad_path, sizeof bad_path, "%s\\bad-syntax.json", dir);
    write_text_file_utf8(bad_path, "{bad");
    wada_err_clear(&err);
    assert(snap_storage_preview_import(bad_path, &bad_prev, &err) == WADA_ERR_INVALID);

    snprintf(bad_path, sizeof bad_path, "%s\\bad-trailing.json", dir);
    write_text_file_utf8(bad_path, "{} trailing");
    wada_err_clear(&err);
    assert(snap_storage_preview_import(bad_path, &bad_prev, &err) == WADA_ERR_INVALID);

    snprintf(bad_path, sizeof bad_path, "%s\\bad-format.json", dir);
    write_text_file_utf8(bad_path, "{\"format\":\"other\",\"version\":1,\"layouts\":[],\"tray\":{\"stacks\":[]}}");
    wada_err_clear(&err);
    assert(snap_storage_preview_import(bad_path, &bad_prev, &err) == WADA_ERR_INVALID);

    snprintf(bad_path, sizeof bad_path, "%s\\bad-version.json", dir);
    write_text_file_utf8(bad_path, "{\"format\":\"wada-snap-config\",\"version\":99,\"layouts\":[],\"tray\":{\"stacks\":[]}}");
    wada_err_clear(&err);
    assert(snap_storage_preview_import(bad_path, &bad_prev, &err) == WADA_ERR_UNSUPPORTED);

    remove_dir_recursive_utf8(dir);

    printf("snap_storage_win32_tests: PASS\n");
    return 0;
}
