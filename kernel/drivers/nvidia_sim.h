#ifndef NVIDIA_SIM_H
#define NVIDIA_SIM_H

#include "types.h"
#include "nvidia.h"

/*
 * Test-only synthetic NVIDIA device.
 *
 * QEMU has no NVIDIA display-controller emulation, so the real probe path
 * cannot be exercised in a VM.  When `nvidia.sim` is present on the kernel
 * command line this module installs two narrow overlays:
 *
 *   - a PCI config-space overlay for one otherwise-unused BDF, so
 *     `pci_scan()`, `devices` and the NVIDIA probe see a display controller;
 *   - a BAR0 register overlay for the identity/VRAM registers nvidia.c reads.
 *
 * Nothing else is simulated.  There is no MMIO, no DMA, no bus-master bit and
 * no engine programming: nvidia_read32() answers from a table before any page
 * is mapped, so the simulated BAR0 address is never dereferenced.  The
 * acceleration module still reports `engines_started == 0`, and with no GSP
 * container on disk it still stops at `firmware-missing`.
 *
 * This is a diagnostic facility for the driver path, not a GPU.
 */

/* Slot reserved for the overlay.  Bus 0, function 0; the config overlay only
 * claims it while the boot flag is set. */
#define NVIDIA_SIM_BUS   0u
#define NVIDIA_SIM_SLOT  0x1Eu
#define NVIDIA_SIM_FUNC  0u

/* Fake BAR0.  Chosen inside the 32-bit MMIO window so a real 64-bit BAR
 * sizing path is not exercised, and so the address is recognisable in logs. */
#define NVIDIA_SIM_BAR0      0xE0000000u
#define NVIDIA_SIM_BAR0_SIZE (16u * 1024u * 1024u)

/* Parse `nvidia.sim` / `nvidia.sim=<preset>` from the command line.
 * Presets: ampere (default), turing, pascal, ada, hopper, blackwell.
 * Returns 1 when simulation is enabled.  Safe to call once, early in boot. */
int nvidia_sim_init_from_cmdline(const char *cmdline);

/* True when the overlay is enabled and installed. */
int nvidia_sim_enabled(void);

/* Product name of the selected preset, from the generated ID table, or NULL
 * when simulation is disabled. */
const char *nvidia_sim_label(void);

/* True when this BDF belongs to the simulated device. */
int nvidia_sim_owns(uint8_t bus, uint8_t slot, uint8_t func);

/* PCI config-space overlay callbacks.  Return 1 when the access was handled
 * and 0 when it should fall through to the real PCI bus. */
int nvidia_sim_pci_read(uint8_t bus, uint8_t slot, uint8_t func,
                        uint8_t offset, uint32_t *out);
int nvidia_sim_pci_write(uint8_t bus, uint8_t slot, uint8_t func,
                         uint8_t offset, uint32_t val);

/* Synthetic BAR0 read for PMC_BOOT_0/42 and the PFB sizing registers.
 * Returns 1 (and writes *out) for any offset in the simulated BAR0, so the
 * caller never maps or dereferences the fake physical address.  Returns 0 for
 * every other BAR. */
int nvidia_sim_read32(uint64_t bar, uint32_t off, uint32_t *out);

#endif /* NVIDIA_SIM_H */
