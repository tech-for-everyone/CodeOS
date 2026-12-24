#ifndef OPENWEB_GECKO_ADAPTER_H
#define OPENWEB_GECKO_ADAPTER_H
/* Legacy name: OpenWeb now uses the Chromium/Blink adapter. */
#include "openweb_blink_adapter.h"

typedef openweb_blink_adapter_t openweb_gecko_adapter_t;
#define openweb_gecko_adapter_install openweb_blink_adapter_install
#define openweb_gecko_adapter_start   openweb_blink_adapter_start
#define openweb_gecko_adapter_pump    openweb_blink_adapter_pump
#define openweb_gecko_adapter_shutdown openweb_blink_adapter_shutdown
#define openweb_gecko_adapter_ready   openweb_blink_adapter_ready

#endif
