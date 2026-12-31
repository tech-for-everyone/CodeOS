/* Display driver for QEMU virt RISC-V.
 * Uses ramfb via fw_cfg (same as ARM64/x86_64 virt display path). */
#include "display.h"
#include "fw_cfg.h"
#include "fb.h"
#include "rtc.h"
#include "../kernel/string.h"
#include "../kernel/kprintf.h"
#include "../kernel/version.h"

#define RAMFB_W 1024
#define RAMFB_H 768
#define RAMFB_PITCH (RAMFB_W * 4)
/* Place framebuffer well above kernel (linked at 0x80200000) to avoid overlap. */
#define RAMFB_PHYS 0x84000000ULL

#define SCREEN_W (fb_getwidth())
#define SCREEN_H (fb_getheight())
#define PITCH (fb_getpitch())

#define DRM_FORMAT_XRGB8888 0x34325258UL

typedef struct {
    uint64_t addr;
    uint32_t fourcc;
    uint32_t flags;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
} __attribute__((packed)) RamFBCfg;

static uint16_t ramfb_sel;
static inline uint32_t bswap32(uint32_t v){ return __builtin_bswap32(v); }
static inline uint64_t bswap64(uint64_t v){ return __builtin_bswap64(v); }

static void row_fill(uint32_t y, uint32_t color) {
    volatile uint32_t *p = (volatile uint32_t *)(uintptr_t)(fb_getaddr() + (uint64_t)y * PITCH);
    for (uint32_t x = 0; x < SCREEN_W; x++) p[x] = color;
}

int display_init(void) {
    uint32_t size = 0;
    if (!fw_cfg_available()) {
        kprintf("display: fw_cfg not available; cannot configure ramfb\n");
        return 0;
    }
    if (!fw_cfg_find_file("etc/ramfb", &ramfb_sel, &size)) {
        kprintf("display: etc/ramfb not found; add '-device ramfb' to QEMU\n");
        return 0;
    }
    kprintf("display: etc/ramfb @ sel %u (size %u)\n", ramfb_sel, size);

    static RamFBCfg cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.addr   = bswap64(RAMFB_PHYS);
    cfg.fourcc = bswap32(DRM_FORMAT_XRGB8888);
    cfg.width  = bswap32(RAMFB_W);
    cfg.height = bswap32(RAMFB_H);
    cfg.stride = bswap32(RAMFB_PITCH);

    if (!fw_cfg_dma_write(ramfb_sel, &cfg, sizeof(cfg))) {
        kprintf("display: failed to configure ramfb\n");
        return 0;
    }
    /* Make sure the framebuffer memory is zeroed before first scanout. */
    volatile uint32_t *px = (volatile uint32_t *)(uintptr_t)RAMFB_PHYS;
    for (uint32_t i = 0; i < (uint32_t)RAMFB_W * (uint32_t)RAMFB_H; i++)
        px[i] = 0xFF1E1E2E;

    if (!fb_init(RAMFB_PHYS, RAMFB_W, RAMFB_H, RAMFB_PITCH, 32, DRM_FORMAT_XRGB8888)) {
        kprintf("display: fb_init failed\n");
        return 0;
    }
    kprintf("display: framebuffer %ux%u @ 0x%lx\n", RAMFB_W, RAMFB_H, (uint64_t)RAMFB_PHYS);
    return 1;
}

static void circle_outline(int cx, int cy, int r, uint32_t color) {
    int x=r, y=0, err=1-r;
    while (x >= y) {
        fb_putpixel((uint32_t)(cx+x),(uint32_t)(cy+y),color); fb_putpixel((uint32_t)(cx-x),(uint32_t)(cy+y),color);
        fb_putpixel((uint32_t)(cx+x),(uint32_t)(cy-y),color); fb_putpixel((uint32_t)(cx-x),(uint32_t)(cy-y),color);
        fb_putpixel((uint32_t)(cx+y),(uint32_t)(cy+x),color); fb_putpixel((uint32_t)(cx-y),(uint32_t)(cy+x),color);
        fb_putpixel((uint32_t)(cx+y),(uint32_t)(cy-x),color); fb_putpixel((uint32_t)(cx-y),(uint32_t)(cy-x),color);
        y++; if (err < 0) err += 2*y+1; else { x--; err += 2*(y-x)+1; }
    }
}

static void rounded_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color) {
    uint32_t r = 14;
    fb_fillrect(x+r,y,w-2*r,h,color);
    fb_fillrect(x,y+r,w,h-2*r,color);
    fb_fillrect(x+r/2,y+r/2,r,r,color);
    fb_fillrect(x+w-r-r/2,y+r/2,r,r,color);
    fb_fillrect(x+r/2,y+h-r-r/2,r,r,color);
    fb_fillrect(x+w-r-r/2,y+h-r-r/2,r,r,color);
}

void display_draw_icon(int type, uint32_t cx, uint32_t cy, uint32_t r, uint32_t color) {
    switch (type) {
    case ICON_TERM:
        fb_fillrect(cx-r*3/5, cy-r/2, r/5, r, color);
        fb_fillrect(cx-r/2, cy+r/3, r, r/5, color);
        break;
    case ICON_FOLDER:
        fb_fillrect(cx-r*3/4, cy-r/4, r*3/4, r/3, color);
        fb_fillrect(cx-r*3/4, cy-r/4 + r/3, r*3/2, r*3/4, color);
        break;
    case ICON_GLOBE:
        circle_outline((int)cx,(int)cy,(int)(r*2/3),color);
        fb_drawline((int)cx,(int)(cy-r*2/3),(int)cx,(int)(cy+r*2/3),color);
        fb_drawline((int)(cx-r*2/3),(int)cy,(int)(cx+r*2/3),(int)cy,color);
        break;
    case ICON_INFO:
        circle_outline((int)cx,(int)cy,(int)(r*2/3),color);
        fb_fillrect(cx-2, cy-r/4, 5, 3, color);
        fb_fillrect(cx-2, cy, 5, r/3, color);
        break;
    case ICON_GEAR:
        circle_outline((int)cx,(int)cy,(int)(r/2),color);
        fb_fillrect(cx-r/6, cy-r, r/3, r/3, color);
        fb_fillrect(cx-r/6, cy+r*2/3, r/3, r/3, color);
        fb_fillrect(cx-r, cy-r/6, r/3, r/3, color);
        fb_fillrect(cx+r*2/3, cy-r/6, r/3, r/3, color);
        break;
    default:
        circle_outline((int)cx,(int)cy,(int)(r/2),color);
        break;
    }
}

static void draw_status_bar(uint32_t clock, const char *title) {
    (void)clock;
    fb_fillrect(0, 0, SCREEN_W, 36, 0x0f1522);
    fb_fillrect(0, 36, SCREEN_W, 2, 0x2a3a5c);
    fb_drawstr_px(16, 10, title, 0xdfe6f2, 0x0f1522);
}

void display_wallpaper(void) {
    for (uint32_t y = 0; y < SCREEN_H; y++) {
        uint32_t t = (y * 200) / (SCREEN_H ? SCREEN_H : 1);
        int r = 0x33 + ((0x0b - 0x33) * (int)t) / 200;
        int g = 0x47 + ((0x1d - 0x47) * (int)t) / 200;
        int b = 0x66 + ((0x33 - 0x66) * (int)t) / 200;
        row_fill(y, FB_RGB((uint8_t)r, (uint8_t)g, (uint8_t)b));
    }
    draw_status_bar(rtc_read_wallclock(), CODEOS_IDENTITY);
}

void display_draw_pointer(int x, int y) {
    if (x < 0) x = 0; if (y < 0) y = 0;
    for (int i = 0; i < 12; i++) {
        fb_putpixel((uint32_t)x, (uint32_t)(y+i), 0xffffff);
        fb_putpixel((uint32_t)(x+1), (uint32_t)(y+i), 0xffffff);
        if (i < 10) fb_putpixel((uint32_t)(x+2+i/2), (uint32_t)(y+i), 0xffffff);
    }
}

void display_home_screen(void) {
    display_wallpaper();
    const char *labels[] = {"Terminal", "Files", "Web", "Info"};
    int icons[] = {ICON_TERM, ICON_FOLDER, ICON_GLOBE, ICON_INFO};
    uint32_t cols = 2, rows = 2;
    uint32_t cellW = 140, cellH = 120;
    uint32_t startX = SCREEN_W / 2 - (cols*cellW)/2;
    uint32_t startY = 100;
    for (uint32_t r=0;r<rows;r++) for (uint32_t c=0;c<cols;c++) {
        uint32_t idx = r*cols+c;
        uint32_t x = startX + c*cellW;
        uint32_t y = startY + r*cellH;
        rounded_rect(x+20,y,72,72,0x22314d);
        display_draw_icon(icons[idx], x+56, y+36, 18, 0xe8eefc);
        fb_drawstr_px(x+16, y+84, labels[idx], 0xdfe6f2, 0x000000);
    }
    fb_drawstr_px(20, (int)SCREEN_H - 28, "RISC-V virt port - serial shell active", 0x9fb3d9, 0x000000);
}
