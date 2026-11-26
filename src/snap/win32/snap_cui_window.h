/* Wada Snap (Windows) — Win32 HWND hosting a CUI context with software BGRA DIB rendering. */
#ifndef SNAP_CUI_WINDOW_H
#define SNAP_CUI_WINDOW_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cui.h>
#include <stdbool.h>

typedef void (*snap_cui_compose_fn)(cui_ctx *ui, void *user);
typedef void (*snap_cui_close_fn)(void *user);

typedef struct snap_cui_window snap_cui_window;

snap_cui_window *snap_cui_window_create(const char *title,
                                        int width,
                                        int height,
                                        int min_width,
                                        int min_height,
                                        bool light_theme,
                                        snap_cui_compose_fn compose,
                                        snap_cui_close_fn on_close,
                                        void *user);
void snap_cui_window_destroy(snap_cui_window *win);
void snap_cui_window_show(snap_cui_window *win);
void snap_cui_window_set_title(snap_cui_window *win, const char *title);
void snap_cui_window_set_light_theme(snap_cui_window *win, bool light_theme);
void snap_cui_window_request_redraw(snap_cui_window *win);
HWND snap_cui_window_hwnd(const snap_cui_window *win);

/* Optional cursor override during compose (pass NULL to use CUI's cursor). */
void snap_cui_set_cursor_override(LPCWSTR cursor_id);

#endif /* SNAP_CUI_WINDOW_H */
