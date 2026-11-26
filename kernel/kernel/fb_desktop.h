#ifndef FB_DESKTOP_H
#define FB_DESKTOP_H

/* Framebuffer fallback desktop.  Used only when the Qt6 desktop cannot be
 * linked (no prebuilt QtCore/Gui/Widgets archives in this checkout) or when
 * the no-desktop boot entry is selected.  It owns the small launcher chrome
 * and the keyboard shortcuts; window painting still goes through user_wm. */
void fb_desktop_tick(void);

#endif /* FB_DESKTOP_H */
