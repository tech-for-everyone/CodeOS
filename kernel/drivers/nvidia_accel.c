/*
 * NVIDIA acceleration state (see nvidia_accel.h).
 *
 * Detection order mirrors the driver: the PCI identity comes from nvidia.c,
 * the MMU capability table from nvidia_encode.c, and the GSP container from
 * the mounted filesystem.  Each stage is reported separately so "no GPU",
 * "GPU but no firmware" and "firmware validated, engines not booted" cannot
 * be mistaken for one another.
 */
#include "nvidia_accel.h"
#include "nvidia_encode.h"
#include "nvidia_firmware.h"
#include "../kernel/ext2.h"
#include "../kernel/fs.h"
#include "../kernel/kprintf.h"
#include "../kernel/string.h"

/* The vendored driver is 580.178.04; its containers carry that string. */
#define NVIDIA_EXPECTED_FW_VERSION "580.178.04"

/* Section tables are a few KiB.  These caps keep a malformed header from
 * turning into an unbounded read. */
#define NVIDIA_FW_TABLE_MAX 16384u

static uint8_t fw_shdrs[NVIDIA_FW_TABLE_MAX];
static uint8_t fw_shstr[NVIDIA_FW_TABLE_MAX];

static nvidia_accel_status_t accel;
static int accel_done;
static int accel_boot_done;

static void set_detail(nvidia_accel_status_t *s, const char *text) {
    size_t i = 0;

    if (!s)
        return;
    if (text) {
        while (text[i] && i + 1 < sizeof(s->detail)) {
            s->detail[i] = text[i];
            i++;
        }
    }
    s->detail[i] = 0;
}

const char *nvidia_accel_state_name(nvidia_accel_state_t state) {
    switch (state) {
    case NVIDIA_ACCEL_NONE:            return "no-gpu";
    case NVIDIA_ACCEL_UNSUPPORTED:     return "unsupported";
    case NVIDIA_ACCEL_NEEDS_FIRMWARE:  return "firmware-missing";
    case NVIDIA_ACCEL_FIRMWARE_BAD:    return "firmware-invalid";
    case NVIDIA_ACCEL_PREPARED:        return "prepared";
    default:                           return "unknown";
    }
}

/* `fs_read_at` covers the in-memory layer; the ext2 volume covers the disk.
 * Firmware is far larger than FS_CONTENT_MAX, so every read is positional. */
static int fw_read_at(const char *path, uint32_t off, void *buf, uint32_t max) {
    int n = -1;

    if (ext2_mounted())
        n = ext2_read_file_at(path, (int)off, buf, (int)max);
    if (n < 0)
        n = fs_read_at(path, (int)off, buf, (int)max);
    return n;
}

/* `fs_path_info` only consults the initramfs node table, so a firmware file
 * that lives on the mounted volume would otherwise look absent.  Check the
 * volume first, then fall back to the base layer. */
static int fw_path_info(const char *path, int *size, int *is_dir) {
    if (ext2_mounted()) {
        ext2_dirent_t ent;

        if (ext2_find(path, &ent) == 0 && ent.valid) {
            if (size)
                *size = ent.size;
            if (is_dir)
                *is_dir = ent.is_dir;
            return 0;
        }
    }
    return fs_path_info(path, size, is_dir);
}

static void accel_probe_firmware(nvidia_accel_status_t *s) {
    nvidia_fw_layout_t layout;
    uint8_t header[64];
    uint64_t shoff;
    uint16_t shentsize, shnum, shstrndx, machine;
    uint8_t elf_class, le;
    uint32_t table_bytes, shstr_size;
    char path[FS_PATH_MAX];
    int size = 0, is_dir = 0, rc;

    if (!s || !s->firmware_path) {
        if (s) {
            s->state = NVIDIA_ACCEL_UNSUPPORTED;
            set_detail(s, "family has no GSP-RM path in 580.178.04");
        }
        return;
    }

    if (s->firmware_path[0] == '/')
        snprintf(path, sizeof(path), "%s", s->firmware_path);
    else
        snprintf(path, sizeof(path), "/%s", s->firmware_path);

    if (fw_path_info(path, &size, &is_dir) < 0 || size <= 0 || is_dir) {
        s->state = NVIDIA_ACCEL_NEEDS_FIRMWARE;
        set_detail(s, "GSP-RM container not present");
        return;
    }
    s->firmware_file_bytes = (uint64_t)size;

    if (fw_read_at(path, 0, header, sizeof(header)) != (int)sizeof(header)) {
        s->state = NVIDIA_ACCEL_FIRMWARE_BAD;
        set_detail(s, "cannot read container header");
        return;
    }

    rc = nvidia_fw_header(header, sizeof(header), &shoff, &shentsize, &shnum,
                          &shstrndx, &machine, &elf_class, &le);
    if (rc != NVIDIA_FW_OK) {
        s->state = NVIDIA_ACCEL_FIRMWARE_BAD;
        set_detail(s, nvidia_fw_error_string(rc));
        return;
    }

    if (shnum == 0 || shentsize < 64u || shoff > (uint64_t)size ||
        (uint64_t)shnum * shentsize > (uint64_t)size - shoff ||
        (uint64_t)shnum * shentsize > NVIDIA_FW_TABLE_MAX ||
        shstrndx >= shnum) {
        s->state = NVIDIA_ACCEL_FIRMWARE_BAD;
        set_detail(s, "bad section table bounds");
        return;
    }

    table_bytes = (uint32_t)shnum * shentsize;
    if (fw_read_at(path, (uint32_t)shoff, fw_shdrs, table_bytes) !=
        (int)table_bytes) {
        s->state = NVIDIA_ACCEL_FIRMWARE_BAD;
        set_detail(s, "cannot read section headers");
        return;
    }

    {
        uint8_t *sh = fw_shdrs + (size_t)shstrndx * shentsize;
        uint32_t str_off = (uint32_t)((uint32_t)sh[24] |
                                      ((uint32_t)sh[25] << 8) |
                                      ((uint32_t)sh[26] << 16) |
                                      ((uint32_t)sh[27] << 24));
        uint32_t str_size = (uint32_t)((uint32_t)sh[32] |
                                       ((uint32_t)sh[33] << 8) |
                                       ((uint32_t)sh[34] << 16) |
                                       ((uint32_t)sh[35] << 24));

        /* The section-name table lives in the low 32 bits of sh_offset for
         * any real container; reject anything larger rather than truncate. */
        if ((uint64_t)str_off + str_size > (uint64_t)size ||
            str_size == 0 || str_size > NVIDIA_FW_TABLE_MAX) {
            s->state = NVIDIA_ACCEL_FIRMWARE_BAD;
            set_detail(s, "bad section-name table");
            return;
        }
        shstr_size = str_size;
        if (fw_read_at(path, str_off, fw_shstr, shstr_size) !=
            (int)shstr_size) {
            s->state = NVIDIA_ACCEL_FIRMWARE_BAD;
            set_detail(s, "cannot read section names");
            return;
        }
    }

    rc = nvidia_fw_layout_tables(fw_shdrs, table_bytes, shnum, shentsize,
                                 fw_shstr, shstr_size, (uint64_t)size,
                                 &layout);
    if (rc != NVIDIA_FW_OK) {
        s->state = NVIDIA_ACCEL_FIRMWARE_BAD;
        set_detail(s, nvidia_fw_error_string(rc));
        return;
    }

    s->fwimage_offset = layout.image_offset;
    s->fwimage_size = layout.image_size;

    if (layout.version_size > sizeof(s->firmware_version)) {
        s->state = NVIDIA_ACCEL_FIRMWARE_BAD;
        set_detail(s, "version string too long");
        return;
    }
    {
        uint8_t version[32];

        if (layout.version_size > sizeof(version) ||
            fw_read_at(path, layout.version_offset, version,
                       layout.version_size) != (int)layout.version_size) {
            s->state = NVIDIA_ACCEL_FIRMWARE_BAD;
            set_detail(s, "cannot read .fwversion");
            return;
        }
        rc = nvidia_fw_version_copy(version, layout.version_size,
                                    s->firmware_version);
        if (rc != NVIDIA_FW_OK) {
            s->state = NVIDIA_ACCEL_FIRMWARE_BAD;
            set_detail(s, nvidia_fw_error_string(rc));
            return;
        }
    }

    if (!nvidia_fw_version_matches(s->firmware_version,
                                   NVIDIA_EXPECTED_FW_VERSION)) {
        s->state = NVIDIA_ACCEL_FIRMWARE_BAD;
        set_detail(s, "container is not the 580.178.04 release");
        return;
    }

    s->state = NVIDIA_ACCEL_PREPARED;
    set_detail(s, "container validated; GSP boot not performed");
}

nvidia_accel_state_t nvidia_accel_refresh(void) {
    nvidia_gpu_info_t info;
    nvidia_mmu_caps_t caps;
    int have_hw;

    memset(&accel, 0, sizeof(accel));
    accel.state = NVIDIA_ACCEL_NONE;
    accel.family = NVIDIA_FAMILY_UNKNOWN;
    set_detail(&accel, "no NVIDIA display controller");

    have_hw = nvidia_last_info(&info);
    if (!have_hw)
        have_hw = nvidia_probe(&info);
    if (!have_hw) {
        accel_done = 1;
        return accel.state;
    }

    accel.family = info.family;
    accel.vram_bytes = info.vram_bytes;
    accel.simulated = info.simulated;
    accel.firmware_path = nvidia_gsp_firmware_path(info.family);

    if (!info.regs_ok) {
        accel.state = NVIDIA_ACCEL_UNSUPPORTED;
        set_detail(&accel, "BAR0 not readable; family unknown");
        accel_done = 1;
        return accel.state;
    }

    if (nvidia_mmu_caps(info.family, &caps) == NVIDIA_MMU_OK) {
        accel.mmu_format = caps.format;
        accel.va_bits = caps.va_bits;
        accel.mmu_supported = 1;
    }

    accel_probe_firmware(&accel);
    accel.engines_started = 0;
    accel_done = 1;
    return accel.state;
}

void nvidia_accel_boot(void) {
    if (accel_boot_done)
        return;
    accel_boot_done = 1;
    (void)nvidia_accel_refresh();

    /* Stay quiet on machines with no NVIDIA controller; a real GPU is worth
     * one block in the boot log so the firmware state is not a mystery. */
    if (accel.state != NVIDIA_ACCEL_NONE)
        nvidia_accel_print();
}

const nvidia_accel_status_t *nvidia_accel_status(void) {
    if (!accel_done)
        (void)nvidia_accel_refresh();
    return &accel;
}

int nvidia_accel_ready(void) {
    const nvidia_accel_status_t *s = nvidia_accel_status();

    return s->state == NVIDIA_ACCEL_PREPARED && s->engines_started;
}

void nvidia_accel_print(void) {
    const nvidia_accel_status_t *s = nvidia_accel_status();

    kprintf("  accel: %s", nvidia_accel_state_name(s->state));
    if (s->mmu_supported)
        kprintf(" mmu=fmt%u/%u-bit", s->mmu_format, s->va_bits);
    else
        kprintf(" mmu=unavailable");
    if (s->vram_bytes)
        kprintf(" vram=%llu MB", (unsigned long long)(s->vram_bytes >> 20));
    if (s->simulated)
        kprintf(" simulated=yes");
    kprintf("\n");

    if (s->firmware_path) {
        kprintf("  firmware: %s", s->firmware_path);
        if (s->firmware_file_bytes)
            kprintf(" %llu KB", (unsigned long long)
                    (s->firmware_file_bytes >> 10));
        if (s->firmware_version[0])
            kprintf(" version=%s", s->firmware_version);
        else
            kprintf(" version=unknown");
        kprintf("\n");
    }

    if (s->detail[0])
        kprintf("  accel detail: %s\n", s->detail);

    kprintf("  engines: %s\n", s->engines_started
            ? "started" : "not started (GSP boot + hardware required)");
}
