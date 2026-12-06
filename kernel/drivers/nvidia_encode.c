/*
 * Pure NVIDIA acceleration encoders (see nvidia_encode.h).
 *
 * Ported bit-for-bit from the vendored nvdriver tree:
 *   - `encode_pte` / `encode_volta_pde`  (src/nvidia/src/mmu.rs)
 *   - 5-level 4 KiB tree layout          (src/nvidia/src/mmu/table_store.rs)
 *   - Copy-Engine method streams         (src/nvidia/src/gpu/gv100_ce_scrub.rs,
 *                                        src/nvidia/src/uvm/pushbuffer.rs)
 *   - GSP firmware filenames             (src/nvidia/src/gpu/gsp_image.rs)
 *
 * No MMIO and no allocation happen here, so the same object compiles into the
 * kernel and into the host test.
 */
#include "nvidia_encode.h"

#define NV_PAGE 4096u

/* ── small integer helpers ───────────────────────────────────────────────── */

static uint64_t mask_bits(uint32_t bits) {
    return bits >= 64u ? ~(uint64_t)0 : ((uint64_t)1 << bits) - 1u;
}

static int is_power_of_two(uint64_t v) {
    return v != 0 && (v & (v - 1u)) == 0;
}

static void zero_bytes(void *dst, size_t n) {
    uint8_t *p = (uint8_t *)dst;

    while (n--)
        *p++ = 0;
}

/* ── MMU capability table ────────────────────────────────────────────────── */

int nvidia_mmu_caps(nvidia_arch_family_t family, nvidia_mmu_caps_t *out) {
    if (!out)
        return NVIDIA_MMU_ERR_ARG;

    zero_bytes(out, sizeof(*out));

    switch (family) {
    case NVIDIA_FAMILY_MAXWELL1:
    case NVIDIA_FAMILY_MAXWELL2:
        out->va_bits = 40;
        out->format = 1;
        out->page_count = 3;
        out->pages[0] = NVIDIA_MMU_PAGE_4K;
        out->pages[1] = NVIDIA_MMU_PAGE_64K;
        out->pages[2] = NVIDIA_MMU_PAGE_128K;
        return NVIDIA_MMU_OK;

    case NVIDIA_FAMILY_PASCAL:
    case NVIDIA_FAMILY_VOLTA:
    case NVIDIA_FAMILY_TURING:
        out->va_bits = 49;
        out->format = 2;
        out->page_count = 3;
        out->pages[0] = NVIDIA_MMU_PAGE_4K;
        out->pages[1] = NVIDIA_MMU_PAGE_64K;
        out->pages[2] = NVIDIA_MMU_PAGE_2M;
        return NVIDIA_MMU_OK;

    case NVIDIA_FAMILY_AMPERE:
    case NVIDIA_FAMILY_ADA:
        out->va_bits = 49;
        out->format = 2;
        out->page_count = 4;
        out->pages[0] = NVIDIA_MMU_PAGE_4K;
        out->pages[1] = NVIDIA_MMU_PAGE_64K;
        out->pages[2] = NVIDIA_MMU_PAGE_2M;
        out->pages[3] = NVIDIA_MMU_PAGE_512M;
        return NVIDIA_MMU_OK;

    case NVIDIA_FAMILY_HOPPER:
        out->va_bits = 57;
        out->format = 3;
        out->page_count = 4;
        out->pages[0] = NVIDIA_MMU_PAGE_4K;
        out->pages[1] = NVIDIA_MMU_PAGE_64K;
        out->pages[2] = NVIDIA_MMU_PAGE_2M;
        out->pages[3] = NVIDIA_MMU_PAGE_512M;
        return NVIDIA_MMU_OK;

    case NVIDIA_FAMILY_BLACKWELL1:
    case NVIDIA_FAMILY_BLACKWELL2:
        out->va_bits = 57;
        out->format = 3;
        out->page_count = 5;
        out->pages[0] = NVIDIA_MMU_PAGE_4K;
        out->pages[1] = NVIDIA_MMU_PAGE_64K;
        out->pages[2] = NVIDIA_MMU_PAGE_2M;
        out->pages[3] = NVIDIA_MMU_PAGE_512M;
        out->pages[4] = NVIDIA_MMU_PAGE_256G;
        return NVIDIA_MMU_OK;

    default:
        return NVIDIA_MMU_ERR_UNSUPPORTED;
    }
}

const char *nvidia_mmu_error_string(int err) {
    switch (err) {
    case NVIDIA_MMU_OK:             return "ok";
    case NVIDIA_MMU_ERR_ARG:        return "invalid argument";
    case NVIDIA_MMU_ERR_PAGE:       return "unsupported page size";
    case NVIDIA_MMU_ERR_ALIGN:      return "misaligned address";
    case NVIDIA_MMU_ERR_WIDTH:      return "address outside aperture";
    case NVIDIA_MMU_ERR_UNSUPPORTED:return "unsupported architecture";
    case NVIDIA_MMU_ERR_NOMEM:      return "arena exhausted";
    case NVIDIA_MMU_ERR_CONFLICT:   return "already mapped";
    case NVIDIA_MMU_ERR_NOT_MAPPED: return "not mapped";
    default:                        return "unknown";
    }
}

/* ── PTE / PDE encoders ──────────────────────────────────────────────────── */

/* `address_bits` from src/nvidia/src/mmu.rs. */
static uint32_t nvidia_address_bits(nvidia_arch_family_t family,
                                    nvidia_aperture_t ap) {
    switch (family) {
    case NVIDIA_FAMILY_MAXWELL1:
    case NVIDIA_FAMILY_MAXWELL2:
        return ap == NVIDIA_APERTURE_SYS_COHERENT ? 40u : 37u;

    case NVIDIA_FAMILY_PASCAL:
        return (ap == NVIDIA_APERTURE_VIDEO || ap == NVIDIA_APERTURE_PEER)
                   ? 37u : 58u;

    case NVIDIA_FAMILY_VOLTA:
    case NVIDIA_FAMILY_TURING:
    case NVIDIA_FAMILY_AMPERE:
    case NVIDIA_FAMILY_ADA:
        return (ap == NVIDIA_APERTURE_VIDEO || ap == NVIDIA_APERTURE_PEER)
                   ? 47u : 58u;

    case NVIDIA_FAMILY_HOPPER:
    case NVIDIA_FAMILY_BLACKWELL1:
    case NVIDIA_FAMILY_BLACKWELL2:
        return ap == NVIDIA_APERTURE_VIDEO ? 40u : 52u;

    default:
        return 0;
    }
}

int nvidia_pte_encode(nvidia_arch_family_t family, uint64_t address,
                      nvidia_aperture_t aperture, nvidia_prot_t prot,
                      int cached, int access_counters_disabled,
                      uint64_t page, uint64_t *out) {
    nvidia_mmu_caps_t caps;
    uint32_t addr_bits;
    uint64_t a, peer, ro, ap, bits;
    int rc, i, page_ok = 0;

    if (!out)
        return NVIDIA_MMU_ERR_ARG;
    if (aperture == NVIDIA_APERTURE_PEER || (unsigned)aperture > 3u)
        return NVIDIA_MMU_ERR_ARG;
    if (prot != NVIDIA_PROT_READ_ONLY &&
        prot != NVIDIA_PROT_READ_WRITE &&
        prot != NVIDIA_PROT_READ_WRITE_ATOMIC)
        return NVIDIA_MMU_ERR_ARG;

    rc = nvidia_mmu_caps(family, &caps);
    if (rc != NVIDIA_MMU_OK)
        return rc;

    for (i = 0; i < caps.page_count; i++) {
        if (caps.pages[i] == page) {
            page_ok = 1;
            break;
        }
    }
    if (!page_ok)
        return NVIDIA_MMU_ERR_PAGE;
    if ((address & (page - 1u)) != 0)
        return NVIDIA_MMU_ERR_ALIGN;

    addr_bits = nvidia_address_bits(family, aperture);
    if (addr_bits == 0)
        return NVIDIA_MMU_ERR_UNSUPPORTED;
    if (address > mask_bits(addr_bits))
        return NVIDIA_MMU_ERR_WIDTH;

    /* nvdriver refuses non-coherent system memory before format 3, and this
     * kernel has no integrated-Volta aperture to make it legal. */
    if (caps.format != 3 &&
        (access_counters_disabled ||
         aperture == NVIDIA_APERTURE_SYS_NONCOHERENT))
        return NVIDIA_MMU_ERR_UNSUPPORTED;

    ap = (uint64_t)aperture;          /* nvdriver's ap encoding is 0..3 */
    a = address >> 12;
    peer = 0;
    ro = prot == NVIDIA_PROT_READ_ONLY ? 1u : 0u;

    switch (caps.format) {
    case 1:
        bits = 1u
             | (ro << 2)
             | ((a & mask_bits(ap == 2u ? 28u : 25u)) << 4)
             | (peer << 29)
             | (((uint64_t)!cached) << 32)
             | (ap << 33)
             | (ro << 63);
        break;

    case 2: {
        uint64_t field;

        if (ap >= 2u)
            field = a << 8;
        else
            field = ((a & mask_bits(25)) << 8) |
                    ((a >> 25) << 36) |
                    (peer << 33);

        bits = 1u
             | (ap << 1)
             | (((uint64_t)!cached) << 3)
             | (ro << 6)
             | (((uint64_t)(prot != NVIDIA_PROT_READ_WRITE_ATOMIC)) << 7)
             | field;

        /* Turing and Ampere (including Ada) tag the compressed-memory kind. */
        if (family == NVIDIA_FAMILY_TURING ||
            family == NVIDIA_FAMILY_AMPERE ||
            family == NVIDIA_FAMILY_ADA)
            bits |= (uint64_t)6 << 56;
        break;
    }

    default: {   /* format 3 */
        uint64_t pcf;

        switch (prot) {
        case NVIDIA_PROT_READ_ONLY:          pcf = 12; break;
        case NVIDIA_PROT_READ_WRITE:         pcf = 8;  break;
        default:                             pcf = 0;  break;
        }
        pcf |= (uint64_t)!cached;
        pcf |= ((uint64_t)access_counters_disabled) << 4;

        bits = 1u
             | (ap << 1)
             | (pcf << 3)
             | ((uint64_t)6 << 8)
             | address
             | (peer << 61);
        break;
    }
    }

    *out = bits;
    return NVIDIA_MMU_OK;
}

/* `table_address` from src/nvidia/src/mmu.rs: a table must be 4 KiB aligned
 * and may live only in video or system-coherent memory. */
static int nvidia_table_address(uint64_t address, nvidia_aperture_t ap,
                                uint64_t *out) {
    uint32_t bits;
    uint64_t apbits;

    if (!out)
        return NVIDIA_MMU_ERR_ARG;
    if (ap != NVIDIA_APERTURE_VIDEO && ap != NVIDIA_APERTURE_SYS_COHERENT)
        return NVIDIA_MMU_ERR_ARG;
    if (address & (NV_PAGE - 1u))
        return NVIDIA_MMU_ERR_ALIGN;

    bits = ap == NVIDIA_APERTURE_VIDEO ? 37u : 58u;
    apbits = ap == NVIDIA_APERTURE_VIDEO ? 1u : 2u;
    if (address > mask_bits(bits))
        return NVIDIA_MMU_ERR_WIDTH;

    *out = ((address >> 12) << 8) | (apbits << 1) | 8u;
    return NVIDIA_MMU_OK;
}

int nvidia_pde_encode(uint64_t table_phys, nvidia_aperture_t aperture,
                      uint32_t depth, int ats, uint64_t *out) {
    uint64_t entry;
    int rc;

    if (!out)
        return NVIDIA_MMU_ERR_ARG;
    if (depth > 2u)
        return NVIDIA_MMU_ERR_ARG;

    rc = nvidia_table_address(table_phys, aperture, &entry);
    if (rc != NVIDIA_MMU_OK)
        return rc;

    if (ats && depth == 2u)
        entry |= 32u;

    *out = entry;
    return NVIDIA_MMU_OK;
}

/* ── page-table arena ────────────────────────────────────────────────────── */

static uint8_t *arena_page(nvidia_mmu_arena_t *arena, uint64_t phys) {
    return arena->virt_base + (size_t)(phys - arena->phys_base);
}

static uint64_t arena_alloc_page(nvidia_mmu_arena_t *arena) {
    uint64_t phys;

    if (arena->used + NV_PAGE > arena->capacity)
        return 0;
    phys = arena->phys_base + (uint64_t)arena->used;
    zero_bytes(arena->virt_base + arena->used, NV_PAGE);
    arena->used += NV_PAGE;
    return phys;
}

int nvidia_mmu_arena_init(nvidia_mmu_arena_t *arena, void *virt_base,
                          uint64_t phys_base, size_t capacity,
                          nvidia_arch_family_t family) {
    nvidia_mmu_caps_t caps;
    int rc;

    if (!arena)
        return NVIDIA_MMU_ERR_ARG;
    if (phys_base & (NV_PAGE - 1u))
        return NVIDIA_MMU_ERR_ALIGN;
    if (capacity < NV_PAGE)
        return NVIDIA_MMU_ERR_NOMEM;
    if (!virt_base && capacity)
        return NVIDIA_MMU_ERR_ARG;

    rc = nvidia_mmu_caps(family, &caps);
    if (rc != NVIDIA_MMU_OK)
        return rc;
    if (caps.format != 2)
        return NVIDIA_MMU_ERR_UNSUPPORTED;   /* only the published 5-level tree */

    zero_bytes(arena, sizeof(*arena));
    arena->virt_base = (uint8_t *)virt_base;
    arena->phys_base = phys_base;
    arena->capacity = capacity & ~(size_t)(NV_PAGE - 1u);
    arena->family = family;
    return NVIDIA_MMU_OK;
}

size_t nvidia_mmu_arena_page_count(const nvidia_mmu_arena_t *arena) {
    return arena ? arena->used / NV_PAGE : 0;
}

uint64_t nvidia_mmu_root_phys(const nvidia_mmu_arena_t *arena) {
    return arena ? arena->root_phys : 0;
}

size_t nvidia_mmu_bytes_used(const nvidia_mmu_arena_t *arena) {
    return arena ? arena->used : 0;
}

int nvidia_mmu_map_4k(nvidia_mmu_arena_t *arena, uint64_t va, uint64_t phys,
                      nvidia_aperture_t aperture, nvidia_prot_t prot,
                      int cached) {
    static const uint32_t shifts[4] = { 47, 38, 29, 21 };
    static const uint32_t widths[4] = { 2, 9, 9, 8 };
    nvidia_mmu_caps_t caps;
    uint64_t pte, entry, child;
    uint64_t *node;
    int rc, level;

    if (!arena || !arena->virt_base)
        return NVIDIA_MMU_ERR_ARG;

    rc = nvidia_mmu_caps(arena->family, &caps);
    if (rc != NVIDIA_MMU_OK)
        return rc;
    if (caps.format != 2)
        return NVIDIA_MMU_ERR_UNSUPPORTED;

    if ((va & (NV_PAGE - 1u)) != 0 || (phys & (NV_PAGE - 1u)) != 0)
        return NVIDIA_MMU_ERR_ALIGN;
    if ((va >> caps.va_bits) != 0)
        return NVIDIA_MMU_ERR_WIDTH;

    rc = nvidia_pte_encode(arena->family, phys, aperture, prot, cached, 0,
                           NVIDIA_MMU_PAGE_4K, &pte);
    if (rc != NVIDIA_MMU_OK)
        return rc;

    if (arena->root_phys == 0) {
        arena->root_phys = arena_alloc_page(arena);
        if (arena->root_phys == 0)
            return NVIDIA_MMU_ERR_NOMEM;
    }

    node = (uint64_t *)arena_page(arena, arena->root_phys);

    for (level = 0; level < 4; level++) {
        uint32_t idx = (uint32_t)((va >> shifts[level]) &
                                  mask_bits(widths[level]));
        size_t byte_off = (size_t)idx * (level == 3 ? 16u : 8u) +
                          (level == 3 ? 8u : 0u);

        /* Level 3 entries are 16-byte dual entries.  This builder only emits
         * the small (4 KiB) half, so a populated big half is a conflict. */
        if (level == 3 && node[(byte_off - 8u) / 8u] != 0)
            return NVIDIA_MMU_ERR_CONFLICT;

        entry = node[byte_off / 8u];
        if (entry == 0) {
            child = arena_alloc_page(arena);
            if (child == 0)
                return NVIDIA_MMU_ERR_NOMEM;
            rc = nvidia_pde_encode(child, NVIDIA_APERTURE_SYS_COHERENT,
                                   level == 3 ? 2u : (uint32_t)level, 0,
                                   &entry);
            if (rc != NVIDIA_MMU_OK)
                return rc;
            node[byte_off / 8u] = entry;
        }

        /* Decode the table address back out of the format-2 PDE:
         * `((addr >> 12) << 8) | (apbits << 1) | 8`. */
        child = ((entry & ~(uint64_t)0xff) >> 8) << 12;
        if (child == 0)
            return NVIDIA_MMU_ERR_CONFLICT;
        node = (uint64_t *)arena_page(arena, child);
    }

    {
        size_t leaf = ((size_t)(va >> 12) & 511u) * 8u;

        if (node[leaf / 8u] != 0)
            return NVIDIA_MMU_ERR_CONFLICT;
        node[leaf / 8u] = pte;
    }
    return NVIDIA_MMU_OK;
}

int nvidia_mmu_translate(const nvidia_mmu_arena_t *arena, uint64_t va,
                         uint64_t *pte_out) {
    static const uint32_t shifts[4] = { 47, 38, 29, 21 };
    static const uint32_t widths[4] = { 2, 9, 9, 8 };
    nvidia_mmu_caps_t caps;
    uint64_t *node;
    uint64_t entry, child;
    int rc, level;

    if (!arena || !arena->virt_base || !pte_out)
        return NVIDIA_MMU_ERR_ARG;
    if (arena->root_phys == 0)
        return NVIDIA_MMU_ERR_NOT_MAPPED;

    rc = nvidia_mmu_caps(arena->family, &caps);
    if (rc != NVIDIA_MMU_OK)
        return rc;
    if (caps.format != 2)
        return NVIDIA_MMU_ERR_UNSUPPORTED;
    if ((va & (NV_PAGE - 1u)) != 0)
        return NVIDIA_MMU_ERR_ALIGN;
    if ((va >> caps.va_bits) != 0)
        return NVIDIA_MMU_ERR_WIDTH;

    node = (uint64_t *)arena_page((nvidia_mmu_arena_t *)arena,
                                  arena->root_phys);

    for (level = 0; level < 4; level++) {
        uint32_t idx = (uint32_t)((va >> shifts[level]) &
                                  mask_bits(widths[level]));
        size_t byte_off = (size_t)idx * (level == 3 ? 16u : 8u) +
                          (level == 3 ? 8u : 0u);

        entry = node[byte_off / 8u];
        if (entry == 0)
            return NVIDIA_MMU_ERR_NOT_MAPPED;
        child = ((entry & ~(uint64_t)0xff) >> 8) << 12;
        if (child == 0)
            return NVIDIA_MMU_ERR_NOT_MAPPED;
        node = (uint64_t *)arena_page((nvidia_mmu_arena_t *)arena, child);
    }

    entry = node[(((size_t)(va >> 12) & 511u) * 8u) / 8u];
    if (entry == 0)
        return NVIDIA_MMU_ERR_NOT_MAPPED;

    *pte_out = entry;
    return NVIDIA_MMU_OK;
}

/* ── VRAM allocator ──────────────────────────────────────────────────────── */

void nvidia_vram_init(nvidia_vram_t *vram, uint64_t base, uint64_t size) {
    if (!vram)
        return;
    zero_bytes(vram, sizeof(*vram));
    vram->base = base;
    vram->size = size;
    vram->initialized = 1;
}

void nvidia_vram_reset(nvidia_vram_t *vram) {
    if (!vram || !vram->initialized)
        return;
    vram->offset = 0;
    vram->peak = 0;
}

uint64_t nvidia_vram_used_bytes(const nvidia_vram_t *vram) {
    return vram ? vram->offset : 0;
}

uint64_t nvidia_vram_free_bytes(const nvidia_vram_t *vram) {
    if (!vram || !vram->initialized || vram->offset > vram->size)
        return 0;
    return vram->size - vram->offset;
}

int nvidia_vram_alloc(nvidia_vram_t *vram, uint64_t bytes,
                      uint64_t align, uint64_t *phys_out) {
    uint64_t start, end;

    if (!vram || !vram->initialized || !phys_out || bytes == 0)
        return 0;

    if (align < NV_PAGE)
        align = NV_PAGE;
    if (!is_power_of_two(align))
        return 0;

    /* Round the current offset up without overflowing. */
    if (vram->offset > ~(uint64_t)0 - (align - 1u))
        return 0;
    start = (vram->offset + align - 1u) & ~(align - 1u);
    if (start > vram->size)
        return 0;
    if (bytes > vram->size - start)
        return 0;

    end = start + bytes;
    *phys_out = vram->base + start;
    vram->offset = end;
    if (end > vram->peak)
        vram->peak = end;
    return 1;
}

/* ── pushbuffer ──────────────────────────────────────────────────────────── */

uint32_t nvidia_method_inc(uint32_t subch, uint32_t method, uint32_t count) {
    return (1u << 29)
         | ((count & 0x1fffu) << 16)
         | ((subch & 0x7u) << 13)
         | ((method >> 2) & 0xfffu);
}

uint32_t nvidia_method_noninc(uint32_t subch, uint32_t method, uint32_t count) {
    return (3u << 29)
         | ((count & 0x1fffu) << 16)
         | ((subch & 0x7u) << 13)
         | ((method >> 2) & 0xfffu);
}

uint32_t nvidia_method_immd(uint32_t subch, uint32_t method, uint32_t value) {
    return (4u << 29)
         | ((value & 0x1fffu) << 16)
         | ((subch & 0x7u) << 13)
         | ((method >> 2) & 0xfffu);
}

uint32_t nvidia_gpfifo_entry_lo(uint64_t va) {
    return (uint32_t)(va & ~(uint64_t)3u);
}

uint32_t nvidia_gpfifo_entry_hi(uint64_t va, uint32_t dwords, int priv_kernel) {
    return (((uint32_t)(va >> 32) & 0xffu)
          | ((uint32_t)(priv_kernel ? 1u : 0u) << 8)
          | ((dwords & 0x1fffffu) << 10));
}

static int push_word(nvidia_push_t *push, uint32_t word) {
    if (!push || push->len >= NVIDIA_PUSH_DWORDS) {
        if (push)
            push->overflow = 1;
        return 0;
    }
    push->words[push->len++] = word;
    return 1;
}

static int push_inc(nvidia_push_t *push, uint32_t subch, uint32_t method,
                    uint32_t count) {
    return push_word(push, nvidia_method_inc(subch, method, count));
}

void nvidia_push_init(nvidia_push_t *push) {
    if (!push)
        return;
    push->len = 0;
    push->overflow = 0;
}

size_t nvidia_push_len(const nvidia_push_t *push) {
    return push ? push->len : 0;
}

int nvidia_push_overflowed(const nvidia_push_t *push) {
    return push ? push->overflow : 1;
}

/* Copy-Engine method offsets and flags (clc3b5.h / uvm_volta_ce.c). */
#define CE_METHOD_SET_OBJECT        0x0000u
#define CE_METHOD_SET_SEMAPHORE_A   0x0240u
#define CE_METHOD_SET_SRC_PHYS_MODE 0x0260u
#define CE_METHOD_SET_DST_PHYS_MODE 0x0264u
#define CE_METHOD_LAUNCH_DMA        0x0300u
#define CE_METHOD_OFFSET_IN_UPPER   0x0400u
#define CE_METHOD_OFFSET_OUT_UPPER  0x0408u
#define CE_METHOD_LINE_LENGTH_IN    0x0418u
#define CE_METHOD_SET_REMAP_CONST_A 0x0700u

#define CE_PHYS_MODE_LOCAL_FB       0x0u
#define CE_REMAP_COMPONENTS_8B      0x01030054u
#define CE_MAX_CHUNK_BYTES          (256ull * 1024ull * 1024ull)

#define CE_LAUNCH_TRANSFER_NON_PIPELINED (2u << 0)
#define CE_LAUNCH_FLUSH_ENABLE           (1u << 2)
#define CE_LAUNCH_SEMAPHORE_ONE_WORD     (1u << 3)
#define CE_LAUNCH_SRC_PITCH              (1u << 7)
#define CE_LAUNCH_DST_PITCH              (1u << 8)
#define CE_LAUNCH_REMAP_ENABLE           (1u << 10)
#define CE_LAUNCH_SRC_PHYSICAL           (1u << 12)
#define CE_LAUNCH_DST_PHYSICAL           (1u << 13)

#define CE_LAUNCH_MEMSET        (CE_LAUNCH_TRANSFER_NON_PIPELINED | \
                                 CE_LAUNCH_SRC_PITCH | \
                                 CE_LAUNCH_DST_PITCH | \
                                 CE_LAUNCH_REMAP_ENABLE | \
                                 CE_LAUNCH_DST_PHYSICAL)
#define CE_LAUNCH_MEMSET_FLUSH  (CE_LAUNCH_MEMSET | CE_LAUNCH_FLUSH_ENABLE)
#define CE_LAUNCH_MEMCOPY       (CE_LAUNCH_TRANSFER_NON_PIPELINED | \
                                 CE_LAUNCH_SRC_PITCH | \
                                 CE_LAUNCH_DST_PITCH | \
                                 CE_LAUNCH_SRC_PHYSICAL | \
                                 CE_LAUNCH_DST_PHYSICAL)
#define CE_LAUNCH_MEMCOPY_FLUSH (CE_LAUNCH_MEMCOPY | CE_LAUNCH_FLUSH_ENABLE)
#define CE_LAUNCH_SEM_RELEASE   (CE_LAUNCH_FLUSH_ENABLE | \
                                 CE_LAUNCH_SEMAPHORE_ONE_WORD)

static int ce_semaphore_release(nvidia_push_t *push, uint64_t sem_va,
                                uint32_t seq) {
    return push_inc(push, NVIDIA_SUBCH_CE, CE_METHOD_SET_SEMAPHORE_A, 3)
        && push_word(push, (uint32_t)((sem_va >> 32) & 0x1ffffu))
        && push_word(push, (uint32_t)sem_va)
        && push_word(push, seq)
        && push_inc(push, NVIDIA_SUBCH_CE, CE_METHOD_LAUNCH_DMA, 1)
        && push_word(push, CE_LAUNCH_SEM_RELEASE);
}

int nvidia_ce_init(nvidia_push_t *push, uint32_t class_id,
                   uint64_t sem_va, uint32_t seq) {
    if (!push)
        return -1;
    if (!push_inc(push, NVIDIA_SUBCH_CE, CE_METHOD_SET_OBJECT, 1) ||
        !push_word(push, class_id) ||
        !ce_semaphore_release(push, sem_va, seq))
        return -1;
    return 0;
}

int nvidia_ce_memset(nvidia_push_t *push, uint64_t dst, uint64_t bytes,
                     uint32_t value, uint64_t sem_va, uint32_t seq,
                     uint64_t *covered) {
    uint64_t total, elems;

    if (!push || !covered || bytes == 0)
        return -1;
    /* The 8-byte element path writes `value` twice per element, so a
     * non-multiple tail would require the byte path, which only fills one
     * byte.  Callers align their framebuffer ranges instead. */
    if ((dst & 7u) != 0 || (bytes & 7u) != 0)
        return -1;

    total = bytes > CE_MAX_CHUNK_BYTES ? CE_MAX_CHUNK_BYTES : bytes;
    elems = total / 8u;

    if (!push_inc(push, NVIDIA_SUBCH_CE, CE_METHOD_SET_DST_PHYS_MODE, 1) ||
        !push_word(push, CE_PHYS_MODE_LOCAL_FB) ||
        !push_inc(push, NVIDIA_SUBCH_CE, CE_METHOD_SET_REMAP_CONST_A, 3) ||
        !push_word(push, value) ||
        !push_word(push, value) ||
        !push_word(push, CE_REMAP_COMPONENTS_8B) ||
        !push_inc(push, NVIDIA_SUBCH_CE, CE_METHOD_OFFSET_OUT_UPPER, 2) ||
        !push_word(push, (uint32_t)((dst >> 32) & 0x1ffffu)) ||
        !push_word(push, (uint32_t)dst) ||
        !push_inc(push, NVIDIA_SUBCH_CE, CE_METHOD_LINE_LENGTH_IN, 1) ||
        !push_word(push, (uint32_t)elems) ||
        !push_inc(push, NVIDIA_SUBCH_CE, CE_METHOD_LAUNCH_DMA, 1) ||
        !push_word(push, CE_LAUNCH_MEMSET_FLUSH) ||
        !ce_semaphore_release(push, sem_va, seq))
        return -1;

    *covered = total;
    return 0;
}

int nvidia_ce_memcopy(nvidia_push_t *push, uint64_t dst, uint64_t src,
                      uint64_t bytes, uint64_t sem_va, uint32_t seq,
                      uint64_t *covered) {
    uint64_t total;

    if (!push || !covered || bytes == 0)
        return -1;

    total = bytes > CE_MAX_CHUNK_BYTES ? CE_MAX_CHUNK_BYTES : bytes;

    /* SRC and DST phys modes are adjacent methods: one header, two words. */
    if (!push_inc(push, NVIDIA_SUBCH_CE, CE_METHOD_SET_SRC_PHYS_MODE, 2) ||
        !push_word(push, CE_PHYS_MODE_LOCAL_FB) ||
        !push_word(push, CE_PHYS_MODE_LOCAL_FB) ||
        !push_inc(push, NVIDIA_SUBCH_CE, CE_METHOD_OFFSET_IN_UPPER, 4) ||
        !push_word(push, (uint32_t)((src >> 32) & 0x1ffffu)) ||
        !push_word(push, (uint32_t)src) ||
        !push_word(push, (uint32_t)((dst >> 32) & 0x1ffffu)) ||
        !push_word(push, (uint32_t)dst) ||
        !push_inc(push, NVIDIA_SUBCH_CE, CE_METHOD_LINE_LENGTH_IN, 1) ||
        !push_word(push, (uint32_t)total) ||
        !push_inc(push, NVIDIA_SUBCH_CE, CE_METHOD_LAUNCH_DMA, 1) ||
        !push_word(push, CE_LAUNCH_MEMCOPY_FLUSH) ||
        !ce_semaphore_release(push, sem_va, seq))
        return -1;

    *covered = total;
    return 0;
}

/* ── firmware names ──────────────────────────────────────────────────────── */

const char *nvidia_gsp_firmware_path(nvidia_arch_family_t family) {
    switch (family) {
    case NVIDIA_FAMILY_TURING:
        /* TU10x/TU11x and GA100 share the TU10x GSP-RM container. */
        return "nvidia/580.178.04/gsp_tu10x.bin";

    case NVIDIA_FAMILY_AMPERE:
    case NVIDIA_FAMILY_ADA:
    case NVIDIA_FAMILY_HOPPER:
    case NVIDIA_FAMILY_BLACKWELL1:
    case NVIDIA_FAMILY_BLACKWELL2:
        return "nvidia/580.178.04/gsp_ga10x.bin";

    default:
        /* Maxwell/Pascal/Volta predate GSP-RM and use other ucode paths;
         * Rubin is newer than the vendored 580 driver. */
        return 0;
    }
}
