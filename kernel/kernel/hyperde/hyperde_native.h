#ifndef HYPERDE_NATIVE_H
#define HYPERDE_NATIVE_H

#ifdef __cplusplus
extern "C" {
#endif

/* Native framebuffer desktop driver for the HyperDE (Wayland/X11) sessions.
 * main.c starts it instead of the legacy fb_desktop fallback when a real
 * HyperDE session was selected and the no-desktop boot entry was not used. */
void hyperde_native_init(void);
int  hyperde_native_active(void);
void hyperde_native_pump(void);

#ifdef __cplusplus
}
#endif

#endif
