/* arkui_tree.c — node construction, lookup and traversal helpers. */
#include "arkui.h"

#include <stdlib.h>
#include <string.h>

ArkNode *ark_node(ArkNodeKind kind, int id, const char *text)
{
    ArkNode *node = (ArkNode *)malloc(sizeof(ArkNode));
    if (!node)
        return NULL;
    memset(node, 0, sizeof(*node));
    node->kind = kind;
    node->id = id;
    node->text = text;
    node->visible = 1;
    node->style.align = ARK_ALIGN_STRETCH;
    node->style.foreground = 0xFFFFFFFFu;
    node->style.text_size = 16;
    return node;
}

void ark_destroy(ArkNode *node)
{
    if (!node)
        return;
    for (int i = 0; i < node->children_len; i++)
        ark_destroy(node->children[i]);
    free(node);
}

int ark_add(ArkNode *parent, ArkNode *child)
{
    if (!parent || !child || parent->children_len >= ARK_MAX_CHILDREN)
        return -1;
    child->parent = parent;
    parent->children[parent->children_len++] = child;
    return 0;
}

ArkNode *ark_find(const ArkNode *root, int id)
{
    if (!root)
        return NULL;
    if (root->id == id)
        return (ArkNode *)root;
    for (int i = 0; i < root->children_len; i++) {
        ArkNode *hit = ark_find(root->children[i], id);
        if (hit)
            return hit;
    }
    return NULL;
}

int ark_node_count(const ArkNode *root)
{
    if (!root)
        return 0;
    int n = 1;
    for (int i = 0; i < root->children_len; i++)
        n += ark_node_count(root->children[i]);
    return n;
}

void ark_size_fixed(ArkSize *size, int value)
{
    size->mode = ARK_FIXED;
    size->value = value;
}

void ark_size_fill(ArkSize *size)
{
    size->mode = ARK_FILL;
    size->value = 0;
}

void ark_padding(ArkStyle *style, int top, int right, int bottom, int left)
{
    style->padding_top = top;
    style->padding_right = right;
    style->padding_bottom = bottom;
    style->padding_left = left;
}

void ark_margin(ArkStyle *style, int top, int right, int bottom, int left)
{
    style->margin_top = top;
    style->margin_right = right;
    style->margin_bottom = bottom;
    style->margin_left = left;
}

void ark_bounds(const ArkNode *node, int *x, int *y, int *w, int *h)
{
    int ax = 0, ay = 0;
    for (const ArkNode *p = node; p; p = p->parent) {
        ax += p->x;
        ay += p->y;
    }
    *x = ax;
    *y = ay;
    *w = node ? node->w : 0;
    *h = node ? node->h : 0;
}
