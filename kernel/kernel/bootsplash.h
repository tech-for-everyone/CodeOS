#ifndef _BOOTSPLASH_H
#define _BOOTSPLASH_H

void bootsplash_init(void);
void bootsplash_tick(void);
void bootsplash_set_progress(int percent, const char *msg);
void bootsplash_set_message(const char *msg);
/* Ask the user to pick the display backend (X11/Wayland).  Returns 1 for
 * Wayland, 0 for X11.  timeout_ms<=0 means wait indefinitely. */
int bootsplash_choose_backend(int default_wayland, int timeout_ms);
void bootsplash_finish(void);

#endif