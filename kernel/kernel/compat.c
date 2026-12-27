#include "compat.h"

void compat_init(void) {
}

int compat_set_personality(int personality) {
    if (personality != CODEOS_COMPAT_NATIVE &&
        personality != CODEOS_COMPAT_LINUX)
        return -1;
    return personality;
}

int compat_personality_is_linux(int personality) {
    return personality == CODEOS_COMPAT_LINUX;
}

int compat_translate_errno(int codeos_errno, int personality) {
    if (!compat_personality_is_linux(personality))
        return codeos_errno;
    switch (codeos_errno) {
    case 1: return -1;
    case 2: return -2;
    case 9: return -9;
    case 12: return -12;
    case 13: return -13;
    case 20: return -20;
    case 22: return -22;
    case 38: return -38;
    default: return codeos_errno < 0 ? codeos_errno : -codeos_errno;
    }
}
