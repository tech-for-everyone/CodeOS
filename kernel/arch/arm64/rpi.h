#ifndef ARM64_RPI_H
#define ARM64_RPI_H

#include "types.h"
#include "serial.h"

typedef struct {
    int detected;
    const char *name;          /* e.g. "Raspberry Pi Zero 2 W" */
    const char *soc;           /* e.g. "BCM2837" */
    uint64_t uart_base;
    int uart_backend;          /* SERIAL_PL011 or SERIAL_AUX_UART */
    uint32_t uart_clock;       /* PL011 UARTCLK or mini-UART input clock */
    uint64_t mailbox_base;
} rpi_board_t;

/* Pure detection: parses the DTB and fills the global board record.  It does
 * no MMIO and prints nothing, so it is safe to call before serial_init(). */
void rpi_detect(void *dtb);
const rpi_board_t *rpi_board(void);
int rpi_available(void);

/* Requires serial/kprintf to be up. */
void rpi_log(void);

/* Allocate a framebuffer through the VideoCore mailbox.  Returns 1 and fills
 * the outputs on success. */
int rpi_framebuffer_init(uint64_t *addr, uint32_t *width,
                         uint32_t *height, uint32_t *pitch);

#endif
