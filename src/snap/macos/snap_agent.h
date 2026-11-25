/* Wada Snap — application-lifetime menu-bar agent controller. */
#ifndef SNAP_AGENT_H
#define SNAP_AGENT_H

#import <Cocoa/Cocoa.h>

#include "snap_group.h"
#include "snap_layout.h"
#include "snap_storage.h"
#include "wada.h"

typedef enum snap_login_status {
    SNAP_LOGIN_DISABLED = 0,
    SNAP_LOGIN_ENABLED = 1,
    SNAP_LOGIN_PENDING = 2
} snap_login_status;

@protocol SnapSettingsDataSource <NSObject>
- (const snap_storage_snapshot *)snapshot;
- (BOOL)isAccessibilityTrusted;
- (BOOL)hasInputMonitoringAccess;
- (BOOL)isEventMonitorRunning;
- (snap_login_status)loginItemStatus;
- (const char *)lastStatusMessage;
- (BOOL)isTrayPreviewVisible;
@optional
- (void)setPaused:(BOOL)paused;
- (void)setLightTheme:(BOOL)lightTheme;
- (void)setHotkeysEnabled:(BOOL)enabled;
- (void)setLanguageCode:(const char *)langCode;
- (void)setLoginItemEnabled:(BOOL)enabled;
- (void)requestAccessibilityPrompt;
- (void)openAccessibilitySettings;
- (void)openInputMonitoringSettings;
- (void)recheckPermissions;
- (BOOL)saveCustomLayout:(const snap_layout *)layout errorOut:(wada_err *)err;
- (BOOL)duplicateLayout:(const char *)srcId newName:(const char *)newName errorOut:(wada_err *)err;
- (BOOL)deleteLayout:(const char *)layoutId errorOut:(wada_err *)err;
- (BOOL)saveTrayConfig:(const snap_tray_config *)tray errorOut:(wada_err *)err;
- (void)updateTrayConfigDraft:(const snap_tray_config *)tray;
- (void)setTrayPreviewVisible:(BOOL)visible;
- (void)captureGroupWithName:(const char *)name;
- (void)restoreGroupWithId:(const char *)groupId;
- (void)deleteGroupWithId:(const char *)groupId;
- (void)exportConfigInteractive;
- (void)importConfigInteractive;
@end

@interface SnapAgent : NSObject <NSApplicationDelegate, SnapSettingsDataSource>

- (const snap_storage_snapshot *)snapshot;
- (BOOL)isAccessibilityTrusted;
- (BOOL)hasInputMonitoringAccess;
- (BOOL)isEventMonitorRunning;
- (snap_login_status)loginItemStatus;
- (const char *)lastStatusMessage;

/* User actions invoked by menu bar or Settings */
- (void)setPaused:(BOOL)paused;
- (void)setLightTheme:(BOOL)lightTheme;
- (void)setHotkeysEnabled:(BOOL)enabled;
- (void)setLanguageCode:(const char *)langCode;
- (void)setLoginItemEnabled:(BOOL)enabled;
- (void)requestAccessibilityPrompt;
- (void)openAccessibilitySettings;
- (void)openInputMonitoringSettings;
- (void)recheckPermissions;
- (void)undoLastSnap;
- (void)moveFocusedToNextDisplay;

/* Layout & tray mutations */
- (BOOL)saveCustomLayout:(const snap_layout *)layout errorOut:(wada_err *)err;
- (BOOL)duplicateLayout:(const char *)srcId newName:(const char *)newName errorOut:(wada_err *)err;
- (BOOL)deleteLayout:(const char *)layoutId errorOut:(wada_err *)err;
- (BOOL)saveTrayConfig:(const snap_tray_config *)tray errorOut:(wada_err *)err;
- (void)updateTrayConfigDraft:(const snap_tray_config *)tray;
- (void)setTrayPreviewVisible:(BOOL)visible;
- (BOOL)isTrayPreviewVisible;

/* Window groups */
- (void)captureGroupWithName:(const char *)name;
- (void)restoreGroupWithId:(const char *)groupId;
- (void)deleteGroupWithId:(const char *)groupId;

/* Config import / export (runs native NSOpenPanel / NSSavePanel) */
- (void)exportConfigInteractive;
- (void)importConfigInteractive;

/* Menu actions */
- (void)openSettingsOnTab:(int)tabIndex;
- (void)settingsDidClose;

@end

#endif /* SNAP_AGENT_H */
