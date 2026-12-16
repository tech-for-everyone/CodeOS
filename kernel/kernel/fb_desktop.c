/* fb_desktop.c — the framebuffer fallback desktop's launcher chrome.
 *
 * The canonical GUI is Qt6, but its static Core/Gui/Widgets archives are not
 * present in every checkout (see kernel/Makefile's QT6_CORE_ARCHIVES gate).
 * This file gives those boots a real desktop entry point instead of leaving
 * ArkUI reachable only by typing a shell command: a framed console, a dock
 * tile and the same Super+A shortcut the Qt launcher uses.  Both paths call
 * ace_probe_run(), so the desktop and the shell run the very same
 * /bin/ace-layout ELF.
 *
 * The console is confined to a viewport between the two chrome strips.  That
 * is what makes the desktop stay clean: shell output scrolls inside the
 * content area instead of lifting the dock (and a client window) off the
 * screen.  input_peek_event() lets the launcher claim Super+A from the queue
 * the shell shares; the keyboard driver's separate event ring is drained by
 * the pump and is never read by the shell's line editor.
 */
#include "fb_desktop.h"

#ifndef __aarch64__

#include <stdint.h>

#include "../arch/x86_64/fb.h"
#include "../drivers/input.h"
#include "../drivers/keyboard.h"
#include "../drivers/timer.h"
#include "kprintf.h"

/* Wayland compositor (C++).  Composes committed wl_shm surfaces when the
 * Wayland backend is active; a no-op when there are no mapped surfaces. */
extern int hyperde_config_backend(void);
extern int hyperde_wl_surface_count(void);
extern void hyperde_wl_compose(uint32_t *dst, uint32_t stride, uint32_t w,
                               uint32_t h, int clip_top, int clip_bottom);

/* Bit assigned by input.c's push_key_event() when Super is held. */
#define FB_DESKTOP_MOD_SUPER 8
#define FB_DESKTOP_LAUNCH_MS 3000

/* Both are whole character rows (16 px), so the console viewport lands on a
 * clean text boundary and no glyph is ever half-covered by chrome. */
#define FB_DESKTOP_BAR_H  32
#define FB_DESKTOP_DOCK_H 80

static uint64_t last_ace_launch;

static void fb_desktop_launch_ace(void)
{
    uint64_t now = timer_get_milliseconds();
    if (last_ace_launch && now - last_ace_launch < FB_DESKTOP_LAUNCH_MS)
        return;
    last_ace_launch = now;

    int ace_probe_run(void);
    /* The Super press and the 'a' press are still in the generic queue when
     * this runs; leaving them there would print stray input at the shell
     * prompt behind the new window. */
    input_flush_events();
    kprintf("fb-ui: ACE UI: launching /bin/ace-layout\n");
    ace_probe_run();
}

/* A calm, macOS-like frame: one dark title band, one dock strip, and a single
 * blue tile.  Colours deliberately avoid the ArkUI scene's probe tiles so the
 * live WM check can count painted pixels without confusing them for chrome. */
static void fb_desktop_draw(void)
{
    int w = (int)fb_getwidth();
    int h = (int)fb_getheight();
    if (w < 320 || h < 240)
        return;

    const uint32_t bar_bg     = 0x1C1C20;
    const uint32_t bar_edge   = 0x3A3A40;
    const uint32_t dock_bg    = 0x222226;
    const uint32_t dock_edge  = 0x34343A;
    const uint32_t tray_bg    = 0x2E2E33;
    const uint32_t tray_edge  = 0x4A4A52;
    const uint32_t shadow     = 0x101012;
    const uint32_t text_fg    = 0xF5F5F7;
    const uint32_t muted_fg   = 0x9A9AA3;
    const uint32_t ace_blue   = 0x0A84FF;
    const uint32_t ace_hilite = 0x5AB2FF;

    /* Title band.  The thin bottom rule gives the flat fill a little depth
     * without pretending to be a gradient we cannot blend. */
    fb_fillrect(0, 0, (uint32_t)w, FB_DESKTOP_BAR_H, bar_bg);
    fb_fillrect(0, FB_DESKTOP_BAR_H - 1, (uint32_t)w, 1, bar_edge);
    fb_drawstr_px(12, 9, "CodeOS Desktop", text_fg, bar_bg);
    if (w >= 460)
        fb_drawstr_px((uint32_t)(w - 152), 9, "Super+A : ACE UI",
                      muted_fg, bar_bg);

    /* Dock strip. */
    int dy = h - FB_DESKTOP_DOCK_H;
    fb_fillrect(0, (uint32_t)dy, (uint32_t)w, FB_DESKTOP_DOCK_H, dock_bg);
    fb_fillrect(0, (uint32_t)dy, (uint32_t)w, 1, dock_edge);

    /* Centred tray with a small offset shadow. */
    int tray_w = 288, tray_h = 56;
    int tray_x = (w - tray_w) / 2;
    int tray_y = dy + 12;
    fb_fillrect((uint32_t)(tray_x + 2), (uint32_t)(tray_y + 3),
                (uint32_t)tray_w, (uint32_t)tray_h, shadow);
    fb_fillrect((uint32_t)tray_x, (uint32_t)tray_y,
                (uint32_t)tray_w, (uint32_t)tray_h, tray_bg);
    fb_drawrect((uint32_t)tray_x, (uint32_t)tray_y,
                (uint32_t)tray_w, (uint32_t)tray_h, tray_edge);

    /* App tile: a rounded-looking blue square with a top/left highlight. */
    int tile_x = tray_x + 8, tile_y = tray_y + 8;
    fb_fillrect((uint32_t)(tile_x + 1), (uint32_t)(tile_y + 2), 40, 40, shadow);
    fb_fillrect((uint32_t)tile_x, (uint32_t)tile_y, 40, 40, ace_blue);
    fb_fillrect((uint32_t)(tile_x + 1), (uint32_t)(tile_y + 1), 38, 1, ace_hilite);
    fb_fillrect((uint32_t)(tile_x + 1), (uint32_t)(tile_y + 1), 1, 38, ace_hilite);
    fb_drawstr_px((uint32_t)(tile_x + 15), (uint32_t)(tile_y + 12),
                  "A", text_fg, ace_blue);

    fb_drawstr_px((uint32_t)(tile_x + 54), (uint32_t)(tray_y + 13),
                  "ACE UI", text_fg, tray_bg);
    fb_drawstr_px((uint32_t)(tile_x + 54), (uint32_t)(tray_y + 31),
                  "Super+A", muted_fg, tray_bg);

}

/* Hide the hardware/software cursor before drawing over its saved region, then
 * redraw it on top.  Without this the saved background becomes stale and the
 * old cursor image is left behind on every move (trail/ghost copies). */
static void fb_cursor_suspend(void) {
    extern void fb_cursor_hide(void);
    fb_cursor_hide();
}
static void fb_cursor_resume(void) {
    extern void fb_cursor_show(void);
    extern void fb_cursor_render(void);
    fb_cursor_show();
    fb_cursor_render();
}

void fb_desktop_tick(void)
{
    static int chrome_ready = 0;
    if (!chrome_ready) {
        fb_set_text_viewport(FB_DESKTOP_BAR_H, FB_DESKTOP_DOCK_H);
        chrome_ready = 1;
    }

    input_event_t ev;
    key_event_t kev;
    int launch = 0;

    /* The keyboard driver records modifier state in its own ring, which the
     * shell's line editor does not consume.  Drain it rather than peeking:
     * a shortcut arrives as Meta then 'a', so inspecting only the oldest
     * event would miss the combination whenever the Meta press is still at
     * the head.  The generic queue below is the one the shell shares. */
    while (keyboard_get_event(&kev)) {
        if (kev.pressed && kev.super &&
            (kev.keycode == 'a' || kev.keycode == 'A'))
            launch = 1;
    }

    /* Secondary path for input sources that only fill the generic queue. */
    if (input_peek_event(&ev) && ev.type == INPUT_EVENT_KEY &&
        (ev.data.key.modifiers & FB_DESKTOP_MOD_SUPER) &&
        (ev.data.key.key == 'a' || ev.data.key.key == 'A')) {
        input_get_event(&ev);
        launch = 1;
    }

    if (launch)
        fb_desktop_launch_ace();

    /* Redraw chrome beneath the cursor, not over it, to avoid trails. */
    fb_cursor_suspend();
    fb_desktop_draw();

    /* Wayland compositor: blit committed wl_shm surfaces on top of the desktop
     * but beneath the shell's later overlays.  The clip keeps the bar/dock
     * chrome intact; surfaces are no-ops until a client commits one. */
    if (hyperde_config_backend() == 1 && hyperde_wl_surface_count() > 0) {
        uint32_t *dst = fb_get_active_buffer();
        uint32_t w = fb_getwidth();
        uint32_t h = fb_getheight();
        int pitch = fb_get_pitch();
        uint32_t stride = pitch > 0 ? (uint32_t)pitch / 4u : w;
        if (dst && w && h) {
            int top = FB_DESKTOP_BAR_H;
            int bottom = (int)h - FB_DESKTOP_DOCK_H;
            hyperde_wl_compose(dst, stride, w, h, top, bottom);
        }
    }
    fb_cursor_resume();
}

#else /* __aarch64__ */

/* The ARM64 tree uses its own input and framebuffer drivers and has no Qt
 * fallback desktop path; keep the symbol defined for shared callers. */
void fb_desktop_tick(void) {}

#endif /* __aarch64__ */
