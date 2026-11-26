/* arkui.h — a small, declarative UI tree/layout engine for CodeOS.
 *
 * This is the in-tree ArkUI runtime.  It is deliberately freestanding: the
 * same sources are compiled into a host test binary and into the CodeOS
 * userspace ELF /bin/ace-layout, so nothing here may call into a C++ runtime,
 * TLS, pthreads, or libm.  Integer arithmetic only, and a fixed child table
 * so no realloc() is needed.
 *
 * The tree follows the ArkUI shape: a root container with Column/Row
 * containers and leaf components (Text, Button, Divider, Spacer).  Layout is
 * a measure pass followed by a placement pass; rendering is expressed as
 * canvas callbacks so the same scene can be painted to a host surface or to
 * CodeOS's window-manager protocol.
 */
#ifndef ARKUI_H
#define ARKUI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ARK_MAX_CHILDREN 16

typedef enum {
    ARK_COLUMN = 0,
    ARK_ROW,
    ARK_TEXT,
    ARK_BUTTON,
    ARK_DIVIDER,
    ARK_SPACER,
    ARK_STACK
} ArkNodeKind;

typedef enum {
    ARK_AUTO = 0,   /* size from content */
    ARK_FIXED,      /* exact size in logical pixels */
    ARK_FILL        /* take what the parent offers */
} ArkSizeMode;

typedef struct {
    ArkSizeMode mode;
    int value;
} ArkSize;

enum {
    ARK_ALIGN_START = 0,
    ARK_ALIGN_CENTER,
    ARK_ALIGN_END,
    ARK_ALIGN_STRETCH
};

typedef struct {
    ArkSize width;
    ArkSize height;
    int padding_top, padding_right, padding_bottom, padding_left;
    int margin_top, margin_right, margin_bottom, margin_left;
    int gap;                 /* space between siblings on the main axis */
    int grow;                /* flex weight for leftover main-axis space */
    int align;               /* cross-axis alignment of children */
    uint32_t background;     /* ARGB, 0 = transparent */
    uint32_t foreground;     /* ARGB text / border colour */
    int text_size;           /* glyph cell height, 0 means default (16) */
} ArkStyle;

typedef struct ArkNode ArkNode;

typedef int (*ArkClickHandler)(ArkNode *node, int local_x, int local_y,
                               void *user);
typedef int (*ArkKeyHandler)(ArkNode *node, int key, int pressed, void *user);

struct ArkNode {
    ArkNodeKind kind;
    int id;
    const char *text;
    ArkStyle style;

    ArkNode *children[ARK_MAX_CHILDREN];
    int children_len;
    ArkNode *parent;

    /* Layout output, relative to the parent's content box. */
    int x, y, w, h;
    int visible;

    void *user;
    ArkClickHandler on_click;
    ArkKeyHandler on_key;
};

/* ── tree ─────────────────────────────────────────────────────────────── */
ArkNode *ark_node(ArkNodeKind kind, int id, const char *text);
void ark_destroy(ArkNode *node);
int ark_add(ArkNode *parent, ArkNode *child);
ArkNode *ark_find(const ArkNode *root, int id);
int ark_node_count(const ArkNode *root);

/* ── style helpers ───────────────────────────────────────────────────── */
void ark_size_fixed(ArkSize *size, int value);
void ark_size_fill(ArkSize *size);
void ark_padding(ArkStyle *style, int top, int right, int bottom, int left);
void ark_margin(ArkStyle *style, int top, int right, int bottom, int left);

/* ── layout ──────────────────────────────────────────────────────────── */
/* Measures and places the whole tree into an avail_w x avail_h box. */
void ark_layout(ArkNode *root, int avail_w, int avail_h);
/* Absolute rect of a node after layout (walks the ancestor chain). */
void ark_bounds(const ArkNode *node, int *x, int *y, int *w, int *h);

/* ── rendering ───────────────────────────────────────────────────────── */
typedef struct {
    void (*fill_rect)(void *ctx, int x, int y, int w, int h,
                      uint32_t color);
    void (*draw_text)(void *ctx, int x, int y, uint32_t color,
                      const char *text);
    void *ctx;
} ArkCanvas;

void ark_render(const ArkNode *root, const ArkCanvas *canvas,
                int origin_x, int origin_y);

/* ── input ───────────────────────────────────────────────────────────── */
/* Hit test in absolute coordinates; returns the deepest visible node. */
ArkNode *ark_hit_test(ArkNode *root, int px, int py,
                      int *local_x, int *local_y);
/* Delivers a pointer press/release to the clicked component. */
int ark_pointer(ArkNode *root, int x, int y, int pressed);
/* Delivers a key code; returns 1 when a component consumed it. */
int ark_key(ArkNode *root, int key, int pressed);

#ifdef __cplusplus
}
#endif

#endif /* ARKUI_H */
