#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <mach/mach_time.h>
#import <os/lock.h>

#include "snap_input.h"

#include <stdlib.h>

/* ARC-managed state shared safely between the CGEventTap callback and queued
 * main-thread dispatch blocks so snap_input_destroy can never UAF an in-flight block. */
@interface SnapInputBox : NSObject {
@public
    os_unfair_lock lock;
    snap_input_callback_fn cb;
    void *user;
    bool running;
    bool drag_pending;
    snap_point pending_pt;
    uint64_t pending_ms;
}
@end

@implementation SnapInputBox
- (instancetype)init {
    self = [super init];
    if (self) {
        lock = OS_UNFAIR_LOCK_INIT;
    }
    return self;
}
@end

struct snap_input {
    CFTypeRef boxRef; /* retained SnapInputBox */
    CFMachPortRef tap;
    CFRunLoopSourceRef source;
};

uint64_t snap_monotonic_ms(void) {
    static mach_timebase_info_data_t tb = {0, 0};
    if (tb.denom == 0) mach_timebase_info(&tb);
    uint64_t ns = (mach_absolute_time() * tb.numer) / tb.denom;
    return ns / 1000000ull;
}

static CGEventRef event_tap_callback(CGEventTapProxy proxy,
                                     CGEventType type,
                                     CGEventRef event,
                                     void *refcon) {
    (void)proxy;
    snap_input *in = (snap_input *)refcon;
    if (!in || !in->boxRef) return event;
    SnapInputBox *box = (__bridge SnapInputBox *)in->boxRef;

    os_unfair_lock_lock(&box->lock);
    bool isRunning = box->running;
    os_unfair_lock_unlock(&box->lock);
    if (!isRunning) return event;

    if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) {
        if (type == kCGEventTapDisabledByTimeout && in->tap) {
            CGEventTapEnable(in->tap, true);
        }
        uint64_t ts = snap_monotonic_ms();
        dispatch_async(dispatch_get_main_queue(), ^{
            os_unfair_lock_lock(&box->lock);
            bool ok = box->running;
            snap_input_callback_fn fn = box->cb;
            void *u = box->user;
            os_unfair_lock_unlock(&box->lock);
            if (ok && fn) fn(SNAP_INPUT_TAP_DISABLED, (snap_point){0, 0}, ts, u);
        });
        return event;
    }

    CGPoint loc = CGEventGetLocation(event);
    snap_point pt = {loc.x, loc.y};
    uint64_t ts = snap_monotonic_ms();

    if (type == kCGEventLeftMouseDown) {
        os_unfair_lock_lock(&box->lock);
        box->drag_pending = false;
        os_unfair_lock_unlock(&box->lock);
        dispatch_async(dispatch_get_main_queue(), ^{
            os_unfair_lock_lock(&box->lock);
            bool ok = box->running;
            snap_input_callback_fn fn = box->cb;
            void *u = box->user;
            os_unfair_lock_unlock(&box->lock);
            if (ok && fn) fn(SNAP_INPUT_MOUSE_DOWN, pt, ts, u);
        });
    } else if (type == kCGEventLeftMouseDragged) {
        os_unfair_lock_lock(&box->lock);
        box->pending_pt = pt;
        box->pending_ms = ts;
        bool shouldDispatch = !box->drag_pending;
        if (shouldDispatch) box->drag_pending = true;
        os_unfair_lock_unlock(&box->lock);

        if (shouldDispatch) {
            dispatch_async(dispatch_get_main_queue(), ^{
                os_unfair_lock_lock(&box->lock);
                bool ok = box->running;
                box->drag_pending = false;
                snap_point dpt = box->pending_pt;
                uint64_t dms = box->pending_ms;
                snap_input_callback_fn fn = box->cb;
                void *u = box->user;
                os_unfair_lock_unlock(&box->lock);
                if (ok && fn) fn(SNAP_INPUT_MOUSE_DRAGGED, dpt, dms, u);
            });
        }
    } else if (type == kCGEventLeftMouseUp) {
        os_unfair_lock_lock(&box->lock);
        box->drag_pending = false;
        os_unfair_lock_unlock(&box->lock);
        dispatch_async(dispatch_get_main_queue(), ^{
            os_unfair_lock_lock(&box->lock);
            bool ok = box->running;
            snap_input_callback_fn fn = box->cb;
            void *u = box->user;
            os_unfair_lock_unlock(&box->lock);
            if (ok && fn) fn(SNAP_INPUT_MOUSE_UP, pt, ts, u);
        });
    }

    return event;
}

snap_input *snap_input_create(snap_input_callback_fn cb, void *user) {
    snap_input *in = (snap_input *)calloc(1, sizeof *in);
    if (!in) return NULL;
    SnapInputBox *box = [[SnapInputBox alloc] init];
    box->cb = cb;
    box->user = user;
    in->boxRef = CFBridgingRetain(box);
    return in;
}

void snap_input_destroy(snap_input *in) {
    if (!in) return;
    snap_input_stop(in);
    if (in->boxRef) {
        SnapInputBox *box = (__bridge SnapInputBox *)in->boxRef;
        os_unfair_lock_lock(&box->lock);
        box->running = false;
        box->cb = NULL;
        box->user = NULL;
        os_unfair_lock_unlock(&box->lock);
        CFRelease(in->boxRef);
        in->boxRef = NULL;
    }
    free(in);
}

bool snap_input_start(snap_input *in) {
    if (!in || !in->boxRef) return false;
    SnapInputBox *box = (__bridge SnapInputBox *)in->boxRef;

    os_unfair_lock_lock(&box->lock);
    bool already = box->running;
    os_unfair_lock_unlock(&box->lock);
    if (already) return true;

    CGEventMask mask = CGEventMaskBit(kCGEventLeftMouseDown) |
                       CGEventMaskBit(kCGEventLeftMouseDragged) |
                       CGEventMaskBit(kCGEventLeftMouseUp);

    CFMachPortRef tap = CGEventTapCreate(kCGSessionEventTap,
                                         kCGHeadInsertEventTap,
                                         kCGEventTapOptionListenOnly,
                                         mask,
                                         event_tap_callback,
                                         in);
    if (!tap) return false;

    CFRunLoopSourceRef source = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, tap, 0);
    if (!source) {
        CFRelease(tap);
        return false;
    }

    in->tap = tap;
    in->source = source;
    os_unfair_lock_lock(&box->lock);
    box->running = true;
    box->drag_pending = false;
    os_unfair_lock_unlock(&box->lock);

    CFRunLoopAddSource(CFRunLoopGetMain(), source, kCFRunLoopCommonModes);
    CGEventTapEnable(tap, true);
    return true;
}

void snap_input_stop(snap_input *in) {
    if (!in || !in->boxRef) return;
    SnapInputBox *box = (__bridge SnapInputBox *)in->boxRef;

    os_unfair_lock_lock(&box->lock);
    bool wasRunning = box->running;
    box->running = false;
    box->drag_pending = false;
    os_unfair_lock_unlock(&box->lock);
    if (!wasRunning) return;

    if (in->tap) CGEventTapEnable(in->tap, false);
    if (in->source) {
        CFRunLoopRemoveSource(CFRunLoopGetMain(), in->source, kCFRunLoopCommonModes);
        CFRelease(in->source);
        in->source = NULL;
    }
    if (in->tap) {
        CFMachPortInvalidate(in->tap);
        CFRelease(in->tap);
        in->tap = NULL;
    }
}

bool snap_input_is_running(const snap_input *in) {
    if (!in || !in->boxRef) return false;
    SnapInputBox *box = (__bridge SnapInputBox *)in->boxRef;
    os_unfair_lock_lock(&box->lock);
    bool r = box->running;
    os_unfair_lock_unlock(&box->lock);
    return r;
}

bool snap_input_has_listen_access(void) {
    return CGPreflightListenEventAccess();
}

void snap_input_open_system_settings(void) {
    NSURL *url = [NSURL URLWithString:@"x-apple.systempreferences:com.apple.preference.security?Privacy_ListenEvent"];
    if (url) {
        [[NSWorkspace sharedWorkspace] openURL:url];
    }
}
