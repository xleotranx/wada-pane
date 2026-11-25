/* Wada Snap — listen-only session-level Core Graphics event tap. */
#ifndef SNAP_INPUT_H
#define SNAP_INPUT_H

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

snap_input *snap_input_create(snap_input_callback_fn cb, void *user);
void snap_input_destroy(snap_input *in);

/* Starts listen-only CGEventTap. Returns false if permission/delivery is unavailable. */
bool snap_input_start(snap_input *in);
void snap_input_stop(snap_input *in);
bool snap_input_is_running(const snap_input *in);

/* Checks macOS Input Monitoring listen-event access without prompting or starting a tap. */
bool snap_input_has_listen_access(void);
void snap_input_open_system_settings(void);

/* Monotonic clock in milliseconds (mach_continuous_time / uptime). */
uint64_t snap_monotonic_ms(void);

#endif /* SNAP_INPUT_H */
