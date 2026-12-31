#ifndef RISCV64_SERIAL_H
#define RISCV64_SERIAL_H

#include "types.h"

void serial_init(void);
void serial_putchar(char c);
int  serial_available(void);
char serial_readchar(void);
int  serial_getc_nonblock(void);

#endif
