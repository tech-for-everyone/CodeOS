/* Runtime device-memory mapping for the ARM64 kernel.
 *
 * boot.S builds a static 1:1 map with two MAIR attributes:
 *   attr 0 = Device nGnRnE, attr 1 = Normal write-back.
 * Real ARM boards put peripherals at addresses that depend on the SoC
 * (0x3F000000 on Pi 3/Zero 2 W, 0xFE000000 on Pi 4, 0x107C000000 on Pi 5),
 * so the Pi discovery code calls here before touching a device register.
 *
 * We reuse the one level-1 table boot.S already allocated for low addresses
 * and keep a small pool of spare level-2 tables for high 1 GiB regions. */

#include "mmu.h"

#define PTE_VALID       (1ULL << 0)
#define PTE_TABLE       (3ULL << 0)
#define PTE_AF          (1ULL << 10)
#define PTE_NGNRNE      (0ULL << 2)   /* MAIR[0] */
#define PTE_NORMAL      (1ULL << 2)   /* MAIR[1] */
#define PTE_SH          (2ULL << 12)  /* inner shareable */
#define BLOCK_2M        0x200000ULL
#define TABLE_1G        0x40000000ULL
#define PT_LEVEL_SHIFT  12
#define PT_ENTRIES      512

/* Defined in arch/arm64/boot.S. */
extern uint64_t pml4[];
extern uint64_t pdp[];
extern uint64_t pd[];
extern uint64_t pd_pool[];
extern uint64_t pd_pool_end[];

/* Allocate a zeroed level-2 table from the boot-reserved pool.  Returns NULL
 * when the pool is exhausted; callers simply skip the mapping. */
static uint64_t *mmu_alloc_pd(void) {
    for (uint64_t *p = pd_pool; p < pd_pool_end; p += PT_ENTRIES) {
        int clear = 0;
        for (uint32_t i = 0; i < PT_ENTRIES; i++) {
            if (p[i] != 0) { clear = 0; break; }
            clear = 1;
        }
        if (clear) return p;
    }
    return NULL;
}

static uint64_t *mmu_pd_for(uint64_t addr, int create) {
    uint32_t l0 = (addr >> 39) & (PT_ENTRIES - 1);
    uint32_t l1 = (addr >> 30) & (PT_ENTRIES - 1);

    uint64_t l0e = pml4[l0];
    uint64_t *table1;
    if (l0e & PTE_VALID) {
        table1 = (uint64_t *)(uintptr_t)(l0e & ~0xfffULL);
    } else if (create) {
        /* Only one root table exists; a second L1 table would need another
         * reserved page.  Every address this kernel uses is under the same
         * 512 GiB half, so entry 0 is always the right one. */
        pml4[l0] = (uint64_t)(uintptr_t)pdp | PTE_TABLE;
        table1 = pdp;
    } else {
        return NULL;
    }

    uint64_t l1e = table1[l1];
    if (l1e & PTE_VALID) {
        /* boot.S points several L1 slots at the same level-2 table.  We keep
         * that behaviour for low addresses so Pi 3 peripherals can be mapped
         * without an extra table. */
        return (uint64_t *)(uintptr_t)(l1e & ~0xfffULL);
    }
    if (!create) return NULL;

    uint64_t *new_pd = mmu_alloc_pd();
    if (!new_pd) return NULL;
    table1[l1] = (uint64_t)(uintptr_t)new_pd | PTE_TABLE;
    return new_pd;
}

static void mmu_map_range(uint64_t phys, uint64_t size, uint64_t attr) {
    if (!size) return;
    uint64_t addr = phys & ~(BLOCK_2M - 1);
    uint64_t end = (phys + size + BLOCK_2M - 1) & ~(BLOCK_2M - 1);

    while (addr < end) {
        uint64_t *table = mmu_pd_for(addr, 1);
        if (table) {
            uint32_t idx = (addr >> 21) & (PT_ENTRIES - 1);
            uint64_t pte = addr | PTE_VALID | attr | PTE_AF;
            if (attr == PTE_NORMAL) pte |= PTE_SH;
            table[idx] = pte;
        }
        addr += BLOCK_2M;
    }

    __asm__ volatile("dsb sy\n\t"
                     "tlbi vmalle1\n\t"
                     "dsb sy\n\t"
                     "isb" ::: "memory");
}

void mmu_map_device(uint64_t phys, uint64_t size) {
    mmu_map_range(phys, size, PTE_NGNRNE);
}

void mmu_map_normal(uint64_t phys, uint64_t size) {
    mmu_map_range(phys, size, PTE_NORMAL);
}
