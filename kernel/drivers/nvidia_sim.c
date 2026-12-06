/*
 * Test-only synthetic NVIDIA device (see nvidia_sim.h).
 *
 * Two overlays, both keyed off one boot flag:
 *   - PCI config space for NVIDIA_SIM_BUS:SLOT.FUNC, so the normal PCI scan
 *     and nvidia_probe() find a display controller without touching QEMU.
 *   - the handful of BAR0 identity/sizing registers read by nvidia.c, so the
 *     real PMC_BOOT decode and VRAM-sizing path runs without ever mapping the
 *     fake physical address.
 *
 * No MMIO, DMA, bus-master or engine programming happens here.  This file is
 * deliberately host-compilable apart from pci_set_overlay(), which the host
 * test stubs, so the register values can be checked without an OS.
 */
#include "nvidia_sim.h"
#include "nvidia_ids.h"
#include "../arch/x86_64/pci.h"

/* Same register offsets nvidia.c reads.  Kept local so this file does not
 * need the driver's private defines. */
#define SIM_PMC_BOOT_0            0x000000u
#define SIM_PMC_BOOT_42           0x000a00u
#define SIM_PFB_FBPA_CSTATUS      0x10f20cu
#define SIM_PFB_LOCAL_MEMORY_RANGE 0x100ce0u
#define SIM_PFB_AMPERE_SIZE       0x1183a4u

#define SIM_PCI_VENDOR_ID 0x10DEu
#define SIM_PCI_CLASS     0x03u          /* display controller */
#define SIM_PCI_REVISION  0xA1u

typedef struct {
    const char *key;
    uint16_t device_id;
    uint32_t arch_impl;   /* PMC_BOOT_42 bits [25:20]: arch + implementation */
    uint32_t vram_mb;
} nvidia_sim_preset_t;

/* One representative card per family, so the two GSP container paths and the
 * pre-GSP "unsupported" path can all be reached.  Names still come from the
 * generated product table; only the identity needed to fake the registers is
 * here. */
static const nvidia_sim_preset_t sim_presets[] = {
    { "ampere",    0x2484, 0x172,  8192u },  /* RTX 3070,   GA10x GSP */
    { "turing",    0x1E04, 0x162, 11264u },  /* RTX 2080 Ti, TU10x GSP */
    { "pascal",    0x1B80, 0x132,  8192u },  /* GTX 1080, no GSP-RM   */
    { "ada",       0x2684, 0x192, 24576u },  /* RTX 4090,   GA10x GSP */
    { "hopper",    0x2330, 0x182, 81920u },  /* H100 80GB,  GA10x GSP */
    { "blackwell", 0x2B85, 0x1B2, 32768u },  /* RTX 5090,   GA10x GSP */
};

#define SIM_PRESET_COUNT \
    (sizeof(sim_presets) / sizeof(sim_presets[0]))

static struct {
    int enabled;
    const nvidia_sim_preset_t *preset;
    const char *label;

    uint32_t boot0;
    uint32_t boot42;
    uint32_t vram_mb;

    uint32_t command;      /* PCI command register, as written by the probe */
    uint32_t bar0_value;   /* programmed BAR0 address                       */
    int bar0_sizing;       /* next BAR0 read reports the size mask          */
} sim;

static int token_is(const char *s, size_t n, const char *want) {
    size_t i;

    for (i = 0; i < n; i++) {
        if (want[i] == 0 || s[i] != want[i])
            return 0;
    }
    return want[n] == 0;
}

static int token_has_prefix(const char *s, size_t n, const char *prefix) {
    size_t i;

    for (i = 0; prefix[i]; i++) {
        if (i >= n || s[i] != prefix[i])
            return 0;
    }
    return 1;
}

/* Express MiB as the NV_PFB_LOCAL_MEMORY_RANGE bitfield:
 *   bytes = count << (exponent + 20), count in [1,63], exponent in [0,15]. */
static uint32_t sim_usable_raw(uint32_t mb) {
    uint32_t exp = 0;

    if (mb == 0)
        return 0;
    while ((mb & 1u) == 0) {
        mb >>= 1;
        exp++;
    }
    if (mb > 0x3Fu || exp > 15u)
        return 0;
    return (mb << 4) | exp;
}

static void sim_build_identity(void) {
    uint32_t arch_impl = sim.preset->arch_impl;
    uint32_t arch6 = (arch_impl & 0x3F0u) >> 4;
    uint32_t impl = arch_impl & 0xFu;

    /* PMC_BOOT_42: architecture/implementation in [25:20], revision 1.0.0. */
    sim.boot42 = (arch_impl << 20) | (1u << 16);

    /* PMC_BOOT_0 legacy copy: low five arch bits at [28:24], the sixth at
     * bit 8, implementation at [23:20].  nvidia_decode_boot_id() must see
     * the same architecture in both registers. */
    sim.boot0 = ((arch6 & 0x1Fu) << 24) |
                (((arch6 >> 5) & 1u) << 8) |
                (impl << 20) |
                (1u << 4);
}

static void sim_select(const char *suffix, size_t suffix_len) {
    size_t i;

    sim.preset = &sim_presets[0];        /* ampere */
    if (suffix && suffix_len) {
        for (i = 0; i < SIM_PRESET_COUNT; i++) {
            if (token_is(suffix, suffix_len, sim_presets[i].key)) {
                sim.preset = &sim_presets[i];
                break;
            }
        }
    }

    sim.vram_mb = sim.preset->vram_mb;
    sim.label = nvidia_lookup_device_name(sim.preset->device_id);
    if (!sim.label)
        sim.label = "Simulated NVIDIA GPU";
    sim.command = 0;
    sim.bar0_value = NVIDIA_SIM_BAR0;
    sim.bar0_sizing = 0;
    sim_build_identity();
}

int nvidia_sim_init_from_cmdline(const char *cmdline) {
    const char *p = cmdline;

    sim.enabled = 0;
    sim.preset = 0;
    sim.label = 0;

    while (p && *p) {
        const char *start;
        size_t n;

        while (*p == ' ' || *p == '\t')
            p++;
        start = p;
        while (*p && *p != ' ' && *p != '\t')
            p++;
        n = (size_t)(p - start);

        if (token_is(start, n, "nvidia.sim")) {
            sim_select(0, 0);
            sim.enabled = 1;
        } else if (token_has_prefix(start, n, "nvidia.sim=")) {
            sim_select(start + 11, n - 11);
            sim.enabled = 1;
        }
    }

    if (sim.enabled)
        pci_set_overlay(nvidia_sim_pci_read, nvidia_sim_pci_write);
    return sim.enabled;
}

int nvidia_sim_enabled(void) {
    return sim.enabled;
}

const char *nvidia_sim_label(void) {
    return sim.enabled ? sim.label : 0;
}

int nvidia_sim_owns(uint8_t bus, uint8_t slot, uint8_t func) {
    return sim.enabled &&
           bus == NVIDIA_SIM_BUS &&
           slot == NVIDIA_SIM_SLOT &&
           func == NVIDIA_SIM_FUNC;
}

int nvidia_sim_pci_read(uint8_t bus, uint8_t slot, uint8_t func,
                        uint8_t offset, uint32_t *out) {
    uint32_t v;

    if (!nvidia_sim_owns(bus, slot, func) || !out)
        return 0;

    switch (offset & 0xFCu) {
    case 0x00:  /* vendor / device */
        v = SIM_PCI_VENDOR_ID |
            ((uint32_t)sim.preset->device_id << 16);
        break;
    case 0x04:  /* command / status */
        v = sim.command & 0xFFFFu;
        break;
    case 0x08:  /* revision / programming interface / subclass / class */
        v = ((uint32_t)SIM_PCI_CLASS << 24) | SIM_PCI_REVISION;
        break;
    case 0x0C:  /* header type: single-function endpoint, no bridge */
        v = 0;
        break;
    case 0x10:  /* BAR0, including the all-ones sizing probe */
        if (sim.bar0_sizing)
            v = (uint32_t)(~((uint64_t)NVIDIA_SIM_BAR0_SIZE - 1u) &
                           0xFFFFFFF0u);
        else
            v = sim.bar0_value & 0xFFFFFFF0u;
        break;
    case 0x14:  /* BAR1: unimplemented */
        v = 0;
        break;
    case 0x2C:  /* subsystem vendor / device */
        v = SIM_PCI_VENDOR_ID;
        break;
    default:
        v = 0;
        break;
    }

    *out = v;
    return 1;
}

int nvidia_sim_pci_write(uint8_t bus, uint8_t slot, uint8_t func,
                         uint8_t offset, uint32_t val) {
    if (!nvidia_sim_owns(bus, slot, func))
        return 0;

    switch (offset & 0xFCu) {
    case 0x04:
        sim.command = val & 0xFFFFu;
        break;
    case 0x10:
        if (val == 0xFFFFFFFFu) {
            sim.bar0_sizing = 1;
        } else {
            sim.bar0_value = val & 0xFFFFFFF0u;
            sim.bar0_sizing = 0;
        }
        break;
    default:
        /* Swallow every other write.  It must never reach a real device that
         * might share the BDF on physical hardware. */
        break;
    }
    return 1;
}

int nvidia_sim_read32(uint64_t bar, uint32_t off, uint32_t *out) {
    uint32_t v = 0;

    if (!out || !sim.enabled || bar != (uint64_t)NVIDIA_SIM_BAR0)
        return 0;

    switch (off) {
    case SIM_PMC_BOOT_0:
        v = sim.boot0;
        break;
    case SIM_PMC_BOOT_42:
        v = sim.boot42;
        break;
    case SIM_PFB_FBPA_CSTATUS:
        v = sim.vram_mb;
        break;
    case SIM_PFB_LOCAL_MEMORY_RANGE:
        v = sim_usable_raw(sim.vram_mb);
        break;
    case SIM_PFB_AMPERE_SIZE:
        v = sim.vram_mb & 0x000FFFFFu;
        break;
    default:
        /* Every other BAR0 offset reads as zero instead of falling through to
         * a page table mapping of NVIDIA_SIM_BAR0, which is not real memory. */
        v = 0;
        break;
    }

    *out = v;
    return 1;
}
