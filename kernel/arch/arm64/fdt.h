#ifndef ARM64_FDT_H
#define ARM64_FDT_H

#include "types.h"

/* Minimal, freestanding Flattened Device Tree reader.
 *
 * Only what the ARM64 port needs is implemented: root compatible matching,
 * one-level-deep device lookup by compatible string with `reg` translation
 * through ancestor `ranges`, and /chosen stdout-path.  No libc, no allocations,
 * no dynamic memory. */

typedef struct {
    uint64_t addr;        /* CPU-visible (translated) address of reg[0] */
    uint64_t size;        /* reg[0] size */
    uint32_t clock_freq;  /* clock-frequency property, 0 when absent */
} fdt_device_t;

void fdt_init(void *dtb);
int fdt_valid(void);

/* Exact match against any string in the root node's `compatible` list. */
int fdt_root_has_compatible(const char *compat);

/* Find the first node whose `compatible` list contains `compat`, translate
 * its first `reg` entry to a CPU physical address and return it in `out`.
 * Returns 1 on success, 0 when no node matches or the blob is invalid. */
int fdt_find_compatible(const char *compat, fdt_device_t *out);

/* Copy the /chosen stdout-path property into buf (without the options after
 * ':'). Returns 1 when found. */
int fdt_get_stdout_path(char *buf, size_t len);

#endif
