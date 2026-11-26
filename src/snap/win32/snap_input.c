#include "snap_input.h"

#include <stdlib.h>

struct snap_input {
    HWND target_hwnd;
    UINT msg_id;
    snap_input_callback_fn cb;
    void *user;
    HHOOK hook;
    bool running;
    bool left_down;
};

/* WH_MOUSE_LL does not pass a user pointer, so keep the single active instance here. */
static snap_input *g_active_input = NULL;

uint64_t snap_monotonic_ms(void) {
    return (uint64_t)GetTickCount64();
}

static LRESULT CALLBACK low_level_mouse_proc(int nCode, WPARAM wParam, LPARAM lParam) {
    snap_input *in = g_active_input;
    if (nCode == HC_ACTION && in && in->running && lParam) {
        const MSLLHOOKSTRUCT *ms = (const MSLLHOOKSTRUCT *)lParam;
        snap_input_event_kind kind = 0;
        if (wParam == WM_LBUTTONDOWN) {
            in->left_down = true;
            kind = SNAP_INPUT_MOUSE_DOWN;
        } else if (wParam == WM_MOUSEMOVE) {
            if (in->left_down) {
                kind = SNAP_INPUT_MOUSE_DRAGGED;
            }
        } else if (wParam == WM_LBUTTONUP) {
            if (in->left_down) {
                in->left_down = false;
                kind = SNAP_INPUT_MOUSE_UP;
            }
        }
        if (kind != 0 && in->target_hwnd) {
            /* Pack coordinates into LPARAM (signed 16-bit screen coords cover +-32767px). */
            LPARAM lp = MAKELPARAM((SHORT)ms->pt.x, (SHORT)ms->pt.y);
            PostMessageW(in->target_hwnd, in->msg_id, (WPARAM)kind, lp);
        }
    }
    return CallNextHookEx(NULL, nCode, wParam, lParam);
}

snap_input *snap_input_create(HWND target_hwnd, UINT msg_id, snap_input_callback_fn cb, void *user) {
    snap_input *in = (snap_input *)calloc(1, sizeof *in);
    if (!in) return NULL;
    in->target_hwnd = target_hwnd;
    in->msg_id = msg_id;
    in->cb = cb;
    in->user = user;
    return in;
}

bool snap_input_start(snap_input *in) {
    if (!in) return false;
    if (in->running) return true;

    g_active_input = in;
    in->left_down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    in->hook = SetWindowsHookExW(WH_MOUSE_LL, low_level_mouse_proc, GetModuleHandleW(NULL), 0);
    if (!in->hook) {
        g_active_input = NULL;
        return false;
    }
    in->running = true;
    return true;
}

void snap_input_stop(snap_input *in) {
    if (!in) return;
    in->running = false;
    in->left_down = false;
    if (in->hook) {
        UnhookWindowsHookEx(in->hook);
        in->hook = NULL;
    }
    if (g_active_input == in) {
        g_active_input = NULL;
    }
}

void snap_input_destroy(snap_input *in) {
    if (!in) return;
    snap_input_stop(in);
    free(in);
}

bool snap_input_is_running(const snap_input *in) {
    return in && in->running;
}

void snap_input_dispatch(snap_input *in, WPARAM wParam, LPARAM lParam) {
    if (!in || !in->cb) return;
    snap_input_event_kind kind = (snap_input_event_kind)wParam;
    snap_point pt = {
        (double)(SHORT)LOWORD(lParam),
        (double)(SHORT)HIWORD(lParam)
    };
    in->cb(kind, pt, snap_monotonic_ms(), in->user);
}
