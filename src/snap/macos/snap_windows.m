#import "snap_windows.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct snap_window_ref {
    AXUIElementRef element;
    pid_t pid;
    uint64_t stable_id;
};

static uint64_t g_next_win_id = 1;

static double primary_screen_height(void) {
    NSArray<NSScreen *> *screens = [NSScreen screens];
    if (screens.count == 0) return 0.0;
    return screens[0].frame.size.height;
}

NSRect snap_rect_to_appkit(snap_rect r) {
    double h0 = primary_screen_height();
    return NSMakeRect(r.x, h0 - (r.y + r.h), r.w, r.h);
}

snap_rect snap_rect_from_appkit(NSRect r) {
    double h0 = primary_screen_height();
    snap_rect out;
    out.x = r.origin.x;
    out.y = h0 - (r.origin.y + r.size.height);
    out.w = r.size.width;
    out.h = r.size.height;
    return out;
}

bool snap_ax_is_trusted(bool prompt) {
    NSDictionary *opts = @{(__bridge id)kAXTrustedCheckOptionPrompt: @(prompt)};
    return AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)opts);
}

void snap_ax_open_system_settings(void) {
    NSURL *url = [NSURL URLWithString:@"x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility"];
    if (url) {
        [[NSWorkspace sharedWorkspace] openURL:url];
    }
}

int snap_displays_query(snap_display out[SNAP_MAX_DISPLAYS]) {
    if (!out) return 0;
    NSArray<NSScreen *> *screens = [NSScreen screens];
    if (screens.count == 0) return 0;

    double h0 = screens[0].frame.size.height;
    int count = 0;
    for (NSUInteger i = 0; i < screens.count && count < SNAP_MAX_DISPLAYS; i++) {
        NSScreen *sc = screens[i];
        NSNumber *num = sc.deviceDescription[@"NSScreenNumber"];
        CGDirectDisplayID did = num ? (CGDirectDisplayID)num.unsignedIntValue : (CGDirectDisplayID)(i + 1);

        snap_display *d = &out[count];
        memset(d, 0, sizeof *d);
        d->id = (uint32_t)did;
        d->is_primary = (i == 0);
        d->scale = sc.backingScaleFactor > 0.0 ? sc.backingScaleFactor : 1.0;

        NSRect ff = sc.frame;
        NSRect vf = sc.visibleFrame;
        d->full_frame = (snap_rect){ff.origin.x, h0 - (ff.origin.y + ff.size.height), ff.size.width, ff.size.height};
        d->visible_frame = (snap_rect){vf.origin.x, h0 - (vf.origin.y + vf.size.height), vf.size.width, vf.size.height};

        uint32_t vendor = CGDisplayVendorNumber(did);
        uint32_t model = CGDisplayModelNumber(did);
        uint32_t serial = CGDisplaySerialNumber(did);
        snprintf(d->descriptor, sizeof d->descriptor, "%04x-%04x-%08x", vendor, model, serial);
        count++;
    }
    return count;
}

/* ---- AX Helpers ---- */

static void set_ax_timeout(AXUIElementRef el) {
    if (el) AXUIElementSetMessagingTimeout(el, 0.25f);
}

static bool ax_copy_string(AXUIElementRef el, CFStringRef attr, char *out, size_t cap) {
    if (!el || !out || cap == 0) return false;
    out[0] = '\0';
    CFTypeRef val = NULL;
    if (AXUIElementCopyAttributeValue(el, attr, &val) != kAXErrorSuccess || !val) return false;
    bool ok = false;
    if (CFGetTypeID(val) == CFStringGetTypeID()) {
        NSString *s = (__bridge NSString *)val;
        snprintf(out, cap, "%s", s.UTF8String ? s.UTF8String : "");
        ok = true;
    }
    CFRelease(val);
    return ok;
}

static bool ax_extract_frame(CFTypeRef posRef, CFTypeRef sizeRef, snap_rect *out) {
    if (!posRef || !sizeRef || !out) return false;
    if (CFGetTypeID(posRef) != AXValueGetTypeID() || CFGetTypeID(sizeRef) != AXValueGetTypeID()) {
        return false;
    }
    CGPoint pt = CGPointZero;
    CGSize sz = CGSizeZero;
    bool ok = AXValueGetValue((AXValueRef)posRef, kAXValueCGPointType, &pt) &&
              AXValueGetValue((AXValueRef)sizeRef, kAXValueCGSizeType, &sz);
    if (!ok || sz.width <= 0.0 || sz.height <= 0.0) return false;
    out->x = pt.x;
    out->y = pt.y;
    out->w = sz.width;
    out->h = sz.height;
    return true;
}

static bool ax_read_frame(AXUIElementRef win, snap_rect *out) {
    if (!win || !out) return false;
    static CFArrayRef frameAttrs = NULL;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        const void *keys[2] = {kAXPositionAttribute, kAXSizeAttribute};
        frameAttrs = CFArrayCreate(kCFAllocatorDefault, keys, 2, &kCFTypeArrayCallBacks);
    });

    CFArrayRef vals = NULL;
    if (AXUIElementCopyMultipleAttributeValues(win, frameAttrs, 0, &vals) != kAXErrorSuccess || !vals) {
        return false;
    }
    bool ok = false;
    if (CFArrayGetCount(vals) == 2) {
        ok = ax_extract_frame(CFArrayGetValueAtIndex(vals, 0),
                              CFArrayGetValueAtIndex(vals, 1), out);
    }
    CFRelease(vals);
    return ok;
}

static bool ax_is_settable(AXUIElementRef win, CFStringRef attr) {
    Boolean settable = false;
    return AXUIElementIsAttributeSettable(win, attr, &settable) == kAXErrorSuccess && settable;
}

static bool ax_write_position(AXUIElementRef win, double x, double y) {
    CGPoint pt = CGPointMake(x, y);
    AXValueRef val = AXValueCreate(kAXValueCGPointType, &pt);
    if (!val) return false;
    AXError err = AXUIElementSetAttributeValue(win, kAXPositionAttribute, val);
    CFRelease(val);
    return err == kAXErrorSuccess;
}

static bool ax_write_size(AXUIElementRef win, double w, double h) {
    CGSize sz = CGSizeMake(w, h);
    AXValueRef val = AXValueCreate(kAXValueCGSizeType, &sz);
    if (!val) return false;
    AXError err = AXUIElementSetAttributeValue(win, kAXSizeAttribute, val);
    CFRelease(val);
    return err == kAXErrorSuccess;
}

static bool ax_window_check_eligible(AXUIElementRef win, pid_t pid,
                                     snap_rect *out_frame,
                                     char *out_title, size_t title_cap) {
    if (!win || pid == getpid()) return false;
    if (out_title && title_cap > 0) out_title[0] = '\0';

    static CFArrayRef attrs6 = NULL;
    static CFArrayRef attrs7 = NULL;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        const void *k6[6] = {
            kAXRoleAttribute, kAXSubroleAttribute, kAXMinimizedAttribute,
            CFSTR("AXFullScreen"), kAXPositionAttribute, kAXSizeAttribute
        };
        const void *k7[7] = {
            kAXRoleAttribute, kAXSubroleAttribute, kAXMinimizedAttribute,
            CFSTR("AXFullScreen"), kAXPositionAttribute, kAXSizeAttribute,
            kAXTitleAttribute
        };
        attrs6 = CFArrayCreate(kCFAllocatorDefault, k6, 6, &kCFTypeArrayCallBacks);
        attrs7 = CFArrayCreate(kCFAllocatorDefault, k7, 7, &kCFTypeArrayCallBacks);
    });

    bool wantTitle = (out_title != NULL && title_cap > 0);
    CFArrayRef vals = NULL;
    if (AXUIElementCopyMultipleAttributeValues(win, wantTitle ? attrs7 : attrs6, 0, &vals) != kAXErrorSuccess || !vals) {
        return false;
    }

    CFIndex cnt = CFArrayGetCount(vals);
    bool ok = false;
    if (cnt >= 6) {
        CFTypeRef roleRef = CFArrayGetValueAtIndex(vals, 0);
        CFTypeRef subroleRef = CFArrayGetValueAtIndex(vals, 1);
        CFTypeRef minRef = CFArrayGetValueAtIndex(vals, 2);
        CFTypeRef fsRef = CFArrayGetValueAtIndex(vals, 3);
        CFTypeRef posRef = CFArrayGetValueAtIndex(vals, 4);
        CFTypeRef sizeRef = CFArrayGetValueAtIndex(vals, 5);

        bool roleOk = (roleRef && CFGetTypeID(roleRef) == CFStringGetTypeID() &&
                       CFStringCompare((CFStringRef)roleRef, CFSTR("AXWindow"), 0) == kCFCompareEqualTo);
        bool subroleOk = true;
        if (subroleRef && CFGetTypeID(subroleRef) == CFStringGetTypeID()) {
            subroleOk = (CFStringCompare((CFStringRef)subroleRef, CFSTR("AXStandardWindow"), 0) == kCFCompareEqualTo);
        }
        bool minimized = (minRef && CFGetTypeID(minRef) == CFBooleanGetTypeID() && CFBooleanGetValue((CFBooleanRef)minRef));
        bool fullscreen = (fsRef && CFGetTypeID(fsRef) == CFBooleanGetTypeID() && CFBooleanGetValue((CFBooleanRef)fsRef));

        if (roleOk && subroleOk && !minimized && !fullscreen) {
            bool frameOk = true;
            if (out_frame) {
                frameOk = ax_extract_frame(posRef, sizeRef, out_frame);
            }
            if (frameOk && ax_is_settable(win, kAXPositionAttribute) && ax_is_settable(win, kAXSizeAttribute)) {
                if (wantTitle && cnt >= 7) {
                    CFTypeRef titleRef = CFArrayGetValueAtIndex(vals, 6);
                    if (titleRef && CFGetTypeID(titleRef) == CFStringGetTypeID()) {
                        NSString *s = (__bridge NSString *)titleRef;
                        snprintf(out_title, title_cap, "%s", s.UTF8String ? s.UTF8String : "");
                    }
                }
                ok = true;
            }
        }
    }
    CFRelease(vals);
    return ok;
}

static AXUIElementRef ascend_to_window(AXUIElementRef el) {
    if (!el) return NULL;
    AXUIElementRef cur = (AXUIElementRef)CFRetain(el);
    for (int depth = 0; depth < 16 && cur; depth++) {
        set_ax_timeout(cur);
        char role[64] = {0};
        if (ax_copy_string(cur, kAXRoleAttribute, role, sizeof role) && strcmp(role, "AXWindow") == 0) {
            return cur;
        }
        CFTypeRef winAttr = NULL;
        if (AXUIElementCopyAttributeValue(cur, kAXWindowAttribute, &winAttr) == kAXErrorSuccess && winAttr) {
            CFRelease(cur);
            set_ax_timeout((AXUIElementRef)winAttr);
            return (AXUIElementRef)winAttr;
        }
        CFTypeRef parent = NULL;
        if (AXUIElementCopyAttributeValue(cur, kAXParentAttribute, &parent) != kAXErrorSuccess || !parent) {
            CFRelease(cur);
            return NULL;
        }
        CFRelease(cur);
        cur = (AXUIElementRef)parent;
    }
    if (cur) CFRelease(cur);
    return NULL;
}

static snap_window_ref *wrap_window(AXUIElementRef win, pid_t pid) {
    snap_window_ref *ref = (snap_window_ref *)calloc(1, sizeof *ref);
    if (!ref) {
        CFRelease(win);
        return NULL;
    }
    ref->element = win;
    ref->pid = pid;
    ref->stable_id = __sync_fetch_and_add(&g_next_win_id, 1);
    return ref;
}

snap_window_ref *snap_window_retain(const snap_window_ref *ref) {
    if (!ref || !ref->element) return NULL;
    snap_window_ref *copy = (snap_window_ref *)calloc(1, sizeof *copy);
    if (!copy) return NULL;
    copy->element = (AXUIElementRef)CFRetain(ref->element);
    copy->pid = ref->pid;
    copy->stable_id = ref->stable_id;
    return copy;
}

void snap_window_release(snap_window_ref *ref) {
    if (!ref) return;
    if (ref->element) CFRelease(ref->element);
    free(ref);
}

uint64_t snap_window_id(const snap_window_ref *ref) {
    return ref ? ref->stable_id : 0;
}

snap_window_ref *snap_window_resolve_at_point(snap_point pt, snap_rect *out_frame, uint32_t *out_display_id) {
    if (!AXIsProcessTrusted()) return NULL;
    AXUIElementRef sys = AXUIElementCreateSystemWide();
    if (!sys) return NULL;
    set_ax_timeout(sys);

    AXUIElementRef hit = NULL;
    AXError err = AXUIElementCopyElementAtPosition(sys, (float)pt.x, (float)pt.y, &hit);
    CFRelease(sys);
    if (err != kAXErrorSuccess || !hit) return NULL;

    AXUIElementRef win = ascend_to_window(hit);
    CFRelease(hit);
    if (!win) return NULL;

    pid_t pid = 0;
    AXUIElementGetPid(win, &pid);
    snap_rect frame;
    if (!ax_window_check_eligible(win, pid, &frame, NULL, 0)) {
        CFRelease(win);
        return NULL;
    }
    if (out_frame) *out_frame = frame;
    if (out_display_id) *out_display_id = 0;
    return wrap_window(win, pid);
}

snap_window_ref *snap_window_resolve_focused(snap_rect *out_frame, uint32_t *out_display_id) {
    if (!AXIsProcessTrusted()) return NULL;
    NSRunningApplication *front = [[NSWorkspace sharedWorkspace] frontmostApplication];
    if (!front || front.processIdentifier == getpid()) return NULL;

    AXUIElementRef appEl = AXUIElementCreateApplication(front.processIdentifier);
    if (!appEl) return NULL;
    set_ax_timeout(appEl);

    CFTypeRef winRef = NULL;
    AXError err = AXUIElementCopyAttributeValue(appEl, kAXFocusedWindowAttribute, &winRef);
    CFRelease(appEl);
    if (err != kAXErrorSuccess || !winRef) return NULL;

    AXUIElementRef win = (AXUIElementRef)winRef;
    set_ax_timeout(win);
    snap_rect frame;
    if (!ax_window_check_eligible(win, front.processIdentifier, &frame, NULL, 0)) {
        CFRelease(win);
        return NULL;
    }
    if (out_frame) *out_frame = frame;
    if (out_display_id) *out_display_id = 0;
    return wrap_window(win, front.processIdentifier);
}

bool snap_window_read_frame(const snap_window_ref *ref, snap_rect *out_frame) {
    if (!ref || !ref->element) return false;
    return ax_read_frame(ref->element, out_frame);
}

static bool frame_close(snap_rect a, snap_rect b, double tol) {
    return fabs(a.x - b.x) <= tol && fabs(a.y - b.y) <= tol &&
           fabs(a.w - b.w) <= tol && fabs(a.h - b.h) <= tol;
}

snap_apply_result snap_window_apply_frame(const snap_window_ref *ref, snap_rect target, snap_rect *out_settled) {
    if (!ref || !ref->element) return SNAP_APPLY_FAILED;
    AXUIElementRef win = ref->element;
    set_ax_timeout(win);

    snap_rect original;
    if (!ax_window_check_eligible(win, ref->pid, &original, NULL, 0)) return SNAP_APPLY_FAILED;

    /* Position -> Size -> Position handles cross-display moves and constrained windows. */
    bool p1 = ax_write_position(win, target.x, target.y);
    bool s1 = ax_write_size(win, target.w, target.h);
    bool p2 = ax_write_position(win, target.x, target.y);

    snap_rect settled;
    if (!ax_read_frame(win, &settled)) {
        return SNAP_APPLY_FAILED;
    }
    if (out_settled) *out_settled = settled;

    if (frame_close(settled, target, 4.0)) {
        return SNAP_APPLY_OK;
    }

    /* If both writes succeeded but the app clamped its min/max size or aspect ratio, report CLAMPED. */
    if ((p1 || p2) && s1) {
        return SNAP_APPLY_CLAMPED;
    }

    /* Partial failure: attempt one restoration to original frame and verify. */
    ax_write_position(win, original.x, original.y);
    ax_write_size(win, original.w, original.h);
    ax_write_position(win, original.x, original.y);

    snap_rect after_restore;
    if (ax_read_frame(win, &after_restore)) {
        if (out_settled) *out_settled = after_restore;
        if (frame_close(after_restore, original, 4.0)) {
            return SNAP_APPLY_RESTORED;
        }
    }
    return SNAP_APPLY_FAILED;
}

/* ---- Live Window Inventory Capture ---- */

void snap_inventory_capture(const char *salt_hex,
                            const snap_display *displays,
                            int display_count,
                            snap_inventory *out_inv) {
    if (!out_inv) return;
    memset(out_inv, 0, sizeof *out_inv);
    if (!AXIsProcessTrusted()) return;

    @autoreleasepool {
        CFArrayRef cgList = CGWindowListCopyWindowInfo(
            kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,
            kCGNullWindowID);
        if (!cgList) return;

        /* Collect on-screen normal-layer windows (owner PID, bounds, optional title hash)
         * so AX windows from other Spaces are excluded by unambiguous correlation. */
        enum { MAX_ONSCREEN = 256 };
        snap_onscreen_window onscreen[MAX_ONSCREEN];
        int onscreen_count = 0;
        NSMutableSet<NSNumber *> *pids = [NSMutableSet set];
        NSArray *items = (__bridge NSArray *)cgList;
        pid_t myPid = getpid();
        for (NSDictionary *info in items) {
            NSNumber *layer = info[(__bridge id)kCGWindowLayer];
            NSNumber *ownerPid = info[(__bridge id)kCGWindowOwnerPID];
            NSNumber *alpha = info[(__bridge id)kCGWindowAlpha];
            NSDictionary *boundsDict = info[(__bridge id)kCGWindowBounds];
            if (!layer || layer.intValue != 0 || !ownerPid || !boundsDict) continue;
            if (ownerPid.intValue == myPid) continue;
            if (alpha && alpha.doubleValue <= 0.01) continue;

            CGRect cgBounds = CGRectZero;
            if (!CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)boundsDict, &cgBounds)) {
                continue;
            }
            if (cgBounds.size.width <= 1.0 || cgBounds.size.height <= 1.0) continue;

            [pids addObject:ownerPid];
            if (onscreen_count < MAX_ONSCREEN) {
                snap_onscreen_window *ow = &onscreen[onscreen_count++];
                memset(ow, 0, sizeof *ow);
                ow->owner_pid = (int32_t)ownerPid.intValue;
                ow->bounds = (snap_rect){cgBounds.origin.x, cgBounds.origin.y,
                                         cgBounds.size.width, cgBounds.size.height};
                NSString *cgName = info[(__bridge id)kCGWindowName];
                if ([cgName isKindOfClass:[NSString class]] && cgName.length > 0 && cgName.UTF8String) {
                    snap_title_digest(salt_hex, cgName.UTF8String, ow->title_hash);
                }
            }
        }
        CFRelease(cgList);

        for (NSNumber *pidNum in pids) {
            if (out_inv->count >= SNAP_MAX_GROUP_WINDOWS) break;
            pid_t pid = (pid_t)pidNum.intValue;
            NSRunningApplication *app = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
            if (!app || app.isHidden || !app.bundleIdentifier.length) continue;

            AXUIElementRef appEl = AXUIElementCreateApplication(pid);
            if (!appEl) continue;
            set_ax_timeout(appEl);

            CFTypeRef winsRef = NULL;
            if (AXUIElementCopyAttributeValue(appEl, kAXWindowsAttribute, &winsRef) == kAXErrorSuccess && winsRef) {
                if (CFGetTypeID(winsRef) == CFArrayGetTypeID()) {
                    CFArrayRef arr = (CFArrayRef)winsRef;
                    CFIndex n = CFArrayGetCount(arr);

                    /* Gather eligible AX windows for this app, then correlate against on-screen CG list. */
                    enum { MAX_APP_WINS = 64 };
                    AXUIElementRef axEls[MAX_APP_WINS];
                    snap_ax_candidate cands[MAX_APP_WINS];
                    bool matched[MAX_APP_WINS];
                    int cand_count = 0;

                    for (CFIndex i = 0; i < n && cand_count < MAX_APP_WINS; i++) {
                        AXUIElementRef win = (AXUIElementRef)CFArrayGetValueAtIndex(arr, i);
                        set_ax_timeout(win);
                        snap_rect frame;
                        char raw_title[512] = {0};
                        if (!ax_window_check_eligible(win, pid, &frame, raw_title, sizeof raw_title)) {
                            memset(raw_title, 0, sizeof raw_title);
                            continue;
                        }

                        axEls[cand_count] = win;
                        memset(&cands[cand_count], 0, sizeof cands[cand_count]);
                        cands[cand_count].owner_pid = (int32_t)pid;
                        cands[cand_count].frame = frame;

                        if (raw_title[0]) {
                            snap_title_digest(salt_hex, raw_title, cands[cand_count].title_hash);
                        }
                        memset(raw_title, 0, sizeof raw_title);
                        cand_count++;
                    }

                    snap_correlate_onscreen_windows(cands, cand_count, onscreen, onscreen_count, 4.0, matched);

                    for (int i = 0; i < cand_count && out_inv->count < SNAP_MAX_GROUP_WINDOWS; i++) {
                        if (!matched[i]) continue;
                        AXUIElementRef win = axEls[i];
                        snap_rect frame = cands[i].frame;

                        snap_point center = {frame.x + frame.w * 0.5, frame.y + frame.h * 0.5};
                        const snap_display *disp = snap_display_at_point(displays, display_count, center);

                        int idx = out_inv->count;
                        snap_live_window *lw = &out_inv->windows[idx];
                        memset(lw, 0, sizeof *lw);

                        snap_window_ref *ref = wrap_window((AXUIElementRef)CFRetain(win), pid);
                        if (!ref) continue;

                        lw->live_id = ref->stable_id;
                        snprintf(lw->bundle_id, sizeof lw->bundle_id, "%s", app.bundleIdentifier.UTF8String);
                        snprintf(lw->role, sizeof lw->role, "AXWindow");
                        ax_copy_string(win, kAXIdentifierAttribute, lw->ax_identifier, sizeof lw->ax_identifier);
                        snprintf(lw->title_hash, sizeof lw->title_hash, "%s", cands[i].title_hash);

                        lw->frame = frame;
                        lw->display_id = disp ? disp->id : 0;
                        lw->eligible = true;

                        out_inv->refs[idx] = ref;
                        out_inv->count++;
                    }
                }
                CFRelease(winsRef);
            }
            CFRelease(appEl);
        }
    }
}

void snap_inventory_free(snap_inventory *inv) {
    if (!inv) return;
    for (int i = 0; i < inv->count; i++) {
        snap_window_release(inv->refs[i]);
        inv->refs[i] = NULL;
    }
    inv->count = 0;
}

const snap_window_ref *snap_inventory_find_ref(const snap_inventory *inv, uint64_t live_id) {
    if (!inv || live_id == 0) return NULL;
    for (int i = 0; i < inv->count; i++) {
        if (inv->windows[i].live_id == live_id) return inv->refs[i];
    }
    return NULL;
}
