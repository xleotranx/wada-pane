#import <Cocoa/Cocoa.h>
#import <sys/utsname.h>

#import "snap_agent.h"
#import "snap_input.h"
#import "snap_settings.h"
#import "snap_storage.h"
#import "snap_windows.h"

#include "snap_i18n.h"
#include "wada.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef WADA_SNAP_VERSION_STRING
#define WADA_SNAP_VERSION_STRING WADA_VERSION_STRING
#endif

static int run_doctor(void) {
    @autoreleasepool {
        NSOperatingSystemVersion os = [[NSProcessInfo processInfo] operatingSystemVersion];
        struct utsname un;
        uname(&un);

        snap_display displays[SNAP_MAX_DISPLAYS];
        int dc = snap_displays_query(displays);

        uint32_t schema = 0;
        wada_err err;
        wada_err_clear(&err);
        wada_status probe = snap_storage_doctor_probe(&schema, &err);

        char data_dir[512] = {0};
        snap_storage_resolve_dir(data_dir, sizeof data_dir, NULL);

        printf("Wada Snap %s (--doctor)\n", WADA_SNAP_VERSION_STRING);
        printf("OS: macOS %ld.%ld.%ld (%s)\n",
               (long)os.majorVersion, (long)os.minorVersion, (long)os.patchVersion, un.machine);
        printf("Accessibility trusted: %s\n", snap_ax_is_trusted(false) ? "yes" : "no");
        printf("Input Monitoring access: %s\n", snap_input_has_listen_access() ? "yes" : "no");
        printf("Displays detected: %d\n", dc);
        printf("Data directory: %s\n", data_dir);
        if (probe == WADA_OK) {
            printf("Storage probe (temp DB): OK (schema v%u)\n", schema);
            return 0;
        } else {
            printf("Storage probe (temp DB): FAILED (%s)\n", wada_err_msg(&err));
            return 1;
        }
    }
}

int main(int argc, const char *argv[]) {
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--doctor") == 0) {
            return run_doctor();
        }
        if (strcmp(argv[i], "--a11y-probe") == 0) {
            @autoreleasepool {
                wada_scope *sc = wada_scope_create(NULL, "a11y");
                snap_i18n_register(sc);
                int presses[8] = {0};
                int pressCount = 0;
                if (i + 1 < argc) {
                    const char *list = argv[i + 1];
                    while (*list && pressCount < 8) {
                        presses[pressCount++] = atoi(list);
                        const char *comma = strchr(list, ',');
                        if (!comma) break;
                        list = comma + 1;
                    }
                }
                int screen = (i + 2 < argc) ? atoi(argv[i + 2]) : 0;
                snap_settings_a11y_probe(presses, pressCount, screen);
                wada_scope_destroy(sc);
            }
            return 0;
        }
        if (strcmp(argv[i], "--render-screenshots") == 0 && i + 1 < argc) {
            @autoreleasepool {
                wada_scope *sc = wada_scope_create(NULL, "shots");
                snap_i18n_register(sc);
                snap_settings_render_screenshots(argv[i + 1], NO);
                snap_settings_render_screenshots(argv[i + 1], YES);
                wada_scope_destroy(sc);
            }
            return 0;
        }
    }

    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
        SnapAgent *agent = [[SnapAgent alloc] init];
        app.delegate = agent;
        [app run];
    }
    return 0;
}
