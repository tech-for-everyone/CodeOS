#ifndef RISCV64_DISPLAY_H
#define RISCV64_DISPLAY_H

#include "types.h"

int display_init(void);
void display_wallpaper(void);
void display_draw_pointer(int x, int y);
void display_home_screen(void);

enum {
    ICON_TERM = 0,
    ICON_FOLDER,
    ICON_GLOBE,
    ICON_MAIL,
    ICON_CHAT,
    ICON_PHOTO,
    ICON_MUSIC,
    ICON_MAP,
    ICON_CLOCK,
    ICON_GEAR,
    ICON_INFO,
    ICON_BELL,
};

void display_draw_icon(int type, uint32_t cx, uint32_t cy, uint32_t r, uint32_t color);

#endif
