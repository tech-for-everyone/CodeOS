/* hyperde_native.cpp — native HyperDE desktop driver.
 *
 * Drives the C++ HyperDE shell on the raw framebuffer without the Qt /
 * Windowland frame loop: paints the desktop backdrop and bar, composites
 * X11 + Wayland client surfaces, draws window chrome, routes mouse/key
 * shortcuts, and wires the launcher, notifications, quick settings, terminal
 * and about overlays together.
 */
#include "hyperde_native.h"

extern "C" {
#include "../../arch/x86_64/fb.h"
#include "../../drivers/input.h"
#include "../../drivers/keyboard.h"
#include "../../drivers/mouse.h"
#include "../kprintf.h"
#include "string.h"
#include "version.h"
}

#include "hyperde_internal.hpp"
#include <stdint.h>
#include <stddef.h>

extern "C" {
/* hyperde_shell.cpp */
void hyperde_shell_init(void);
int  hyperde_shell_active(void);
int  hyperde_shell_set_active(int v);
int  hyperde_shell_bar_hit(int mx, int my);
void hyperde_shell_render_bar(uint32_t *buf, uint32_t stride, uint32_t w, uint32_t h);
void hyperde_shell_render_windows_pub(uint32_t *buf, uint32_t stride, uint32_t w, uint32_t h);
void hyperde_shell_set_wm(void *wm);
int  hyperde_shell_workspace(void);
int  hyperde_shell_workspace_count(void);
void hyperde_shell_set_workspace(int cur, int num);
int  hyperde_shell_cpu(void);
int  hyperde_shell_mem_mb(void);
int  hyperde_shell_mem_total_mb(void);
const char *hyperde_shell_theme_name(void);
const char *hyperde_shell_next_theme(void);
int  hyperde_config_backend(void);
int  hyperde_wl_surface_count(void);
void hyperde_wl_compose(uint32_t *dst, uint32_t stride, uint32_t w, uint32_t h,
                        int clip_top, int clip_bottom);

/* hyperde_launcher.cpp */
void hyperde_launcher_register_default_apps(void);
int  hyperde_launcher_is_open(void);
void hyperde_launcher_open(void);
void hyperde_launcher_close(void);
int  hyperde_launcher_render(void);
int  hyperde_launcher_hit(int x, int y);
void hyperde_launcher_handle_click(int x, int y);
uint32_t hyperde_launcher_poll_launch(void);
int  hyperde_launcher_get_cmd(uint32_t idx, uint8_t *out, uint32_t max_len);
int  hyperde_launcher_get_name(uint32_t idx, uint8_t *out, uint32_t max_len);
void hyperde_launcher_confirm(void);
void hyperde_launcher_select_next(void);
void hyperde_launcher_select_prev(void);
void hyperde_launcher_input_char(char c);
void hyperde_launcher_backspace(void);
uint32_t hyperde_launcher_filter_count(void);
uint32_t hyperde_launcher_selected(void);

/* hyperde_notify.cpp */
void hyperde_notify(const char *msg, uint32_t color);
void hyperde_notify_success(const char *msg);
void hyperde_notify_error(const char *msg);
void hyperde_notify_clear(void);
uint32_t hyperde_notify_generation(void);
int  hyperde_notify_active_count(void);
int  hyperde_notify_active(void);
void hyperde_notify_tick(void);
void hyperde_notify_render(uint32_t *buf, uint32_t stride, uint32_t w, uint32_t h);
void hyperde_notify_render_from(uint32_t *buf, uint32_t stride, uint32_t w, uint32_t h, int ystart);

/* hyperde_keybind.cpp */
int hyperde_keypress_mods(uint32_t scancode, uint32_t mods);

/* ace_probe.c */
int ace_probe_run(void);

/* penrose_bridge.c (declared here to avoid the C header's duplicate
 * prs_desktop_windows prototype using a different struct tag). */
void prs_position_client(uint32_t xid, int x, int y, int w, int h);
void prs_focus_client(uint32_t xid);
void prs_kill_client(uint32_t xid);
void prs_minimize_client(uint32_t xid);
uint32_t prs_window_at(int mx, int my, int *ctl);
uint32_t prs_desktop_focused(void);
void prs_present_frame(void);
}

namespace {

static int g_active;
static int g_inited;
static uint32_t *g_fb;
static uint32_t g_w, g_h, g_stride;
static int g_last_btn;
static int g_full_dirty = 1;
static int g_bg_dirty = 1;
static uint32_t g_last_x11_sig;
static int g_last_wl_count;
static uint32_t g_last_notify_gen;
static int g_quick_open;
static int g_about_open;
static int g_term_open;
static int g_overlay_dirty;
static uint64_t g_last_bar_ms;
static uint64_t g_last_toast_ms;

/* Drag state for X11 title bands. */
static uint32_t g_drag_xid;
static int g_drag_off_x, g_drag_off_y;
static int g_drag_w, g_drag_h;
static int g_drag_last_x, g_drag_last_y;
static int g_drag_last_valid;

/* Saved geometry for maximize/restore. */
struct SavedGeom {
    uint32_t xid;
    int x, y, w, h;
    int maximized;
};
static SavedGeom g_saved[16];

static inline uint32_t rgb(uint32_t r, uint32_t g, uint32_t b) {
    return ((r & 0xFF) << 16) | ((g & 0xFF) << 8) | (b & 0xFF);
}

static int bar_h(void) {
    const Palette *p = hyperde_pal();
    int h = p ? (int)p->bar_h : 32;
    if (h < 24) h = 32;
    if (h > 64) h = 64;
    return h;
}

/* ── text helpers ─────────────────────────────────────────────────── */

static void draw_text(int x, int y, const char *s, uint32_t color, int scale) {
    if (!s) return;
    size_t n = strlen(s);
    hyperde_draw_text(g_fb, g_stride, g_w, g_h, x, y,
                      (const uint8_t *)s, n, color, scale, 0xFF);
}

static int text_width(const char *s, int scale) {
    if (!s) return 0;
    return (int)strlen(s) * 10 * scale;
}

static void draw_text_center(int cx, int y, const char *s, uint32_t color, int scale) {
    draw_text(cx - text_width(s, scale) / 2, y, s, color, scale);
}

/* ── desktop backdrop ─────────────────────────────────────────────── */

static uint32_t bg_pixel(int x, int y) {
    int t = g_h > 1 ? y * 255 / (int)(g_h - 1) : 0;
    int r0 = 0x0E, g0 = 0x13, b0 = 0x1C;
    int r1 = 0x1A, g1 = 0x23, b1 = 0x33;
    int r = r0 + (r1 - r0) * t / 255;
    int g = g0 + (g1 - g0) * t / 255;
    int b = b0 + (b1 - b0) * t / 255;

    /* Soft accent glow behind the centre of the desktop. */
    long long dx = (long long)x - (long long)(g_w / 2);
    long long dy = (long long)y - (long long)(g_h * 42 / 100);
    long long d2 = dx * dx + dy * dy;
    long long rad = (long long)(g_w * 58 / 100);
    long long maxd = rad * rad;
    if (d2 < maxd) {
        int fall = (int)(((maxd - d2) * 255LL) / maxd);
        int alpha = (fall * fall / 255) * 34 / 255;
        if (alpha > 0) {
            int ar = 0x2E, ag = 0x6E, ab = 0x9E;
            r = (r * (255 - alpha) + ar * alpha) / 255;
            g = (g * (255 - alpha) + ag * alpha) / 255;
            b = (b * (255 - alpha) + ab * alpha) / 255;
        }
    }

    /* Faint 64px engineering grid. */
    if ((x & 63) == 0 || (y & 63) == 0) {
        r += 4; g += 5; b += 6;
    }
    if ((x & 255) == 0 || (y & 255) == 0) {
        r += 5; g += 6; b += 7;
    }
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return rgb((uint32_t)r, (uint32_t)g, (uint32_t)b);
}

static void paint_bg_rect(int x0, int y0, int x1, int y1) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int)g_w) x1 = (int)g_w;
    if (y1 > (int)g_h) y1 = (int)g_h;
    for (int y = y0; y < y1; y++) {
        uint32_t *row = g_fb + (size_t)y * g_stride;
        for (int x = x0; x < x1; x++) row[x] = bg_pixel(x, y);
    }
}

static void paint_background(void) {
    paint_bg_rect(0, 0, (int)g_w, (int)g_h);
}

/* ── X11 window helpers ───────────────────────────────────────────── */

static uint32_t x11_signature(void) {
    PrsDesktopWin wins[PRS_WIN_MAX];
    int n = prs_desktop_windows(wins, PRS_WIN_MAX);
    uint32_t h = 2166136261u;
    h ^= (uint32_t)n; h *= 16777619u;
    for (int i = 0; i < n; i++) {
        uint32_t v[6];
        v[0] = wins[i].xid;
        v[1] = (uint32_t)((wins[i].x & 0xFFFF) | ((wins[i].y & 0xFFFF) << 16));
        v[2] = (uint32_t)((wins[i].w & 0xFFFF) | ((wins[i].h & 0xFFFF) << 16));
        v[3] = wins[i].focused;
        v[4] = wins[i].mapped;
        v[5] = 0;
        for (int k = 0; k < 5; k++) {
            h ^= v[k];
            h *= 16777619u;
        }
    }
    return h;
}

static int find_win(uint32_t xid, PrsDesktopWin *out) {
    PrsDesktopWin wins[PRS_WIN_MAX];
    int n = prs_desktop_windows(wins, PRS_WIN_MAX);
    for (int i = 0; i < n; i++) {
        if (wins[i].xid == xid) {
            if (out) *out = wins[i];
            return 1;
        }
    }
    return 0;
}

static void mark_full(void) {
    g_full_dirty = 1;
    g_bg_dirty = 1;
    g_overlay_dirty = 1;
}

/* Cheap repaint for modal overlays: the overlay clears and paints only its
 * own region over the already-composited desktop. */
static void mark_overlay(void) {
    g_overlay_dirty = 1;
}

static void toggle_maximize(uint32_t xid) {
    PrsDesktopWin win;
    if (!find_win(xid, &win)) return;
    SavedGeom *s = 0;
    for (int i = 0; i < 16; i++) {
        if (g_saved[i].xid == xid) { s = &g_saved[i]; break; }
    }
    if (!s) {
        for (int i = 0; i < 16; i++) {
            if (g_saved[i].xid == 0) { s = &g_saved[i]; s->xid = xid; break; }
        }
    }
    if (!s) return;
    if (!s->maximized) {
        s->x = win.x; s->y = win.y; s->w = win.w; s->h = win.h;
        int top = bar_h() + 10;
        int nx = 12, ny = top;
        int nw = (int)g_w - 24, nh = (int)g_h - top - 40;
        if (nw < 160) nw = 160;
        if (nh < 120) nh = 120;
        prs_position_client(xid, nx, ny, nw, nh);
        s->maximized = 1;
    } else {
        prs_position_client(xid, s->x, s->y, s->w, s->h);
        s->maximized = 0;
    }
    mark_full();
}

static void close_focused_window(void) {
    uint32_t xid = prs_desktop_focused();
    if (!xid) {
        hyperde_notify_error("No X11 window focused");
        return;
    }
    prs_kill_client(xid);
    hyperde_notify("Window closed", 0xFF5F57);
    mark_full();
}

static void minimize_all_windows(void) {
    PrsDesktopWin wins[PRS_WIN_MAX];
    int n = prs_desktop_windows(wins, PRS_WIN_MAX);
    int count = 0;
    for (int i = 0; i < n; i++) {
        if (wins[i].mapped) {
            prs_minimize_client(wins[i].xid);
            count++;
        }
    }
    if (count) {
        hyperde_notify("Desktop shown", 0x0A84FF);
        mark_full();
    }
}

static void cycle_focus(int dir) {
    PrsDesktopWin wins[PRS_WIN_MAX];
    int n = prs_desktop_windows(wins, PRS_WIN_MAX);
    if (n <= 0) return;
    int cur = -1;
    for (int i = 0; i < n; i++) if (wins[i].focused) cur = i;
    for (int step = 0; step < n; step++) {
        cur += dir;
        if (cur < 0) cur = n - 1;
        if (cur >= n) cur = 0;
        if (wins[cur].mapped) {
            prs_focus_client(wins[cur].xid);
            mark_full();
            return;
        }
    }
}

/* ── overlays ─────────────────────────────────────────────────────── */

/* Quick settings panel. */
static void quick_geom(int *px, int *py, int *pw, int *ph) {
    int w = (int)g_w < 360 ? (int)g_w - 24 : 328;
    if (w < 200) w = (int)g_w;
    int h = 250;
    *px = (int)g_w - w - 12;
    if (*px < 8) *px = 8;
    *py = bar_h() + 10;
    if (*py + h > (int)g_h - 8) h = (int)g_h - *py - 8;
    *pw = w;
    *ph = h;
}

static int quick_row_at(int mx, int my, int *row, int *col) {
    int px, py, pw, ph;
    quick_geom(&px, &py, &pw, &ph);
    if (mx < px || mx >= px + pw || my < py || my >= py + ph) return 0;
    if (row) *row = (my - (py + 38)) / 36;
    if (col) *col = (mx < px + pw / 2) ? 0 : 1;
    return 1;
}

static void quick_switch_workspace(int delta) {
    int num = hyperde_shell_workspace_count();
    int cur = hyperde_shell_workspace();
    int nn = num + delta;
    if (nn < 1) nn = 1;
    if (nn > 9) nn = 9;
    if (nn != num) {
        if (cur >= nn) cur = nn - 1;
        hyperde_shell_set_workspace(cur, nn);
        char buf[40];
        snprintf(buf, sizeof(buf), "Workspaces: %d", nn);
        hyperde_notify(buf, 0x0A84FF);
    }
}

static void quick_click(int mx, int my) {
    int row = -1, col = 0;
    if (!quick_row_at(mx, my, &row, &col)) {
        g_quick_open = 0;
        mark_full();
        return;
    }
    if (row == 0) {
        const char *t = hyperde_shell_next_theme();
        char buf[48];
        snprintf(buf, sizeof(buf), "Theme: %s", t ? t : "?");
        hyperde_notify(buf, 0x34D399);
        mark_full();
    } else if (row == 1) {
        quick_switch_workspace(col == 0 ? -1 : 1);
        mark_full();
    } else if (row == 2) {
        hyperde_notify_clear();
        mark_full();
    } else if (row == 3) {
        g_quick_open = 0;
        g_about_open = 1;
        mark_full();
    } else if (row == 4) {
        char buf[64];
        snprintf(buf, sizeof(buf), "Backend: %s  theme: %s",
                 hyperde_config_backend() == 1 ? "wayland" : "x11",
                 hyperde_shell_theme_name());
        hyperde_notify(buf, 0x0A84FF);
        mark_overlay();
    }
}

static void draw_quick_panel(void) {
    int px, py, pw, ph;
    quick_geom(&px, &py, &pw, &ph);
    paint_bg_rect(px - 4, py - 4, px + pw + 6, py + ph + 8);
    const Palette *p = hyperde_pal();
    hyperde_round_rect(g_fb, g_stride, g_w, g_h,
                       px + 3, py + 4, px + pw + 3, py + ph + 4,
                       14, 0x000000, 0x50);
    hyperde_round_rect(g_fb, g_stride, g_w, g_h,
                       px, py, px + pw, py + ph, 14,
                       p->glass_top, 0xF2);
    for (int x = px + 12; x < px + pw - 12; x++)
        hyperde_glass_px(g_fb, g_stride, g_w, g_h, x, py, p->accent, 0x88);
    draw_text(px + 14, py + 12, "Quick Settings", p->text, 2);

    const char *labels[5] = { "Theme", "Workspaces", "Notifications",
                              "About CodeOS", "Details" };
    char values[5][48];
    snprintf(values[0], sizeof(values[0]), "%s", hyperde_shell_theme_name());
    snprintf(values[1], sizeof(values[1]), "-  %d  +",
             hyperde_shell_workspace_count());
    snprintf(values[2], sizeof(values[2]), "%d active",
             hyperde_notify_active_count());
    snprintf(values[3], sizeof(values[3]), "Open");
    snprintf(values[4], sizeof(values[4]), "%s",
             hyperde_config_backend() == 1 ? "Wayland" : "X11");

    for (int i = 0; i < 5; i++) {
        int ry = py + 38 + i * 36;
        if (ry + 32 > py + ph - 6) break;
        hyperde_round_rect(g_fb, g_stride, g_w, g_h,
                           px + 10, ry, px + pw - 10, ry + 30,
                           8, p->highlight, 0x10);
        draw_text(px + 18, ry + 11, labels[i], p->text, 1);
        int vw = text_width(values[i], 1);
        draw_text(px + pw - 18 - vw, ry + 11, values[i], p->sub, 1);
    }
    (void)draw_text_center;
}

static void about_geom(int *px, int *py, int *pw, int *ph) {
    int w = (int)g_w < 500 ? (int)g_w - 32 : 440;
    int h = 264;
    *px = ((int)g_w - w) / 2;
    *py = ((int)g_h - h) / 2;
    if (*py < bar_h() + 12) *py = bar_h() + 12;
    if (*py + h > (int)g_h - 8) h = (int)g_h - *py - 8;
    *pw = w;
    *ph = h;
}

static void draw_about_panel(void) {
    int px, py, pw, ph;
    about_geom(&px, &py, &pw, &ph);
    paint_bg_rect(px - 6, py - 6, px + pw + 8, py + ph + 8);
    const Palette *p = hyperde_pal();
    hyperde_round_rect(g_fb, g_stride, g_w, g_h,
                       px + 4, py + 5, px + pw + 4, py + ph + 5,
                       18, 0x000000, 0x60);
    hyperde_round_rect(g_fb, g_stride, g_w, g_h,
                       px, py, px + pw, py + ph, 18,
                       p->glass_top, 0xF4);
    for (int x = px + 16; x < px + pw - 16; x++)
        hyperde_glass_px(g_fb, g_stride, g_w, g_h, x, py, p->accent, 0x88);
    draw_text_center(px + pw / 2, py + 26, "CodeOS", p->text, 3);
    draw_text_center(px + pw / 2, py + 60,
                     KERNEL_OS " " KERNEL_VERSION "  ·  " KERNEL_ARCH,
                     p->accent, 1);
    draw_text(px + 32, py + 94, "HyperDE desktop", p->text, 2);
    draw_text(px + 32, py + 124, KERNEL_VERSION_STR, p->sub, 1);
    char buf[72];
    snprintf(buf, sizeof(buf), "Theme: %s   Backend: %s",
             hyperde_shell_theme_name(),
             hyperde_config_backend() == 1 ? "Wayland" : "X11");
    draw_text(px + 32, py + 144, buf, p->sub, 1);
    snprintf(buf, sizeof(buf), "Workspaces: %d   CPU: %d%%   Memory: %d MB",
             hyperde_shell_workspace_count(), hyperde_shell_cpu(),
             hyperde_shell_mem_mb());
    draw_text(px + 32, py + 162, buf, p->sub, 1);
    draw_text(px + 32, py + 186, "Native C++ compositor shell on the framebuffer.",
              p->sub, 1);
    int bw = 108, bh = 30;
    int bx = px + pw - bw - 24, by = py + ph - bh - 20;
    hyperde_round_rect(g_fb, g_stride, g_w, g_h,
                       bx, by, bx + bw, by + bh, 15, p->accent, 0xCC);
    draw_text_center(bx + bw / 2, by + 11, "Close", p->text, 1);
}

/* Native terminal overlay. */
static const int TERM_LINES = 16;
static char g_term_lines[16][76];
static int g_term_n;
static char g_term_in[64];
static int g_term_len;

static void term_geom(int *px, int *py, int *pw, int *ph) {
    int w = (int)g_w < 680 ? (int)g_w - 40 : 620;
    int h = (int)g_h < 420 ? (int)g_h - 80 : 360;
    *px = ((int)g_w - w) / 2;
    *py = ((int)g_h - h) / 2;
    if (*py < bar_h() + 10) *py = bar_h() + 10;
    if (*py + h > (int)g_h - 8) h = (int)g_h - *py - 8;
    *pw = w;
    *ph = h;
}

static void term_print(const char *s) {
    if (!s) return;
    if (g_term_n >= TERM_LINES) {
        for (int i = 1; i < TERM_LINES; i++) {
            memcpy(g_term_lines[i - 1], g_term_lines[i], 76);
        }
        g_term_n = TERM_LINES - 1;
    }
    size_t n = strlen(s);
    if (n > 75) n = 75;
    memcpy(g_term_lines[g_term_n], s, n);
    g_term_lines[g_term_n][n] = 0;
    g_term_n++;
}

static void term_reset_history(void) {
    g_term_n = 0;
    g_term_len = 0;
    g_term_in[0] = 0;
    term_print("CodeOS Terminal");
    term_print("Type 'help' for available commands.");
}

static void term_exec(void) {
    g_term_in[g_term_len] = 0;
    char line[80];
    snprintf(line, sizeof(line), "> %s", g_term_in);
    term_print(line);
    const char *cmd = g_term_in;
    char out[80];
    if (!cmd[0]) {
        /* nothing */
    } else if (!strcmp(cmd, "help")) {
        term_print("Commands: help, about, clear, theme, ws N, ace,");
        term_print("          cpu, mem, date, exit");
    } else if (!strcmp(cmd, "about")) {
        term_print(KERNEL_VERSION_STR);
        term_print("HyperDE native C++ desktop");
    } else if (!strcmp(cmd, "clear")) {
        g_term_n = 0;
    } else if (!strcmp(cmd, "theme")) {
        const char *t = hyperde_shell_next_theme();
        snprintf(out, sizeof(out), "Theme: %s", t ? t : "?");
        term_print(out);
        mark_full();
    } else if (!strncmp(cmd, "ws ", 3) && cmd[3] >= '1' && cmd[3] <= '9' && !cmd[4]) {
        int n = hyperde_shell_workspace_count();
        int cur = cmd[3] - '1';
        if (cur >= n) cur = n - 1;
        hyperde_shell_set_workspace(cur, n);
        snprintf(out, sizeof(out), "Switched to workspace %d", cur + 1);
        term_print(out);
    } else if (!strcmp(cmd, "ace")) {
        term_print("Launching /bin/ace-layout ...");
        ace_probe_run();
    } else if (!strcmp(cmd, "cpu")) {
        snprintf(out, sizeof(out), "CPU: %d%%", hyperde_shell_cpu());
        term_print(out);
    } else if (!strcmp(cmd, "mem")) {
        snprintf(out, sizeof(out), "Memory: %d / %d MB",
                 hyperde_shell_mem_mb(), hyperde_shell_mem_total_mb());
        term_print(out);
    } else if (!strcmp(cmd, "date")) {
        RtcTime t;
        rtc_read(&t);
        snprintf(out, sizeof(out), "%04d-%02d-%02d %02d:%02d:%02d",
                 t.year, t.month, t.day, t.hour, t.minute, t.second);
        term_print(out);
    } else if (!strcmp(cmd, "exit") || !strcmp(cmd, "quit") || !strcmp(cmd, "close")) {
        g_term_open = 0;
        mark_full();
    } else {
        snprintf(out, sizeof(out), "unknown command: %s", cmd);
        term_print(out);
    }
    g_term_len = 0;
    g_term_in[0] = 0;
}

static void draw_terminal_panel(void) {
    int px, py, pw, ph;
    term_geom(&px, &py, &pw, &ph);
    paint_bg_rect(px - 6, py - 6, px + pw + 8, py + ph + 8);
    const Palette *p = hyperde_pal();
    hyperde_round_rect(g_fb, g_stride, g_w, g_h,
                       px + 4, py + 5, px + pw + 4, py + ph + 5,
                       16, 0x000000, 0x60);
    hyperde_round_rect(g_fb, g_stride, g_w, g_h,
                       px, py, px + pw, py + ph, 16,
                       p->title_bg, 0xF8);
    hyperde_round_rect(g_fb, g_stride, g_w, g_h,
                       px, py + 38, px + pw, py + ph, 8,
                       p->glass_top, 0xF2);
    for (int x = px + 12; x < px + pw - 12; x++)
        hyperde_glass_px(g_fb, g_stride, g_w, g_h, x, py, p->accent, 0x88);
    draw_text(px + 14, py + 15, "Terminal", p->text, 1);
    int cx = px + pw - 22, cy = py + 19;
    hyperde_fill_circle(g_fb, g_stride, g_w, g_h, cx, cy, 6, p->close, 0xFF);
    draw_text(cx - 3, cy - 4, "x", p->text, 1);

    int lh = 16;
    int input_h = 30;
    int maxlines = (ph - 46 - input_h) / lh;
    if (maxlines < 1) maxlines = 1;
    int start = g_term_n > maxlines ? g_term_n - maxlines : 0;
    for (int i = 0; i < maxlines; i++) {
        int idx = start + i;
        if (idx >= g_term_n) break;
        draw_text(px + 14, py + 48 + i * lh, g_term_lines[idx],
                  idx >= g_term_n - 1 ? p->text : p->sub, 1);
    }
    int iy = py + ph - input_h + 6;
    hyperde_round_rect(g_fb, g_stride, g_w, g_h,
                       px + 10, iy - 4, px + pw - 10, iy + 20,
                       8, p->highlight, 0x12);
    char prompt[80];
    snprintf(prompt, sizeof(prompt), "> %s", g_term_in);
    draw_text(px + 16, iy + 2, prompt, p->text, 1);
    int caret_x = px + 16 + text_width(prompt, 1);
    if (caret_x < px + pw - 16)
        draw_text(caret_x, iy + 2, "_", p->accent, 1);
}

/* ── launcher dispatch ────────────────────────────────────────────── */

static void launch_command(uint32_t idx) {
    uint8_t cmd[64];
    uint8_t name[32];
    cmd[0] = 0;
    name[0] = 0;
    hyperde_launcher_get_cmd(idx, cmd, sizeof(cmd));
    hyperde_launcher_get_name(idx, name, sizeof(name));
    kprintf("HYPERDE NATIVE: launch '%s' (%s)\n", (const char *)name, (const char *)cmd);
    if (!strcmp((const char *)cmd, "/bin/ace-layout")) {
        char buf[56];
        snprintf(buf, sizeof(buf), "Launching %s", (const char *)name);
        hyperde_notify(buf, 0x0A84FF);
        ace_probe_run();
        mark_full();
    } else if (!strcmp((const char *)cmd, "native:terminal")) {
        g_term_open = 1;
        g_quick_open = 0;
        g_about_open = 0;
        term_reset_history();
        mark_full();
    } else if (!strcmp((const char *)cmd, "native:settings")) {
        g_quick_open = 1;
        g_term_open = 0;
        g_about_open = 0;
        mark_full();
    } else if (!strcmp((const char *)cmd, "native:about")) {
        g_about_open = 1;
        g_quick_open = 0;
        g_term_open = 0;
        mark_full();
    } else if (!strcmp((const char *)cmd, "native:theme")) {
        const char *t = hyperde_shell_next_theme();
        char buf[48];
        snprintf(buf, sizeof(buf), "Theme: %s", t ? t : "?");
        hyperde_notify(buf, 0x34D399);
        mark_full();
    } else {
        hyperde_notify_error("Unknown launcher command");
    }
}

static void poll_launcher_launch(void) {
    uint32_t idx = hyperde_launcher_poll_launch();
    if (idx != 0xFFFFFFFFu) {
        launch_command(idx);
    }
}

static void toggle_launcher(void) {
    if (hyperde_launcher_is_open()) hyperde_launcher_close();
    else hyperde_launcher_open();
    mark_full();
}

/* ── bar actions ──────────────────────────────────────────────────── */

static void handle_bar_hit(int hit) {
    if (hit == 1) {
        toggle_launcher();
    } else if (hit >= 920 && hit < 929) {
        int num = hyperde_shell_workspace_count();
        int idx = hit - 920;
        if (idx < num) {
            hyperde_shell_set_workspace(idx, num);
            char buf[40];
            snprintf(buf, sizeof(buf), "Workspace %d", idx + 1);
            hyperde_notify(buf, 0x0A84FF);
            mark_full();
        }
    } else if (hit >= 1000 && hit < 2000) {
        /* LVGL task pill: the native path has no LVGL WM instance. */
        hyperde_notify("Window is managed by the Qt session", 0x9A9AA3);
    } else if (hit >= 2000) {
        PrsDesktopWin wins[PRS_WIN_MAX];
        int n = prs_desktop_windows(wins, PRS_WIN_MAX);
        int idx = hit - 2000;
        if (idx >= 0 && idx < n) {
            prs_focus_client(wins[idx].xid);
            mark_full();
        }
    } else if (hit == 900) {
        hyperde_notify("NET: e1000 link up", 0x34D399);
    } else if (hit == 901) {
        char buf[40];
        snprintf(buf, sizeof(buf), "CPU: %d%%", hyperde_shell_cpu());
        hyperde_notify(buf, 0x0A84FF);
    } else if (hit == 902) {
        char buf[48];
        snprintf(buf, sizeof(buf), "Memory: %d / %d MB",
                 hyperde_shell_mem_mb(), hyperde_shell_mem_total_mb());
        hyperde_notify(buf, 0x0A84FF);
    } else if (hit == 903) {
        RtcTime t;
        rtc_read(&t);
        char buf[40];
        snprintf(buf, sizeof(buf), "Time %02d:%02d:%02d",
                 t.hour, t.minute, t.second);
        hyperde_notify(buf, 0x0A84FF);
    } else if (hit == 904) {
        const char *t = hyperde_shell_next_theme();
        char buf[48];
        snprintf(buf, sizeof(buf), "Theme: %s", t ? t : "?");
        hyperde_notify(buf, 0x34D399);
        mark_full();
    } else if (hit == 905) {
        g_quick_open = !g_quick_open;
        if (g_quick_open) { g_term_open = 0; g_about_open = 0; }
        mark_full();
    }
}

/* ── keyboard ─────────────────────────────────────────────────────── */

static void close_overlays(void) {
    if (g_quick_open || g_about_open || g_term_open) {
        g_quick_open = 0;
        g_about_open = 0;
        g_term_open = 0;
        mark_full();
    }
}

static void handle_action(int act) {
    if (act == 3) {
        toggle_launcher();
    } else if (act == 4) {
        minimize_all_windows();
    } else if (act == 5 || act == 31) {
        if (g_quick_open || g_about_open || g_term_open) close_overlays();
        else close_focused_window();
    } else if (act == 6) {
        g_about_open = !g_about_open;
        g_quick_open = 0;
        g_term_open = 0;
        mark_full();
    } else if (act == 7 || act == 8) {
        int num = hyperde_shell_workspace_count();
        int cur = hyperde_shell_workspace();
        int next = cur + (act == 7 ? 1 : -1);
        if (next < 0) next = num - 1;
        if (next >= num) next = 0;
        hyperde_shell_set_workspace(next, num);
        char buf[40];
        snprintf(buf, sizeof(buf), "Workspace %d", next + 1);
        hyperde_notify(buf, 0x0A84FF);
        mark_full();
    } else if (act >= 9 && act <= 17) {
        int idx = act - 9;
        int num = hyperde_shell_workspace_count();
        if (idx < num) {
            hyperde_shell_set_workspace(idx, num);
            mark_full();
        }
    } else if (act >= 18 && act <= 26) {
        int idx = act - 18;
        int num = hyperde_shell_workspace_count();
        if (idx < num) {
            hyperde_shell_set_workspace(idx, num);
            mark_full();
        }
    } else if (act == 27) {
        cycle_focus(-1);
    } else if (act == 28) {
        cycle_focus(1);
    }
}

static void term_key(const key_event_t *ev) {
    int sc = ev->scancode;
    int key = ev->keycode;
    if (sc == 0x01) {
        g_term_open = 0;
        mark_full();
    } else if (sc == 0x0E) {
        if (g_term_len > 0) {
            g_term_in[--g_term_len] = 0;
            mark_overlay();
        }
    } else if (sc == 0x1C) {
        term_exec();
        mark_overlay();
    } else if (key >= 0x20 && key < 0x7F && !ev->ctrl && !ev->alt && !ev->super) {
        if (g_term_len < 62) {
            g_term_in[g_term_len++] = (char)key;
            g_term_in[g_term_len] = 0;
            mark_overlay();
        }
    }
}

static void handle_key(const key_event_t *ev) {
    if (!ev->pressed) return;
    int sc = ev->scancode;
    int key = ev->keycode;

    if (hyperde_launcher_is_open()) {
        if (sc == 0x01) { hyperde_launcher_close(); mark_full(); }
        else if (sc == 0x48) { hyperde_launcher_select_prev(); mark_full(); }
        else if (sc == 0x50) { hyperde_launcher_select_next(); mark_full(); }
        else if (sc == 0x1C) { hyperde_launcher_confirm(); mark_full(); }
        else if (sc == 0x0E) { hyperde_launcher_backspace(); mark_full(); }
        else if (key >= 0x20 && key < 0x7F &&
                 !ev->ctrl && !ev->alt && !ev->super) {
            hyperde_launcher_input_char((char)key);
            mark_full();
        }
        poll_launcher_launch();
        return;
    }
    if (g_term_open) { term_key(ev); return; }
    if (g_quick_open) {
        if (sc == 0x01) { g_quick_open = 0; mark_full(); }
        return;
    }
    if (g_about_open) {
        if (sc == 0x01 || sc == 0x1C) { g_about_open = 0; mark_full(); }
        return;
    }

    /* keybind modifier bits: ctrl=1 alt=2 shift=4 super=8 */
    uint32_t mods = (ev->ctrl ? 1u : 0u) | (ev->alt ? 2u : 0u) |
                    (ev->shift ? 4u : 0u) | (ev->super ? 8u : 0u);
    int act = hyperde_keypress_mods((uint32_t)sc, mods);
    if (act) handle_action(act);
}

/* ── mouse ────────────────────────────────────────────────────────── */

static void handle_press(int mx, int my) {
    if (hyperde_launcher_is_open()) {
        int hit = hyperde_launcher_hit(mx, my);
        if (hit == -2) return; /* query field */
        if (hit >= 0) {
            hyperde_launcher_handle_click(mx, my);
        } else {
            hyperde_launcher_close();
        }
        poll_launcher_launch();
        mark_full();
        return;
    }
    if (g_quick_open) {
        quick_click(mx, my);
        poll_launcher_launch();
        return;
    }
    if (g_about_open) {
        int px, py, pw, ph;
        about_geom(&px, &py, &pw, &ph);
        int bw = 108, bh = 30;
        int bx = px + pw - bw - 24, by = py + ph - bh - 20;
        if (mx >= bx && mx < bx + bw && my >= by && my < by + bh) {
            g_about_open = 0;
            mark_full();
        }
        return;
    }
    if (g_term_open) {
        int px, py, pw, ph;
        term_geom(&px, &py, &pw, &ph);
        int cx = px + pw - 22, cy = py + 19;
        if (mx >= cx - 12 && mx <= cx + 12 && my >= cy - 12 && my <= cy + 12) {
            g_term_open = 0;
            mark_full();
        }
        return;
    }

    int hit = hyperde_shell_bar_hit(mx, my);
    if (hit) {
        handle_bar_hit(hit);
        return;
    }

    int ctl = 0;
    uint32_t xid = prs_window_at(mx, my, &ctl);
    if (xid) {
        if (ctl == 1) {
            prs_kill_client(xid);
            hyperde_notify("Window closed", 0xFF5F57);
            mark_full();
        } else if (ctl == 2) {
            prs_minimize_client(xid);
            hyperde_notify("Window minimized", 0xFEBC2E);
            mark_full();
        } else if (ctl == 3) {
            toggle_maximize(xid);
        } else if (ctl == 0) {
            PrsDesktopWin win;
            if (find_win(xid, &win)) {
                prs_focus_client(xid);
                g_drag_xid = xid;
                g_drag_off_x = mx - win.x;
                g_drag_off_y = my - win.y;
                g_drag_w = win.w;
                g_drag_h = win.h;
                g_drag_last_x = win.x;
                g_drag_last_y = win.y;
                g_drag_last_valid = 1;
                mark_full();
            }
        } else {
            prs_focus_client(xid);
            mark_full();
        }
    }
}

static void handle_mouse_move(int mx, int my, int btn) {
    if (!g_drag_xid || !btn) {
        if (!btn) g_drag_xid = 0;
        return;
    }
    int nx = mx - g_drag_off_x;
    int ny = my - g_drag_off_y;
    if (nx < 0) nx = 0;
    if (ny < bar_h()) ny = bar_h();
    if (nx + g_drag_w > (int)g_w) nx = (int)g_w - g_drag_w;
    if (ny + g_drag_h > (int)g_h) ny = (int)g_h - g_drag_h;
    if (nx < 0) nx = 0;
    if (ny < 0) ny = 0;
    if (g_drag_last_valid && nx == g_drag_last_x && ny == g_drag_last_y) return;
    g_drag_last_x = nx;
    g_drag_last_y = ny;
    prs_position_client(g_drag_xid, nx, ny, g_drag_w, g_drag_h);
    mark_full();
}

/* ── rendering ────────────────────────────────────────────────────── */

static void present_windows(void) {
    prs_present_frame();
    if (hyperde_config_backend() == 1 && hyperde_wl_surface_count() > 0) {
        hyperde_wl_compose(g_fb, g_stride, g_w, g_h, 0, (int)g_h);
    }
}

static void render_toasts_at(int ystart) {
    if (!hyperde_notify_active()) return;
    int count = hyperde_notify_active_count();
    if (count < 1) count = 1;
    if (count > 8) count = 8;
    int x0 = (int)g_w - 384;
    if (x0 < 0) x0 = 0;
    int y0 = ystart - 2;
    if (y0 < 0) y0 = 0;
    int y1 = y0 + 8 + count * 46;
    if (y1 > (int)g_h) y1 = (int)g_h;
    paint_bg_rect(x0, y0, (int)g_w - 10, y1);
    hyperde_notify_render_from(g_fb, g_stride, g_w, g_h, ystart);
}

static void render_toasts(void) {
    if (g_quick_open) {
        int px, py, pw, ph;
        quick_geom(&px, &py, &pw, &ph);
        render_toasts_at(py + ph + 12);
    } else {
        render_toasts_at(36);
    }
}

static int x11_mapped_count(void) {
    PrsDesktopWin wins[PRS_WIN_MAX];
    int n = prs_desktop_windows(wins, PRS_WIN_MAX);
    int count = 0;
    for (int i = 0; i < n; i++) if (wins[i].mapped) count++;
    return count;
}

static void repaint_all(void) {
    if (!g_fb) return;
    uint64_t now = timer_get_milliseconds();
    fb_cursor_hide();
    paint_background();
    present_windows();
    hyperde_shell_render_bar(g_fb, g_stride, g_w, g_h);
    hyperde_shell_render_windows_pub(g_fb, g_stride, g_w, g_h);
    if (g_quick_open) draw_quick_panel();
    if (g_term_open) draw_terminal_panel();
    if (g_about_open) draw_about_panel();
    /* Toasts stack below the quick-settings panel when it is open, and sit
     * at their usual top-right slot otherwise. */
    render_toasts();
    if (hyperde_launcher_is_open()) hyperde_launcher_render();
    fb_cursor_show();
    fb_cursor_render();
    g_last_bar_ms = now;
    g_last_toast_ms = now;
    g_full_dirty = 0;
    g_bg_dirty = 0;
    g_overlay_dirty = 0;
}

} /* namespace */

extern "C" int hyperde_native_active(void) {
    return g_active;
}

extern "C" void hyperde_native_init(void) {
    g_fb = fb_get_active_buffer();
    g_w = fb_getwidth();
    g_h = fb_getheight();
    int pitch = fb_get_pitch();
    g_stride = pitch > 0 ? (uint32_t)pitch / 4u : g_w;
    if (!g_fb || g_w < 320 || g_h < 240) return;

    hyperde_shell_init();
    hyperde_launcher_register_default_apps();
    hyperde_shell_set_active(1);
    hyperde_shell_set_wm(0);

    g_last_x11_sig = x11_signature();
    g_last_wl_count = hyperde_wl_surface_count();
    g_last_notify_gen = hyperde_notify_generation();
    g_last_btn = 0;
    g_drag_xid = 0;
    g_drag_last_valid = 0;
    g_quick_open = 0;
    g_about_open = 0;
    g_term_open = 0;
    g_last_bar_ms = 0;
    g_last_toast_ms = 0;
    g_active = 1;
    g_inited = 1;
    mark_full();

    hyperde_notify_success("HyperDE desktop ready");
    kprintf("HYPERDE NATIVE: desktop ready %ux%u stride=%u backend=%s theme=%s\n",
            (unsigned)g_w, (unsigned)g_h, (unsigned)g_stride,
            hyperde_config_backend() == 1 ? "wayland" : "x11",
            hyperde_shell_theme_name());
    repaint_all();
    /* The kernel console shell starts after the session; keep its output on
     * the serial line so it cannot scroll over the graphical desktop. */
    kprintf_disable_output();
}

extern "C" void hyperde_native_pump(void) {
    if (!g_inited || !g_active) return;

    uint32_t *buf = fb_get_active_buffer();
    if (!buf) return;
    g_fb = buf;

    int mx = mouse_get_x();
    int my = mouse_get_y();
    int btn = mouse_get_buttons() & 1;

    /* Keyboard events (presses + modifier snapshots). */
    key_event_t ev;
    while (keyboard_get_event(&ev)) {
        handle_key(&ev);
        poll_launcher_launch();
    }

    /* Mouse edge + drag. */
    if (btn && !g_last_btn) handle_press(mx, my);
    if (btn) handle_mouse_move(mx, my, btn);
    if (!btn && g_last_btn) g_drag_xid = 0;
    g_last_btn = btn;

    /* Expire toasts. */
    hyperde_notify_tick();
    uint32_t ng = hyperde_notify_generation();
    if (ng != g_last_notify_gen) {
        g_last_notify_gen = ng;
        g_full_dirty = 1;
    }

    /* Notice new/closed/moved X11 windows and Wayland surfaces. */
    uint32_t sig = x11_signature();
    if (sig != g_last_x11_sig) {
        g_last_x11_sig = sig;
        mark_full();
    }
    int wl = hyperde_wl_surface_count();
    if (wl != g_last_wl_count) {
        g_last_wl_count = wl;
        mark_full();
    }

    if (g_full_dirty || g_bg_dirty) {
        repaint_all();
        return;
    }
    /* The launcher dims the whole desktop; don't redraw behind it unless its
     * own state changed (which sets g_full_dirty). */
    if (hyperde_launcher_is_open()) return;

    /* Modal overlays freeze incremental compositing behind them.  Repaint the
     * panel only when its own state changed, so the framebuffer never shows a
     * half-drawn panel and typing does not cost a full-screen redraw. */
    if (g_quick_open || g_about_open || g_term_open) {
        if (g_overlay_dirty) {
            fb_cursor_hide();
            if (g_quick_open) draw_quick_panel();
            else if (g_term_open) draw_terminal_panel();
            else if (g_about_open) draw_about_panel();
            fb_cursor_show();
            fb_cursor_render();
            g_overlay_dirty = 0;
        }
        return;
    }

    /* Idle path: only repaint what actually needs updating.  With no X11 or
     * Wayland clients the desktop sleeps at 60 Hz polling input without
     * repainting a single pixel; the bar refreshes once per second and
     * active toasts are re-rendered while they fade. */
    uint64_t now = timer_get_milliseconds();
    int clients = x11_mapped_count() > 0 || hyperde_wl_surface_count() > 0;
    int bar_due = (now - g_last_bar_ms >= 1000);
    int toast_due = hyperde_notify_active() && (now - g_last_toast_ms >= 100);
    if (!clients && !bar_due && !toast_due) return;

    fb_cursor_hide();
    if (clients) present_windows();
    if (clients || bar_due) {
        hyperde_shell_render_bar(g_fb, g_stride, g_w, g_h);
        if (bar_due) g_last_bar_ms = now;
    }
    if (clients) hyperde_shell_render_windows_pub(g_fb, g_stride, g_w, g_h);
    if (toast_due) {
        render_toasts();
        g_last_toast_ms = now;
    }
    fb_cursor_show();
    fb_cursor_render();
}
