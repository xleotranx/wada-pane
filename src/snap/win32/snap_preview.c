#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "snap_preview.h"
#include "snap_drag.h"
#include "snap_overlay.h"
#include "snap_storage.h"
#include "snap_windows.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool preview_system_light(void) {
    HKEY key = NULL;
    DWORD val = 1, sz = sizeof val;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      0, KEY_READ, &key) == ERROR_SUCCESS) {
        RegQueryValueExW(key, L"AppsUseLightTheme", NULL, NULL, (LPBYTE)&val, &sz);
        RegCloseKey(key);
    }
    return val != 0;
}

int snap_preview_tray_run(void) {
    snap_layout_set *layouts = (snap_layout_set *)calloc(1, sizeof *layouts);
    snap_tray_geometry *geom = (snap_tray_geometry *)calloc(1, sizeof *geom);
    if (!layouts || !geom) {
        free(layouts);
        free(geom);
        return 1;
    }

    snap_tray_config tray;
    snap_layout_set_init_defaults(layouts);
    snap_tray_config_init_defaults(&tray);

    wada_err err;
    wada_err_clear(&err);
    snap_storage *st = snap_storage_open(NULL, &err);
    if (st) {
        snap_storage_snapshot *snap = (snap_storage_snapshot *)calloc(1, sizeof *snap);
        if (snap) {
            if (snap_storage_load_snapshot(st, snap, NULL) == WADA_OK) {
                *layouts = snap->layouts;
                tray = snap->tray;
            }
            free(snap);
        }
        snap_storage_close(st);
    }

    snap_overlay *ov = snap_overlay_create(preview_system_light());
    if (!ov) {
        free(layouts);
        free(geom);
        return 1;
    }

    snap_display displays[SNAP_MAX_DISPLAYS];
    int dc = snap_displays_query(displays);
    printf("Tray preview running. Move pointer to top of screen; press Ctrl+C to quit.\n");

    bool revealed = false;
    uint32_t last_did = 0;

    for (;;) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                snap_overlay_destroy(ov);
                free(layouts);
                free(geom);
                return 0;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        POINT cur;
        if (GetCursorPos(&cur)) {
            snap_point pt = { (double)cur.x, (double)cur.y };
            const snap_display *d = snap_display_at_point(displays, dc, pt);
            if (d) {
                snap_tray_compute_geometry(d, layouts, &tray, NULL, geom);
                if (d->id != last_did) {
                    revealed = false;
                    last_did = d->id;
                }
                double bottom = geom->panel_rect.y + geom->panel_rect.h;
                if (!revealed && pt.y <= bottom + SNAP_DRAG_REVEAL_MARGIN_PT) revealed = true;
                else if (revealed && pt.y > bottom + SNAP_DRAG_HIDE_MARGIN_PT) revealed = false;

                if (revealed) {
                    snap_tray_hit hit = snap_tray_hit_test(geom, layouts, pt);
                    snap_overlay_show_tray(ov, geom, layouts, &hit, 0.0);
                    if (hit.kind == SNAP_HIT_ZONE) {
                        snap_overlay_show_destination(ov, hit.dest_rect);
                    } else {
                        snap_overlay_hide_destination(ov);
                    }
                } else {
                    snap_overlay_hide_all(ov);
                }
            }
        }
        Sleep(16);
    }
}
