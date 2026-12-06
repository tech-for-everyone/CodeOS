#ifndef NVIDIA_ENCODE_H
#define NVIDIA_ENCODE_H

#include "types.h"
#include "nvidia.h"

/*
 * Pure NVIDIA acceleration encoders.
 *
 * Everything in this header is ordinary integer arithmetic: no MMIO, no
 * register writes, no allocation.  The kernel uses these to prepare the
 * structures a GPU needs (page tables, VRAM ranges, Copy-Engine command
 * streams); kernel/tests/nvidia_test.c compiles this file directly and pins
 * the bit layouts against vectors taken from the vendored nvdriver sources:
 *
 *   PTE/PDE   src/nvidia/src/mmu.rs              (encode_pte / encode_volta_pde)
 *   tree      src/nvidia/src/mmu/table_store.rs  (5-level, 4 KiB leaves)
 *   CE        src/nvidia/src/gpu/gv100_ce_scrub.rs + src/nvidia/src/uvm/pushbuffer.rs
 *   firmware  src/nvidia/src/gpu/gsp_image.rs
 */

/* ── GPU MMU page sizes ──────────────────────────────────────────────────── */
#define NVIDIA_MMU_PAGE_4K   4096u
#define NVIDIA_MMU_PAGE_64K  65536u
#define NVIDIA_MMU_PAGE_128K 131072u
#define NVIDIA_MMU_PAGE_2M   (2u * 1024u * 1024u)
#define NVIDIA_MMU_PAGE_512M (512ull * 1024ull * 1024ull)
#define NVIDIA_MMU_PAGE_256G (256ull * 1024ull * 1024ull * 1024ull)

typedef enum {
    NVIDIA_APERTURE_VIDEO          = 0,
    NVIDIA_APERTURE_PEER           = 1,
    NVIDIA_APERTURE_SYS_COHERENT   = 2,
    NVIDIA_APERTURE_SYS_NONCOHERENT = 3,
} nvidia_aperture_t;

typedef enum {
    NVIDIA_PROT_READ_ONLY        = 0,
    NVIDIA_PROT_READ_WRITE       = 1,
    NVIDIA_PROT_READ_WRITE_ATOMIC = 2,
} nvidia_prot_t;

typedef enum {
    NVIDIA_MMU_OK            = 0,
    NVIDIA_MMU_ERR_ARG       = -1,
    NVIDIA_MMU_ERR_PAGE      = -2,
    NVIDIA_MMU_ERR_ALIGN     = -3,
    NVIDIA_MMU_ERR_WIDTH     = -4,
    NVIDIA_MMU_ERR_UNSUPPORTED = -5,
    NVIDIA_MMU_ERR_NOMEM     = -6,
    NVIDIA_MMU_ERR_CONFLICT  = -7,
    NVIDIA_MMU_ERR_NOT_MAPPED = -8,
} nvidia_mmu_err_t;

typedef struct {
    uint8_t  va_bits;    /* 40 (Maxwell), 49 (Pascal..Ada), 57 (Hopper+) */
    uint8_t  format;     /* 1, 2 or 3 */
    uint8_t  page_count;
    uint64_t pages[5];
} nvidia_mmu_caps_t;

int nvidia_mmu_caps(nvidia_arch_family_t family, nvidia_mmu_caps_t *out);
const char *nvidia_mmu_error_string(int err);

/* Encode a 4 KiB leaf entry exactly as nvdriver's `encode_pte`. */
int nvidia_pte_encode(nvidia_arch_family_t family, uint64_t address,
                      nvidia_aperture_t aperture, nvidia_prot_t prot,
                      int cached, int access_counters_disabled,
                      uint64_t page, uint64_t *out);

/* Encode an intermediate (table) entry exactly as `encode_volta_pde`.
 * Only formats 2 (`depth <= 2`) are accepted; video and system-coherent
 * apertures are the only ones a table can live in. */
int nvidia_pde_encode(uint64_t table_phys, nvidia_aperture_t aperture,
                      uint32_t depth, int ats, uint64_t *out);

/*
 * A page-table tree built inside caller-owned, page-aligned storage.  The
 * builder models the published 5-level format-2 tree:
 *
 *   root[2 bits @47] -> [9 @38] -> [9 @29] -> [8 @21, 16-byte dual slot]
 *     -> leaf table [9 @12] -> 4 KiB PTE
 */
typedef struct {
    uint8_t  *virt_base;   /* CPU view of the arena                        */
    uint64_t  phys_base;   /* GPU-visible address of virt_base             */
    size_t    capacity;    /* bytes, multiple of 4096                      */
    size_t    used;        /* bytes handed out so far                      */
    uint64_t  root_phys;   /* 0 until the first mapping                    */
    nvidia_arch_family_t family;
} nvidia_mmu_arena_t;

int nvidia_mmu_arena_init(nvidia_mmu_arena_t *arena, void *virt_base,
                          uint64_t phys_base, size_t capacity,
                          nvidia_arch_family_t family);
size_t nvidia_mmu_arena_page_count(const nvidia_mmu_arena_t *arena);
int nvidia_mmu_map_4k(nvidia_mmu_arena_t *arena, uint64_t va, uint64_t phys,
                      nvidia_aperture_t aperture, nvidia_prot_t prot,
                      int cached);
int nvidia_mmu_translate(const nvidia_mmu_arena_t *arena, uint64_t va,
                         uint64_t *pte_out);
uint64_t nvidia_mmu_root_phys(const nvidia_mmu_arena_t *arena);
size_t nvidia_mmu_bytes_used(const nvidia_mmu_arena_t *arena);

/* ── VRAM allocator ──────────────────────────────────────────────────────── */
/* A first-fit bump allocator over a byte range.  Real VRAM management also
 * needs the PFB/firmware heap watermark, so callers pass the base they have
 * reserved rather than assuming offset 0 is free. */
typedef struct {
    uint64_t base;
    uint64_t size;
    uint64_t offset;
    uint64_t peak;
    int      initialized;
} nvidia_vram_t;

void     nvidia_vram_init(nvidia_vram_t *vram, uint64_t base, uint64_t size);
int      nvidia_vram_alloc(nvidia_vram_t *vram, uint64_t bytes,
                           uint64_t align, uint64_t *phys_out);
void     nvidia_vram_reset(nvidia_vram_t *vram);
uint64_t nvidia_vram_free_bytes(const nvidia_vram_t *vram);
uint64_t nvidia_vram_used_bytes(const nvidia_vram_t *vram);

/* ── GPFIFO / Copy-Engine pushbuffer ─────────────────────────────────────── */
#define NVIDIA_PUSH_DWORDS 256
#define NVIDIA_SUBCH_CE    4

typedef struct {
    uint32_t words[NVIDIA_PUSH_DWORDS];
    size_t   len;
    int      overflow;
} nvidia_push_t;

uint32_t nvidia_method_inc(uint32_t subch, uint32_t method, uint32_t count);
uint32_t nvidia_method_noninc(uint32_t subch, uint32_t method, uint32_t count);
uint32_t nvidia_method_immd(uint32_t subch, uint32_t method, uint32_t value);

uint32_t nvidia_gpfifo_entry_lo(uint64_t va);
uint32_t nvidia_gpfifo_entry_hi(uint64_t va, uint32_t dwords, int priv_kernel);

void   nvidia_push_init(nvidia_push_t *push);
size_t nvidia_push_len(const nvidia_push_t *push);
int    nvidia_push_overflowed(const nvidia_push_t *push);

/* CE (VOLTA_DMA_COPY_A) command streams, bit-exact with gv100_ce_scrub.rs. */
int nvidia_ce_init(nvidia_push_t *push, uint32_t class_id,
                   uint64_t sem_va, uint32_t seq);
int nvidia_ce_memset(nvidia_push_t *push, uint64_t dst, uint64_t bytes,
                     uint32_t value, uint64_t sem_va, uint32_t seq,
                     uint64_t *covered);
int nvidia_ce_memcopy(nvidia_push_t *push, uint64_t dst, uint64_t src,
                      uint64_t bytes, uint64_t sem_va, uint32_t seq,
                      uint64_t *covered);

/* The firmware container the family's GSP-RM needs, or NULL when the family
 * predates GSP (Maxwell/Pascal/Volta use other ucode paths). */
const char *nvidia_gsp_firmware_path(nvidia_arch_family_t family);

#endif /* NVIDIA_ENCODE_H */
