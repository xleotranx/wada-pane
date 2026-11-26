#import "snap_cui_view.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static void install_macos_fallback_font(cui_ctx *ui) {
    static const char *const paths[] = {
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "/Library/Fonts/Arial Unicode.ttf"
    };
    for (size_t i = 0; i < sizeof paths / sizeof paths[0]; i++) {
        cui_font font = cui_font_load_file(ui, paths[i]);
        if (font < 0) continue;
        for (int role = CUI_FONT_BODY; role <= CUI_FONT_MONO; role++) {
            cui_font_add_fallback(ui, role, font);
        }
        return;
    }
}

static int mods_from_event(NSEventModifierFlags flags) {
    int m = 0;
    if (flags & NSEventModifierFlagShift) m |= CUI_MOD_SHIFT;
    if (flags & NSEventModifierFlagControl) m |= CUI_MOD_CTRL;
    if (flags & NSEventModifierFlagOption) m |= CUI_MOD_ALT;
    if (flags & NSEventModifierFlagCommand) m |= CUI_MOD_SUPER;
    return m;
}

static cui_key key_from_keycode(unsigned short code) {
    switch (code) {
        case 48: return CUI_KEY_TAB;
        case 36: case 76: return CUI_KEY_ENTER;
        case 53: return CUI_KEY_ESCAPE;
        case 51: return CUI_KEY_BACKSPACE;
        case 117: return CUI_KEY_DELETE;
        case 49: return CUI_KEY_SPACE;
        case 123: return CUI_KEY_LEFT;
        case 124: return CUI_KEY_RIGHT;
        case 126: return CUI_KEY_UP;
        case 125: return CUI_KEY_DOWN;
        case 115: return CUI_KEY_HOME;
        case 119: return CUI_KEY_END;
        case 116: return CUI_KEY_PAGE_UP;
        case 121: return CUI_KEY_PAGE_DOWN;
        case 0: return CUI_KEY_A;
        case 11: return CUI_KEY_B;
        case 8: return CUI_KEY_C;
        case 2: return CUI_KEY_D;
        case 14: return CUI_KEY_E;
        case 3: return CUI_KEY_F;
        case 5: return CUI_KEY_G;
        case 4: return CUI_KEY_H;
        case 34: return CUI_KEY_I;
        case 38: return CUI_KEY_J;
        case 40: return CUI_KEY_K;
        case 37: return CUI_KEY_L;
        case 46: return CUI_KEY_M;
        case 45: return CUI_KEY_N;
        case 31: return CUI_KEY_O;
        case 35: return CUI_KEY_P;
        case 12: return CUI_KEY_Q;
        case 15: return CUI_KEY_R;
        case 1: return CUI_KEY_S;
        case 17: return CUI_KEY_T;
        case 32: return CUI_KEY_U;
        case 9: return CUI_KEY_V;
        case 13: return CUI_KEY_W;
        case 7: return CUI_KEY_X;
        case 16: return CUI_KEY_Y;
        case 6: return CUI_KEY_Z;
        case 29: return CUI_KEY_0;
        case 18: return CUI_KEY_1;
        case 19: return CUI_KEY_2;
        case 20: return CUI_KEY_3;
        case 21: return CUI_KEY_4;
        case 23: return CUI_KEY_5;
        case 22: return CUI_KEY_6;
        case 26: return CUI_KEY_7;
        case 28: return CUI_KEY_8;
        case 25: return CUI_KEY_9;
        case 27: return CUI_KEY_MINUS;
        case 24: return CUI_KEY_EQUAL;
        case 43: return CUI_KEY_COMMA;
        case 47: return CUI_KEY_PERIOD;
        case 44: return CUI_KEY_SLASH;
        default: return CUI_KEY_NONE;
    }
}

/* A cursor the composer chose for this frame (the layout canvas). It is applied
 * in CUI's own end-of-frame cursor step instead of beside it, so the two never
 * take turns and the pointer does not flicker. */
static NSCursor *s_cursor_override;

void snap_cui_set_cursor_override(NSCursor *cursor) {
    s_cursor_override = cursor;
}

static void apply_cui_cursor(cui_cursor cur) {
    NSCursor *ns = [NSCursor arrowCursor];
    switch (cur) {
        case CUI_CURSOR_HAND: ns = [NSCursor pointingHandCursor]; break;
        case CUI_CURSOR_TEXT: ns = [NSCursor IBeamCursor]; break;
        case CUI_CURSOR_RESIZE_EW: ns = [NSCursor resizeLeftRightCursor]; break;
        case CUI_CURSOR_RESIZE_NS: ns = [NSCursor resizeUpDownCursor]; break;
        case CUI_CURSOR_MOVE: ns = [NSCursor openHandCursor]; break;
        case CUI_CURSOR_NOT_ALLOWED: ns = [NSCursor operationNotAllowedCursor]; break;
        default: ns = [NSCursor arrowCursor]; break;
    }
    if (s_cursor_override) ns = s_cursor_override;
    s_cursor_override = nil;
    if ([NSCursor currentCursor] != ns) [ns set];
}


/* ---- Accessibility recorder ---------------------------------------------- */

static snap_a11y_item g_a11y[SNAP_A11Y_MAX_ITEMS];
static int g_a11y_count;

void snap_a11y_begin(void) {
    g_a11y_count = 0;
}

bool snap_a11y_add(int role, const char *label, const char *value,
                   cui_rect frame, bool enabled, bool selected) {
    if (g_a11y_count >= SNAP_A11Y_MAX_ITEMS) return false;
    if (!label) label = "";
    if (!value) value = "";
    if (frame.w < 1.0f || frame.h < 1.0f) return false;
    snap_a11y_item *it = &g_a11y[g_a11y_count];
    memset(it, 0, sizeof *it);
    it->role = role;
    snprintf(it->label, sizeof it->label, "%s", label);
    snprintf(it->value, sizeof it->value, "%s", value);
    it->frame = frame;
    it->enabled = enabled;
    it->selected = selected;
    g_a11y_count++;
    return true;
}

int snap_a11y_count(void) { return g_a11y_count; }

const snap_a11y_item *snap_a11y_at(int index) {
    if (index < 0 || index >= g_a11y_count) return NULL;
    return &g_a11y[index];
}

/* ---- Accessibility element ------------------------------------------------ */

@class SnapCuiView;

/* Private to this file: the press replay the element forwards to. */
@interface SnapCuiView (SnapA11yPress)
- (void)a11yPressItemAtIndex:(NSInteger)index;
@end

@interface SnapA11yElement : NSAccessibilityElement
@property (nonatomic, weak) SnapCuiView *owner;
@property (nonatomic) NSInteger itemIndex;
@end


@implementation SnapA11yElement
- (BOOL)accessibilityPerformPress {
    SnapCuiView *owner = self.owner;
    if (!owner) return NO;
    [owner a11yPressItemAtIndex:self.itemIndex];
    return YES;
}

- (NSArray<NSString *> *)accessibilityActionNames {
    NSString *role = self.accessibilityRole;
    if ([role isEqualToString:NSAccessibilityStaticTextRole]) return @[];
    return @[NSAccessibilityPressAction];
}
@end

@implementation SnapCuiView {
    cui_ctx *_ui;
    cui_sw_renderer *_sw;
    snap_cui_compose_fn _composeFn;
    void *_userData;
    uint8_t *_pixels;
    int _pixelW;
    int _pixelH;
    NSTimer *_wakeupTimer;
    CFTimeInterval _lastFrameTime;
    NSTrackingArea *_trackingArea;
    char *_clipboardBuf;
    cui_rect _imeCaretRect;
    NSMutableString *_markedText;
    NSRange _markedSelectedRange;
    BOOL _shutDown;
    float _a11yPressX;
    float _a11yPressY;
    float _a11yPressEndY;
    int _a11yPressPhase;     /* 0 idle, 1 moved, 2 down, 3 dragged, 4 up */
}

/* ---- Accessibility ------------------------------------------------------- */

static NSString *snap_a11y_role_name(int role) {
    switch (role) {
        case SNAP_A11Y_BUTTON: return NSAccessibilityButtonRole;
        case SNAP_A11Y_CHECKBOX: return NSAccessibilityCheckBoxRole;
        case SNAP_A11Y_RADIO: return NSAccessibilityRadioButtonRole;
        case SNAP_A11Y_TEXTFIELD: return NSAccessibilityTextFieldRole;
        case SNAP_A11Y_SLIDER: return NSAccessibilitySliderRole;
        default: return NSAccessibilityStaticTextRole;
    }
}

- (BOOL)isAccessibilityElement { return NO; }

- (NSString *)accessibilityRole { return NSAccessibilityGroupRole; }

- (NSRect)screenRectForCuiRect:(cui_rect)r {
    NSRect local = NSMakeRect(r.x, r.y, r.w, r.h);
    NSRect inWindow = [self convertRect:local toView:nil];
    NSWindow *w = self.window;
    return w ? [w convertRectToScreen:inWindow] : inWindow;
}

- (NSArray *)accessibilityChildren {
    int n = snap_a11y_count();
    NSMutableArray *kids = [NSMutableArray arrayWithCapacity:(NSUInteger)n];
    for (int i = 0; i < n; i++) {
        const snap_a11y_item *it = snap_a11y_at(i);
        if (!it) continue;
        SnapA11yElement *e = [[SnapA11yElement alloc] init];
        e.owner = self;
        e.itemIndex = i;
        e.accessibilityParent = self;
        e.accessibilityRole = snap_a11y_role_name(it->role);
        e.accessibilityLabel = [NSString stringWithUTF8String:it->label];
        e.accessibilityEnabled = it->enabled;
        e.accessibilityFrame = [self screenRectForCuiRect:it->frame];
        if (it->role == SNAP_A11Y_CHECKBOX || it->role == SNAP_A11Y_RADIO) {
            e.accessibilityValue = @(it->selected ? 1 : 0);
        } else if (it->value[0]) {
            e.accessibilityValue = [NSString stringWithUTF8String:it->value];
        }
        [kids addObject:e];
    }
    return kids;
}

- (NSArray<NSDictionary *> *)accessibilityTreeSnapshot {
    NSMutableArray *out = [NSMutableArray array];
    for (NSDictionary *unused in [self accessibilityChildren]) {
        (void)unused;
    }
    int n = snap_a11y_count();
    for (int i = 0; i < n; i++) {
        const snap_a11y_item *it = snap_a11y_at(i);
        if (!it) continue;
        [out addObject:@{
            @"role": snap_a11y_role_name(it->role),
            @"label": [NSString stringWithUTF8String:it->label],
            @"value": [NSString stringWithUTF8String:it->value],
            @"selected": @(it->selected),
            @"enabled": @(it->enabled),
            @"frame": NSStringFromRect(NSMakeRect(it->frame.x, it->frame.y, it->frame.w, it->frame.h))
        }];
    }
    return out;
}

- (void)a11yPressItemAtIndex:(NSInteger)index {
    if (_a11yPressPhase != 0) return;
    const snap_a11y_item *it = snap_a11y_at((int)index);
    if (!it) return;
    /* Pin the point now. The tree is rebuilt every frame and elements move,
     * so an index would drift off the control between press and release. */
    _a11yPressX = it->frame.x + it->frame.w * 0.5f;
    _a11yPressY = it->frame.y + it->frame.h * 0.5f;
    _a11yPressEndY = _a11yPressY;
    _a11yPressPhase = 1;
    [self requestRedraw];
}

- (void)a11yDragItemAtIndex:(NSInteger)index byY:(float)dy {
    if (_a11yPressPhase != 0) return;
    const snap_a11y_item *it = snap_a11y_at((int)index);
    if (!it) return;
    _a11yPressX = it->frame.x + it->frame.w * 0.5f;
    _a11yPressY = it->frame.y + it->frame.h * 0.5f;
    _a11yPressEndY = _a11yPressY + dy;
    _a11yPressPhase = 1;
    [self requestRedraw];
}

/* Replays a real click over four frames: move, press, release. A drag adds
 * the move that happens while the button is held. The same input path the
 * mouse uses, so an accessibility press behaves like a click. */
- (void)pumpAccessibilityPress {
    if (_a11yPressPhase == 0 || !_ui) return;
    bool dragging = (_a11yPressEndY != _a11yPressY);

    /* One input event per frame, like a real pointer: hover, settle, press,
     * (drag), release. Sending a move and a press in the same frame leaves the
     * widget without the hover state it checks for. */
    switch (_a11yPressPhase) {
        case 1:
            cui_input_mouse_move(_ui, _a11yPressX, _a11yPressY);
            _a11yPressPhase = 2;
            break;
        case 2:
            cui_input_mouse_move(_ui, _a11yPressX, _a11yPressY);
            _a11yPressPhase = 3;
            break;
        case 3:
            cui_input_mouse_button(_ui, CUI_MOUSE_LEFT, true);
            _a11yPressPhase = 4;
            break;
        case 4:
            if (dragging) {
                cui_input_mouse_move(_ui, _a11yPressX, _a11yPressEndY);
                _a11yPressPhase = 5;
            } else {
                cui_input_mouse_button(_ui, CUI_MOUSE_LEFT, false);
                _a11yPressPhase = 0;
                return;
            }
            break;
        case 5:
            cui_input_mouse_move(_ui, _a11yPressX, _a11yPressEndY);
            _a11yPressPhase = 6;
            break;
        default:
            cui_input_mouse_button(_ui, CUI_MOUSE_LEFT, false);
            _a11yPressPhase = 0;
            return;
    }
    [self requestRedraw];
}


static void cui_plat_set_clipboard(void *user, const char *utf8) {
    (void)user;
    if (!utf8) return;
    NSString *s = [NSString stringWithUTF8String:utf8];
    if (!s) return;
    NSPasteboard *pb = [NSPasteboard generalPasteboard];
    [pb clearContents];
    [pb setString:s forType:NSPasteboardTypeString];
}

static const char *cui_plat_get_clipboard(void *user) {
    SnapCuiView *self = (__bridge SnapCuiView *)user;
    if (!self) return "";
    NSString *s = [[NSPasteboard generalPasteboard] stringForType:NSPasteboardTypeString];
    free(self->_clipboardBuf);
    self->_clipboardBuf = NULL;
    if (!s || !s.UTF8String) return "";
    self->_clipboardBuf = strdup(s.UTF8String);
    return self->_clipboardBuf ? self->_clipboardBuf : "";
}

static void cui_plat_set_cursor(void *user, cui_cursor cursor) {
    (void)user;
    apply_cui_cursor(cursor);
}

static void cui_plat_set_text_input_rect(void *user, cui_rect caret) {
    SnapCuiView *self = (__bridge SnapCuiView *)user;
    if (!self) return;
    self->_imeCaretRect = caret;
}

- (instancetype)initWithFrame:(NSRect)frame
                   lightTheme:(BOOL)lightTheme
                    composeFn:(snap_cui_compose_fn)composeFn
                     userData:(void *)userData {
    self = [super initWithFrame:frame];
    if (!self) return nil;

    _composeFn = composeFn;
    _userData = userData;
    _markedText = [[NSMutableString alloc] init];
    _markedSelectedRange = NSMakeRange(0, 0);
    _sw = cui_sw_create();
    cui_sw_set_threads(_sw, 2);

    cui_ctx_desc desc;
    memset(&desc, 0, sizeof desc);
    desc.renderer = cui_sw_iface(_sw);
    desc.theme = lightTheme ? CUI_THEME_LIGHT : CUI_THEME_DARK;
    desc.accent = CUI_ACCENT_BLUE;

    _ui = cui_create(&desc);
    if (_ui) {
        install_macos_fallback_font(_ui);
        cui_platform_iface plat;
        memset(&plat, 0, sizeof plat);
        plat.user = (__bridge void *)self;
        plat.set_clipboard = cui_plat_set_clipboard;
        plat.get_clipboard = cui_plat_get_clipboard;
        plat.set_cursor = cui_plat_set_cursor;
        plat.set_text_input_rect = cui_plat_set_text_input_rect;
        cui_set_platform(_ui, &plat);
    }
    _lastFrameTime = CACurrentMediaTime();
    return self;
}

- (void)dealloc {
    [self shutdown];
}

- (void)shutdown {
    if (_shutDown) return;
    _shutDown = YES;
    [[NSNotificationCenter defaultCenter] removeObserver:self];
    [_wakeupTimer invalidate];
    _wakeupTimer = nil;
    if (_ui) {
        cui_destroy(_ui);
        _ui = NULL;
    }
    if (_sw) {
        cui_sw_destroy(_sw);
        _sw = NULL;
    }
    free(_pixels);
    _pixels = NULL;
    free(_clipboardBuf);
    _clipboardBuf = NULL;
    _pixelW = 0;
    _pixelH = 0;
}

- (void)viewDidMoveToWindow {
    [super viewDidMoveToWindow];
    [[NSNotificationCenter defaultCenter] removeObserver:self name:NSWindowDidBecomeKeyNotification object:nil];
    [[NSNotificationCenter defaultCenter] removeObserver:self name:NSWindowDidResignKeyNotification object:nil];
    if (self.window) {
        [[NSNotificationCenter defaultCenter] addObserver:self
                                                 selector:@selector(windowFocusChanged:)
                                                     name:NSWindowDidBecomeKeyNotification
                                                   object:self.window];
        [[NSNotificationCenter defaultCenter] addObserver:self
                                                 selector:@selector(windowFocusChanged:)
                                                     name:NSWindowDidResignKeyNotification
                                                   object:self.window];
        if (_ui) cui_input_focus(_ui, self.window.isKeyWindow);
    }
}

- (void)windowFocusChanged:(NSNotification *)n {
    (void)n;
    if (!_ui || _shutDown) return;
    cui_input_focus(_ui, self.window && self.window.isKeyWindow);
    [self setNeedsDisplay:YES];
}

- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }

- (void)setLightTheme:(BOOL)lightTheme {
    if (!_ui) return;
    cui_set_theme(_ui, lightTheme ? CUI_THEME_LIGHT : CUI_THEME_DARK);
    [self requestRedraw];
}

- (void)requestRedraw {
    if (_shutDown) return;
    [self setNeedsDisplay:YES];
}

- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_trackingArea) {
        [self removeTrackingArea:_trackingArea];
        _trackingArea = nil;
    }
    NSTrackingAreaOptions opts = NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited |
                                 NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect;
    _trackingArea = [[NSTrackingArea alloc] initWithRect:self.bounds options:opts owner:self userInfo:nil];
    [self addTrackingArea:_trackingArea];
}

- (void)scheduleWakeup {
    [_wakeupTimer invalidate];
    _wakeupTimer = nil;
    if (!_ui || _shutDown) return;

    if (cui_needs_redraw(_ui)) {
        __weak typeof(self) weakSelf = self;
        _wakeupTimer = [NSTimer scheduledTimerWithTimeInterval:(1.0 / 60.0)
                                                       repeats:NO
                                                         block:^(NSTimer * _Nonnull t) {
            (void)t;
            [weakSelf setNeedsDisplay:YES];
        }];
        return;
    }

    float next = cui_next_wakeup(_ui);
    if (next >= 0.0f) {
        double delay = next < 0.016f ? 0.016 : (double)next;
        __weak typeof(self) weakSelf = self;
        _wakeupTimer = [NSTimer scheduledTimerWithTimeInterval:delay
                                                       repeats:NO
                                                         block:^(NSTimer * _Nonnull t) {
            (void)t;
            [weakSelf setNeedsDisplay:YES];
        }];
    }
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    if (!_ui || !_sw || _shutDown) return;

    NSRect bounds = self.bounds;
    if (bounds.size.width <= 1.0 || bounds.size.height <= 1.0) return;

    CGFloat scale = self.window ? self.window.backingScaleFactor : 2.0;
    if (scale <= 0.0) scale = 1.0;

    int pw = (int)llround(bounds.size.width * scale);
    int ph = (int)llround(bounds.size.height * scale);
    if (pw <= 0 || ph <= 0) return;

    if (pw != _pixelW || ph != _pixelH || !_pixels) {
        free(_pixels);
        _pixels = (uint8_t *)calloc((size_t)pw * (size_t)ph * 4u, 1);
        _pixelW = pw;
        _pixelH = ph;
        if (!_pixels) return;
    }

    CFTimeInterval now = CACurrentMediaTime();
    float dt = (float)(now - _lastFrameTime);
    if (dt < 0.0f || dt > 0.1f) dt = 1.0f / 60.0f;
    _lastFrameTime = now;

    cui_set_viewport(_ui, (float)bounds.size.width, (float)bounds.size.height, (float)scale);
    [self pumpAccessibilityPress];
    cui_begin_frame(_ui, dt);
    snap_a11y_begin();
    if (_composeFn) {
        _composeFn(_ui, _userData);
    }
    cui_end_frame(_ui);

    const cui_draw_data *dd = cui_get_draw_data(_ui);
    int stride = pw * 4;
    cui_sw_render(_sw, dd, _pixels, pw, ph, stride, CUI_SW_RGBA);

    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGDataProviderRef provider = CGDataProviderCreateWithData(NULL, _pixels, (size_t)stride * (size_t)ph, NULL);
    CGImageRef img = CGImageCreate((size_t)pw, (size_t)ph, 8, 32, (size_t)stride, cs,
                                   kCGBitmapByteOrderDefault | kCGImageAlphaPremultipliedLast,
                                   provider, NULL, false, kCGRenderingIntentDefault);

    CGContextRef cg = [[NSGraphicsContext currentContext] CGContext];
    if (cg && img) {
        CGContextSaveGState(cg);
        /* Flip back because SnapCuiView isFlipped = YES */
        CGContextTranslateCTM(cg, 0.0, bounds.size.height);
        CGContextScaleCTM(cg, 1.0, -1.0);
        CGContextDrawImage(cg, CGRectMake(0, 0, bounds.size.width, bounds.size.height), img);
        CGContextRestoreGState(cg);
    }

    if (img) CGImageRelease(img);
    CGDataProviderRelease(provider);
    CGColorSpaceRelease(cs);

    [self scheduleWakeup];
}

/* ---- Input forwarding ---- */

- (NSPoint)localPointFromEvent:(NSEvent *)event {
    return [self convertPoint:event.locationInWindow fromView:nil];
}

- (void)mouseMoved:(NSEvent *)event {
    if (!_ui) return;
    NSPoint p = [self localPointFromEvent:event];
    cui_input_mouse_move(_ui, (float)p.x, (float)p.y);
    [self setNeedsDisplay:YES];
}

- (void)mouseDragged:(NSEvent *)event {
    [self mouseMoved:event];
}

- (void)mouseExited:(NSEvent *)event {
    (void)event;
    if (!_ui) return;
    cui_input_mouse_leave(_ui);
    [self setNeedsDisplay:YES];
}

- (void)mouseDown:(NSEvent *)event {
    if (!_ui) return;
    [self.window makeFirstResponder:self];
    NSPoint p = [self localPointFromEvent:event];
    cui_input_mouse_move(_ui, (float)p.x, (float)p.y);
    cui_input_mouse_button(_ui, CUI_MOUSE_LEFT, true);
    [self setNeedsDisplay:YES];
}

- (void)mouseUp:(NSEvent *)event {
    if (!_ui) return;
    NSPoint p = [self localPointFromEvent:event];
    cui_input_mouse_move(_ui, (float)p.x, (float)p.y);
    cui_input_mouse_button(_ui, CUI_MOUSE_LEFT, false);
    [self setNeedsDisplay:YES];
}

- (void)rightMouseDown:(NSEvent *)event {
    if (!_ui) return;
    NSPoint p = [self localPointFromEvent:event];
    cui_input_mouse_move(_ui, (float)p.x, (float)p.y);
    cui_input_mouse_button(_ui, CUI_MOUSE_RIGHT, true);
    [self setNeedsDisplay:YES];
}

- (void)rightMouseUp:(NSEvent *)event {
    if (!_ui) return;
    NSPoint p = [self localPointFromEvent:event];
    cui_input_mouse_move(_ui, (float)p.x, (float)p.y);
    cui_input_mouse_button(_ui, CUI_MOUSE_RIGHT, false);
    [self setNeedsDisplay:YES];
}

- (void)scrollWheel:(NSEvent *)event {
    if (!_ui) return;
    float dx = (float)event.scrollingDeltaX;
    float dy = (float)event.scrollingDeltaY;
    if (event.hasPreciseScrollingDeltas) {
        dx *= 0.15f;
        dy *= 0.15f;
    }
    cui_input_scroll(_ui, dx, dy);
    [self setNeedsDisplay:YES];
}

- (void)keyDown:(NSEvent *)event {
    if (!_ui) return;
    cui_key k = key_from_keycode(event.keyCode);
    int mods = mods_from_event(event.modifierFlags);
    if (k != CUI_KEY_NONE) {
        cui_input_key(_ui, k, true, mods);
    }
    if (!(mods & (CUI_MOD_SUPER | CUI_MOD_CTRL))) {
        if (cui_wants_keyboard(_ui)) {
            [self interpretKeyEvents:@[event]];
        } else {
            NSString *chars = event.characters;
            if (chars.length > 0) {
                unichar ch = [chars characterAtIndex:0];
                if (ch >= 0x20 && ch != 0x7f && (ch < 0xF700 || ch > 0xF8FF)) {
                    cui_input_text(_ui, chars.UTF8String);
                }
            }
        }
    }
    [self setNeedsDisplay:YES];
}

- (void)keyUp:(NSEvent *)event {
    if (!_ui) return;
    cui_key k = key_from_keycode(event.keyCode);
    if (k != CUI_KEY_NONE) {
        cui_input_key(_ui, k, false, mods_from_event(event.modifierFlags));
        [self setNeedsDisplay:YES];
    }
}

/* ---- NSTextInputClient (Vietnamese Telex/VNI & macOS IME support) ---- */

- (void)insertText:(id)string replacementRange:(NSRange)replacementRange {
    (void)replacementRange;
    [_markedText setString:@""];
    _markedSelectedRange = NSMakeRange(0, 0);
    if (!_ui) return;
    NSString *str = [string isKindOfClass:[NSAttributedString class]]
        ? [(NSAttributedString *)string string]
        : (NSString *)string;
    if (![str isKindOfClass:[NSString class]] || str.length == 0) return;
    unichar first = [str characterAtIndex:0];
    if (first >= 0x20 && first != 0x7f && (first < 0xF700 || first > 0xF8FF)) {
        const char *utf8 = str.UTF8String;
        if (utf8 && utf8[0]) {
            cui_input_text(_ui, utf8);
            [self setNeedsDisplay:YES];
        }
    }
}

- (void)doCommandBySelector:(SEL)selector {
    /* Navigation/editing keys are already forwarded via cui_input_key. */
    (void)selector;
}

- (void)setMarkedText:(id)string selectedRange:(NSRange)selectedRange replacementRange:(NSRange)replacementRange {
    (void)replacementRange;
    NSString *str = [string isKindOfClass:[NSAttributedString class]]
        ? [(NSAttributedString *)string string]
        : (NSString *)string;
    [_markedText setString:[str isKindOfClass:[NSString class]] ? str : @""];
    _markedSelectedRange = selectedRange;
}

- (void)unmarkText {
    [_markedText setString:@""];
    _markedSelectedRange = NSMakeRange(0, 0);
}

- (NSRange)selectedRange {
    return _markedSelectedRange;
}

- (NSRange)markedRange {
    if (_markedText.length == 0) return NSMakeRange(NSNotFound, 0);
    return NSMakeRange(0, _markedText.length);
}

- (BOOL)hasMarkedText {
    return _markedText.length > 0;
}

- (nullable NSAttributedString *)attributedSubstringForProposedRange:(NSRange)range
                                                        actualRange:(nullable NSRangePointer)actualRange {
    (void)range;
    (void)actualRange;
    return nil;
}

- (NSArray<NSAttributedStringKey> *)validAttributesForMarkedText {
    return @[];
}

- (NSRect)firstRectForCharacterRange:(NSRange)range actualRange:(nullable NSRangePointer)actualRange {
    (void)range;
    (void)actualRange;
    NSRect local = NSMakeRect(_imeCaretRect.x, _imeCaretRect.y,
                              MAX(1.0f, _imeCaretRect.w), MAX(16.0f, _imeCaretRect.h));
    if (!self.window) return local;
    NSRect inWin = [self convertRect:local toView:nil];
    return [self.window convertRectToScreen:inWin];
}

- (NSUInteger)characterIndexForPoint:(NSPoint)point {
    (void)point;
    return NSNotFound;
}

@end
