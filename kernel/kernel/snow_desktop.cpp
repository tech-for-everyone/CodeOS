/* snow_desktop.cpp — Snow Desktop session for CodeOS.
 *
 * A native, self-contained alpine desktop written in C++ on top of the
 * kernel framebuffer.  It replaces the small C sketch with the design from
 * pkgs/extra/snow-desktop: a procedural snowy mountain scene, floating glass
 * topbar with Activities, a centred glass badge, a dock, an Activities
 * overview and draggable Browser/Settings windows.
 *
 * The session owns the framebuffer while it runs and returns to the console
 * on Esc/q, exactly like the previous implementation.
 */
extern "C" {
#include "snow_desktop.h"

extern "C" {
#include "../arch/x86_64/fb.h"
#include "../drivers/input.h"
#include "../drivers/keyboard.h"
#include "../drivers/mouse.h"
#include "kprintf.h"
#include "string.h"
#include "version.h"
<<<<<<< HEAD
=======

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
>>>>>>> a54296e57e27c5f0abab31ebae8ffa19068c42fc
}

#include "hyperde/hyperde_internal.hpp"

extern "C" uint64_t timer_get_milliseconds(void);
extern "C" void timer_sleep_ms(uint64_t ms);

namespace {

/* ── palette ─────────────────────────────────────────────────────────── */

static const uint32_t C_SKY_TOP    = 0x0B1830;
static const uint32_t C_SKY_MID    = 0x31506F;
static const uint32_t C_SKY_LOW    = 0xC98F72;
static const uint32_t C_SUN        = 0xFFF3D2;
static const uint32_t C_MOUNT_FAR  = 0x6F87A6;
static const uint32_t C_MOUNT_MID  = 0x4C6685;
static const uint32_t C_MOUNT_NEAR = 0x2E4762;
static const uint32_t C_SNOW       = 0xF5FAFF;
static const uint32_t C_SNOW_DIM   = 0xDCE9F5;
static const uint32_t C_GROUND     = 0xE8F1F8;
static const uint32_t C_GROUND_LOW = 0xC9D9E8;
static const uint32_t C_TREE_BACK  = 0x2A4A42;
static const uint32_t C_TREE_FRONT = 0x18332D;
static const uint32_t C_TRUNK      = 0x3B2C24;

static const uint32_t C_GLASS      = 0xE9F1F8;
static const uint32_t C_GLASS_DARK = 0x101823;
static const uint32_t C_INK        = 0x121A24;
static const uint32_t C_INK_SOFT   = 0x4A5A6A;
static const uint32_t C_RED        = 0xFF5F57;
static const uint32_t C_YELLOW     = 0xFEBC2E;
static const uint32_t C_GREEN      = 0x28C840;
static const uint32_t C_BLUE       = 0x4A9CFF;
static const uint32_t C_ACCENT     = 0x5AC8FA;

static uint32_t *FB;
static int W, H, STRIDE;

static inline uint32_t rgb(uint32_t r, uint32_t g, uint32_t b) {
    return ((r & 0xFF) << 16) | ((g & 0xFF) << 8) | (b & 0xFF);
}

static inline uint32_t lerp_color(uint32_t a, uint32_t b, int t, int n) {
    if (n <= 0) return a;
    int ar = (a >> 16) & 0xFF, ag = (a >> 8) & 0xFF, ab = a & 0xFF;
    int br = (b >> 16) & 0xFF, bg = (b >> 8) & 0xFF, bb = b & 0xFF;
    int r = ar + (br - ar) * t / n;
    int g = ag + (bg - ag) * t / n;
    int bl = ab + (bb - ab) * t / n;
    return rgb((uint32_t)r, (uint32_t)g, (uint32_t)bl);
}

static inline uint32_t hash32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}

static inline int imin(int a, int b) { return a < b ? a : b; }
static inline int imax(int a, int b) { return a > b ? a : b; }

/* ── low-level drawing ───────────────────────────────────────────────── */

static inline void put(int x, int y, uint32_t c) {
    if ((unsigned)x < (unsigned)W && (unsigned)y < (unsigned)H)
        FB[(size_t)y * STRIDE + x] = c;
}

static inline void blend_px(int x, int y, uint32_t c, uint32_t a) {
    if ((unsigned)x >= (unsigned)W || (unsigned)y >= (unsigned)H) return;
    if (a >= 255) { put(x, y, c); return; }
    if (a == 0) return;
    uint32_t *p = &FB[(size_t)y * STRIDE + x];
    uint32_t d = *p;
    uint32_t inv = 255 - a;
    uint32_t r = (((c >> 16) & 0xFF) * a + ((d >> 16) & 0xFF) * inv) / 255;
    uint32_t g = (((c >> 8) & 0xFF) * a + ((d >> 8) & 0xFF) * inv) / 255;
    uint32_t b = ((c & 0xFF) * a + (d & 0xFF) * inv) / 255;
    *p = rgb(r, g, b);
}

static void rect(int x, int y, int w, int h, uint32_t c) {
    int x1 = imin(W, x + w), y1 = imin(H, y + h);
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    for (int yy = y; yy < y1; yy++)
        for (int xx = x; xx < x1; xx++) put(xx, yy, c);
}

static void rect_alpha(int x, int y, int w, int h, uint32_t c, uint32_t a) {
    int x1 = imin(W, x + w), y1 = imin(H, y + h);
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    for (int yy = y; yy < y1; yy++)
        for (int xx = x; xx < x1; xx++) blend_px(xx, yy, c, a);
}

static void round_rect(int x, int y, int w, int h, int r, uint32_t c, uint32_t a) {
    if (w <= 0 || h <= 0) return;
    hyperde_round_rect(FB, (uint32_t)STRIDE, (uint32_t)W, (uint32_t)H,
                       x, y, x + w - 1, y + h - 1, r, c, a);
}

static void circle(int cx, int cy, int r, uint32_t c) {
    hyperde_fill_circle(FB, (uint32_t)STRIDE, (uint32_t)W, (uint32_t)H,
                        cx, cy, r, c, 0xFF);
}

static void circle_alpha(int cx, int cy, int r, uint32_t c, uint32_t a) {
    if (r <= 0) return;
    int rr = r * r;
    for (int y = cy - r; y <= cy + r; y++)
        for (int x = cx - r; x <= cx + r; x++) {
            int dx = x - cx, dy = y - cy;
            if (dx * dx + dy * dy <= rr) blend_px(x, y, c, a);
        }
}

static void line(int x0, int y0, int x1, int y1, uint32_t c, int thickness) {
    int dx = x1 - x0, dy = y1 - y0;
    int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
    int steps = adx > ady ? adx : ady;
    if (steps <= 0) { put(x0, y0, c); return; }
    for (int i = 0; i <= steps; i++) {
        int x = x0 + dx * i / steps;
        int y = y0 + dy * i / steps;
        if (thickness <= 1) put(x, y, c);
        else {
            for (int oy = -thickness / 2; oy <= thickness / 2; oy++)
                for (int ox = -thickness / 2; ox <= thickness / 2; ox++)
                    put(x + ox, y + oy, c);
        }
    }
}

static int text_w(const char *s, int scale) {
    int n = 0;
    while (s && s[n]) n++;
    return n * 10 * scale;
}

static void text(int x, int y, const char *s, uint32_t c, int scale) {
    if (!s) return;
    size_t n = strlen(s);
    hyperde_draw_text(FB, (uint32_t)STRIDE, (uint32_t)W, (uint32_t)H,
                      x, y, (const uint8_t *)s, n, c, scale, 0xFF);
}

static void text_center(int cx, int y, const char *s, uint32_t c, int scale) {
    text(cx - text_w(s, scale) / 2, y, s, c, scale);
}

static void fill_tri(int x0, int y0, int x1, int y1, int x2, int y2, uint32_t c) {
    int miny = imin(y0, imin(y1, y2));
    int maxy = imax(y0, imax(y1, y2));
    if (miny < 0) miny = 0;
    if (maxy >= H) maxy = H - 1;
    int xs[3] = {x0, x1, x2};
    int ys[3] = {y0, y1, y2};
    for (int y = miny; y <= maxy; y++) {
        int left = 0x7FFFFFFF, right = -0x7FFFFFFF;
        for (int i = 0; i < 3; i++) {
            int j = (i + 1) % 3;
            int ya = ys[i], yb = ys[j];
            if (ya == yb) continue;
            if ((y >= ya && y <= yb) || (y >= yb && y <= ya)) {
                int xa = xs[i], xb = xs[j];
                int x = xa + (xb - xa) * (y - ya) / (yb - ya);
                if (x < left) left = x;
                if (x > right) right = x;
            }
        }
        if (left <= right) {
            if (left < 0) left = 0;
            if (right >= W) right = W - 1;
            for (int x = left; x <= right; x++) put(x, y, c);
        }
    }
}

/* Fixed-point direction table for ellipses / snowflake arms. */
static const int COS16[16] = {
    1000, 924, 707, 383, 0, -383, -707, -924,
    -1000, -924, -707, -383, 0, 383, 707, 924
};
static const int SIN16[16] = {
    0, 383, 707, 924, 1000, 924, 707, 383,
    0, -383, -707, -924, -1000, -924, -707, -383
};

static void ellipse(int cx, int cy, int rx, int ry, uint32_t c, int thickness) {
    int px = 0, py = 0;
    for (int i = 0; i <= 16; i++) {
        int k = i & 15;
        int x = cx + rx * COS16[k] / 1000;
        int y = cy + ry * SIN16[k] / 1000;
        if (i == 0) { px = x; py = y; continue; }
        line(px, py, x, y, c, thickness);
        px = x; py = y;
    }
}

static void snowflake(int cx, int cy, int r, uint32_t c, int thickness) {
    for (int i = 0; i < 6; i++) {
        int k = (i * 2 + 1) & 15; /* 30, 90, 150 ... degrees-ish */
        int ex = cx + r * COS16[k] / 1000;
        int ey = cy + r * SIN16[k] / 1000;
        line(cx, cy, ex, ey, c, thickness);
        /* two little branches at 60% and 82% of the arm */
        int bx = cx + (ex - cx) * 62 / 100;
        int by = cy + (ey - cy) * 62 / 100;
        int tx = cx + (ex - cx) * 82 / 100;
        int ty = cy + (ey - cy) * 82 / 100;
        int ox = (ey - cy) / 3, oy = -(ex - cx) / 3;
        line(bx, by, bx + ox / 2, by + oy / 2, c, thickness);
        line(bx, by, bx - ox / 2, by - oy / 2, c, thickness);
        line(tx, ty, tx + ox / 3, ty + oy / 3, c, thickness);
        line(tx, ty, tx - ox / 3, ty - oy / 3, c, thickness);
    }
}

/* ── wallpaper ───────────────────────────────────────────────────────── */

static void draw_sky(void) {
    int horizon = H * 70 / 100;
    for (int y = 0; y < horizon; y++) {
        uint32_t c;
        if (y < H * 45 / 100)
            c = lerp_color(C_SKY_TOP, C_SKY_MID, y, H * 45 / 100);
        else
            c = lerp_color(C_SKY_MID, C_SKY_LOW, y - H * 45 / 100,
                           horizon - H * 45 / 100);
        for (int x = 0; x < W; x++) put(x, y, c);
    }
    rect(0, horizon, W, H - horizon, C_GROUND);
}

static void draw_stars(void) {
    for (int i = 0; i < 110; i++) {
        uint32_t h = hash32((uint32_t)i * 2654435761u + 7u);
        int x = (int)(h % (uint32_t)W);
        int y = (int)((h >> 9) % (uint32_t)(H * 40 / 100));
        uint32_t a = 40 + (h >> 20) % 120;
        blend_px(x, y, 0xFFFFFF, a);
        if ((h & 7) == 0) {
            blend_px(x + 1, y, 0xFFFFFF, a / 2);
            blend_px(x, y + 1, 0xFFFFFF, a / 2);
        }
    }
}

static void draw_sun(void) {
    int cx = W * 74 / 100, cy = H * 22 / 100;
    int r = imin(W, H) / 16;
    for (int i = 7; i >= 1; i--)
        circle_alpha(cx, cy, r + i * 7, C_SUN, 7 + (7 - i) * 3);
    circle(cx, cy, r, C_SUN);
    circle_alpha(cx - r / 3, cy - r / 3, r / 3, 0xFFFFFF, 90);
}

struct Peak { int x, y; };

static void ridge(Peak *p, int n, uint32_t color, int snow_depth) {
    kprintf("snow-dbg ridge p=%lx n=%d color=%x depth=%d ra=%lx\n", (unsigned long)p, n, color, snow_depth, (unsigned long)__builtin_return_address(0));
    for (int x = 0; x < W; x++) {
        int i = 0;
        while (i < n - 2 && x > p[i + 1].x) i++;
        int x0 = p[i].x, y0 = p[i].y, x1 = p[i + 1].x, y1 = p[i + 1].y;
        int y = (x1 == x0) ? y0 : y0 + (y1 - y0) * (x - x0) / (x1 - x0);
        y += (int)(hash32((uint32_t)(x * 13 + i * 97)) & 7) - 3;
        if (y < 0) y = 0;
        if (y >= H) y = H - 1;
        for (int yy = y; yy < H; yy++) put(x, yy, color);
        if (snow_depth > 0 && y < H * 52 / 100) {
            int d = snow_depth + (int)(hash32((uint32_t)(x * 7 + 3)) & 7);
            for (int yy = y; yy < y + d && yy < H; yy++) put(x, yy, C_SNOW);
        }
    }
}

static void draw_mountains(void) {
    Peak far_pts[] = {
        {0, H * 53 / 100}, {W * 12 / 100, H * 37 / 100},
        {W * 24 / 100, H * 47 / 100}, {W * 38 / 100, H * 29 / 100},
        {W * 52 / 100, H * 45 / 100}, {W * 66 / 100, H * 33 / 100},
        {W * 80 / 100, H * 46 / 100}, {W * 92 / 100, H * 39 / 100},
        {W - 1, H * 51 / 100}
    };
    ridge(far_pts, 9, C_MOUNT_FAR, 26);
    rect_alpha(0, H * 47 / 100, W, H * 8 / 100, 0xDDEAF5, 26);

    Peak mid_pts[] = {
        {0, H * 64 / 100}, {W * 10 / 100, H * 48 / 100},
        {W * 22 / 100, H * 57 / 100}, {W * 35 / 100, H * 41 / 100},
        {W * 49 / 100, H * 56 / 100}, {W * 62 / 100, H * 45 / 100},
        {W * 75 / 100, H * 58 / 100}, {W * 88 / 100, H * 47 / 100},
        {W - 1, H * 61 / 100}
    };
    ridge(mid_pts, 9, C_MOUNT_MID, 30);
    rect_alpha(0, H * 57 / 100, W, H * 7 / 100, 0xDDEAF5, 30);

    Peak near_pts[] = {
        {0, H * 75 / 100}, {W * 15 / 100, H * 58 / 100},
        {W * 29 / 100, H * 68 / 100}, {W * 43 / 100, H * 55 / 100},
        {W * 58 / 100, H * 69 / 100}, {W * 73 / 100, H * 59 / 100},
        {W * 87 / 100, H * 70 / 100}, {W - 1, H * 64 / 100}
    };
    ridge(near_pts, 8, C_MOUNT_NEAR, 34);
}

static void draw_pine(int x, int base, int h, uint32_t body) {
    rect(x - 2, base - h / 5, 4, h / 5, C_TRUNK);
    int top = base - h;
    int bottom = base - h / 5;
    for (int layer = 0; layer < 3; layer++) {
        int ly = top + layer * h / 4;
        int lb = bottom - layer * h / 12;
        int half = (h / 5) + layer * (h / 8);
        fill_tri(x, ly, x - half, lb, x + half, lb, body);
    }
    /* snow on the upper edges */
    fill_tri(x, top, x - h / 10, top + h / 5, x + h / 10, top + h / 5, C_SNOW);
    line(x - h / 9, top + h / 5, x + h / 9, top + h / 5, C_SNOW_DIM, 1);
}

static int g_tree_density = 1;

static void draw_trees(void) {
    int rows[2] = {H * 69 / 100, H * 80 / 100};
    for (int row = 0; row < 2; row++) {
        int base = rows[row];
        int step = (row == 0 ? 58 : 88) - g_tree_density * 8;
        int off = row == 0 ? 24 : 54;
        for (int x = off; x < W; x += step) {
            uint32_t hsh = hash32((uint32_t)(x * 17 + row * 131));
            int jitter = (int)(hsh % 21) - 10;
            int h = (row == 0 ? 56 : 86) + g_tree_density * 4
                  + (int)((hsh >> 8) % 34);
            draw_pine(x + jitter, base + (int)((hsh >> 16) % 10),
                      h, row == 0 ? C_TREE_BACK : C_TREE_FRONT);
        }
    }
}

static void draw_snowfield(void) {
    int top = H * 72 / 100;
    for (int y = top; y < H; y++) {
        uint32_t c = lerp_color(C_GROUND, C_GROUND_LOW, y - top, H - top);
        for (int x = 0; x < W; x++) put(x, y, c);
    }
    /* soft contour lines, deliberately irregular */
    for (int k = 0; k < 7; k++) {
        int base = top + 22 + k * (H - top - 24) / 7;
        for (int x = 0; x < W; x += 6) {
            int wave = ((x / 26 + k * 3) % 7) * 2 - 6;
            int x2 = x + 6;
            int wave2 = ((x2 / 26 + k * 3) % 7) * 2 - 6;
            line(x, base + wave, x2, base + wave2, C_SNOW_DIM, 1);
        }
    }
}

static void draw_wallpaper(void) {
    draw_sky();
    draw_stars();
    draw_sun();
    draw_mountains();
    draw_snowfield();
    draw_trees();
    /* vignette-ish top edge so the bar reads cleanly */
    rect_alpha(0, 0, W, 8, 0x000000, 40);
}

/* ── desktop state ───────────────────────────────────────────────────── */

struct Win {
    int open;
    int x, y, w, h;
    int min, max;
    int restore_x, restore_y, restore_w, restore_h;
    int z;
};

static Win g_wins[2];
static int g_z_counter;
static int g_active = -1;
static int g_overview;
static int g_show_badge = 1;
static int g_show_dock = 1;
static int g_blur = 1;
static int g_drag_win = -1;
static int g_drag_dx, g_drag_dy;
static int g_last_btn;
static int g_hover_icon = -1;
static int g_needs_redraw = 1;
static int g_last_minute = -1;
static int g_snow_quit;
static uint64_t g_last_draw_ms;

static int win_top(void) {
    int best = -1;
    for (int i = 0; i < 2; i++) {
        if (!g_wins[i].open || g_wins[i].min) continue;
        if (best < 0 || g_wins[i].z > g_wins[best].z) best = i;
    }
    return best;
}

static void win_raise(int i) {
    if (i < 0 || i >= 2) return;
    g_wins[i].z = ++g_z_counter;
    g_active = i;
    g_needs_redraw = 1;
}

static void win_open(int i) {
    if (i < 0 || i >= 2) return;
    Win *w = &g_wins[i];
    if (!w->open) {
        w->open = 1;
        w->min = 0;
        w->max = 0;
        if (i == 0) {
            w->w = imin(680, W - 80);
            w->h = imin(430, H - 160);
            w->x = (W - w->w) / 2 - 40;
            w->y = (H - w->h) / 2 - 20;
        } else {
            w->w = imin(540, W - 100);
            w->h = imin(380, H - 180);
            w->x = (W - w->w) / 2 + 60;
            w->y = (H - w->h) / 2 + 20;
        }
        if (w->x < 20) w->x = 20;
        if (w->y < 90) w->y = 90;
    }
    w->min = 0;
    win_raise(i);
    g_overview = 0;
    g_needs_redraw = 1;
}

static void win_close(int i) {
    if (i < 0 || i >= 2) return;
    g_wins[i].open = 0;
    if (g_active == i) g_active = win_top();
    g_needs_redraw = 1;
}

static void win_minimize(int i) {
    if (i < 0 || i >= 2) return;
    g_wins[i].min = 1;
    if (g_active == i) g_active = win_top();
    g_needs_redraw = 1;
}

static void win_maximize(int i) {
    if (i < 0 || i >= 2) return;
    Win *w = &g_wins[i];
    if (!w->max) {
        w->restore_x = w->x; w->restore_y = w->y;
        w->restore_w = w->w; w->restore_h = w->h;
        int top = 86, bottom = H - (g_show_dock ? 112 : 28);
        w->x = 22; w->y = top;
        w->w = W - 44; w->h = bottom - top;
        w->max = 1;
    } else {
        w->x = w->restore_x; w->y = w->restore_y;
        w->w = w->restore_w; w->h = w->restore_h;
        w->max = 0;
    }
    win_raise(i);
}

/* ── topbar / badge / dock ───────────────────────────────────────────── */

static void draw_topbar(void) {
    int bx = 16, by = 14, bw = W - 32, bh = 52;
    round_rect(bx, by + 3, bw, bh, 26, 0x0A1018, 70);
    round_rect(bx, by, bw, bh, 26, C_GLASS, 226);
    rect_alpha(bx + 20, by + 1, bw - 40, 1, 0xFFFFFF, 140);
    snowflake(bx + 28, by + bh / 2, 10, 0x1B2A3A, 2);
    text(bx + 46, by + 22, "codeOS", C_INK, 1);

    int aw = 128, ah = 32;
    int ax = W / 2 - aw / 2, ay = by + 10;
    round_rect(ax, ay, aw, ah, 16, C_GLASS_DARK, 214);
    text_center(W / 2, ay + 12, "Activities", 0xF5F9FF, 1);
    circle_alpha(ax + 16, ay + ah / 2, 3, C_ACCENT, 220);
    circle_alpha(ax + aw - 16, ay + ah / 2, 3, C_ACCENT, 220);

    RtcTime t;
    rtc_read(&t);
    char clock[8];
    int n = 0;
    clock[n++] = (char)('0' + (t.hour / 10) % 10);
    clock[n++] = (char)('0' + t.hour % 10);
    clock[n++] = ':';
    clock[n++] = (char)('0' + (t.minute / 10) % 10);
    clock[n++] = (char)('0' + t.minute % 10);
    clock[n] = 0;
    text(W - 120, by + 13, clock, C_INK, 2);
    static const char *MON[12] = {"JAN","FEB","MAR","APR","MAY","JUN",
                                  "JUL","AUG","SEP","OCT","NOV","DEC"};
    char date[16];
    const char *m = (t.month >= 1 && t.month <= 12) ? MON[t.month - 1] : "---";
    int dn = 0;
    while (m[dn] && dn < 3) { date[dn] = m[dn]; dn++; }
    date[dn++] = ' ';
    if (t.day >= 10) date[dn++] = (char)('0' + (t.day / 10) % 10);
    date[dn++] = (char)('0' + t.day % 10);
    date[dn] = 0;
    text(W - 120, by + 33, date, C_INK_SOFT, 1);
}

static void draw_badge(void) {
    if (!g_show_badge || g_overview) return;
    if (win_top() >= 0) return;
    int bw = 320, bh = 128;
    int bx = W / 2 - bw / 2, by = H * 37 / 100;
    round_rect(bx, by + 4, bw, bh, 24, 0x0A1018, 60);
    round_rect(bx, by, bw, bh, 24, C_GLASS, 210);
    snowflake(W / 2, by + 32, 17, 0x2A6E9E, 2);
    text_center(W / 2, by + 56, "Snow Desktop", C_INK, 2);
    text_center(W / 2, by + 84, "version 0.1  ·  CodeOS edition", C_INK_SOFT, 1);
    text_center(W / 2, by + 102, "Esc / q to exit to console", 0x6A7A8A, 1);
}

static void dock_geom(int *dx, int *dy, int *dw, int *dh) {
    int n = 3;
    int item = 72, pad = 18;
    *dw = n * item + pad * 2;
    *dh = 72;
    *dx = W / 2 - *dw / 2;
    *dy = H - *dh - 22;
}

static void draw_icon_browser(int cx, int cy) {
    circle(cx, cy, 22, 0x2C6FB5);
    circle(cx, cy, 20, 0x5AA9FF);
    ellipse(cx, cy, 19, 7, 0xEAF4FF, 2);
    ellipse(cx, cy, 8, 19, 0xEAF4FF, 1);
    circle(cx - 7, cy - 5, 5, 0xA8D8A0);
    circle(cx + 8, cy + 4, 6, 0x8FD08A);
    circle_alpha(cx - 6, cy - 10, 7, 0xFFFFFF, 60);
}

static void draw_icon_settings(int cx, int cy) {
    circle(cx, cy, 20, 0x3A4A5C);
    for (int i = 0; i < 8; i++) {
        int k = (i * 2) & 15;
        int x0 = cx + 12 * COS16[k] / 1000;
        int y0 = cy + 12 * SIN16[k] / 1000;
        int x1 = cx + 22 * COS16[k] / 1000;
        int y1 = cy + 22 * SIN16[k] / 1000;
        line(x0, y0, x1, y1, 0xDDE7F0, 3);
    }
    circle(cx, cy, 11, 0xDDE7F0);
    circle(cx, cy, 5, 0x3A4A5C);
}

static void draw_icon_about(int cx, int cy) {
    circle(cx, cy, 22, 0x2E6E9E);
    snowflake(cx, cy, 14, 0xEAF6FF, 2);
}

static void draw_dock(void) {
    if (!g_show_dock) return;
    int dx, dy, dw, dh;
    dock_geom(&dx, &dy, &dw, &dh);
    round_rect(dx, dy + 4, dw, dh, 26, 0x0A1018, 60);
    round_rect(dx, dy, dw, dh, 26, C_GLASS, 214);
    rect_alpha(dx + 18, dy + 1, dw - 36, 1, 0xFFFFFF, 130);
    for (int i = 0; i < 3; i++) {
        int cx = dx + 18 + i * 72 + 36;
        int cy = dy + dh / 2;
        if (g_hover_icon == i) {
            round_rect(cx - 28, cy - 28, 56, 56, 16, 0xFFFFFF, 70);
            round_rect(cx - 26, cy - 26, 52, 52, 14, C_ACCENT, 40);
        }
        if (i == 0) draw_icon_browser(cx, cy);
        else if (i == 1) draw_icon_settings(cx, cy);
        else draw_icon_about(cx, cy);
        if ((i == 0 && g_wins[0].open) || (i == 1 && g_wins[1].open)) {
            circle(cx, dy + dh - 7, 2, C_ACCENT);
        }
    }
}

/* ── window chrome and content ───────────────────────────────────────── */

static void draw_toggle(int x, int y, int on) {
    int w = 48, h = 26;
    round_rect(x, y, w, h, 13, on ? C_GREEN : 0xB9C3CD, 255);
    int kx = on ? x + w - 13 : x + 13;
    circle(kx, y + h / 2, 10, 0xFFFFFF);
    circle_alpha(kx, y + h / 2, 10, 0x000000, 20);
}

static void draw_browser_content(Win *w) {
    int x = w->x, y = w->y;
    int cy = y + 44;
    int iw = w->w - 32;
    /* toolbar */
    rect(x + 12, cy, w->w - 24, 30, 0xF1F5F9);
    circle(x + 30, cy + 15, 9, 0xD8E1EA);
    circle(x + 52, cy + 15, 9, 0xD8E1EA);
    line(x + 27, cy + 15, x + 33, cy + 15, 0x54657A, 1);
    line(x + 33, cy + 15, x + 29, cy + 11, 0x54657A, 1);
    line(x + 33, cy + 15, x + 29, cy + 19, 0x54657A, 1);
    line(x + 55, cy + 15, x + 49, cy + 15, 0x54657A, 1);
    line(x + 49, cy + 15, x + 53, cy + 11, 0x54657A, 1);
    line(x + 49, cy + 15, x + 53, cy + 19, 0x54657A, 1);
    round_rect(x + 68, cy + 4, iw - 86, 22, 11, 0xFFFFFF, 255);
    text(x + 80, cy + 11, "codeos.local/snow", 0x34455A, 1);
    /* secure badge */
    round_rect(x + w->w - 90, cy + 6, 66, 18, 9, 0xDDF3E4, 255);
    rect(x + w->w - 82, cy + 13, 6, 5, 0x2C8A4A);
    line(x + w->w - 81, cy + 13, x + w->w - 81, cy + 10, 0x2C8A4A, 1);
    line(x + w->w - 80, cy + 10, x + w->w - 78, cy + 10, 0x2C8A4A, 1);
    line(x + w->w - 77, cy + 10, x + w->w - 77, cy + 13, 0x2C8A4A, 1);
    text(x + w->w - 72, cy + 12, "Secure", 0x2C8A4A, 1);

    /* page */
    int py = cy + 44;
    rect(x + 12, py, w->w - 24, w->h - (py - y) - 16, 0xFFFFFF);
    text(x + 28, py + 18, "Snow Desktop", C_INK, 2);
    text(x + 28, py + 42, "A calm alpine workspace for CodeOS.", C_INK_SOFT, 1);
    rect(x + 28, py + 60, w->w - 56, 1, 0xDDE5EE);

    /* little mountain illustration */
    int ix = x + 28, iy = py + 74, iw2 = w->w - 56, ih = 104;
    round_rect(ix, iy, iw2, ih, 12, 0xEAF3FB, 255);
    for (int yy = 0; yy < ih / 2; yy++)
        rect(ix + 1, iy + 1 + yy, iw2 - 2, 1,
             lerp_color(0x9FC4E8, 0xDCEBF8, yy, ih / 2));
    fill_tri(ix + iw2 / 5, iy + ih - 12,
             ix + iw2 / 2, iy + 22,
             ix + iw2 * 4 / 5, iy + ih - 12, 0x7D9BB8);
    fill_tri(ix + iw2 / 2, iy + 22,
             ix + iw2 * 4 / 5, iy + ih - 12,
             ix + iw2 / 2, iy + ih - 12, 0x94AFC8);
    fill_tri(ix + iw2 / 2, iy + 22,
             ix + iw2 / 2 - 18, iy + 48,
             ix + iw2 / 2 + 18, iy + 48, C_SNOW);
    rect(ix + 1, iy + ih - 14, iw2 - 2, 13, C_SNOW);
    snowflake(ix + iw2 - 26, iy + 24, 9, 0xFFFFFF, 1);

    text(x + 28, iy + ih + 18, "Browser", C_INK, 1);
    text(x + 28, iy + ih + 34, "Secure page served from codeos.local", C_INK_SOFT, 1);
    int bw = 150, bh = 30;
    int bx = x + w->w - bw - 28, by = iy + ih + 16;
    round_rect(bx, by, bw, bh, 15, 0x2E6E9E, 255);
    text_center(bx + bw / 2, by + 11, "Open Settings", 0xFFFFFF, 1);
}

static void draw_settings_content(Win *w) {
    int x = w->x, y = w->y;
    int py = y + 52;
    rect(x + 12, py, w->w - 24, w->h - (py - y) - 14, 0xF7FAFD);
    const char *labels[3] = {"Glass blur", "Show badge", "Show dock"};
    int values[3] = {g_blur, g_show_badge, g_show_dock};
    for (int i = 0; i < 3; i++) {
        int ry = py + 12 + i * 48;
        round_rect(x + 24, ry, w->w - 48, 40, 10, 0xFFFFFF, 255);
        text(x + 40, ry + 16, labels[i], C_INK, 1);
        draw_toggle(x + w->w - 96, ry + 7, values[i]);
    }
    int ry = py + 12 + 3 * 48;
    round_rect(x + 24, ry, w->w - 48, 40, 10, 0xFFFFFF, 255);
    text(x + 40, ry + 16, "Tree density", C_INK, 1);
    for (int i = 0; i < 3; i++) {
        int bx = x + w->w - 154 + i * 34;
        round_rect(bx, ry + 7, 28, 26, 8,
                   g_tree_density == i ? 0x2E6E9E : 0xDCE5EE, 255);
        char v[2] = {(char)('1' + i), 0};
        text_center(bx + 14, ry + 16, v, g_tree_density == i ? 0xFFFFFF : C_INK_SOFT, 1);
    }
    int by = ry + 56;
    text(x + 40, by, "Snow Desktop 0.1", C_INK, 1);
    text(x + 40, by + 18, KERNEL_OS " " KERNEL_VERSION "  ·  " KERNEL_ARCH, C_INK_SOFT, 1);
    text(x + 40, by + 36, "Settings are session-local.", 0x6A7A8A, 1);
}

static void draw_window(int i) {
    Win *w = &g_wins[i];
    if (!w->open || w->min) return;
    int focused = (g_active == i);
    /* shadow */
    round_rect(w->x + 5, w->y + 7, w->w, w->h, 18, 0x071018, 80);
    /* body */
    round_rect(w->x, w->y, w->w, w->h, 18, C_GLASS, 246);
    /* title band */
    round_rect(w->x, w->y, w->w, 38, 18, focused ? 0xE4EDF6 : 0xE9EFF5, 255);
    rect(w->x + 1, w->y + 30, w->w - 2, 8, focused ? 0xE4EDF6 : 0xE9EFF5);
    rect(w->x + 1, w->y + 38, w->w - 2, 1, 0xCDD8E3);
    /* traffic lights */
    int ly = w->y + 19;
    circle(w->x + 20, ly, 6, C_RED);
    circle(w->x + 40, ly, 6, C_YELLOW);
    circle(w->x + 60, ly, 6, C_GREEN);
    if (!focused) {
        circle_alpha(w->x + 20, ly, 6, 0xFFFFFF, 90);
        circle_alpha(w->x + 40, ly, 6, 0xFFFFFF, 90);
        circle_alpha(w->x + 60, ly, 6, 0xFFFFFF, 90);
    }
    const char *title = (i == 0) ? "Browser" : "Settings";
    text(w->x + 84, w->y + 15, title, focused ? C_INK : C_INK_SOFT, 1);
    if (focused) {
        rect(w->x + 84, w->y + 31, text_w(title, 1), 1, C_ACCENT);
    }
    if (i == 0) draw_browser_content(w);
    else draw_settings_content(w);
}

static void draw_windows(void) {
    int lastz = -1;
    for (int pass = 0; pass < 2; pass++) {
        int pick = -1;
        int bestz = 0x7FFFFFFF;
        for (int i = 0; i < 2; i++) {
            if (!g_wins[i].open || g_wins[i].min) continue;
            if (g_wins[i].z > lastz && g_wins[i].z < bestz) {
                pick = i;
                bestz = g_wins[i].z;
            }
        }
        if (pick < 0) break;
        draw_window(pick);
        lastz = bestz;
    }
}

/* ── overview ────────────────────────────────────────────────────────── */

static void draw_overview(void) {
    if (!g_overview) return;
    rect_alpha(0, 0, W, H, 0x071018, 150);
    int cw = imin(280, W / 3 - 24), ch = 210;
    int total = cw * 3 + 36 * 2;
    int x0 = W / 2 - total / 2, y0 = H / 2 - ch / 2;
    const char *names[3] = {"Snow Desktop", "Browser", "Settings"};
    for (int i = 0; i < 3; i++) {
        int x = x0 + i * (cw + 36);
        round_rect(x, y0 + 4, cw, ch, 18, 0x000000, 90);
        round_rect(x, y0, cw, ch, 18, C_GLASS, 230);
        if (i == 0) {
            rect(x + 1, y0 + 1, cw - 2, ch - 2, 0xEAF3FB);
            for (int yy = 0; yy < ch / 2; yy++)
                rect(x + 1, y0 + 1 + yy, cw - 2, 1,
                     lerp_color(0x8FB7DA, 0xDCEBF8, yy, ch / 2));
            fill_tri(x + 20, y0 + ch - 18, x + cw / 2, y0 + 40,
                     x + cw - 20, y0 + ch - 18, 0x6F8BA7);
            fill_tri(x + cw / 2, y0 + 40, x + cw - 20, y0 + ch - 18,
                     x + cw / 2, y0 + ch - 18, 0x8AA6BF);
            rect(x + 1, y0 + ch - 26, cw - 2, 25, C_SNOW);
            snowflake(x + cw / 2, y0 + 52, 16, 0xFFFFFF, 2);
        } else if (i == 1) {
            rect(x + 1, y0 + 1, cw - 2, ch - 2, 0xF2F7FB);
            draw_icon_browser(x + cw / 2, y0 + 62);
            text_center(x + cw / 2, y0 + 100, "codeos.local/snow", C_INK, 1);
            rect(x + 24, y0 + 128, cw - 48, 1, 0xDDE5EE);
            text_center(x + cw / 2, y0 + 146, "Secure", 0x2C8A4A, 1);
        } else {
            rect(x + 1, y0 + 1, cw - 2, ch - 2, 0xF2F7FB);
            draw_icon_settings(x + cw / 2, y0 + 62);
            text_center(x + cw / 2, y0 + 100, "Glass, badge, dock", C_INK, 1);
            rect(x + 24, y0 + 128, cw - 48, 1, 0xDDE5EE);
            text_center(x + cw / 2, y0 + 146, "Tune the desktop", C_INK_SOFT, 1);
        }
        round_rect(x + 18, y0 + ch - 44, cw - 36, 28, 14, 0x0C1420, 210);
        text_center(x + cw / 2, y0 + ch - 36, names[i], 0xF5F9FF, 1);
    }
    text_center(W / 2, y0 - 34, "Activities", 0xF5F9FF, 2);
    text_center(W / 2, y0 + ch + 24, "Click a card, or Esc to close", 0xD7E2EC, 1);
}

/* ── scene ───────────────────────────────────────────────────────────── */

static void draw_scene(void) {
    kprintf("snow-dbg scene start\n");
    draw_wallpaper();
    kprintf("snow-dbg wallpaper done\n");
    draw_windows();
    kprintf("snow-dbg windows done\n");
    draw_topbar();
    draw_badge();
    draw_dock();
    draw_overview();
    kprintf("snow-dbg scene done\n");
    g_needs_redraw = 0;
    g_last_draw_ms = timer_get_milliseconds();
}

/* ── hit testing ─────────────────────────────────────────────────────── */

static int dock_hit(int mx, int my) {
    if (!g_show_dock) return -1;
    int dx, dy, dw, dh;
    dock_geom(&dx, &dy, &dw, &dh);
    if (my < dy || my >= dy + dh) return -1;
    for (int i = 0; i < 3; i++) {
        int cx = dx + 18 + i * 72 + 36;
        if (mx >= cx - 28 && mx <= cx + 28) return i;
    }
    return -1;
}

static int activities_hit(int mx, int my) {
    int by = 14, bh = 52;
    if (my < by || my >= by + bh) return 0;
    int aw = 128, ah = 32;
    int ax = W / 2 - aw / 2, ay = by + 10;
    return mx >= ax && mx < ax + aw && my >= ay && my < ay + ah;
}

static int win_hit(int mx, int my) {
    int best = -1;
    int bestz = -1;
    for (int i = 0; i < 2; i++) {
        Win *w = &g_wins[i];
        if (!w->open || w->min) continue;
        if (mx >= w->x && mx < w->x + w->w &&
            my >= w->y && my < w->y + w->h) {
            if (w->z > bestz) { best = i; bestz = w->z; }
        }
    }
    return best;
}

static int win_part(Win *w, int mx, int my) {
    if (my < w->y + 38) {
        int ly = w->y + 19;
        if (my >= ly - 10 && my <= ly + 10) {
            if (mx >= w->x + 10 && mx <= w->x + 30) return 1; /* close */
            if (mx >= w->x + 30 && mx <= w->x + 50) return 2; /* min */
            if (mx >= w->x + 50 && mx <= w->x + 70) return 3; /* max */
        }
        return 4; /* title band drag */
    }
    return 0;
}

static void settings_click(Win *w, int mx, int my) {
    int py = w->y + 52;
    for (int i = 0; i < 3; i++) {
        int ry = py + 12 + i * 48;
        if (mx >= w->x + 24 && mx < w->x + w->w - 24 &&
            my >= ry && my < ry + 40) {
            if (i == 0) g_blur = !g_blur;
            else if (i == 1) g_show_badge = !g_show_badge;
            else g_show_dock = !g_show_dock;
            g_needs_redraw = 1;
            return;
        }
    }
    int ry = py + 12 + 3 * 48;
    for (int i = 0; i < 3; i++) {
        int bx = w->x + w->w - 154 + i * 34;
        if (mx >= bx && mx < bx + 28 && my >= ry + 7 && my < ry + 33) {
            g_tree_density = i;
            g_needs_redraw = 1;
            return;
        }
    }
}

static void browser_click(Win *w, int mx, int my) {
    int cy = w->y + 44;
    int py = cy + 44;
    int iy = py + 74, ih = 104;
    int bw = 150, bh = 30;
    int bx = w->x + w->w - bw - 28, by = iy + ih + 16;
    if (mx >= bx && mx < bx + bw && my >= by && my < by + bh) {
        win_open(1);
        g_needs_redraw = 1;
    }
}

static void on_press(int mx, int my) {
    if (g_overview) {
        int cw = imin(280, W / 3 - 24), ch = 210;
        int total = cw * 3 + 36 * 2;
        int x0 = W / 2 - total / 2, y0 = H / 2 - ch / 2;
        for (int i = 0; i < 3; i++) {
            int x = x0 + i * (cw + 36);
            if (mx >= x && mx < x + cw && my >= y0 && my < y0 + ch) {
                g_overview = 0;
                if (i == 0) { g_needs_redraw = 1; }
                else if (i == 1) win_open(0);
                else win_open(1);
                g_needs_redraw = 1;
                return;
            }
        }
        g_overview = 0;
        g_needs_redraw = 1;
        return;
    }

    if (activities_hit(mx, my)) {
        g_overview = 1;
        g_needs_redraw = 1;
        return;
    }

    int di = dock_hit(mx, my);
    if (di >= 0) {
        if (di == 0) win_open(0);
        else if (di == 1) win_open(1);
        else {
            g_show_badge = !g_show_badge;
            g_needs_redraw = 1;
        }
        return;
    }

    int wi = win_hit(mx, my);
    if (wi >= 0) {
        Win *w = &g_wins[wi];
        win_raise(wi);
        int part = win_part(w, mx, my);
        if (part == 1) win_close(wi);
        else if (part == 2) win_minimize(wi);
        else if (part == 3) win_maximize(wi);
        else if (part == 4) {
            g_drag_win = wi;
            g_drag_dx = mx - w->x;
            g_drag_dy = my - w->y;
        } else {
            if (wi == 0) browser_click(w, mx, my);
            else settings_click(w, mx, my);
        }
        g_needs_redraw = 1;
        return;
    }
    g_active = -1;
    g_needs_redraw = 1;
}

static void on_move(int mx, int my) {
    if (g_drag_win >= 0 && (g_last_btn & 1)) {
        Win *w = &g_wins[g_drag_win];
        int nx = mx - g_drag_dx, ny = my - g_drag_dy;
        if (nx < 8) nx = 8;
        if (ny < 80) ny = 80;
        if (nx + w->w > W - 8) nx = W - 8 - w->w;
        if (ny + w->h > H - 8) ny = H - 8 - w->h;
        if (nx != w->x || ny != w->y) {
            w->x = nx; w->y = ny;
            w->max = 0;
            g_needs_redraw = 1;
        }
        return;
    }
    int di = dock_hit(mx, my);
    if (di != g_hover_icon) {
        g_hover_icon = di;
        g_needs_redraw = 1;
    }
}

/* ── keyboard ────────────────────────────────────────────────────────── */

static int key_exit_or_close(void) {
    if (g_overview) { g_overview = 0; g_needs_redraw = 1; return 0; }
    int top = win_top();
    if (top >= 0) { win_close(top); return 0; }
    return 1;
}

static void handle_key(key_event_t *ev) {
    if (!ev->pressed) return;
    if (ev->keycode == 27 /* Esc */) {
        if (key_exit_or_close()) {
            kprintf("snow: exit requested\n");
            fb_cursor_hide();
            fb_clear();
            fb_cursor_show();
            g_snow_quit = 1;
        }
    } else if (ev->keycode == 'q' || ev->keycode == 'Q') {
        if (!g_overview && win_top() < 0) {
            kprintf("snow: exit requested\n");
            fb_cursor_hide();
            fb_clear();
            fb_cursor_show();
            g_snow_quit = 1;
        }
    } else if (ev->keycode == 'a' || ev->keycode == 'A') {
        if (ev->super) { g_overview = !g_overview; g_needs_redraw = 1; }
    }
}

} /* namespace */

extern "C" void snow_desktop_run(void) {
    W = (int)fb_getwidth();
    H = (int)fb_getheight();
    if (W <= 0 || H <= 0) return;
    FB = fb_get_active_buffer();
    if (!FB) return;
    STRIDE = fb_get_pitch() / 4;
    if (STRIDE < W) STRIDE = W;

    kprintf("snow: starting Snow Desktop session (%dx%d)\n", W, H);
    mouse_set_bounds(W - 1, H - 1);
    if (mouse_get_x() == 0 && mouse_get_y() == 0)
        mouse_set_pos(W / 2, H / 2);
    fb_cursor_init();
    fb_cursor_show();

    g_snow_quit = 0;
    g_wins[0].open = 0; g_wins[0].z = 0;
    g_wins[1].open = 0; g_wins[1].z = 0;
    g_active = -1;
    g_overview = 0;
    g_last_btn = 0;
    g_hover_icon = -1;
    g_needs_redraw = 1;
    g_last_minute = -1;

    fb_cursor_hide();
    draw_scene();
    fb_cursor_show();

    for (;;) {
        input_poll();
        int mx = mouse_get_x(), my = mouse_get_y();
        int btn = mouse_get_buttons() & 1;
        fb_cursor_move(mx, my);

        if (btn && !g_last_btn) on_press(mx, my);
        if (!btn && g_last_btn) g_drag_win = -1;
        on_move(mx, my);
        g_last_btn = btn;

        key_event_t ev;
        while (keyboard_get_event(&ev)) handle_key(&ev);
        if (g_snow_quit) return;

        RtcTime t;
        rtc_read(&t);
        if (t.minute != g_last_minute) {
            g_last_minute = t.minute;
            g_needs_redraw = 1;
        }

        if (g_needs_redraw) {
            uint64_t now = timer_get_milliseconds();
            if (g_drag_win >= 0 && now - g_last_draw_ms < 28) {
                timer_sleep_ms(8);
                continue;
            }
            fb_cursor_hide();
            draw_scene();
            fb_cursor_show();
        }
        fb_cursor_render();
        timer_sleep_ms(16);
    }
}
