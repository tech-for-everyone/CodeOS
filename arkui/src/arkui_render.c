/* arkui_render.c — walk a laid-out tree into an abstract canvas.
 *
 * No pixels are owned here.  The host demo can point the canvas at an X11 or
 * in-memory surface; the CodeOS payload points it at the kernel's window
 * protocol (see codeos/arkui_wm.c).  Keeping the paint commands in one place
 * means a layout fix shows up in every frontend at once.
 */
#include "arkui.h"

static void draw_border(const ArkCanvas *c, int x, int y, int w, int h,
                        uint32_t color)
{
    if (w <= 0 || h <= 0)
        return;
    c->fill_rect(c->ctx, x, y, w, 1, color);
    c->fill_rect(c->ctx, x, y + h - 1, w, 1, color);
    c->fill_rect(c->ctx, x, y, 1, h, color);
    c->fill_rect(c->ctx, x + w - 1, y, 1, h, color);
}

static void render_node(const ArkNode *n, const ArkCanvas *c,
                        int ox, int oy)
{
    if (!n || !n->visible)
        return;

    int x = ox + n->x;
    int y = oy + n->y;
    int w = n->w;
    int h = n->h;

    if (n->style.background && w > 0 && h > 0)
        c->fill_rect(c->ctx, x, y, w, h, n->style.background);

    switch (n->kind) {
    case ARK_TEXT: {
        int tx = x + n->style.padding_left;
        int ty = y + n->style.padding_top;
        if (h > (n->style.text_size > 0 ? n->style.text_size : 16))
            ty += (h - (n->style.text_size > 0 ? n->style.text_size : 16)) / 2;
        if (n->text && *n->text)
            c->draw_text(c->ctx, tx, ty, n->style.foreground, n->text);
        break;
    }
    case ARK_BUTTON: {
        draw_border(c, x, y, w, h, n->style.foreground);
        int tx = x + n->style.padding_left;
        int ty = y + n->style.padding_top;
        if (h > (n->style.text_size > 0 ? n->style.text_size : 16))
            ty += (h - (n->style.text_size > 0 ? n->style.text_size : 16)) / 2;
        if (n->text && *n->text)
            c->draw_text(c->ctx, tx, ty, n->style.foreground, n->text);
        break;
    }
    case ARK_DIVIDER: {
        int dy = y + h / 2;
        if (dy >= y + h)
            dy = y + h - 1;
        c->fill_rect(c->ctx, x, dy, w, 1, n->style.background
                                          ? n->style.background
                                          : n->style.foreground);
        break;
    }
    case ARK_COLUMN:
    case ARK_ROW:
    case ARK_STACK:
    case ARK_SPACER:
    default:
        break;
    }

    for (int i = 0; i < n->children_len; i++)
        render_node(n->children[i], c, x, y);
}

void ark_render(const ArkNode *root, const ArkCanvas *canvas,
                int origin_x, int origin_y)
{
    if (!root || !canvas || !canvas->fill_rect || !canvas->draw_text)
        return;
    render_node(root, canvas, origin_x, origin_y);
}
