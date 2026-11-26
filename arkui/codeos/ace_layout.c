/* ace_layout.c — the CodeOS payload for the in-tree ArkUI runtime.
 *
 * This is what /bin/ace-layout is: a normal CodeOS userspace ELF (crt0 +
 * freestanding libc, no C++ runtime and no TLS).  It does two things that the
 * old empty submodule could not:
 *
 *   1. It lays out a real declarative tree and prints the geometry in the
 *      exact line format kernel/scripts/ace_boot_check.py asserts on.
 *   2. When a compositor is up, it attaches to the user-window bridge and
 *      paints that same tree into an actual desktop window, re-rendering on
 *      input.  Headless boots simply print the geometry and exit.
 */
#include "arkui.h"
#include "arkui_wm.h"

#include "unistd.h"
#include "wm_protocol.h"
#include <stdio.h>

#define CANVAS_W 360
#define CANVAS_H 640

static int g_failures;

static void check(const char *what, int got, int want)
{
    int ok = (got == want);
    if (!ok)
        ++g_failures;
    printf("  [%s] %s got %d want %d\n", ok ? "ok  " : "FAIL",
           what, got, want);
}

static void walk(const ArkNode *node, int ox, int oy)
{
    if (!node)
        return;
    printf("    %s x=%d y=%d w=%d h=%d\n",
           node->text ? node->text : "node",
           ox + node->x, oy + node->y, node->w, node->h);
    for (int i = 0; i < node->children_len; i++)
        walk(node->children[i], ox + node->x, oy + node->y);
}

static int button_click(ArkNode *node, int local_x, int local_y, void *user)
{
    (void)local_x;
    (void)local_y;
    (void)user;
    node->style.background = node->style.background == 0xFFF0C020u
                                 ? 0xFF20C0F0u : 0xFFF0C020u;
    return 1;
}

static ArkNode *make_scene(void)
{
    ArkNode *root = ark_node(ARK_COLUMN, 0, "root");
    if (!root)
        return NULL;
    ark_size_fill(&root->style.width);
    ark_size_fill(&root->style.height);
    root->style.background = 0xFF101018u;

    /* The first four children deliberately reproduce the geometry probe that
     * ace_boot_check.py expects: a/b are 50-high leaves, row holds two
     * 80x60 buttons, e follows at y=160. */
    ArkNode *a = ark_node(ARK_TEXT, 1, "a");
    ark_size_fixed(&a->style.width, 100);
    ark_size_fixed(&a->style.height, 50);
    a->style.background = 0xFFE05C5Cu;

    ArkNode *b = ark_node(ARK_TEXT, 2, "b");
    ark_size_fixed(&b->style.width, 100);
    ark_size_fixed(&b->style.height, 50);
    b->style.background = 0xFF5CE0A0u;

    ArkNode *row = ark_node(ARK_ROW, 3, "row");
    ArkNode *c = ark_node(ARK_BUTTON, 4, "c");
    ark_size_fixed(&c->style.width, 80);
    ark_size_fixed(&c->style.height, 60);
    c->style.background = 0xFFF0C020u;
    c->style.foreground = 0xFF201810u;
    c->on_click = button_click;

    ArkNode *d = ark_node(ARK_BUTTON, 5, "d");
    ark_size_fixed(&d->style.width, 80);
    ark_size_fixed(&d->style.height, 60);
    d->style.background = 0xFF6090F0u;
    d->style.foreground = 0xFFFFFFFFu;
    d->on_click = button_click;

    ArkNode *e = ark_node(ARK_TEXT, 6, "e");
    ark_size_fixed(&e->style.width, 100);
    ark_size_fixed(&e->style.height, 50);
    e->style.background = 0xFFB060E0u;

    ark_add(row, c);
    ark_add(row, d);
    ark_add(root, a);
    ark_add(root, b);
    ark_add(root, row);
    ark_add(root, e);

    /* Everything below the probe region is the part that actually shows up
     * as a usable panel when the window bridge is present. */
    ark_add(root, ark_node(ARK_DIVIDER, 7, "div"));

    ArkNode *title = ark_node(ARK_TEXT, 8, "ArkUI on CodeOS");
    ark_size_fixed(&title->style.height, 26);
    ark_padding(&title->style, 6, 0, 0, 8);
    title->style.foreground = 0xFFFFD480u;
    ark_add(root, title);

    ArkNode *hint = ark_node(ARK_TEXT, 9, "click a tile / press q to quit");
    ark_size_fixed(&hint->style.height, 22);
    ark_padding(&hint->style, 2, 0, 0, 8);
    ark_add(root, hint);

    ArkNode *hint2 = ark_node(ARK_TEXT, 10, "Column > Row > Text/Button");
    ark_size_fixed(&hint2->style.height, 22);
    ark_padding(&hint2->style, 2, 0, 0, 8);
    ark_add(root, hint2);

    ArkNode *spacer = ark_node(ARK_SPACER, 11, "flex");
    spacer->style.grow = 1;
    ark_add(root, spacer);

    ArkNode *quit = ark_node(ARK_BUTTON, 12, "Quit");
    ark_size_fixed(&quit->style.width, 80);
    ark_size_fixed(&quit->style.height, 28);
    quit->style.background = 0xFF803030u;
    ark_padding(&quit->style, 6, 0, 0, 0);
    ark_add(root, quit);

    return root;
}

static int event_key_value(const uint8_t *ev)
{
    return ev[2] | (ev[3] << 8) | (ev[4] << 16) | ((int)ev[5] << 24);
}

static void present(ArkNode *root, const ArkCanvas *canvas, int window)
{
    ark_render(root, canvas, 0, 0);
    ark_wm_flush(window);
}

int main(void)
{
    ArkNode *root;
    ArkNode *a, *b, *row, *e, *c, *d;

    printf("ACEOS layout begin\n");

    root = make_scene();
    if (!root) {
        printf("ACEOS FAIL: could not build the UI tree\n");
        return 1;
    }
    ark_layout(root, CANVAS_W, CANVAS_H);

    a = ark_find(root, 1);
    b = ark_find(root, 2);
    row = ark_find(root, 3);
    c = ark_find(root, 4);
    d = ark_find(root, 5);
    e = ark_find(root, 6);

    check("root width", root->w, 360);
    check("root height", root->h, 640);
    if (a && b && row && c && d && e) {
        check("a.y == 0 (first child)", a->y, 0);
        check("b.y == 50 (a height)", b->y, 50);
        check("row.y == 100", row->y, 100);
        check("e.y == 160 (100 + row height 60)", e->y, 160);
        check("c.x == 0 (row first child)", c->x, 0);
        check("d.x == 80 (c width)", d->x, 80);
        check("c.y == 0", c->y, 0);
        check("row width == 80+80 (measured from children)", row->w, 160);
        check("row height == 60 (max child height)", row->h, 60);
    } else {
        ++g_failures;
        printf("  [FAIL] scene nodes are missing got 0 want 1\n");
    }
    walk(root, 0, 0);

    /* Connect the same tree to the OS desktop, when one is running.  The
     * boot probe runs before the compositor, so headless boots skip this and
     * still report a clean layout pass. */
    int attached = ark_wm_attach();
    printf("ACEOS wm attach %d\n", attached);
    if (attached) {
        int window = ark_wm_create(CANVAS_W, CANVAS_H, "ArkUI");
        printf("ACEOS wm window %d\n", window);
        if (window > 0) {
            ArkCanvas canvas;
            int done = 0;
            ark_wm_bind(&canvas, window);
            present(root, &canvas, window);

            /* Long enough to be a real desktop window, but bounded so a
             * missed close event cannot leave a client behind forever.  The
             * headless boot path never reaches this branch. */
            for (int tick = 0; tick < 3000 && !done; tick++) {
                uint8_t ev[64];
                int n = ark_wm_event(ev, sizeof(ev));
                int repaint = 0;
                for (int p = 0; p + 1 < n;) {
                    if (ev[p] == WM_EVENT_CLOSED) {
                        done = 1;
                        break;
                    }
                    if (ev[p] == WM_EVENT_MOUSE && p + 8 <= n) {
                        int mx = ev[p + 2] | (ev[p + 3] << 8);
                        int my = ev[p + 4] | (ev[p + 5] << 8);
                        if (ev[p + 6])
                            repaint = ark_pointer(root, mx, my, 1);
                        p += 8;
                        continue;
                    }
                    if (ev[p] == WM_EVENT_KEY && p + 6 <= n) {
                        int key = event_key_value(ev + p);
                        if (key == 'q' || key == 'Q')
                            done = 1;
                        else if (key)
                            repaint = ark_key(root, key, 1);
                        p += 6;
                        continue;
                    }
                    p += 2;
                }
                if (repaint)
                    present(root, &canvas, window);
                if (!done)
                    sys_sleep(10);
            }
            ark_wm_close(window);
        }
    }

    printf("ACEOS %s: %d failure(s)\n",
           g_failures == 0 ? "PASS" : "FAIL", g_failures);
    ark_destroy(root);
    return g_failures == 0 ? 0 : 1;
}
