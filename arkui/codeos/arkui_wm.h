/* arkui_wm.h — ArkUI canvas bound to the CodeOS user-window bridge.
 *
 * The kernel exposes fds 3 (commands) and 4 (events) to any userspace
 * process that calls sys_wm_attach().  This adapter is the only place that
 * knows the wire format; the layout and render engine stay platform-neutral.
 */
#ifndef ARKUI_WM_H
#define ARKUI_WM_H

#include "arkui.h"

#include <stdint.h>

/* Returns 1 when the bridge is armed, 0 when running headless. */
int ark_wm_attach(void);

/* Opens a window and waits for WM_EVENT_CONN.  Returns the handle or -1. */
int ark_wm_create(int width, int height, const char *title);

/* Binds a canvas that paints into the given window. */
void ark_wm_bind(ArkCanvas *canvas, int window);

/* Marks the window dirty so the compositor presents the painted frame. */
void ark_wm_flush(int window);

/* Reads one or more pending events; returns the byte count. */
int ark_wm_event(uint8_t *buf, int max);

void ark_wm_close(int window);

#endif /* ARKUI_WM_H */
