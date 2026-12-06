/* Raspberry Pi board detection and framebuffer setup.
 *
 * The same ARM64 image boots QEMU `virt` and real Raspberry Pi hardware.
 * Everything board-specific comes from the DTB handed to us in x0:
 *   - root compatible strings identify the board,
 *   - `arm,pl011` / `brcm,bcm2835-aux-uart` locate the console,
 *   - `brcm,bcm2835-mbox` locates the VideoCore property channel.
 *
 * No GPIO, clock or power management is attempted: the GPU firmware has
 * already routed the console and set the core clock before kernel8.img runs. */

#include "rpi.h"
#include "fdt.h"
#include "mailbox.h"
#include "kprintf.h"
#include "../kernel/string.h"

#define RPI_FB_WIDTH    1024
#define RPI_FB_HEIGHT   600
#define RPI_FB_DEPTH    32

/* Root compatible strings, most specific first. */
typedef struct {
    const char *compat;
    const char *name;
    const char *soc;
    uint64_t peripherals;   /* CPU physical peripheral base (fallback) */
    uint32_t uart_clock;    /* PL011 UARTCLK; aux UART overrides this */
} rpi_model_t;

static const rpi_model_t rpi_models[] = {
    { "raspberrypi,model-zero-2-w", "Raspberry Pi Zero 2 W", "BCM2837", 0x3f000000ULL, 3000000 },
    { "raspberrypi,zero-2-w",       "Raspberry Pi Zero 2 W", "BCM2837", 0x3f000000ULL, 3000000 },
    { "raspberrypi,3-model-b",      "Raspberry Pi 3 Model B", "BCM2837", 0x3f000000ULL, 3000000 },
    { "raspberrypi,3-model-b-plus", "Raspberry Pi 3 Model B+", "BCM2837", 0x3f000000ULL, 3000000 },
    { "raspberrypi,3-model-a-plus", "Raspberry Pi 3 Model A+", "BCM2837", 0x3f000000ULL, 3000000 },
    { "raspberrypi,2-model-b",      "Raspberry Pi 2 Model B", "BCM2836", 0x3f000000ULL, 3000000 },
    { "raspberrypi,2-model-b-rev2", "Raspberry Pi 2 Model B", "BCM2837", 0x3f000000ULL, 3000000 },
    { "raspberrypi,4-model-b",      "Raspberry Pi 4 Model B", "BCM2711", 0xfe000000ULL, 3000000 },
    { "raspberrypi,400",            "Raspberry Pi 400", "BCM2711", 0xfe000000ULL, 3000000 },
    /* Pi 5 boots on the ncvm fork's minimal raspi5 machine (RAM + PL011 +
     * mailbox); the real-hardware path has not been exercised here. */
    { "raspberrypi,5-model-b",      "Raspberry Pi 5", "BCM2712", 0x107c000000ULL, 9216000 },
    { "brcm,bcm2837",               "Raspberry Pi (BCM2837)", "BCM2837", 0x3f000000ULL, 3000000 },
    { "brcm,bcm2836",               "Raspberry Pi (BCM2836)", "BCM2836", 0x3f000000ULL, 3000000 },
    { "brcm,bcm2711",               "Raspberry Pi (BCM2711)", "BCM2711", 0xfe000000ULL, 3000000 },
    { "brcm,bcm2712",               "Raspberry Pi (BCM2712)", "BCM2712", 0x107c000000ULL, 9216000 },
};

/* QEMU's raspi boot stub enables strict alignment checking and clang merges
 * the two pointer stores (name/soc) into a 16-byte store at board+8.  Keep the
 * record 16-byte aligned so that store is legal even before SCTLR.A is dealt
 * with, and so the same code is safe on firmware that leaves A set. */
static rpi_board_t board __attribute__((aligned(16)));

const rpi_board_t *rpi_board(void) { return &board; }
int rpi_available(void) { return board.detected; }

void rpi_detect(void *dtb) {
    memset(&board, 0, sizeof(board));
    fdt_init(dtb);
    if (!fdt_valid()) return;

    const rpi_model_t *model = NULL;
    for (uint32_t i = 0; i < sizeof(rpi_models) / sizeof(rpi_models[0]); i++) {
        if (fdt_root_has_compatible(rpi_models[i].compat)) {
            model = &rpi_models[i];
            break;
        }
    }
    if (!model) return;

    board.detected = 1;
    board.name = model->name;
    board.soc = model->soc;

    fdt_device_t pl011, aux, mbox;
    int have_pl011 = fdt_find_compatible("arm,pl011", &pl011);
    int have_aux = fdt_find_compatible("brcm,bcm2835-aux-uart", &aux);
    int have_mbox = fdt_find_compatible("brcm,bcm2835-mbox", &mbox);

    uint64_t pbase = model->peripherals;
    board.uart_base = have_pl011 ? pl011.addr : pbase + 0x201000ULL;
    board.uart_backend = SERIAL_PL011;
    board.uart_clock = model->uart_clock;
    board.mailbox_base = have_mbox ? mbox.addr : pbase + 0x00b880ULL;

    char stdout_path[64];
    if (fdt_get_stdout_path(stdout_path, sizeof(stdout_path))) {
        if (have_aux && strcmp(stdout_path, "serial1") == 0) {
            board.uart_base = aux.addr;
            board.uart_backend = SERIAL_AUX_UART;
            board.uart_clock = 250000000; /* VPU core clock with enable_uart=1 */
        }
    } else if (!have_pl011 && have_aux) {
        board.uart_base = aux.addr;
        board.uart_backend = SERIAL_AUX_UART;
        board.uart_clock = 250000000;
    }

    mailbox_set_base(board.mailbox_base);
}

void rpi_log(void) {
    if (!board.detected) return;
    kprintf("rpi: %s (%s) detected from device tree\n", board.name, board.soc);
    kprintf("rpi: console via %s @ 0x%lx (clock %u Hz)\n",
            board.uart_backend == SERIAL_AUX_UART ? "mini UART" : "PL011",
            board.uart_base, board.uart_clock);
    kprintf("rpi: VideoCore mailbox @ 0x%lx\n", board.mailbox_base);
}

/* Mailbox property tags used below. */
#define MBOX_TAG_TEST_PHYS_WH   0x00048003U
#define MBOX_TAG_SET_PHYS_WH    0x00048004U
#define MBOX_TAG_SET_VIRT_WH    0x00048009U
#define MBOX_TAG_SET_DEPTH      0x00048005U
#define MBOX_TAG_GET_PITCH      0x00040008U
#define MBOX_TAG_ALLOCATE_FB    0x00040001U
#define MBOX_TAG_END            0U

static uint32_t fb_msg[64] __attribute__((aligned(16)));

static uint32_t *put_tag(uint32_t *p, uint32_t id, uint32_t value_len,
                         uint32_t req_len) {
    *p++ = id;
    *p++ = value_len;
    *p++ = 0;                 /* request code */
    for (uint32_t i = 0; i < req_len; i++) *p++ = 0;
    return p;
}

int rpi_framebuffer_init(uint64_t *addr, uint32_t *width,
                         uint32_t *height, uint32_t *pitch) {
    if (!board.detected || !mailbox_base()) return 0;

    uint32_t *p = fb_msg + 2;
    p = put_tag(p, MBOX_TAG_TEST_PHYS_WH, 8, 2);
    p[-2] = RPI_FB_WIDTH;
    p[-1] = RPI_FB_HEIGHT;
    p = put_tag(p, MBOX_TAG_SET_PHYS_WH, 8, 2);
    p[-2] = RPI_FB_WIDTH;
    p[-1] = RPI_FB_HEIGHT;
    p = put_tag(p, MBOX_TAG_SET_VIRT_WH, 8, 2);
    p[-2] = RPI_FB_WIDTH;
    p[-1] = RPI_FB_HEIGHT;
    p = put_tag(p, MBOX_TAG_SET_DEPTH, 4, 1);
    p[-1] = RPI_FB_DEPTH;
    p = put_tag(p, MBOX_TAG_GET_PITCH, 4, 0);
    p = put_tag(p, MBOX_TAG_ALLOCATE_FB, 8, 0);
    *p++ = MBOX_TAG_END;
    fb_msg[0] = (uint32_t)((uintptr_t)p - (uintptr_t)fb_msg);
    fb_msg[1] = 0;

    if (!mailbox_call(8, fb_msg) || (fb_msg[1] & 0x80000000U) == 0)
        return 0;

    uint32_t *tag = fb_msg + 2;
    uint32_t found_pitch = 0;
    uint32_t found_addr = 0;
    uint32_t found_size = 0;
    while (*tag != MBOX_TAG_END && tag + 3 <= fb_msg + 64) {
        uint32_t id = tag[0];
        uint32_t len = tag[1];
        uint32_t code = tag[2];
        uint32_t *value = tag + 3;
        if ((code & 0x80000000U) && len >= 4) {
            if (id == MBOX_TAG_GET_PITCH) found_pitch = value[0];
            if (id == MBOX_TAG_ALLOCATE_FB && len >= 8) {
                found_addr = value[0];
                found_size = value[1];
            }
        }
        tag += 3 + ((len + 3) / 4);
    }

    if (!found_addr || !found_pitch || !found_size) return 0;
    *addr = found_addr;
    *width = RPI_FB_WIDTH;
    *height = RPI_FB_HEIGHT;
    *pitch = found_pitch;
    return 1;
}
