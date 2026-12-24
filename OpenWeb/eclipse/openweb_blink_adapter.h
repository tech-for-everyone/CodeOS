#ifndef OPENWEB_BLINK_ADAPTER_H
#define OPENWEB_BLINK_ADAPTER_H

#include "jengine/jengine.h"

typedef int (*openweb_blink_load_fn)(void *user_data, const char *url,
                                     char *html, int html_size);
typedef int (*openweb_blink_pump_fn)(void *user_data);
typedef void (*openweb_blink_shutdown_fn)(void *user_data);

/* Chromium/Blink integration contract (Chromium-fork style, like Helium).
 * The host owns Chromium's process/event loop (e.g. chromium-launcher +
 * CDP bridge) and supplies these callbacks; OpenWeb never links Chromium
 * into the kernel image. */
typedef struct {
    jengine_host_eval_fn eval_script;
    openweb_blink_load_fn load_page;
    openweb_blink_pump_fn pump;
    openweb_blink_shutdown_fn shutdown;
    void *user_data;
} openweb_blink_adapter_t;

int openweb_blink_adapter_install(const openweb_blink_adapter_t *adapter);
int openweb_blink_adapter_start(const char *url, char *html, int html_size);
int openweb_blink_adapter_pump(void);
void openweb_blink_adapter_shutdown(void);
int openweb_blink_adapter_ready(void);

#endif
