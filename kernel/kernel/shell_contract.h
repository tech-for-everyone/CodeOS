#ifndef CODEOS_SHELL_CONTRACT_H
#define CODEOS_SHELL_CONTRACT_H

/* Common shell vocabulary shared by the x86_64 kernel shell and the ARM64
 * staged-port shell.  Both dispatchers include this header so the command
 * names cannot drift between architectures. */
#define CODEOS_CMD_HELP    "help"
#define CODEOS_CMD_VER     "ver"
#define CODEOS_CMD_VERSION "version"
#define CODEOS_CMD_DATE    "date"
#define CODEOS_CMD_UPTIME  "uptime"
#define CODEOS_CMD_INFO    "info"
#define CODEOS_CMD_ARCH    "arch"
#define CODEOS_CMD_CLEAR   "clear"
#define CODEOS_CMD_ECHO    "echo"
#define CODEOS_CMD_PCI     "pci"
#define CODEOS_CMD_ABOUT   "about"

#if defined(__riscv)
#define CODEOS_STAGED_UNAVAILABLE "not available on the RISC-V staged port (see docs/HARDWARE.md)"
#elif defined(__aarch64__)
#define CODEOS_STAGED_UNAVAILABLE "not available on the ARM64 staged port (see docs/HARDWARE.md)"
#else
#define CODEOS_STAGED_UNAVAILABLE "not available on this staged port (see docs/HARDWARE.md)"
#endif

#endif
