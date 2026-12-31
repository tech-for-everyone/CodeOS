/* QEMU fw_cfg MMIO driver (RISC-V virt). Same protocol as ARM port. */
#include "fw_cfg.h"
#include "io.h"
#include "../kernel/string.h"
#include "../kernel/kprintf.h"

#define FW_CFG_SIGNATURE  0x00
#define FW_CFG_FILE_DIR   0x19

#define FW_CFG_DMA_CTL_ERROR   0x01
#define FW_CFG_DMA_CTL_READ    0x02
#define FW_CFG_DMA_CTL_SELECT  0x08
#define FW_CFG_DMA_CTL_WRITE   0x10

typedef struct { uint32_t control; uint32_t length; uint64_t address; } FWCfgDmaAccess;
typedef struct { uint32_t size; uint16_t select; uint16_t reserved; char name[56]; } FWCfgFile;

static int fw_cfg_ok;
static FWCfgDmaAccess dma_access;

static inline uint16_t bswap16(uint16_t v) { return __builtin_bswap16(v); }
static inline uint32_t bswap32(uint32_t v) { return __builtin_bswap32(v); }
static inline uint64_t bswap64(uint64_t v) { return __builtin_bswap64(v); }

static void fw_cfg_select(uint16_t sel) { *(volatile uint16_t *)(uintptr_t)FW_CFG_CTL = bswap16(sel); }
static void fw_cfg_read_current(uint8_t *buf, uint32_t len) {
    for (uint32_t i = 0; i < len; i++) buf[i] = *(volatile uint8_t *)(uintptr_t)FW_CFG_DATA;
}
void fw_cfg_read_bytes(uint16_t sel, uint8_t *buf, uint32_t len) { fw_cfg_select(sel); fw_cfg_read_current(buf, len); }
static uint32_t fw_cfg_read_be32(void) {
    uint8_t b[4]; fw_cfg_read_current(b, 4);
    return ((uint32_t)b[0]<<24)|((uint32_t)b[1]<<16)|((uint32_t)b[2]<<8)|b[3];
}

int fw_cfg_init(void) {
    uint8_t sig[4];
    fw_cfg_read_bytes(FW_CFG_SIGNATURE, sig, 4);
    if (sig[0]=='Q' && sig[1]=='E' && sig[2]=='M' && sig[3]=='U') {
        fw_cfg_ok = 1;
        kprintf("fw_cfg: QEMU firmware config detected (DMA @ 0x%lx)\n", (uint64_t)FW_CFG_DMA);
    } else {
        fw_cfg_ok = 0;
        kprintf("fw_cfg: not present (sig=%c%c%c%c)\n", sig[0],sig[1],sig[2],sig[3]);
    }
    return fw_cfg_ok;
}
int fw_cfg_available(void) { return fw_cfg_ok; }

int fw_cfg_find_file(const char *name, uint16_t *sel_out, uint32_t *size_out) {
    if (!fw_cfg_ok) return 0;
    fw_cfg_select(FW_CFG_FILE_DIR);
    uint32_t count = fw_cfg_read_be32();
    for (uint32_t i = 0; i < count; i++) {
        FWCfgFile f; fw_cfg_read_current((uint8_t *)&f, sizeof(f));
        if (strncmp(f.name, name, 55) == 0) { *sel_out = bswap16(f.select); *size_out = bswap32(f.size); return 1; }
    }
    return 0;
}

int fw_cfg_dma_write(uint16_t sel, const void *data, uint32_t len) {
    if (!fw_cfg_ok) return 0;
    uint32_t ctl = ((uint32_t)sel << 16) | FW_CFG_DMA_CTL_SELECT | FW_CFG_DMA_CTL_WRITE;
    dma_access.control = bswap32(ctl);
    dma_access.length  = bswap32(len);
    dma_access.address = bswap64((uint64_t)(uintptr_t)data);
    __asm__ volatile("fence rw, rw" ::: "memory");
    *(volatile uint64_t *)(uintptr_t)FW_CFG_DMA = bswap64((uint64_t)(uintptr_t)&dma_access);
    __asm__ volatile("fence rw, rw" ::: "memory");
    uint32_t result = bswap32(dma_access.control);
    if (result & FW_CFG_DMA_CTL_ERROR) { kprintf("fw_cfg: DMA write error (sel=%u)\n", sel); return 0; }
    return 1;
}
