/* Wada Snap (Windows) — application-lifetime system-tray agent controller. */
#ifndef SNAP_AGENT_H
#define SNAP_AGENT_H

#include <stdbool.h>
#include "snap_layout.h"
#include "snap_storage.h"
#include "wada.h"

typedef enum snap_login_status {
    SNAP_LOGIN_DISABLED = 0,
    SNAP_LOGIN_ENABLED = 1,
    SNAP_LOGIN_PENDING = 2
} snap_login_status;

typedef struct snap_agent snap_agent;

int snap_agent_run(void);

const snap_storage_snapshot *snap_agent_snapshot(const snap_agent *ag);
snap_login_status snap_agent_login_status(const snap_agent *ag);
const char *snap_agent_last_status(const snap_agent *ag);

void snap_agent_set_paused(snap_agent *ag, bool paused);
void snap_agent_set_hotkeys_enabled(snap_agent *ag, bool enabled);
void snap_agent_set_login_enabled(snap_agent *ag, bool enabled);
void snap_agent_undo_last_snap(snap_agent *ag);
void snap_agent_move_next_display(snap_agent *ag);

bool snap_agent_save_custom_layout(snap_agent *ag, const snap_layout *layout, wada_err *err);
bool snap_agent_duplicate_layout(snap_agent *ag, const char *src_id, const char *new_name, wada_err *err);
bool snap_agent_delete_layout(snap_agent *ag, const char *layout_id, wada_err *err);
bool snap_agent_save_tray_config(snap_agent *ag, const snap_tray_config *tray, wada_err *err);

void snap_agent_export_config_interactive(snap_agent *ag);
void snap_agent_import_config_interactive(snap_agent *ag);
void snap_agent_open_settings(snap_agent *ag, int tab_index);
void snap_agent_settings_closed(snap_agent *ag);

/* Workspaces (saved window layouts with apps & auto-launch) */
bool snap_agent_capture_workspace(snap_agent *ag, const char *name, char *out_id, size_t out_id_cap, wada_err *err);
bool snap_agent_update_workspace_from_live(snap_agent *ag, const char *group_id, wada_err *err);
bool snap_agent_save_workspace(snap_agent *ag, const snap_group *group, wada_err *err);
bool snap_agent_delete_workspace(snap_agent *ag, const char *group_id, wada_err *err);
bool snap_agent_restore_workspace(snap_agent *ag, const char *group_id);
bool snap_agent_is_restoring_workspace(const snap_agent *ag);
void snap_agent_cancel_workspace_restore(snap_agent *ag);

#endif /* SNAP_AGENT_H */
