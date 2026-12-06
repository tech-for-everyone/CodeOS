/*
 * Pure NVIDIA identity/VRAM decode.
 *
 * These functions touch no MMIO and hold no state, so the host test in
 * kernel/tests/nvidia_test.c compiles this file directly and checks the
 * arithmetic against values derived from the nvdriver Rust sources.
 */
#include "nvidia.h"

void nvidia_decode_boot_id(uint32_t boot0, uint32_t boot42,
                           nvidia_boot_id_t *out) {
    uint32_t arch_impl;

    if (!out)
        return;

    arch_impl = boot42 >> 20;

    out->architecture  = arch_impl & 0x3f0u;
    out->implementation = arch_impl & 0xfu;
    out->chip_id       = arch_impl & 0x3ffu;
    out->major_rev     = (boot42 >> 16) & 0xfu;
    out->minor_rev     = (boot42 >> 12) & 0xfu;
    out->minor_ext_rev = (boot42 >> 8) & 0xfu;

    out->boot0_arch  = (((boot0 >> 3) & 0x20u) |
                        ((boot0 >> 24) & 0x1fu)) << 4;
    out->boot0_impl  = (boot0 >> 20) & 0xfu;
    out->boot0_major = (boot0 >> 4) & 0xfu;
    out->boot0_minor = boot0 & 0xfu;
}

nvidia_arch_family_t nvidia_arch_family(uint32_t boot42_arch) {
    switch (boot42_arch) {
    case 0x11: return NVIDIA_FAMILY_MAXWELL1;
    case 0x12: return NVIDIA_FAMILY_MAXWELL2;
    case 0x13: return NVIDIA_FAMILY_PASCAL;
    case 0x14:
    case 0x15: return NVIDIA_FAMILY_VOLTA;
    case 0x16: return NVIDIA_FAMILY_TURING;
    case 0x17: return NVIDIA_FAMILY_AMPERE;
    case 0x18: return NVIDIA_FAMILY_HOPPER;
    case 0x19: return NVIDIA_FAMILY_ADA;
    case 0x1A: return NVIDIA_FAMILY_BLACKWELL1;
    case 0x1B: return NVIDIA_FAMILY_BLACKWELL2;
    case 0x1C: return NVIDIA_FAMILY_RUBIN;
    default:   return NVIDIA_FAMILY_UNKNOWN;
    }
}

const char *nvidia_arch_family_name(nvidia_arch_family_t family) {
    switch (family) {
    case NVIDIA_FAMILY_MAXWELL1:   return "Maxwell 1";
    case NVIDIA_FAMILY_MAXWELL2:   return "Maxwell 2";
    case NVIDIA_FAMILY_PASCAL:     return "Pascal";
    case NVIDIA_FAMILY_VOLTA:      return "Volta";
    case NVIDIA_FAMILY_TURING:     return "Turing";
    case NVIDIA_FAMILY_AMPERE:     return "Ampere";
    case NVIDIA_FAMILY_HOPPER:     return "Hopper";
    case NVIDIA_FAMILY_ADA:        return "Ada";
    case NVIDIA_FAMILY_BLACKWELL1: return "Blackwell 1";
    case NVIDIA_FAMILY_BLACKWELL2: return "Blackwell 2";
    case NVIDIA_FAMILY_RUBIN:      return "Rubin";
    default:                       return "unknown";
    }
}

int nvidia_vram_raw_valid(uint32_t raw) {
    return raw != 0u && raw != 0xffffffffu && (raw >> 20) != 0xbadu;
}

uint64_t nvidia_vram_usable_bytes(uint32_t raw) {
    uint64_t bytes = (uint64_t)((raw >> 4) & 0x3fu) << ((raw & 0xfu) + 20);

    if (raw & (1u << 30))
        bytes = bytes / 16u * 15u;
    return bytes;
}

int nvidia_vram_bytes(nvidia_arch_family_t family,
                      const nvidia_vram_regs_t *regs, uint64_t *out) {
    uint64_t bytes;
    int found = 0;

    if (!regs || !out)
        return 0;

    switch (family) {
    case NVIDIA_FAMILY_MAXWELL1:
    case NVIDIA_FAMILY_MAXWELL2:
        /* Maxwell: NV_PFB_FBPA_CSTATUS reports MiB; small values are junk and
         * fall back to the Pascal-style bitfield, exactly as `_nv041677rm`. */
        if (regs->have_maxwell && nvidia_vram_raw_valid(regs->maxwell_status)) {
            uint64_t mb = regs->maxwell_status & 0x000fffffu;
            if (mb >= 64u) {
                bytes = mb << 20;
                found = 1;
            }
        }
        if (!found && regs->have_usable &&
            nvidia_vram_raw_valid(regs->usable)) {
            bytes = nvidia_vram_usable_bytes(regs->usable);
            found = 1;
        }
        break;

    case NVIDIA_FAMILY_PASCAL:
    case NVIDIA_FAMILY_VOLTA:
    case NVIDIA_FAMILY_TURING:
        if (regs->have_usable && nvidia_vram_raw_valid(regs->usable)) {
            bytes = nvidia_vram_usable_bytes(regs->usable);
            found = 1;
        }
        break;

    case NVIDIA_FAMILY_AMPERE:
    case NVIDIA_FAMILY_HOPPER:
    case NVIDIA_FAMILY_ADA:
    case NVIDIA_FAMILY_BLACKWELL1:
    case NVIDIA_FAMILY_BLACKWELL2:
    case NVIDIA_FAMILY_RUBIN:
        if (regs->have_ampere && nvidia_vram_raw_valid(regs->ampere_size)) {
            bytes = (uint64_t)(regs->ampere_size & 0x000fffffu) << 20;
            found = 1;
        }
        break;

    default:
        break;
    }

    if (!found || bytes < 0x04000000ull || bytes > (1ull << 42))
        return 0;

    *out = bytes;
    return 1;
}
