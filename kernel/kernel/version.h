#ifndef VERSION_H
#define VERSION_H

/* Canonical CodeOS release identity, shared by the x86_64 and arm64 builds.
 *
 * kernel/Makefile supplies CODEOS_VERSION, CODEOS_BUILD, CODEOS_CODENAME and
 * CODEOS_ARCH from the root `version` file and ARCH.  The defaults below only
 * apply to standalone syntax checks outside Make; normal builds never drift
 * from the root version file.  This header contains macros only, so it is safe
 * from both C and C++ and does not alter the arm64 kernel_main() ABI.
 */
#ifndef CODEOS_VERSION
#define CODEOS_VERSION "1.6.0-t"
#endif
#ifndef CODEOS_BUILD
#define CODEOS_BUILD "1"
#endif
#ifndef CODEOS_CODENAME
#define CODEOS_CODENAME "Cosmos"
#endif
#ifndef CODEOS_ARCH
#define CODEOS_ARCH "x86_64"
#endif

#define CODEOS_NAME        "CodeOS"
#define CODEOS_VERSION_FULL CODEOS_VERSION "." CODEOS_BUILD
#define CODEOS_IDENTITY    CODEOS_NAME " " CODEOS_CODENAME " " CODEOS_VERSION_FULL " (" CODEOS_ARCH ")"

/* Legacy compatibility macros consumed by the x86_64 boot banner, uname(),
 * bootsplash and syscall info.  Kept as macros so both architectures report
 * the same release identity. */
#define KERNEL_NAME     "tacos-kernel"
#define KERNEL_VERSION  CODEOS_CODENAME
#define KERNEL_ARCH     CODEOS_ARCH
#define KERNEL_OS       CODEOS_NAME
#define KERNEL_ACTUAL_VERSION CODEOS_VERSION_FULL "-t"
#define KERNEL_VERSION_STR "#1 SMP " KERNEL_OS " " KERNEL_VERSION " " KERNEL_ARCH " " KERNEL_ACTUAL_VERSION
#define KERNEL_UNAME    KERNEL_NAME " " KERNEL_VERSION

#endif
