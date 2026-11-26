/* arkui_layout.c — measure/pass layout for the ArkUI tree.
 *
 * All arithmetic is integer.  The kernel userspace toolchain builds with
 * -mno-sse/-mno-sse2, so no float may appear here even indirectly.
 *
 * Two passes, as in most declarative UI engines:
 *   1. measure(): bottom-up content sizes, honouring fixed/fill modes;
 *   2. place():   top-down rectangles, distributing flex leftover on the
 *                 main axis and applying cross-axis alignment.
 */
#include "arkui.h"

#include <string.h>

static int ark_max(int a, int b) { return a > b ? a : b; }

static int ark_nonneg(int v) { return v > 0 ? v : 0; }

static int ark_glyph_width(int text_size)
{
    return (text_size > 0 ? text_size : 16) * 5 / 8 + 1;
}

static int ark_text_width(const char *text, int text_size)
{
    int n = 0;
    if (text) {
        while (*text) {
            ++n;
            ++text;
        }
    }
    return n * ark_glyph_width(text_size);
}

static int ark_is_container(ArkNodeKind kind)
{
    return kind == ARK_COLUMN || kind == ARK_ROW || kind == ARK_STACK;
}

/* Sum of the style's margins along one axis. */
static void ark_axis_margins(const ArkNode *n, int horizontal,
                             int *start, int *end)
{
    const ArkStyle *s = &n->style;
    if (horizontal) {
        *start = s->margin_left;
        *end = s->margin_right;
    } else {
        *start = s->margin_top;
        *end = s->margin_bottom;
    }
}

static void ark_measure(ArkNode *n, int avail_w, int avail_h)
{
    const ArkStyle *s = &n->style;
    int pad_x = s->padding_left + s->padding_right;
    int pad_y = s->padding_top + s->padding_bottom;
    int inner_w = ark_nonneg(avail_w - pad_x);
    int inner_h = ark_nonneg(avail_h - pad_y);
    int mw = 0, mh = 0;

    if (ark_is_container(n->kind)) {
        int sum = 0;
        int max_cross = 0;
        int visible = 0;
        int horizontal = (n->kind == ARK_ROW);

        for (int i = 0; i < n->children_len; i++) {
            ArkNode *child = n->children[i];
            if (!child || !child->visible)
                continue;
            ark_measure(child, inner_w, inner_h);
            int ms, mc;
            if (horizontal) {
                ms = child->w + s->margin_left + s->margin_right;
                mc = child->h;
            } else {
                ms = child->h + s->margin_top + s->margin_bottom;
                mc = child->w;
            }
            sum += ms;
            max_cross = ark_max(max_cross, mc);
            ++visible;
        }
        if (visible > 1)
            sum += (visible - 1) * s->gap;

        if (n->kind == ARK_STACK) {
            mw = inner_w;
            mh = inner_h;
            for (int i = 0; i < n->children_len; i++) {
                ArkNode *child = n->children[i];
                if (child && child->visible) {
                    mw = ark_max(mw, child->w);
                    mh = ark_max(mh, child->h);
                }
            }
        } else if (horizontal) {
            mw = sum;
            mh = max_cross;
        } else {
            mw = max_cross;
            mh = sum;
        }
        mw += pad_x;
        mh += pad_y;
    } else {
        switch (n->kind) {
        case ARK_TEXT:
        case ARK_BUTTON:
            mw = ark_text_width(n->text, s->text_size) + pad_x;
            mh = (s->text_size > 0 ? s->text_size : 16) + pad_y;
            break;
        case ARK_DIVIDER:
            mw = pad_x;
            mh = 2 + pad_y;
            break;
        case ARK_SPACER:
        default:
            /* A spacer has no intrinsic content; flex weight gives it size. */
            mw = pad_x;
            mh = pad_y;
            break;
        }
    }

    if (s->width.mode == ARK_FIXED)
        mw = s->width.value;
    else if (s->width.mode == ARK_FILL)
        mw = avail_w;
    if (s->height.mode == ARK_FIXED)
        mh = s->height.value;
    else if (s->height.mode == ARK_FILL)
        mh = avail_h;

    n->w = ark_nonneg(mw > avail_w ? avail_w : mw);
    n->h = ark_nonneg(mh > avail_h ? avail_h : mh);
}

static void ark_place(ArkNode *n, int x, int y, int w, int h)
{
    const ArkStyle *s = &n->style;
    n->x = x;
    n->y = y;
    n->w = w;
    n->h = h;

    /* Children are stored relative to this node's box, so the content origin
     * used for placement is the padding, not the node's absolute position. */
    int cx = s->padding_left;
    int cy = s->padding_top;
    int cw = ark_nonneg(w - s->padding_left - s->padding_right);
    int ch = ark_nonneg(h - s->padding_top - s->padding_bottom);

    if (!ark_is_container(n->kind))
        return;

    int horizontal = (n->kind == ARK_ROW);
    int main = horizontal ? cw : ch;
    int cross = horizontal ? ch : cw;

    if (n->kind == ARK_STACK) {
        for (int i = 0; i < n->children_len; i++) {
            ArkNode *child = n->children[i];
            if (!child || !child->visible)
                continue;
            int cw_child = child->w > cw ? cw : child->w;
            int ch_child = child->h > ch ? ch : child->h;
            ark_place(child, cx, cy, cw_child, ch_child);
        }
        return;
    }

    int total = 0, grow_sum = 0, count = 0;
    for (int i = 0; i < n->children_len; i++) {
        ArkNode *child = n->children[i];
        if (!child || !child->visible)
            continue;
        int ms, ms_start, ms_end;
        if (horizontal) {
            ms = child->w;
            ms_start = child->style.margin_left;
            ms_end = child->style.margin_right;
        } else {
            ms = child->h;
            ms_start = child->style.margin_top;
            ms_end = child->style.margin_bottom;
        }
        total += ms + ms_start + ms_end;
        if (child->style.grow > 0)
            grow_sum += child->style.grow;
        ++count;
    }
    if (count > 1)
        total += (count - 1) * s->gap;

    int leftover = main - total;
    if (leftover < 0)
        leftover = 0;

    int cursor = horizontal ? cx : cy;
    int placed = 0;
    for (int i = 0; i < n->children_len; i++) {
        ArkNode *child = n->children[i];
        if (!child || !child->visible)
            continue;

        int ms_start, ms_end, cs_start, cs_end;
        ark_axis_margins(child, horizontal, &ms_start, &ms_end);
        ark_axis_margins(child, !horizontal, &cs_start, &cs_end);

        int main_size = horizontal ? child->w : child->h;
        if (child->style.grow > 0 && grow_sum > 0) {
            int extra = leftover * child->style.grow / grow_sum;
            main_size += extra;
        }

        int cross_avail = cross - cs_start - cs_end;
        if (cross_avail < 0)
            cross_avail = 0;
        int cross_mode = horizontal ? child->style.height.mode
                                    : child->style.width.mode;
        int cross_size = horizontal ? child->h : child->w;
        /* A fixed cross size is never stretched; only a FILL component takes
         * the whole cross axis.  That is what makes fixed-width buttons stay
         * fixed-width inside a filling column. */
        if (cross_mode == ARK_FILL)
            cross_size = cross_avail;

        int cross_pos = horizontal ? cy : cx;
        if (cross_mode != ARK_FILL) {
            if (s->align == ARK_ALIGN_CENTER)
                cross_pos += (cross - cross_size) / 2;
            else if (s->align == ARK_ALIGN_END)
                cross_pos += cross - cross_size;
        }
        cross_pos += cs_start;

        if (horizontal)
            ark_place(child, cursor + ms_start, cross_pos,
                      main_size, cross_size);
        else
            ark_place(child, cross_pos, cursor + ms_start,
                      cross_size, main_size);

        cursor += main_size + ms_start + ms_end;
        if (placed + 1 < count)
            cursor += s->gap;
        ++placed;
    }
}

void ark_layout(ArkNode *root, int avail_w, int avail_h)
{
    if (!root)
        return;
    ark_measure(root, avail_w < 0 ? 0 : avail_w,
                avail_h < 0 ? 0 : avail_h);
    ark_place(root, 0, 0, root->w, root->h);
}
