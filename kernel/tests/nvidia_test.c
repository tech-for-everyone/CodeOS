/* nvidia_test.c — host test for the real NVIDIA identity/VRAM decode.
 *
 * The decode is ported bit-for-bit from the vendored nvdriver tree
 * (`src/nvidia/src/gpu/chip_arch.rs` and `src/nvidia/src/mmu/vram.rs`), so
 * this test pins the arithmetic to values derived from those Rust sources and
 * checks the negative controls that matter on real silicon: all-ones BAR
 * reads, decode-abort sentinels, and impossible VRAM sizes.
 *
 * It also compiles the generated PCI ID table (nvidia_ids.c) produced from the
 * nvdriver product matrix, so a stale or truncated table is caught here.
 *
 * Build and run:
 *   cc -std=c11 -Wall -Wextra -I kernel/drivers -I kernel/kernel \
 *      -o /tmp/nvidia-test kernel/tests/nvidia_test.c \
 *      kernel/drivers/nvidia_decode.c kernel/drivers/nvidia_ids.c
 *   /tmp/nvidia-test
 */
#include <stdio.h>
#include <string.h>

#include "nvidia.h"
#include "nvidia_ids.h"
#include "nvidia_encode.h"
#include "nvidia_firmware.h"
#include "nvidia_sim.h"
#include "../arch/x86_64/pci.h"

/* nvidia_sim.c installs its overlays through this; the host test drives the
 * callbacks directly, so registration is a no-op here. */
void pci_set_overlay(pci_overlay_read_fn read, pci_overlay_write_fn write) {
    (void)read;
    (void)write;
}

static int failures;

#define CHECK(cond, what)                                                      \
    do {                                                                       \
        if (cond) {                                                            \
            printf("ok  : %s\n", what);                                        \
        } else {                                                               \
            printf("FAIL: %s\n", what);                                        \
            failures++;                                                        \
        }                                                                      \
    } while (0)

#define CHECK_EQ(actual, expected, what)                                       \
    do {                                                                       \
        unsigned long long a_ = (unsigned long long)(actual);                  \
        unsigned long long e_ = (unsigned long long)(expected);                \
        if (a_ == e_) {                                                        \
            printf("ok  : %s\n", what);                                        \
        } else {                                                               \
            printf("FAIL: %s (got 0x%llx, want 0x%llx)\n",                    \
                   what, a_, e_);                                              \
            failures++;                                                        \
        }                                                                      \
    } while (0)

static void test_boot_decode(void) {
    nvidia_boot_id_t id;

    /* Arch 0x14 (Volta), major 2, minor 3, minor ext 1. */
    memset(&id, 0, sizeof(id));
    nvidia_decode_boot_id(0x14000012u, 0x14023100u, &id);

    CHECK_EQ(id.architecture, 0x140, "decode: boot42 arch field");
    CHECK_EQ(id.implementation, 0x0, "decode: boot42 implementation");
    CHECK_EQ(id.chip_id, 0x140, "decode: boot42 chip id");
    CHECK_EQ(id.major_rev, 0x2, "decode: boot42 major revision");
    CHECK_EQ(id.minor_rev, 0x3, "decode: boot42 minor revision");
    CHECK_EQ(id.minor_ext_rev, 0x1, "decode: boot42 minor ext revision");
    CHECK_EQ(id.boot0_arch, 0x140, "decode: boot0 legacy arch field");
    CHECK_EQ(id.boot0_major, 0x1, "decode: boot0 major revision");
    CHECK_EQ(id.boot0_minor, 0x2, "decode: boot0 minor revision");

    /* The sixth arch bit comes from boot0 bit 8, not the low nibble. */
    memset(&id, 0, sizeof(id));
    nvidia_decode_boot_id(0x00000100u, 0, &id);
    CHECK_EQ(id.boot0_arch, 0x20 << 4, "decode: boot0 arch bit 5 path");

    /* NULL output must be ignored rather than faulting. */
    nvidia_decode_boot_id(0x14000012u, 0x14023100u, 0);
    CHECK(1, "decode: NULL output is ignored");
}

static void test_family_map(void) {
    CHECK(nvidia_arch_family(0x11) == NVIDIA_FAMILY_MAXWELL1, "family: 0x11 Maxwell 1");
    CHECK(nvidia_arch_family(0x12) == NVIDIA_FAMILY_MAXWELL2, "family: 0x12 Maxwell 2");
    CHECK(nvidia_arch_family(0x13) == NVIDIA_FAMILY_PASCAL, "family: 0x13 Pascal");
    CHECK(nvidia_arch_family(0x14) == NVIDIA_FAMILY_VOLTA, "family: 0x14 Volta");
    CHECK(nvidia_arch_family(0x15) == NVIDIA_FAMILY_VOLTA, "family: 0x15 Volta");
    CHECK(nvidia_arch_family(0x16) == NVIDIA_FAMILY_TURING, "family: 0x16 Turing");
    CHECK(nvidia_arch_family(0x17) == NVIDIA_FAMILY_AMPERE, "family: 0x17 Ampere");
    CHECK(nvidia_arch_family(0x18) == NVIDIA_FAMILY_HOPPER, "family: 0x18 Hopper");
    CHECK(nvidia_arch_family(0x19) == NVIDIA_FAMILY_ADA, "family: 0x19 Ada");
    CHECK(nvidia_arch_family(0x1A) == NVIDIA_FAMILY_BLACKWELL1, "family: 0x1a Blackwell 1");
    CHECK(nvidia_arch_family(0x1B) == NVIDIA_FAMILY_BLACKWELL2, "family: 0x1b Blackwell 2");
    CHECK(nvidia_arch_family(0x1C) == NVIDIA_FAMILY_RUBIN, "family: 0x1c Rubin");
    CHECK(nvidia_arch_family(0x00) == NVIDIA_FAMILY_UNKNOWN, "family: 0x00 unknown");
    CHECK(nvidia_arch_family(0x3F) == NVIDIA_FAMILY_UNKNOWN, "family: 0x3f unknown");

    CHECK(strcmp(nvidia_arch_family_name(NVIDIA_FAMILY_UNKNOWN), "unknown") == 0,
          "family name: unknown is never NULL");
    CHECK(strcmp(nvidia_arch_family_name(NVIDIA_FAMILY_ADA), "Ada") == 0,
          "family name: Ada");
    CHECK(strcmp(nvidia_arch_family_name(NVIDIA_FAMILY_BLACKWELL2), "Blackwell 2") == 0,
          "family name: Blackwell 2");
}

static void test_usable_bytes(void) {
    /* count=32 at exponent 21 => 32 << 21 = 64 MiB. */
    CHECK_EQ(nvidia_vram_usable_bytes((32u << 4) | 1u), 64ull << 20,
             "vram: 64 MiB bitfield");
    /* count=32 at exponent 22 => 128 MiB. */
    CHECK_EQ(nvidia_vram_usable_bytes((32u << 4) | 2u), 128ull << 20,
             "vram: 128 MiB bitfield");
    /* ECC bit 30 removes one sixteenth. */
    CHECK_EQ(nvidia_vram_usable_bytes((32u << 4) | 1u | (1u << 30)),
             (64ull << 20) / 16ull * 15ull,
             "vram: ECC bit removes 1/16");
    /* The count field is six bits; a set bit above it is ignored. */
    CHECK_EQ(nvidia_vram_usable_bytes((32u << 4) | 1u | (1u << 10)),
             64ull << 20,
             "vram: bits above count are ignored");
}

static void test_vram_validity(void) {
    CHECK(!nvidia_vram_raw_valid(0), "vram valid: zero is invalid");
    CHECK(!nvidia_vram_raw_valid(0xffffffffu), "vram valid: all-ones is invalid");
    CHECK(!nvidia_vram_raw_valid(0xbad00000u), "vram valid: 0xbad sentinel is invalid");
    CHECK(nvidia_vram_raw_valid(0x00000001u), "vram valid: ordinary value is valid");
}

static void test_vram_selection(void) {
    nvidia_vram_regs_t regs;
    uint64_t bytes = 0;

    /* Maxwell prefers the FBPA MiB register. */
    memset(&regs, 0, sizeof(regs));
    regs.have_maxwell = 1;
    regs.maxwell_status = 4096;                /* 4 GiB */
    CHECK(nvidia_vram_bytes(NVIDIA_FAMILY_MAXWELL2, &regs, &bytes) == 1,
          "vram: Maxwell FBPA accepted");
    CHECK_EQ(bytes, 4ull << 30, "vram: Maxwell FBPA size");

    /* A junk/small Maxwell value falls back to the Pascal-style bitfield. */
    memset(&regs, 0, sizeof(regs));
    regs.have_maxwell = 1;
    regs.maxwell_status = 8;                    /* too small: junk */
    regs.have_usable = 1;
    regs.usable = (32u << 4) | 1u;              /* 64 MiB */
    CHECK(nvidia_vram_bytes(NVIDIA_FAMILY_MAXWELL1, &regs, &bytes) == 1,
          "vram: Maxwell fallback accepted");
    CHECK_EQ(bytes, 64ull << 20, "vram: Maxwell fallback size");

    /* Pascal/Volta/Turing use the usable-bytes bitfield. */
    memset(&regs, 0, sizeof(regs));
    regs.have_usable = 1;
    regs.usable = (48u << 4) | 5u;              /* 48 << 25 = 1.5 GiB */
    CHECK(nvidia_vram_bytes(NVIDIA_FAMILY_PASCAL, &regs, &bytes) == 1,
          "vram: Pascal bitfield accepted");
    CHECK_EQ(bytes, 48ull << 25, "vram: Pascal bitfield size");

    /* Ampere and later use the MiB register. */
    memset(&regs, 0, sizeof(regs));
    regs.have_ampere = 1;
    regs.ampere_size = 8192;                    /* 8 GiB */
    CHECK(nvidia_vram_bytes(NVIDIA_FAMILY_AMPERE, &regs, &bytes) == 1,
          "vram: Ampere MiB register accepted");
    CHECK_EQ(bytes, 8ull << 30, "vram: Ampere MiB size");

    memset(&regs, 0, sizeof(regs));
    regs.have_ampere = 1;
    regs.ampere_size = 24576;                   /* 24 GiB, Ada */
    CHECK(nvidia_vram_bytes(NVIDIA_FAMILY_ADA, &regs, &bytes) == 1,
          "vram: Ada MiB register accepted");
    CHECK_EQ(bytes, 24ull << 30, "vram: Ada MiB size");

    /* Negative controls: no register, wrong register for the family, and
     * impossible sizes must all report "unknown" instead of a fake number. */
    memset(&regs, 0, sizeof(regs));
    CHECK(nvidia_vram_bytes(NVIDIA_FAMILY_PASCAL, &regs, &bytes) == 0,
          "vram: missing register is unknown");

    memset(&regs, 0, sizeof(regs));
    regs.have_ampere = 1;
    regs.ampere_size = 4096;
    CHECK(nvidia_vram_bytes(NVIDIA_FAMILY_PASCAL, &regs, &bytes) == 0,
          "vram: Ampere register ignored on Pascal");

    memset(&regs, 0, sizeof(regs));
    regs.have_ampere = 1;
    regs.ampere_size = 32;                      /* 32 MiB: below the floor */
    CHECK(nvidia_vram_bytes(NVIDIA_FAMILY_AMPERE, &regs, &bytes) == 0,
          "vram: below 64 MiB rejected");

    memset(&regs, 0, sizeof(regs));
    regs.have_ampere = 1;
    regs.ampere_size = 0xffffffffu;             /* all-ones BAR read */
    CHECK(nvidia_vram_bytes(NVIDIA_FAMILY_AMPERE, &regs, &bytes) == 0,
          "vram: all-ones register rejected");

    memset(&regs, 0, sizeof(regs));
    CHECK(nvidia_vram_bytes(NVIDIA_FAMILY_UNKNOWN, &regs, &bytes) == 0,
          "vram: unknown family rejected");
}

static void test_product_ids(void) {
    const char *name;

    CHECK_EQ(nvidia_pci_name_count(), 450,
             "ids: table holds every canonical product id");

    name = nvidia_lookup_device_name(0x1B80);
    CHECK(name && strcmp(name, "NVIDIA GeForce GTX 1080") == 0,
          "ids: 0x1b80 is a GTX 1080");

    name = nvidia_lookup_device_name(0x2684);
    CHECK(name && strcmp(name, "NVIDIA GeForce RTX 4090") == 0,
          "ids: 0x2684 is an RTX 4090");

    name = nvidia_lookup_device_name(0x2F04);
    CHECK(name && strcmp(name, "NVIDIA GeForce RTX 5070") == 0,
          "ids: 0x2f04 is an RTX 5070");

    CHECK(nvidia_lookup_device_name(0x0000) == 0,
          "ids: unknown id returns NULL");
    CHECK(nvidia_lookup_device_name(0xFFFF) == 0,
          "ids: 0xffff returns NULL");
    CHECK(nvidia_lookup_device_name(0x10DE) == 0,
          "ids: vendor id is not a device id");
}

/* ── acceleration encoders ───────────────────────────────────────────────── */

static void test_mmu_caps(void) {
    nvidia_mmu_caps_t caps;

    CHECK(nvidia_mmu_caps(NVIDIA_FAMILY_MAXWELL2, &caps) == NVIDIA_MMU_OK &&
          caps.format == 1 && caps.va_bits == 40 && caps.page_count == 3 &&
          caps.pages[2] == NVIDIA_MMU_PAGE_128K,
          "mmu caps: Maxwell is format 1, 40-bit, 128 KiB max");

    CHECK(nvidia_mmu_caps(NVIDIA_FAMILY_VOLTA, &caps) == NVIDIA_MMU_OK &&
          caps.format == 2 && caps.va_bits == 49 && caps.page_count == 3 &&
          caps.pages[2] == NVIDIA_MMU_PAGE_2M,
          "mmu caps: Volta is format 2, 49-bit, 2 MiB max");

    CHECK(nvidia_mmu_caps(NVIDIA_FAMILY_AMPERE, &caps) == NVIDIA_MMU_OK &&
          caps.format == 2 && caps.page_count == 4 &&
          caps.pages[3] == NVIDIA_MMU_PAGE_512M,
          "mmu caps: Ampere adds the 512 MiB page");

    CHECK(nvidia_mmu_caps(NVIDIA_FAMILY_BLACKWELL2, &caps) == NVIDIA_MMU_OK &&
          caps.format == 3 && caps.page_count == 5 &&
          caps.pages[4] == NVIDIA_MMU_PAGE_256G,
          "mmu caps: Blackwell 2 is format 3, 256 GiB page");

    memset(&caps, 0, sizeof(caps));
    CHECK(nvidia_mmu_caps(NVIDIA_FAMILY_UNKNOWN, &caps) ==
              NVIDIA_MMU_ERR_UNSUPPORTED && caps.format == 0,
          "mmu caps: unknown family is rejected");
}

static void test_pte_encode(void) {
    uint64_t pte = 0;

    /* Format 1 (Maxwell): video 4 KiB cached RW-atomic at 0x1000. */
    CHECK(nvidia_pte_encode(NVIDIA_FAMILY_MAXWELL1, 0x1000,
                            NVIDIA_APERTURE_VIDEO, NVIDIA_PROT_READ_WRITE,
                            1, 0, NVIDIA_MMU_PAGE_4K, &pte) == NVIDIA_MMU_OK,
          "pte: Maxwell video encodes");
    CHECK_EQ(pte, 0x11ull, "pte: Maxwell video bit layout");

    /* Maxwell system-coherent carries the aperture in bits 33:34. */
    CHECK(nvidia_pte_encode(NVIDIA_FAMILY_MAXWELL2, 0x1000,
                            NVIDIA_APERTURE_SYS_COHERENT,
                            NVIDIA_PROT_READ_WRITE, 1, 0,
                            NVIDIA_MMU_PAGE_4K, &pte) == NVIDIA_MMU_OK,
          "pte: Maxwell system encodes");
    CHECK_EQ(pte, 0x400000011ull, "pte: Maxwell system aperture bits");

    /* Format 2 (Volta): no kind tag, atomic flag in bit 7. */
    CHECK(nvidia_pte_encode(NVIDIA_FAMILY_VOLTA, 0x1000,
                            NVIDIA_APERTURE_VIDEO, NVIDIA_PROT_READ_WRITE,
                            1, 0, NVIDIA_MMU_PAGE_4K, &pte) == NVIDIA_MMU_OK,
          "pte: Volta video encodes");
    CHECK_EQ(pte, 0x181ull, "pte: Volta video bit layout");

    CHECK(nvidia_pte_encode(NVIDIA_FAMILY_VOLTA, 0x10000000ull,
                            NVIDIA_APERTURE_SYS_COHERENT,
                            NVIDIA_PROT_READ_WRITE, 1, 0,
                            NVIDIA_MMU_PAGE_4K, &pte) == NVIDIA_MMU_OK,
          "pte: Volta system encodes");
    CHECK_EQ(pte, 0x1000085ull, "pte: Volta system address bits");

    /* Ampere/Ada add the Turing kind tag at bit 56. */
    CHECK(nvidia_pte_encode(NVIDIA_FAMILY_AMPERE, 0x1000,
                            NVIDIA_APERTURE_VIDEO, NVIDIA_PROT_READ_WRITE,
                            1, 0, NVIDIA_MMU_PAGE_4K, &pte) == NVIDIA_MMU_OK,
          "pte: Ampere video encodes");
    CHECK_EQ(pte, 0x0600000000000181ull, "pte: Ampere kind tag");

    CHECK(nvidia_pte_encode(NVIDIA_FAMILY_ADA, 0x1000,
                            NVIDIA_APERTURE_VIDEO, NVIDIA_PROT_READ_WRITE,
                            1, 0, NVIDIA_MMU_PAGE_4K, &pte) == NVIDIA_MMU_OK,
          "pte: Ada reuses the Ampere encoding");
    CHECK_EQ(pte, 0x0600000000000181ull, "pte: Ada kind tag");

    /* Format 3 (Hopper) stores the address verbatim. */
    CHECK(nvidia_pte_encode(NVIDIA_FAMILY_HOPPER, 0x1000,
                            NVIDIA_APERTURE_VIDEO, NVIDIA_PROT_READ_WRITE,
                            1, 0, NVIDIA_MMU_PAGE_4K, &pte) == NVIDIA_MMU_OK,
          "pte: Hopper video encodes");
    CHECK_EQ(pte, 0x1641ull, "pte: Hopper video bit layout");

    CHECK(nvidia_pte_encode(NVIDIA_FAMILY_HOPPER, 0x1000,
                            NVIDIA_APERTURE_SYS_COHERENT,
                            NVIDIA_PROT_READ_WRITE, 1, 0,
                            NVIDIA_MMU_PAGE_4K, &pte) == NVIDIA_MMU_OK,
          "pte: Hopper system encodes");
    CHECK_EQ(pte, 0x1645ull, "pte: Hopper system aperture bit");

    /* Negative controls. */
    CHECK(nvidia_pte_encode(NVIDIA_FAMILY_VOLTA, 0x1000,
                            NVIDIA_APERTURE_VIDEO, NVIDIA_PROT_READ_WRITE,
                            1, 0, 1234, &pte) == NVIDIA_MMU_ERR_PAGE,
          "pte: non-power-of-two page rejected");
    CHECK(nvidia_pte_encode(NVIDIA_FAMILY_VOLTA, 0x1001,
                            NVIDIA_APERTURE_VIDEO, NVIDIA_PROT_READ_WRITE,
                            1, 0, NVIDIA_MMU_PAGE_4K, &pte) ==
              NVIDIA_MMU_ERR_ALIGN,
          "pte: unaligned address rejected");
    CHECK(nvidia_pte_encode(NVIDIA_FAMILY_VOLTA,
                            (1ull << 47) + NVIDIA_MMU_PAGE_4K,
                            NVIDIA_APERTURE_VIDEO, NVIDIA_PROT_READ_WRITE,
                            1, 0, NVIDIA_MMU_PAGE_4K, &pte) ==
              NVIDIA_MMU_ERR_WIDTH,
          "pte: address wider than the video aperture rejected");
    CHECK(nvidia_pte_encode(NVIDIA_FAMILY_MAXWELL1, 0x1000,
                            NVIDIA_APERTURE_SYS_NONCOHERENT,
                            NVIDIA_PROT_READ_WRITE, 1, 0,
                            NVIDIA_MMU_PAGE_4K, &pte) ==
              NVIDIA_MMU_ERR_UNSUPPORTED,
          "pte: non-coherent system memory refused before format 3");
    CHECK(nvidia_pte_encode(NVIDIA_FAMILY_VOLTA, 0x1000,
                            NVIDIA_APERTURE_PEER, NVIDIA_PROT_READ_WRITE,
                            1, 0, NVIDIA_MMU_PAGE_4K, &pte) ==
              NVIDIA_MMU_ERR_ARG,
          "pte: peer aperture is not exposed");
}

static void test_pde_encode(void) {
    uint64_t pde = 0;

    CHECK(nvidia_pde_encode(0x2000, NVIDIA_APERTURE_SYS_COHERENT, 0, 0,
                            &pde) == NVIDIA_MMU_OK,
          "pde: system table encodes");
    CHECK_EQ(pde, 0x20cull, "pde: system table bit layout");

    CHECK(nvidia_pde_encode(0x2000, NVIDIA_APERTURE_VIDEO, 0, 0, &pde) ==
              NVIDIA_MMU_OK,
          "pde: video table encodes");
    CHECK_EQ(pde, 0x20aull, "pde: video table bit layout");

    CHECK(nvidia_pde_encode(0x2000, NVIDIA_APERTURE_SYS_COHERENT, 2, 1,
                            &pde) == NVIDIA_MMU_OK,
          "pde: depth-2 ATS encodes");
    CHECK_EQ(pde, 0x22cull, "pde: depth-2 ATS sets bit 5");

    CHECK(nvidia_pde_encode(0x2001, NVIDIA_APERTURE_SYS_COHERENT, 0, 0,
                            &pde) == NVIDIA_MMU_ERR_ALIGN,
          "pde: unaligned table rejected");
    CHECK(nvidia_pde_encode(0x2000, NVIDIA_APERTURE_SYS_COHERENT, 3, 0,
                            &pde) == NVIDIA_MMU_ERR_ARG,
          "pde: depth beyond 2 rejected");
    CHECK(nvidia_pde_encode(0x2000, NVIDIA_APERTURE_PEER, 0, 0, &pde) ==
              NVIDIA_MMU_ERR_ARG,
          "pde: peer tables rejected");
}

static uint8_t mmu_arena_mem[64 * 1024] __attribute__((aligned(4096)));

static void test_mmu_arena(void) {
    nvidia_mmu_arena_t arena;
    uint64_t pte = 0, expected = 0;
    uint64_t va = 0x01000000ull;
    uint64_t phys = 0x02000000ull;

    CHECK(nvidia_mmu_arena_init(&arena, mmu_arena_mem, 0x00100000ull,
                                sizeof(mmu_arena_mem), NVIDIA_FAMILY_VOLTA) ==
              NVIDIA_MMU_OK,
          "arena: format-2 arena initializes");
    CHECK_EQ(nvidia_mmu_root_phys(&arena), 0,
             "arena: root is absent until the first mapping");

    CHECK(nvidia_mmu_map_4k(&arena, va, phys, NVIDIA_APERTURE_VIDEO,
                            NVIDIA_PROT_READ_WRITE, 1) == NVIDIA_MMU_OK,
          "arena: maps one 4 KiB page");
    CHECK_EQ(nvidia_mmu_root_phys(&arena), 0x00100000ull,
             "arena: root is the arena base");
    CHECK_EQ(nvidia_mmu_arena_page_count(&arena), 5,
             "arena: root + four levels + leaf table");
    CHECK_EQ(nvidia_mmu_bytes_used(&arena), 5 * 4096u,
             "arena: bytes used matches page count");

    CHECK(nvidia_pte_encode(NVIDIA_FAMILY_VOLTA, phys, NVIDIA_APERTURE_VIDEO,
                            NVIDIA_PROT_READ_WRITE, 1, 0,
                            NVIDIA_MMU_PAGE_4K, &expected) == NVIDIA_MMU_OK,
          "arena: expected PTE encodes");
    CHECK(nvidia_mmu_translate(&arena, va, &pte) == NVIDIA_MMU_OK,
          "arena: translation succeeds");
    CHECK_EQ(pte, expected, "arena: translation returns the encoded PTE");

    CHECK(nvidia_mmu_map_4k(&arena, va, phys, NVIDIA_APERTURE_VIDEO,
                            NVIDIA_PROT_READ_WRITE, 1) ==
              NVIDIA_MMU_ERR_CONFLICT,
          "arena: remapping a live PTE is a conflict");
    CHECK_EQ(nvidia_mmu_arena_page_count(&arena), 5,
             "arena: a conflict allocates nothing");

    CHECK(nvidia_mmu_map_4k(&arena, va + 0x1000ull, phys + 0x1000ull,
                            NVIDIA_APERTURE_VIDEO, NVIDIA_PROT_READ_WRITE,
                            1) == NVIDIA_MMU_OK,
          "arena: a second page in the same table maps");
    CHECK_EQ(nvidia_mmu_arena_page_count(&arena), 5,
             "arena: sharing the tree allocates no new pages");

    pte = 0;
    CHECK(nvidia_mmu_translate(&arena, 0x02000000ull, &pte) ==
              NVIDIA_MMU_ERR_NOT_MAPPED,
          "arena: an unmapped VA reports not-mapped");

    CHECK(nvidia_mmu_map_4k(&arena, 1ull << 49, phys,
                            NVIDIA_APERTURE_VIDEO, NVIDIA_PROT_READ_WRITE,
                            1) == NVIDIA_MMU_ERR_WIDTH,
          "arena: VA above the 49-bit limit rejected");
    CHECK(nvidia_mmu_map_4k(&arena, va + 0x2000ull, phys + 1,
                            NVIDIA_APERTURE_VIDEO, NVIDIA_PROT_READ_WRITE,
                            1) == NVIDIA_MMU_ERR_ALIGN,
          "arena: unaligned physical address rejected");
}

static void test_vram_allocator(void) {
    nvidia_vram_t vram;
    uint64_t phys = 0;

    nvidia_vram_init(&vram, 0x1000, 10000);
    CHECK_EQ(nvidia_vram_free_bytes(&vram), 10000,
             "vram alloc: starts empty");

    CHECK(nvidia_vram_alloc(&vram, 1, 4096, &phys) == 1,
          "vram alloc: first allocation succeeds");
    CHECK_EQ(phys, 0x1000, "vram alloc: first allocation is at the base");
    CHECK_EQ(nvidia_vram_used_bytes(&vram), 1,
             "vram alloc: used bytes update");

    CHECK(nvidia_vram_alloc(&vram, 4096, 4096, &phys) == 1,
          "vram alloc: second allocation succeeds");
    CHECK_EQ(phys, 0x2000, "vram alloc: alignment rounds the offset up");
    CHECK_EQ(nvidia_vram_used_bytes(&vram), 8192,
             "vram alloc: used bytes include the alignment gap");

    CHECK(nvidia_vram_alloc(&vram, 4096, 4096, &phys) == 0,
          "vram alloc: oversized request fails");
    CHECK(nvidia_vram_alloc(&vram, 0, 4096, &phys) == 0,
          "vram alloc: zero-byte request fails");
    CHECK(nvidia_vram_alloc(&vram, 4096, 3000, &phys) == 0,
          "vram alloc: non-power-of-two alignment fails");

    nvidia_vram_reset(&vram);
    CHECK_EQ(nvidia_vram_used_bytes(&vram), 0,
             "vram alloc: reset releases the bump range");
    CHECK(nvidia_vram_alloc(&vram, 4096, 4096, &phys) == 1 &&
              phys == 0x1000,
          "vram alloc: reset makes the base reusable");
}

static void test_push_encoding(void) {
    nvidia_push_t push;
    uint64_t covered = 0;

    CHECK_EQ(nvidia_method_inc(4, 0x240, 3), 0x20038090u,
             "push: incrementing method header");
    CHECK_EQ(nvidia_method_noninc(4, 0x240, 2), 0x60028090u,
             "push: non-incrementing method header");
    CHECK_EQ(nvidia_method_immd(0, 0x100, 0x1234), 0x92340040u,
             "push: immediate method header");

    CHECK_EQ(nvidia_gpfifo_entry_lo(0x123456789ull), 0x23456788u,
             "push: GPFIFO entry low word drops the tag bits");
    CHECK_EQ(nvidia_gpfifo_entry_hi(0x123456789ull, 7, 1), 0x1d01u,
             "push: GPFIFO entry high word carries privilege and length");

    nvidia_push_init(&push);
    CHECK(nvidia_ce_init(&push, 0xc3b5, 0x123456789ull, 0x42) == 0,
          "push: CE init encodes");
    CHECK_EQ(nvidia_push_len(&push), 8, "push: CE init is eight dwords");
    CHECK_EQ(push.words[0], 0x20018000u, "push: SET_OBJECT header");
    CHECK_EQ(push.words[1], 0xc3b5u, "push: VOLTA_DMA_COPY_A class");
    CHECK_EQ(push.words[2], 0x20038090u, "push: semaphore-A header");
    CHECK_EQ(push.words[3], 0x1u, "push: semaphore upper VA");
    CHECK_EQ(push.words[4], 0x23456789u, "push: semaphore lower VA");
    CHECK_EQ(push.words[5], 0x42u, "push: semaphore payload");
    CHECK_EQ(push.words[6], 0x200180c0u, "push: LAUNCH_DMA header");
    CHECK_EQ(push.words[7], 0x0000000cu, "push: semaphore release flags");
    CHECK(!nvidia_push_overflowed(&push), "push: CE init did not overflow");

    nvidia_push_init(&push);
    CHECK(nvidia_ce_memset(&push, 0x200000, 0x1000, 0xdeadbeef,
                           0x1000, 7, &covered) == 0,
          "push: CE memset encodes");
    CHECK_EQ(covered, 0x1000, "push: CE memset covers the whole range");
    CHECK(!nvidia_push_overflowed(&push), "push: memset did not overflow");

    nvidia_push_init(&push);
    covered = 0;
    CHECK(nvidia_ce_memset(&push, 0x200001, 0x1000, 0,
                           0x1000, 7, &covered) == -1,
          "push: CE memset refuses an unaligned destination");
    CHECK_EQ(covered, 0, "push: a refused memset covers nothing");

    nvidia_push_init(&push);
    CHECK(nvidia_ce_memcopy(&push, 0x200000, 0x300000, 0x100,
                            0x1000, 8, &covered) == 0,
          "push: CE memcopy encodes");
    CHECK_EQ(covered, 0x100, "push: CE memcopy covers the range");

    CHECK(strcmp(nvidia_gsp_firmware_path(NVIDIA_FAMILY_TURING),
                 "nvidia/580.178.04/gsp_tu10x.bin") == 0,
          "push: Turing uses the TU10x container");
    CHECK(strcmp(nvidia_gsp_firmware_path(NVIDIA_FAMILY_ADA),
                 "nvidia/580.178.04/gsp_ga10x.bin") == 0,
          "push: Ada uses the GA10x container");
    CHECK(nvidia_gsp_firmware_path(NVIDIA_FAMILY_PASCAL) == 0,
          "push: Pascal predates GSP-RM");
}

/* ── firmware container ──────────────────────────────────────────────────── */

static void put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void put64(uint8_t *p, uint64_t v) {
    put32(p, (uint32_t)v);
    put32(p + 4, (uint32_t)(v >> 32));
}

static void section(uint8_t *buf, int index, uint32_t name, uint64_t off,
                    uint64_t size) {
    uint8_t *sh = buf + 256 + index * 64;

    put32(sh + 0, name);
    put32(sh + 4, 1);       /* SHT_PROGBITS */
    put64(sh + 24, off);
    put64(sh + 32, size);
}

/* Build a minimal ELF64 container: header @0, version @64, image @80,
 * section-name table @128, section headers @256. */
static const char fw_names[] = "\0.shstrtab\0.fwversion\0.fwimage";
#define FW_NAMES_OFF 128u
#define FW_SHOFF     256u
#define FW_SHNUM     4u
#define FW_SHENTSIZE 64u

static size_t build_fw(uint8_t *buf, const char *version, int with_image) {
    const char *names = fw_names;
    size_t vlen = strlen(version) + 1;

    memset(buf, 0, 512);
    buf[0] = 0x7f;
    buf[1] = 'E';
    buf[2] = 'L';
    buf[3] = 'F';
    buf[4] = 2;             /* ELFCLASS64 */
    buf[5] = 1;             /* ELFDATA2LSB */
    put16(buf + 18, 0x3e);  /* x86-64 */
    put64(buf + 40, 256);   /* e_shoff */
    put16(buf + 58, FW_SHENTSIZE); /* e_shentsize */
    put16(buf + 60, FW_SHNUM);     /* e_shnum */
    put16(buf + 62, 1);            /* e_shstrndx */

    memcpy(buf + 64, version, vlen);
    memcpy(buf + 80, "FWIMAGE-PAYLOAD", 15);
    memcpy(buf + FW_NAMES_OFF, names, sizeof(fw_names));

    section(buf, 1, 1, FW_NAMES_OFF, sizeof(fw_names));
    section(buf, 2, 11, 64, (uint64_t)vlen);
    section(buf, 3, with_image ? 22 : 0, 80, 15);
    return 512;
}

/* The kernel cannot read a tens-of-MiB container in one go, so it parses the
 * header, section table and name table separately.  This pins that exact
 * split: the same small pieces the kernel streams, not the whole buffer. */
static void test_firmware_layout(void) {
    uint8_t buf[512];
    nvidia_fw_layout_t layout;
    uint64_t shoff;
    uint16_t shentsize, shnum, shstrndx, machine;
    uint8_t elf_class, le;
    size_t len, table_bytes;

    len = build_fw(buf, "580.178.04", 1);
    CHECK(nvidia_fw_header(buf, 64, &shoff, &shentsize, &shnum, &shstrndx,
                           &machine, &elf_class, &le) == NVIDIA_FW_OK,
          "layout: header alone is enough to locate the tables");
    CHECK_EQ(shoff, FW_SHOFF, "layout: section table offset");
    CHECK_EQ(shentsize, FW_SHENTSIZE, "layout: section entry size");
    CHECK_EQ(shnum, FW_SHNUM, "layout: section count");
    CHECK_EQ(shstrndx, 1, "layout: section-name table index");
    CHECK_EQ(machine, 0x3e, "layout: machine");

    table_bytes = (size_t)shnum * shentsize;
    CHECK(nvidia_fw_layout_tables(buf + shoff, table_bytes, shnum, shentsize,
                                  buf + FW_NAMES_OFF, sizeof(fw_names), len,
                                  &layout) == NVIDIA_FW_OK,
          "layout: streamed tables parse");
    CHECK_EQ(layout.version_offset, 64, "layout: .fwversion offset");
    CHECK_EQ(layout.version_size, 11, "layout: .fwversion size");
    CHECK_EQ(layout.image_offset, 80, "layout: .fwimage offset");
    CHECK_EQ(layout.image_size, 15, "layout: .fwimage size");
    CHECK_EQ(layout.section_count, FW_SHNUM, "layout: section count");

    /* A payload that runs past the real file length must be refused: the
     * kernel trusts these offsets to stream reads. */
    CHECK(nvidia_fw_layout_tables(buf + shoff, table_bytes, shnum, shentsize,
                                  buf + FW_NAMES_OFF, sizeof(fw_names), 90,
                                  &layout) == NVIDIA_FW_ERR_NO_IMAGE,
          "layout: .fwimage past EOF rejected");
    CHECK(nvidia_fw_layout_tables(buf + shoff, table_bytes - 1, shnum,
                                  shentsize, buf + FW_NAMES_OFF,
                                  sizeof(fw_names), len, &layout) ==
              NVIDIA_FW_ERR_SECTIONS,
          "layout: truncated section table rejected");
    CHECK(nvidia_fw_layout_tables(buf + shoff, table_bytes, shnum,
                                  shentsize, buf + FW_NAMES_OFF,
                                  sizeof(fw_names), len, 0) ==
              NVIDIA_FW_ERR_SECTIONS,
          "layout: NULL output rejected");
}

static void test_firmware_parser(void) {
    uint8_t buf[512];
    nvidia_fw_image_t img;
    size_t len;

    len = build_fw(buf, "580.178.04", 1);
    CHECK(nvidia_fw_parse(buf, len, &img) == NVIDIA_FW_OK,
          "firmware: valid container parses");
    CHECK(strcmp(img.version, "580.178.04") == 0,
          "firmware: version string is recovered");
    CHECK(nvidia_fw_version_matches(img.version, "580.178.04"),
          "firmware: version matches the vendored release");
    CHECK(!nvidia_fw_version_matches(img.version, "620.70.06"),
          "firmware: a different release does not match");
    CHECK_EQ(img.image_offset, 80, "firmware: .fwimage offset");
    CHECK_EQ(img.image_size, 15, "firmware: .fwimage size");
    CHECK_EQ(img.section_count, 4, "firmware: section count");
    CHECK_EQ(img.machine, 0x3e, "firmware: machine");
    CHECK_EQ(img.elf_class, 2, "firmware: ELF64");

    CHECK(nvidia_fw_parse(buf, 32, &img) == NVIDIA_FW_ERR_SHORT,
          "firmware: truncated header rejected");

    buf[0] = 'X';
    CHECK(nvidia_fw_parse(buf, len, &img) == NVIDIA_FW_ERR_MAGIC,
          "firmware: bad magic rejected");
    buf[0] = 0x7f;

    buf[4] = 1;
    CHECK(nvidia_fw_parse(buf, len, &img) == NVIDIA_FW_ERR_CLASS,
          "firmware: ELF32 rejected");
    buf[4] = 2;

    put16(buf + 60, 0);
    CHECK(nvidia_fw_parse(buf, len, &img) == NVIDIA_FW_ERR_SECTIONS,
          "firmware: empty section table rejected");
    put16(buf + 60, 4);

    len = build_fw(buf, "580.178.04", 0);
    CHECK(nvidia_fw_parse(buf, len, &img) == NVIDIA_FW_ERR_NO_IMAGE,
          "firmware: container without .fwimage rejected");

    len = build_fw(buf, "not a version", 1);
    CHECK(nvidia_fw_parse(buf, len, &img) == NVIDIA_FW_ERR_VERSION,
          "firmware: non-version text rejected");

    CHECK(!nvidia_fw_version_valid(""), "firmware: empty version invalid");
    CHECK(!nvidia_fw_version_valid("580/178"), "firmware: separator invalid");
    CHECK(nvidia_fw_version_valid("580.178.04"),
          "firmware: ordinary version accepted");
}


/* ── synthetic device overlay (nvidia.sim) ──────────────────────────────── */

static void test_sim_overlay(void) {
    uint32_t v = 0, boot0 = 0, boot42 = 0;
    nvidia_boot_id_t id;
    nvidia_vram_regs_t regs;
    uint64_t bytes = 0;

    /* No flag: nothing is claimed, and BAR0 reads must fall through to real
     * MMIO rather than being answered by the fake table. */
    CHECK(nvidia_sim_init_from_cmdline("loglevel=4 no-desktop") == 0,
          "sim: flag absent leaves simulation off");
    CHECK(!nvidia_sim_enabled(), "sim: stays disabled");
    CHECK(!nvidia_sim_owns(NVIDIA_SIM_BUS, NVIDIA_SIM_SLOT, NVIDIA_SIM_FUNC),
          "sim: does not own a BDF while disabled");
    CHECK(nvidia_sim_read32(NVIDIA_SIM_BAR0, 0, &v) == 0,
          "sim: disabled BAR0 read falls through");

    /* A bare flag selects the default Ampere card. */
    CHECK(nvidia_sim_init_from_cmdline("loglevel=4 nvidia.sim no-desktop") == 1,
          "sim: bare flag enables the default preset");
    CHECK(nvidia_sim_enabled(), "sim: enabled after the flag");
    CHECK(nvidia_sim_owns(NVIDIA_SIM_BUS, NVIDIA_SIM_SLOT, NVIDIA_SIM_FUNC),
          "sim: owns its reserved BDF");
    CHECK(!nvidia_sim_owns(0, 1, 0), "sim: does not claim another BDF");
    CHECK(nvidia_sim_label() &&
              strcmp(nvidia_sim_label(),
                     nvidia_lookup_device_name(0x2484)) == 0,
          "sim: label comes from the generated product table");

    /* PCI config space: vendor/device, display class, and the reserved slot. */
    CHECK(nvidia_sim_pci_read(NVIDIA_SIM_BUS, NVIDIA_SIM_SLOT,
                              NVIDIA_SIM_FUNC, 0x00, &v) == 1 &&
              (v & 0xFFFFu) == 0x10DEu && (v >> 16) == 0x2484u,
          "sim: config space reports 10de:2484");
    CHECK(nvidia_sim_pci_read(NVIDIA_SIM_BUS, NVIDIA_SIM_SLOT,
                              NVIDIA_SIM_FUNC, 0x08, &v) == 1 &&
              ((v >> 24) & 0xFFu) == 0x03u,
          "sim: config space reports a display controller");
    CHECK(nvidia_sim_pci_read(0, 1, 0, 0x00, &v) == 0,
          "sim: config overlay ignores other devices");

    /* BAR0 sizing probe: all-ones write, read mask, restore. */
    CHECK(nvidia_sim_pci_read(NVIDIA_SIM_BUS, NVIDIA_SIM_SLOT,
                              NVIDIA_SIM_FUNC, 0x10, &v) == 1 &&
              v == NVIDIA_SIM_BAR0,
          "sim: BAR0 starts at the fake address");
    CHECK(nvidia_sim_pci_write(NVIDIA_SIM_BUS, NVIDIA_SIM_SLOT,
                               NVIDIA_SIM_FUNC, 0x10, 0xFFFFFFFFu) == 1,
          "sim: BAR0 sizing write is consumed");
    CHECK(nvidia_sim_pci_read(NVIDIA_SIM_BUS, NVIDIA_SIM_SLOT,
                              NVIDIA_SIM_FUNC, 0x10, &v) == 1 &&
              v == 0xFF000000u,
          "sim: BAR0 sizes as 16 MiB");
    (void)nvidia_sim_pci_write(NVIDIA_SIM_BUS, NVIDIA_SIM_SLOT,
                               NVIDIA_SIM_FUNC, 0x10, NVIDIA_SIM_BAR0);
    CHECK(nvidia_sim_pci_read(NVIDIA_SIM_BUS, NVIDIA_SIM_SLOT,
                              NVIDIA_SIM_FUNC, 0x10, &v) == 1 &&
              v == NVIDIA_SIM_BAR0,
          "sim: BAR0 restores after sizing");

    /* Registers: the real decode path must see Ampere and 8 GiB. */
    CHECK(nvidia_sim_read32(NVIDIA_SIM_BAR0, 0x000000u, &boot0) == 1,
          "sim: PMC_BOOT_0 is answered without MMIO");
    CHECK(nvidia_sim_read32(NVIDIA_SIM_BAR0, 0x000A00u, &boot42) == 1,
          "sim: PMC_BOOT_42 is answered without MMIO");
    memset(&id, 0, sizeof(id));
    nvidia_decode_boot_id(boot0, boot42, &id);
    CHECK_EQ(id.architecture, 0x170, "sim: boot registers decode as Ampere");
    CHECK_EQ(id.chip_id, 0x172, "sim: simulated chip id");
    CHECK_EQ(id.boot0_arch, 0x170, "sim: legacy boot0 arch agrees");
    CHECK(nvidia_arch_family((id.architecture >> 4)) == NVIDIA_FAMILY_AMPERE,
          "sim: family classification is Ampere");

    memset(&regs, 0, sizeof(regs));
    regs.have_ampere = 1;
    CHECK(nvidia_sim_read32(NVIDIA_SIM_BAR0, 0x1183A4u,
                            &regs.ampere_size) == 1,
          "sim: Ampere VRAM register is answered");
    CHECK(nvidia_vram_bytes(NVIDIA_FAMILY_AMPERE, &regs, &bytes) == 1 &&
              bytes == (8ull << 30),
          "sim: VRAM decodes as 8 GiB");
    CHECK(nvidia_sim_read32(0x12345000ull, 0x000000u, &v) == 0,
          "sim: only the fake BAR0 is answered");

    /* Turing uses the other GSP container and the usable-bytes bitfield. */
    CHECK(nvidia_sim_init_from_cmdline("nvidia.sim=turing") == 1,
          "sim: turing preset accepted");
    (void)nvidia_sim_read32(NVIDIA_SIM_BAR0, 0x000000u, &boot0);
    (void)nvidia_sim_read32(NVIDIA_SIM_BAR0, 0x000A00u, &boot42);
    memset(&id, 0, sizeof(id));
    nvidia_decode_boot_id(boot0, boot42, &id);
    CHECK_EQ(id.architecture, 0x160, "sim: turing boot architecture");
    memset(&regs, 0, sizeof(regs));
    regs.have_usable = 1;
    CHECK(nvidia_sim_read32(NVIDIA_SIM_BAR0, 0x100CE0u,
                            &regs.usable) == 1,
          "sim: Turing usable-bytes register is answered");
    CHECK(nvidia_vram_bytes(NVIDIA_FAMILY_TURING, &regs, &bytes) == 1 &&
              bytes == (11ull << 30),
          "sim: Turing VRAM decodes as 11264 MiB");

    /* Pascal predates GSP-RM, so the accel module must land in unsupported. */
    CHECK(nvidia_sim_init_from_cmdline("nvidia.sim=pascal") == 1,
          "sim: pascal preset accepted");
    (void)nvidia_sim_read32(NVIDIA_SIM_BAR0, 0x000A00u, &boot42);
    memset(&id, 0, sizeof(id));
    nvidia_decode_boot_id(0, boot42, &id);
    CHECK(nvidia_arch_family(id.architecture >> 4) == NVIDIA_FAMILY_PASCAL,
          "sim: pascal family classification");
    CHECK(nvidia_gsp_firmware_path(NVIDIA_FAMILY_PASCAL) == 0,
          "sim: pascal has no GSP-RM container");

    /* An unrecognised preset still enables the default rather than silently
     * leaving the driver path untested. */
    CHECK(nvidia_sim_init_from_cmdline("nvidia.sim=bogus") == 1,
          "sim: unknown preset still enables");
    (void)nvidia_sim_read32(NVIDIA_SIM_BAR0, 0x000000u, &boot0);
    (void)nvidia_sim_read32(NVIDIA_SIM_BAR0, 0x000A00u, &boot42);
    memset(&id, 0, sizeof(id));
    nvidia_decode_boot_id(boot0, boot42, &id);
    CHECK_EQ(id.architecture, 0x170, "sim: unknown preset falls back to Ampere");
}

int main(void) {
    test_boot_decode();
    test_family_map();
    test_usable_bytes();
    test_vram_validity();
    test_vram_selection();
    test_product_ids();
    test_mmu_caps();
    test_pte_encode();
    test_pde_encode();
    test_mmu_arena();
    test_vram_allocator();
    test_push_encoding();
    test_firmware_parser();
    test_firmware_layout();
    test_sim_overlay();

    if (failures) {
        printf("\n%d NVIDIA check(s) FAILED\n", failures);
        return 1;
    }
    printf("\nall NVIDIA checks passed\n");
    return 0;
}
