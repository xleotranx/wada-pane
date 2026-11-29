# Wada Snap

A lightweight, native window-snapping utility for **macOS** and **Windows**, written in C99 and Objective-C. Drag a window to the top of the screen, drop it on a layout, and it lands exactly where you want. No account, no telemetry, nothing uploaded.

Wada Snap lives in the menu bar (macOS) or notification area (Windows). It uses the platform's own window APIs — AppKit/Accessibility on macOS, Win32 on Windows — so ordinary clicks, text selection, tab dragging, and window resizes stay native.

[![CI](https://github.com/xleotranx/wada-pane/actions/workflows/ci.yml/badge.svg)](https://github.com/xleotranx/wada-pane/actions/workflows/ci.yml)

## Features

- **Drag-to-Snap Overlay**: Drag a standard window toward the top of the display and a frosted-glass layout tray appears; move it anywhere else and nothing gets in the way. Hovering a zone previews the destination; releasing snaps the window.
- **Screen-Shaped Layout Editor**: Arrange zones on a canvas shaped like your display — drag a numbered zone to move it, or its lower-right corner to resize it. **Add zone** adds one, the × on a hovered zone removes it. `Tab` cycles zones, arrows move the selected zone, `Shift`+arrows resize it, `Delete` removes it. New layouts start from Full, Halves, Thirds, Main + Side, or Quarters (the **+** above the list). Built-in layouts are read-only; **Duplicate** makes an editable copy.
- **One-Window Settings**: The layouts in your tray are listed on the left, in the order they appear while you drag; the selected one is edited right beside the list. Drag a row to reorder.
- **Global Keyboard Shortcuts & Undo**: Snap the focused window, move it to the next display, or undo the last snap from anywhere.
- **Local-First Storage**: Preferences, custom layouts, tray settings, and saved groups live in a local SQLite database. Export and import custom layouts and tray configuration as bounded, versioned JSON.
- **Follows your system**: Light or dark appearance and English or Tiếng Việt follow the OS — the system appearance and the system display language. On macOS, IME input is supported through `NSTextInputClient`.
- **Accessible Settings** (macOS): the window publishes its controls (role, name, value, state) to macOS accessibility, and activating one replays a real click, so the settings can be read and operated without a mouse.
- **Workspaces** (Windows): save the current arrangement of windows as a named workspace and restore it later, optionally relaunching the apps that were closed.

## Install

Download the latest build from **[GitHub Releases](https://github.com/xleotranx/wada-pane/releases/latest)**.

### macOS

Requires an Apple Silicon Mac (arm64) running macOS 14 Sonoma or later.

1. Download `Wada-Snap-<version>-arm64.dmg` (or the `.zip`).
2. Open the disk image and drag **Wada Snap** to **Applications**.
3. Launch it, then allow **Accessibility** when macOS asks (see [Permissions](#permissions)).

The current builds are unsigned, so macOS may ask you to right-click → **Open** the first time.

### Windows

Requires 64-bit Windows 10 or Windows 11. There is no installer: the ZIP contains a single portable executable.

1. Download `Wada-Snap-<version>-win64.zip` and extract it anywhere.
2. Run **Wada Snap.exe**.
3. If SmartScreen appears, choose **More info → Run anyway**.

Wada Snap needs no special permission on Windows. To snap windows owned by elevated ("Run as administrator") apps, start Wada Snap as administrator as well — Windows does not let a standard process move elevated windows.

## Permissions

On macOS, Wada Snap requires **Accessibility** permission to inspect and move windows from other applications, and **Input Monitoring** if macOS restricts passive event-tap delivery.

1. Launch **Wada Snap** (on first launch, Settings opens automatically if permissions are not yet granted).
2. Open **System Settings → Privacy & Security → Accessibility** and enable **Wada Snap**.
3. If prompted, also enable **Wada Snap** under **Privacy & Security → Input Monitoring**.
4. Return to Wada Snap. The warning in **Settings → General** clears on its own once access is granted.

To revoke permissions at any time, toggle Wada Snap off in System Settings. Pausing or quitting Wada Snap removes its global event tap immediately.

## Global Keyboard Shortcuts

Toggleable under **Settings → General → Keyboard Shortcuts**. On macOS the modifier is **Ctrl+Opt**; on Windows it is **Ctrl+Alt**.

| Shortcut | Action |
| --- | --- |
| `Ctrl+Opt+Return` / `Ctrl+Alt+Enter` | Snap Focused Window (Fill) |
| `Ctrl+Opt+Left` / `Right` | Snap Focused Window (Left / Right Half) |
| `Ctrl+Opt+Up` / `Down` | Snap Focused Window (Top / Bottom Half) |
| `Ctrl+Opt+C` / `Ctrl+Alt+C` | Center Focused Window |
| `Ctrl+Opt+N` / `Ctrl+Alt+N` | Move Focused Window to Next Display |
| `Ctrl+Opt+Z` / `Ctrl+Alt+Z` | Undo Last Snap |

## Build from Source

Both platforms use CMake (3.16 or newer) and the shared platform in the [wada-c](https://github.com/xleotranx/wada-c) submodule:

```bash
git clone https://github.com/xleotranx/wada-pane.git
cd wada-pane
git submodule update --init --recursive
```

Pass `-DWADA_C_DIR=<path>` to build against a wada-c checkout from somewhere else.

### macOS

Requires Xcode Command Line Tools.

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

macOS (produces `dist/Wada-Snap-<version>-arm64.zip` and `.dmg`; unsigned by default, set `SIGN_IDENTITY` and optionally `NOTARY_PROFILE` to sign and notarize):

```bash
./scripts/package-macos.sh
```

Windows (portable ZIP):

```powershell
Compress-Archive -Path "build/win-release/Wada Snap.exe","LICENSE" `
  -DestinationPath "Wada-Snap-0.3.0-win64.zip"
```

Both are automated on tag pushes by the [release workflow](.github/workflows/release.yml).

## Data & Diagnostics

Local data lives in:

- macOS: `~/Library/Application Support/Wada Snap/wada.db`
- Windows: `%LOCALAPPDATA%\Wada Snap\wada.db`

Set `WADA_SNAP_DATA_DIR` to override the directory (useful for testing without touching your real database).

Both builds ship two diagnostic modes:

```bash
# macOS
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
- Unsigned builds may require right-click → **Open** (macOS) or **More info → Run anyway** (Windows) on first launch until code signing is added.
- The macOS app is Apple Silicon only; there is no Intel or Universal build.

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
