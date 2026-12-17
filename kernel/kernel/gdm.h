#ifndef _GDM_H
#define _GDM_H

#include "auth.h"

/* Show a GDM-like greeter: user + password + session chooser.
 * Blocks until authenticated or auto-login (only when user has no password).
 * Applies the chosen backend via hyperde_config_set_backend(). */
void gdm_show(int timeout_ms);

/* Selected by the last gdm_show() call. */
extern int g_gdm_selected_session;   /* session_kind_t */
extern char g_gdm_username[32];

#endif
