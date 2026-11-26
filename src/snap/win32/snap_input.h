/* Wada Snap (Windows) — global mouse hook input monitor. */
#ifndef SNAP_INPUT_H
#define SNAP_INPUT_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <stdbool.h>
#include <stdint.h>

#include "snap_layout.h"

typedef enum snap_input_event_kind {
    SNAP_INPUT_MOUSE_DOWN = 1,
    SNAP_INPUT_MOUSE_DRAGGED = 2,
    SNAP_INPUT_MOUSE_UP = 3,
    SNAP_INPUT_TAP_DISABLED = 4
} snap_input_event_kind;

typedef void (*snap_input_callback_fn)(snap_input_event_kind kind,
                                       snap_point pt,
                                       uint64_t timestamp_ms,
                                       void *user);

typedef struct snap_input snap_input;

snap_input *snap_input_create(HWND target_hwnd, UINT msg_id, snap_input_callback_fn cb, void *user);
void snap_input_destroy(snap_input *in);

bool snap_input_start(snap_input *in);
void snap_input_stop(snap_input *in);
bool snap_input_is_running(const snap_input *in);

/* Call from target_hwnd WndProc when msg_id arrives. */
void snap_input_dispatch(snap_input *in, WPARAM wParam, LPARAM lParam);

/* Monotonic clock in milliseconds. */
uint64_t snap_monotonic_ms(void);

#endif /* SNAP_INPUT_H */
