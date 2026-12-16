/* ───────────────────────── Wayland compositor core ─────────────────────────
 * In-kernel Wayland-style compositor used by the HyperDE / Windowland frame
 * path.  It grew out of the libwayland-server dispatch port (wl_client_
 * connection_data, wl_resource / wl_interface + wl_closure_dispatch) and now
 * carries the server-side state a compositor needs:
 *
 *   wl_display / wl_registry / wl_compositor / wl_surface
 *   wl_shm / wl_shm_pool / wl_buffer
 *   xdg_wm_base / xdg_surface / xdg_toplevel
 *
 * Committed surfaces hold a wl_shm buffer; hyperde_wl_compose() walks them in
 * stacking order and blits/premultiplies them into the framebuffer.  The
 * client transport (AF_UNIX socket + fd passing) is the remaining 1.6 work;
 * this file is the compositor half, and its wire-level self-test drives real
 * Wayland request messages through the decoder.
 *
 * RESOURCES / SURFACES / BUFFERS are file-scope arrays guarded by ARENA_LOCK,
 * so they are safe on SMP without making every field an atomic.
 */
#include "hyperde_internal.hpp"

namespace {

constexpr uint32_t ERR_INVALID_OBJECT = 0;
constexpr uint32_t ERR_INVALID_METHOD = 1;

enum {
    IFACE_DISPLAY = 0,
    IFACE_REGISTRY,
    IFACE_COMPOSITOR,
    IFACE_REGION,
    IFACE_SURFACE,
    IFACE_SHM,
    IFACE_SHM_POOL,
    IFACE_BUFFER,
    IFACE_XDG_WM_BASE,
    IFACE_XDG_SURFACE,
    IFACE_XDG_TOPLEVEL,
    IFACE_COUNT
};

constexpr int MAX_RES = 64;
constexpr int MAX_SURFACES = 16;
constexpr int MAX_BUFFERS = 32;
constexpr int MAX_POOLS = 8;
constexpr int MAX_POOL_SOURCES = 8;
constexpr int MAX_DAMAGE = 8;

struct WlRes {
    uint32_t id;
    uint8_t iface;
    int8_t state;
    bool in_use;
};

struct WlPool {
    bool in_use;
    uint8_t *data;
    uint32_t size;
};

struct WlBuffer {
    bool in_use;
    int8_t pool;
    uint32_t offset;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint32_t format; /* 0 = argb8888, 1 = xrgb8888 */
};

struct WlSurface {
    bool in_use;
    uint8_t title[64];
    int32_t pend_buf;
    int32_t cur_buf;
    int32_t pend_x;
    int32_t pend_y;
    int32_t cur_x;
    int32_t cur_y;
    uint32_t damage[MAX_DAMAGE];
    int n_damage;
    uint32_t z;
    bool mapped;
    bool configured;
    uint32_t configure_serial;
};

struct WlMethod {
    const char *name;
    void (*handler)(uint32_t obj, const uint32_t *args);
};

struct WlInterface {
    const char *name;
    const WlMethod *methods;
    int n_methods;
};

/* ── arena lock ── */

volatile int ARENA_LOCK;

void arena_lock(void) {
    while (__atomic_test_and_set(&ARENA_LOCK, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&ARENA_LOCK, __ATOMIC_RELAXED)) {
#if defined(__x86_64__) || defined(__i386__)
            __builtin_ia32_pause();
#else
            __atomic_signal_fence(__ATOMIC_RELAXED);
#endif
        }
    }
}

void arena_unlock(void) {
    __atomic_clear(&ARENA_LOCK, __ATOMIC_RELEASE);
}

WlRes RESOURCES[MAX_RES];
WlSurface SURFACES[MAX_SURFACES];
WlBuffer BUFFERS[MAX_BUFFERS];
WlPool POOLS[MAX_POOLS];

/* In-kernel stand-in for the fd passed to wl_shm.create_pool.  A real client
 * transport replaces this with SCM_RIGHTS fd passing in 1.6; the compositor
 * side only needs a (ptr,size) source. */
struct PoolSource {
    uint8_t *data;
    uint32_t size;
};
PoolSource POOL_SOURCES[MAX_POOL_SOURCES];

int CLIENT_ERROR;
uint32_t Z_COUNTER;

/* ── logging ── */

void log_u(const char *msg, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    kprintf(msg, a, b, c, d);
}

/* Interface names, used by wl_registry.bind and the interface tables. */
const char *const IFACE_NAMES[IFACE_COUNT] = {
    "wl_display", "wl_registry", "wl_compositor", "wl_region", "wl_surface",
    "wl_shm", "wl_shm_pool", "wl_buffer", "xdg_wm_base", "xdg_surface",
    "xdg_toplevel",
};

/* ── object registry ── */

int res_alloc(uint32_t id, int iface) {
    for (int i = 0; i < MAX_RES; i++) {
        WlRes &r = RESOURCES[i];
        if (!r.in_use) {
            r.id = id;
            r.iface = (uint8_t)iface;
            r.state = -1;
            r.in_use = true;
            return i;
        }
    }
    return MAX_RES;
}

void res_free_by_id(uint32_t id) {
    for (int i = 0; i < MAX_RES; i++) {
        WlRes &r = RESOURCES[i];
        if (r.in_use && r.id == id) {
            r.in_use = false;
            return;
        }
    }
}

int res_slot_by_id(uint32_t id) {
    for (int i = 0; i < MAX_RES; i++) {
        const WlRes &r = RESOURCES[i];
        if (r.in_use && r.id == id) return i;
    }
    return MAX_RES;
}

int res_slot_iface(uint32_t id, int iface) {
    int slot = res_slot_by_id(id);
    if (slot >= MAX_RES) return MAX_RES;
    if ((int)RESOURCES[slot].iface != iface) return MAX_RES;
    return slot;
}

/* ── pools / buffers ── */

int pool_alloc(uint8_t *data, uint32_t size) {
    for (int i = 0; i < MAX_POOLS; i++) {
        WlPool &p = POOLS[i];
        if (!p.in_use) {
            p.in_use = true;
            p.data = data;
            p.size = size;
            return i;
        }
    }
    return MAX_POOLS;
}

int buffer_alloc(int pool, uint32_t offset, uint32_t w, uint32_t h,
                 uint32_t stride, uint32_t format) {
    for (int i = 0; i < MAX_BUFFERS; i++) {
        WlBuffer &b = BUFFERS[i];
        if (!b.in_use) {
            b.in_use = true;
            b.pool = (int8_t)pool;
            b.offset = offset;
            b.width = w;
            b.height = h;
            b.stride = stride;
            b.format = format;
            return i;
        }
    }
    return MAX_BUFFERS;
}

bool buffer_valid(const WlBuffer &b) {
    if (!b.in_use) return false;
    if (b.pool < 0 || b.pool >= MAX_POOLS) return false;
    const WlPool &p = POOLS[b.pool];
    if (!p.in_use || !p.data) return false;
    if (b.width == 0 || b.height == 0) return false;
    if (b.stride < b.width * 4u) return false;
    uint64_t end = (uint64_t)b.offset + (uint64_t)b.stride * b.height;
    return end <= p.size;
}

/* ── surface helpers ── */

int surf_alloc(void) {
    for (int i = 0; i < MAX_SURFACES; i++) {
        WlSurface &s = SURFACES[i];
        if (!s.in_use) {
            s = WlSurface{};
            s.in_use = true;
            s.pend_buf = s.cur_buf = -1;
            return i;
        }
    }
    return MAX_SURFACES;
}

WlSurface *surf_of_obj(uint32_t obj) {
    int slot = res_slot_iface(obj, IFACE_SURFACE);
    if (slot >= MAX_RES) return nullptr;
    int st = RESOURCES[slot].state;
    if (st < 0 || st >= MAX_SURFACES) return nullptr;
    WlSurface &s = SURFACES[st];
    return s.in_use ? &s : nullptr;
}

WlSurface *surf_of_state(int state) {
    if (state < 0 || state >= MAX_SURFACES) return nullptr;
    WlSurface &s = SURFACES[state];
    return s.in_use ? &s : nullptr;
}

/* ── protocol errors ── */

void protocol_error(uint32_t code, uint32_t arg) {
    CLIENT_ERROR = 1;
    kprintf("HYPERDE: srvf protocol_err code=%u arg=%u\n", code, arg);
}

/* ── wire argument helpers ── */

uint32_t rd_u32(const uint8_t **p) {
    uint32_t v;
    __builtin_memcpy(&v, *p, sizeof(v));
    *p += 4;
    return v;
}

/* Wayland strings are (length including NUL, padded to 4) followed by UTF-8. */
const char *rd_str(const uint8_t **p, uint32_t *len) {
    uint32_t n = rd_u32(p);
    const char *s = (const char *)*p;
    uint32_t padded = (n + 3u) & ~3u;
    if (n == 0 || padded < n) {
        *len = 0;
        return "";
    }
    *p += padded;
    *len = n;
    return s;
}

void copy_cstr(uint8_t *dst, size_t cap, const char *src, uint32_t len) {
    if (!dst || cap == 0) return;
    size_t n = 0;
    if (src) {
        while (n + 1 < cap && n < len && src[n]) {
            dst[n] = (uint8_t)src[n];
            n++;
        }
    }
    dst[n] = 0;
}

/* ── wl_display ── */

void on_display_sync(uint32_t obj, const uint32_t *) {
    log_u("HYPERDE: wl_display.sync obj=%u\n", obj, 0, 0, 0);
}

void on_display_get_registry(uint32_t obj, const uint32_t *args) {
    uint32_t rid = args[0];
    int r = res_alloc(rid, IFACE_REGISTRY);
    if (r >= MAX_RES) {
        protocol_error(ERR_INVALID_METHOD, rid);
        return;
    }
    log_u("HYPERDE: wl_display.get_registry obj=%u -> %u\n", obj, rid, 0, 0);
}

/* ── wl_registry ── */

void on_registry_bind(uint32_t obj, const uint32_t *args) {
    const uint8_t *p = (const uint8_t *)args;
    uint32_t name = rd_u32(&p);
    uint32_t nlen = 0;
    const char *iface = rd_str(&p, &nlen);
    uint32_t version = rd_u32(&p);
    uint32_t new_id = rd_u32(&p);

    int ifc = -1;
    for (int i = 0; i < IFACE_COUNT; i++) {
        const char *a = IFACE_NAMES[i];
        bool same = true;
        uint32_t k = 0;
        while (a[k] && k < nlen) {
            if (a[k] != iface[k]) { same = false; break; }
            k++;
        }
        if (same && a[k] == 0 && (k + 1) == nlen) { ifc = i; break; }
    }
    if (ifc < 0) {
        kprintf("HYPERDE: srvf bind unknown interface (len=%u)\n", nlen);
        protocol_error(ERR_INVALID_METHOD, name);
        return;
    }
    if (res_alloc(new_id, ifc) >= MAX_RES) {
        protocol_error(ERR_INVALID_METHOD, new_id);
        return;
    }
    kprintf("HYPERDE: srvf wl_registry.bind obj=%u iface=%s ver=%u new=%u\n",
            obj, IFACE_NAMES[ifc], version, new_id);
}

void on_registry_destroy(uint32_t obj, const uint32_t *) {
    res_free_by_id(obj);
    log_u("HYPERDE: srvf wl_registry.destroy obj=%u\n", obj, 0, 0, 0);
}

/* ── wl_compositor / wl_region ── */

void on_compositor_create_surface(uint32_t obj, const uint32_t *args) {
    uint32_t surf_id = args[0];
    int r = res_alloc(surf_id, IFACE_SURFACE);
    if (r >= MAX_RES) {
        protocol_error(ERR_INVALID_METHOD, surf_id);
        return;
    }
    int si = surf_alloc();
    if (si >= MAX_SURFACES) {
        res_free_by_id(surf_id);
        protocol_error(ERR_INVALID_METHOD, surf_id);
        return;
    }
    RESOURCES[r].state = (int8_t)si;
    log_u("HYPERDE: srvf wl_compositor.create_surface obj=%u -> surf obj=%u (surf %u)\n",
          obj, surf_id, (uint32_t)si, 0);
}

void on_compositor_destroy(uint32_t obj, const uint32_t *) {
    res_free_by_id(obj);
    log_u("HYPERDE: srvf wl_compositor.destroy obj=%u\n", obj, 0, 0, 0);
}

void on_region_destroy(uint32_t obj, const uint32_t *) {
    res_free_by_id(obj);
}

/* ── wl_shm ── */

void on_shm_create_pool(uint32_t obj, const uint32_t *args) {
    uint32_t new_id = args[0];
    uint32_t fd = args[1];
    uint32_t size = args[2];
    uint8_t *data = nullptr;
    uint32_t avail = 0;
    if (fd >= 1 && fd <= MAX_POOL_SOURCES) {
        data = POOL_SOURCES[fd - 1].data;
        avail = POOL_SOURCES[fd - 1].size;
    }
    if (!data || size == 0 || size > avail) {
        protocol_error(ERR_INVALID_METHOD, new_id);
        return;
    }
    int r = res_alloc(new_id, IFACE_SHM_POOL);
    if (r >= MAX_RES) {
        protocol_error(ERR_INVALID_METHOD, new_id);
        return;
    }
    int pi = pool_alloc(data, size);
    if (pi >= MAX_POOLS) {
        res_free_by_id(new_id);
        protocol_error(ERR_INVALID_METHOD, new_id);
        return;
    }
    RESOURCES[r].state = (int8_t)pi;
    kprintf("HYPERDE: srvf wl_shm.create_pool obj=%u -> pool obj=%u size=%u\n",
            obj, new_id, size, 0);
}

void on_shm_destroy(uint32_t obj, const uint32_t *) {
    res_free_by_id(obj);
}

/* ── wl_shm_pool ── */

void on_pool_create_buffer(uint32_t obj, const uint32_t *args) {
    uint32_t new_id = args[0];
    uint32_t offset = args[1];
    uint32_t w = args[2];
    uint32_t h = args[3];
    uint32_t stride = args[4];
    uint32_t format = args[5];

    int slot = res_slot_by_id(obj);
    if (slot >= MAX_RES) { protocol_error(ERR_INVALID_OBJECT, obj); return; }
    int pi = RESOURCES[slot].state;
    if (pi < 0 || pi >= MAX_POOLS || !POOLS[pi].in_use) {
        protocol_error(ERR_INVALID_METHOD, new_id);
        return;
    }
    int r = res_alloc(new_id, IFACE_BUFFER);
    if (r >= MAX_RES) { protocol_error(ERR_INVALID_METHOD, new_id); return; }
    int bi = buffer_alloc(pi, offset, w, h, stride, format);
    if (bi >= MAX_BUFFERS) {
        res_free_by_id(new_id);
        protocol_error(ERR_INVALID_METHOD, new_id);
        return;
    }
    RESOURCES[r].state = (int8_t)bi;
    kprintf("HYPERDE: srvf wl_shm_pool.create_buffer obj=%u -> buf obj=%u %ux%u stride=%u\n",
            obj, new_id, w, h, stride, 0);
}

void on_pool_destroy(uint32_t obj, const uint32_t *) {
    int slot = res_slot_by_id(obj);
    if (slot < MAX_RES) {
        int pi = RESOURCES[slot].state;
        if (pi >= 0 && pi < MAX_POOLS) POOLS[pi].in_use = false;
    }
    res_free_by_id(obj);
}

void on_pool_resize(uint32_t obj, const uint32_t *args) {
    int slot = res_slot_by_id(obj);
    if (slot < MAX_RES) {
        int pi = RESOURCES[slot].state;
        if (pi >= 0 && pi < MAX_POOLS && POOLS[pi].in_use) {
            uint32_t want = args[0];
            if (want <= POOLS[pi].size) POOLS[pi].size = want;
        }
    }
}

/* ── wl_buffer ── */

void on_buffer_destroy(uint32_t obj, const uint32_t *) {
    int slot = res_slot_by_id(obj);
    if (slot < MAX_RES) {
        int bi = RESOURCES[slot].state;
        if (bi >= 0 && bi < MAX_BUFFERS) BUFFERS[bi].in_use = false;
    }
    res_free_by_id(obj);
}

/* ── wl_surface ── */

void on_surface_destroy(uint32_t obj, const uint32_t *) {
    WlSurface *s = surf_of_obj(obj);
    if (s) {
        s->in_use = false;
        s->mapped = false;
        s->cur_buf = s->pend_buf = -1;
    }
    res_free_by_id(obj);
    log_u("HYPERDE: srvf wl_surface.destroy obj=%u\n", obj, 0, 0, 0);
}

void on_surface_attach(uint32_t obj, const uint32_t *args) {
    WlSurface *s = surf_of_obj(obj);
    if (!s) return;
    uint32_t buf_id = args[0];
    int bi = -1;
    if (buf_id) {
        int slot = res_slot_iface(buf_id, IFACE_BUFFER);
        if (slot < MAX_RES) bi = RESOURCES[slot].state;
    }
    s->pend_buf = (bi >= 0 && bi < MAX_BUFFERS) ? (int32_t)bi : -1;
    s->pend_x = (int32_t)args[1];
    s->pend_y = (int32_t)args[2];
    log_u("HYPERDE: srvf wl_surface.attach obj=%u buf=%u x=%d y=%d\n",
          obj, buf_id, (uint32_t)s->pend_x, (uint32_t)s->pend_y);
}

void on_surface_damage(uint32_t obj, const uint32_t *args) {
    WlSurface *s = surf_of_obj(obj);
    if (!s) return;
    if (s->n_damage < MAX_DAMAGE) {
        s->damage[s->n_damage * 4 + 0] = args[0];
        s->damage[s->n_damage * 4 + 1] = args[1];
        s->damage[s->n_damage * 4 + 2] = args[2];
        s->damage[s->n_damage * 4 + 3] = args[3];
        s->n_damage++;
    }
    log_u("HYPERDE: srvf wl_surface.damage obj=%u d#%u x=%d y=%d\n",
          obj, (uint32_t)s->n_damage, args[0], args[1]);
}

void on_surface_commit(uint32_t obj, const uint32_t *) {
    WlSurface *s = surf_of_obj(obj);
    if (!s) return;
    s->cur_buf = s->pend_buf;
    s->cur_x = s->pend_x;
    s->cur_y = s->pend_y;
    if (s->cur_buf >= 0 && s->cur_buf < MAX_BUFFERS && buffer_valid(BUFFERS[s->cur_buf])) {
        s->mapped = true;
        s->z = ++Z_COUNTER;
    } else {
        s->mapped = false;
    }
    log_u("HYPERDE: srvf wl_surface.commit obj=%u buf=%d dmg=%u z=%u\n",
          obj, (uint32_t)s->cur_buf, (uint32_t)s->n_damage, s->z);
    s->n_damage = 0;
}

void on_surface_frame(uint32_t obj, const uint32_t *args) {
    log_u("HYPERDE: srvf wl_surface.frame obj=%u cb=%u\n", obj, args[0], 0, 0);
}

void on_surface_set_buffer_transform(uint32_t obj, const uint32_t *args) {
    log_u("HYPERDE: srvf wl_surface.set_buffer_transform obj=%u t=%u\n",
          obj, args[0], 0, 0);
}

void empty_handler(uint32_t, const uint32_t *) {}

/* ── xdg_wm_base / xdg_surface / xdg_toplevel ── */

void on_xdg_wm_base_get_xdg_surface(uint32_t obj, const uint32_t *args) {
    uint32_t new_id = args[0];
    uint32_t surf_id = args[1];
    int sslot = res_slot_iface(surf_id, IFACE_SURFACE);
    if (sslot >= MAX_RES) { protocol_error(ERR_INVALID_OBJECT, surf_id); return; }
    int r = res_alloc(new_id, IFACE_XDG_SURFACE);
    if (r >= MAX_RES) { protocol_error(ERR_INVALID_METHOD, new_id); return; }
    RESOURCES[r].state = RESOURCES[sslot].state;
    WlSurface *s = surf_of_state(RESOURCES[sslot].state);
    if (s) { s->configure_serial++; s->configured = false; }
    kprintf("HYPERDE: srvf xdg_wm_base.get_xdg_surface obj=%u -> %u surf=%u\n",
            obj, new_id, surf_id, 0);
}

void on_xdg_surface_get_toplevel(uint32_t obj, const uint32_t *args) {
    uint32_t new_id = args[0];
    int slot = res_slot_by_id(obj);
    if (slot >= MAX_RES) { protocol_error(ERR_INVALID_OBJECT, obj); return; }
    int r = res_alloc(new_id, IFACE_XDG_TOPLEVEL);
    if (r >= MAX_RES) { protocol_error(ERR_INVALID_METHOD, new_id); return; }
    RESOURCES[r].state = RESOURCES[slot].state;
    kprintf("HYPERDE: srvf xdg_surface.get_toplevel obj=%u -> %u\n",
            obj, new_id, 0, 0);
}

void on_xdg_surface_ack_configure(uint32_t obj, const uint32_t *args) {
    int slot = res_slot_by_id(obj);
    if (slot < MAX_RES) {
        WlSurface *s = surf_of_state(RESOURCES[slot].state);
        if (s) s->configured = true;
    }
    log_u("HYPERDE: srvf xdg_surface.ack_configure obj=%u serial=%u\n",
          obj, args[0], 0, 0);
}

void on_xdg_surface_destroy(uint32_t obj, const uint32_t *) {
    res_free_by_id(obj);
}

void on_toplevel_set_title(uint32_t obj, const uint32_t *args) {
    const uint8_t *p = (const uint8_t *)args;
    uint32_t n = 0;
    const char *title = rd_str(&p, &n);
    char tmp[64];
    copy_cstr((uint8_t *)tmp, sizeof(tmp), title, n);
    int slot = res_slot_by_id(obj);
    if (slot < MAX_RES) {
        WlSurface *s = surf_of_state(RESOURCES[slot].state);
        if (s) copy_cstr(s->title, sizeof(s->title), title, n);
    }
    kprintf("HYPERDE: srvf xdg_toplevel.set_title obj=%u title=%s\n", obj, tmp);
}

void on_toplevel_set_app_id(uint32_t obj, const uint32_t *args) {
    const uint8_t *p = (const uint8_t *)args;
    uint32_t n = 0;
    const char *id = rd_str(&p, &n);
    char tmp[64];
    copy_cstr((uint8_t *)tmp, sizeof(tmp), id, n);
    kprintf("HYPERDE: srvf xdg_toplevel.set_app_id obj=%u id=%s\n", obj, tmp);
}

void on_toplevel_destroy(uint32_t obj, const uint32_t *) {
    res_free_by_id(obj);
}

void on_xdg_wm_base_destroy(uint32_t obj, const uint32_t *) {
    res_free_by_id(obj);
}

void on_xdg_wm_base_pong(uint32_t obj, const uint32_t *args) {
    log_u("HYPERDE: srvf xdg_wm_base.pong obj=%u serial=%u\n", obj, args[0], 0, 0);
}

/* ── interface method tables (opcode order follows wayland.xml) ── */

const WlMethod WL_DISPLAY_METHODS[] = {
    {"sync", on_display_sync},
    {"get_registry", on_display_get_registry},
};

const WlMethod WL_REGISTRY_METHODS[] = {
    {"bind", on_registry_bind},
    {"destroy", on_registry_destroy},
};

const WlMethod WL_COMPOSITOR_METHODS[] = {
    {"create_surface", on_compositor_create_surface},
    {"create_region", empty_handler},
    {"destroy", on_compositor_destroy},
};

const WlMethod WL_REGION_METHODS[] = {
    {"destroy", on_region_destroy},
    {"add", empty_handler},
    {"subtract", empty_handler},
};

const WlMethod WL_SURFACE_METHODS[] = {
    {"destroy", on_surface_destroy},
    {"attach", on_surface_attach},
    {"damage", on_surface_damage},
    {"frame", on_surface_frame},
    {"set_opaque_region", empty_handler},
    {"set_input_region", empty_handler},
    {"commit", on_surface_commit},
    {"set_buffer_transform", on_surface_set_buffer_transform},
    {"set_buffer_scale", empty_handler},
    {"damage_buffer", on_surface_damage},
    {"offset", empty_handler},
};

const WlMethod WL_SHM_METHODS[] = {
    {"create_pool", on_shm_create_pool},
    {"release", on_shm_destroy},
};

const WlMethod WL_SHM_POOL_METHODS[] = {
    {"create_buffer", on_pool_create_buffer},
    {"destroy", on_pool_destroy},
    {"resize", on_pool_resize},
};

const WlMethod WL_BUFFER_METHODS[] = {
    {"destroy", on_buffer_destroy},
};

const WlMethod WL_XDG_WM_BASE_METHODS[] = {
    {"destroy", on_xdg_wm_base_destroy},
    {"create_positioner", empty_handler},
    {"get_xdg_surface", on_xdg_wm_base_get_xdg_surface},
    {"pong", on_xdg_wm_base_pong},
};

const WlMethod WL_XDG_SURFACE_METHODS[] = {
    {"destroy", on_xdg_surface_destroy},
    {"get_toplevel", on_xdg_surface_get_toplevel},
    {"get_popup", empty_handler},
    {"set_window_geometry", empty_handler},
    {"ack_configure", on_xdg_surface_ack_configure},
};

const WlMethod WL_XDG_TOPLEVEL_METHODS[] = {
    {"destroy", on_toplevel_destroy},
    {"set_parent", empty_handler},
    {"set_title", on_toplevel_set_title},
    {"set_app_id", on_toplevel_set_app_id},
    {"show_window_menu", empty_handler},
    {"move", empty_handler},
    {"resize", empty_handler},
    {"set_max_size", empty_handler},
    {"set_min_size", empty_handler},
    {"set_maximized", empty_handler},
    {"unset_maximized", empty_handler},
    {"set_fullscreen", empty_handler},
    {"unset_fullscreen", empty_handler},
    {"set_minimized", empty_handler},
};

const WlInterface IFACES[IFACE_COUNT] = {
    {"wl_display", WL_DISPLAY_METHODS, (int)(sizeof(WL_DISPLAY_METHODS) / sizeof(WL_DISPLAY_METHODS[0]))},
    {"wl_registry", WL_REGISTRY_METHODS, (int)(sizeof(WL_REGISTRY_METHODS) / sizeof(WL_REGISTRY_METHODS[0]))},
    {"wl_compositor", WL_COMPOSITOR_METHODS, (int)(sizeof(WL_COMPOSITOR_METHODS) / sizeof(WL_COMPOSITOR_METHODS[0]))},
    {"wl_region", WL_REGION_METHODS, (int)(sizeof(WL_REGION_METHODS) / sizeof(WL_REGION_METHODS[0]))},
    {"wl_surface", WL_SURFACE_METHODS, (int)(sizeof(WL_SURFACE_METHODS) / sizeof(WL_SURFACE_METHODS[0]))},
    {"wl_shm", WL_SHM_METHODS, (int)(sizeof(WL_SHM_METHODS) / sizeof(WL_SHM_METHODS[0]))},
    {"wl_shm_pool", WL_SHM_POOL_METHODS, (int)(sizeof(WL_SHM_POOL_METHODS) / sizeof(WL_SHM_POOL_METHODS[0]))},
    {"wl_buffer", WL_BUFFER_METHODS, (int)(sizeof(WL_BUFFER_METHODS) / sizeof(WL_BUFFER_METHODS[0]))},
    {"xdg_wm_base", WL_XDG_WM_BASE_METHODS, (int)(sizeof(WL_XDG_WM_BASE_METHODS) / sizeof(WL_XDG_WM_BASE_METHODS[0]))},
    {"xdg_surface", WL_XDG_SURFACE_METHODS, (int)(sizeof(WL_XDG_SURFACE_METHODS) / sizeof(WL_XDG_SURFACE_METHODS[0]))},
    {"xdg_toplevel", WL_XDG_TOPLEVEL_METHODS, (int)(sizeof(WL_XDG_TOPLEVEL_METHODS) / sizeof(WL_XDG_TOPLEVEL_METHODS[0]))},
};

/* ── dispatch ── */

int dispatch_locked(uint32_t obj, uint32_t opcode, const uint32_t *args) {
    if (CLIENT_ERROR != 0) {
        kprintf("HYPERDE: srvf DROPPED obj=%u op=%u (client error)\n",
                obj, opcode, 0, 0);
        return -1;
    }
    int slot = res_slot_by_id(obj);
    if (slot >= MAX_RES) {
        protocol_error(ERR_INVALID_OBJECT, obj);
        return -1;
    }
    const WlInterface &iface = IFACES[RESOURCES[slot].iface];
    if (opcode >= (uint32_t)iface.n_methods) {
        protocol_error(ERR_INVALID_METHOD, opcode);
        return -1;
    }
    iface.methods[opcode].handler(obj, args);
    if (CLIENT_ERROR != 0) return -1;
    return 0;
}

} /* namespace */

/* ── public C ABI ── */

extern "C" int hyperde_wl_dispatch(uint32_t obj, uint32_t opcode, const uint32_t *args) {
    arena_lock();
    int r = dispatch_locked(obj, opcode, args);
    arena_unlock();
    return r;
}

extern "C" int hyperde_wl_dispatch_wire(uint32_t obj, const uint8_t *message, size_t len) {
    if (!message || len < 8) return -1;
    uint32_t header;
    __builtin_memcpy(&header, message, sizeof(header));
    uint32_t opcode = header & 0xffff;
    size_t size = header >> 16;
    if (size < 8 || size > len || (size & 3) != 0) return -1;
    return hyperde_wl_dispatch(obj, opcode,
                               reinterpret_cast<const uint32_t *>(message + 8));
}

extern "C" void hyperde_wl_reset_client(void) {
    arena_lock();
    CLIENT_ERROR = 0;
    arena_unlock();
}

/* Register an in-kernel buffer source for wl_shm.create_pool.  Returns a
 * 1-based handle that stands in for the SCM_RIGHTS fd until the 1.6 socket
 * transport lands. */
extern "C" int hyperde_wl_pool_register(void *data, uint32_t size) {
    if (!data || size == 0) return 0;
    arena_lock();
    int h = 0;
    for (int i = 0; i < MAX_POOL_SOURCES; i++) {
        if (!POOL_SOURCES[i].data) {
            POOL_SOURCES[i].data = (uint8_t *)data;
            POOL_SOURCES[i].size = size;
            h = i + 1;
            break;
        }
    }
    arena_unlock();
    return h;
}

extern "C" int hyperde_wl_surface_count(void) {
    arena_lock();
    int n = 0;
    for (int i = 0; i < MAX_SURFACES; i++)
        if (SURFACES[i].in_use && SURFACES[i].mapped) n++;
    arena_unlock();
    return n;
}

/* ── compositor: blit committed surfaces in stacking order ── */

static void blit_surface(uint32_t *dst, uint32_t stride, uint32_t w, uint32_t h,
                         int clip_top, int clip_bottom, const WlSurface &s) {
    if (s.cur_buf < 0 || s.cur_buf >= MAX_BUFFERS) return;
    const WlBuffer &b = BUFFERS[s.cur_buf];
    if (!buffer_valid(b)) return;
    const WlPool &p = POOLS[b.pool];
    const uint8_t *base = p.data + b.offset;
    uint32_t bpp = b.stride / (b.width ? b.width : 1);

    int x0 = s.cur_x, y0 = s.cur_y;
    for (uint32_t row = 0; row < b.height; row++) {
        int dy = y0 + (int)row;
        if (dy < clip_top || dy >= clip_bottom) continue;
        if (dy < 0 || dy >= (int)h) continue;
        for (uint32_t col = 0; col < b.width; col++) {
            int dx = x0 + (int)col;
            if (dx < 0 || dx >= (int)w) continue;
            uint32_t src;
            __builtin_memcpy(&src, base + (uint64_t)row * b.stride + (uint64_t)col * bpp, 4);
            uint32_t a = (b.format == 0) ? (src >> 24) & 0xFF : 0xFF;
            uint32_t *d = &dst[(uint64_t)dy * stride + (uint32_t)dx];
            if (a == 0) continue;
            if (a == 0xFF) {
                *d = src & 0x00FFFFFFu;
            } else {
                /* Wayland shm buffers are premultiplied: out = src + dst*(1-a). */
                uint32_t dr = (*d >> 16) & 0xFF, dg = (*d >> 8) & 0xFF, db = *d & 0xFF;
                uint32_t sr = (src >> 16) & 0xFF, sg = (src >> 8) & 0xFF, sb = src & 0xFF;
                uint32_t inv = 255 - a;
                uint32_t r = sr + dr * inv / 255;
                uint32_t g = sg + dg * inv / 255;
                uint32_t bl = sb + db * inv / 255;
                if (r > 255) r = 255;
                if (g > 255) g = 255;
                if (bl > 255) bl = 255;
                *d = (r << 16) | (g << 8) | bl;
            }
        }
    }
}

extern "C" void hyperde_wl_compose(uint32_t *dst, uint32_t stride, uint32_t w,
                                   uint32_t h, int clip_top, int clip_bottom) {
    if (!dst || !stride || !w || !h) return;
    if (clip_top < 0) clip_top = 0;
    if (clip_bottom > (int)h) clip_bottom = (int)h;
    if (clip_bottom <= clip_top) return;

    int order[MAX_SURFACES];
    int n = 0;
    arena_lock();
    for (int i = 0; i < MAX_SURFACES; i++) {
        if (SURFACES[i].in_use && SURFACES[i].mapped) order[n++] = i;
    }
    /* insertion sort by z, ascending: oldest at the bottom */
    for (int i = 1; i < n; i++) {
        int v = order[i];
        int j = i - 1;
        while (j >= 0 && SURFACES[order[j]].z > SURFACES[v].z) {
            order[j + 1] = order[j];
            j--;
        }
        order[j + 1] = v;
    }
    for (int i = 0; i < n; i++)
        blit_surface(dst, stride, w, h, clip_top, clip_bottom, SURFACES[order[i]]);
    arena_unlock();
}

/* ── wire-level self-test ── */

namespace {

struct Msg {
    uint8_t b[192];
    uint32_t n;
};

void msg_begin(Msg &m) { m.n = 8; }

void msg_u32(Msg &m, uint32_t v) {
    __builtin_memcpy(m.b + m.n, &v, 4);
    m.n += 4;
}

void msg_str(Msg &m, const char *s) {
    uint32_t len = 0;
    while (s[len]) len++;
    len++; /* include NUL */
    msg_u32(m, len);
    uint32_t padded = (len + 3u) & ~3u;
    for (uint32_t i = 0; i < padded; i++)
        m.b[m.n + i] = (i < len) ? (uint8_t)s[i] : 0;
    m.n += padded;
}

int msg_send(Msg &m, uint32_t obj, uint32_t opcode) {
    uint32_t header = (m.n << 16) | (opcode & 0xffff);
    __builtin_memcpy(m.b, &header, 4);
    return hyperde_wl_dispatch_wire(obj, m.b, m.n);
}

uint32_t demo_pixels[32 * 16];
uint32_t scratch_fb[200 * 120];

int fail_count;
int check_count;

void check(const char *what, int ok) {
    check_count++;
    if (!ok) {
        fail_count++;
        kprintf("HYPERDE: wl selftest FAIL: %s\n", what);
    }
}

int count_nonzero(const uint32_t *p, uint32_t n) {
    int c = 0;
    for (uint32_t i = 0; i < n; i++)
        if (p[i]) c++;
    return c;
}

void fill_pattern(void) {
    for (uint32_t y = 0; y < 16; y++) {
        for (uint32_t x = 0; x < 32; x++) {
            uint32_t block = ((x / 4) + (y / 4)) & 1;
            demo_pixels[y * 32 + x] = block ? 0xFF202020u : 0xFF37C0FFu;
        }
    }
    demo_pixels[0] = 0xFFFF0000u; /* recognisable top-left probe (ARGB, opaque red) */
}

} /* namespace */

extern "C" void hyperde_wl_selftest(void) {
    kprintf("HYPERDE: srvf selftest start\n");

    /* Fresh client arena. */
    arena_lock();
    CLIENT_ERROR = 0;
    Z_COUNTER = 0;
    for (int i = 0; i < MAX_RES; i++) RESOURCES[i].in_use = false;
    for (int i = 0; i < MAX_SURFACES; i++) { SURFACES[i] = WlSurface{}; SURFACES[i].pend_buf = SURFACES[i].cur_buf = -1; }
    for (int i = 0; i < MAX_BUFFERS; i++) BUFFERS[i].in_use = false;
    for (int i = 0; i < MAX_POOLS; i++) POOLS[i].in_use = false;
    for (int i = 0; i < MAX_POOL_SOURCES; i++) POOL_SOURCES[i].data = nullptr;
    arena_unlock();

    fail_count = 0;
    check_count = 0;
    fill_pattern();
    for (uint32_t i = 0; i < 200 * 120; i++) scratch_fb[i] = 0;

    int pool_handle = hyperde_wl_pool_register(demo_pixels, sizeof(demo_pixels));
    check("pool register", pool_handle >= 1);

    /* wl_display object id 1, as wl_client_create makes it. */
    res_alloc(1, IFACE_DISPLAY);

    Msg m;

    msg_begin(m); msg_u32(m, 2);
    check("display.get_registry", msg_send(m, 1, 1) == 0);

    msg_begin(m); msg_u32(m, 1); msg_str(m, "wl_compositor"); msg_u32(m, 4); msg_u32(m, 3);
    check("bind wl_compositor", msg_send(m, 2, 0) == 0);

    msg_begin(m); msg_u32(m, 2); msg_str(m, "wl_shm"); msg_u32(m, 1); msg_u32(m, 4);
    check("bind wl_shm", msg_send(m, 2, 0) == 0);

    msg_begin(m); msg_u32(m, 3); msg_str(m, "xdg_wm_base"); msg_u32(m, 1); msg_u32(m, 5);
    check("bind xdg_wm_base", msg_send(m, 2, 0) == 0);

    msg_begin(m); msg_u32(m, 6);
    check("compositor.create_surface", msg_send(m, 3, 0) == 0);

    msg_begin(m); msg_u32(m, 7); msg_u32(m, (uint32_t)pool_handle); msg_u32(m, sizeof(demo_pixels));
    check("shm.create_pool", msg_send(m, 4, 0) == 0);

    msg_begin(m); msg_u32(m, 8); msg_u32(m, 0); msg_u32(m, 32); msg_u32(m, 16);
    msg_u32(m, 128); msg_u32(m, 0);
    check("shm_pool.create_buffer", msg_send(m, 7, 0) == 0);

    msg_begin(m); msg_u32(m, 9); msg_u32(m, 6);
    check("xdg_wm_base.get_xdg_surface", msg_send(m, 5, 2) == 0);

    msg_begin(m); msg_u32(m, 10);
    check("xdg_surface.get_toplevel", msg_send(m, 9, 1) == 0);

    msg_begin(m); msg_str(m, "Wayland Preview");
    check("xdg_toplevel.set_title", msg_send(m, 10, 2) == 0);

    msg_begin(m); msg_u32(m, 8); msg_u32(m, 40); msg_u32(m, 60);
    check("surface.attach", msg_send(m, 6, 1) == 0);

    msg_begin(m); msg_u32(m, 0); msg_u32(m, 0); msg_u32(m, 32); msg_u32(m, 16);
    check("surface.damage", msg_send(m, 6, 2) == 0);

    msg_begin(m);
    check("surface.commit", msg_send(m, 6, 6) == 0);

    msg_begin(m); msg_u32(m, 1);
    check("xdg_surface.ack_configure", msg_send(m, 9, 4) == 0);

    WlSurface *s = surf_of_state(RESOURCES[res_slot_iface(6, IFACE_SURFACE)].state);
    check("surface mapped", s && s->mapped && s->cur_buf >= 0);

    /* Compositor must place the surface at (40,60) and leave the rest alone. */
    hyperde_wl_compose(scratch_fb, 200, 200, 120, 0, 120);
    check("pixel at attach origin",
          (scratch_fb[60 * 200 + 40] & 0x00FFFFFFu) == (demo_pixels[0] & 0x00FFFFFFu));
    check("background untouched", scratch_fb[0] == 0);
    check("opaque coverage", count_nonzero(scratch_fb, 200 * 120) == 32 * 16);

    /* Clip must cut a surface hanging off the bottom-right corner. */
    msg_begin(m); msg_u32(m, 8); msg_u32(m, 190); msg_u32(m, 110);
    check("surface.attach clipped", msg_send(m, 6, 1) == 0);
    msg_begin(m);
    check("surface.commit clipped", msg_send(m, 6, 6) == 0);
    for (uint32_t i = 0; i < 200 * 120; i++) scratch_fb[i] = 0;
    hyperde_wl_compose(scratch_fb, 200, 200, 120, 0, 120);
    check("clipped coverage", count_nonzero(scratch_fb, 200 * 120) == 10 * 10);

    /* Stacking: a second commit must raise the surface (z order updated). */
    WlSurface *sc = surf_of_state(RESOURCES[res_slot_iface(6, IFACE_SURFACE)].state);
    check("commit raises surface", sc && sc->z >= 2);

    /* Destroy everything; the compositor must render nothing. */
    msg_begin(m); check("surface.destroy", msg_send(m, 6, 0) == 0);
    msg_begin(m); check("buffer.destroy", msg_send(m, 8, 0) == 0);
    msg_begin(m); check("toplevel.destroy", msg_send(m, 10, 0) == 0);
    msg_begin(m); check("xdg_surface.destroy", msg_send(m, 9, 0) == 0);
    msg_begin(m); check("shm_pool.destroy", msg_send(m, 7, 1) == 0);
    check("surface count zero", hyperde_wl_surface_count() == 0);
    for (uint32_t i = 0; i < 200 * 120; i++) scratch_fb[i] = 0;
    hyperde_wl_compose(scratch_fb, 200, 200, 120, 0, 120);
    check("compose after destroy", count_nonzero(scratch_fb, 200 * 120) == 0);

    /* Invalid opcode must trip wl_display.error and drop the connection. */
    msg_begin(m);
    check("invalid method rejected", msg_send(m, 3, 99) < 0);
    msg_begin(m); msg_u32(m, 11);
    check("post-error traffic dropped", msg_send(m, 3, 0) < 0);

    hyperde_wl_reset_client();
    kprintf("HYPERDE: srvf selftest done checks=%d failed=%d\n",
            check_count, fail_count);
}
