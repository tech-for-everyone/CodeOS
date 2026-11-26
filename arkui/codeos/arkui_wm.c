/* arkui_wm.c — CodeOS window-protocol backend for the ArkUI canvas. */
#include "arkui_wm.h"

#include "unistd.h"
#include "wm_protocol.h"

#include <string.h>

typedef struct {
    int win;
} ark_wm_ctx_t;

static ark_wm_ctx_t g_wm_ctx;

static void wm_fill_rect(void *ctx, int x, int y, int w, int h,
                         uint32_t color)
{
    ark_wm_ctx_t *c = (ark_wm_ctx_t *)ctx;
    uint8_t msg[14];
    if (!c || c->win <= 0 || w <= 0 || h <= 0)
        return;
    msg[0] = WM_FILL_RECT;
    msg[1] = (uint8_t)c->win;
    msg[2] = (uint8_t)(x & 0xFF);
    msg[3] = (uint8_t)((x >> 8) & 0xFF);
    msg[4] = (uint8_t)(y & 0xFF);
    msg[5] = (uint8_t)((y >> 8) & 0xFF);
    msg[6] = (uint8_t)(w & 0xFF);
    msg[7] = (uint8_t)((w >> 8) & 0xFF);
    msg[8] = (uint8_t)(h & 0xFF);
    msg[9] = (uint8_t)((h >> 8) & 0xFF);
    msg[10] = (uint8_t)(color & 0xFF);
    msg[11] = (uint8_t)((color >> 8) & 0xFF);
    msg[12] = (uint8_t)((color >> 16) & 0xFF);
    msg[13] = (uint8_t)((color >> 24) & 0xFF);
    sys_pwrite(WM_PIPE_CMD, msg, sizeof(msg));
}

static void wm_draw_text(void *ctx, int x, int y, uint32_t color,
                         const char *text)
{
    ark_wm_ctx_t *c = (ark_wm_ctx_t *)ctx;
    uint8_t msg[270];
    int p = 0, len = 0;
    if (!c || c->win <= 0 || !text)
        return;
    while (text[len] && len < 254)
        ++len;
    if (!len)
        return;
    msg[p++] = WM_DRAW_STR;
    msg[p++] = (uint8_t)c->win;
    msg[p++] = (uint8_t)(x & 0xFF);
    msg[p++] = (uint8_t)((x >> 8) & 0xFF);
    msg[p++] = (uint8_t)(y & 0xFF);
    msg[p++] = (uint8_t)((y >> 8) & 0xFF);
    msg[p++] = (uint8_t)(color & 0xFF);
    msg[p++] = (uint8_t)((color >> 8) & 0xFF);
    msg[p++] = (uint8_t)((color >> 16) & 0xFF);
    msg[p++] = (uint8_t)((color >> 24) & 0xFF);
    msg[p++] = (uint8_t)len;
    for (int i = 0; i < len; i++)
        msg[p++] = (uint8_t)text[i];
    sys_pwrite(WM_PIPE_CMD, msg, p);
}

int ark_wm_attach(void)
{
    return sys_wm_attach();
}

int ark_wm_create(int width, int height, const char *title)
{
    uint8_t msg[64];
    int p = 0, tlen = 0;

    msg[p++] = WM_CREATE_WIN;
    msg[p++] = (uint8_t)(width & 0xFF);
    msg[p++] = (uint8_t)((width >> 8) & 0xFF);
    msg[p++] = (uint8_t)(height & 0xFF);
    msg[p++] = (uint8_t)((height >> 8) & 0xFF);
    if (title) {
        while (title[tlen] && tlen < 63)
            ++tlen;
    }
    msg[p++] = (uint8_t)tlen;
    for (int i = 0; i < tlen; i++)
        msg[p++] = (uint8_t)title[i];
    sys_pwrite(WM_PIPE_CMD, msg, p);

    for (int tries = 0; tries < 60; tries++) {
        uint8_t ev[16];
        int n = sys_read(WM_PIPE_EVENT, ev, sizeof(ev));
        for (int i = 0; i + 1 < n;) {
            if (ev[i] == WM_EVENT_CONN) {
                g_wm_ctx.win = ev[i + 1];
                return g_wm_ctx.win;
            }
            /* Known fixed-size events; advance so a CONN behind another
             * event is still found in the same read. */
            if (ev[i] == WM_EVENT_MOUSE)
                i += 8;
            else if (ev[i] == WM_EVENT_KEY)
                i += 6;
            else
                i += 2;
        }
        sys_sleep(10);
    }
    return -1;
}

void ark_wm_bind(ArkCanvas *canvas, int window)
{
    g_wm_ctx.win = window;
    canvas->fill_rect = wm_fill_rect;
    canvas->draw_text = wm_draw_text;
    canvas->ctx = &g_wm_ctx;
}

void ark_wm_flush(int window)
{
    uint8_t msg[2] = { WM_FLUSH, (uint8_t)window };
    sys_pwrite(WM_PIPE_CMD, msg, sizeof(msg));
}

int ark_wm_event(uint8_t *buf, int max)
{
    return sys_read(WM_PIPE_EVENT, buf, max);
}

void ark_wm_close(int window)
{
    uint8_t msg[2] = { WM_CLOSE_WIN, (uint8_t)window };
    sys_pwrite(WM_PIPE_CMD, msg, sizeof(msg));
}
