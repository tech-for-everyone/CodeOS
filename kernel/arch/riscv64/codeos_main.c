/* CodeOS RISC-V kernel_main (QEMU virt).
 * Brings up NS16550 UART, fw_cfg+ramfb display, virtio input, PCI ECAM,
 * then enters the shared CodeOS shell UI. */
#include "serial.h"
#include "rtc.h"
#include "pci.h"
#include "fw_cfg.h"
#include "display.h"
#include "fb.h"
#include "input.h"
#include "codeos_ui.h"
#include "../kernel/types.h"
#include "../kernel/kprintf.h"
#include "../kernel/version.h"

extern uint8_t _kernel_start[];
extern uint8_t _kernel_end[];

static void print_banner(void) {
    kprintf("\n");
    kprintf("==================================\n");
    kprintf("  %s\n", CODEOS_IDENTITY);
    kprintf("==================================\n\n");
}

void riscv64_kernel_main(uint64_t hartid, void *dtb) {
    (void)hartid;
    serial_init();
    kprintf_set_serial(serial_putchar);
    print_banner();
    kprintf("boot: RISC-V S-mode hart=%lu dtb=%p\n", (uint64_t)hartid, dtb);
    kprintf("Kernel image: 0x%lx - 0x%lx (%lu KB)\n",
            (uint64_t)(uintptr_t)_kernel_start, (uint64_t)(uintptr_t)_kernel_end,
            ((uint64_t)(uintptr_t)_kernel_end - (uint64_t)(uintptr_t)_kernel_start) / 1024);

    rtc_init();
    kprintf("timer: RISC-V rdtime ready (wallclock=%lu)\n", (uint64_t)rtc_read_wallclock());

    fw_cfg_init();
    pci_init();
    pci_scan();
    kprintf("pci: %d device(s) found\n", pci_device_count());

    if (!display_init()) {
        kprintf("display: no framebuffer; serial shell only\n");
        codeos_ui_run();
    }
    kprintf("display: %lux%lu framebuffer ready\n",
            (uint64_t)fb_getwidth(), (uint64_t)fb_getheight());

    input_init();
    kprintf("ui: entering CodeOS RISC-V shell\n");
    codeos_ui_run();
}
