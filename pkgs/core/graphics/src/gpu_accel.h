#ifndef GPU_ACCEL_H
#define GPU_ACCEL_H

#include "types.h"

/*
 * A small capability layer above gpu.c.
 *
 * "Backend" is the display path (Limine GOP, virtio-gpu, ...).  "Acceleration"
 * is whether a renderer can drive the GPU itself.  They are deliberately not
 * the same enum: a Limine framebuffer is a perfectly good display with no
 * acceleration at all, and an NVIDIA controller can be present while its
 * engine is not bootable.
 *
 * gpu_accel currently reports a software renderer plus the NVIDIA
 * foundation state.  It never claims a hardware renderer is active unless
 * nvidia_accel says an engine was actually started, which this kernel does
 * not do (the GSP boot protocol needs real firmware and hardware).
 */

typedef enum {
    GPU_ACCEL_BACKEND_NONE = 0,
    GPU_ACCEL_BACKEND_SOFTWARE,   /* CPU writes the framebuffer            */
    GPU_ACCEL_BACKEND_NVIDIA,     /* NVIDIA engine is live                 */
} gpu_accel_backend_t;

typedef struct {
    gpu_accel_backend_t backend;
    const char *backend_name;

    int hardware_present;         /* an NVIDIA display controller exists   */
    int hardware_ready;           /* engine started and usable             */
    const char *provider;         /* "nvidia" or ""                        */
    const char *detail;           /* short state string                    */
    uint32_t mmu_format;
    uint32_t va_bits;
    uint64_t vram_bytes;
    const char *firmware_path;
    char firmware_version[32];
} gpu_accel_info_t;

/* Register with the display layer.  Safe before the filesystem is up; it
 * only classifies the display backend. */
void gpu_accel_init(void);

/* Fill in the current capability view.  Call after the filesystem is up if
 * you want NVIDIA firmware detail; the display backend half is always safe. */
const gpu_accel_info_t *gpu_accel_info(void);

int gpu_accel_available(void);
int gpu_accel_hardware_ready(void);
const char *gpu_accel_backend_name(void);
void gpu_accel_print(void);

#endif /* GPU_ACCEL_H */
