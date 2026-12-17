#include "bootsplash.h"
#include "../arch/x86_64/fb.h"
/* The color palette (C_BASE, C_MAUVE, ...) lives in the canonical panel
 * header; kernel/kernel/windows.h only defines window_t for Zircon and
 * would shadow the unqualified "windows.h" include. */
#include "../../pkgs/core/panels/src/windows.h"
#include "string.h"
#include "pixelman.h"
#include "version.h"
#include "svg.h"
#include "mm.h"

#define SPLASH_DOT_COUNT 5
#define SPLASH_BAR_W 440
#define SPLASH_BAR_H 6
#define SPLASH_COLOR_BG C_BASE

static int splash_active = 0;
static int last_pct = 0;
static int anim_phase = 0;
static char current_msg[64] = "";

static const char codeos_logo_svg[] =
    "<svg viewBox=\"0 0 256 256\">"
    "<defs>"
    "<linearGradient id=\"g1\" x1=\"0%\" y1=\"0%\" x2=\"100%\" y2=\"100%\">"
    "<stop offset=\"0%\" stop-color=\"#cba6f7\"/>"
    "<stop offset=\"50%\" stop-color=\"#89b4fa\"/>"
    "<stop offset=\"100%\" stop-color=\"#89dceb\"/>"
    "</linearGradient>"
    "</defs>"
    "<path d=\"M128 16 C 64 16 16 64 16 128 C 16 192 64 240 128 240 C 192 240 240 192 240 128 C 240 64 192 16 128 16 Z\" fill=\"url(#g1)\"/>"
    "<path d=\"M 88 80 L 168 80 L 168 96 L 108 96 L 108 118 L 160 118 L 160 134 L 108 134 L 108 176 L 88 176 Z\" fill=\"#1e1e2e\"/>"
    "</svg>";

static void draw_svg_logo(int cx, int cy, int logo_w, uint32_t *buf, int stride, pm_rect_t clip) {
    svg_doc_t *doc = svg_parse(codeos_logo_svg, sizeof(codeos_logo_svg) - 1);
    if (!doc) return;

    int logo_h = (logo_w * doc->vbh) / doc->vbw;
    int rx = cx - logo_w / 2;
    int ry = cy - logo_h / 2;
    int cw = clip.x2 - clip.x1;
    int ch = clip.y2 - clip.y1;

    uint32_t *tmp = malloc(logo_w * logo_h * 4);
    if (tmp) {
        svg_render(doc, tmp, logo_w, logo_h, 0x00000000);
        for (int y = 0; y < logo_h && ry + y < ch; y++) {
            for (int x = 0; x < logo_w && rx + x < cw; x++) {
                uint32_t px = tmp[y * logo_w + x];
                if (px & 0xFF000000) {
                    int fy = ry + y, fx = rx + x;
                    if (fy >= 0 && fx >= 0 && fy < ch && fx < cw)
                        buf[fy * (stride / 4) + fx] = px;
                }
            }
        }
        free(tmp);
    }
    svg_free(doc);
}

static void draw_spinner(int cx, int cy, int t, uint32_t *buf, int stride, pm_rect_t clip) {
    static const int cos256[8] = { 256, 181, 0, -181, -256, -181, 0, 181 };
    static const int sin256[8] = { 0, 181, 256, 181, 0, -181, -256, -181 };
    int r = 12;
    for (int i = 0; i < 8; i++) {
        int phase = (t / 50 + i * 3) % 24;
        int alpha = phase < 12 ? 255 - phase * 20 : (phase - 12) * 20 + 15;
        if (alpha < 20) alpha = 20;
        if (alpha > 255) alpha = 255;
        int px = cx + (r * 7 * cos256[i]) / (10 * 256);
        int py = cy + (r * 7 * sin256[i]) / (10 * 256);
        uint32_t col = (alpha << 24) | 0x0088ccff;
        pm_composite_fill_rounded_rect(buf, stride, clip, px - 3, py - 3, 6, 6, 3, col);
    }
}

static void draw_progress_bar(int pct) {
    int sw = (int)fb_getwidth();
    int sh = (int)fb_getheight();
    uint32_t *buf = fb_get_active_buffer();
    int stride = fb_get_pitch();
    pm_rect_t clip = {0, 0, sw, sh};

    int bar_x = (sw - SPLASH_BAR_W) / 2;
    int bar_y = sh - 90;
    int fill = (SPLASH_BAR_W - 4) * pct / 100;
    if (fill < 0) fill = 0;

    pm_composite_rect(buf, stride, clip, bar_x, bar_y - 24, SPLASH_BAR_W, 30, SPLASH_COLOR_BG);

    pm_composite_fill_rounded_rect(buf, stride, clip, bar_x, bar_y, SPLASH_BAR_W, SPLASH_BAR_H, 3, C_SURFACE0);
    if (fill > 0) {
        uint32_t fill_col = C_MAUVE;
        if (pct > 70) fill_col = C_GREEN;
        else if (pct > 40) fill_col = C_SKY;
        pm_composite_fill_rounded_rect(buf, stride, clip, bar_x + 2, bar_y + 1, fill, SPLASH_BAR_H - 2, 2, fill_col);
    }

    char pct_str[16];
    sprintf(pct_str, "%d%%", pct);
    fb_drawstr_px(bar_x + SPLASH_BAR_W + 14, bar_y - 2, pct_str, C_TEXT, SPLASH_COLOR_BG);

    if (current_msg[0])
        fb_drawstr_px(bar_x, bar_y - 28, current_msg, C_SUBTEXT0, SPLASH_COLOR_BG);
}

static void draw_dots(int active_count, uint32_t *buf, int stride, pm_rect_t clip) {
    int sw = (int)fb_getwidth();
    int sh = (int)fb_getheight();
    int dot_r = 4;
    int spacing = 28;
    int start_x = (sw - (SPLASH_DOT_COUNT * spacing)) / 2;
    int dot_y = sh - 118;

    pm_composite_rect(buf, stride, clip, start_x - 10, dot_y - dot_r - 4,
                      SPLASH_DOT_COUNT * spacing + 20, dot_r * 2 + 8, SPLASH_COLOR_BG);

    for (int i = 0; i < SPLASH_DOT_COUNT; i++) {
        int dx = start_x + i * spacing;
        uint32_t col = (i < active_count) ? C_MAUVE : C_SURFACE1;
        pm_composite_fill_rounded_rect(buf, stride, clip,
            dx - dot_r, dot_y - dot_r, dot_r * 2, dot_r * 2, dot_r, col);
    }
}

void bootsplash_init(void) {
    splash_active = 1;
    last_pct = 0;
    anim_phase = 0;
    current_msg[0] = 0;

    int sw = (int)fb_getwidth();
    int sh = (int)fb_getheight();
    if (sw == 0 || sh == 0) return;

    uint32_t *buf = fb_get_active_buffer();
    int stride = fb_get_pitch();
    pm_rect_t clip = {0, 0, sw, sh};

    pm_composite_rect(buf, stride, clip, 0, 0, sw, sh, SPLASH_COLOR_BG);

    int logo_w = sw < 800 ? 120 : 180;
    draw_svg_logo(sw / 2, sh / 2 - 60, logo_w, buf, stride, clip);

    const char *sub = KERNEL_OS " v" KERNEL_VERSION "  \x97  " KERNEL_ARCH;
    int sub_w = fb_text_width(sub);
    fb_drawstr_px((sw - sub_w) / 2, sh / 2 + 14, sub, C_SUBTEXT0, SPLASH_COLOR_BG);

    pm_composite_rect(buf, stride, clip, (sw - 80) / 2, sh / 2 + 28, 80, 1, C_SURFACE1);

    draw_dots(0, buf, stride, clip);
    draw_progress_bar(0);

    fb_cursor_hide();
}

static uint64_t last_tick = 0;

void bootsplash_tick(void) {
    if (!splash_active) return;
    extern uint64_t timer_get_milliseconds(void);
    uint64_t now = timer_get_milliseconds();
    if (now == 0) return;
    if (now - last_tick < 50) return;
    last_tick = now;
    anim_phase++;

    int sw = (int)fb_getwidth();
    int sh = (int)fb_getheight();
    if (sw == 0 || sh == 0) return;

    uint32_t *buf = fb_get_active_buffer();
    int stride = fb_get_pitch();
    pm_rect_t clip = {0, 0, sw, sh};

    draw_spinner(sw / 2, sh / 2 + 48, anim_phase, buf, stride, clip);
}

void bootsplash_set_progress(int percent, const char *msg) {
    if (!splash_active) return;
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    last_pct = percent;

    if (msg)
        strncpy_safe(current_msg, msg, sizeof(current_msg));

    int active = (percent * SPLASH_DOT_COUNT) / 100;
    if (active > SPLASH_DOT_COUNT) active = SPLASH_DOT_COUNT;

    int sw = (int)fb_getwidth();
    int sh = (int)fb_getheight();
    if (sw == 0 || sh == 0) return;

    uint32_t *buf = fb_get_active_buffer();
    int stride = fb_get_pitch();
    pm_rect_t clip = {0, 0, sw, sh};

    draw_dots(active, buf, stride, clip);
    draw_progress_bar(percent);
}

void bootsplash_set_message(const char *msg) {
    if (msg)
        strncpy_safe(current_msg, msg, sizeof(current_msg));
    bootsplash_set_progress(last_pct, current_msg);
}

#include "../drivers/keyboard.h"
#include "../drivers/input.h"
#include "../arch/x86_64/io.h"
#include "../drivers/mouse.h"
extern void fb_cursor_hide(void);
extern void fb_cursor_show(void);
extern void fb_cursor_move(int x, int y);
extern void fb_cursor_render(void);


static void draw_backend_menu(int selected_wayland, int secs_left) {
    int sw = (int)fb_getwidth();
    int sh = (int)fb_getheight();
    if (sw == 0 || sh == 0) return;
    fb_cursor_hide();
    uint32_t *buf = fb_get_active_buffer();
    int stride = fb_get_pitch();
    pm_rect_t clip = {0, 0, sw, sh};

    const char *title = "Display backend";
    const char *hint  = "Left/Right or X/W: select   Enter: confirm";
    char auto_line[48];
    if (secs_left > 0) sprintf(auto_line, "Auto-boot in %ds", secs_left);
    else sprintf(auto_line, "Auto-booting...");

    int box_w = 420;
    int box_h = 132;
    int bx = (sw - box_w) / 2;
    int by = sh / 2 + 70;

    /* panel */
    pm_composite_fill_rounded_rect(buf, stride, clip, bx, by, box_w, box_h, 8, C_SURFACE0);
    pm_composite_rect(buf, stride, clip, bx, by, box_w, 1, C_SURFACE1);
    pm_composite_rect(buf, stride, clip, bx, by + box_h - 1, box_w, 1, C_SURFACE1);
    pm_composite_rect(buf, stride, clip, bx, by, 1, box_h, C_SURFACE1);
    pm_composite_rect(buf, stride, clip, bx + box_w - 1, by, 1, box_h, C_SURFACE1);

    int title_w = fb_text_width(title);
    fb_drawstr_px(bx + (box_w - title_w) / 2, by + 14, title, C_TEXT, C_SURFACE0);

    /* options */
    int opt_w = 140;
    int opt_h = 34;
    int gap = 28;
    int total = opt_w * 2 + gap;
    int ox = bx + (box_w - total) / 2;
    int oy = by + 44;

    for (int i = 0; i < 2; i++) {
        int is_wayland = (i == 1);
        int sel = (is_wayland == selected_wayland);
        int x = ox + i * (opt_w + gap);
        uint32_t bg = sel ? C_MAUVE : C_SURFACE1;
        uint32_t fg = sel ? C_BASE : C_TEXT;
        uint32_t border = sel ? C_MAUVE : C_OVERLAY0;
        pm_composite_fill_rounded_rect(buf, stride, clip, x, oy, opt_w, opt_h, 6, bg);
        pm_composite_rect(buf, stride, clip, x, oy, opt_w, 1, border);
        pm_composite_rect(buf, stride, clip, x, oy + opt_h - 1, opt_w, 1, border);
        pm_composite_rect(buf, stride, clip, x, oy, 1, opt_h, border);
        pm_composite_rect(buf, stride, clip, x + opt_w - 1, oy, 1, opt_h, border);
        const char *label = is_wayland ? "Wayland" : "X11";
        int lw = fb_text_width(label);
        fb_drawstr_px(x + (opt_w - lw) / 2, oy + 9, label, fg, bg);
    }

    /* hint + countdown */
    int hint_w = fb_text_width(hint);
    fb_drawstr_px(bx + (box_w - hint_w) / 2, by + 92, hint, C_SUBTEXT0, C_SURFACE0);
    int aw = fb_text_width(auto_line);
    /* clear previous countdown area */
    pm_composite_rect(buf, stride, clip, bx + 10, by + 110, box_w - 20, 16, C_SURFACE0);
    fb_drawstr_px(bx + (box_w - aw) / 2, by + 110, auto_line, C_SUBTEXT0, C_SURFACE0);
    fb_cursor_show();
}

int bootsplash_choose_backend(int default_wayland, int timeout_ms) {
    if (!splash_active) return default_wayland ? 1 : 0;

    int selected = default_wayland ? 1 : 0;
    extern uint64_t timer_get_milliseconds(void);
    uint64_t start = timer_get_milliseconds();
    int last_secs = -1;

    /* Drain stale key events so we don't consume a held key. */
    for (int i = 0; i < 32; i++) {
        input_poll();
        key_event_t ev;
        if (!keyboard_get_event(&ev)) break;
    }

    mouse_set_bounds((int)fb_getwidth() - 1, (int)fb_getheight() - 1);
    if (mouse_get_x() == 0 && mouse_get_y() == 0)
        mouse_set_pos((int)fb_getwidth() / 2, (int)fb_getheight() / 2);
    fb_cursor_show();
    int prev_buttons = mouse_get_buttons();

    for (;;) {
        uint64_t now = timer_get_milliseconds();
        int elapsed = (int)(now - start);
        int remaining_ms = timeout_ms - elapsed;
        if (timeout_ms > 0 && remaining_ms <= 0) break;
        int secs_left = (timeout_ms > 0) ? (remaining_ms + 999) / 1000 : 0;
        if (secs_left != last_secs) {
            draw_backend_menu(selected, secs_left);
            last_secs = secs_left;
        }

        input_poll();

        /* Mouse: move cursor and allow clicking the options. */
        {
            int mx = mouse_get_x(), my = mouse_get_y();
            int buttons = mouse_get_buttons();
            int pressed = (buttons & MOUSE_LEFT) && !(prev_buttons & MOUSE_LEFT);
            prev_buttons = buttons;
            fb_cursor_move(mx, my);
            fb_cursor_render();
            if (pressed) {
                int sw = (int)fb_getwidth();
                int sh = (int)fb_getheight();
                int box_w = 420;
                int bx = (sw - box_w) / 2;
                int by = sh / 2 + 70;
                int opt_w = 140;
                int opt_h = 34;
                int gap = 28;
                int total = opt_w * 2 + gap;
                int ox = bx + (box_w - total) / 2;
                int oy = by + 44;
                for (int i = 0; i < 2; i++) {
                    int x = ox + i * (opt_w + gap);
                    if (mx >= x && my >= oy && mx < x + opt_w && my < oy + opt_h) {
                        selected = (i == 1) ? 1 : 0;
                        draw_backend_menu(selected, secs_left);
                        goto done; /* click confirms, like GDM */
                    }
                }
            }
        }

        key_event_t ev;
        while (keyboard_get_event(&ev)) {
            if (!ev.pressed) continue;
            int k = ev.keycode;
            if (k == KEY_LEFT || k == KEY_RIGHT || k == '\t' ||
                k == 'x' || k == 'X' || k == 'w' || k == 'W') {
                if (k == 'x' || k == 'X') selected = 0;
                else if (k == 'w' || k == 'W') selected = 1;
                else selected = selected ? 0 : 1;
                draw_backend_menu(selected, secs_left);
            } else if (k == '\n' || k == '\r' || k == ' ') {
                /* confirm */
                goto done;
            }
        }

        /* keep spinner/progress alive */
        bootsplash_tick();
        extern void timer_sleep_ms(uint64_t ms);
        timer_sleep_ms(20);
    }
done:
    /* Persist choice into config so HyperDE picks it up. */
    extern void hyperde_config_set_backend(int wayland);
    hyperde_config_set_backend(selected);
    /* clear the menu area by redrawing the splash lower area */
    {
        int sw = (int)fb_getwidth();
        int sh = (int)fb_getheight();
        if (sw > 0 && sh > 0) {
            fb_cursor_hide();
            uint32_t *buf = fb_get_active_buffer();
            int stride = fb_get_pitch();
            pm_rect_t clip = {0, 0, sw, sh};
            int box_w = 420;
            int box_h = 132;
            int bx = (sw - box_w) / 2;
            int by = sh / 2 + 70;
            pm_composite_rect(buf, stride, clip, bx - 4, by - 4, box_w + 8, box_h + 8, SPLASH_COLOR_BG);
            draw_progress_bar(last_pct);
        }
    }
    return selected;
}

void bootsplash_finish(void) {
    if (!splash_active) return;
    splash_active = 0;

    fb_cursor_show();

    int sw = (int)fb_getwidth();
    int sh = (int)fb_getheight();
    if (sw == 0 || sh == 0) return;

    uint32_t *buf = fb_get_active_buffer();
    int stride = fb_get_pitch();
    pm_rect_t clip = {0, 0, sw, sh};
    pm_composite_rect(buf, stride, clip, 0, 0, sw, sh, C_BASE);

    last_pct = 0;
    current_msg[0] = 0;
}
