#include "snap_input.h"

#include <stdlib.h>

struct snap_input {
    HWND target_hwnd;
    UINT msg_id;
    snap_input_callback_fn cb;
    void *user;
    HHOOK hook;
    HANDLE thread;
    DWORD thread_id;
    HANDLE ready_event;
    volatile LONG start_ok;
    volatile LONG running_flag;
    volatile LONG move_pending;
    volatile LONG latest_x;
    volatile LONG latest_y;
    DWORD down_time_ms;
    bool running;
    bool left_down;
};

/* WH_MOUSE_LL does not pass a user pointer, so keep the single active instance here. */
static snap_input *volatile g_active_input = NULL;

uint64_t snap_monotonic_ms(void) {
    return (uint64_t)GetTickCount64();
}

static LRESULT CALLBACK low_level_mouse_proc(int nCode, WPARAM wParam, LPARAM lParam) {
    snap_input *in = g_active_input;
    if (nCode == HC_ACTION && in && InterlockedCompareExchange(&in->running_flag, 0, 0) != 0 && lParam) {
        const MSLLHOOKSTRUCT *ms = (const MSLLHOOKSTRUCT *)lParam;
        if (wParam == WM_LBUTTONDOWN) {
            in->left_down = true;
            in->down_time_ms = ms->time;
            InterlockedExchange(&in->move_pending, 0);
            if (in->target_hwnd) {
                /* Pack coordinates into LPARAM (signed 16-bit screen coords cover +-32767px). */
                LPARAM lp = MAKELPARAM((SHORT)ms->pt.x, (SHORT)ms->pt.y);
                PostMessageW(in->target_hwnd, in->msg_id, (WPARAM)SNAP_INPUT_MOUSE_DOWN, lp);
            }
        } else if (wParam == WM_MOUSEMOVE) {
            if (in->left_down) {
                /* Recover from missed WM_LBUTTONUP (e.g. UAC/Secure Desktop interruption). */
                int primary_vk = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
                if ((DWORD)(ms->time - in->down_time_ms) >= 100u &&
                    (GetAsyncKeyState(primary_vk) & 0x8000) == 0) {
                    in->left_down = false;
                    InterlockedExchange(&in->move_pending, 0);
                    if (in->target_hwnd) {
                        LPARAM lp = MAKELPARAM((SHORT)ms->pt.x, (SHORT)ms->pt.y);
                        PostMessageW(in->target_hwnd, in->msg_id, (WPARAM)SNAP_INPUT_MOUSE_UP, lp);
                    }
                } else if (in->target_hwnd) {
                    InterlockedExchange(&in->latest_x, ms->pt.x);
                    InterlockedExchange(&in->latest_y, ms->pt.y);
                    if (InterlockedCompareExchange(&in->move_pending, 1, 0) == 0) {
                        PostMessageW(in->target_hwnd, in->msg_id, (WPARAM)SNAP_INPUT_MOUSE_DRAGGED, 0);
                    }
                }
            }
        } else if (wParam == WM_LBUTTONUP) {
            if (in->left_down) {
                in->left_down = false;
                InterlockedExchange(&in->move_pending, 0);
                if (in->target_hwnd) {
                    LPARAM lp = MAKELPARAM((SHORT)ms->pt.x, (SHORT)ms->pt.y);
                    PostMessageW(in->target_hwnd, in->msg_id, (WPARAM)SNAP_INPUT_MOUSE_UP, lp);
                }
            }
        }
    }
    return CallNextHookEx(NULL, nCode, wParam, lParam);
}

static DWORD WINAPI hook_thread_proc(LPVOID param) {
    snap_input *in = (snap_input *)param;
    MSG msg;
    /* Force message queue creation before signaling ready_event. */
    PeekMessageW(&msg, NULL, WM_USER, WM_USER, PM_NOREMOVE);

    int primary_vk = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
    in->left_down = (GetAsyncKeyState(primary_vk) & 0x8000) != 0;
    in->down_time_ms = GetTickCount();
    g_active_input = in;

    in->hook = SetWindowsHookExW(WH_MOUSE_LL, low_level_mouse_proc, GetModuleHandleW(NULL), 0);
    if (!in->hook) {
        g_active_input = NULL;
        in->left_down = false;
        InterlockedExchange(&in->start_ok, 0);
        SetEvent(in->ready_event);
        return 1;
    }

    InterlockedExchange(&in->running_flag, 1);
    InterlockedExchange(&in->start_ok, 1);
    SetEvent(in->ready_event);

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    InterlockedExchange(&in->running_flag, 0);
    if (in->hook) {
        UnhookWindowsHookEx(in->hook);
        in->hook = NULL;
    }
    in->left_down = false;
    if (g_active_input == in) {
        g_active_input = NULL;
    }
    return 0;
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
    if (g_active_input != NULL && g_active_input != in) return false;

    InterlockedExchange(&in->start_ok, 0);
    InterlockedExchange(&in->running_flag, 0);
    InterlockedExchange(&in->move_pending, 0);

    in->ready_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!in->ready_event) return false;

    in->thread = CreateThread(NULL, 0, hook_thread_proc, in, 0, &in->thread_id);
    if (!in->thread) {
        CloseHandle(in->ready_event);
        in->ready_event = NULL;
        return false;
    }

    WaitForSingleObject(in->ready_event, INFINITE);
    CloseHandle(in->ready_event);
    in->ready_event = NULL;

    if (InterlockedCompareExchange(&in->start_ok, 0, 0) == 0) {
        WaitForSingleObject(in->thread, 3000);
        CloseHandle(in->thread);
        in->thread = NULL;
        in->thread_id = 0;
        return false;
    }

    in->running = true;
    return true;
}

void snap_input_stop(snap_input *in) {
    if (!in) return;
    in->running = false;
    InterlockedExchange(&in->running_flag, 0);
    InterlockedExchange(&in->move_pending, 0);
    if (in->thread) {
        PostThreadMessageW(in->thread_id, WM_QUIT, 0, 0);
        WaitForSingleObject(in->thread, 3000);
        CloseHandle(in->thread);
        in->thread = NULL;
        in->thread_id = 0;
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
    snap_point pt;
    if (kind == SNAP_INPUT_MOUSE_DRAGGED) {
        InterlockedExchange(&in->move_pending, 0);
        LONG x = InterlockedCompareExchange(&in->latest_x, 0, 0);
        LONG y = InterlockedCompareExchange(&in->latest_y, 0, 0);
        pt.x = (double)x;
        pt.y = (double)y;
    } else {
        pt.x = (double)(SHORT)LOWORD(lParam);
        pt.y = (double)(SHORT)HIWORD(lParam);
    }
    in->cb(kind, pt, snap_monotonic_ms(), in->user);
}
