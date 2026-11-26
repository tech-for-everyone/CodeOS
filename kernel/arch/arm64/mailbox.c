/* BCM283x/BCM271x VideoCore mailbox property interface.
 *
 * Used only for the framebuffer: the ARM core writes a request into shared
 * memory, rings channel 8, and the GPU fills in the response.  Register base
 * comes from the device tree (`brcm,bcm2835-mbox`) so the same code works on
 * Pi 3/Zero 2 W (0x3f00b880), Pi 4 (0xfe00b880) and Pi 5 (0x107c13880). */

#include "mailbox.h"
#include "io.h"

#define MAILBOX_READ    0x00
#define MAILBOX_STATUS  0x18
#define MAILBOX_WRITE   0x20
#define MAILBOX_FULL    (1U << 31)
#define MAILBOX_EMPTY   (1U << 30)

static uint64_t mbox_base;

void mailbox_set_base(uint64_t base) { mbox_base = base; }
uint64_t mailbox_base(void) { return mbox_base; }

int mailbox_call(uint8_t channel, uint32_t *buffer) {
    if (!mbox_base || !buffer) return 0;
    if (((uintptr_t)buffer & 0xf) != 0) return 0;

    uint32_t request = ((uint32_t)(uintptr_t)buffer & ~0xfU) | (channel & 0xf);

    dmb();
    while (mmio_read32(mbox_base + MAILBOX_STATUS) & MAILBOX_FULL)
        __asm__ volatile("yield");
    mmio_write32(mbox_base + MAILBOX_WRITE, request);
    dmb();

    uint32_t response;
    do {
        while (mmio_read32(mbox_base + MAILBOX_STATUS) & MAILBOX_EMPTY)
            __asm__ volatile("yield");
        response = mmio_read32(mbox_base + MAILBOX_READ);
        dmb();
    } while ((response & 0xf) != (channel & 0xf));

    return response == request && (buffer[1] & 0x80000000U) != 0;
}
