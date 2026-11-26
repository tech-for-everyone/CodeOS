/* Host-side regression harness for the real kernel PMM.
 *
 * This file includes kernel/pmm.c rather than a copy of its logic, so the
 * checks below exercise the production allocator.  Only the pieces of the
 * kernel environment that pmm.c touches are stubbed: kprintf(), the Limine
 * range query and phys_base.  memset() comes from the host libc.
 *
 * Build and run with scripts/pmm_check.py (or the command in its docstring).
 * Everything this needs lives inside the kernel tree. */

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

/* ── Kernel environment stubs ─────────────────────────────────────────── */
uint64_t phys_base;

void kprintf(const char *fmt, ...) {
    (void)fmt;
}

int limine_kernel_phys_range(uint64_t *start, uint64_t *end) {
    *start = 0x100000ULL; /* 1 MiB */
    *end   = 0x200000ULL; /* 2 MiB */
    return 0;
}

/* ── The allocator under test ────────────────────────────────────────── */
#include "../kernel/pmm.c"

static int failures;

#define CHECK(cond, ...)                                                     \
    do {                                                                     \
        if (!(cond)) {                                                       \
            failures++;                                                      \
            printf("FAIL: ");                                                \
            printf(__VA_ARGS__);                                             \
            printf("\n");                                                    \
        }                                                                    \
    } while (0)

int main(void) {
    const uint64_t mem_size = 64ULL * 1024 * 1024;
    pmm_init(mem_size, 0, 0);

    CHECK(pmm_total_pages() == mem_size / PAGE_SIZE,
          "total pages = %lu", (unsigned long)pmm_total_pages());

    /* The reported kernel range is reserved, and nothing past it is. */
    CHECK(pmm_is_page_allocated(0x100000), "kernel first page not reserved");
    CHECK(pmm_is_page_allocated(0x1ff000), "kernel last page not reserved");
    CHECK(!pmm_is_page_allocated(0x200000), "page after kernel reserved");

    /* Small multi-page allocations must be contiguous and fully owned. */
    uint64_t a = pmm_alloc_pages(3);
    CHECK(a != 0, "alloc_pages(3) returned 0");
    if (a) {
        for (int i = 0; i < 3; i++)
            CHECK(pmm_is_page_allocated(a + (uint64_t)i * PAGE_SIZE),
                  "alloc_pages(3) page %d not marked allocated", i);
    }

    uint64_t before = pmm_count_free();
    pmm_free_pages(a, 3);
    CHECK(pmm_count_free() == before + 3,
          "free_pages(3) restored %lu pages, expected 3",
          (unsigned long)(pmm_count_free() - before));

    /* Freeing an already-free range is a no-op. */
    before = pmm_count_free();
    pmm_free_pages(a, 3);
    CHECK(pmm_count_free() == before,
          "double free inflated free count by %lu",
          (unsigned long)(pmm_count_free() - before));

    /* An out-of-range start must be rejected, not taken through the
     * underflowing `total - start` clamp. */
    before = pmm_count_free();
    pmm_free_pages(0xfffffffffffff000ULL, 4);
    CHECK(pmm_count_free() == before,
          "out-of-range free changed free count by %ld",
          (long)(pmm_count_free() - before));

    /* Large allocations are found by bitmap scan and leave their pages on
     * the free stack as stale entries.  Single-page allocation must skip
     * those entries instead of handing an owned frame to a second caller. */
    uint64_t big = pmm_alloc_pages(8);
    CHECK(big != 0, "alloc_pages(8) returned 0");
    if (big) {
        for (int i = 0; i < 512; i++) {
            uint64_t p = pmm_alloc_page();
            if (!p) break;
            for (int j = 0; j < 8; j++)
                CHECK(p != big + (uint64_t)j * PAGE_SIZE,
                      "alloc_page handed out a page owned by alloc_pages(8)");
        }
    }

    if (failures) {
        printf("pmm_test: %d check(s) failed\n", failures);
        return 1;
    }
    printf("pmm_test: all checks passed\n");
    return 0;
}
