/*
 * Pure GSP-RM container parser (see nvidia_firmware.h).
 *
 * The container is a normal ELF64 file whose section names live in the
 * section-header string table.  Only the ELF header, section headers and
 * that name table are inspected; `.fwimage` is described by offset/size so
 * the caller can stream it without allocating the whole blob.
 */
#include "nvidia_firmware.h"

#define ELF64_HEADER_SIZE 64u
#define ELF64_SECTION_SIZE 64u

#define ELF_CLASS64 2u
#define ELF_DATA_LE 1u
#define ELF_MAGIC0  0x7fu

static uint16_t le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static uint64_t le64(const uint8_t *p) {
    return (uint64_t)le32(p) | ((uint64_t)le32(p + 4) << 32);
}

/* Bounded, NUL-terminated compare against a name inside [base, base+size). */
static int name_equals(const uint8_t *base, size_t size, uint32_t off,
                       const char *want) {
    size_t i = 0;

    if ((size_t)off >= size)
        return 0;

    while (1) {
        if ((size_t)off + i >= size)
            return 0;
        if (base[off + i] == 0)
            break;
        if (want[i] == 0 || base[off + i] != (uint8_t)want[i])
            return 0;
        i++;
    }
    return want[i] == 0;
}

int nvidia_fw_header(const uint8_t *header, size_t header_len,
                     uint64_t *shoff, uint16_t *shentsize, uint16_t *shnum,
                     uint16_t *shstrndx, uint16_t *machine,
                     uint8_t *elf_class, uint8_t *little_endian) {
    if (!header || header_len < ELF64_HEADER_SIZE)
        return NVIDIA_FW_ERR_SHORT;
    if (header[0] != ELF_MAGIC0 || header[1] != 'E' ||
        header[2] != 'L' || header[3] != 'F')
        return NVIDIA_FW_ERR_MAGIC;
    if (header[4] != ELF_CLASS64)
        return NVIDIA_FW_ERR_CLASS;
    if (header[5] != ELF_DATA_LE)
        return NVIDIA_FW_ERR_ENDIAN;

    if (shoff)       *shoff = le64(header + 40);
    if (shentsize)   *shentsize = le16(header + 58);
    if (shnum)       *shnum = le16(header + 60);
    if (shstrndx)    *shstrndx = le16(header + 62);
    if (machine)     *machine = le16(header + 18);
    if (elf_class)   *elf_class = header[4];
    if (little_endian) *little_endian = header[5];
    return NVIDIA_FW_OK;
}

int nvidia_fw_version_copy(const uint8_t *data, size_t len, char *out) {
    size_t i;

    if (!out)
        return NVIDIA_FW_ERR_VERSION;
    out[0] = 0;
    if (!data || len == 0)
        return NVIDIA_FW_ERR_VERSION;
    if (len >= NVIDIA_FW_VERSION_MAX)
        len = NVIDIA_FW_VERSION_MAX - 1u;

    for (i = 0; i < len; i++) {
        char c = (char)data[i];

        if (c == 0)
            break;
        if (c < 0x20 || c > 0x7e)
            return NVIDIA_FW_ERR_VERSION;
        out[i] = c;
    }
    out[i] = 0;
    return nvidia_fw_version_valid(out) ? NVIDIA_FW_OK
                                        : NVIDIA_FW_ERR_VERSION;
}

int nvidia_fw_version_valid(const char *version) {
    int i, digits = 0;

    if (!version || !*version)
        return 0;

    for (i = 0; version[i]; i++) {
        char c = version[i];

        if (i >= NVIDIA_FW_VERSION_MAX - 1)
            return 0;
        if (c >= '0' && c <= '9') {
            digits++;
        } else if (c != '.' && c != '-' && c != '_' && c != '+') {
            return 0;
        }
    }
    return digits >= 2;
}

int nvidia_fw_version_matches(const char *version, const char *expected) {
    int i;

    if (!version || !expected)
        return 0;

    for (i = 0; ; i++) {
        if (version[i] != expected[i])
            return 0;
        if (version[i] == 0)
            return 1;
    }
}

const char *nvidia_fw_error_string(int err) {
    switch (err) {
    case NVIDIA_FW_OK:             return "ok";
    case NVIDIA_FW_ERR_SHORT:      return "truncated container";
    case NVIDIA_FW_ERR_MAGIC:      return "not an ELF container";
    case NVIDIA_FW_ERR_CLASS:      return "not ELF64";
    case NVIDIA_FW_ERR_ENDIAN:     return "not little-endian";
    case NVIDIA_FW_ERR_SECTIONS:   return "bad section table";
    case NVIDIA_FW_ERR_NO_VERSION: return "missing .fwversion";
    case NVIDIA_FW_ERR_NO_IMAGE:   return "missing .fwimage";
    case NVIDIA_FW_ERR_VERSION:    return "invalid .fwversion";
    default:                       return "unknown";
    }
}

int nvidia_fw_layout_tables(const uint8_t *shdrs, size_t shdrs_len,
                            uint16_t shnum, uint16_t shentsize,
                            const uint8_t *shstr, size_t shstr_len,
                            uint64_t file_len, nvidia_fw_layout_t *out) {
    uint32_t i;
    int have_version = 0, have_image = 0;

    if (!out)
        return NVIDIA_FW_ERR_SECTIONS;
    out->version_offset = 0;
    out->version_size = 0;
    out->image_offset = 0;
    out->image_size = 0;
    out->section_count = 0;

    if (!shdrs || !shstr || shnum == 0 || shentsize < ELF64_SECTION_SIZE)
        return NVIDIA_FW_ERR_SECTIONS;
    if ((uint64_t)shnum * shentsize > shdrs_len)
        return NVIDIA_FW_ERR_SECTIONS;

    out->section_count = shnum;

    for (i = 0; i < shnum; i++) {
        const uint8_t *sh = shdrs + (size_t)i * shentsize;
        uint32_t name = le32(sh + 0);
        uint64_t off = le64(sh + 24);
        uint64_t size = le64(sh + 32);

        if (name_equals(shstr, shstr_len, name, ".fwversion")) {
            if (size == 0 || size > 0xffffffffu ||
                off > file_len || size > file_len - off)
                return NVIDIA_FW_ERR_NO_VERSION;
            out->version_offset = (uint32_t)off;
            out->version_size = (uint32_t)size;
            have_version = 1;
        } else if (name_equals(shstr, shstr_len, name, ".fwimage")) {
            if (size == 0 || off > file_len || size > file_len - off)
                return NVIDIA_FW_ERR_NO_IMAGE;
            out->image_offset = off;
            out->image_size = size;
            have_image = 1;
        }
    }

    if (!have_version)
        return NVIDIA_FW_ERR_NO_VERSION;
    if (!have_image)
        return NVIDIA_FW_ERR_NO_IMAGE;
    return NVIDIA_FW_OK;
}

int nvidia_fw_parse(const void *data, size_t len, nvidia_fw_image_t *out) {
    const uint8_t *p = (const uint8_t *)data;
    nvidia_fw_layout_t layout;
    uint64_t shoff;
    uint16_t shentsize, shnum, shstrndx;
    const uint8_t *shstr;
    int rc;

    if (!out)
        return NVIDIA_FW_ERR_SHORT;
    out->version[0] = 0;
    out->image_offset = 0;
    out->image_size = 0;
    out->section_count = 0;
    out->machine = 0;
    out->elf_class = 0;
    out->little_endian = 0;

    rc = nvidia_fw_header(p, len, &shoff, &shentsize, &shnum, &shstrndx,
                          &out->machine, &out->elf_class, &out->little_endian);
    if (rc != NVIDIA_FW_OK)
        return rc;
    if (shnum == 0 || shentsize < ELF64_SECTION_SIZE ||
        shoff > len || (uint64_t)shnum * shentsize > len - shoff ||
        shstrndx >= shnum)
        return NVIDIA_FW_ERR_SECTIONS;
    if (shoff + (uint64_t)(shstrndx + 1u) * shentsize > len)
        return NVIDIA_FW_ERR_SECTIONS;

    {
        const uint8_t *sh = p + shoff + (uint64_t)shstrndx * shentsize;
        uint64_t str_off = le64(sh + 24);
        uint64_t str_size = le64(sh + 32);

        if (str_off > len || str_size > len - str_off)
            return NVIDIA_FW_ERR_SECTIONS;
        shstr = p + str_off;
    }

    rc = nvidia_fw_layout_tables(p + shoff, len - shoff, shnum, shentsize,
                                 shstr, le64(p + shoff +
                                             (uint64_t)shstrndx * shentsize + 32),
                                 len, &layout);
    if (rc != NVIDIA_FW_OK)
        return rc;

    rc = nvidia_fw_version_copy(p + layout.version_offset,
                                layout.version_size, out->version);
    if (rc != NVIDIA_FW_OK)
        return rc;

    out->image_offset = layout.image_offset;
    out->image_size = layout.image_size;
    out->section_count = layout.section_count;
    return NVIDIA_FW_OK;
}
