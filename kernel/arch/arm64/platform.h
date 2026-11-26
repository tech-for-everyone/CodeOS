#ifndef ARM64_PLATFORM_H
#define ARM64_PLATFORM_H

#include "types.h"

/* Runs immediately after entry, before serial_init()/kprintf: parses the DTB,
 * identifies the board, maps its MMIO windows and selects the console. */
void platform_early_init(void *dtb);

/* Runs once kprintf is attached to the serial port. */
void platform_log(void);

#endif
