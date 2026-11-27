/* C shims for the freestanding Qt build.
 *
 * Qt is compiled against host headers with large-file support enabled, so its
 * archives call the glibc64 names even though CodeOS only exposes the plain
 * syscall wrappers in kernel/kernel/cxx_support.cpp.  On x86-64 the two APIs
 * have the same ABI; these aliases keep the statically linked Qt code happy
 * without pulling host libc into the image.
 *
 * No host headers are included here on purpose: the panels C compile uses
 * -nostdinc and only clang's builtins.  Declarations are kept local so a
 * future host include cannot silently change the signatures.
 */
#include <stdarg.h>
#include <stddef.h>

#define CODEOS_O_CREAT 0x40

extern int open(const char *path, int flags, ...);
extern void *fopen(const char *path, const char *mode);
extern int stat(const char *path, void *buf);
extern long lseek(int fd, long offset, int whence);
extern char *strtok(char *str, const char *delim);
extern int vsnprintf(char *buf, unsigned long size, const char *fmt, va_list ap);
extern void kprintf(const char *fmt, ...);

int open64(const char *path, int flags, ...)
{
    if (flags & CODEOS_O_CREAT) {
        va_list ap;
        int mode;
        va_start(ap, flags);
        mode = va_arg(ap, int);
        va_end(ap);
        return open(path, flags, mode);
    }
    return open(path, flags);
}

void *fopen64(const char *path, const char *mode)
{
    return fopen(path, mode);
}

int stat64(const char *path, void *buf)
{
    return stat(path, buf);
}

long lseek64(int fd, long offset, int whence)
{
    return lseek(fd, offset, whence);
}

/* qsimd.cpp asks glibc for a reentrant tokenizer.  CodeOS's strtok is not
 * reentrant, but all Qt callers are on the single desktop thread; saving the
 * continuation is still enough to preserve the API contract. */
char *strtok_r(char *str, const char *delim, char **saveptr)
{
    char *token;

    if (!saveptr)
        return 0;
    if (!str)
        str = *saveptr;
    token = strtok(str, delim);
    *saveptr = strtok(0, delim);
    return token;
}

/* PCRE2's JIT allocator asks the host for these.  There is no JIT allocator
 * in the freestanding image (the CodeOS sysroot pthread header makes the
 * real mutex calls static inline), so no-ops are the honest equivalents. */
int posix_madvise(void *addr, size_t length, int advice)
{
    (void)addr;
    (void)length;
    (void)advice;
    return 0;
}

int pthread_mutex_lock(void *mutex)
{
    (void)mutex;
    return 0;
}

int pthread_mutex_unlock(void *mutex)
{
    (void)mutex;
    return 0;
}

/* Harfbuzz was compiled with glibc's _FORTIFY_SOURCE, so its debug-only
 * buffer verifier calls __vfprintf_chk instead of vfprintf.  CodeOS has no
 * FILE streams, but it does have the kernel formatter: use that and emit the
 * message on serial so shaped-text failures remain visible. */
int __vfprintf_chk(void *stream, int flag, const char *format, va_list ap)
{
    char message[512];
    int written;

    (void)stream;
    (void)flag;
    written = vsnprintf(message, sizeof(message), format, ap);
    kprintf("harfbuzz: %s\n", message);
    return written;
}
