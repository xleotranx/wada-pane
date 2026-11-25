/* Wada Snap — global macOS keyboard shortcuts via Carbon RegisterEventHotKey. */
#ifndef SNAP_HOTKEYS_H
#define SNAP_HOTKEYS_H

#include <stdbool.h>

typedef enum snap_hotkey_action {
    SNAP_HOTKEY_FILL = 1,
    SNAP_HOTKEY_LEFT = 2,
    SNAP_HOTKEY_RIGHT = 3,
    SNAP_HOTKEY_TOP = 4,
    SNAP_HOTKEY_BOTTOM = 5,
    SNAP_HOTKEY_CENTER = 6,
    SNAP_HOTKEY_NEXT_DISPLAY = 7,
    SNAP_HOTKEY_UNDO = 8
} snap_hotkey_action;

typedef void (*snap_hotkey_callback_fn)(snap_hotkey_action action, void *user);

typedef struct snap_hotkeys snap_hotkeys;

snap_hotkeys *snap_hotkeys_create(snap_hotkey_callback_fn cb, void *user);
void snap_hotkeys_destroy(snap_hotkeys *hk);
bool snap_hotkeys_start(snap_hotkeys *hk);
void snap_hotkeys_stop(snap_hotkeys *hk);
bool snap_hotkeys_is_running(const snap_hotkeys *hk);

#endif /* SNAP_HOTKEYS_H */
