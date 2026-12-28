#ifndef CODEOS_COMPAT_H
#define CODEOS_COMPAT_H

typedef enum {
    CODEOS_COMPAT_NATIVE = 0,
    CODEOS_COMPAT_LINUX = 1
} codeos_compat_personality_t;

void compat_init(void);
int compat_set_personality(int personality);
int compat_personality_is_linux(int personality);
int compat_translate_errno(int codeos_errno, int personality);
int compat_resolve_legacy_path(const char *in, char *out, int out_sz);

#endif
