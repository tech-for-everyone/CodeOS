/* Host-side verification for the in-tree ArkUI runtime.
 *
 * Compiled with the host libc so layout, render and input can be checked in
 * milliseconds, while the very same sources are compiled freestanding into
 * /bin/ace-layout.  ARKUI_TEST_MUTANT flips one expectation; run_tests.sh
 * requires that build to fail, so a passing test cannot be a tautology.
 */
#include "arkui.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    int fills;
    int texts;
    int last_color;
} Record;

static void rec_fill(void *ctx, int x, int y, int w, int h, uint32_t color)
{
    Record *r = (Record *)ctx;
    (void)x; (void)y; (void)h;
    if (w > 0)
        r->fills++;
    r->last_color = (int)color;
}

static void rec_text(void *ctx, int x, int y, uint32_t color, const char *s)
{
    Record *r = (Record *)ctx;
    (void)x; (void)y; (void)color;
    if (s && *s)
        r->texts++;
}

static int failures;

static void expect(const char *what, int got, int want)
{
#ifdef ARKUI_TEST_MUTANT
    /* The mutant disagrees with exactly one measurement. */
    int ok = (strcmp(what, "d.x") == 0) ? 0 : (got == want);
#else
    int ok = (got == want);
#endif
    printf("arkui: %-28s got %4d want %4d %s\n", what, got, want,
           ok ? "ok" : "FAIL");
    if (!ok)
        failures++;
}

static int toggled;

static int on_click(ArkNode *n, int lx, int ly, void *user)
{
    (void)n; (void)lx; (void)ly; (void)user;
    toggled = 1;
    return 1;
}

int main(void)
{
    ArkNode *root = ark_node(ARK_COLUMN, 0, "root");
    ark_size_fill(&root->style.width);
    ark_size_fill(&root->style.height);
    root->style.background = 0xFF101018u;

    ArkNode *a = ark_node(ARK_TEXT, 1, "a");
    ark_size_fixed(&a->style.width, 100);
    ark_size_fixed(&a->style.height, 50);
    ArkNode *b = ark_node(ARK_TEXT, 2, "b");
    ark_size_fixed(&b->style.width, 100);
    ark_size_fixed(&b->style.height, 50);

    ArkNode *row = ark_node(ARK_ROW, 3, "row");
    ArkNode *c = ark_node(ARK_BUTTON, 4, "c");
    ark_size_fixed(&c->style.width, 80);
    ark_size_fixed(&c->style.height, 60);
    ArkNode *d = ark_node(ARK_BUTTON, 5, "d");
    ark_size_fixed(&d->style.width, 80);
    ark_size_fixed(&d->style.height, 60);
    d->on_click = on_click;
    ark_add(row, c);
    ark_add(row, d);

    ArkNode *e = ark_node(ARK_TEXT, 6, "e");
    ark_size_fixed(&e->style.width, 100);
    ark_size_fixed(&e->style.height, 50);

    ArkNode *div = ark_node(ARK_DIVIDER, 7, "div");
    ark_size_fill(&div->style.width);
    ark_size_fixed(&div->style.height, 2);

    ArkNode *flex = ark_node(ARK_SPACER, 8, "flex");
    flex->style.grow = 1;
    flex->style.height = (ArkSize){ ARK_FIXED, 0 };

    ark_add(root, a);
    ark_add(root, b);
    ark_add(root, row);
    ark_add(root, e);
    ark_add(root, div);
    ark_add(root, flex);

    ark_layout(root, 360, 640);

    expect("root width", root->w, 360);
    expect("root height", root->h, 640);
    expect("a.y", a->y, 0);
    expect("b.y", b->y, 50);
    expect("row.y", row->y, 100);
    expect("e.y", e->y, 160);
    expect("c.x", c->x, 0);
    expect("d.x", d->x, 80);
    expect("row width", row->w, 160);
    expect("row height", row->h, 60);
    expect("div width", div->w, 360);
    expect("flex takes remainder", flex->h, 640 - (50 + 50 + 60 + 50 + 2));
    expect("node count", ark_node_count(root), 9);

    int bx = 0, by = 0, bw = 0, bh = 0;
    ark_bounds(d, &bx, &by, &bw, &bh);
    expect("d absolute x", bx, 80);
    expect("d absolute y", by, 100);
    expect("d absolute w", bw, 80);
    expect("d absolute h", bh, 60);

    ArkNode *hit = ark_hit_test(root, 100, 120, NULL, NULL);
    expect("hit test picks d", hit == d ? 1 : 0, 1);
    expect("pointer delivers click", ark_pointer(root, 100, 120, 1), 1);
    expect("click handler ran", toggled, 1);

    Record rec;
    memset(&rec, 0, sizeof(rec));
    ArkCanvas canvas = { rec_fill, rec_text, &rec };
    ark_render(root, &canvas, 0, 0);
    expect("render emitted rects", rec.fills > 0 ? 1 : 0, 1);
    expect("render emitted text", rec.texts, 5);
    expect("render used ARGB", rec.last_color != 0 ? 1 : 0, 1);

    ark_destroy(root);
    printf("arkui: %s (%d failure(s))\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
