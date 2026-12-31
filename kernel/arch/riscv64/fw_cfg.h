#ifndef RISCV64_FW_CFG_H
#define RISCV64_FW_CFG_H

#include "types.h"

/* QEMU virt RISC-V fw_cfg MMIO (from DTB): base 0x10100000, 0x18 bytes.
 * Same MMIO layout as ARM virt. */
#define FW_CFG_DATA  0x10100000ULL
#define FW_CFG_CTL   0x10100008ULL
#define FW_CFG_DMA   0x10100010ULL

int  fw_cfg_init(void);
int  fw_cfg_available(void);
void fw_cfg_read_bytes(uint16_t sel, uint8_t *buf, uint32_t len);
int  fw_cfg_find_file(const char *name, uint16_t *sel_out, uint32_t *size_out);
int  fw_cfg_dma_write(uint16_t sel, const void *data, uint32_t len);

#endif
