#ifndef ARM64_MMU_H
#define ARM64_MMU_H

#include "types.h"

/* Add identity-mapped 2 MiB blocks for memory discovered at runtime.  Device
 * mappings use MAIR attr 0 (nGnRnE); normal mappings use attr 1 (write-back).
 * Safe to call after the MMU is enabled; page tables live in .bss and are
 * exported by boot.S. */
void mmu_map_device(uint64_t phys, uint64_t size);
void mmu_map_normal(uint64_t phys, uint64_t size);

#endif
