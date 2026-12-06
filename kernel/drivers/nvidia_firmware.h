#ifndef NVIDIA_FIRMWARE_H
#define NVIDIA_FIRMWARE_H

#include "types.h"

/*
 * GSP-RM firmware container parsing.
 *
 * NVIDIA ships GSP-RM as an ELF64 container (`gsp_tu10x.bin`,
 * `gsp_ga10x.bin`).  The sections that matter are:
 *
 *   .fwversion   ASCII driver version, e.g. "580.178.04"
 *   .fwimage     the packed RM image handed to the GSP falcon
 *
 * Two entry points exist because the container is tens of MiB while a file
 * read in this kernel returns at most FS_CONTENT_MAX (64 KiB):
 *
 *   nvidia_fw_layout_tables()  parses only the section-header table and the
 *                              section-name table.  The caller reads those
 *                              two small pieces out of the file and streams
 *                              `.fwimage` by offset.
 *   nvidia_fw_parse()          parses a fully contiguous buffer.  The host
 *                              test uses this against synthetic containers.
 *
 * Parsing is *not* authentication.  A container that parses is merely
 * well-formed; the hardware still has to verify the signature during the
 * GSP boot protocol.  Do not treat a valid layout as "safe to execute".
 */

#define NVIDIA_FW_VERSION_MAX 32

typedef struct {
    uint32_t version_offset; /* file offset of .fwversion                  */
    uint32_t version_size;   /* bytes, including the terminating NUL       */
    uint64_t image_offset;   /* file offset of .fwimage                    */
    uint64_t image_size;     /* bytes in .fwimage                          */
    uint32_t section_count;
    uint16_t machine;
    uint8_t  elf_class;
    uint8_t  little_endian;
} nvidia_fw_layout_t;

typedef struct {
    char     version[NVIDIA_FW_VERSION_MAX];
    uint64_t image_offset;
    uint64_t image_size;
    uint32_t section_count;
    uint16_t machine;
    uint8_t  elf_class;
    uint8_t  little_endian;
} nvidia_fw_image_t;

typedef enum {
    NVIDIA_FW_OK = 0,
    NVIDIA_FW_ERR_SHORT      = -1,
    NVIDIA_FW_ERR_MAGIC      = -2,
    NVIDIA_FW_ERR_CLASS      = -3,
    NVIDIA_FW_ERR_ENDIAN     = -4,
    NVIDIA_FW_ERR_SECTIONS   = -5,
    NVIDIA_FW_ERR_NO_VERSION = -6,
    NVIDIA_FW_ERR_NO_IMAGE   = -7,
    NVIDIA_FW_ERR_VERSION    = -8,
} nvidia_fw_err_t;

/* Parse section headers + the section-name table, without needing the
 * payloads in memory.
 *
 *   shdrs     `shnum * shentsize` bytes copied from `e_shoff`
 *   shstr     the section-header string table (`shstrndx` section)
 *   file_len  total container size, used to bound payload offsets
 */
int nvidia_fw_layout_tables(const uint8_t *shdrs, size_t shdrs_len,
                            uint16_t shnum, uint16_t shentsize,
                            const uint8_t *shstr, size_t shstr_len,
                            uint64_t file_len, nvidia_fw_layout_t *out);

/* Validate the ELF header fields the layout needs and return the table
 * geometry.  Any pointer may be NULL except `header`. */
int nvidia_fw_header(const uint8_t *header, size_t header_len,
                     uint64_t *shoff, uint16_t *shentsize, uint16_t *shnum,
                     uint16_t *shstrndx, uint16_t *machine,
                     uint8_t *elf_class, uint8_t *little_endian);

/* Parse a fully contiguous ELF64 container. */
int nvidia_fw_parse(const void *data, size_t len, nvidia_fw_image_t *out);

/* Fill the version string from raw section bytes and validate it. */
int nvidia_fw_version_copy(const uint8_t *data, size_t len, char *out);
int nvidia_fw_version_valid(const char *version);
int nvidia_fw_version_matches(const char *version, const char *expected);

const char *nvidia_fw_error_string(int err);

#endif /* NVIDIA_FIRMWARE_H */
