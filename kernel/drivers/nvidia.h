#ifndef NVIDIA_H
#define NVIDIA_H

#include "types.h"

/*
 * NVIDIA GPU detection and identification driver.
 *
 * Probes PCI for NVIDIA display controllers, maps BAR0, and reads the two
 * identity registers the silicon exposes before any firmware is loaded:
 *
 *   PMC_BOOT_0   BAR0 + 0x0000
 *   PMC_BOOT_42  BAR0 + 0x0a00
 *
 * The decode and the VRAM sizing register selection are ported from the
 * vendored nvdriver tree (580.178.04, `src/nvidia/src/gpu/chip_arch.rs` and
 * `src/nvidia/src/mmu/vram.rs`), which derives them from the original
 * `_nv030823rm` / `_nv041677rm` / `_nv041678rm` / `_nv041679rm` HALs.  nvdriver
 * itself is a Linux-targeted `#![no_std]` Rust module and cannot be linked
 * into this kernel, so the hardware knowledge is ported to C rather than
 * embedded.
 *
 * This is deliberately an *identification* driver.  Programming the engines
 * needs the GSP/RM firmware and the full MMU/FIFO bring-up sequence; that is
 * not started here, and no GPU register is written.  The only PCI config
 * write is enabling memory decode so the identity registers can be read.
 */

#define NVIDIA_VENDOR_ID 0x10DE

/* Architecture family, keyed by the 6-bit PMC_BOOT_42 architecture field. */
typedef enum {
    NVIDIA_FAMILY_UNKNOWN  = 0,
    NVIDIA_FAMILY_MAXWELL1 = 0x11,
    NVIDIA_FAMILY_MAXWELL2 = 0x12,
    NVIDIA_FAMILY_PASCAL   = 0x13,
    NVIDIA_FAMILY_VOLTA    = 0x14,   /* 0x15 is also Volta */
    NVIDIA_FAMILY_TURING   = 0x16,
    NVIDIA_FAMILY_AMPERE   = 0x17,
    NVIDIA_FAMILY_HOPPER   = 0x18,
    NVIDIA_FAMILY_ADA      = 0x19,
    NVIDIA_FAMILY_BLACKWELL1 = 0x1A,
    NVIDIA_FAMILY_BLACKWELL2 = 0x1B,
    NVIDIA_FAMILY_RUBIN    = 0x1C,
} nvidia_arch_family_t;

/* Decoded PMC_BOOT_0 + PMC_BOOT_42 fields (bit-exact with `_nv030823rm`). */
typedef struct {
    uint32_t architecture;   /* (boot42 >> 20) & 0x3f0, e.g. 0x140 for GV100 */
    uint32_t implementation; /* (boot42 >> 20) & 0xf */
    uint32_t chip_id;        /* (boot42 >> 20) & 0x3ff */
    uint32_t major_rev;      /* (boot42 >> 16) & 0xf */
    uint32_t minor_rev;      /* (boot42 >> 12) & 0xf */
    uint32_t minor_ext_rev;  /* (boot42 >> 8)  & 0xf */
    uint32_t boot0_arch;     /* legacy PMC_BOOT_0 architecture */
    uint32_t boot0_impl;     /* legacy PMC_BOOT_0 implementation */
    uint32_t boot0_major;    /* legacy PMC_BOOT_0 major revision */
    uint32_t boot0_minor;    /* legacy PMC_BOOT_0 minor revision */
} nvidia_boot_id_t;

/* Raw register values needed to size VRAM, one flag per readable register. */
typedef struct {
    uint32_t maxwell_status; /* BAR0 + 0x10f20c, NV_PFB_FBPA_CSTATUS (Maxwell) */
    uint32_t usable;         /* BAR0 + 0x100ce0, usable-bytes bitfield */
    uint32_t ampere_size;    /* BAR0 + 0x1183a4, MB in [19:0] (Ampere+) */
    uint8_t  have_maxwell;
    uint8_t  have_usable;
    uint8_t  have_ampere;
} nvidia_vram_regs_t;

typedef struct {
    uint8_t  bus, slot, func;
    uint16_t device_id;
    uint16_t subvendor_id;
    uint16_t subdevice_id;
    uint64_t bar0_phys;      /* BAR0 physical address (64-bit BAR aware) */
    uint64_t bar0_size;      /* BAR0 size in bytes, 0 if unknown */
    char     name[64];       /* Human-readable GPU name */
    int      found;
    uint8_t  simulated;      /* 1 when this identity comes from nvidia.sim */

    /* Hardware identity, filled in only when BAR0 could be read. */
    int      regs_ok;
    uint32_t boot0;
    uint32_t boot42;
    nvidia_boot_id_t boot;
    nvidia_arch_family_t family;
    uint64_t vram_bytes;     /* Addressable usable VRAM, 0 if unknown */
} nvidia_gpu_info_t;

/* Probe for NVIDIA GPUs. Populates info for the first one found.
 * Returns 1 if found, 0 if not. */
int nvidia_probe(nvidia_gpu_info_t *info);

/* True once nvidia_probe() has run, whether or not it found anything.  Lets a
 * second registry entry reuse the scan instead of repeating it. */
int nvidia_probed(void);

/* Copy the result of the most recent successful probe.  The driver registry
 * calls probe and load separately, so this avoids a second PCI scan. */
int nvidia_last_info(nvidia_gpu_info_t *info);

/* Print GPU info to kernel log */
void nvidia_print_info(const nvidia_gpu_info_t *info);

/* Returns the number of NVIDIA GPUs detected by the most recent probe */
int nvidia_count(void);

/* ── Pure decode helpers (no MMIO; covered by kernel/tests/nvidia_test.c) ── */

/* Decode PMC_BOOT_0/PMC_BOOT_42 into the documented fields. */
void nvidia_decode_boot_id(uint32_t boot0, uint32_t boot42,
                           nvidia_boot_id_t *out);

/* Map a 6-bit PMC_BOOT_42 architecture field to a family. */
nvidia_arch_family_t nvidia_arch_family(uint32_t boot42_arch);

/* Human-readable family name ("Volta", "Ada", ...), never NULL. */
const char *nvidia_arch_family_name(nvidia_arch_family_t family);

/* `_nv041679rm` usable-bytes bitfield: (raw >> 4 & 0x3f) << ((raw & 15) + 20),
 * with ECC consuming one sixteenth when bit 30 is set. */
uint64_t nvidia_vram_usable_bytes(uint32_t raw);

/* True when a register value looks like real hardware rather than all-ones
 * or a decode-abort sentinel. */
int nvidia_vram_raw_valid(uint32_t raw);

/* Pick the architecture's sizing register and return addressable bytes.
 * Returns 1 and writes *out on success, 0 when no register is usable. */
int nvidia_vram_bytes(nvidia_arch_family_t family,
                      const nvidia_vram_regs_t *regs, uint64_t *out);

#endif /* NVIDIA_H */
