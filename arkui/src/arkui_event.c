/* arkui_event.c — hit testing and input delivery for the ArkUI tree. */
#include "arkui.h"

static ArkNode *hit(const ArkNode *n, int px, int py,
                    int *local_x, int *local_y)
{
    if (!n || !n->visible)
        return NULL;

    int inside = px >= n->x && py >= n->y &&
                 px < n->x + n->w && py < n->y + n->h;

    for (int i = n->children_len - 1; i >= 0; i--) {
        ArkNode *child = n->children[i];
        if (!child || !child->visible)
            continue;
        ArkNode *found = hit(child, px - n->x, py - n->y, local_x, local_y);
        if (found)
            return found;
    }

    if (!inside)
        return NULL;
    if (local_x) {
        *local_x = px - n->x;
        *local_y = py - n->y;
    }
    return (ArkNode *)n;
}

ArkNode *ark_hit_test(ArkNode *root, int px, int py,
                      int *local_x, int *local_y)
{
    return hit(root, px, py, local_x, local_y);
}

int ark_pointer(ArkNode *root, int x, int y, int pressed)
{
    int lx = 0, ly = 0;
    if (!pressed)
        return 0;
    ArkNode *n = ark_hit_test(root, x, y, &lx, &ly);
    if (!n || !n->on_click)
        return 0;
    return n->on_click(n, lx, ly, n->user) ? 1 : 0;
}

int ark_key(ArkNode *root, int key, int pressed)
{
    if (!root)
        return 0;
    for (int i = 0; i < root->children_len; i++) {
        if (ark_key(root->children[i], key, pressed))
            return 1;
    }
    if (root->on_key)
        return root->on_key(root, key, pressed, root->user) ? 1 : 0;
    return 0;
}
