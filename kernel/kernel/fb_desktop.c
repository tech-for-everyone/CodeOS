/* fb_desktop.c — the framebuffer fallback desktop's launcher chrome.
 *
 * The canonical GUI is Qt6, but its static Core/Gui/Widgets archives are not
 * present in every checkout (see kernel/Makefile's QT6_CORE_ARCHIVES gate).
 * This file gives those boots a real desktop entry point instead of leaving
 * ArkUI reachable only by typing a shell command: a small dock tile and the
 * same Super+A shortcut the Qt launcher uses.  Both paths call ace_probe_run(),
 * so the desktop and the shell run the very same /bin/ace-layout ELF.
 *
 * Central to this design is input_peek_event(): the launcher claims only the
 * Super+A combination and leaves every other key in the input queue for the
 * shell's line editor.  Consuming the queue here would make the fallback
 * desktop unusable from the serial console.
 */
#include "fb_desktop.h"

#ifndef __aarch64__

#include <stdint.h>

#include "../arch/x86_64/fb.h"
#include "../drivers/input.h"
#include "../drivers/keyboard.h"
#include "../drivers/timer.h"
#include "kprintf.h"

/* Bit assigned by input.c's push_key_event() when Super is held. */
#define FB_DESKTOP_MOD_SUPER 8
#define FB_DESKTOP_LAUNCH_MS 3000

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

/* Small macOS-like dock strip.  Drawn before user_wm_tick() so a client
 * window covers it rather than the other way round.  The colours are chosen
 * not to collide with the ArkUI scene's probe tiles in ace_wm_check.py. */
static void fb_desktop_draw(void)
{
    int w = (int)fb_getwidth();
    int h = (int)fb_getheight();
    if (w < 200 || h < 160)
        return;

    const uint32_t bar_bg   = 0x1C1C20;
    const uint32_t dock_bg  = 0x2C2C2E;
    const uint32_t text_fg  = 0xF5F5F7;
    const uint32_t ace_blue = 0x0A84FF;

    fb_fillrect(0, 0, (uint32_t)w, 28, bar_bg);
    fb_drawstr_px(10, 7, "CodeOS Desktop", text_fg, bar_bg);
    if (w >= 420)
        fb_drawstr_px(w - 200, 7, "Super+A : ACE UI", text_fg, bar_bg);

    int tw = 132, th = 44;
    int tx = 12, ty = h - th - 12;
    fb_fillrect((uint32_t)tx, (uint32_t)ty, (uint32_t)tw, (uint32_t)th, dock_bg);
    fb_fillrect((uint32_t)(tx + 7), (uint32_t)(ty + 7), 30, 30, ace_blue);
    fb_drawstr_px(tx + 44, ty + 14, "ACE UI", text_fg, dock_bg);
}

void fb_desktop_tick(void)
{
    input_event_t ev;
    key_event_t kev;
    int launch = 0;

    /* The keyboard driver records modifier state in its own ring, which the
     * shell's line editor does not consume.  This is the reliable shortcut
     * path: a fast shell poll can drain INPUT_EVENT_KEY before this pump
     * peeks it, but it cannot drain key_event_t. */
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

    fb_desktop_draw();
}

#else /* __aarch64__ */

/* The ARM64 tree uses its own input and framebuffer drivers and has no Qt
 * fallback desktop path; keep the symbol defined for shared callers. */
void fb_desktop_tick(void) {}

#endif /* __aarch64__ */
