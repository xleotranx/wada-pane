/* Wada Snap — macOS storage, versioned records, and bounded JSON config transfer. */
#ifndef SNAP_STORAGE_H
#define SNAP_STORAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "snap_group.h"
#include "snap_layout.h"
#include "wada.h"

#define SNAP_RECORD_VERSION         1
#define SNAP_CONFIG_FORMAT_ID       "wada-snap-config"
#define SNAP_CONFIG_FORMAT_VERSION  1

typedef struct snap_prefs {
    bool paused;
    bool light_theme;
    bool hotkeys_enabled;
    bool onboarded;
    char lang[16]; /* "en" or "vi" */
} snap_prefs;

typedef struct snap_group_set {
    int count;
    snap_group items[SNAP_MAX_GROUPS];
} snap_group_set;

typedef struct snap_storage_snapshot {
    snap_prefs prefs;
    snap_layout_set layouts;
    snap_tray_config tray;
    snap_group_set groups;
    char group_salt[65];
    uint32_t schema_version;
    char last_backup[512];
    bool incompatible_version;
    char diagnostic[256];
} snap_storage_snapshot;

typedef struct snap_import_preview {
    int custom_layout_count;
    int stack_count;
    char summary[256];
} snap_import_preview;

typedef struct snap_storage snap_storage;

/* Resolves WADA_SNAP_DATA_DIR or ~/Library/Application Support/Wada Snap. */
bool snap_storage_resolve_dir(char *out, size_t cap, wada_err *err);

/* Opens storage, creates dir (0700), acquires wada_instance lock, opens wada.db.
 * If `data_dir_override` is non-NULL, uses it instead of default resolution. */
snap_storage *snap_storage_open(const char *data_dir_override, wada_err *err);

/* Drains serial storage queue, closes database, releases instance lock. */
void snap_storage_close(snap_storage *st);

/* Loads a complete validated snapshot (synchronous on serial queue). */
wada_status snap_storage_load_snapshot(snap_storage *st, snap_storage_snapshot *out, wada_err *err);

/* Preferences */
wada_status snap_storage_save_prefs(snap_storage *st, const snap_prefs *prefs, wada_err *err);

/* Layout & tray mutations (atomic multi-record transactions where needed) */
wada_status snap_storage_save_layout(snap_storage *st, const snap_layout *layout, wada_err *err);
wada_status snap_storage_save_layout_and_tray(snap_storage *st, const snap_layout *layout,
                                              const snap_tray_config *updated_tray, wada_err *err);
wada_status snap_storage_delete_layout(snap_storage *st, const char *layout_id,
                                       const snap_tray_config *updated_tray, wada_err *err);
wada_status snap_storage_save_tray(snap_storage *st, const snap_tray_config *tray, wada_err *err);

/* Window groups */
wada_status snap_storage_save_group(snap_storage *st, const snap_group *group, wada_err *err);
wada_status snap_storage_delete_group(snap_storage *st, const char *group_id, wada_err *err);

/* Bounded JSON config import/export */
wada_status snap_storage_export_config(snap_storage *st, const char *path, wada_err *err);
wada_status snap_storage_preview_import(const char *path, snap_import_preview *out, wada_err *err);
wada_status snap_storage_import_config(snap_storage *st, const char *path, wada_err *err);

/* Diagnostic probe against a temporary database (never touches live lock or data). */
wada_status snap_storage_doctor_probe(uint32_t *out_schema_version, wada_err *err);

#endif /* SNAP_STORAGE_H */
