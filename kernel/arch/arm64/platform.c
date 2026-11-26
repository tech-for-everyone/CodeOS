/* Early platform discovery shared by both ARM64 kernel flavours.
 *
 * boot.S passes the DTB pointer (x0 at entry) as the third argument to
 * kernel_main().  On QEMU virt it is either absent or describes a machine we
 * do not have a board profile for, so the old hardcoded defaults remain. */

#include "platform.h"
#include "fdt.h"
#include "rpi.h"
#include "mmu.h"
#include "serial.h"
#include "kprintf.h"

void platform_early_init(void *dtb) {
    rpi_detect(dtb);

    const rpi_board_t *b = rpi_board();
    if (!b->detected) return;

    /* Map console and mailbox registers as Device nGnRnE before any driver
     * touches them.  The UART span covers PL011 and the aux UART window. */
    mmu_map_device(b->uart_base, 0x1000);
    if (b->mailbox_base) mmu_map_device(b->mailbox_base, 0x100);

    serial_select(b->uart_backend, b->uart_base, b->uart_clock);
}

void platform_log(void) {
    if (rpi_available()) {
        rpi_log();
    } else if (fdt_valid()) {
        kprintf("platform: device tree present, no Raspberry Pi profile\n");
    } else {
        kprintf("platform: QEMU virt defaults (no device tree)\n");
    }
}
