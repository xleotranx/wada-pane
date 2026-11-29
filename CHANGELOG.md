# Changelog

Notable changes, newest first. Wada Snap is pre-1.0, so a minor release may
still remove or reshape behaviour.

## [Unreleased]

The macOS app is in development and is not part of the current release. The
first macOS build will be announced on the releases page; the changes below are
already in the source and apply to it.

### Changed
- Settings is one window: the tray is a list on the left and the selected
  layout is edited beside it, with no separate editor screen to go into and
  back out of. One **+** above the list starts a layout from a template or
  brings back one you removed (it replaces New Layout and Add layout…). The
  tray preview picture is gone; the list shows the order and the editor shows
  the layout. The default window is 880×640; the minimum stays 720×600.
- Zones resize from one handle in the lower-right corner, keeping their
  top-left corner fixed; the rest of the zone moves it. Each zone shows its
  number. The four corner grips and orange edge highlights are gone.
- The tray appears only when a dragged window heads for the top of the screen
  (within 64pt of the tray), and hides again if you drag well back down
  (160pt). Moving a window around the middle no longer brings it up, and a
  release while it is hidden leaves the window where you dropped it. The
  Snapping pane now says so: "Drag a window to the top of the screen, then
  drop it on a layout."
- The layout editor always shows the 12×12 cells zones snap to, with the
  thirds and halves drawn a little stronger on top.
- Zones come only from **Add zone**: dragging empty grid space no longer
  draws one. A hovered (or selected) zone shows a × at its top-right that
  removes it, replacing the separate Delete zone button. The editor's cursor
  no longer flickers between hand and arrow over zone edges.
- Light/dark and English/Tiếng Việt follow macOS. The Theme and Language
  settings are gone; pick a per-app language in System Settings if needed.
- The menu bar is Undo Last Snap, Pause Snapping, Settings…, Quit. Settings…
  opens General while a permission is missing.
- Click a tray row to edit it. The pencil button and the zone count under each
  name are gone, and the remove button stays quiet until the row is hovered.
- Shortcut labels are short (Fill, Halves, Center, Next Display, Undo) under a
  **Keyboard Shortcuts** switch. Export and Import are two quiet buttons at the
  foot of General instead of an Advanced section.
- The drag tray draws zones straight on the glass: no box around each layout,
  and idle zones read as available instead of disabled.

### Removed
- Window Groups (Save, Restore and Delete in the menu bar). Saved groups stay
  in the database untouched.
- The Quick Snap submenu, which repeated the keyboard shortcuts.
- The Permissions… menu item; Settings… covers it.
- 86 unused translation strings left over from removed features.

### Fixed
- The tray and toasts had square bottom corners and a rectangular shadow under
  a rounded top. Both are now rounded all the way round.

## [0.3.0] - 2026-11-30

First public release: **Windows only**. The macOS app is in development and is
not part of this release. The shared platform now lives in the `wada-c`
submodule instead of being vendored in this repository.

### Added
- **Native Windows app** (Windows 10/11, x64): a drag-to-snap tray, screen-shaped
  layout editor, global keyboard shortcuts, undo, and JSON transfer, in a single
  portable executable with no installer and no permissions to grant. It follows
  the system light/dark theme and the system language (English or Tiếng Việt),
  and adds **Workspaces**: save the current arrangement of windows, restore it
  later, and optionally relaunch the apps that were closed.
- `--preview-tray`: the drag tray on screen without a drag, following the mouse
  for hover and the drop target. No permissions needed, so a fresh unsigned
  build can be checked straight away.

### Changed
- The shared platform (core, SQLite provider, i18n, instance lock, vendored CUI)
  moved to the [wada-c](https://github.com/xleotranx/wada-c) submodule. A build
  needs `git submodule update --init --recursive` once, or
  `-DWADA_C_DIR=<path>`.

### Fixed
- The tray now stops at the eight layouts the drag overlay can draw, with a
  notice instead of layouts that never appeared.
- Restoring a workspace no longer guesses between two windows with the same app
  and title, and now handles minimized windows and up to 256 windows instead of
  launching a second copy of an app.
- A click within 25 ms of a drop no longer cancels the pending snap.
- After a rear layout is brought forward by hovering its tab, the two layouts no
  longer swap back and forth under the pointer.
- Export, import, and reload no longer risk the stack or wipe live settings when
  a read fails.

## [0.2.0] - 2025-11-26

Settings is rebuilt around what happens when you drag a window: two panes
(Snapping and General) instead of four, sized so every control fits at the
minimum window size in both languages.

### Added
- **Snapping pane** with a live preview of the tray — the layouts, their order,
  the gap and the vertical position — and one sentence that explains the drag
  gesture.
- **Ordered layout list**: drag rows to reorder the tray.
- **Add layout…** menu, which lists every layout that is not in the tray. This
  is also how a built-in layout comes back after being removed.
- **Accessibility**: the settings window publishes its controls (role, label,
  value, state) to the accessibility system, and pressing one replays a real
  click. VoiceOver can operate the window, not just read it.
- **Keyboard editing** in the layout editor: `Tab` cycles zones, arrows move the
  selected zone, `Shift`+arrows resize it, `Delete` removes it.
- **Add zone** button for when dragging is not an option.
- `CHANGELOG.md` and a `v0.2.0` tag.

### Changed
- Layout editing happens on a screen-shaped canvas reached from the layout row:
  guides at thirds and halves, zones dragged directly, no numeric inspector.
- A new layout starts from a template (Full, Halves, Thirds, Main + Side,
  Quarters) chosen when you create it.
- Window Groups left Settings. The menu bar captures a group (auto-named
  `Workspace N`) and both restores and deletes saved groups.
- The tray is one ordered list of layouts. Grouping layouts into stacks is no
  longer part of the settings surface; existing multi-layout stacks are shown
  flattened, and the first edit saves them that way.

### Removed
- The tray stack manager — stacks, fronts, dwell timing, visible-stack count —
  and the `Stack Dwell`, `Visible Stacks` and `Vertical Position` sliders.
- The 12x12 numeric inspector (`X / Y / W / H` steppers, `z1` badges).
- The Quick Templates row, the `In Tray` toggle on the layout, the duplicate
  permission card, the `Launch at Login` status badge and the Backup & Transfer
  card (import/export moved under Advanced).
- The Window Groups pane.

### Fixed
- The default window no longer cuts a control in half, and the 720x600 minimum
  shows every label in English and Vietnamese.
- Built-in layouts are read-only and say so, with **Duplicate** as the primary
  action. Editing one no longer forks a copy behind your back.
- The tray preview draws a window on a grey desktop in light mode instead of
  white on white.
- Removing a layout from the tray no longer makes it unreachable.
