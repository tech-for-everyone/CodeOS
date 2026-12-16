#ifndef HYPERDE_INTERNAL_HPP
#define HYPERDE_INTERNAL_HPP
/* Internal shared declarations for HyperDE C++ port (was Rust hyperde_shell). */

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Kernel C ABI */
typedef int c_int;
struct RtcTime { c_int second, minute, hour, day, month, year; };

void kprintf(const char *fmt, ...);
uint32_t fb_getwidth(void);
uint32_t fb_getheight(void);
c_int fb_get_pitch(void);
uint8_t fb_get_bpp(void);
uint32_t *fb_get_active_buffer(void);
void rtc_read(struct RtcTime *t);
uint64_t timer_get_milliseconds(void);
uint64_t sched_busy_ticks(void);
uint64_t pmm_count_used(void);
uint64_t pmm_total_pages(void);
int lvgl_wm_window_count(const void *wm);
const void *lvgl_wm_window_at(const void *wm, int idx);

/* lvgl window layout (mirrors Rust LvglWindow / kernel WM) */
typedef struct { c_int x, y, w, h; } LvglRect;
typedef struct {
    c_int id;
    uint8_t title[128];
    LvglRect rect;
    void *obj;
    c_int visible;
    c_int focused;
} LvglWindow;

/* penrose bridge (X11 desktop windows) */
typedef struct {
    uint32_t xid;
    int16_t x, y, w, h;
    uint8_t mapped;
    uint8_t focused;
    char title[40];
} PrsDesktopWin;
int prs_desktop_windows(PrsDesktopWin *buf, int max);

/* Wayland-style compositor/server (hyperde_wayland.cpp).  Used when conf.lua
 * selects backend = "wayland"; validates the wire protocol, owns wl_shm/xdg
 * surface state, and composites committed buffers into the framebuffer. */
int hyperde_wl_dispatch(uint32_t obj, uint32_t opcode, const uint32_t *args);
int hyperde_wl_dispatch_wire(uint32_t obj, const uint8_t *message, size_t len);
void hyperde_wl_reset_client(void);
int hyperde_wl_pool_register(void *data, uint32_t size);
int hyperde_wl_surface_count(void);
void hyperde_wl_compose(uint32_t *dst, uint32_t stride, uint32_t w, uint32_t h,
                        int clip_top, int clip_bottom);
void hyperde_wl_selftest(void);

#ifdef __cplusplus
}
#endif

#define PRS_WIN_MAX 32
#define RELAX __ATOMIC_RELAXED
#define ACQREL __ATOMIC_ACQ_REL

struct Palette {
    uint32_t accent, green, text, sub;
    uint32_t glass_top, glass_bot, glass_alpha;
    uint32_t focused_border, normal_border, border_width, bar_h;
    /* Extended chrome colours so a theme can repaint the rail and window
     * bands, not just the accent. */
    uint32_t bar_bg, title_bg, title_dim, sep;
    uint32_t close, shadow, highlight, dim;
};

extern "C" const Palette *hyperde_pal(void);
extern "C" void hyperde_palette_load_config(void);

/* Named HyperDE palette presets (see hyperde_theme.cpp). */
extern "C" uint32_t hyperde_theme_count(void);
extern "C" const char *hyperde_theme_name_at(uint32_t idx);
extern "C" const char *hyperde_theme_default_name(void);
extern "C" int hyperde_theme_lookup(const char *name, Palette *out);

/* Active selection, applied to the live Palette. */
extern "C" const char *hyperde_shell_theme_name(void);
extern "C" int hyperde_shell_set_theme(const char *name);
extern "C" const char *hyperde_shell_next_theme(void);
extern "C" uint32_t hyperde_scancode_to_key_pub(uint32_t sc);

/* shared primitives implemented in hyperde_shell.cpp */
void hyperde_glass_px(uint32_t *buf, uint32_t stride, uint32_t w, uint32_t h, int64_t x, int64_t y, uint32_t g, uint32_t alpha);
void hyperde_fill_circle(uint32_t *buf, uint32_t stride, uint32_t w, uint32_t h, int64_t cx, int64_t cy, int64_t r, uint32_t c, uint32_t alpha);
void hyperde_round_rect(uint32_t *buf, uint32_t stride, uint32_t w, uint32_t h, int64_t x0, int64_t y0, int64_t x1, int64_t y1, int64_t r, uint32_t c, uint32_t alpha);
int64_t hyperde_draw_text(uint32_t *buf, uint32_t stride, uint32_t w, uint32_t h, int64_t x, int64_t y0, const uint8_t *s, size_t n, uint32_t color, int64_t scale, uint32_t alpha);

#endif
