#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>

#include "snap_agent.h"
#include "snap_preview.h"
#include "snap_storage.h"
#include "snap_windows.h"
#include "wada.h"

#include <stdio.h>
#include <string.h>

#ifndef WADA_SNAP_VERSION_STRING
#define WADA_SNAP_VERSION_STRING WADA_VERSION_STRING
#endif

static void enable_dpi_awareness(void) {
    typedef BOOL (WINAPI *SetProcessDpiAwarenessContextFn)(DPI_AWARENESS_CONTEXT);
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (u32) {
        SetProcessDpiAwarenessContextFn fn =
            (SetProcessDpiAwarenessContextFn)(void *)GetProcAddress(u32, "SetProcessDpiAwarenessContext");
        if (fn && fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) return;
    }
    SetProcessDPIAware();
}

static int run_doctor(void) {
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        FILE *ignored = NULL;
        freopen_s(&ignored, "CONOUT$", "w", stdout);
        freopen_s(&ignored, "CONOUT$", "w", stderr);
    }

    snap_display displays[SNAP_MAX_DISPLAYS];
    int dc = snap_displays_query(displays);

    uint32_t schema = 0;
    wada_err err;
    wada_err_clear(&err);
    wada_status probe = snap_storage_doctor_probe(&schema, &err);

    char data_dir[512] = {0};
    snap_storage_resolve_dir(data_dir, sizeof data_dir, NULL);

    printf("Wada Snap %s (--doctor)\n", WADA_SNAP_VERSION_STRING);
    printf("OS: Windows (Win32)\n");
    printf("Displays detected: %d\n", dc);
    for (int i = 0; i < dc; i++) {
        printf("  [%d] %s full=%.0fx%.0f visible=%.0fx%.0f scale=%.2f%s\n",
               i, displays[i].descriptor,
               displays[i].full_frame.w, displays[i].full_frame.h,
               displays[i].visible_frame.w, displays[i].visible_frame.h,
               displays[i].scale, displays[i].is_primary ? " (primary)" : "");
    }
    printf("Data directory: %s\n", data_dir);
    if (probe == WADA_OK) {
        printf("Storage probe (temp DB): OK (schema v%u)\n", schema);
        return 0;
    } else {
        printf("Storage probe (temp DB): FAILED (%s)\n", wada_err_msg(&err));
        return 1;
    }
}

int main(int argc, char *argv[]) {
    enable_dpi_awareness();
    HRESULT com_hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--doctor") == 0) {
            rc = run_doctor();
            goto done;
        }
        if (strcmp(argv[i], "--preview-tray") == 0) {
            if (AttachConsole(ATTACH_PARENT_PROCESS)) {
                FILE *ignored = NULL;
                freopen_s(&ignored, "CONOUT$", "w", stdout);
            }
            rc = snap_preview_tray_run();
            goto done;
        }
    }
    rc = snap_agent_run();
done:
    if (SUCCEEDED(com_hr)) CoUninitialize();
    return rc;
}
