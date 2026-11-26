#include "serial.h"
#include "io.h"

/* Two serial backends are used by the ARM64 image:
 *
 *   - PL011 (arm,pl011): QEMU virt and Raspberry Pi 3/4/5 UART0.
 *   - BCM2835 aux mini UART (brcm,bcm2835-aux-uart): the default console on
 *     Raspberry Pi Zero 2 W / Pi 3 when stdout-path points at serial1.
 *
 * platform_early_init() selects the backend from the device tree before
 * serial_init() runs, so the very first kprintf already goes to the right
 * pins.  Defaults stay QEMU virt (PL011 at 0x09000000). */
#include "types.h"

static uint64_t uart_base = 0x09000000ULL;
/* QEMU virt's PL011 is clocked at 24 MHz (IBRD=13/FBRD=1 at 115200 8N1).
 * Pi discovery replaces this with the SoC's UARTCLK before serial_init(). */
static uint32_t uart_clock = 24000000;
static int uart_backend = SERIAL_PL011;

#define BAUD_RATE 115200

/* PL011 register offsets */
#define PL011_DR        0x000
#define PL011_FR        0x018
#define PL011_IBRD      0x024
#define PL011_FBRD      0x028
#define PL011_LCR_H     0x02c
#define PL011_CR        0x030
#define PL011_IMSC      0x038

#define FR_TXFF         (1U << 5)
#define FR_RXFE         (1U << 4)

/* BCM2835 aux mini UART register offsets (relative to UART1 at +0x40) */
#define AUX_ENABLES     0x004
#define MU_IO           0x000
#define MU_IER          0x004
#define MU_LCR          0x00c
#define MU_MCR          0x010
#define MU_LSR          0x014
#define MU_CNTL         0x020
#define MU_BAUD         0x028

#define MU_LSR_TXEMPTY  (1U << 5)
#define MU_LSR_RXREADY  (1U << 0)

void serial_select(int backend, uint64_t base, uint32_t clock) {
    if (base) uart_base = base;
    if (backend == SERIAL_PL011 || backend == SERIAL_AUX_UART)
        uart_backend = backend;
    if (clock) uart_clock = clock;
}

/* PL011 baud divisor registers: UARTCLK / (16 * BAUD), with FBRD holding the
 * fractional part in 1/64 units.  The old hardcoded 13/1 was correct only for
 * QEMU's 24 MHz clock; a real BCM283x (3 MHz) would have run at ~14k baud. */
static void pl011_set_baud(void) {
    uint32_t clock = uart_clock ? uart_clock : 24000000;
    uint64_t scaled = ((uint64_t)clock * 4 + BAUD_RATE / 2) / BAUD_RATE;
    uint32_t div = (uint32_t)scaled;
    mmio_write32(uart_base + PL011_IBRD, div >> 6);
    mmio_write32(uart_base + PL011_FBRD, div & 0x3f);
}

void serial_init(void) {
    if (uart_backend == SERIAL_AUX_UART) {
        uint64_t aux = uart_base - 0x40;
        uint32_t baud_clock = uart_clock ? uart_clock : 250000000;
        uint32_t divisor = (baud_clock / (8 * BAUD_RATE)) - 1;

        /* AUX_ENABLES bit 1 enables UART1.  The GPIO mux is left to the
         * firmware/config.txt so we do not fight the bootrom. */
        mmio_write32(aux + AUX_ENABLES, mmio_read32(aux + AUX_ENABLES) | 2);
        mmio_write32(uart_base + MU_IER, 0);
        mmio_write32(uart_base + MU_LCR, 1 << 7); /* 8-bit data */
        mmio_write32(uart_base + MU_MCR, 0);
        mmio_write32(uart_base + MU_BAUD, divisor);
        mmio_write32(uart_base + MU_CNTL, (1 << 1) | (1 << 0)); /* TX+RX */
        return;
    }

    mmio_write32(uart_base + PL011_CR, 0);
    pl011_set_baud();
    mmio_write32(uart_base + PL011_LCR_H, (0x3 << 5) | (1 << 4));
    mmio_write32(uart_base + PL011_IMSC, 0);
    mmio_write32(uart_base + PL011_CR, (1 << 0) | (1 << 8) | (1 << 9));
}

void serial_putchar(char c) {
    if (uart_backend == SERIAL_AUX_UART) {
        while (!(mmio_read32(uart_base + MU_LSR) & MU_LSR_TXEMPTY))
            __asm__ volatile("yield");
        mmio_write32(uart_base + MU_IO, (uint8_t)c);
    } else {
        while (mmio_read32(uart_base + PL011_FR) & FR_TXFF)
            __asm__ volatile("yield");
        mmio_write32(uart_base + PL011_DR, (uint8_t)c);
    }
    if (c == '\n') serial_putchar('\r');
}

int serial_available(void) {
    if (uart_backend == SERIAL_AUX_UART)
        return (mmio_read32(uart_base + MU_LSR) & MU_LSR_RXREADY) ? 1 : 0;
    return (mmio_read32(uart_base + PL011_FR) & FR_RXFE) ? 0 : 1;
}

char serial_readchar(void) {
    if (uart_backend == SERIAL_AUX_UART) {
        while (!(mmio_read32(uart_base + MU_LSR) & MU_LSR_RXREADY))
            __asm__ volatile("yield");
        return (char)(mmio_read32(uart_base + MU_IO) & 0xFF);
    }
    while (mmio_read32(uart_base + PL011_FR) & FR_RXFE)
        __asm__ volatile("yield");
    return (char)(mmio_read32(uart_base + PL011_DR) & 0xFF);
}
