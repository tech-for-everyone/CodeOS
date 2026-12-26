/* user_wm.c — user-process window bridge (Android apps on the desktop).
 *
 * Maps WM-protocol messages written to fd 3 by a userspace process onto
 * desktop windows. The bridge is LVGL-backed (this kernel's compositor):
 * each app window gets an lvgl_wm window whose content is an lv_canvas
 * backed by a software ARGB buffer (BGRA byte order, matching
 * LV_COLOR_DEPTH 32 TRUE_COLOR). Drawing happens on the app's thread with
 * interrupts masked; LVGL object work happens lazily on the compositor
 * thread through user_wm_tick(), so no LVGL call ever runs off-thread.
 *
 * Event flow (fd 4): CONN (window created), then KEY / MOUSE while the
 * window is active, CLOSED when the window is destroyed. App exits drop
 * their client on the next tick.
 */

#include "user_wm.h"
#include "kprintf.h"
#include "string.h"
#include "process.h"
#include "pmm.h"
#include "mm.h"
#include "fb.h"
#include "lvgl_wm.h"
#include "lvgl_port.h"
#include "lvgl/lvgl.h"

#include "../arch/arm64/font8x16.h"

/* Backdrop color for Zircon mode (matches bootsplash C_BASE). */
#define UW_BACKDROP 0xFF1C1C1E

/* ─── WM protocol constants (userspace/include/wm_protocol.h) ─── */
enum {
    WM_CREATE_WIN = 0x01,
    WM_CLOSE_WIN  = 0x02,
    WM_SET_SCALE  = 0x07,   /* window handle, scale, flags */
    WM_FILL_RECT  = 0x10,
    WM_DRAW_STR   = 0x11,
    WM_CLEAR      = 0x12,
    WM_FLUSH      = 0x15,

    WM_EV_KEY    = 0x80,
    WM_EV_MOUSE  = 0x81,
    WM_EV_CLOSED = 0x83,
    WM_EV_CONN   = 0x84,
};

/* Flags for WM_SET_SCALE. */
#define WM_FLAG_FULLSCREEN 0x01   /* the client owns the whole panel */

#define UW_CANVAS_MAX ((size_t)0x800000) /* 8 MiB software canvas cap */

typedef struct {
    int used;
    int pid;
    int win;                       /* handle (slot index + 1) or 0 */
    uint8_t ev[UW_EV_RING][8];
    uint8_t ev_len[UW_EV_RING];
    int ev_head;
    int ev_tail;
} uw_client_t;

typedef struct {
    int used;
    int pid;
    int handle;                    /* wire handle (slot + 1) */
    int w, h;                      /* the client's logical size */
    int x, y;                      /* the window's origin on the panel */
    int scale;                     /* panel pixels per logical pixel (1 = 1:1) */
    int fullscreen;                /* the client owns the whole panel */
    uint32_t *buf;                 /* software ARGB surface (virtual) */
    uint64_t buf_phys;             /* physical base of the surface pages */
    size_t buf_pages;
    int dirty;                     /* needs LVGL repaint */
    int want_create;               /* build LVGL objects on next tick */
    int want_destroy;
    int have_canvas;               /* lvgl window created on compositor thread */
    int lw;                        /* lvgl_wm window id */
    lv_obj_t *canvas;
    char title[UW_MAX_TITLE + 1];
} uw_win_t;

static uw_client_t uw_clients[UW_MAX_CLIENTS];
static uw_win_t    uw_windows[UW_MAX_WINDOWS];
static int uw_ready;
static int uw_inited;
static int uw_qt_mode;

static lvgl_wm_t uw_wm;
static int uw_wm_init_done;

static int uw_last_click_win;      /* uw window handle (0 = none), for key routing */

/* Interrupt-masked critical section (single-CPU assumption, same approach
 * as the rest of the kernel's shared rings). */
static inline void uw_lock(void)   { __asm__ volatile("cli" : : : "memory"); }
static inline void uw_unlock(void) { __asm__ volatile("sti" : : : "memory"); }

/* ─── lookup helpers ─── */

static uw_client_t *uw_client_find(int pid) {
    for (int i = 0; i < UW_MAX_CLIENTS; i++)
        if (uw_clients[i].used && uw_clients[i].pid == pid)
            return &uw_clients[i];
    return 0;
}

static uw_client_t *uw_client_alloc(int pid) {
    uw_client_t *c;
    for (int i = 0; i < UW_MAX_CLIENTS; i++) {
        if (uw_clients[i].used) continue;
        c = &uw_clients[i];
        memset(c, 0, sizeof(*c));
        c->used = 1;
        c->pid = pid;
        return c;
    }
    return 0;
}

static void uw_client_free(uw_client_t *c) {
    memset(c, 0, sizeof(*c));
}

static uw_win_t *uw_win_by_handle(int handle) {
    int idx = handle - 1;
    if (idx < 0 || idx >= UW_MAX_WINDOWS) return 0;
    if (!uw_windows[idx].used) return 0;
    return &uw_windows[idx];
}

static void uw_queue_event(uw_client_t *c, const uint8_t *ev, int len) {
    if (!c || len <= 0 || len > 8) return;
    int next = (c->ev_tail + 1) % UW_EV_RING;
    if (next == c->ev_head) return; /* ring full: drop */
    memcpy(c->ev[c->ev_tail], ev, len);
    c->ev_len[c->ev_tail] = (uint8_t)len;
    c->ev_tail = next;
}

/* ─── software surface rendering ─── */

static void uw_surface_free(uw_win_t *w) {
    if (w->buf) {
        pmm_free_pages(w->buf_phys, w->buf_pages);
        w->buf = 0;
        w->buf_phys = 0;
        w->buf_pages = 0;
    }
}

static int uw_surface_alloc(uw_win_t *w) {
    size_t bytes = (size_t)w->w * (size_t)w->h * 4;
    if (bytes == 0 || bytes > UW_CANVAS_MAX) return -1;
    size_t pages = (bytes + 0xFFF) / 0x1000;
    uint64_t phys = pmm_alloc_pages(pages);
    if (!phys) {
        kprintf("user_wm: surface alloc failed (%u x %u)\n", w->w, w->h);
        return -1;
    }
    w->buf = (uint32_t *)phys_to_virt(phys);
    w->buf_phys = phys;
    w->buf_pages = pages;
    return 0;
}

static void uw_fill_rect(uw_win_t *w, int x, int y, int rw, int rh, uint32_t argb) {
    if (x < 0) { rw += x; x = 0; }
    if (y < 0) { rh += y; y = 0; }
    if (rw <= 0 || rh <= 0) return;
    if (x >= w->w || y >= w->h) return;
    if (x + rw > w->w) rw = w->w - x;
    if (y + rh > w->h) rh = w->h - y;
    for (int row = 0; row < rh; row++) {
        uint32_t *dst = w->buf + (size_t)(y + row) * w->w + x;
        for (int i = 0; i < rw; i++) dst[i] = argb;
    }
}

static void uw_draw_str(uw_win_t *w, int x, int y, uint32_t argb, const char *s) {
    if (!s) return;
    while (*s) {
        uint8_t ch = (uint8_t)*s++;
        const uint8_t *g = &font8x16[ch * 16];
        for (int row = 0; row < 16; row++) {
            uint8_t bits = g[row];
            if (!bits) continue;
            int gy = y + row;
            if (gy < 0 || gy >= w->h) continue;
            for (int col = 0; col < 8; col++) {
                if (!(bits & (0x80 >> col))) continue;
                int gx = x + col;
                if (gx < 0 || gx >= w->w) continue;
                w->buf[(size_t)gy * w->w + gx] = argb;
            }
        }
        x += 8;
        if (x >= w->w + 8) break;
    }
}

/* ─── compositor side (desktop thread) ─── */

static void uw_ensure_wm(void) {
    if (uw_wm_init_done) return;
    uw_wm_init_done = 1;
    int w = fb_getwidth();
    int h = fb_getheight();
    if (w <= 0) w = 1280;
    if (h <= 0) h = 800;
    lvgl_wm_init(&uw_wm, w, h, 24);
    /* The bridge WM owns a full-screen wrapper above the desktop: make it
     * fully transparent and not clickable so it never covers Qt's windows
     * or steals desktop input -- only the app canvases inside it show. */
    if (uw_wm.screen) {
        lv_obj_set_style_bg_opa(uw_wm.screen, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_opa(uw_wm.screen, LV_OPA_TRANSP, 0);
        lv_obj_clear_flag(uw_wm.screen, LV_OBJ_FLAG_CLICKABLE);
    }
}

static void uw_compose_window(uw_win_t *w) {
    lvgl_wm_rect_t rect;
    int id = lvgl_wm_create_window(&uw_wm, w->title, w->w, w->h, &rect);
    if (!id) return;
    lvgl_wm_window_t *lw = lvgl_wm_find_window(&uw_wm, id);
    if (!lw || !lw->obj) {
        lvgl_wm_destroy_window(&uw_wm, id);
        return;
    }
    w->x = rect.x;
    w->y = rect.y;
    w->lw = id;

    lv_obj_t *cv = lv_canvas_create(lw->obj);
    if (!cv) {
        lvgl_wm_destroy_window(&uw_wm, id);
        return;
    }
    lv_canvas_set_buffer(cv, w->buf, w->w, w->h, LV_IMG_CF_TRUE_COLOR);
    lv_obj_set_pos(cv, 0, 0);
    lv_obj_set_size(cv, w->w, w->h);
    lv_obj_move_to_index(lw->obj, -1); /* float above the desktop */

    w->canvas = cv;
    w->have_canvas = 1;
    w->dirty = 1;
}

static void uw_destroy_window(uw_win_t *w) {
    uw_client_t *c = uw_client_find(w->pid);
    uint8_t ev[2];

    if (w->have_canvas) {
        if (w->canvas) lv_obj_del(w->canvas);
        if (w->lw) lvgl_wm_destroy_window(&uw_wm, w->lw);
        w->have_canvas = 0;
        w->canvas = 0;
        w->lw = 0;
    }
    if (uw_last_click_win == w->handle)
        uw_last_click_win = 0;

    ev[0] = WM_EV_CLOSED;
    ev[1] = (uint8_t)w->handle;
    uw_queue_event(c, ev, 2);

    uw_surface_free(w);
    memset(w, 0, sizeof(*w));

    if (c && c->win == w->handle)
        c->win = 0;
}

/* ─── raw-framebuffer presenter (Zircon mode, no LVGL) ─── */

/* The kernel console and a client draw into the SAME framebuffer, and the
 * console's fb_putchar() *scrolls* the screen when it reaches the bottom.
 * A scroll shifts the whole image up -- including the client's UI, which the
 * client painted once and will not repaint.
 *
 * So a single kernel message was enough to punch a black band into the
 * phone's home screen, and a busy kernel pushed the whole UI off the top:
 * the Zircon home screen went black within a second of appearing, while the
 * client's own window buffer still held every pixel.  (The window buffer was
 * the giveaway -- the framebuffer was scrolled, the buffer was not.)
 *
 * The fix is ownership: once a client owns the screen, the console goes
 * back to the serial port, which is where a kernel log belongs anyway.
 * Until then the console stays on the framebuffer, so the boot log is
 * still visible on screen while nothing else has claimed it. */
static void uw_console_to_serial(void) {
    static int done = 0;
    if (done) return;
    done = 1;
    kprintf_set_output(0, 0);
}

/* The window's size on the panel: its logical size times the scale. */
static void uw_window_panel_size(const uw_win_t *w, int *pw, int *ph) {
    int s = w->scale > 0 ? w->scale : 1;
    *pw = w->w * s;
    *ph = w->h * s;
}

/* Place the window in the middle of the usable panel, at its scaled size.
 * The fallback desktop reserves a top bar and a dock; centering against the
 * whole framebuffer would let a tall window cover the dock and undo the UI
 * work.  When no console viewport is set this is the old full-screen centre. */
static void uw_window_center(uw_win_t *w, int fb_w, int fb_h) {
    int pw, ph;
    uw_window_panel_size(w, &pw, &ph);
    int top = 0, bottom = 0;
    fb_get_text_viewport(&top, &bottom);
    int safe_h = fb_h - top - bottom;

    w->x = (fb_w - pw) / 2;
    if (safe_h > 0 && ph <= safe_h)
        w->y = top + (safe_h - ph) / 2;
    else
        w->y = (fb_h - ph) / 2;
    if (w->x < 0) w->x = 0;
    if (w->y < top) w->y = top;
}

/* The panel's backdrop.
 *
 * fb_fill() goes through the pixelman compositing, which is a no-op in the
 * Zircon tree (there is no pixelman there), so the presenter fills the
 * panel itself.  A client that owns the whole panel needs this: a
 * letterboxed phone interface on a bigger panel must not leave the rest of
 * the panel as whatever was in the framebuffer before, which is black.
 */
static void uw_fill_backdrop(void) {
    uint32_t *dst = fb_get_active_buffer();
    if (!dst) return;
    int fb_w = (int)fb_getwidth();
    int fb_h = (int)fb_getheight();
    int stride = fb_get_pitch() / 4;
    if (stride <= 0) stride = fb_w;
    for (int y = 0; y < fb_h; y++) {
        uint32_t *row = dst + (size_t)y * stride;
        for (int x = 0; x < fb_w; x++) row[x] = UW_BACKDROP;
    }
}

static void uw_raw_blit_window(uw_win_t *w) {
    if (!w->used || !w->have_canvas || !w->buf) return;
    uint32_t *dst = fb_get_active_buffer();
    if (!dst) return;

    int fb_w = (int)fb_getwidth();
    int fb_h = (int)fb_getheight();
    int fb_stride = fb_get_pitch() / 4;
    if (fb_stride <= 0) fb_stride = fb_w;

    int s = w->scale > 0 ? w->scale : 1;
    int wx = w->x;
    int wy = w->y;
    int ww, wh;
    uw_window_panel_size(w, &ww, &wh);

    /* clip to framebuffer */
    int sx = 0, sy = 0;
    if (wx < 0) { sx = -wx; wx = 0; }
    if (wy < 0) { sy = -wy; wy = 0; }
    if (wx + ww > fb_w) ww = fb_w - wx;
    if (wy + wh > fb_h) wh = fb_h - wy;
    if (ww <= 0 || wh <= 0) return;

    /* The client's surface is in logical pixels; the panel is scale times
     * bigger, so each logical pixel is replicated into a scale x scale
     * block.  A phone whose panel is 1080 wide but whose interface is 360
     * logical pixels wide is exactly this case. */
    if (s == 1) {
        uint32_t *src = w->buf + (size_t)sy * w->w + sx;
        for (int row = 0; row < wh; row++) {
            uint32_t *d = dst + (size_t)(wy + row) * fb_stride + wx;
            uint32_t *src_row = src + (size_t)row * w->w;
            for (int i = 0; i < ww; i++) d[i] = src_row[i];
        }
        return;
    }

    for (int srow = 0; srow < w->h; srow++) {
        const uint32_t *sr = w->buf + (size_t)srow * w->w;
        for (int dy = 0; dy < s; dy++) {
            int py = wy + srow * s + dy - sy;
            if (py < 0 || py >= fb_h) continue;
            uint32_t *d = dst + (size_t)py * fb_stride + wx;
            int col = 0;
            for (int scol = 0; scol < w->w && col < ww; scol++) {
                uint32_t v = sr[scol];
                for (int k = 0; k < s && col < ww; k++) d[col++] = v;
            }
        }
    }
}

static void uw_raw_tick(void) {
    /* In raw mode, place windows centered and blit them directly to the fb. */
    int fb_w = (int)fb_getwidth();
    int fb_h = (int)fb_getheight();

    /* clear backdrop once on first tick (bootsplash_finish leaves C_BASE).
     * The Qt desktop already paints its own backdrop; clearing it here would
     * erase the menubar and dock. */
    static int backdrop_done = 0;
    extern int hyperde_native_active(void) __attribute__((weak));
    if (!uw_qt_mode && !backdrop_done &&
        !(hyperde_native_active && hyperde_native_active())) {
        fb_fill(UW_BACKDROP);
        backdrop_done = 1;
    }

    uw_lock();
    /* create */
    for (int i = 0; i < UW_MAX_WINDOWS; i++) {
        uw_win_t *w = &uw_windows[i];
        if (w->used && w->want_create && !w->have_canvas) {
            /* center the window on the framebuffer, at its scaled size */
            uw_window_center(w, fb_w, fb_h);
            w->have_canvas = 1;
            w->dirty = 1;
            uw_client_t *c = uw_client_find(w->pid);
            uint8_t ev[2] = { WM_EV_CONN, (uint8_t)w->handle };
            uw_queue_event(c, ev, 2);
            w->want_create = 0;
        }
    }

    /* blit dirty surfaces */
    for (int i = 0; i < UW_MAX_WINDOWS; i++) {
        uw_win_t *w = &uw_windows[i];
        if (w->used && w->have_canvas && w->dirty) {
            /* A client that owns the panel gets the backdrop cleared first,
             * so the area around a letterboxed interface is the backdrop
             * colour and not leftover framebuffer. */
            if (w->fullscreen) uw_fill_backdrop();
            uw_raw_blit_window(w);
            w->dirty = 0;
            /* The cursor saves the pixels under it so it can put them back
             * when it moves.  Those pixels were the *previous* content of
             * the screen, so after a client repaints, the saved copy is
             * stale: moving the cursor would restore the old image and
             * leave a black patch where the client had drawn.  Drop the
             * saved copy so the next cursor render takes a fresh one. */
            fb_cursor_invalidate();
        }
    }

    /* destroy */
    for (int i = 0; i < UW_MAX_WINDOWS; i++) {
        uw_win_t *w = &uw_windows[i];
        if (w->used && w->want_destroy) {
            /* clear the window rect on the fb */
            uint32_t *dst = fb_get_active_buffer();
            int fb_stride = fb_get_pitch() / 4;
            if (dst && fb_stride > 0) {
                int wx = w->x, wy = w->y, ww, wh;
                uw_window_panel_size(w, &ww, &wh);
                if (wx < 0) { ww += wx; wx = 0; }
                if (wy < 0) { wh += wy; wy = 0; }
                if (ww > 0 && wh > 0) {
                    for (int row = 0; row < wh; row++)
                        for (int col = 0; col < ww; col++)
                            dst[(size_t)(wy + row) * fb_stride + wx + col] = UW_BACKDROP;
                }
            }
            uw_destroy_window(w);
        }
    }

    /* reap dead clients */
    for (int i = 0; i < UW_MAX_CLIENTS; i++) {
        uw_client_t *c = &uw_clients[i];
        if (!c->used) continue;
        process_t *pg = proc_get(c->pid);
        if (!pg && c->win == 0) {
            uw_client_free(c);
            continue;
        }
        if (!pg && c->win != 0) {
            for (int j = 0; j < UW_MAX_WINDOWS; j++)
                if (uw_windows[j].used && uw_windows[j].pid == c->pid)
                    uw_windows[j].want_destroy = 1;
        }
    }
    uw_unlock();
}

void user_wm_set_qt_mode(int on) { uw_qt_mode = on ? 1 : 0; }

void user_wm_present_qt(void) {
    if (!uw_ready || !uw_qt_mode) return;
    uw_lock();
    /* Windowland just repainted the frame, so every live surface has to be
     * copied again even if its own dirty bit was already cleared. */
    for (int i = 0; i < UW_MAX_WINDOWS; i++)
        if (uw_windows[i].used && uw_windows[i].have_canvas)
            uw_windows[i].dirty = 1;
    uw_unlock();
    uw_raw_tick();
}

void user_wm_tick(void) {
    if (!uw_ready) return;

    if (!lvgl_port_ready() || uw_qt_mode) {
        uw_raw_tick();
        return;
    }

    uw_lock();
    uw_ensure_wm();

    /* create */
    for (int i = 0; i < UW_MAX_WINDOWS; i++) {
        uw_win_t *w = &uw_windows[i];
        if (w->used && w->want_create && !w->have_canvas) {
            uw_compose_window(w);
            if (w->have_canvas) {
                uw_client_t *c = uw_client_find(w->pid);
                uint8_t ev[2] = { WM_EV_CONN, (uint8_t)w->handle };
                uw_queue_event(c, ev, 2);
            }
            w->want_create = 0;
        }
    }

    /* repaint dirty surfaces */
    for (int i = 0; i < UW_MAX_WINDOWS; i++) {
        uw_win_t *w = &uw_windows[i];
        if (w->used && w->have_canvas && w->dirty && w->canvas) {
            lv_obj_invalidate(w->canvas);
            w->dirty = 0;
        }
    }

    /* destroy */
    for (int i = 0; i < UW_MAX_WINDOWS; i++) {
        uw_win_t *w = &uw_windows[i];
        if (w->used && w->want_destroy) {
            uw_destroy_window(w);
        }
    }

    /* reap dead clients (window close or process gone) */
    for (int i = 0; i < UW_MAX_CLIENTS; i++) {
        uw_client_t *c = &uw_clients[i];
        if (!c->used) continue;
        process_t *pg = proc_get(c->pid);
        if (!pg && c->win == 0) {
            uw_client_free(c);
            continue;
        }
        if (!pg && c->win != 0) {
            /* process exited but window still exists: mark window for destruction
             * but KEEP the client alive until the window is actually destroyed */
            for (int j = 0; j < UW_MAX_WINDOWS; j++)
                if (uw_windows[j].used && uw_windows[j].pid == c->pid)
                    uw_windows[j].want_destroy = 1;
            /* Don't free the client yet - wait for window destruction */
        }
        /* If process is alive, do nothing */
    }
    uw_unlock();
}

void user_wm_init(void) {
    uw_ready = 1;
    uw_inited = 1;
}

int user_wm_ready(void) {
    return uw_ready;
}

int user_wm_ready_raw(void) {
    return uw_ready;
}

/* ─── input routing (compositor thread) ─── */

static int pid_of_handle(int handle) {
    uw_win_t *w = uw_win_by_handle(handle);
    return w ? w->pid : -1;
}

void user_wm_input_pointer(int x, int y, int pressed) {
    uw_client_t *c;
    uw_win_t *w;
    int hid;

    if (!uw_ready) return;

    uw_lock();
    if (pressed) {
        if (lvgl_port_ready() && uw_wm_init_done) {
            int r = lvgl_wm_hit_test(&uw_wm, x, y);
            hid = 0;
            if (r) {
                lvgl_wm_window_t *lw = lvgl_wm_find_window(&uw_wm, r);
                if (lw) {
                    for (int i = 0; i < UW_MAX_WINDOWS; i++)
                        if (uw_windows[i].used && uw_windows[i].lw == r)
                            hid = uw_windows[i].handle;
                }
            }
        } else {
            /* raw mode: find topmost window containing the point.  The
             * window's place on the panel is its scaled size, so the hit
             * test is in panel pixels. */
            hid = 0;
            for (int i = UW_MAX_WINDOWS - 1; i >= 0; i--) {
                if (uw_windows[i].used && uw_windows[i].have_canvas) {
                    int pw, ph;
                    uw_window_panel_size(&uw_windows[i], &pw, &ph);
                    int wx = x - uw_windows[i].x;
                    int wy = y - uw_windows[i].y;
                    if (wx >= 0 && wx < pw && wy >= 0 && wy < ph) {
                        hid = uw_windows[i].handle;
                        break;
                    }
                }
            }
        }
        if (hid) uw_last_click_win = hid;
    }

    hid = uw_last_click_win;
    if (hid && pid_of_handle(hid) >= 0) {
        w = uw_win_by_handle(hid);
        if (w && w->used) {
            c = uw_client_find(w->pid);
            if (c) {
                uint8_t ev[8];
                /* The client works in logical pixels, so the panel
                 * coordinates are divided by the window's scale before they
                 * are handed over. */
                int s = w->scale > 0 ? w->scale : 1;
                int wx = (x - w->x) / s;
                int wy = (y - w->y) / s;
                ev[0] = WM_EV_MOUSE;
                ev[1] = (uint8_t)hid;
                ev[2] = wx & 0xFF; ev[3] = (wx >> 8) & 0xFF;
                ev[4] = wy & 0xFF; ev[5] = (wy >> 8) & 0xFF;
                ev[6] = pressed & 0xFF; ev[7] = 0;
                uw_queue_event(c, ev, 8);
            }
        }
    }
    uw_unlock();
}

void user_wm_input_key(uint8_t key, int pressed) {
    uw_client_t *c;
    uw_win_t *w;

    if (!uw_ready) return;
    uw_lock();
    w = uw_win_by_handle(uw_last_click_win);
    if (w && w->used) {
        c = uw_client_find(w->pid);
        if (c) {
            uint8_t ev[6];
            uint32_t k = key;
            ev[0] = WM_EV_KEY;
            ev[1] = (uint8_t)w->handle;
            ev[2] = k & 0xFF; ev[3] = (k >> 8) & 0xFF;
            ev[4] = (k >> 16) & 0xFF; ev[5] = (k >> 24) & 0xFF;
            if (pressed) uw_queue_event(c, ev, 6);
        }
    }
    uw_unlock();
}

/* ─── syscall side ─── */

int user_wm_setup(int pid) {
    if (!uw_ready) return -1;
    uw_lock();
    if (!uw_client_find(pid)) {
        if (!uw_client_alloc(pid)) {
            uw_unlock();
            return -1;
        }
    }
    uw_unlock();
    return 0;
}

int user_wm_active(int pid) {
    return uw_client_find(pid) != 0;
}

int user_wm_release(int pid) {
    uw_lock();
    uw_client_t *c = uw_client_find(pid);
    if (c) uw_client_free(c);
    for (int i = 0; i < UW_MAX_WINDOWS; i++)
        if (uw_windows[i].used && uw_windows[i].pid == pid)
            uw_windows[i].want_destroy = 1;
    uw_unlock();
    return 0;
}

int user_wm_msg_in(int pid, const void *buf, int len) {
    const uint8_t *m = buf;
    uw_client_t *c;
    uw_win_t *w;
    int r;

    if (!uw_ready || !buf || len < 1) return -1;
    uw_lock();
    c = uw_client_find(pid);
    if (!c) { uw_unlock(); return -1; }

    switch (m[0]) {
    case WM_CREATE_WIN: {
        if (len < 6) { uw_unlock(); return -1; }
        int ww = m[1] | (m[2] << 8);
        int wh = m[3] | (m[4] << 8);
        int tlen = m[5];
        if (ww < 8) ww = 8;
        if (wh < 8) wh = 8;
        if (c->win) { /* apps use a single window */
            uw_unlock();
            return 0;
        }
        /* find a free slot */
        int slot = -1;
        for (int i = 0; i < UW_MAX_WINDOWS; i++) {
            if (!uw_windows[i].used) { slot = i; break; }
        }
        if (slot < 0) { uw_unlock(); return -1; }
        w = &uw_windows[slot];
        memset(w, 0, sizeof(*w));
        w->used = 1;
        w->pid = pid;
        w->handle = slot + 1;
        w->w = ww;
        w->h = wh;
        w->scale = 1;             /* 1:1 until the client says otherwise */
        if (tlen > 0) {
            if (tlen > UW_MAX_TITLE) tlen = UW_MAX_TITLE;
            for (int i = 0; i < tlen && 6 + i < len; i++)
                w->title[i] = m[6 + i];
        }
        if (uw_surface_alloc(w) < 0) {
            memset(w, 0, sizeof(*w));
            uw_unlock();
            return -1;
        }
        c->win = w->handle;

        /* In raw mode (also forced by the Qt desktop), create the window and
         * queue CONN event synchronously.  The LVGL path defers creation to a
         * tick that the Qt event loop does not run. */
        if (!lvgl_port_ready() || uw_qt_mode) {
            /* center the window on the framebuffer, at its scaled size */
            int fb_w = (int)fb_getwidth();
            int fb_h = (int)fb_getheight();
            uw_window_center(w, fb_w, fb_h);
            w->have_canvas = 1;
            w->dirty = 1;
            /* A client is about to own the screen, so the kernel console
             * must stop drawing into it -- see uw_console_to_serial().  This
             * has to happen here, in the raw branch: in raw mode the window
             * is created inline, so the want_create path in uw_raw_tick()
             * never runs. */
            uw_console_to_serial();
            uint8_t ev[2] = { WM_EV_CONN, (uint8_t)w->handle };
            uw_queue_event(c, ev, 2);
        } else {
            w->want_create = 1;
        }
        uw_unlock();
        return 0;
    }
    case WM_SET_SCALE: {
        /* The client tells the kernel how many panel pixels one of its
         * logical pixels is worth.  A phone whose panel is 1080 wide and
         * whose interface is 360 logical pixels wide sends 3, and the
         * presenter replicates each logical pixel into a 3x3 block.  A
         * client that says nothing (the desktop) stays at 1:1.
         *
         * The fullscreen flag says the client owns the whole panel, so the
         * presenter clears the backdrop around it -- a letterboxed phone
         * interface on a bigger panel must not leave the rest of the panel
         * as whatever was in the framebuffer before. */
        if (len < 3) { uw_unlock(); return -1; }
        w = uw_win_by_handle(m[1]);
        if (!w || w->pid != pid) { uw_unlock(); return -1; }
        int s = m[2];
        if (s < 1) s = 1;
        if (s > 8) s = 8;
        w->scale = s;
        w->fullscreen = (len >= 4 && (m[3] & WM_FLAG_FULLSCREEN)) ? 1 : 0;
        /* The window's place on the panel depends on its scaled size. */
        uw_window_center(w, (int)fb_getwidth(), (int)fb_getheight());
        w->dirty = 1;
        uw_unlock();
        return 0;
    }
    case WM_CLOSE_WIN: {
        if (len < 2) { uw_unlock(); return -1; }
        w = uw_win_by_handle(m[1]);
        if (w && w->pid == pid) w->want_destroy = 1;
        uw_unlock();
        return 0;
    }
    default:
        break;
    }

    if (len < 2) { uw_unlock(); return -1; }
    w = uw_win_by_handle(m[1]);
    if (!w || w->pid != pid) { uw_unlock(); return -1; }

    switch (m[0]) {
    case WM_FILL_RECT: {
        if (len < 14) break;
        int x = m[2] | (m[3] << 8);
        int y = m[4] | (m[5] << 8);
        int rw = m[6] | (m[7] << 8);
        int rh = m[8] | (m[9] << 8);
        uint32_t col = m[10] | (m[11] << 8) | (m[12] << 16) | ((uint32_t)m[13] << 24);
        uw_fill_rect(w, x, y, rw, rh, col);
        break;
    }
    case WM_DRAW_STR: {
        if (len < 11) break;
        int x = m[2] | (m[3] << 8);
        int y = m[4] | (m[5] << 8);
        uint32_t col = m[6] | (m[7] << 8) | (m[8] << 16) | ((uint32_t)m[9] << 24);
        int slen = m[10];
        if (slen > len - 11) slen = len - 11;
        char tmp[256];
        if (slen > 255) slen = 255;
        memcpy(tmp, m + 11, slen);
        tmp[slen] = 0;
        uw_draw_str(w, x, y, col, tmp);
        break;
    }
    case WM_CLEAR: {
        uw_fill_rect(w, 0, 0, w->w, w->h, 0xFF000000);
        break;
    }
    case WM_FLUSH: {
        w->dirty = 1;
        break;
    }
    default:
        r = -1;
        uw_unlock();
        return r;
    }
    uw_unlock();
    return 0;
}

int user_wm_events_out(int pid, void *buf, int max) {
    uw_client_t *c;
    uint8_t *out = buf;
    int n = 0;

    if (!uw_ready || !buf || max <= 0) return 0;
    uw_lock();
    c = uw_client_find(pid);
    if (!c) { uw_unlock(); return 0; }
    /* No tracing here.  This runs on every event read -- the compositor
     * polls it 60 times a second -- and a kprintf per call is not a debug
     * aid, it is a flood: it fills the serial log, and (before the console
     * was detached from the framebuffer) it scrolled the client's UI off the
     * screen.  Trace the ring with a debugger, not with the console. */
    while (c->ev_head != c->ev_tail && n < max) {
        int len = c->ev_len[c->ev_head];
        if (len > max - n) break;
        memcpy(out + n, c->ev[c->ev_head], len);
        n += len;
        c->ev_head = (c->ev_head + 1) % UW_EV_RING;
    }
    uw_unlock();
    return n;
}