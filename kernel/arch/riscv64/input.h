#ifndef RISCV64_INPUT_H
#define RISCV64_INPUT_H

#include "types.h"

enum {
    IN_NONE = 0,
    IN_TOUCH_DOWN,
    IN_TOUCH_MOVE,
    IN_TOUCH_UP,
    IN_KEY,
};

enum {
    IN_KEY_NONE = 0,
    IN_KEY_UP = 0x100,
    IN_KEY_DOWN,
    IN_KEY_LEFT,
    IN_KEY_RIGHT,
    IN_KEY_ENTER,
    IN_KEY_BACK,
};

typedef struct {
    uint16_t type;
    int16_t x;
    int16_t y;
    int16_t key;
} input_event_t;

void input_init(void);
int input_poll(input_event_t *out);

#endif
