#import "snap_overlay.h"
#import "snap_windows.h"

#import <QuartzCore/QuartzCore.h>
#include <string.h>

@interface SnapClickThroughPanel : NSPanel
@end

@implementation SnapClickThroughPanel
- (BOOL)canBecomeKeyWindow { return NO; }
- (BOOL)canBecomeMainWindow { return NO; }
@end

/* A behind-window blur ignores its layer's cornerRadius at the corners and the
 * window shadow follows the unmasked rectangle. A stretchable mask image is
 * what NSVisualEffectView honours for both. */
static NSImage *snap_rounded_mask(CGFloat radius) {
    CGFloat edge = radius * 2.0 + 1.0;
    NSImage *img = [NSImage imageWithSize:NSMakeSize(edge, edge) flipped:NO
                           drawingHandler:^BOOL(NSRect r) {
        [[NSColor blackColor] setFill];
        [[NSBezierPath bezierPathWithRoundedRect:r xRadius:radius yRadius:radius] fill];
        return YES;
    }];
    img.capInsets = NSEdgeInsetsMake(radius, radius, radius, radius);
    img.resizingMode = NSImageResizingModeStretch;
    return img;
}

/* ---- Frosted Destination Preview View ---- */

@interface SnapDestinationView : NSView
@property (nonatomic, assign) BOOL lightTheme;
@end

@implementation SnapDestinationView {
    NSVisualEffectView *_blurView;
}

- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;
    self.wantsLayer = YES;
    self.layer.cornerRadius = 14.0;
    self.layer.masksToBounds = YES;

    _blurView = [[NSVisualEffectView alloc] initWithFrame:self.bounds];
    _blurView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    _blurView.blendingMode = NSVisualEffectBlendingModeBehindWindow;
    _blurView.state = NSVisualEffectStateActive;
    _blurView.material = NSVisualEffectMaterialSelection;
    _blurView.alphaValue = 0.55;
    [self addSubview:_blurView];
    return self;
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect bounds = NSInsetRect(self.bounds, 1.5, 1.5);
    NSBezierPath *path = [NSBezierPath bezierPathWithRoundedRect:bounds xRadius:13.0 yRadius:13.0];

    NSColor *tint = self.lightTheme
        ? [NSColor colorWithSRGBRed:0.12 green:0.46 blue:0.98 alpha:0.14]
        : [NSColor colorWithSRGBRed:0.24 green:0.58 blue:1.00 alpha:0.18];
    NSColor *border = self.lightTheme
        ? [NSColor colorWithSRGBRed:0.10 green:0.44 blue:0.96 alpha:0.88]
        : [NSColor colorWithSRGBRed:0.42 green:0.72 blue:1.00 alpha:0.92];
    NSColor *innerHighlight = [NSColor colorWithWhite:1.0 alpha:self.lightTheme ? 0.45 : 0.18];

    [tint setFill];
    [path fill];

    [border setStroke];
    path.lineWidth = 2.0;
    [path stroke];

    NSBezierPath *inner = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(bounds, 2.0, 2.0)
                                                          xRadius:11.0
                                                          yRadius:11.0];
    [innerHighlight setStroke];
    inner.lineWidth = 1.0;
    [inner stroke];
}
@end

/* ---- Frosted Tray Content View ---- */

@interface SnapTrayContentView : NSView {
    snap_rect _panelRect;
    int _cardCount;
    snap_tray_card _cards[SNAP_MAX_STACKS];
    int _tileCount;
    snap_tray_zone_tile _tiles[SNAP_MAX_STACKS * 24];
    int _rearCount;
    snap_tray_rear_tab _rears[SNAP_MAX_STACKS * SNAP_MAX_STACK_ITEMS];
    NSMutableArray<NSString *> *_rearTitles;
    snap_tray_hit _hit;
    double _dwellProgress;
    BOOL _hasData;
}
@property (nonatomic, assign) BOOL lightTheme;
- (void)updateGeometry:(const snap_tray_geometry *)geom
               layouts:(const snap_layout_set *)layouts
             activeHit:(const snap_tray_hit *)hit
         dwellProgress:(double)dwellProgress;
@end

@implementation SnapTrayContentView

- (BOOL)isFlipped { return YES; }

- (void)updateGeometry:(const snap_tray_geometry *)geom
               layouts:(const snap_layout_set *)layouts
             activeHit:(const snap_tray_hit *)hit
         dwellProgress:(double)dwellProgress {
    if (geom && layouts) {
        _panelRect = geom->panel_rect;
        _cardCount = geom->card_count;
        if (_cardCount > 0) {
            memcpy(_cards, geom->cards, (size_t)_cardCount * sizeof(_cards[0]));
        }
        _tileCount = geom->tile_count;
        if (_tileCount > 0) {
            memcpy(_tiles, geom->tiles, (size_t)_tileCount * sizeof(_tiles[0]));
        }
        _rearCount = geom->rear_count;
        if (_rearCount > 0) {
            memcpy(_rears, geom->rears, (size_t)_rearCount * sizeof(_rears[0]));
            if (!_rearTitles) {
                _rearTitles = [NSMutableArray arrayWithCapacity:(NSUInteger)_rearCount];
            } else {
                [_rearTitles removeAllObjects];
            }
            for (int r = 0; r < _rearCount; r++) {
                int li = snap_layout_find(layouts, _rears[r].layout_id);
                NSString *t = (li >= 0) ? [NSString stringWithUTF8String:layouts->items[li].name] : @"";
                [_rearTitles addObject:(t ?: @"")];
            }
        } else {
            [_rearTitles removeAllObjects];
        }
        if (hit) _hit = *hit;
        else memset(&_hit, 0, sizeof _hit);
        _dwellProgress = dwellProgress;
        _hasData = YES;
    } else {
        _hasData = NO;
        _cardCount = 0;
        _tileCount = 0;
        _rearCount = 0;
        [_rearTitles removeAllObjects];
    }
    [self setNeedsDisplay:YES];
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    if (!_hasData) return;

    NSRect bounds = self.bounds;

    /* Crisp hairline rim around the frosted glass pill */
    NSBezierPath *rim = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(bounds, 0.75, 0.75)
                                                        xRadius:17.5
                                                        yRadius:17.5];
    NSColor *rimColor = self.lightTheme
        ? [NSColor colorWithWhite:0.0 alpha:0.10]
        : [NSColor colorWithWhite:1.0 alpha:0.16];
    [rimColor setStroke];
    rim.lineWidth = 1.0;
    [rim stroke];

    double ox = _panelRect.x;
    double oy = _panelRect.y;

    /* Zones sit straight on the glass: spacing separates layouts, so there is
     * no card box around each one. Idle zones are light enough to read as
     * available rather than disabled. */
    NSColor *tileBg = self.lightTheme
        ? [NSColor colorWithWhite:0.0 alpha:0.07]
        : [NSColor colorWithWhite:1.0 alpha:0.10];
    NSColor *tileBorder = self.lightTheme
        ? [NSColor colorWithWhite:0.0 alpha:0.16]
        : [NSColor colorWithWhite:1.0 alpha:0.22];

    NSColor *tileActiveBg = self.lightTheme
        ? [NSColor colorWithSRGBRed:0.10 green:0.47 blue:0.98 alpha:0.92]
        : [NSColor colorWithSRGBRed:0.26 green:0.60 blue:1.00 alpha:0.94];
    NSColor *tileActiveBorder = [NSColor colorWithWhite:1.0 alpha:0.65];

    NSColor *rearBg = self.lightTheme
        ? [NSColor colorWithWhite:0.0 alpha:0.07]
        : [NSColor colorWithWhite:1.0 alpha:0.10];
    NSColor *rearHoverBg = self.lightTheme
        ? [NSColor colorWithSRGBRed:0.10 green:0.47 blue:0.98 alpha:0.24]
        : [NSColor colorWithSRGBRed:0.26 green:0.60 blue:1.00 alpha:0.28];

    NSMutableParagraphStyle *centerPara = [[NSMutableParagraphStyle alloc] init];
    centerPara.alignment = NSTextAlignmentCenter;
    centerPara.lineBreakMode = NSLineBreakByTruncatingTail;
    NSFont *rearFont = [NSFont systemFontOfSize:9.5 weight:NSFontWeightMedium];
    NSDictionary *rearAttrsNormal = @{
        NSFontAttributeName: rearFont,
        NSForegroundColorAttributeName: self.lightTheme ? [NSColor colorWithWhite:0.20 alpha:0.9]
                                                        : [NSColor colorWithWhite:0.86 alpha:0.9],
        NSParagraphStyleAttributeName: centerPara
    };
    NSDictionary *rearAttrsHover = @{
        NSFontAttributeName: rearFont,
        NSForegroundColorAttributeName: [NSColor whiteColor],
        NSParagraphStyleAttributeName: centerPara
    };

    for (int c = 0; c < _cardCount; c++) {
        const snap_tray_card *card = &_cards[c];

        for (int i = 0; i < card->zone_count; i++) {
            const snap_tray_zone_tile *t = &_tiles[card->zone_start + i];
            NSRect tr = NSInsetRect(NSMakeRect(t->tile_rect.x - ox, t->tile_rect.y - oy,
                                               t->tile_rect.w, t->tile_rect.h), 0.75, 0.75);
            BOOL hovered = (_hit.kind == SNAP_HIT_ZONE &&
                            _hit.stack_index == t->stack_index &&
                            _hit.layout_index == t->layout_index &&
                            _hit.zone_index == t->zone_index);
            NSBezierPath *tp = [NSBezierPath bezierPathWithRoundedRect:tr xRadius:5.0 yRadius:5.0];
            [(hovered ? tileActiveBg : tileBg) setFill];
            [tp fill];
            [(hovered ? tileActiveBorder : tileBorder) setStroke];
            tp.lineWidth = hovered ? 1.25 : 0.75;
            [tp stroke];
        }

        /* Stacked rear layout pills below the card */
        for (int r = 0; r < card->rear_count; r++) {
            int rearIdx = card->rear_start + r;
            const snap_tray_rear_tab *tab = &_rears[rearIdx];
            NSRect rr = NSMakeRect(tab->rect.x - ox, tab->rect.y - oy,
                                   tab->rect.w, tab->rect.h);
            BOOL hovered = (_hit.kind == SNAP_HIT_REAR_LAYOUT &&
                            _hit.stack_index == tab->stack_index &&
                            _hit.slot_index == tab->slot_index);
            NSBezierPath *rp = [NSBezierPath bezierPathWithRoundedRect:rr xRadius:5.0 yRadius:5.0];
            [(hovered ? rearHoverBg : rearBg) setFill];
            [rp fill];

            if (hovered && _dwellProgress > 0.0) {
                NSRect prog = rr;
                prog.size.width = rr.size.width * MIN(1.0, MAX(0.0, _dwellProgress));
                NSBezierPath *pp = [NSBezierPath bezierPathWithRoundedRect:prog xRadius:5.0 yRadius:5.0];
                [tileActiveBg setFill];
                [pp fill];
            }

            if ((NSUInteger)rearIdx < _rearTitles.count) {
                NSString *title = _rearTitles[(NSUInteger)rearIdx];
                if (title.length > 0) {
                    NSRect textRect = NSMakeRect(rr.origin.x + 3.0, rr.origin.y + 2.5,
                                                 rr.size.width - 6.0, rr.size.height - 4.0);
                    [title drawInRect:textRect withAttributes:(hovered ? rearAttrsHover : rearAttrsNormal)];
                }
            }
        }
    }
}

@end

/* ---- Floating Status Toast View ---- */

@interface SnapToastContentView : NSView
@property (nonatomic, assign) BOOL lightTheme;
@property (nonatomic, copy) NSString *message;
@end

@implementation SnapToastContentView

- (BOOL)isFlipped { return YES; }

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect bounds = self.bounds;
    NSBezierPath *rim = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(bounds, 0.75, 0.75)
                                                        xRadius:14.0
                                                        yRadius:14.0];
    NSColor *rimColor = self.lightTheme
        ? [NSColor colorWithWhite:0.0 alpha:0.12]
        : [NSColor colorWithWhite:1.0 alpha:0.18];
    [rimColor setStroke];
    rim.lineWidth = 1.0;
    [rim stroke];

    if (self.message.length == 0) return;
    NSMutableParagraphStyle *para = [[NSMutableParagraphStyle alloc] init];
    para.alignment = NSTextAlignmentCenter;
    para.lineBreakMode = NSLineBreakByTruncatingTail;
    NSDictionary *attrs = @{
        NSFontAttributeName: [NSFont systemFontOfSize:13.0 weight:NSFontWeightMedium],
        NSForegroundColorAttributeName: self.lightTheme
            ? [NSColor colorWithWhite:0.10 alpha:0.95]
            : [NSColor colorWithWhite:0.96 alpha:0.95],
        NSParagraphStyleAttributeName: para
    };
    NSSize sz = [self.message sizeWithAttributes:attrs];
    NSRect tr = NSMakeRect(16.0, (bounds.size.height - sz.height) * 0.5 - 1.0,
                           bounds.size.width - 32.0, sz.height + 2.0);
    [self.message drawInRect:tr withAttributes:attrs];
}

@end

/* ---- Overlay Controller ---- */

@implementation SnapOverlayController {
    SnapClickThroughPanel *_destPanel;
    SnapDestinationView *_destView;
    SnapClickThroughPanel *_trayPanel;
    NSVisualEffectView *_trayBlur;
    SnapTrayContentView *_trayView;
    SnapClickThroughPanel *_toastPanel;
    NSVisualEffectView *_toastBlur;
    SnapToastContentView *_toastView;
    NSTimer *_toastTimer;
    BOOL _lightTheme;
    BOOL _destVisible;
    BOOL _trayVisible;
    NSRect _lastTrayFrame;
    NSRect _lastDestFrame;
}

- (SnapClickThroughPanel *)makePanelWithLevel:(NSWindowLevel)level {
    SnapClickThroughPanel *p = [[SnapClickThroughPanel alloc]
        initWithContentRect:NSMakeRect(0, 0, 100, 100)
                  styleMask:(NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel)
                    backing:NSBackingStoreBuffered
                      defer:YES];
    p.opaque = NO;
    p.backgroundColor = [NSColor clearColor];
    p.hasShadow = NO;
    p.ignoresMouseEvents = YES;
    p.hidesOnDeactivate = NO;
    p.level = level;
    p.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces |
                           NSWindowCollectionBehaviorFullScreenAuxiliary |
                           NSWindowCollectionBehaviorTransient |
                           NSWindowCollectionBehaviorIgnoresCycle;
    return p;
}

- (void)applyAppearance {
    NSAppearanceName name = _lightTheme ? NSAppearanceNameVibrantLight : NSAppearanceNameVibrantDark;
    NSAppearance *app = [NSAppearance appearanceNamed:name];
    _trayPanel.appearance = app;
    _destPanel.appearance = app;
    _toastPanel.appearance = app;
    NSVisualEffectMaterial mat = _lightTheme ? NSVisualEffectMaterialPopover : NSVisualEffectMaterialHUDWindow;
    _trayBlur.material = mat;
    _toastBlur.material = mat;
}

- (instancetype)initWithLightTheme:(BOOL)lightTheme {
    self = [super init];
    if (!self) return nil;
    _lightTheme = lightTheme;

    _destPanel = [self makePanelWithLevel:NSFloatingWindowLevel];
    _destView = [[SnapDestinationView alloc] initWithFrame:NSMakeRect(0, 0, 100, 100)];
    _destView.lightTheme = lightTheme;
    _destPanel.contentView = _destView;

    _trayPanel = [self makePanelWithLevel:NSFloatingWindowLevel + 1];
    _trayPanel.hasShadow = YES;

    _trayBlur = [[NSVisualEffectView alloc] initWithFrame:NSMakeRect(0, 0, 100, 100)];
    _trayBlur.blendingMode = NSVisualEffectBlendingModeBehindWindow;
    _trayBlur.state = NSVisualEffectStateActive;
    _trayBlur.maskImage = snap_rounded_mask(18.0);

    _trayView = [[SnapTrayContentView alloc] initWithFrame:_trayBlur.bounds];
    _trayView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    _trayView.lightTheme = lightTheme;
    [_trayBlur addSubview:_trayView];

    _trayPanel.contentView = _trayBlur;

    _toastPanel = [self makePanelWithLevel:NSFloatingWindowLevel + 2];
    _toastPanel.hasShadow = YES;

    _toastBlur = [[NSVisualEffectView alloc] initWithFrame:NSMakeRect(0, 0, 260, 40)];
    _toastBlur.blendingMode = NSVisualEffectBlendingModeBehindWindow;
    _toastBlur.state = NSVisualEffectStateActive;
    _toastBlur.maskImage = snap_rounded_mask(14.0);

    _toastView = [[SnapToastContentView alloc] initWithFrame:_toastBlur.bounds];
    _toastView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    _toastView.lightTheme = lightTheme;
    [_toastBlur addSubview:_toastView];

    _toastPanel.contentView = _toastBlur;

    [self applyAppearance];
    return self;
}

- (void)setLightTheme:(BOOL)lightTheme {
    _lightTheme = lightTheme;
    _destView.lightTheme = lightTheme;
    _trayView.lightTheme = lightTheme;
    _toastView.lightTheme = lightTheme;
    [self applyAppearance];
    [_destView setNeedsDisplay:YES];
    [_trayView setNeedsDisplay:YES];
    [_toastView setNeedsDisplay:YES];
}

- (void)showTray:(const snap_tray_geometry *)geom
         layouts:(const snap_layout_set *)layouts
       activeHit:(const snap_tray_hit *)hit
   dwellProgress:(double)dwellProgress {
    if (!geom || geom->panel_rect.w <= 0 || geom->panel_rect.h <= 0) {
        [_trayPanel orderOut:nil];
        _trayVisible = NO;
        _lastTrayFrame = NSZeroRect;
        return;
    }
    NSRect frame = snap_rect_to_appkit(geom->panel_rect);
    BOOL firstShow = !_trayVisible;
    BOOL resized = firstShow || !NSEqualRects(_lastTrayFrame, frame);
    if (resized) {
        _lastTrayFrame = frame;
        [_trayPanel setFrame:frame display:NO];
        _trayBlur.frame = NSMakeRect(0, 0, frame.size.width, frame.size.height);
        _trayView.frame = _trayBlur.bounds;
    }
    [_trayView updateGeometry:geom layouts:layouts activeHit:hit dwellProgress:dwellProgress];
    if (resized) {
        /* The shadow is taken from what the window last drew; redraw at the new
         * size first, or it keeps the previous shape. */
        [_trayPanel display];
        [_trayPanel invalidateShadow];
    }

    if (firstShow) {
        _trayVisible = YES;
        _trayPanel.alphaValue = 0.0;
        [_trayPanel orderFrontRegardless];
        [_trayPanel invalidateShadow];
        [NSAnimationContext runAnimationGroup:^(NSAnimationContext *ctx) {
            ctx.duration = 0.12;
            ctx.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
            _trayPanel.animator.alphaValue = 1.0;
        } completionHandler:nil];
    }
}

- (void)showDestination:(snap_rect)destRect {
    if (destRect.w <= 0 || destRect.h <= 0) {
        [self hideDestination];
        return;
    }
    NSRect frame = snap_rect_to_appkit(destRect);
    if (_destVisible && NSEqualRects(_lastDestFrame, frame)) {
        return;
    }
    _lastDestFrame = frame;
    if (!_destVisible) {
        _destVisible = YES;
        [_destPanel setFrame:frame display:YES];
        _destView.frame = NSMakeRect(0, 0, frame.size.width, frame.size.height);
        _destPanel.alphaValue = 0.0;
        [_destPanel orderFrontRegardless];
        [NSAnimationContext runAnimationGroup:^(NSAnimationContext *ctx) {
            ctx.duration = 0.11;
            ctx.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
            _destPanel.animator.alphaValue = 1.0;
        } completionHandler:nil];
    } else {
        [NSAnimationContext runAnimationGroup:^(NSAnimationContext *ctx) {
            ctx.duration = 0.11;
            ctx.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
            [_destPanel.animator setFrame:frame display:YES];
        } completionHandler:nil];
    }
    [_destView setNeedsDisplay:YES];
}

- (void)hideDestination {
    _destVisible = NO;
    _lastDestFrame = NSZeroRect;
    [_destPanel orderOut:nil];
}

- (void)hideAll {
    _destVisible = NO;
    _trayVisible = NO;
    _lastDestFrame = NSZeroRect;
    _lastTrayFrame = NSZeroRect;
    [_destPanel orderOut:nil];
    [_trayPanel orderOut:nil];
}

- (void)showToast:(const char *)message onDisplay:(snap_rect)visibleFrame {
    if (!message || !message[0] || visibleFrame.w <= 0.0 || visibleFrame.h <= 0.0) return;
    NSString *nsMsg = [NSString stringWithUTF8String:message];
    if (!nsMsg.length) return;

    NSDictionary *attrs = @{NSFontAttributeName: [NSFont systemFontOfSize:13.0 weight:NSFontWeightMedium]};
    NSSize textSz = [nsMsg sizeWithAttributes:attrs];
    double maxW = MIN(520.0, visibleFrame.w - 48.0);
    double w = MIN(maxW, MAX(180.0, ceil(textSz.width) + 38.0));
    double h = 40.0;
    double x = floor(visibleFrame.x + (visibleFrame.w - w) * 0.5 + 0.5);
    double y = floor(visibleFrame.y + visibleFrame.h - h - 28.0 + 0.5);

    NSRect frame = snap_rect_to_appkit((snap_rect){x, y, w, h});
    [_toastPanel setFrame:frame display:NO];
    _toastBlur.frame = NSMakeRect(0, 0, frame.size.width, frame.size.height);
    _toastView.frame = _toastBlur.bounds;
    _toastView.message = nsMsg;
    [_toastView setNeedsDisplay:YES];
    [_toastPanel display];

    [_toastTimer invalidate];
    _toastPanel.alphaValue = 0.0;
    [_toastPanel orderFrontRegardless];
    [_toastPanel invalidateShadow];
    [NSAnimationContext runAnimationGroup:^(NSAnimationContext *ctx) {
        ctx.duration = 0.14;
        ctx.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
        _toastPanel.animator.alphaValue = 1.0;
    } completionHandler:nil];

    __weak typeof(self) weakSelf = self;
    _toastTimer = [NSTimer scheduledTimerWithTimeInterval:2.6 repeats:NO block:^(NSTimer * _Nonnull t) {
        (void)t;
        [weakSelf hideToastAnimated];
    }];
}

- (void)hideToastAnimated {
    [_toastTimer invalidate];
    _toastTimer = nil;
    SnapClickThroughPanel *panel = _toastPanel;
    [NSAnimationContext runAnimationGroup:^(NSAnimationContext *ctx) {
        ctx.duration = 0.22;
        ctx.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseIn];
        panel.animator.alphaValue = 0.0;
    } completionHandler:^{
        if (panel.alphaValue <= 0.05) {
            [panel orderOut:nil];
        }
    }];
}

- (void)hideToast {
    [_toastTimer invalidate];
    _toastTimer = nil;
    [_toastPanel orderOut:nil];
}

@end
