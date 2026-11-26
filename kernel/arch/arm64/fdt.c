/* Minimal Flattened Device Tree parser for the freestanding ARM64 kernel.
 *
 * The DTB is big-endian and sits at the address passed in x0 by QEMU, the
 * Raspberry Pi firmware or U-Boot.  This reader deliberately does just enough
 * to discover the board, UART, VideoCore mailbox and /chosen console; it is
 * not a general-purpose libfdt replacement. */

#include "fdt.h"
#include "../kernel/string.h"

#define FDT_MAGIC       0xd00dfeedU
#define FDT_BEGIN_NODE  1U
#define FDT_END_NODE    2U
#define FDT_PROP        3U
#define FDT_NOP         4U
#define FDT_END         9U

#define FDT_MAX_DEPTH   16
#define FDT_MAX_CELLS   4

typedef struct {
    uint8_t *dtb;
    uint8_t *structure;
    uint32_t structure_size;
    uint8_t *strings;
    uint32_t strings_size;
    int valid;
} fdt_state_t;

static fdt_state_t fdt;

/* One entry per open node.  Cells describe the address space this node uses
 * for its children; `ranges` maps that child space into its parent's space. */
typedef struct {
    uint32_t addr_cells;
    uint32_t size_cells;
    uint8_t *ranges;
    uint32_t ranges_len;
} fdt_level_t;

typedef struct {
    fdt_level_t level[FDT_MAX_DEPTH];
    int depth;
    uint8_t *compatible;
    uint32_t compatible_len;
    uint8_t *reg;
    uint32_t reg_len;
    uint8_t *status;
    uint32_t status_len;
    uint8_t *stdout_path;
    uint32_t stdout_path_len;
    uint32_t clock_freq;
} fdt_walk_t;

static uint32_t fdt_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static int fdt_in_struct(const uint8_t *p, uint32_t len) {
    if (!fdt.valid || !p) return 0;
    uintptr_t start = (uintptr_t)fdt.structure;
    uintptr_t at = (uintptr_t)p;
    if (at < start) return 0;
    if (at - start > fdt.structure_size) return 0;
    return (uint64_t)(at - start) + len <= fdt.structure_size;
}

static uint64_t fdt_read_cells(const uint8_t *p, uint32_t cells) {
    uint64_t value = 0;
    for (uint32_t i = 0; i < cells && i < FDT_MAX_CELLS; i++)
        value = (value << 32) | fdt_be32(p + i * 4);
    return value;
}

static const char *fdt_prop_name(uint32_t nameoff) {
    if (!fdt.strings || nameoff >= fdt.strings_size) return "";
    const char *s = (const char *)(fdt.strings + nameoff);
    uint32_t max = fdt.strings_size - nameoff;
    for (uint32_t i = 0; i < max; i++)
        if (s[i] == '\0') return i ? s : "";
    return "";
}

static int fdt_list_has(const uint8_t *data, uint32_t len, const char *want) {
    if (!data || !want) return 0;
    uint32_t start = 0;
    for (uint32_t i = 0; i <= len; i++) {
        if (i == len || data[i] == '\0') {
            if (i > start && strcmp((const char *)(data + start), want) == 0)
                return 1;
            start = i + 1;
        }
    }
    return 0;
}

static int fdt_status_ok(const fdt_walk_t *w) {
    if (!w->status || w->status_len == 0) return 1;
    return strcmp((const char *)w->status, "disabled") != 0 &&
           strcmp((const char *)w->status, "fail") != 0;
}

static void fdt_walk_init(fdt_walk_t *w) {
    memset(w, 0, sizeof(*w));
    /* DTSpec defaults when a node does not specify the cells. */
    w->level[0].addr_cells = 2;
    w->level[0].size_cells = 1;
    w->depth = 0;
}

static void fdt_level_push(fdt_walk_t *w) {
    if (w->depth + 1 >= FDT_MAX_DEPTH) return;
    fdt_level_t parent = w->level[w->depth];
    w->depth++;
    w->level[w->depth] = parent; /* inherit #address-cells/#size-cells */
    w->level[w->depth].ranges = NULL;
    w->level[w->depth].ranges_len = 0;
}

/* Translate one address from a child space (described by `level`) into the
 * parent space.  `parent_cells` is the #address-cells of the parent bus. */
static uint64_t fdt_translate_one(const fdt_level_t *level, uint32_t parent_cells,
                                  uint64_t child_addr) {
    if (!level->ranges || level->ranges_len == 0) return child_addr;

    uint32_t child_cells = level->addr_cells;
    uint32_t size_cells = level->size_cells;
    if (child_cells == 0 || child_cells > FDT_MAX_CELLS ||
        parent_cells == 0 || parent_cells > FDT_MAX_CELLS)
        return child_addr;

    uint32_t tuple = child_cells + parent_cells + size_cells;
    if (tuple == 0) return child_addr;

    const uint8_t *p = level->ranges;
    uint32_t left = level->ranges_len;
    while (left >= tuple * 4) {
        uint64_t bus = fdt_read_cells(p, child_cells);
        uint64_t parent = fdt_read_cells(p + child_cells * 4, parent_cells);
        uint64_t size = fdt_read_cells(p + (child_cells + parent_cells) * 4,
                                       size_cells);
        if (child_addr >= bus && child_addr < bus + size)
            return parent + (child_addr - bus);
        p += tuple * 4;
        left -= tuple * 4;
    }
    return child_addr;
}

static uint64_t fdt_translate_addr(const fdt_walk_t *w, uint64_t addr) {
    /* w->level[depth] is the matching node; its parent is depth-1. */
    for (int i = w->depth - 1; i >= 0; i--) {
        uint32_t parent_cells = (i > 0) ? w->level[i - 1].addr_cells : 2;
        addr = fdt_translate_one(&w->level[i], parent_cells, addr);
    }
    return addr;
}

static void fdt_capture_prop(fdt_walk_t *w, const char *name,
                             uint8_t *data, uint32_t len) {
    if (strcmp(name, "compatible") == 0) {
        w->compatible = data;
        w->compatible_len = len;
    } else if (strcmp(name, "reg") == 0) {
        w->reg = data;
        w->reg_len = len;
    } else if (strcmp(name, "status") == 0) {
        w->status = data;
        w->status_len = len;
    } else if (strcmp(name, "stdout-path") == 0) {
        w->stdout_path = data;
        w->stdout_path_len = len;
    } else if (strcmp(name, "#address-cells") == 0 && len >= 4) {
        uint32_t cells = fdt_be32(data);
        if (cells <= FDT_MAX_CELLS) w->level[w->depth].addr_cells = cells;
    } else if (strcmp(name, "#size-cells") == 0 && len >= 4) {
        uint32_t cells = fdt_be32(data);
        if (cells <= FDT_MAX_CELLS) w->level[w->depth].size_cells = cells;
    } else if (strcmp(name, "ranges") == 0) {
        w->level[w->depth].ranges = data;
        w->level[w->depth].ranges_len = len;
    } else if (strcmp(name, "clock-frequency") == 0 && len >= 4) {
        w->clock_freq = fdt_be32(data);
    }
}

static void fdt_reset_node(fdt_walk_t *w) {
    w->compatible = NULL;
    w->compatible_len = 0;
    w->reg = NULL;
    w->reg_len = 0;
    w->status = NULL;
    w->status_len = 0;
    w->stdout_path = NULL;
    w->stdout_path_len = 0;
    w->clock_freq = 0;
}

/* Walk the tree.  `match` is checked against each node's compatible list;
 * when found, `out` receives the translated first reg entry.  `node_name` and
 * `prop_name` filters let callers read a single property from a named node. */
static int fdt_walk(const char *match, fdt_device_t *out) {
    if (!fdt.valid || !match || !out) return 0;
    fdt_walk_t w;
    fdt_walk_init(&w);

    uint8_t *p = fdt.structure;
    uint8_t *end = fdt.structure + fdt.structure_size;
    int found = 0;

    while (p + 4 <= end) {
        uint32_t token = fdt_be32(p);
        p += 4;

        if (token == FDT_BEGIN_NODE) {
            if (w.depth + 1 >= FDT_MAX_DEPTH) return 0;
            uint8_t *name = p;
            uint32_t n = 0;
            while (p + n < end && p[n] != '\0' && n < 128) n++;
            p += (n + 4) & ~3U;
            fdt_level_push(&w);
            fdt_reset_node(&w);
            (void)name;
        } else if (token == FDT_PROP) {
            if (p + 8 > end) return 0;
            uint32_t len = fdt_be32(p);
            uint32_t nameoff = fdt_be32(p + 4);
            p += 8;
            if (!fdt_in_struct(p, (len + 3) & ~3U)) return 0;
            fdt_capture_prop(&w, fdt_prop_name(nameoff), p, len);
            p += (len + 3) & ~3U;
        } else if (token == FDT_END_NODE) {
            if (match && !found && fdt_status_ok(&w) &&
                fdt_list_has(w.compatible, w.compatible_len, match) && out) {
                uint32_t ac = (w.depth > 0) ? w.level[w.depth - 1].addr_cells : 2;
                uint32_t sc = (w.depth > 0) ? w.level[w.depth - 1].size_cells : 1;
                uint32_t pair = (ac + sc) * 4;
                if (w.reg && w.reg_len >= pair) {
                    out->addr = fdt_translate_addr(&w, fdt_read_cells(w.reg, ac));
                    out->size = fdt_read_cells(w.reg + ac * 4, sc);
                    out->clock_freq = w.clock_freq;
                    found = 1;
                }
            }
            if (w.depth > 0) w.depth--;
        } else if (token == FDT_END) {
            break;
        } else if (token != FDT_NOP) {
            return 0;
        }
    }
    return found;
}

void fdt_init(void *dtb) {
    memset(&fdt, 0, sizeof(fdt));
    if (!dtb) return;
    uint8_t *base = (uint8_t *)dtb;
    if (fdt_be32(base) != FDT_MAGIC) return;

    /* FDT header (v17): off_dt_strings is at +12; size_dt_struct is at +36.
     * Confusing those two makes every property name resolve to "". */
    uint32_t totalsize = fdt_be32(base + 4);
    uint32_t struct_off = fdt_be32(base + 8);
    uint32_t strings_off = fdt_be32(base + 12);
    uint32_t strings_size = fdt_be32(base + 32);
    uint32_t struct_size = fdt_be32(base + 36);

    if (totalsize < 40 || struct_off < 40 || struct_size == 0 ||
        (uint64_t)struct_off + struct_size > totalsize ||
        (uint64_t)strings_off + strings_size > totalsize)
        return;

    fdt.dtb = base;
    fdt.structure = base + struct_off;
    fdt.structure_size = struct_size;
    fdt.strings = base + strings_off;
    fdt.strings_size = strings_size;
    fdt.valid = 1;
}

int fdt_valid(void) { return fdt.valid; }

int fdt_root_has_compatible(const char *compat) {
    if (!fdt.valid || !compat) return 0;
    uint8_t *p = fdt.structure;
    uint8_t *end = fdt.structure + fdt.structure_size;
    int at_root = 0;

    while (p + 4 <= end) {
        uint32_t token = fdt_be32(p);
        p += 4;
        if (token == FDT_BEGIN_NODE) {
            if (at_root) return 0; /* left the root node */
            at_root = 1;
            uint32_t n = 0;
            while (p + n < end && p[n] != '\0' && n < 128) n++;
            p += (n + 4) & ~3U;
        } else if (token == FDT_PROP && at_root) {
            if (p + 8 > end) return 0;
            uint32_t len = fdt_be32(p);
            uint32_t nameoff = fdt_be32(p + 4);
            p += 8;
            if (!fdt_in_struct(p, (len + 3) & ~3U)) return 0;
            if (strcmp(fdt_prop_name(nameoff), "compatible") == 0)
                return fdt_list_has(p, len, compat);
            p += (len + 3) & ~3U;
        } else if (token == FDT_NOP) {
            continue;
        } else {
            return 0;
        }
    }
    return 0;
}

int fdt_find_compatible(const char *compat, fdt_device_t *out) {
    return fdt_walk(compat, out);
}

int fdt_get_stdout_path(char *buf, size_t len) {
    if (!buf || len == 0) return 0;
    memset(buf, 0, len);

    /* /chosen is a direct child of the root.  Track the node name so other
     * stdout-path-looking properties elsewhere cannot satisfy the lookup. */
    if (!fdt.valid) return 0;
    uint8_t *p = fdt.structure;
    uint8_t *end = fdt.structure + fdt.structure_size;
    int depth = 0;
    int in_chosen = 0;
    char name[128];

    while (p + 4 <= end) {
        uint32_t token = fdt_be32(p);
        p += 4;
        if (token == FDT_BEGIN_NODE) {
            uint32_t n = 0;
            while (p + n < end && p[n] != '\0' && n < sizeof(name) - 1) {
                name[n] = (char)p[n];
                n++;
            }
            name[n] = '\0';
            p += (n + 4) & ~3U;
            depth++;
            in_chosen = (depth == 2 && strcmp(name, "chosen") == 0);
        } else if (token == FDT_PROP) {
            if (p + 8 > end) return 0;
            uint32_t plen = fdt_be32(p);
            uint32_t nameoff = fdt_be32(p + 4);
            p += 8;
            if (!fdt_in_struct(p, (plen + 3) & ~3U)) return 0;
            const char *prop = fdt_prop_name(nameoff);
            if (in_chosen && strcmp(prop, "stdout-path") == 0) {
                uint32_t take = plen < len - 1 ? plen : len - 1;
                memcpy(buf, p, take);
                buf[take] = '\0';
                char *colon = strchr(buf, ':');
                if (colon) *colon = '\0';
                return buf[0] ? 1 : 0;
            }
            p += (plen + 3) & ~3U;
        } else if (token == FDT_END_NODE) {
            if (in_chosen) in_chosen = 0;
            if (depth > 0) depth--;
        } else if (token == FDT_END) {
            break;
        } else if (token != FDT_NOP) {
            return 0;
        }
    }
    return 0;
}
