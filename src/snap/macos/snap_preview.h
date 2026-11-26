#ifndef SNAP_PREVIEW_H
#define SNAP_PREVIEW_H

/* Development: show the drag tray on screen without a drag, following the
 * mouse for hover and the drop target. Needs no Accessibility or Input
 * Monitoring, and runs beside an installed copy. Returns when quit. */
int snap_preview_tray_run(void);

#endif /* SNAP_PREVIEW_H */
