/* Wada Snap (Windows) — Settings: two panes, Snapping and General, drawn with CUI. */
#ifndef SNAP_SETTINGS_H
#define SNAP_SETTINGS_H

#include "snap_agent.h"

enum {
    SNAP_SETTINGS_TAB_SNAPPING = 0,
    SNAP_SETTINGS_TAB_WORKSPACES = 1,
    SNAP_SETTINGS_TAB_GENERAL = 2
};

typedef struct snap_settings snap_settings;

snap_settings *snap_settings_create(snap_agent *agent);
void snap_settings_destroy(snap_settings *st);
void snap_settings_show(snap_settings *st, int tab_index);
void snap_settings_select_workspace(snap_settings *st, const char *group_id);
void snap_settings_reload(snap_settings *st);

#endif /* SNAP_SETTINGS_H */
