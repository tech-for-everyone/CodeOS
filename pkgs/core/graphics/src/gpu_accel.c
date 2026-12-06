/*
 * Acceleration capability reporting (see gpu_accel.h).
 *
 * This file is the bridge between the generic display backend and the
 * NVIDIA driver.  It deliberately contains no drawing code: the existing
 * compositor writes the framebuffer directly, and a second blitter would be
 * a behaviour change with no working hardware to validate it.  What it does
 * provide is one place a caller can ask "is this machine being drawn by the
 * CPU or by a GPU engine?" and get an answer that cannot overstate things.
 */
#include "gpu_accel.h"
#include "gpu.h"
#include "nvidia_accel.h"
#include "kprintf.h"

static gpu_accel_backend_t accel_backend = GPU_ACCEL_BACKEND_NONE;

void gpu_accel_init(void) {
    accel_backend = gpu_active_backend() == GPU_BACKEND_NONE
                        ? GPU_ACCEL_BACKEND_NONE
                        : GPU_ACCEL_BACKEND_SOFTWARE;
}

int gpu_accel_available(void) {
    return accel_backend != GPU_ACCEL_BACKEND_NONE;
}

int gpu_accel_hardware_ready(void) {
    return nvidia_accel_ready();
}

const char *gpu_accel_backend_name(void) {
    switch (accel_backend) {
    case GPU_ACCEL_BACKEND_NVIDIA:   return "nvidia";
    case GPU_ACCEL_BACKEND_SOFTWARE: return "software";
    default:                         return "none";
    }
}

const gpu_accel_info_t *gpu_accel_info(void) {
    static gpu_accel_info_t info;
    const nvidia_accel_status_t *nv = nvidia_accel_status();
    uint32_t i;

    info.hardware_present = nv->state != NVIDIA_ACCEL_NONE;
    info.hardware_ready = nvidia_accel_ready();

    /* The engine only becomes the active renderer when it actually started.
     * Until then the CPU still owns the framebuffer, whatever hardware is
     * sitting on the PCI bus. */
    if (info.hardware_ready)
        accel_backend = GPU_ACCEL_BACKEND_NVIDIA;

    info.backend = accel_backend;
    info.backend_name = gpu_accel_backend_name();
    info.provider = info.hardware_present ? "nvidia" : "";
    info.detail = nvidia_accel_state_name(nv->state);
    info.mmu_format = nv->mmu_format;
    info.va_bits = nv->va_bits;
    info.vram_bytes = nv->vram_bytes;
    info.firmware_path = nv->firmware_path;

    for (i = 0; i + 1 < sizeof(info.firmware_version) &&
                nv->firmware_version[i]; i++)
        info.firmware_version[i] = nv->firmware_version[i];
    info.firmware_version[i] = 0;

    return &info;
}

void gpu_accel_print(void) {
    const gpu_accel_info_t *info = gpu_accel_info();

    kprintf("GPU acceleration: %s (%s)\n", info->backend_name,
            gpu_backend_name());
    if (!info->hardware_present) {
        kprintf("  hardware: no NVIDIA display controller\n");
        return;
    }

    kprintf("  hardware: %s state=%s ready=%s\n",
            info->provider[0] ? info->provider : "unknown", info->detail,
            info->hardware_ready ? "yes" : "no");

    if (info->mmu_format)
        kprintf("  mmu: format %u, %u-bit VA, vram=%llu MB\n",
                info->mmu_format, info->va_bits,
                (unsigned long long)(info->vram_bytes >> 20));
    else
        kprintf("  mmu: unavailable for this family\n");

    if (info->firmware_path) {
        kprintf("  firmware: %s", info->firmware_path);
        if (info->firmware_version[0])
            kprintf(" %s", info->firmware_version);
        kprintf("\n");
    }

    if (!info->hardware_ready)
        kprintf("  rendering: software (GPU engine not started)\n");
}
