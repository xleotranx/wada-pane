#import <Carbon/Carbon.h>
#import <Foundation/Foundation.h>

#include "snap_hotkeys.h"

#include <stdlib.h>

#define SNAP_HOTKEY_COUNT 8
#define SNAP_HOTKEY_SIG   0x57534E50u /* 'WSNP' */

typedef struct snap_hotkey_spec {
    snap_hotkey_action action;
    UInt32 key_code;
    UInt32 mods;
} snap_hotkey_spec;

static const snap_hotkey_spec k_specs[SNAP_HOTKEY_COUNT] = {
    { SNAP_HOTKEY_FILL,         kVK_Return,     controlKey | optionKey },
    { SNAP_HOTKEY_LEFT,         kVK_LeftArrow,  controlKey | optionKey },
    { SNAP_HOTKEY_RIGHT,        kVK_RightArrow, controlKey | optionKey },
    { SNAP_HOTKEY_TOP,          kVK_UpArrow,    controlKey | optionKey },
    { SNAP_HOTKEY_BOTTOM,       kVK_DownArrow,  controlKey | optionKey },
    { SNAP_HOTKEY_CENTER,       kVK_ANSI_C,     controlKey | optionKey },
    { SNAP_HOTKEY_NEXT_DISPLAY, kVK_ANSI_N,     controlKey | optionKey },
    { SNAP_HOTKEY_UNDO,         kVK_ANSI_Z,     controlKey | optionKey },
};

struct snap_hotkeys {
    snap_hotkey_callback_fn cb;
    void *user;
    EventHandlerRef handler;
    EventHotKeyRef refs[SNAP_HOTKEY_COUNT];
    bool running;
};

static OSStatus hotkey_event_handler(EventHandlerCallRef nextHandler,
                                     EventRef event,
                                     void *userData) {
    (void)nextHandler;
    snap_hotkeys *hk = (snap_hotkeys *)userData;
    if (!hk || !hk->running || !hk->cb) return noErr;

    EventHotKeyID hkid;
    OSStatus st = GetEventParameter(event,
                                    kEventParamDirectObject,
                                    typeEventHotKeyID,
                                    NULL,
                                    sizeof hkid,
                                    NULL,
                                    &hkid);
    if (st == noErr && hkid.signature == SNAP_HOTKEY_SIG) {
        hk->cb((snap_hotkey_action)hkid.id, hk->user);
    }
    return noErr;
}

snap_hotkeys *snap_hotkeys_create(snap_hotkey_callback_fn cb, void *user) {
    snap_hotkeys *hk = (snap_hotkeys *)calloc(1, sizeof *hk);
    if (!hk) return NULL;
    hk->cb = cb;
    hk->user = user;
    return hk;
}

bool snap_hotkeys_start(snap_hotkeys *hk) {
    if (!hk) return false;
    if (hk->running) return true;

    EventTypeSpec spec;
    spec.eventClass = kEventClassKeyboard;
    spec.eventKind = kEventHotKeyPressed;
    OSStatus st = InstallApplicationEventHandler(hotkey_event_handler,
                                                 1,
                                                 &spec,
                                                 hk,
                                                 &hk->handler);
    if (st != noErr) {
        hk->handler = NULL;
        return false;
    }

    bool any_registered = false;
    for (int i = 0; i < SNAP_HOTKEY_COUNT; i++) {
        EventHotKeyID hkid;
        hkid.signature = SNAP_HOTKEY_SIG;
        hkid.id = (UInt32)k_specs[i].action;
        OSStatus r = RegisterEventHotKey(k_specs[i].key_code,
                                         k_specs[i].mods,
                                         hkid,
                                         GetApplicationEventTarget(),
                                         0,
                                         &hk->refs[i]);
        if (r == noErr) {
            any_registered = true;
        } else {
            hk->refs[i] = NULL;
        }
    }

    hk->running = any_registered;
    if (!any_registered) {
        snap_hotkeys_stop(hk);
    }
    return hk->running;
}

void snap_hotkeys_stop(snap_hotkeys *hk) {
    if (!hk) return;
    hk->running = false;
    for (int i = 0; i < SNAP_HOTKEY_COUNT; i++) {
        if (hk->refs[i]) {
            UnregisterEventHotKey(hk->refs[i]);
            hk->refs[i] = NULL;
        }
    }
    if (hk->handler) {
        RemoveEventHandler(hk->handler);
        hk->handler = NULL;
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
