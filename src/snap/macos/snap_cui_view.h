/* Wada Snap — AppKit NSView embedding CUI 1.4.0 with reusable software framebuffer. */
#ifndef SNAP_CUI_VIEW_H
#define SNAP_CUI_VIEW_H

#import <Cocoa/Cocoa.h>
#include <cui.h>

typedef void (*snap_cui_compose_fn)(cui_ctx *ui, void *user);

@interface SnapCuiView : NSView <NSTextInputClient>
- (instancetype)initWithFrame:(NSRect)frame
                   lightTheme:(BOOL)lightTheme
                    composeFn:(snap_cui_compose_fn)composeFn
                     userData:(void *)userData;
- (void)setLightTheme:(BOOL)lightTheme;
- (void)requestRedraw;
- (void)shutdown;
@end

#endif /* SNAP_CUI_VIEW_H */
