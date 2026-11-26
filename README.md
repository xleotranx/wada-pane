# Wada Snap

A lightweight, native macOS menu-bar window snapping utility built in C99, Objective-C (AppKit/Accessibility), SQLite, and embedded [CUI 1.4.0](https://github.com/yappologistic/CUI).

## Features

- **Drag-to-Snap Overlay**: Drag a standard window toward the top of the screen and a frosted-glass layout tray appears on that display; move it around anywhere else and nothing gets in the way. Hovering a zone previews the destination; releasing snaps the window. Ordinary clicks, text selection, tab dragging, and window resizes stay native.
- **Screen-Shaped Layout Editor**: Arrange zones on a canvas shaped like your display — drag a numbered zone to move it or its lower-right corner to resize it, **Add zone** adds one, and the × on a hovered zone removes it. `Tab` cycles zones, arrows move the selected one, `Shift`+arrows resize it, `Delete` removes it. New layouts start from Full, Halves, Thirds, Main + Side, or Quarters (the **+** above the list). Built-in layouts are read-only; **Duplicate** makes an editable copy.
- **One-Window Settings**: The layouts in your tray are listed on the left, in the order they appear while you drag a window; the selected one is edited right beside the list. Drag a row to reorder, and use **+** to start a new layout from a template or bring back one you removed.
- **Global Keyboard Shortcuts & Undo**: Snap the focused window, move it to the next display, or undo the last snap from anywhere.
- **Local-First Storage & JSON Transfer**: Persists preferences, custom layouts, tray settings, and local groups in `~/Library/Application Support/Wada Snap/wada.db`. Export and import custom layouts and tray configuration via bounded versioned JSON (`wada-snap-config.json`).
- **Follows your Mac**: Light or dark and English or Tiếng Việt come from macOS — the system appearance, and the language in **System Settings → General → Language & Region** (per app under **Applications**). IME input (`NSTextInputClient`) is supported.
- **Accessible Settings**: the window publishes its controls (role, name, value, state) to macOS accessibility, and activating one replays a real click, so the settings can be read and operated without a mouse.

## Requirements

- Apple Silicon Mac (`arm64`)
- macOS 14 Sonoma or later
- Xcode Command Line Tools and CMake 3.16+ (to build from source)
- The [wada-c](https://github.com/xleotranx/wada-c) submodule (the shared core,
  SQLite provider, i18n, instance lock and vendored CUI live there):
  `git submodule update --init --recursive`. Pass `-DWADA_C_DIR=<path>` to use
  a checkout from somewhere else.

## Build & Run

```bash
git submodule update --init --recursive   # first checkout only
cmake -S . -B build/snap-debug \
  -DWADA_BUILD_SNAP=ON -DWADA_PANE_TESTS=ON \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0
cmake --build build/snap-debug --parallel
ctest --test-dir build/snap-debug --output-on-failure
open "build/snap-debug/Wada Snap.app"
```

### Release Packaging (ZIP & DMG)

```bash
./scripts/package-macos.sh
```

Produces `dist/Wada-Snap-0.1.0-arm64.zip` and `dist/Wada-Snap-0.1.0-arm64.dmg` (unsigned by default; set `SIGN_IDENTITY` and optionally `NOTARY_PROFILE` when signing with a Developer ID later).

## Permissions

Wada Snap requires macOS **Accessibility** permission to inspect and move windows from other applications, and **Input Monitoring** if macOS restricts passive event-tap delivery.

1. Launch **Wada Snap** (on first launch, Settings opens automatically if permissions are not yet granted).
2. Open **System Settings → Privacy & Security → Accessibility** and enable **Wada Snap**.
3. If prompted or if Event Monitor shows unavailable, also enable **Wada Snap** under **Privacy & Security → Input Monitoring**.
4. Return to Wada Snap. The warning in **Settings → General** clears on its own once access is granted.

To revoke permissions at any time, toggle Wada Snap off in System Settings. Pausing or quitting Wada Snap removes its global event tap immediately.

## Global Keyboard Shortcuts

Toggleable under **Settings → General → Keyboard Shortcuts**:

| Shortcut | Action |
| --- | --- |
| `Ctrl+Opt+Return` | Snap Focused Window (Fill) |
| `Ctrl+Opt+Left` / `Right` | Snap Focused Window (Left / Right Half) |
| `Ctrl+Opt+Up` / `Down` | Snap Focused Window (Top / Bottom Half) |
| `Ctrl+Opt+C` | Center Focused Window |
| `Ctrl+Opt+N` | Move Focused Window to Next Display |
| `Ctrl+Opt+Z` | Undo Last Snap |

## Diagnostics

Run `--doctor` without starting input monitoring or moving windows:

```bash
"./build/snap-debug/Wada Snap.app/Contents/MacOS/Wada Snap" --doctor
```

See the drag tray without dragging — move the pointer to the top of the screen to bring it up; it follows the mouse for hover and the drop target, needs no permissions, and runs beside an installed copy (quit it from **Tray Preview** in the menu bar, or `Ctrl+C`):

```bash
"./build/snap-debug/Wada Snap.app/Contents/MacOS/Wada Snap" --preview-tray
```

It uses your own layouts and tray when no other Wada Snap is running, and the built-in ones otherwise.

Override the local data directory for testing without touching your real database:

```bash
WADA_SNAP_DATA_DIR=/tmp/wada-snap-test open "build/snap-debug/Wada Snap.app"
```

## Known Limitations

- Windows with app-enforced minimum sizes or fixed aspect ratios may settle to a clamped frame; Wada Snap shows a brief toast when a window could only be partly arranged.
- Minimized, native full-screen, sheet/dialog, and off-Space windows are intentionally excluded from snapping and window-group capture.
- Unsigned local builds may require right-click → **Open** (or clearing quarantine) on first launch until Developer ID signing is added.

## Third-Party Notices

See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
