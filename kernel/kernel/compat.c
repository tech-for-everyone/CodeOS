#include "compat.h"
#include "string.h"
#include "vfs.h"

void compat_init(void) {
}

/* Legacy CodeOS apps (pre-VFS namespace) used /home/<user> and
 * /root/home/root for the default account.  Resolve those to the modern
 * canonical namespace without hardcoding a live-boot username. */
int compat_resolve_legacy_path(const char *in, char *out, int out_sz) {
    if (!in || !out || out_sz <= 0) return -1;
    if (strcmp(in, "/root/home/root") == 0) {
        const char *home = vfs_active_home();
        strlcpy(out, (home && home[0]) ? home : "/root/home/liveuser", (size_t)out_sz);
        return 0;
    }
    if (strncmp(in, "/root/home/root/", 16) == 0) {
        const char *home = vfs_active_home();
        if (!home || !home[0]) home = "/root/home/liveuser";
        int n = snprintf(out, (size_t)out_sz, "%s/%s", home, in + 16);
        return (n >= 0 && n < out_sz) ? 0 : -1;
    }
    if (strcmp(in, "/home") == 0) {
        strlcpy(out, "/root/home", (size_t)out_sz);
        return 0;
    }
    if (strncmp(in, "/home/", 6) == 0) {
        int n = snprintf(out, (size_t)out_sz, "/root/home/%s", in + 6);
        return (n >= 0 && n < out_sz) ? 0 : -1;
    }
    strlcpy(out, in, (size_t)out_sz);
    return 0;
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
