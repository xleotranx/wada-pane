/* Wada Snap — AppKit NSView embedding CUI 1.4.0 with reusable software framebuffer. */
#ifndef SNAP_CUI_VIEW_H
#define SNAP_CUI_VIEW_H

#import <Cocoa/Cocoa.h>
#include <cui.h>

typedef void (*snap_cui_compose_fn)(cui_ctx *ui, void *user);

/* Accessibility recorder.
 *
 * CUI draws everything into one view, so AppKit cannot discover the controls
 * on its own. A compose function registers each control it draws, in reading
 * order, and the view publishes the list to the accessibility system as its
 * children. Registration is per frame: the view clears it before composing. */
typedef enum snap_a11y_role {
    SNAP_A11Y_BUTTON = 0,
    SNAP_A11Y_CHECKBOX,     /* value carries on/off */
    SNAP_A11Y_RADIO,        /* one option of a group; selected carries state */
    SNAP_A11Y_TEXT,
    SNAP_A11Y_TEXTFIELD,
    SNAP_A11Y_SLIDER
} snap_a11y_role;

typedef struct snap_a11y_item {
    int role;
    char label[160];
    char value[96];
    cui_rect frame;         /* view coordinates, y down (the view is flipped) */
    bool enabled;
    bool selected;
} snap_a11y_item;

#define SNAP_A11Y_MAX_ITEMS 96

/* Use this cursor at the end of the current frame instead of CUI's own. */
void snap_cui_set_cursor_override(NSCursor *cursor);

void snap_a11y_begin(void);
bool snap_a11y_add(int role, const char *label, const char *value,
                   cui_rect frame, bool enabled, bool selected);
int snap_a11y_count(void);
const snap_a11y_item *snap_a11y_at(int index);

@interface SnapCuiView : NSView <NSTextInputClient>
- (instancetype)initWithFrame:(NSRect)frame
                   lightTheme:(BOOL)lightTheme
                    composeFn:(snap_cui_compose_fn)composeFn
                     userData:(void *)userData;
- (void)setLightTheme:(BOOL)lightTheme;
- (void)requestRedraw;
- (void)shutdown;
/* Replay a drag of one accessibility element by `dy` points (diagnostics). */
- (void)a11yDragItemAtIndex:(NSInteger)index byY:(float)dy;

/* What the accessibility system will see for the current frame. */
- (NSArray<NSDictionary *> *)accessibilityTreeSnapshot;
@end

#endif /* SNAP_CUI_VIEW_H */
