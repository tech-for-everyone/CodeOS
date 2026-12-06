#ifndef NVIDIA_ACCEL_H
#define NVIDIA_ACCEL_H

#include "types.h"
#include "nvidia.h"
#include "nvidia_firmware.h"

/*
 * NVIDIA acceleration gate.
 *
 * The encoders in nvidia_encode.c can describe GPU page tables, VRAM ranges
 * and Copy-Engine command streams.  Turning those descriptions into live
 * acceleration additionally needs:
 *
 *   1. the GSP-RM firmware container for this GPU family, and
 *   2. the GSP boot / falcon handshake, which authenticates that firmware
 *      and is only implementable against real silicon.
 *
 * This module resolves (1), validates the container layout, and reports
 * exactly how far it got.  It never claims the engines are running: that
 * requires an authenticated GSP boot which this kernel does not perform.
 * Code that asks `nvidia_accel_ready()` therefore gets a truthful `0` even
 * when `nvidia_accel_status()->state` is `PREPARED`.
 *
 * The parser and encoders themselves are host-testable; the firmware file
 * lookup is not, and degrades to NEEDS_FIRMWARE on a machine with no GPU,
 * no filesystem, or no `nvidia/` directory.
 */

typedef enum {
    NVIDIA_ACCEL_NONE = 0,        /* no NVIDIA display controller          */
    NVIDIA_ACCEL_UNSUPPORTED,     /* family has no GSP path in this tree   */
    NVIDIA_ACCEL_NEEDS_FIRMWARE,  /* GPU found, container absent           */
    NVIDIA_ACCEL_FIRMWARE_BAD,    /* container present but unusable        */
    NVIDIA_ACCEL_PREPARED,        /* container validated; engines not up   */
} nvidia_accel_state_t;

typedef struct {
    nvidia_accel_state_t state;
    nvidia_arch_family_t family;
    uint8_t  mmu_format;          /* 0 when the family is unsupported      */
    uint8_t  va_bits;
    int      mmu_supported;
    uint64_t vram_bytes;

    const char *firmware_path;    /* family's expected container, or NULL  */
    uint64_t firmware_file_bytes;
    char     firmware_version[NVIDIA_FW_VERSION_MAX];
    uint64_t fwimage_offset;
    uint64_t fwimage_size;

    int      engines_started;     /* always 0: no GSP boot in this kernel  */
    uint8_t  simulated;           /* 1 when the GPU identity is synthetic */
    char     detail[64];          /* human-readable reason for the state   */
} nvidia_accel_status_t;

/* Resolve the firmware now that the filesystem is mounted.  Safe to call
 * more than once and safe with no NVIDIA hardware. */
void nvidia_accel_boot(void);

/* Re-run detection.  Returns the resulting state. */
nvidia_accel_state_t nvidia_accel_refresh(void);

/* Last computed status; never NULL. */
const nvidia_accel_status_t *nvidia_accel_status(void);

/* True only when both the foundation and a live engine bring-up are done.
 * This kernel never performs the latter, so it currently always returns 0. */
int nvidia_accel_ready(void);

const char *nvidia_accel_state_name(nvidia_accel_state_t state);
void nvidia_accel_print(void);

#endif /* NVIDIA_ACCEL_H */
