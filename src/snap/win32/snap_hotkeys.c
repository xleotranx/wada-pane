#include "snap_hotkeys.h"
#include "wada_log.h"

#include <stdlib.h>

#define SNAP_HOTKEY_COUNT 8

typedef struct snap_hotkey_spec {
    snap_hotkey_action action;
    UINT vk;
    UINT mods;
} snap_hotkey_spec;

static const snap_hotkey_spec k_specs[SNAP_HOTKEY_COUNT] = {
    { SNAP_HOTKEY_FILL,         VK_RETURN, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT },
    { SNAP_HOTKEY_LEFT,         VK_LEFT,   MOD_CONTROL | MOD_ALT | MOD_NOREPEAT },
    { SNAP_HOTKEY_RIGHT,        VK_RIGHT,  MOD_CONTROL | MOD_ALT | MOD_NOREPEAT },
    { SNAP_HOTKEY_TOP,          VK_UP,     MOD_CONTROL | MOD_ALT | MOD_NOREPEAT },
    { SNAP_HOTKEY_BOTTOM,       VK_DOWN,   MOD_CONTROL | MOD_ALT | MOD_NOREPEAT },
    { SNAP_HOTKEY_CENTER,       'C',       MOD_CONTROL | MOD_ALT | MOD_NOREPEAT },
    { SNAP_HOTKEY_NEXT_DISPLAY, 'N',       MOD_CONTROL | MOD_ALT | MOD_NOREPEAT },
    { SNAP_HOTKEY_UNDO,         'Z',       MOD_CONTROL | MOD_ALT | MOD_NOREPEAT },
};

struct snap_hotkeys {
    HWND target_hwnd;
    snap_hotkey_callback_fn cb;
    void *user;
    bool registered[SNAP_HOTKEY_COUNT];
    bool running;
};

snap_hotkeys *snap_hotkeys_create(HWND target_hwnd, snap_hotkey_callback_fn cb, void *user) {
    snap_hotkeys *hk = (snap_hotkeys *)calloc(1, sizeof *hk);
    if (!hk) return NULL;
    hk->target_hwnd = target_hwnd;
    hk->cb = cb;
    hk->user = user;
    return hk;
}

bool snap_hotkeys_start(snap_hotkeys *hk) {
    if (!hk || !hk->target_hwnd) return false;
    if (hk->running) return true;

    bool any = false;
    for (int i = 0; i < SNAP_HOTKEY_COUNT; i++) {
        if (RegisterHotKey(hk->target_hwnd, (int)k_specs[i].action, k_specs[i].mods, k_specs[i].vk)) {
            hk->registered[i] = true;
            any = true;
        } else {
            hk->registered[i] = false;
            WADA_LOGW("hotkeys", "Failed to register hotkey id=%d vk=0x%x (err=%lu)",
                      (int)k_specs[i].action, (unsigned)k_specs[i].vk, (unsigned long)GetLastError());
        }
    }
    hk->running = any;
    return hk->running;
}

void snap_hotkeys_stop(snap_hotkeys *hk) {
    if (!hk) return;
    hk->running = false;
    for (int i = 0; i < SNAP_HOTKEY_COUNT; i++) {
        if (hk->registered[i] && hk->target_hwnd) {
            UnregisterHotKey(hk->target_hwnd, (int)k_specs[i].action);
        }
        hk->registered[i] = false;
    }
}

void snap_hotkeys_destroy(snap_hotkeys *hk) {
    if (!hk) return;
    snap_hotkeys_stop(hk);
    free(hk);
}

bool snap_hotkeys_is_running(const snap_hotkeys *hk) {
    return hk && hk->running;
}

int snap_hotkeys_registered_count(const snap_hotkeys *hk) {
    if (!hk) return 0;
    int count = 0;
    for (int i = 0; i < SNAP_HOTKEY_COUNT; i++) {
        if (hk->registered[i]) count++;
    }
    return count;
}

int snap_hotkeys_total_count(void) {
    return SNAP_HOTKEY_COUNT;
}

void snap_hotkeys_dispatch(snap_hotkeys *hk, WPARAM wParam) {
    if (!hk || !hk->running || !hk->cb) return;
    int id = (int)wParam;
    if (id >= SNAP_HOTKEY_FILL && id <= SNAP_HOTKEY_UNDO) {
        hk->cb((snap_hotkey_action)id, hk->user);
    }
}
