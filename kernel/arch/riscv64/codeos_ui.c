/* CodeOS RISC-V shell/desktop.
 *
 * Framebuffer console UI styled after the x86_64 fb-desktop fallback:
 * top bar + console viewport + dock. Serial is mirrored for headless boots.
 */
#include "codeos_ui.h"
#include "display.h"
#include "fb.h"
#include "input.h"
#include "pci.h"
#include "rtc.h"
#include "serial.h"
#include "../kernel/kprintf.h"
#include "../kernel/shell_contract.h"
#include "../kernel/string.h"
#include "../kernel/types.h"
#include "../kernel/version.h"

#define BAR_H    32
#define DOCK_H   72
#define LOG_COLS 128
#define LOG_ROWS 48
#define CMD_MAX  96

static const char *g_views[] = { "Terminal", "System", "Devices", "About" };
#define VIEW_COUNT ((int)(sizeof(g_views) / sizeof(g_views[0])))

static char g_log[LOG_ROWS][LOG_COLS];
static int  g_rows;
static int  g_scroll; /* first visible row */
static int  g_sel;
static int  g_dirty = 1;
static char g_cmd[CMD_MAX];
static int  g_cmdlen;
static int  g_px = -1, g_py = -1;

static uint32_t screen_w(void) { return fb_getwidth(); }
static uint32_t screen_h(void) { return fb_getheight(); }
static int console_top(void) { return BAR_H; }
static int console_bottom(void) { return (int)screen_h() - DOCK_H; }
static int console_rows(void) {
    int h = console_bottom() - console_top() - 48; /* room for prompt/header */
    int r = h / 16;
    return r < 4 ? 4 : r;
}

static void ui_log(const char *s) {
    if (!s) return;
    kprintf("%s\n", s);

    if (g_rows >= LOG_ROWS) {
        for (int i = 1; i < LOG_ROWS; i++)
            for (int c = 0; c < LOG_COLS; c++)
                g_log[i - 1][c] = g_log[i][c];
        g_rows = LOG_ROWS - 1;
    }
    strncpy_safe(g_log[g_rows++], s, LOG_COLS);
    /* auto-scroll to bottom */
    int vis = console_rows();
    g_scroll = (g_rows > vis) ? (g_rows - vis) : 0;
    g_dirty = 1;
}

/* ── commands ─────────────────────────────────────────────────────────── */

static void cmd_help(void) {
    ui_log("CodeOS shell commands (RISC-V port):");
    ui_log("  help              show this help");
    ui_log("  ver / version     show CodeOS identity");
    ui_log("  uname             show system name/arch");
    ui_log("  whoami            show current user");
    ui_log("  hostname          show hostname");
    ui_log("  date / uptime     show uptime");
    ui_log("  info / arch       target capabilities");
    ui_log("  pci / devices     list PCI devices");
    ui_log("  clear             clear console");
    ui_log("  echo <text>       print text");
    ui_log("  about             about this port");
    ui_log("  ls/pwd/cd/mkdir   filesystem (unavailable on staged RISC-V port)");
}

static void cmd_ver(void) { ui_log(CODEOS_IDENTITY); }
static void cmd_uname(void) { ui_log("CodeOS " CODEOS_ARCH " riscv64"); }
static void cmd_whoami(void) { ui_log("root"); }
static void cmd_hostname(void) { ui_log("codeos-riscv64"); }

static void cmd_date(void) {
    char b[LOG_COLS];
    snprintf(b, sizeof(b), "uptime: %u s", (unsigned)rtc_read_wallclock());
    ui_log(b);
}

static void cmd_info(void) {
    ui_log("target: riscv64 (QEMU virt)");
    ui_log("HAL: NS16550 UART, rdtime/Goldfish RTC, fw_cfg, ramfb, PCIe ECAM, virtio-input");
    ui_log("status: staged RISC-V port (serial+display+input+shell)");
    ui_log("missing for full parity: PLIC/SBI IRQs, virtio-blk/net, ext2 FS, userspace/desktop stack");
}

static void cmd_arch(void) { ui_log("arch: " CODEOS_ARCH); }

static void cmd_pci(void) {
    char b[LOG_COLS];
    int n = pci_device_count();
    snprintf(b, sizeof(b), "pci: %d device(s) found (details on COM1)", n);
    ui_log(b);
    pci_print_devices();
}

static void cmd_about(void) {
    ui_log(CODEOS_IDENTITY);
    ui_log("CodeOS RISC-V port running on QEMU virt.");
    ui_log("Display: ramfb via fw_cfg. Input: virtio keyboard/tablet + UART.");
    ui_log("This UI mirrors the x86_64 console style where the staged port allows.");
}

/* Commands present on full x86_64 but not linked in staged riscv64 port. */
static const char *g_staged_only[] = {
    "ls", "cat", "cd", "pwd", "mkdir", "rmdir", "rm", "cp", "mv", "ed", "nano",
    "touch", "mem", "cpu", "free", "ps", "kill", "reboot", "shutdown", "poweroff",
    "fetch", "ow", "ping", "desktop", "su", "login", "timer", "sysinfo", "stats",
    "mount", "umount", "net", "ifconfig", 0
};

static int is_staged_only(const char *line) {
    for (int i = 0; g_staged_only[i]; i++)
        if (!strcmp(line, g_staged_only[i])) return 1;
    return 0;
}

static void run_command(void) {
    char line[CMD_MAX];
    strncpy_safe(line, g_cmd, sizeof(line));
    g_cmd[0] = 0;
    g_cmdlen = 0;
    g_dirty = 1;

    /* trim trailing spaces */
    int l = (int)strlen(line);
    while (l > 0 && line[l - 1] == ' ') line[--l] = 0;
    if (!line[0]) return;

    char prompt[LOG_COLS];
    snprintf(prompt, sizeof(prompt), "root@codeos# %s", line);
    ui_log(prompt);

    if (!strcmp(line, CODEOS_CMD_HELP))         cmd_help();
    else if (!strcmp(line, CODEOS_CMD_VER) ||
             !strcmp(line, CODEOS_CMD_VERSION)) cmd_ver();
    else if (!strcmp(line, "uname"))            cmd_uname();
    else if (!strcmp(line, "whoami"))           cmd_whoami();
    else if (!strcmp(line, "hostname"))         cmd_hostname();
    else if (!strcmp(line, CODEOS_CMD_DATE) ||
             !strcmp(line, CODEOS_CMD_UPTIME))  cmd_date();
    else if (!strcmp(line, CODEOS_CMD_INFO))    cmd_info();
    else if (!strcmp(line, CODEOS_CMD_ARCH))    cmd_arch();
    else if (!strcmp(line, CODEOS_CMD_PCI) ||
             !strcmp(line, "devices"))          cmd_pci();
    else if (!strcmp(line, CODEOS_CMD_ABOUT))   cmd_about();
    else if (!strcmp(line, CODEOS_CMD_CLEAR)) { g_rows = 0; g_scroll = 0; g_dirty = 1; }
    else if (!strncmp(line, CODEOS_CMD_ECHO " ", sizeof(CODEOS_CMD_ECHO " ") - 1))
        ui_log(line + sizeof(CODEOS_CMD_ECHO " ") - 1);
    else if (!strcmp(line, CODEOS_CMD_ECHO))    ui_log("");
    else if (is_staged_only(line))              ui_log(CODEOS_STAGED_UNAVAILABLE);
    else ui_log("unknown command - type 'help'");
}

/* ── rendering ────────────────────────────────────────────────────────── */

static void draw_bar(void) {
    uint32_t w = screen_w();
    const uint32_t bar_bg = 0x1C1C20;
    const uint32_t bar_edge = 0x3A3A40;
    const uint32_t text_fg = 0xF5F5F7;
    const uint32_t muted = 0x9A9AA3;
    fb_fillrect(0, 0, w, BAR_H, bar_bg);
    fb_fillrect(0, BAR_H - 1, w, 1, bar_edge);
    fb_drawstr_px(12, 9, "CodeOS Desktop [" CODEOS_ARCH "]", text_fg, bar_bg);
    char up[40];
    snprintf(up, sizeof(up), "uptime %us", (unsigned)rtc_read_wallclock());
    int ux = (int)w - fb_text_width(up) - 12;
    if (ux < 280) ux = 280;
    fb_drawstr_px((uint32_t)ux, 9, up, muted, bar_bg);
}

static void draw_dock(void) {
    uint32_t w = screen_w();
    uint32_t h = screen_h();
    int dy = (int)h - DOCK_H;
    const uint32_t dock_bg = 0x222226;
    const uint32_t dock_edge = 0x34343A;
    const uint32_t tray_bg = 0x2E2E33;
    const uint32_t tray_edge = 0x4A4A52;
    const uint32_t text_fg = 0xF5F5F7;
    const uint32_t muted = 0x9A9AA3;
    const uint32_t blue = 0x0A84FF;

    fb_fillrect(0, (uint32_t)dy, w, DOCK_H, dock_bg);
    fb_fillrect(0, (uint32_t)dy, w, 1, dock_edge);

    int tray_w = 360, tray_h = 48, tray_x = ((int)w - tray_w) / 2, tray_y = dy + 12;
    fb_fillrect((uint32_t)tray_x, (uint32_t)tray_y, (uint32_t)tray_w, (uint32_t)tray_h, tray_bg);
    fb_drawrect((uint32_t)tray_x, (uint32_t)tray_y, (uint32_t)tray_w, (uint32_t)tray_h, tray_edge);

    /* Terminal tile */
    int tx = tray_x + 10, ty = tray_y + 8;
    fb_fillrect((uint32_t)tx, (uint32_t)ty, 32, 32, blue);
    fb_drawstr_px((uint32_t)(tx + 11), (uint32_t)(ty + 8), ">", text_fg, blue);
    fb_drawstr_px((uint32_t)(tx + 42), (uint32_t)(tray_y + 10), "Terminal", text_fg, tray_bg);
    fb_drawstr_px((uint32_t)(tx + 42), (uint32_t)(tray_y + 28), g_views[g_sel], muted, tray_bg);

    /* status */
    const char *status = "RISC-V staged port";
    fb_drawstr_px((uint32_t)(tray_x + tray_w - fb_text_width(status) - 12), (uint32_t)(tray_y + 18), status, muted, tray_bg);
}

static void render(void) {
    uint32_t w = screen_w();
    uint32_t h = screen_h();
    if (!w || !h) return;

    /* desktop background */
    for (uint32_t y = BAR_H; y < h - (uint32_t)DOCK_H; y++) {
        uint32_t t = ((y - BAR_H) * 120) / ((h - BAR_H - DOCK_H) ? (h - BAR_H - DOCK_H) : 1);
        uint8_t r = (uint8_t)(0x1a + (0x08 * (int)t) / 120);
        uint8_t g = (uint8_t)(0x20 + (0x10 * (int)t) / 120);
        uint8_t b = (uint8_t)(0x2a + (0x18 * (int)t) / 120);
        fb_fillrect(0, y, w, 1, FB_RGB(r,g,b));
    }
    draw_bar();
    draw_dock();

    int x0 = 24;
    int y0 = console_top() + 16;
    fb_drawstr_px((uint32_t)x0, (uint32_t)y0, "CodeOS console - type 'help' and press Enter", 0x93C5FD, 0x000000);

    int max_rows = console_rows();
    int start = g_scroll;
    if (start < 0) start = 0;
    if (start > g_rows) start = g_rows;
    int shown = 0;
    for (int i = start; i < g_rows && shown < max_rows; i++, shown++) {
        int y = y0 + 24 + shown * 16;
        if (y + 16 >= console_bottom() - 28) break;
        fb_drawstr_px((uint32_t)x0, (uint32_t)y, g_log[i], 0xD8DEE9, 0x000000);
    }

    /* prompt */
    int py = console_bottom() - 24;
    fb_fillrect(16, (uint32_t)py - 4, w - 32, 24, 0x111827);
    char p[CMD_MAX + 32];
    snprintf(p, sizeof(p), "root@codeos# %s_", g_cmd);
    fb_drawstr_px(20, (uint32_t)py, p, 0xE5E7EB, 0x111827);

    if (g_px >= 0 && g_py >= 0) display_draw_pointer(g_px, g_py);
}

/* ── input ────────────────────────────────────────────────────────────── */

static void on_key(int key) {
    if (key == IN_KEY_UP) {
        if (g_scroll > 0) { g_scroll--; g_dirty = 1; }
        return;
    }
    if (key == IN_KEY_DOWN) {
        int vis = console_rows();
        if (g_scroll < g_rows - vis) { g_scroll++; g_dirty = 1; }
        return;
    }
    if (key == IN_KEY_ENTER) { run_command(); return; }
    if (key == '\b' || key == 0x7f) {
        if (g_cmdlen > 0) g_cmd[--g_cmdlen] = 0;
        g_dirty = 1;
        return;
    }
    if (key >= 32 && key < 127 && g_cmdlen < CMD_MAX - 1) {
        g_cmd[g_cmdlen++] = (char)key;
        g_cmd[g_cmdlen] = 0;
        g_dirty = 1;
    }
}

static void on_event(const input_event_t *e) {
    if (e->type == IN_KEY) { on_key(e->key); return; }
    if (e->type == IN_TOUCH_DOWN || e->type == IN_TOUCH_MOVE || e->type == IN_TOUCH_UP) {
        g_px = e->x; g_py = e->y; g_dirty = 1;
    }
}

/* ── entry ────────────────────────────────────────────────────────────── */

void codeos_ui_run(void) {
    g_sel = 0;
    ui_log(CODEOS_IDENTITY);
    ui_log("RISC-V console ready. Type 'help' for commands.");
    ui_log("");

    if (fb_getwidth() && fb_getheight()) {
        render();
        g_dirty = 0;
    }

    for (;;) {
        input_event_t e;
        int got = 0;
        while (input_poll(&e)) { got = 1; on_event(&e); }

        /* serial fallback for headless/console input */
        int c = serial_getc_nonblock();
        if (c >= 0) {
            got = 1;
            if (c == '\r' || c == '\n') on_key(IN_KEY_ENTER);
            else if (c == 0x7f || c == '\b') on_key('\b');
            else if (c >= 32 && c < 127) on_key(c);
        }

        if (got && g_dirty) {
            if (fb_getwidth() && fb_getheight()) render();
            g_dirty = 0;
        }

        /* keep status bar clock fresh occasionally */
        static uint32_t last_up;
        uint32_t up = rtc_read_wallclock();
        if (up != last_up && fb_getwidth() && fb_getheight()) {
            last_up = up;
            draw_bar();
            fb_fillrect((uint32_t)(screen_w()/2 - 120), (uint32_t)(console_bottom() - 24 - 4), 240, 24, 0x111827);
            /* redraw prompt area only */
            char p[CMD_MAX + 32];
            snprintf(p, sizeof(p), "root@codeos# %s_", g_cmd);
            fb_fillrect(16, (uint32_t)(console_bottom() - 24 - 4), screen_w() - 32, 24, 0x111827);
            fb_drawstr_px(20, (uint32_t)(console_bottom() - 24), p, 0xE5E7EB, 0x111827);
        }

        for (volatile int i = 0; i < 20000; i++) { }
    }
}
