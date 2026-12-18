/* snow_desktop.c — Snow Desktop session for CodeOS (macOS-like, native).
 * A lightweight framebuffer desktop inspired by the Snow Desktop HTML:
 * wallpaper, top bar, centered dock, and an "About" card. Runs as a session.
 */
extern "C" {
#include "snow_desktop.h"
#include "../arch/x86_64/fb.h"
#include "../../pkgs/core/panels/src/windows.h"
#include "../drivers/input.h"
#include "../drivers/keyboard.h"
#include "../drivers/mouse.h"
#include "pixelman.h"
#include "string.h"
#include "kprintf.h"
#include "version.h"

extern uint64_t timer_get_milliseconds(void);
extern void timer_sleep_ms(uint64_t ms);
extern void fb_cursor_hide(void);
extern void fb_cursor_show(void);
extern void fb_cursor_move(int x, int y);
extern void fb_cursor_render(void);
extern void fb_cursor_init(void);
}

static void draw_wallpaper(uint32_t *buf, int stride, pm_rect_t clip, int w, int h) {
    /* simple vertical gradient sky */
    for (int y = 0; y < h; y++) {
        uint8_t r = (uint8_t)(106 + (213 - 106) * y / (h > 1 ? h : 1));
        uint8_t g = (uint8_t)(175 + (231 - 175) * y / (h > 1 ? h : 1));
        uint8_t b = (uint8_t)(223 + (245 - 223) * y / (h > 1 ? h : 1));
        uint32_t col = ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
        pm_composite_rect(buf, stride, clip, 0, y, w, 1, col);
    }
    /* horizon/ground bands */
    pm_composite_rect(buf, stride, clip, 0, h * 55 / 100, w, h * 10 / 100, 0x008FBF9A);
    pm_composite_rect(buf, stride, clip, 0, h * 65 / 100, w, h * 35 / 100, 0x00123024);
    pm_composite_rect(buf, stride, clip, 0, h * 78 / 100, w, h * 22 / 100, 0x00F4F7FB);
}

static void draw_topbar(uint32_t *buf, int stride, pm_rect_t clip, int w) {
    int bx = 12, by = 10, bh = 54, bw = w - 24;
    pm_composite_fill_rounded_rect(buf, stride, clip, bx, by, bw, bh, 27, 0x00DEDEDD);
    pm_composite_rect(buf, stride, clip, bx, by, bw, 1, 0x00000000);
    fb_drawstr_px(bx + 18, by + 18, "codeOS", 0x00111111, 0x00DEDEDD);
    /* activities pill */
    const char *act = "Activities";
    int aw = fb_text_width(act);
    int px = w/2 - (aw + 40)/2;
    pm_composite_fill_rounded_rect(buf, stride, clip, px, by + 10, aw + 40, 34, 17, 0x000C0C0C);
    fb_drawstr_px(px + 20, by + 18, act, 0x00FFFFFF, 0x000C0C0C);
    /* clock */
    const char *clock = "Snow Desktop";
    int cw = fb_text_width(clock);
    fb_drawstr_px(w - cw - 30, by + 18, clock, 0x00111111, 0x00DEDEDD);
}

static void draw_dock(uint32_t *buf, int stride, pm_rect_t clip, int w, int h) {
    const char *items[] = {"Apps","OpenWeb","Music","Desktop","Settings"};
    int n = 5;
    int item_w = 84;
    int pad = 22;
    int dw = n * item_w + pad * 2;
    int dx = (w - dw) / 2;
    int dy = h - 110;
    int dh = 78;
    pm_composite_fill_rounded_rect(buf, stride, clip, dx, dy, dw, dh, 32, 0x00D8E6F2);
    for (int i = 0; i < n; i++) {
        int ix = dx + pad + i * item_w;
        /* icon placeholder */
        pm_composite_fill_rounded_rect(buf, stride, clip, ix + 16, dy + 10, 52, 40, 12, 0x00F2F6FA);
        int lw = fb_text_width(items[i]);
        fb_drawstr_px(ix + (item_w - lw) / 2, dy + 56, items[i], 0x00111111, 0x00D8E6F2);
    }
}

static void draw_card(uint32_t *buf, int stride, pm_rect_t clip, int w, int h) {
    int cw = 220, ch = 140;
    int cx = w/2 - cw/2;
    int cy = h/2 - ch/2 - 20;
    pm_composite_fill_rounded_rect(buf, stride, clip, cx, cy, cw, ch, 24, 0x00C9D8E6);
    const char *t = "Snow Desktop";
    const char *s = "CodeOS edition";
    int tw = fb_text_width(t);
    int sw = fb_text_width(s);
    fb_drawstr_px(cx + (cw - tw)/2, cy + 55, t, 0x00111111, 0x00C9D8E6);
    fb_drawstr_px(cx + (cw - sw)/2, cy + 78, s, 0x00333333, 0x00C9D8E6);
    const char *hint = "Press Esc to exit to console";
    int hw = fb_text_width(hint);
    fb_drawstr_px(cx + (cw - hw)/2, cy + 108, hint, 0x00333333, 0x00C9D8E6);
    (void)h;
}

static void draw_all(void) {
    int w = (int)fb_getwidth();
    int h = (int)fb_getheight();
    if (w <= 0 || h <= 0) return;
    fb_cursor_hide();
    uint32_t *buf = fb_get_active_buffer();
    int stride = fb_get_pitch();
    pm_rect_t clip = {0,0,w,h};
    draw_wallpaper(buf, stride, clip, w, h);
    draw_topbar(buf, stride, clip, w);
    draw_card(buf, stride, clip, w, h);
    draw_dock(buf, stride, clip, w, h);
    fb_cursor_show();
}

void snow_desktop_run(void) {
    kprintf("snow: starting Snow Desktop session\n");
    mouse_set_bounds((int)fb_getwidth() - 1, (int)fb_getheight() - 1);
    if (mouse_get_x() == 0 && mouse_get_y() == 0)
        mouse_set_pos((int)fb_getwidth() / 2, (int)fb_getheight() / 2);
    fb_cursor_init();
    fb_cursor_show();
    draw_all();
    uint64_t last_draw = timer_get_milliseconds();
    for (;;) {
        input_poll();
        int mx = mouse_get_x(), my = mouse_get_y();
        fb_cursor_move(mx, my);
        fb_cursor_render();
        key_event_t ev;
        while (keyboard_get_event(&ev)) {
            if (!ev.pressed) continue;
            if (ev.keycode == 27 /*ESC*/ || ev.keycode == 'q') {
                kprintf("snow: exit requested\n");
                return;
            }
        }
        uint64_t now = timer_get_milliseconds();
        if (now - last_draw > 2000) { draw_all(); last_draw = now; }
        timer_sleep_ms(16);
    }
}
