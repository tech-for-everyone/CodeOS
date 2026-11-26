#ifndef SERIAL_H
#define SERIAL_H

#include "types.h"

enum {
    SERIAL_PL011 = 0,
    SERIAL_AUX_UART = 1,
};

/* Called by platform_early_init() before serial_init(). */
void serial_select(int backend, uint64_t base, uint32_t clock);

void serial_init(void);
void serial_putchar(char c);
int  serial_available(void);
char serial_readchar(void);

#endif
