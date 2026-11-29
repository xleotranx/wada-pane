# Wada Snap

A lightweight, native window-snapping utility for **Windows 10 and 11**, written in C99 against Win32. Drag a window to the top of the screen, drop it on a layout, and it lands exactly where you want. No account, no telemetry, nothing uploaded.

The macOS app is **coming soon**: the source is in this repository and builds today, but there is no released macOS build yet. Watch the [releases page](https://github.com/xleotranx/wada-pane/releases) for the announcement.

Wada Snap lives in the notification area. It uses the platform's own window APIs, so ordinary clicks, text selection, tab dragging, and window resizes stay native.

[![CI](https://github.com/xleotranx/wada-pane/actions/workflows/ci.yml/badge.svg)](https://github.com/xleotranx/wada-pane/actions/workflows/ci.yml)

## Features

- **Drag-to-Snap Overlay**: Drag a standard window toward the top of the display and a frosted-glass layout tray appears; move it anywhere else and nothing gets in the way. Hovering a zone previews the destination; releasing snaps the window.
- **Screen-Shaped Layout Editor**: Arrange zones on a canvas shaped like your display — drag a numbered zone to move it, or its lower-right corner to resize it. **Add zone** adds one, the × on a hovered zone removes it. `Tab` cycles zones, arrows move the selected zone, `Shift`+arrows resize it, `Delete` removes it. New layouts start from Full, Halves, Thirds, Main + Side, or Quarters (the **+** above the list). Built-in layouts are read-only; **Duplicate** makes an editable copy.
- **One-Window Settings**: The layouts in your tray are listed on the left, in the order they appear while you drag; the selected one is edited right beside the list. Drag a row to reorder.
- **Global Keyboard Shortcuts & Undo**: Snap the focused window, move it to the next display, or undo the last snap from anywhere.
- **Local-First Storage**: Preferences, custom layouts, tray settings, and saved workspaces live in a local SQLite database. Export and import custom layouts and tray configuration as bounded, versioned JSON.
- **Follows your system**: Light or dark appearance and English or Tiếng Việt follow the OS — the system appearance and the system display language.
- **Accessible Settings** (macOS, in development): the window publishes its controls (role, name, value, state) to macOS accessibility, and activating one replays a real click, so the settings can be read and operated without a mouse.
- **Workspaces** (Windows): save the current arrangement of windows as a named workspace and restore it later, optionally relaunching the apps that were closed.

## Install

Download the latest Windows build from **[GitHub Releases](https://github.com/xleotranx/wada-pane/releases/latest)**.

### Windows

Requires 64-bit Windows 10 or Windows 11. There is no installer: the ZIP contains a single portable executable.

1. Download `Wada-Snap-<version>-win64.zip` and extract it anywhere.
2. Run **Wada Snap.exe**.
3. If SmartScreen appears, choose **More info → Run anyway**.

Wada Snap needs no special permission on Windows. To snap windows owned by elevated ("Run as administrator") apps, start Wada Snap as administrator as well — Windows does not let a standard process move elevated windows.

### macOS — coming soon

There is no macOS build in this release. The source in [`src/snap/macos`](src/snap/macos) builds today (see [Build from Source](#build-from-source)); the app, its installer, and the permission prompt below will ship in a future update.

Once it ships, it will require an Apple Silicon Mac (arm64) running macOS 14 Sonoma or later.

## macOS Permissions (for when macOS ships)

The macOS build will require **Accessibility** permission to inspect and move windows from other applications, and **Input Monitoring** if macOS restricts passive event-tap delivery.

1. Launch **Wada Snap** (on first launch, Settings opens automatically if permissions are not yet granted).
2. Open **System Settings → Privacy & Security → Accessibility** and enable **Wada Snap**.
3. If prompted, also enable **Wada Snap** under **Privacy & Security → Input Monitoring**.
4. Return to Wada Snap. The warning in **Settings → General** clears on its own once access is granted.

To revoke permissions at any time, toggle Wada Snap off in System Settings. Pausing or quitting Wada Snap removes its global event tap immediately.

## Global Keyboard Shortcuts

Toggleable under **Settings → General → Keyboard Shortcuts**. Windows uses **Ctrl+Alt**; the macOS build will use **Ctrl+Opt** when it ships.

| Shortcut | Action |
| --- | --- |
| `Ctrl+Alt+Enter` | Snap Focused Window (Fill) |
| `Ctrl+Alt+Left` / `Right` | Snap Focused Window (Left / Right Half) |
| `Ctrl+Alt+Up` / `Down` | Snap Focused Window (Top / Bottom Half) |
| `Ctrl+Alt+C` | Center Focused Window |
| `Ctrl+Alt+N` | Move Focused Window to Next Display |
| `Ctrl+Alt+Z` | Undo Last Snap |

When the macOS app ships, it will use `Ctrl+Opt` with the same keys.

## Build from Source

Windows, and the in-development macOS app, use CMake (3.16 or newer) and the shared platform in the [wada-c](https://github.com/xleotranx/wada-c) submodule:

```bash
git clone https://github.com/xleotranx/wada-pane.git
cd wada-pane
git submodule update --init --recursive
```

Pass `-DWADA_C_DIR=<path>` to build against a wada-c checkout from somewhere else.

### macOS (in development)

Requires Xcode Command Line Tools. This target builds today but is not shipped yet.

```bash
cmake -S . -B build/snap-debug \
  -DWADA_BUILD_SNAP=ON -DWADA_PANE_TESTS=ON \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0
cmake --build build/snap-debug --parallel
ctest --test-dir build/snap-debug --output-on-failure
open "build/snap-debug/Wada Snap.app"
```

### Windows

Requires [LLVM-MinGW](https://github.com/mstorsjo/llvm-mingw) (UCRT, x86_64) and Ninja on `PATH`.

```powershell
cmake -S . -B build/win-release -G Ninja -DCMAKE_C_COMPILER=clang `
  -DCMAKE_BUILD_TYPE=Release -DWADA_BUILD_SNAP=ON -DWADA_PANE_TESTS=ON
cmake --build build/win-release --parallel
ctest --test-dir build/win-release --output-on-failure
.\build\win-release\Wada Snap.exe
```

Or use the helper script, which uses a toolchain installed under `%LOCALAPPDATA%\Programs\wada-toolchain` when present:

```powershell
.\scripts\build-windows.ps1 -Config Release -Test
```

### Release Packaging

Windows (portable ZIP):

```powershell
Compress-Archive -Path "build/win-release/Wada Snap.exe","LICENSE" `
  -DestinationPath "Wada-Snap-0.3.0-win64.zip"
```

The Windows ZIP is built and published on tag pushes by the [release workflow](.github/workflows/release.yml).

macOS packaging stays ready for when that build ships (produces `dist/Wada-Snap-<version>-arm64.zip` and `.dmg`; unsigned by default, set `SIGN_IDENTITY` and optionally `NOTARY_PROFILE` to sign and notarize):

```bash
./scripts/package-macos.sh
```

## Data & Diagnostics

Local data lives in:

- macOS: `~/Library/Application Support/Wada Snap/wada.db` (when the macOS build ships)
- Windows: `%LOCALAPPDATA%\Wada Snap\wada.db`

Set `WADA_SNAP_DATA_DIR` to override the directory (useful for testing without touching your real database).

Both builds ship two diagnostic modes:

```bash
# macOS (in development)
"./build/snap-debug/Wada Snap.app/Contents/MacOS/Wada Snap" --doctor
"./build/snap-debug/Wada Snap.app/Contents/MacOS/Wada Snap" --preview-tray
```

```powershell
# Windows (run from a terminal to see --doctor output)
".\build\win-release\Wada Snap.exe" --doctor
".\build\win-release\Wada Snap.exe" --preview-tray
```

`--doctor` reports displays and probes storage without starting input monitoring or moving windows. `--preview-tray` shows the drag tray without a drag — it follows the pointer for hover and the drop target, needs no permissions, and runs beside an installed copy.

## Known Limitations

- Windows with app-enforced minimum sizes or fixed aspect ratios may settle to a clamped frame; Wada Snap shows a brief toast when a window could only be partly arranged.
- Minimized, full-screen, sheet/dialog, and off-Space windows are excluded from snapping on macOS; cloaked (virtual-desktop-hidden) windows are excluded on Windows.
- Windows builds are unsigned, so SmartScreen may ask for **More info → Run anyway** on first launch until code signing is added. macOS builds will also be unsigned when they ship.
- When it ships, the macOS app will be Apple Silicon only; there is no Intel or Universal build planned.

## Project Structure

| Path | Contents |
| --- | --- |
| `src/snap/` | Portable C99 core: layout grid, validation, drag state machine, restore planner |
| `src/snap/macos/` | AppKit/Accessibility app: agent, windows, input, overlay, settings, storage |
| `src/snap/win32/` | Win32 app: agent, windows, input, overlay, settings, storage |
| `tests/` | Portable and platform storage tests (run by CTest) |
| `third_party/wada-c` | Shared platform submodule: core, SQLite provider, i18n, instance lock, CUI |
| `index.html` | Landing page (published with GitHub Pages) |
| `scripts/` | Build and packaging helpers |

## Contributing

Bug reports and pull requests are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md) for build prerequisites, test expectations, and the review checklist. For security issues, follow [SECURITY.md](SECURITY.md) instead of opening a public issue.

## License

[MIT](LICENSE) © 2026 Wada Labs. Bundled third-party components and their licenses are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
