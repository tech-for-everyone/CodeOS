#include "nvidia.h"
#include "nvidia_ids.h"
#include "nvidia_sim.h"
#include "../arch/x86_64/pci.h"
#include "../kernel/kprintf.h"
#include "../kernel/string.h"
#include "../kernel/vmm.h"

/* Register offsets inside BAR0.  Only reads are performed here. */
#define NV_PMC_BOOT_0            0x000000u
#define NV_PMC_BOOT_42           0x000a00u
#define NV_PFB_FBPA_CSTATUS      0x10f20cu  /* Maxwell VRAM MiB */
#define NV_PFB_LOCAL_MEMORY_RANGE 0x100ce0u /* Pascal/Volta/Turing sizing */
#define NV_PFB_AMPERE_SIZE       0x1183a4u  /* Ampere+ VRAM MiB */

static int nvidia_count_val = 0;
static nvidia_gpu_info_t nvidia_cached;
static int nvidia_cached_valid = 0;
static int nvidia_probe_ran = 0;

static void copy_name(char *dst, size_t size, const char *src) {
    size_t i = 0;

    if (!dst || size == 0)
        return;
    if (src) {
        while (src[i] && i + 1 < size) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = 0;
}

/* Map the 4 KiB page containing a BAR0 register, then return its address. */
static int nvidia_map_reg(uint64_t bar, uint32_t off,
                          volatile uint32_t **out) {
    uint64_t page = (uint64_t)(off & ~0xfffu);
    uint64_t phys = bar + page;
    uint64_t virt = phys_to_virt(phys);

    if (vmm_map_page(virt, phys, PAGE_PRESENT | PAGE_WRITE | PAGE_NX) < 0)
        return 0;
    *out = (volatile uint32_t *)(uintptr_t)(virt + (off & 0xfffu));
    return 1;
}

static int nvidia_read32(uint64_t bar, uint32_t off, uint32_t *out) {
    volatile uint32_t *reg;
    uint32_t sim;

    /* A simulated device answers here, before any page is mapped.  On a
     * normal boot nvidia_sim_read32() returns 0 immediately. */
    if (nvidia_sim_read32(bar, off, &sim)) {
        *out = sim;
        return 1;
    }

    if (!out || !nvidia_map_reg(bar, off, &reg))
        return 0;
    *out = *reg;
    return 1;
}

/* Standard PCI BAR sizing.  Memory BARs only; the original value is restored. */
static uint64_t nvidia_bar_size(uint8_t bus, uint8_t slot, uint8_t func,
                                uint32_t bar_lo) {
    const uint8_t off = 0x10;
    int is64 = (bar_lo & 0x6u) == 0x4u;
    uint32_t orig_lo = pci_config_read(bus, slot, func, off);
    uint32_t orig_hi = is64 ? pci_config_read(bus, slot, func, off + 4) : 0;
    uint32_t lo, hi;
    uint64_t mask, size;

    if (bar_lo & 0x1u)
        return 0;                       /* I/O BAR: not the register window */

    pci_config_write(bus, slot, func, off, 0xffffffffu);
    if (is64)
        pci_config_write(bus, slot, func, off + 4, 0xffffffffu);

    lo = pci_config_read(bus, slot, func, off);
    hi = is64 ? pci_config_read(bus, slot, func, off + 4) : 0;

    pci_config_write(bus, slot, func, off, orig_lo);
    if (is64)
        pci_config_write(bus, slot, func, off + 4, orig_hi);

    if (is64) {
        /* A 64-bit BAR's high half reads back as all ones for any size below
         * 4 GiB, so combine both halves before inverting.  An entirely
         * unimplemented BAR reads ~0 in every bit and has no size. */
        mask = ((uint64_t)hi << 32) | (uint64_t)(lo & 0xfffffff0u);
        if (mask == 0 || mask == (~0ull & ~0xfull))
            return 0;
        size = ~mask + 1u;
    } else {
        /* Low four bits are the BAR type flags and always read zero here. */
        uint32_t m = lo & 0xfffffff0u;
        if (m == 0 || m == 0xfffffff0u)
            return 0;
        size = (uint32_t)(~m + 1u);
    }
    return size;
}

static void nvidia_read_vram_regs(const nvidia_gpu_info_t *info,
                                  nvidia_vram_regs_t *regs) {
    uint32_t raw;

    memset(regs, 0, sizeof(*regs));

    switch (info->family) {
    case NVIDIA_FAMILY_MAXWELL1:
    case NVIDIA_FAMILY_MAXWELL2:
        if (nvidia_read32(info->bar0_phys, NV_PFB_FBPA_CSTATUS, &raw)) {
            regs->maxwell_status = raw;
            regs->have_maxwell = 1;
        }
        if (nvidia_read32(info->bar0_phys, NV_PFB_LOCAL_MEMORY_RANGE, &raw)) {
            regs->usable = raw;
            regs->have_usable = 1;
        }
        break;

    case NVIDIA_FAMILY_PASCAL:
    case NVIDIA_FAMILY_VOLTA:
    case NVIDIA_FAMILY_TURING:
        if (nvidia_read32(info->bar0_phys, NV_PFB_LOCAL_MEMORY_RANGE, &raw)) {
            regs->usable = raw;
            regs->have_usable = 1;
        }
        break;

    case NVIDIA_FAMILY_AMPERE:
    case NVIDIA_FAMILY_HOPPER:
    case NVIDIA_FAMILY_ADA:
    case NVIDIA_FAMILY_BLACKWELL1:
    case NVIDIA_FAMILY_BLACKWELL2:
    case NVIDIA_FAMILY_RUBIN:
        if (nvidia_read32(info->bar0_phys, NV_PFB_AMPERE_SIZE, &raw)) {
            regs->ampere_size = raw;
            regs->have_ampere = 1;
        }
        break;

    default:
        break;
    }
}

int nvidia_probe(nvidia_gpu_info_t *info) {
    nvidia_gpu_info_t found;
    int have_found = 0;

    if (!info)
        return 0;

    memset(&found, 0, sizeof(found));
    nvidia_count_val = 0;
    nvidia_cached_valid = 0;

    for (uint16_t bus = 0; bus < 256; bus++) {
        for (uint8_t slot = 0; slot < 32; slot++) {
            uint32_t id0 = pci_config_read((uint8_t)bus, slot, 0, 0x00);
            uint32_t header;
            int funcs;

            if (id0 == 0xffffffffu)
                continue;

            /* Only walk the functions the header says exist. */
            header = pci_config_read((uint8_t)bus, slot, 0, 0x0c);
            funcs = (header & 0x00800000u) ? 8 : 1;

            for (int func = 0; func < funcs; func++) {
                uint32_t id = pci_config_read((uint8_t)bus, slot,
                                              (uint8_t)func, 0x00);
                uint16_t vendor = (uint16_t)(id & 0xffffu);
                uint16_t devid = (uint16_t)(id >> 16);
                uint32_t class_reg;
                uint32_t bar_lo;
                uint32_t subsys;

                if (id == 0xffffffffu || vendor != NVIDIA_VENDOR_ID)
                    continue;

                class_reg = pci_config_read((uint8_t)bus, slot,
                                            (uint8_t)func, 0x08);
                if (((class_reg >> 24) & 0xffu) != 0x03u)
                    continue;             /* not a display controller */

                nvidia_count_val++;
                if (have_found)
                    continue;

                found.bus = (uint8_t)bus;
                found.slot = slot;
                found.func = (uint8_t)func;
                found.device_id = devid;

                subsys = pci_config_read((uint8_t)bus, slot,
                                         (uint8_t)func, 0x2c);
                found.subvendor_id = (uint16_t)(subsys & 0xffffu);
                found.subdevice_id = (uint16_t)(subsys >> 16);

                bar_lo = pci_config_read((uint8_t)bus, slot,
                                         (uint8_t)func, 0x10);
                if (!(bar_lo & 0x1u)) {
                    if ((bar_lo & 0x6u) == 0x4u) {
                        uint32_t bar_hi = pci_config_read((uint8_t)bus, slot,
                                                          (uint8_t)func, 0x14);
                        found.bar0_phys = ((uint64_t)bar_hi << 32) |
                                          (uint64_t)(bar_lo & 0xfffffff0u);
                    } else {
                        found.bar0_phys = bar_lo & 0xfffffff0u;
                    }
                    found.bar0_size = nvidia_bar_size((uint8_t)bus, slot,
                                                      (uint8_t)func, bar_lo);
                }

                /* Enable memory decode for register reads.  Do not set bus
                 * master or clear the VGA I/O bit: this driver only reads
                 * identity registers and must not disturb the live display. */
                {
                    uint32_t cmd = pci_config_read((uint8_t)bus, slot,
                                                   (uint8_t)func, 0x04);
                    if (!(cmd & 0x0002u))
                        pci_config_write((uint8_t)bus, slot,
                                         (uint8_t)func, 0x04, cmd | 0x0002u);
                }

                {
                    const char *name = nvidia_lookup_device_name(devid);
                    if (name)
                        copy_name(found.name, sizeof(found.name), name);
                    else
                        snprintf(found.name, sizeof(found.name),
                                 "NVIDIA 0x%04X", devid);
                }

                found.found = 1;
                found.simulated =
                    nvidia_sim_owns((uint8_t)bus, (uint8_t)slot,
                                    (uint8_t)func);
                have_found = 1;
            }
        }
    }

    if (have_found && found.bar0_phys) {
        uint32_t boot0 = 0, boot42 = 0;

        if (nvidia_read32(found.bar0_phys, NV_PMC_BOOT_0, &boot0) &&
            nvidia_read32(found.bar0_phys, NV_PMC_BOOT_42, &boot42) &&
            boot0 != 0xffffffffu && boot42 != 0xffffffffu) {
            uint32_t arch6;

            found.regs_ok = 1;
            found.boot0 = boot0;
            found.boot42 = boot42;
            nvidia_decode_boot_id(boot0, boot42, &found.boot);

            /* Family comes from PMC_BOOT_42 only, exactly as `BootId::arch_family`
             * in chip_arch.rs; PMC_BOOT_0's legacy arch is kept for telemetry. */
            arch6 = found.boot.architecture >> 4;
            found.family = nvidia_arch_family(arch6);

            {
                nvidia_vram_regs_t regs;
                uint64_t bytes = 0;

                nvidia_read_vram_regs(&found, &regs);
                if (nvidia_vram_bytes(found.family, &regs, &bytes))
                    found.vram_bytes = bytes;
            }
        }
    }

    *info = found;
    nvidia_probe_ran = 1;
    if (have_found) {
        nvidia_cached = found;
        nvidia_cached_valid = 1;
    }
    return have_found;
}

int nvidia_probed(void) {
    return nvidia_probe_ran;
}

int nvidia_last_info(nvidia_gpu_info_t *info) {
    if (!info || !nvidia_cached_valid)
        return 0;
    *info = nvidia_cached;
    return 1;
}

void nvidia_print_info(const nvidia_gpu_info_t *info) {
    if (!info || !info->found) {
        kprintf("NVIDIA: no GPU found\n");
        return;
    }

    kprintf("NVIDIA: %s at %02x:%02x.%d (10de:%04x)\n",
            info->name, info->bus, info->slot, info->func, info->device_id);
    if (info->simulated)
        kprintf("  simulated device (PCI/register overlay; no MMIO, DMA or engine boot)\n");

    if (info->subvendor_id || info->subdevice_id) {
        kprintf("  subsystem=%04x:%04x BAR0=0x%llx",
                info->subvendor_id, info->subdevice_id,
                (unsigned long long)info->bar0_phys);
    } else {
        kprintf("  BAR0=0x%llx", (unsigned long long)info->bar0_phys);
    }
    if (info->bar0_size)
        kprintf(" size=%llu KB", (unsigned long long)(info->bar0_size / 1024));
    kprintf("\n");

    if (!info->regs_ok) {
        kprintf("  registers unavailable (BAR0 not mapped)\n");
        return;
    }

    kprintf("  boot0=0x%08x boot42=0x%08x arch=0x%x impl=%u chip=0x%03x\n",
            info->boot0, info->boot42, info->boot.architecture,
            info->boot.implementation, info->boot.chip_id);
    kprintf("  rev=%u.%u.%u family=%s",
            info->boot.major_rev, info->boot.minor_rev,
            info->boot.minor_ext_rev,
            nvidia_arch_family_name(info->family));
    if (info->vram_bytes)
        kprintf(" vram=%llu MB",
                (unsigned long long)(info->vram_bytes >> 20));
    else
        kprintf(" vram=unknown");
    kprintf("\n");
}

int nvidia_count(void) {
    return nvidia_count_val;
}
