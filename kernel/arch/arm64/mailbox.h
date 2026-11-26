#ifndef ARM64_MAILBOX_H
#define ARM64_MAILBOX_H

#include "types.h"

/* VideoCore mailbox property channel (channel 8).  The buffer must be
 * 16-byte aligned; mailbox_call() uses a reserved static buffer. */
void mailbox_set_base(uint64_t base);
uint64_t mailbox_base(void);
int mailbox_call(uint8_t channel, uint32_t *buffer);

#endif
