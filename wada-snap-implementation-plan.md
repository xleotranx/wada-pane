# Wada Snap implementation plan

**Baseline** · [`xleotranx/wada-c` at `d75420c`](https://github.com/xleotranx/wada-c/commit/d75420cbe639dead5bb448b6e2b24dfc1a08a460)  
**Working name** · Wada Snap  
**Initial target** · Apple silicon, macOS 14 Sonoma and later, direct-download application  
**Status** · Based on a review of the repository and product reference. The first milestone verifies the integration on a Mac.

## 1. Product scope

Build a menu-bar utility with an original interface that arranges windows from other applications. A genuine window drag reveals a layout tray. Hovering over a zone previews the destination on the display under the pointer. Releasing over a valid zone moves and resizes the same window. Closing Settings leaves the utility running.

| Experience | First usable build | First public release |
| --- | --- | --- |
| Snap | Fill the usable screen or snap to either half. Preview the destination and apply on release. | Same behavior across supported displays, with clear feedback when a window can only be partly arranged. |
| Layout editor | Built-in Fill and Split presets. | Create, duplicate, rename, reorder, and delete custom layouts on a 12 × 12 grid. Drag and resize zones or edit them with the keyboard. |
| Layout tray | One row of preset thumbnails and a highlighted destination. | Adjustable vertical placement and ordered stacks, with a short hover delay to bring a rear layout forward. |
| Window groups | — | Save and restore a named arrangement of eligible windows in the currently visible desktop context. Show windows that could not be safely restored. |
| Menu bar | Pause or resume, open Settings, check permissions, and quit. | Add save and restore group actions, launch at login, and configuration import/export. |
| Local data | Preferences and layouts survive relaunch. | Versioned configuration file for layouts and tray preferences. Saved groups remain local to the Mac. |

Fill means a window fills the available work area while keeping the menu bar and Dock available according to the display's settings. The release has no dependency on an account or server. Closed-app relaunch, automated Space switching, Windows and Linux snapping, and compatibility with the PaneSnap configuration format are outside this release. The [PaneSnap site](https://panesnap.com/) is the workflow reference.

## 2. Integration with the Wada repository

| Existing implementation | Plan |
| --- | --- |
| [`CMakeLists.txt`](https://github.com/xleotranx/wada-c/blob/d75420cbe639dead5bb448b6e2b24dfc1a08a460/CMakeLists.txt) already configures Objective-C and Cocoa on Apple platforms. Its `wada_shell` library compiles the CUI amalgamation. | Add an opt-in `WADA_BUILD_SNAP` macOS target, `wada_snap`, producing `Wada Snap.app`. Link the existing CUI object through `wada_shell` and add ApplicationServices and CoreGraphics on the new target. Add ServiceManagement when login support lands. |
| [`vendor/cui/cui.h`](https://github.com/xleotranx/wada-c/blob/d75420cbe639dead5bb448b6e2b24dfc1a08a460/vendor/cui/cui.h) exposes the CUI 1.4.0 context, input, frame, canvas, draw-data, and software-renderer APIs. | Embed those APIs in custom AppKit views and panels. Use the checked-in CUI version for the launch prototype and release unless a verified issue requires an upgrade. |
| [`wada_app.c`](https://github.com/xleotranx/wada-c/blob/d75420cbe639dead5bb448b6e2b24dfc1a08a460/src/shell/wada_app.c) creates a window through `cui_app_create` and drives `cui_app_frame`. [`wada_product.h`](https://github.com/xleotranx/wada-c/blob/d75420cbe639dead5bb448b6e2b24dfc1a08a460/src/shell/wada_product.h) defines a screen whose scope ends on product switch. | Use a separate AppKit entry point and an application-lifetime controller with its own Wada root scope. Settings is a view of that controller. The current `wada` binary continues to ship Notes and Learning through its existing entry point. |
| [`wada_boot.c`](https://github.com/xleotranx/wada-c/blob/d75420cbe639dead5bb448b6e2b24dfc1a08a460/src/shell/wada_boot.c) resolves `WADA_DATA_DIR`, then `LOCALAPPDATA`, then a relative directory. [`wada_instance.c`](https://github.com/xleotranx/wada-c/blob/d75420cbe639dead5bb448b6e2b24dfc1a08a460/src/shell/wada_instance.c) already uses `flock` on POSIX. | Resolve the native Application Support directory in the new host. Acquire the Wada instance lock before opening the database. Use a separate Snap data directory, and a dedicated test override so existing Wada databases are never selected by accident. |
| [`wada_iface.h`](https://github.com/xleotranx/wada-c/blob/d75420cbe639dead5bb448b6e2b24dfc1a08a460/src/core/wada_iface.h) defines store ABI 3. [`wada_records.h`](https://github.com/xleotranx/wada-c/blob/d75420cbe639dead5bb448b6e2b24dfc1a08a460/src/core/wada_records.h) provides prefix-scoped CRUD and IDs. | Use the linked SQLite provider through its existing ABI. Reuse Wada settings for small preferences and records for routine CRUD. Use one provider transaction for related writes. |
| [`wada_i18n.h`](https://github.com/xleotranx/wada-c/blob/d75420cbe639dead5bb448b6e2b24dfc1a08a460/src/shell/wada_i18n.h) routes strings through `wada_tr` and `wada_trf`. The shell installs a system font fallback. | Use those string APIs for AppKit and CUI labels. Test English and Tiếng Việt, including user-supplied names and diacritics. Apply the existing font-fallback strategy to the embedded CUI view. |

Keep `wada_core` free of CUI and Apple frameworks. The existing `wada_boot_desc.setup` hook remains useful for foreground Wada products. For Snap, the AppKit host creates its Wada scope, registry, and bus directly. Register the store and any long-lived subscriptions with that scope. Keep pointer-motion events in the drag controller. Use the Wada bus for discrete changes such as a saved layout or changed permission. Dispatch those changes on the main thread after state has been updated.

### Proposed files and ownership

| Path | Responsibility |
| --- | --- |
| `src/snap/snap_layout.c` and `.h` | Pure C grid validation, defaults, normalized geometry, gaps, target selection, and display-frame conversion helpers that can be tested without AppKit. |
| `src/snap/snap_drag.c` and `.h` | Pure C drag state machine and release rules. Takes events, timestamps, and snapshots. Produces overlay and snap intents. |
| `src/snap/snap_group.c` and `.h` | Pure C restore planning and matching against a supplied window inventory. Platform code performs the actual window operations. |
| `src/snap/macos/main.m`, `snap_agent.m`, `Info.plist.in` | Menus, application lifecycle, scope ownership, permission UI, display and Space notifications, and application bundle identity. |
| `src/snap/macos/snap_windows.m` and `snap_input.m` | Accessibility window resolution and writes, event source, window inventory, and coordinate adaptation. Own and release Apple framework objects. |
| `src/snap/macos/snap_cui_view.m`, `snap_overlay.m`, `snap_settings.m` | Embedded CUI rendering, click-through panels, editable Settings, and native file dialogs. Share the layout model and tray placement calculations. |
| `src/snap/macos/snap_storage.m` | Data directory bootstrap, provider transactions, bounded JSON codec, and import/export. Foundation can parse JSON at this boundary. |
| `tests/test_snap_layout.c`, `tests/test_snap_drag.c`, `tests/test_snap_group.c` | Portable tests with deterministic points, windows, timestamps, and displays. |
| `tests/test_snap_storage.m` and macOS acceptance checklist | Temporary database and malformed import tests, plus reproducible GUI checks on a Mac. |

Keep these boundaries as responsibilities. Combine small files if an implementation has only a few related functions.

## 3. App lifecycle, permissions, and rendering

1. Start as a menu-bar agent using AppKit and `LSUIElement`. Set a stable bundle ID under the owner's namespace before testing signed builds. Create an `NSStatusItem` with a native menu. Open Settings on demand and front it only in response to an explicit user action. Closing Settings releases its view and stops its redraw schedule.
2. Resolve `~/Library/Application Support/Wada Snap` through the system directory API, create it with user-only access, acquire its instance lock, and load data on a serial storage queue. The process holds a read-only in-memory configuration snapshot on the main thread. If loading fails, keep the menu and diagnostics available with snapping paused. Use an explicit Snap-only override such as `WADA_SNAP_DATA_DIR` for test fixtures and local builds.
3. Check Accessibility trust without prompting at launch. The menu and Settings show the current status and an explicit permission action. Recheck upon returning from System Settings, before enabling monitoring, and after permission-related failure. Benchmark a listen-only, session-level Core Graphics tap for mouse down, drag, and up. Verify actual delivery and Input Monitoring requirements separately from Accessibility on supported macOS versions. If delivery is unavailable, expose the reason and offer a retry after the user enables the required access. Pause and quit remove the event source.
4. Start with an AppKit `NSView` hosting its own `cui_ctx` and reusable software framebuffer. Pass viewport points and the view's backing scale to CUI. Feed mouse, scroll, keyboard, focus, and committed text input into Settings. Use AppKit's text-input handling or native text fields for editable names if the view fails IME or VoiceOver checks. Implement clipboard and cursor handling as needed. Start and end a CUI frame on the main thread. Schedule frames on changes or CUI's next requested wakeup.
5. Display the tray in a floating, borderless, nonactivating AppKit panel that ignores mouse events and never becomes key. Compute hover from the global pointer and the same tile geometry used to draw the tray. For the destination outline, start with a lightweight AppKit view above the desktop. Verify transparent compositing for the vendored CUI software output early. If the framebuffer cannot produce the required alpha, use an intentionally opaque CUI tray and a native translucent destination outline. Keep panels reusable, invisible outside active drag or explicit placement preview, and scoped to the relevant display.
6. During shutdown, invalidate drag and restore requests, stop input delivery and observers, hide panels, and release captured windows and render resources. Drain pending storage work before closing the provider and releasing the lock. Cancel the current drag when the user pauses, permission is lost, the input source stops, the Mac sleeps, display topology changes, a Space changes, or the target window disappears.

Native integration references. [AppKit status items](https://developer.apple.com/documentation/appkit/nsstatusitem) · [CUI embedding](https://github.com/yappologistic/CUI/blob/v1.4.0/docs/integration.md) · [Accessibility trust](https://developer.apple.com/documentation/applicationservices/1459186-axisprocesstrustedwithoptions) · [Quartz event taps](https://developer.apple.com/documentation/coregraphics/cgevent/tapcreate(tap:place:options:eventsofinterest:callback:userinfo:)) · [Mouse-transparent windows](https://developer.apple.com/documentation/appkit/nswindow/ignoresmouseevents).

## 4. Drag-to-snap behavior

| State or event | Behavior |
| --- | --- |
| Mouse down | Record position, window candidate, and drag generation. Resolve the window under the pointer using Accessibility hit-testing and role/ancestor checks. Require a standard, movable, resizable window. Exclude the Snap process, sheets, dialogs, minimized windows, and native full-screen windows. An unclear candidate leaves the drag unarmed. |
| Drag starts | Require a small pointer movement and actual window-origin movement with a materially stable size before showing the tray. Confirm the candidate still refers to the same window. This gates out clicking, selecting content, dragging a browser tab, and resizing a window in place. |
| Confirmed drag | Use the display containing the pointer. Show the tray and highlight the zone under the pointer. Clear the highlight over gaps. Crossing to another display clears hover and stack dwell, relocates the tray, and computes new geometry. |
| Mouse up | Freeze the destination shown for release. Snap only if the final hit test agrees with the highlighted zone using the same display and layout snapshot. Hide panels immediately. Queue one window operation after the native drag has ended, then verify that the window is still eligible. Releasing outside or before a confirmed drag performs no window operation. |
| Cancellation | Invalidate the generation, clear timers and overlay state, and discard pending work for that drag. Use an input timeout to recover if a mouse-up was missed. Returning from suspension begins in idle. |

### Coordinates and window writes

- Keep layout zones in integer grid units with a top-left origin. Convert each zone to a rectangle in the target screen's current `NSScreen.visibleFrame`. Compute neighboring edges from the same grid boundaries and round consistently. Clamp configured gaps within the zone and reject a collapsed target. Display selection uses the pointer's position in the full display frame. Dragging into the menu bar or Dock never expands the usable snap area.
- Normalize AppKit and Accessibility coordinate systems at the platform adapter. Calibrate conversions against known window frames on the primary and secondary displays, including negative screen origins and a display arranged above the primary. Use screen points for geometry and backing scale only for rendering.
- Observe or sample the candidate's frame only while an armed drag needs confirmation. Coalesce motion samples, preserve down and up order, and keep the event callback short. Run potentially blocking AX reads and writes on a serial worker with bounded messaging timeouts. Associate results with the drag generation and apply UI changes on the main thread. After a newer drag starts, stale results cannot change its panels or initiate more writes.
- Before applying a snap, read the original frame and check the window accepts changes to position and size. Validate the position/size write order during the Mac spike using cross-display moves and minimum-size windows. Read back the result. If the app clamps to a different frame, report that outcome instead of retrying indefinitely. If a write partially succeeds and the operation still owns the same window, attempt one restoration to the original frame and verify the actual result. Show a localized failure when restoration is incomplete.
- Tune the activation distance and any bounded sampling interval on the Mac. Test with macOS built-in tiling enabled where available and document any conflicting gestures. Keep ordinary title-bar drags unchanged until a valid drop. Measure the delay from first native movement to confirmation, confirmation to first preview, and mouse-up to the settled frame. Keep window contents and raw pointer histories out of those measurements.

Platform references. [Accessibility window attributes and writes](https://developer.apple.com/documentation/applicationservices/axuielement_h) · [Usable screen geometry](https://developer.apple.com/documentation/appkit/nsscreen/visibleframe) · [Space change notification](https://developer.apple.com/documentation/appkit/nsworkspace/activespacedidchangenotification).

## 5. Layout editor and tray behavior

- Ship stable IDs for **Fill** and **Split**. Fill covers the entire grid. Split has two equal columns. Built-ins are read-only and users can duplicate either to make an editable layout. Represent a zone as an ID and four integers `x`, `y`, `width`, and `height`. Require positive area, bounds within the grid, unique IDs, and no overlaps between zone interiors. Allow shared edges and empty grid cells.
- In Settings, let users add, select, delete, and move zones, and resize from the lower-right handle with a fixed origin. Provide labeled numeric controls for the same operations. Show a temporary draft during a gesture, flag invalid moves, and commit a valid final change. Apply the persisted result immediately to the Settings preview and to the next drag. Publish data changes at a frame boundary so an active drag keeps predictable hit targets.
- Use ordered stack membership and a per-stack layout order. Allow users to move stacks and to reorder or move a layout within the tray, including by keyboard. Keep one front layout per stack. A rear layout comes forward after an initial 500 ms dwell during dragging. The dwell restarts whenever the pointer leaves the thumbnail, moves to a different rear layout, or crosses a display. A drag's temporary front selection lasts for that drag only. Persistent ordering changes happen in Settings.
- Store tray height as a bounded fraction of the usable work area. Clamp the rendered tray to the current display and keep stack controls usable on small screens. Show the live desktop placement while editing when snapping is idle. Close that preview when Settings closes or a real drag starts. Settings and the desktop use the same placement calculation.
- Use a distinct visual design for layouts, tiles, selection, and tray styling. Keep color and shape cues for selected and invalid states, support light and dark appearances, and expose accessible names and actions for editor controls. Verify keyboard-only create, edit, reorder, and delete plus a VoiceOver pass. Use native controls or an explicit AppKit accessibility representation for controls that the CUI canvas cannot expose.

## 6. Save and restore window groups

**Capture.** The user names a group and saves the eligible windows currently visible in the desktop context. Enumerate on-screen standard windows across attached displays and correlate them with accessible windows. Filter hidden, minimized, full-screen, utility, and Snap windows. Validate how the inventory behaves with “Displays have separate Spaces” both enabled and disabled. During correlation, require an unambiguous join using public data such as ownership and bounds. Treat a name/title as optional corroboration, since availability varies with permissions. Never guess when candidates overlap and cannot be distinguished. Show how many windows were captured or skipped.

**Record.** Keep app bundle ID, role, normalized frame relative to the saved display's usable area, and a local display identifier or descriptor. Use a stable AX window identifier when available. For same-app disambiguation, store a locally salted digest of an exact title as an optional hint. Plain document titles and paths stay out of persistence, exports, and diagnostics. Treat session-only process and window IDs as transient. Validate title and display matching across app relaunches, resolution changes, and reconnecting an external screen.

**Restore.** Refresh the live inventory and build the full match plan before moving any window. Restrict candidates to the same app bundle and compatible role. Prefer a unique validated identifier, then a unique exact title hint. Use the single-window fallback only when the saved group and current inventory each contain exactly one eligible window for that app and no stronger identifier conflicts. Reserve every matched live window once. Skip missing and ambiguous windows. If their display is gone, map matched windows to the primary display using normalized positions and clamp them to its usable bounds. Keep the user's current Space and foreground app. Process window updates serially, stop queuing writes if the user pauses or the Space changes, and summarize moved, skipped, and failed windows. Successful moves remain applied after an unrelated window fails.

Group release gate. Restore two visually similar windows from one app without swapping them, then rename or close one and verify the ambiguous or missing entry is skipped without moving the wrong window.

## 7. Storage and configuration transfer

Use `wada.db` in the Snap application directory. Reuse Wada's store ABI and provider backups. Give each Snap payload a version independently of SQLite's schema version. Start with the following keys and data contracts.

| Key | Payload |
| --- | --- |
| `settings/snap/paused`, `settings/snap/theme`, `settings/snap/lang` | Small user preferences through `wada_settings`. Report launch-at-login status from the OS. |
| `snap/layout/<id>` | Versioned layout record with name and zones. Built-in layouts live in code. Persist user-created layouts only. |
| `snap/tray/config` | Versioned document for stack order, layout IDs within stacks, visible stack count, and vertical placement. Resolve built-in and user layout IDs using the same rules. |
| `snap/group/<id>` | Versioned local group record with window match data, normalized geometry, and display descriptors. |
| `snap/local/group-salt` | Random per-install salt for local title hints. Excluded from configuration transfer. |

- Own all database handles on the serial storage queue. Wada's SQLite provider can run backups at open and has a 5-second busy timeout. Return validated, owned snapshots to the main thread. Publish a change only after its transaction commits. Reuse per-record helpers for independent updates. Deletion that changes tray references, reorder operations that span records, and configuration import use one explicit transaction. [SQLite provider source](https://github.com/xleotranx/wada-c/blob/d75420cbe639dead5bb448b6e2b24dfc1a08a460/src/providers/sqlite/wada_store_sqlite.c)
- Before shipping multi-record writes, cover commit failure. The baseline SQLite provider frees the transaction handle after a commit attempt. Verify an interrupted or failed commit cannot leave the connection in a pending transaction. If necessary, add rollback inside the provider before it frees the handle, with a focused failure-path regression test and the existing ABI. Avoid calling rollback on a consumed handle.
- Use a versioned JSON document, `wada-snap-config.json`, with a format identifier, version, custom layouts, and tray configuration. Load through `NSOpenPanel` and export through `NSSavePanel`. Bound the input file size, object counts, and string lengths before applying. Initial limits for testing are 1 MiB per file, 128 layouts, 144 zones per layout, and 128 UTF-8 bytes per name. Validate every grid and reference, reject unknown versions and duplicate IDs, and show a summary before replacing the saved layout/tray configuration. Apply the replacement atomically. Write exports atomically and leave any existing settings untouched on a failed import.
- If stored data has an unknown format version, preserve it and surface the incompatibility with enough detail to recover from a backup or supported export. Avoid decoding mixed-version records as defaults and writing over them. Use fixtures covering first launch, a prior format, corruption, and a failed transaction. Store only the local data the features require and keep logs free of titles, document paths, input streams, and group descriptors.

## 8. Implementation sequence

| PR | Scope | Completion gate |
| --- | --- | --- |
| 1. Mac feasibility spike | Capture baseline build and test results. Add a local bundle and native menu. Embed the vendored CUI core. Observe a real drag in Finder and Safari, draw a preview, and write one half-screen target. Test two monitors and inspect permissions. | Reproduce one drag-to-snap workflow on macOS 14 and one newer supported version. Record the event API and permission matrix, AppKit focus behavior, frame conversion, CUI alpha behavior, AX apply order, and coexistence with system tiling. The build and architecture choices for PR 2 follow those results. |
| 2. Snapping MVP | Land the agent lifecycle, isolated store startup, permission states, drag state machine, reusable overlay panels, Fill and Split, and display switching. | End-to-end snap and cancellation work in the acceptance matrix. Pause, quit, permission revocation, and hot-plug leave no stale preview or queued snap. Existing Wada suites pass alongside the new C tests. |
| 3. Layouts and tray | Build CUI Settings with layout CRUD, keyboard and pointer editing, stack order and dwell, and adjustable tray position. Land versioned persistence and atomic import/export. | Restart and a configuration round trip reproduce the same tray order and targets. Invalid layout edits and malformed imports leave persisted data intact. Keyboard and VoiceOver checks pass. |
| 4. Window groups | Add inventory capture, deterministic matching, cross-display restore, and a localized result summary. | Same-app windows restore without swaps, unmatched windows are skipped, and Space and display changes are handled consistently. |
| 5. Release hardening | Add launch at login, diagnostics, localized onboarding, signed packaging, and direct-download smoke tests. Finalize support instructions and credits. | Every release checklist item below passes on the release candidate. Retest normal permission and upgrade behavior from an installed copy. |

**Critical path.** Complete PR 1 before expanding the UI. If passive input cannot reliably distinguish a real drag from a content drag, resolve that on a Mac before marking the main flow complete. A menu action to snap the focused window can assist debugging during the spike. The milestone still requires the genuine title-bar drag path.

## 9. Verification and release checklist

### Automated

| Area | Expected coverage |
| --- | --- |
| Geometry | Grid bounds, shared edges, overlaps, odd display dimensions, gaps, negative origins, and stable mapping between tray hit target and destination. |
| Drag state | Click, content drag, resize, valid drag, mouse-up outside a zone, display crossing, stack dwell, stale async results, cancellation, and a missed mouse-up. Inject a monotonic clock and fake window adapter. |
| Groups | Exact matching, duplicate-match rejection, same-app windows, missing or changed titles, unavailable displays, deterministic ties that result in skipping, and partial restores. |
| Storage | Defaults, restart, transaction rollback on failure, stale references, unknown versions, import limits, round trip, and isolated data directories. Test with the real Wada SQLite provider in a temporary directory. |
| Wada regressions | Run the repo's existing CTest suites on appropriate runners. Include the hidden-window host suite on a GUI-capable runner. Keep Windows builds of the existing `wada` target green and run portable Snap tests without AppKit. |

Run these commands from the repository root after the Snap target lands.

```bash
cmake -S . -B build/snap-debug \
  -DWADA_BUILD_SNAP=ON -DWADA_BUILD_TESTS=ON \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0
cmake --build build/snap-debug --parallel
ctest --test-dir build/snap-debug --output-on-failure
open "build/snap-debug/Wada Snap.app"
```

### Mac acceptance matrix

| Scenario | Pass condition |
| --- | --- |
| Clean install, Accessibility denied then granted | Opens in menu bar; Settings explains state; no snap while denied. Grant and return to activate. Verify any Input Monitoring prompt under the event mode used by the build. |
| Finder, Safari, and an Electron app | A genuine window move shows the tray; ordinary clicks, text selection, tab dragging, and resize stay native. Test a custom title bar and document unsupported cases. |
| Click-through overlay and cancellation | Dragging never activates Snap or steals keyboard focus. Drop outside, pause, switch Space, or quit and the overlay disappears with no unexpected movement. |
| Two mixed-scale displays, above and left of primary | Tray follows the pointer without jumping, preview and final destination agree, and the window respects the target Dock and menu bar. Test unplug while dragging and while restoring. |
| System tiling and minimum-size windows | Ordinary native tiling still works. A valid Snap target settles predictably, and windows that constrain their size produce a clear outcome. |
| Idle and performance | Settings closed and no drag means no continuous redraw, and idle CPU stays below 1% over 60 seconds on the reference Mac. Target p95 preview latency under 100 ms from confirmed drag and p95 settled snap under 250 ms for responsive test apps. Record actual measurements with the Mac and OS used. |
| Persistence and recovery | Restart restores settings. A second launch exits cleanly or activates the existing instance. Storage and permissions failures are diagnosable. Empty, corrupt, oversized, or newer interchange files cannot replace a good configuration. |
| Window groups and Spaces | Capture only eligible visible windows. A different Space cancels active work. Save and restore same-app windows and verify the partial restore report. |
| Accessibility and localization | Native menu, permissions, editor, and restore summary are navigable. VoiceOver announces names and actions. Keyboard-only operations succeed. English and Tiếng Việt render without missing glyphs. |

Use an arm64 Mac runner for build, bundle inspection, and automated tests. Use an interactive Mac session for cross-application permissions, overlays, Spaces, and physical dual-display checks. Baseline the existing macOS targets before attributing a failure to Snap.

### Distribution

- Add an opt-in login item using `SMAppService.mainApp`. Reflect actual system status in Settings, including when approval is pending. Test enable, reboot or login, disable, and approval changes from System Settings. [Apple Service Management](https://developer.apple.com/documentation/servicemanagement/smappservice)
- Provide a diagnostic action or `--doctor` mode for Snap that reports version, OS, architecture, permission and event-source status, display count, and storage schema. Make diagnostic storage probes against a temporary database. Running diagnostics should not start input monitoring or move windows.
- Sign the bundle with Developer ID and hardened runtime, submit for notarization, staple the ticket to the app, package it for download, and verify Gatekeeper on a downloaded copy. Keep the bundle ID and signing identity consistent across updates and test the upgrade from a signed earlier build. [Apple notarization guide](https://developer.apple.com/documentation/security/notarizing-macos-software-before-distribution)
- Confirm the intended Wada redistribution license with the repository owner and ship the applicable CUI, fonts, and SQLite notices. Publish macOS requirements, how to grant or revoke permissions, known app-specific limitations, and how to export or restore configuration.

**Release is complete when** a clean install can grant permission, snap across two displays, build and reuse a custom layout, restore a saved group predictably, and transfer layout configuration. macOS-specific behavior remains a planned verification step until it passes on the signed release candidate.
