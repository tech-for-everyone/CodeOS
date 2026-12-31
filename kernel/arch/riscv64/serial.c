/* NS16550A UART driver for QEMU virt (RISC-V).
 * QEMU virt maps the first UART at 0x10000000, reg shift 0, 8-bit regs. */
#include "serial.h"
#include "io.h"

#define UART0 0x10000000ULL
#define RBR 0x00
#define THR 0x00
#define IER 0x01
#define FCR 0x02
#define LCR 0x03
#define LSR 0x05

#define LSR_DR   0x01
#define LSR_THRE 0x20

void serial_init(void) {
    mmio_write8(UART0 + IER, 0x00);
    mmio_write8(UART0 + LCR, 0x80); /* DLAB on */
    mmio_write8(UART0 + 0x00, 0x01); /* divisor low: 115200 */
    mmio_write8(UART0 + 0x01, 0x00); /* divisor high */
    mmio_write8(UART0 + LCR, 0x03); /* 8N1 */
    mmio_write8(UART0 + FCR, 0x07); /* FIFO enable + clear */
    mmio_write8(UART0 + IER, 0x00);
}

void serial_putchar(char c) {
    while ((mmio_read8(UART0 + LSR) & LSR_THRE) == 0)
        __asm__ volatile("nop");
    mmio_write8(UART0 + THR, (uint8_t)c);
    if (c == '\n') serial_putchar('\r');
}

int serial_available(void) {
    return (mmio_read8(UART0 + LSR) & LSR_DR) != 0;
}

char serial_readchar(void) {
    while (!serial_available())
        __asm__ volatile("nop");
    return (char)mmio_read8(UART0 + RBR);
}

int serial_getc_nonblock(void) {
    if (!serial_available()) return -1;
    return (int)(unsigned char)mmio_read8(UART0 + RBR);
}
