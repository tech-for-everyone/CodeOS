#ifndef RISCV64_IO_H
#define RISCV64_IO_H

#include "types.h"

static inline void mmio_write8(uint64_t addr, uint8_t val) {
    *(volatile uint8_t *)(uintptr_t)addr = val;
}
static inline uint8_t mmio_read8(uint64_t addr) {
    return *(volatile uint8_t *)(uintptr_t)addr;
}
static inline void mmio_write32(uint64_t addr, uint32_t val) {
    *(volatile uint32_t *)(uintptr_t)addr = val;
}
static inline uint32_t mmio_read32(uint64_t addr) {
    return *(volatile uint32_t *)(uintptr_t)addr;
}
static inline void mmio_write64(uint64_t addr, uint64_t val) {
    *(volatile uint64_t *)(uintptr_t)addr = val;
}
static inline uint64_t mmio_read64(uint64_t addr) {
    return *(volatile uint64_t *)(uintptr_t)addr;
}

static inline void fence(void) { __asm__ volatile("fence rw, rw" ::: "memory"); }
static inline void fence_i(void) { __asm__ volatile("fence.i" ::: "memory"); }

#endif
