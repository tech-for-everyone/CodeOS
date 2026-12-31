# Detect architecture
ARCH ?= x86_64
export ARCH

# Canonical release identity, shared by the x86_64 and arm64 builds.
# The root `version` file owns the version/build/codename; CODEOS_CODENAME
# is already quoted there, so strip its quotes before quoting for C/C++.
-include ../version
CODEOS_VERSION ?= 1.5.0
CODEOS_BUILD ?= 2
CODEOS_CODENAME ?= "Andromeda"
CODEOS_CODENAME_VALUE := $(patsubst "%",%,$(CODEOS_CODENAME))
CODEOS_DEFINES = -DCODEOS_VERSION=\"$(CODEOS_VERSION)\" \
                 -DCODEOS_BUILD=\"$(CODEOS_BUILD)\" \
                 -DCODEOS_CODENAME=\"$(CODEOS_CODENAME_VALUE)\" \
                 -DCODEOS_ARCH=\"$(ARCH)\"

# Rust tools: prefer whatever is on PATH (a rustup proxy, a system cargo, or
# an explicit `make RUSTC=... CARGO=...`), then fall back to the standard
# rustup shim directory.  The old hard-coded 1.92.0-x86_64 toolchain path broke
# every aarch64 host, including nightly rustup installs where the proxies are
# only in ~/.cargo/bin.
RUSTC ?= $(shell command -v rustc 2>/dev/null || printf '%s' "$(HOME)/.cargo/bin/rustc")
CARGO ?= $(shell command -v cargo 2>/dev/null || printf '%s' "$(HOME)/.cargo/bin/cargo")
export RUSTC CARGO

# ARM64 image flavour:
#   codeos  - default.  CodeOS ARM64 shell/desktop, the path toward ARM laptops.
#   zircon  - the standalone Zircon mobile UI (phone demo from the QEMU virt port).
# Override with `make ARCH=arm64 ARM64_UI=zircon all` or `run.sh -a arm64 -z`.
ARM64_UI ?= codeos
export ARM64_UI

# ARM64 platform:
#   virt  - QEMU `virt` machine, linked at 0x40080000 (default).
#   rpi   - Raspberry Pi kernel8.img, linked at 0x80000, DTB from x0,
#           VideoCore mailbox framebuffer and DT-discovered console.
# Override with `make ARCH=arm64 PLATFORM=rpi all`.
PLATFORM ?= virt
export PLATFORM

ifeq ($(ARCH),riscv64)
    QEMU = qemu-system-riscv64
    QEMU_MEM = -m 512M
    CC = clang --target=riscv64-unknown-elf
    CXX = clang++ --target=riscv64-unknown-elf
    LD := $(shell if command -v ld.lld >/dev/null 2>&1; then echo ld.lld; else echo "riscv64-linux-gnu-ld"; fi)
    AS = clang --target=riscv64-unknown-elf
    OBJCOPY := $(shell if command -v llvm-objcopy >/dev/null 2>&1; then echo llvm-objcopy; else echo objcopy; fi)
    CFLAGS = -ffreestanding -march=rv64imac -mabi=lp64 -mcmodel=medany -mno-relax -fno-stack-protector -fno-PIC -nostdlib -nostartfiles -nodefaultlibs -Wall -Wextra -O2 -g -MMD -MP -I. -I./kernel -I./drivers -I../include -Iarch/riscv64 $(CODEOS_DEFINES)
    CXXFLAGS = $(CFLAGS) -std=gnu++20 -fno-exceptions -fno-rtti -fno-use-cxa-atexit
    LDFLAGS = -nostdlib -z max-page-size=0x1000
    USER_CFLAGS =
    USER_LDFLAGS =
    USER_ELF =
    SRC_C = arch/riscv64/serial.c             arch/riscv64/rtc.c             arch/riscv64/fb.c             arch/riscv64/fw_cfg.c             arch/riscv64/display.c             arch/riscv64/pci.c             arch/riscv64/input.c             arch/riscv64/handlers.c             arch/riscv64/string.c             arch/riscv64/codeos_main.c             arch/riscv64/codeos_ui.c \
            kernel/kprintf.c
    SRC_CXX =
    SRC_ASM = $(wildcard arch/riscv64/*.S)
    TARGET = codeos-1-kernel-riscv64.bin
    LDSCRIPT = linker.riscv64.ld
    EMBED_OBJ =
    STAGE1_TARGET =
    FLAT_BIN = $(TARGET:.bin=.flat.bin)
    KPRINTF_OBJ = kernel/kprintf-$(ARCH).o
else ifeq ($(ARCH),arm64)
    QEMU = qemu-system-aarch64
    QEMU_MEM = -m 512M
    QEMU_NET = -netdev user,id=net0 -device virtio-net-pci,netdev=net0

    # LLVM cross toolchain (bare-metal freestanding aarch64).
    CC = clang --target=aarch64-linux-gnu
    CXX = clang++ --target=aarch64-linux-gnu
    # Prefer ld.lld, then the cross linker found on Debian/Ubuntu aarch64
    # toolchains.  A bare `ld -m aarch64elf` only works when the host ld has
    # that emulation compiled in, which is not true on x86_64 binutils.
    LD := $(shell if command -v ld.lld >/dev/null 2>&1; then echo ld.lld; \
                  elif command -v aarch64-linux-gnu-ld >/dev/null 2>&1; then echo aarch64-linux-gnu-ld; \
                  else echo "ld -m aarch64elf"; fi)
    AS = clang --target=aarch64-linux-gnu
    OBJCOPY := $(shell if command -v llvm-objcopy >/dev/null 2>&1; then echo llvm-objcopy; \
                       elif command -v aarch64-linux-gnu-objcopy >/dev/null 2>&1; then echo aarch64-linux-gnu-objcopy; \
                       else echo objcopy; fi)

    # ARM boot firmware (including QEMU's raspi stub) can enable strict
    # alignment checks; avoid clang's widened 16-byte stores to 8-aligned
    # struct fields instead of depending on SCTLR.A state at EL1/EL2.
    CFLAGS = -ffreestanding -mcmodel=large -mno-unaligned-access -fno-stack-protector -fno-PIC -D__socklen_t=int -nostdlib -nostartfiles -nodefaultlibs -Wall -Wextra -O2 -g -MMD -MP -I. -I./kernel -I./drivers -I../include -Iarch/arm64 $(CODEOS_DEFINES)
    CXXFLAGS = $(CFLAGS) -std=gnu++20 -fno-exceptions -fno-rtti -fno-use-cxa-atexit
    LDFLAGS = -nostdlib -z max-page-size=0x1000

    USER_CFLAGS =
    USER_LDFLAGS =
    USER_ELF =

    # Choose the ARM64 entry point and UI.  Only one kernel_main() and one
    # event loop may be linked, so the two flavours are mutually exclusive.
    ifeq ($(ARM64_UI),zircon)
        ARM64_MAIN = arch/arm64/kernel_main.c arch/arm64/ui.c
        TARGET = codeos-1-kernel-arm64-zircon.bin
    else
        ARM64_MAIN = arch/arm64/codeos_main.c arch/arm64/codeos_ui.c
        TARGET = codeos-1-kernel-arm64.bin
    endif

    # Raspberry Pi uses the same sources but a low load address, a separate
    # boot.o (compiled with CONFIG_RPI) and its own linker script.
    ifeq ($(PLATFORM),rpi)
        TARGET = codeos-1-kernel-rpi.bin
        LDSCRIPT = linker.rpi.ld
        ARM64_ASM_FLAGS = -DCONFIG_RPI=1
        RPI_BOOT_OBJ = arch/arm64/boot-rpi.o
    endif

    # ARM64: only compile the minimal set of ARM64-compatible sources
    SRC_C = arch/arm64/serial.c \
            arch/arm64/fb.c \
            arch/arm64/fw_cfg.c \
            arch/arm64/display.c \
            arch/arm64/pci.c \
            arch/arm64/rtc.c \
            arch/arm64/handlers.c \
            arch/arm64/input.c \
            arch/arm64/string.c \
            arch/arm64/fdt.c \
            arch/arm64/mmu.c \
            arch/arm64/mailbox.c \
            arch/arm64/rpi.c \
            arch/arm64/platform.c \
            $(ARM64_MAIN) \
            kernel/kprintf.c
    SRC_CXX =
    ifeq ($(PLATFORM),rpi)
        SRC_ASM = $(filter-out arch/arm64/boot.S,$(wildcard arch/arm64/*.S)) $(RPI_BOOT_OBJ)
    else
        SRC_ASM = $(wildcard arch/arm64/*.S)
        LDSCRIPT = linker.arm64.ld
    endif
    EMBED_OBJ =
    STAGE1_TARGET =
    FLAT_BIN = $(TARGET:.bin=.flat.bin)
    KPRINTF_OBJ = kernel/kprintf-$(ARCH).o
else
    QEMU = qemu-system-x86_64
    KVM ?= -accel kvm
    QEMU_MEM ?= -m 512M
    
    # Host-forward ports are overridable (QEMU_HTTP_PORT/QEMU_SSH_PORT):
    # 2222 and 7070 are commonly taken by other dev services (an ssh
    # test server, SearXNG, a second QEMU), and QEMU refuses to start at
    # all ("Could not set up host forwarding rule") when either is busy.
    # Defaults keep the historical values: 7070 was already a re-route
    # from 8080 to clear a SearXNG conflict.
    QEMU_HTTP_PORT ?= 7070
    QEMU_SSH_PORT ?= 2222
    QEMU_NET ?= -netdev user,id=net0,hostfwd=tcp::$(QEMU_HTTP_PORT)-:80,hostfwd=tcp::$(QEMU_SSH_PORT)-:22 -device e1000,netdev=net0
    QEMU_WIFI ?= -netdev user,id=wifi,hostfwd=tcp::$(QEMU_HTTP_PORT)-:80,hostfwd=tcp::$(QEMU_SSH_PORT)-:22,dhcpstart=10.0.2.100 -device e1000,netdev=wifi
    
    # Two distinct disk images, deliberately named apart so neither can clobber
    # the other:
    #   $(LIVE_DISK_IMG)     disk.img -- pre-baked and populated, shipped on the ISO
    #   $(LEGACY_DISK_IMG)   disk.img-legacy -- empty ext2 for the losetup targets
    # The QEMU defaults below attach the legacy one, because every target that
    # uses them (run, run-disk, run-full, run-gpu, run-sb) depends on
    # disk.img-legacy. The run-iso* family passes $(LIVE_DISK_IMG) explicitly.
    QEMU_DISK ?= -hda $(LEGACY_DISK_IMG)
    QEMU_FULL_DISK ?= -drive file=$(LEGACY_DISK_IMG),format=raw,if=ide
    # LLVM toolchain: clang for C, clang++ for C++.  The final link prefers
    # the GNU cross linker (x86_64-elf-ld), then lld (PATH or rustup), and
    # only then the host GNU ld -- which cannot emit x86_64 ELF on an aarch64
    # host.  The prebuilt Qt static
    # archives are built with the large code model, whose TLS access sequence
    # (movabs $__tls_get_addr@PLTOFF64 + indirect call) ld.lld cannot relax
    # from local-dynamic to local-exec; GNU ld can.  Override any of these on
    # the command line to build with another toolchain, e.g.:
    #   make CC=gcc CXX=g++ LD=x86_64-elf-ld AS=as all
    # Cross-host builds: clang targets the host by default.  On an aarch64
    # Linux phone, Apple Silicon Mac or Termux, that makes every x86_64 flag
    # below fail ("unsupported option '-mno-mmx' for target 'aarch64-...'").
    # Pin the target explicitly when the host is not x86_64; on a native
    # x86_64 host the empty value keeps the existing behaviour byte-for-byte.
    HOST_ARCH := $(shell uname -m)
    ifneq ($(filter x86_64 amd64,$(HOST_ARCH)),)
        X86_TARGET :=
    else
        X86_TARGET := --target=x86_64-linux-gnu
    endif
    CC := clang
    CXX := clang++
    LD := $(shell ../scripts/find_x86_64_ld.sh)
    ifeq ($(strip $(LD)),)
        $(error No linker can emit x86_64 ELF; install ld.lld or x86_64-elf-binutils)
    endif
    AS := clang
    OBJCOPY ?= objcopy
    # Name the emulation explicitly for the raw-binary embed rules below.
    LD_BINARY = $(LD) -m elf_x86_64
    GRUB_MKRESCUE ?= grub-mkrescue
    GRUB_DIR ?= /usr/lib/grub/i386-pc
    # ── Auto-discover packages: scan pkgs/core/*/src for .c and .cpp ──
    # Any package with a KERN file in its src/ gets compiled into the kernel
    # Just touch pkgs/core/mypackage/src/KERN to inject your package
    # The legacy C/C++ panels package has been superseded by qt6/panels.
    # Keep other kernel-injected packages, but do not link a second GUI.
    KERN_PKG_DIRS = $(filter-out ../pkgs/core/panels/src/,$(sort $(dir $(wildcard ../pkgs/core/*/src/KERN))))
    PKG_DIRS = $(KERN_PKG_DIRS)
    ifneq ($(strip $(PKG_DIRS)),)
        PKG_SRC_C   = $(shell find $(PKG_DIRS) -name "*.c" -not -name "KERN" -not -name "*.d")
        PKG_SRC_CXX = $(shell find $(PKG_DIRS) -name "*.cpp" -not -name "KERN" -not -name "*.d")
        PKG_INCLUDES = $(addprefix -I,$(PKG_DIRS)) $(shell find $(PKG_DIRS) -mindepth 1 -type d | sed 's/^/-I/' )
    else
        PKG_SRC_C =
        PKG_SRC_CXX =
        PKG_INCLUDES =
    endif
    # PixelMan is retained as the kernel compositor backend.  The old panel
    # widgets are intentionally not linked; Qt owns the desktop UI now.
    QT_BACKEND_DIR = ../pkgs/core/panels/src

    # clang's builtin headers (stdint.h, stddef.h, stdarg.h, ...) are the
    # freestanding substitutes the x86_64-elf toolchain used to supply.  Pass
    # them as an -I and add -nostdinc so clang does not also scan the host
    # /usr/include: the kernel is freestanding and glibc headers here would be
    # both wrong and, for some headers, uncompilable.
    CLANG_RESOURCE_INCLUDE := $(shell $(CC) -print-file-name=include 2>/dev/null)

    # -flto=thin is deliberately NOT set, having been tried here and failing the
    # build twice over: CFLAGS is inherited by CXXFLAGS and cc1plus rejects
    # "-flto=thin" ("unrecognized argument to '-flto=' option: 'thin'"), and the
    # kernel links with x86_64-elf-ld rather than ld.lld -- GNU ld cannot consume
    # clang's thin-LTO bitcode without the gold plugin, and it has to be GNU ld
    # because ld.lld cannot relax the prebuilt Qt archives' local-dynamic TLS.
    # The optimisation flags that DID survive a full build are the ones kept
    # below: -O3, -ffunction-sections/-fdata-sections (with the link's
    # --gc-sections), -fomit-frame-pointer, -fno-semantic-interposition and
    # -fno-math-errno.
    CFLAGS = $(X86_TARGET) -ffreestanding -mcmodel=large -mno-red-zone -mno-mmx -mno-sse \
             -mno-sse2 -nostdlib -nostartfiles -nodefaultlibs \
             -fno-stack-protector -fno-PIC \
             -Wall -Wextra -O3 -g -MMD -MP -ffunction-sections -fdata-sections \
             -fomit-frame-pointer -fno-semantic-interposition -fno-math-errno \
              -nostdinc -I$(CLANG_RESOURCE_INCLUDE) \
              -I. -I./kernel -I./kernel/security -I./drivers -I../include -Iarch/x86_64 \
              -I$(QT6_PANELS_DIR) \
              -DLV_CONF_INCLUDE_SIMPLE -I./lvgl -isystem ./lvgl/shim \
              -I$(QT6_PANELS_DIR)/../pkgs/core/panels/src $(PKG_INCLUDES) -I$(QT_BACKEND_DIR) -I$(QT6_PANELS_DIR) $(OPENWEB_INCLUDES) $(OPENSSL_CFLAGS) $(CODEOS_DEFINES)
    # Match what GCC 16 produced here: C23 for C, (GNU) C++20 for C++.  Clang's
    # defaults are older (gnu17 / gnu++17) and would otherwise build the same
    # sources with different semantics.  CFLAGS carries no -std; only CXXFLAGS
    # needs the C++ one.
    # -fstrict-vtable-pointers is deliberately NOT here.  It is clang-only, and
    # CXXFLAGS is used for the g++ compilations too (the Qt-facing translation
    # units build with g++ to pick up its libstdc++ headers), so adding it here
    # fails the whole build with "g++: error: unrecognized command-line option
    # -fstrict-vtable-pointers".  -fstrict-enums is understood by both and
    # stays.
    CXXFLAGS = $(CFLAGS) -std=gnu++20 -fno-exceptions -fno-rtti -fno-use-cxa-atexit \
               -fstrict-enums
    LDFLAGS = -nostdlib -z max-page-size=0x1000 -z noexecstack -no-pie --gc-sections
    USER_CFLAGS = -ffreestanding -mno-red-zone -mno-mmx -mno-sse -mno-sse2 \
                  -nostdlib -nostartfiles -fno-stack-protector -fno-PIC \
                  -Wall -Wextra -O3 -g -I./userspace/include $(CODEOS_DEFINES)
    USER_LDFLAGS = -nostdlib -z max-page-size=0x1000 -z noexecstack

    # Kernel infrastructure (stays in kernel/)
    SRC_C = $(shell find kernel drivers lvgl -name "*.c" \
        -not -path "kernel/gui/*" \
        -not -name "initramfs_files.c" \
        -not -path "arch/arm64/*" -not -name "ahci.c" \
        -not -path "*/examples/*" -not -name "x11_server.c" \
        -not -name "x11_stubs.c" \
        -not -path "lvgl/src/draw/sdl/*" \
        -not -path "lvgl/src/draw/stm32_dma2d/*" \
        -not -path "lvgl/src/draw/renesas/*" \
        -not -path "lvgl/src/draw/swm341_dma2d/*" \
        -not -path "lvgl/src/draw/arm2d/*" \
        -not -path "lvgl/src/draw/nxp/*" \
        -not -path "lvgl/src/extra/libs/*" \
        -not -path "lvgl/src/extra/others/*") \
        arch/pci.c arch/serial.c arch/rtc.c arch/apic.c arch/x86_64/cpu.c \
        lvgl_wm.c lvgl_port.c

    # Package sources (auto-discovered from pkgs/core/*/src/)
SRC_C   += $(PKG_SRC_C)
SRC_C   += $(QT_BACKEND_DIR)/updater.c
SRC_C   += $(QT_BACKEND_DIR)/lgame.c
SRC_C   += $(QT_BACKEND_DIR)/lgame_pong.c
SRC_C   += $(QT_BACKEND_DIR)/lgame_snake.c
SRC_C   += $(QT_BACKEND_DIR)/lgame_rooms.c
# The DevStore fetch inner-workings (the CodeOS-native curl alternative:
# http_get + pkg_* instead of curl/sudo installer). It is called by the live
# Qt DevStore panel under qt6/panels, and listed here because panels/src is
# not in KERN's auto-discovery.
SRC_C   += $(QT_BACKEND_DIR)/fetch.c
SRC_C   += kernel/x11_server.c kernel/x11_stubs.c
    SRC_CXX = kernel/cxx_support.cpp kernel/stdcxx_support.cpp kernel/xserver.cpp arch/fb.cpp \
              arch/cursor_theme.cpp \
              kernel/desktop.cpp kernel/qt_desktop.cpp kernel/snow_desktop.cpp \
              $(QT_BACKEND_DIR)/pixelman.cpp $(HYPERDE_CXX) $(PKG_SRC_CXX)
    SRC_ASM = $(shell find arch -maxdepth 1 -name "*.S")
    TARGET = codeos-1-kernel.bin
    LDSCRIPT = linker.ld
    EMBED_OBJ = kernel/embed_kernel.o kernel/embed_limine.o kernel/embed_limine_conf.o kernel/embed_splash.o
    STAGE1_TARGET = codeos-1-kernel-stage1.bin
endif

# Jengine is part of the native runtime so kernel-rendered pages and other
# CodeOS components use the same evaluator as the calculator APIs.
SRC_C += ../src/jengine.c
SRC_C += ../pkgs/core/openweb/src/ow_engine.c

# The bas boot probe (kernel/bas_probe.c) needs nothing here: the SRC_C `find`
# already picks it up, like ncvm_probe.c and zircapp_probe.c.  It is called
# unconditionally from main.c and prints one informational line when
# /bin/bas-selftest is absent from the image, rather than being hidden behind a
# -DHAVE_BAS_PROBE -- make cannot see a flag change (kernel/main.o depends on
# kernel/main.c, not on this file), so a conditional define would leave the
# probe compiled out on the first build after a bas checkout appears, silently
# and with no error.  Do NOT `SRC_C +=` it as well: that links bas_probe.o
# twice and fails with "multiple definition of bas_probe_run".

# OpenWeb is an optional checkout.  Search the common sibling locations and
# only add an include directory when it really exists; a stale absolute path
# otherwise makes clean builds fail on every other machine.
OPENWEB_LITEHTML_DIR ?= $(firstword $(foreach d, \
    ../Openweb/litehtml/include \
    ../Openweb/eclipse/litehtml/include \
    ../OpenWeb/litehtml/include \
    ../OpenWeb/eclipse/litehtml/include, \
    $(if $(wildcard $(d)/litehtml/litehtml.h),$(d))))
ifneq ($(strip $(OPENWEB_LITEHTML_DIR)),)
    OPENWEB_INCLUDES = -I$(OPENWEB_LITEHTML_DIR)
else
    OPENWEB_INCLUDES =
endif

# ── Genuine OpenSSL TLS backend, linked freestanding ──────────────
# The kernel can build against upstream OpenSSL (pkgs/core/openssl) with no
# BSD-socket or hosted-libc dependency.  The static archives are produced by
# the freestanding OpenSSL build (see pkgs/core/openssl/README); when they are
# present we enable the OpenSSL https_get path and link libcrypto/libssl.
# RISC-V uses the built-in TLS/minimal path until OpenSSL is cross-built.
OPENSSL_LIBDIR ?= ../pkgs/core/openssl/lib
OPENSSL_LIBS := $(wildcard $(OPENSSL_LIBDIR)/libcrypto.a $(OPENSSL_LIBDIR)/libssl.a)
ifneq ($(strip $(OPENSSL_LIBS)),)
    ifeq ($(ARCH),riscv64)
        OPENSSL_CFLAGS =
        OPENSSL_LDLIBS =
    else
        OPENSSL_CFLAGS = -DHTTPS_USE_OPENSSL=1 -DMBEDTLS_NO_UDBL_DIVISION
        OPENSSL_LDLIBS = $(OPENSSL_LIBS)
    endif
else
    OPENSSL_CFLAGS =
    OPENSSL_LDLIBS =
endif

# The OpenSSL shim/client must resolve <stdio.h>/<stdlib.h>/<time.h> to the
# package's freestanding sysroot (freestd) first, otherwise mbedtls's minimal
# shims shadow it.  This include ordering applies ONLY to these two objects --
# never to the rest of the kernel.
../pkgs/core/openssl/src/ossl_shim.o ../pkgs/core/openssl/src/ossl_https.o: \
        CFLAGS := -I../pkgs/core/openssl/freestd -I../pkgs/core/openssl/freestd/sys $(CFLAGS)

# bas programs: one binary per pkgs/core/bas/src/*.ba, cross-compiled into
# real CodeOS userland ELFs by userspace/Makefile's bas_progs.  The list is
# computed here rather than written by a sub-make, because USER_ELF has to be
# known at parse time for the disk.img population to copy the binaries -- a
# generated makefile fragment would not exist yet on a clean tree, and the
# programs would silently be left out of the image.
#
# The wildcard on BAS_DIR is what keeps this optional: with no sibling bas
# checkout (as on a machine that has never run `make bas`) BAS_PROGS is empty
# and the build is exactly what it was before.  Same treatment as the OpenWeb
# tree, which pkg_repo_dev[] in kernel/kernel/pkg.c also gates on a checkout.
# Paths are relative to THIS directory, which is one level below the tree root,
# so the sibling checkout is at ../../bas -- `../bas` would be <root>/bas and
# silently resolve to nothing, which is exactly how the bas programs go missing
# from the image with no error anywhere.
BAS_DIR ?= $(firstword $(wildcard ../../bas ../bas /usr/local/share/bas))
BAS_SRC = ../pkgs/core/bas/src
BAS_PROGS = $(if $(wildcard $(BAS_DIR)/compiler/Cargo.toml),\
             $(addprefix bas-,$(notdir $(basename $(wildcard $(BAS_SRC)/*.ba)))))

# ArkUI/ACE: the in-tree runtime under ../arkui is a normal CodeOS userspace
# program.  userspace/Makefile compiles its freestanding C sources with crt0,
# the same libc objects and the linker script used by every other /bin program;
# this Makefile embeds the result as /bin/ace-layout.  ace_probe.c runs it at
# boot, cmd_ace() runs it from the shell, and the Qt desktop's ACE UI slot runs
# the same binary as a user window.
#
# Auto-enable whenever the checked-in runtime exists.  Unlike the old upstream
# submodule/CMake path this needs no cmake, no C++ runtime and no host
# libstdc++ archive, so it works for both x86_64 and arm64 cross builds.  An
# explicit ACE_BUILD=0 still drops it from the image; ace-check reports that,
# rather than silently passing.
ACE_BUILD ?= auto
ifeq ($(ACE_BUILD),auto)
    ACE_BUILD := $(if $(wildcard ../arkui/include/arkui.h),1,0)
endif
ACE_PROGS = $(if $(filter 1,$(ACE_BUILD)),ace-layout)
ACE_ELF_COPY = $(addprefix userspace/,$(ACE_PROGS))
ACE_ELF = $(firstword $(ACE_ELF_COPY))

# zircapp needs the Zircon submodule, which is optional on a plain clone.
# Userspace/Makefile omits the binary when it is absent, so keep the kernel's
# embedded program list in step rather than embedding a file that was never
# built.
ZC_MAIN_SRC   = ../Zircon/pkgs/core/base/zircapp/src/zircapp.c
ZIRCAPP_PROG  = $(if $(wildcard $(ZC_MAIN_SRC)),zircapp)

USER_PROGS = init shell csh $(ZIRCAPP_PROG) zircon-notify zircon-clock zircon-info apk-parser android-container android-apps code-music audio-demo linux-runner crosvm-launcher ncvm ld-codeos terminal syscall_test openweb wineserver wine-runner linux-probe run-as dnslookup leveltest netbeam android-launcher android-clock android-calculator android-settings android-dialer android-music android-browser android-camera android-calendar android-keyboard chromium-launcher offline-ide $(BAS_PROGS) $(ACE_PROGS)
USER_ELF = $(addprefix userspace/,$(USER_PROGS))
BAS_ELF = $(addprefix userspace/,$(BAS_PROGS))

# ── Rust backends (optional) ──
# OpenWeb's HTTP/render backend and the Windowland compositor are Rust static
# archives.  The no-std target follows the kernel architecture: x86_64 images
# need x86_64-unknown-none, arm64 images need aarch64-unknown-none.  A host
# without that target falls back to rust_fallback.c, which supplies the same
# C ABI with reduced behaviour and still boots.  The aarch64 nightly rustup
# install works as-is: no x86_64 toolchain path and no x86 target features are
# baked into the aarch64 recipe.  USE_RUST=1/0 overrides detection.
RUST_ALL_TARGETS = x86_64-unknown-none aarch64-unknown-none riscv64gc-unknown-none-elf
ifeq ($(ARCH),arm64)
RUST_TARGET ?= aarch64-unknown-none
else ifeq ($(ARCH),riscv64)
RUST_TARGET ?= riscv64gc-unknown-none-elf
else
RUST_TARGET ?= x86_64-unknown-none
endif
RUST_TARGET_LIBDIR := $(shell $(RUSTC) --print target-libdir --target $(RUST_TARGET) 2>/dev/null)
RUST_AVAILABLE := $(if $(and $(CARGO),$(RUSTC),$(wildcard $(RUST_TARGET_LIBDIR)/libcore*)),1,0)
USE_RUST ?= $(RUST_AVAILABLE)

RUSTFLAGS = -C no-redzone
ifeq ($(RUST_TARGET),x86_64-unknown-none)
# Match the kernel's -mno-mmx/-mno-sse/-mno-sse2.  These flags are invalid on
# aarch64 (and neon must stay enabled there), so they are target-gated.
RUSTFLAGS += -C target-feature=-mmx,-sse,-sse2,+soft-float
endif

RUST_DIR = kernel/rust_ow
RUST_LIB = $(RUST_DIR)/target/$(RUST_TARGET)/release/libow_http.a

ifeq ($(USE_RUST),1)
$(RUST_LIB): $(wildcard $(RUST_DIR)/src/*.rs) $(RUST_DIR)/Cargo.toml
	cd $(RUST_DIR) && RUSTFLAGS="$(RUSTFLAGS)" $(CARGO) build --target $(RUST_TARGET) --release
endif

# ── HyperDE compositor shell (C++) ──
HYPERDE_DIR = kernel/hyperde
HYPERDE_CXX = $(HYPERDE_DIR)/hyperde_shell.cpp \
              $(HYPERDE_DIR)/hyperde_config.cpp \
              $(HYPERDE_DIR)/hyperde_theme.cpp \
              $(HYPERDE_DIR)/hyperde_keybind.cpp \
              $(HYPERDE_DIR)/hyperde_launcher.cpp \
              $(HYPERDE_DIR)/hyperde_notify.cpp \
              $(HYPERDE_DIR)/hyperde_native.cpp \
              $(HYPERDE_DIR)/hyperde_wayland.cpp

# ── CDP Bridge for Chromium (runs in debian-minimal container) ──
CDP_BRIDGE_SRC = ../pkgs/core/chromium-launcher/src/cdp_bridge.c
CDP_BRIDGE_BIN = disk/usr/local/bin/cdp_bridge
# The bridge is a Linux ELF executed inside the debian-minimal container.
# Debian/Ubuntu spell the cross compiler x86_64-linux-gnu-gcc; elsewhere fall
# back to the host C compiler so the image still builds.  Override with
# `make CDP_CC=...` when a specific Linux cross toolchain is required.
CDP_CC ?= $(shell command -v x86_64-linux-gnu-gcc 2>/dev/null || \
                   command -v gcc 2>/dev/null || \
                   command -v cc 2>/dev/null || echo cc)

$(CDP_BRIDGE_BIN): $(CDP_BRIDGE_SRC)
	@echo "Building CDP bridge for container with $(CDP_CC)..."
	mkdir -p $(dir $@)
	$(CDP_CC) -O2 -Wall -Wextra -std=c11 -D_GNU_SOURCE -o $@ $(CDP_BRIDGE_SRC) -lpthread

# ── Rust tiling window manager (Windowland, formerly Penrose) ──
RUST_PR_DIR = kernel/rust_penrose
RUST_PR_LIB = $(RUST_PR_DIR)/target/$(RUST_TARGET)/release/libwindowland.a

RUST_PR_SRCS = $(wildcard $(RUST_PR_DIR)/src/*.rs) \
               $(wildcard $(RUST_PR_DIR)/src/core/*.rs) \
               $(wildcard $(RUST_PR_DIR)/src/core/layout/*.rs) \
               $(wildcard $(RUST_PR_DIR)/src/pure/*.rs) \
               $(wildcard $(RUST_PR_DIR)/src/builtin/*.rs) \
               $(wildcard $(RUST_PR_DIR)/src/builtin/layout/*.rs)

ifeq ($(USE_RUST),1)
$(RUST_PR_LIB): $(RUST_PR_SRCS) $(RUST_PR_DIR)/Cargo.toml
	cd $(RUST_PR_DIR) && RUSTFLAGS="$(RUSTFLAGS)" $(CARGO) build --target $(RUST_TARGET) --release
endif

# ── Qt6 Panel Objects ──
QT6_DIR = ../qt6
QT6_PANELS_DIR = $(QT6_DIR)/panels
QT6_SYSROOT = $(QT6_DIR)/sysroot/usr
GCC_LIBDIR := $(dir $(shell $(CC) -print-libgcc-file-name 2>/dev/null))
QT6_LIBS = -L$(QT6_SYSROOT)/lib -lQt6Widgets -lQt6Gui -lQt6Core -lQt6Concurrent -lQt6BundledHarfbuzz -lQt6BundledFreetype -lQt6BundledLibpng -lQt6BundledLibjpeg -lQt6BundledPcre2 -lQt6BundledZLIB -lcodeos_fonts -lcodeos_image -L$(GCC_LIBDIR) -lgcc
QT6_APP_OBJS = $(addprefix $(QT6_PANELS_DIR)/, \
    terminal.o app_host.o calc.o settings.o \
    about.o sys_info.o exit.o \
    sys_mon.o explorer.o \
    netbeam.o ziggy.o notes.o clock.o convert.o devstore.o)

# Qt application sources live in pkgs/extra/qt_apps; their objects remain
# with the Qt frontend so the linker and incremental builds stay simple.

QT6_OBJS = $(QT6_PANELS_DIR)/codeos_platform.o $(QT6_PANELS_DIR)/codeos_plugin.o $(QT6_PANELS_DIR)/font_embed.o $(QT6_PANELS_DIR)/font_data.o $(QT6_PANELS_DIR)/codeos_fdb.o $(QT6_PANELS_DIR)/moc_qt_panels.o $(QT6_PANELS_DIR)/qt_panels_common.o $(QT6_PANELS_DIR)/qt_panels_shell.o $(QT6_APP_OBJS) $(QT6_PANELS_DIR)/qt_panels_openweb.o $(QT6_PANELS_DIR)/qt_panels_installer.o $(QT6_PANELS_DIR)/qt_panels_lt.o $(QT6_PANELS_DIR)/qt_panels_manager.o $(QT6_PANELS_DIR)/qt_panels_main.o $(QT6_PANELS_DIR)/ow_html.o $(QT6_PANELS_DIR)/openweb_core.o $(QT6_PANELS_DIR)/qt6_got.o $(QT6_PANELS_DIR)/qt6_compat.o $(QT6_PANELS_DIR)/qt6_stdpaths.o $(QT6_PANELS_DIR)/codeos_font.o $(QT6_PANELS_DIR)/codeos_freetype.o $(QT6_PANELS_DIR)/codeos_image.o $(QT6_PANELS_DIR)/codeos_window_manager.o $(QT6_PANELS_DIR)/codeos_file_manager.o $(QT6_PANELS_DIR)/codeos_terminal.o $(QT6_PANELS_DIR)/moc_codeos_window_manager.o $(QT6_PANELS_DIR)/moc_codeos_file_manager.o $(QT6_PANELS_DIR)/moc_codeos_terminal.o

# Panels are built by a sub-make; a stamp file carries its result back to
# this make so source edits actually trigger recompilation (a bare
# "$(QT6_OBJS):" rule never fires once the .o files exist).
QT6_PANELS_STAMP = $(QT6_PANELS_DIR)/.built.stamp
QT6_PANELS_SRC = $(wildcard $(QT6_PANELS_DIR)/*.cpp) \
                 $(wildcard $(QT6_PANELS_DIR)/*.c) \
                 $(wildcard $(QT6_PANELS_DIR)/*.h) \
                 $(QT6_PANELS_DIR)/Makefile

# Panels objects are produced exclusively by the panels sub-make: they mix
# sources from qt6/platform, pkgs/core/panels/src and generated moc files,
# so this make must not compile them itself (a generic "%.o: %.cpp" match
# would silently rebuild them from stale duplicates with kernel flags).
# The stamp carries source-change information back to $(TARGET); the bare
# object rule below only fires when an object file is missing entirely.
QT6_PANELS_STAMP = $(QT6_PANELS_DIR)/.built.stamp
QT6_PANELS_SRC := $(shell find $(QT6_DIR) ../pkgs/core/panels ../pkgs/extra/qt_apps \
	-path $(QT6_DIR)/.qt6-build -prune -o \
	\( -name '*.cpp' -o -name '*.c' -o -name '*.h' \) -print 2>/dev/null) \
	$(QT6_PANELS_DIR)/Makefile

$(QT6_PANELS_STAMP): $(QT6_PANELS_SRC)
	$(MAKE) -C $(QT6_PANELS_DIR)
	touch $@

$(QT6_OBJS):
	$(MAKE) -C $(QT6_PANELS_DIR)

ifeq ($(ARCH),riscv64)
OBJ_ALL = $(SRC_C:.c=.o) $(SRC_CXX:.cpp=.o) $(SRC_ASM:.S=.o)
else
OBJ_ALL = $(SRC_C:.c=.o) $(SRC_CXX:.cpp=.o) $(SRC_ASM:.S=.o) kernel/initramfs_files.o
endif

# Auto-dependency files (rebuilt automatically by GCC -MMD -MP)
DEPFILES = $(OBJ_ALL:.o=.d)
-include $(DEPFILES)

# ── RISC-V overrides: use per-arch shared object names to avoid cross-arch pollution ──
ifeq ($(ARCH),riscv64)
    USER_ELF :=
    QT6_OBJS :=
    QT6_LIBS :=
    QT6_PANELS_STAMP :=
    OPENSSL_LIBS :=
    OPENSSL_LDLIBS :=
    OPENSSL_CFLAGS :=
    KPRINTF_OBJ = kernel/kprintf-riscv64.o
    JENGINE_OBJ = ../src/jengine-riscv64.o
    OW_ENGINE_OBJ = ../pkgs/core/openweb/src/ow_engine-riscv64.o
    OBJ_ALL  := $(filter-out kernel/kprintf.o ../src/jengine.o ../pkgs/core/openweb/src/ow_engine.o,$(SRC_C:.c=.o)) \
                $(SRC_CXX:.cpp=.o) $(SRC_ASM:.S=.o) \
                $(KPRINTF_OBJ) $(JENGINE_OBJ) $(OW_ENGINE_OBJ)
endif

# ── ARM64 overrides: nullify x86_64-only build dependencies ──
ifeq ($(ARCH),arm64)
    USER_ELF :=
    QT6_OBJS :=
    QT6_LIBS :=
    # The stamp's only consumer is $(TARGET)'s prerequisite list.  Without
    # this, an ARM64 build still invokes the x86-64-only Qt panels sub-make
    # (which needs moc, a Qt sysroot and host libstdc++) for no reason.
    QT6_PANELS_STAMP :=
    # pkgs/core/openssl/lib/*.a are prebuilt x86_64 archives.  ld.lld rejects
    # them with "incompatible with elf64-littleaarch64"; the ARM64 source list
    # has no HTTPS caller, so they are neither needed nor usable here.
    OPENSSL_LIBS :=
    OPENSSL_LDLIBS :=
    OPENSSL_CFLAGS :=
    # Sources shared with the x86_64 build (kernel/kprintf.c, ../src/jengine.c
    # and ../pkgs/core/openweb/src/ow_engine.c) are compiled under per-arch
    # object names: this tree holds both archs' artifacts side by side, and a
    # stale cross-arch .o would otherwise get linked into the arm64 image
    # ("file in wrong format"). Their -MMD depfiles are included below because
    # the DEPFILES include above is expanded before these overrides exist.
    KPRINTF_OBJ = kernel/kprintf-arm64.o
    JENGINE_OBJ = ../src/jengine-arm64.o
    OW_ENGINE_OBJ = ../pkgs/core/openweb/src/ow_engine-arm64.o
    OBJ_ALL  := $(filter-out kernel/kprintf.o ../src/jengine.o ../pkgs/core/openweb/src/ow_engine.o,$(SRC_C:.c=.o)) \
                $(SRC_CXX:.cpp=.o) $(SRC_ASM:.S=.o) \
                $(KPRINTF_OBJ) $(JENGINE_OBJ) $(OW_ENGINE_OBJ)
endif

# The Qt6 desktop is optional on x86_64 too: its prebuilt static archives are
# not always checked out (a plain clone has the headers and panel sources but
# no libQt6Core.a/libQt6Gui.a/libQt6Widgets.a).  Without them the final link
# cannot resolve Qt symbols, so drop the panels and their libraries.  The
# kernel already declares the four qt6_panels_* entry points weak in
# kernel/desktop.cpp, so qt_desktop_init() then returns 0 and main.c falls
# back to the console shell instead of failing the build.  A full checkout
# with all three archives keeps the exact previous Qt-linked image.
ifneq ($(ARCH),arm64)
QT6_CORE_ARCHIVES = $(wildcard $(QT6_SYSROOT)/lib/libQt6Core.a \
                                $(QT6_SYSROOT)/lib/libQt6Gui.a \
                                $(QT6_SYSROOT)/lib/libQt6Widgets.a)
ifneq ($(words $(QT6_CORE_ARCHIVES)),3)
QT6_OBJS :=
QT6_LIBS :=
QT6_PANELS_STAMP :=
endif
endif

$(KPRINTF_OBJ): kernel/kprintf.c
	$(CC) $(CFLAGS) -std=gnu23 -c $< -o $@

$(JENGINE_OBJ): ../src/jengine.c
	$(CC) $(CFLAGS) -std=gnu23 -c $< -o $@

$(OW_ENGINE_OBJ): ../pkgs/core/openweb/src/ow_engine.c
	$(CC) $(CFLAGS) -std=gnu23 -c $< -o $@

-include $(wildcard $(KPRINTF_OBJ:.o=.d) $(JENGINE_OBJ:.o=.d) $(OW_ENGINE_OBJ:.o=.d))

# ── Rust backend selection ──
# Both architectures link the two Rust archives when USE_RUST=1.  On x86_64 the
# desktop actually calls the exported windowland_* / penrose_* symbols; on
# arm64 the same aarch64-unknown-none archives are available to any code that
# references them, while the current arm64 shell does not.  A Rust-less x86_64
# image links rust_fallback.o so the same C ABI still builds and boots; arm64
# has no OpenWeb/Windowland callers and therefore needs no fallback.
RUST_FALLBACK_OBJ = rust_fallback.o
RUST_FALLBACK_DEP = rust_fallback.d
ifeq ($(USE_RUST),1)
RUST_LINK = $(RUST_LIB) $(RUST_PR_LIB)
else ifeq ($(ARCH),x86_64)
# Kept out of SRC_C/PHASE1_OBJ so the object is not listed twice on the link
# line (ld would then see every global definition twice).  The generic
# %.o: %.c rule builds it as a prerequisite of the two link targets below.
RUST_LINK = $(RUST_FALLBACK_OBJ)
else
RUST_LINK =
endif

# The generic object rule emits rust_fallback.d via -MMD; include it here as
# well so a header change rebuilds the fallback.  The main DEPFILES include
# above is expanded before RUST_LINK is known.
ifneq ($(filter $(RUST_FALLBACK_OBJ),$(RUST_LINK)),)
-include $(RUST_FALLBACK_DEP)
endif

.PHONY: all clean check run run-qemu iso arm64 arm64-rpi arm64-rpi-run arm64-rpi4-run rpi-dtb arm64-run arm64-run-nographic arm64-run-display arm64-run-input sign-efi signed-iso run-sb sb-vars install-image install install-device run-installed
.PHONY: codec-check codec-fuzz-check apk-parser-check ncvm-check jengine-check cursor-check rust-target-check pmm-check rpi-check arch-parity-check

all: $(USER_ELF) $(TARGET) $(FLAT_BIN)

# Fast, side-effect-free environment validation for CI and contributors.
# Keep this separate from `all`: checking a checkout should not generate
# objects, download Rust crates, or require QEMU.
check:
	@command -v $(CC) >/dev/null || { echo "error: compiler not found: $(CC)" >&2; exit 1; }
	@command -v $(CXX) >/dev/null || { echo "error: C++ compiler not found: $(CXX)" >&2; exit 1; }
	@command -v $(firstword $(LD)) >/dev/null || { echo "error: linker not found: $(LD)" >&2; exit 1; }
	@command -v python3 >/dev/null || { echo "error: python3 not found" >&2; exit 1; }
ifeq ($(USE_RUST),1)
	@command -v $(CARGO) >/dev/null || { echo "error: cargo not found (required for the Rust backends)" >&2; exit 1; }
	@echo "note: Rust backends enabled ($(RUST_TARGET))"
else
ifeq ($(ARCH),x86_64)
	@echo "note: Rust backend disabled (USE_RUST=0, target $(RUST_TARGET) unavailable); using C fallback"
else
	@echo "note: Rust backend disabled (USE_RUST=0, target $(RUST_TARGET) unavailable); no OpenWeb/Windowland callers on $(ARCH)"
endif
endif
	@echo "Build environment OK ($(CC), $(CXX), $(LD))"
	@$(MAKE) pmm-check
	@$(MAKE) fetch-conf-check

# Host-side check for /configs/os/fetch.conf: compiles the real pkg.c against
# a stubbed filesystem, then exercises add/enable/manual-edit/reload/legacy.
fetch-conf-check:
	@python3 scripts/fetch_conf_check.py

# Host-side allocator/scheduler checks.  The harness includes the real
# kernel/pmm.c and runs it against a stubbed kernel environment, then does a
# freestanding compile of kernel/sched.c; all paths stay inside kernel/.
pmm-check:
	@CC=$(CC) python3 scripts/pmm_check.py

# Compile both no-std crates for both kernel triples and pin the Makefile's
# toolchain/target selection.  Reverts prove the checks are sensitive: an
# x86-only panic logger must fail on aarch64, and a hard-coded x86_64 host
# toolchain path must fail the Makefile assertion.
rust-target-check:
	@python3 scripts/rust_target_check.py

# Build the in-tree ArkUI runtime and prove the image payload carries its
# markers.  A skip is printed rather than passing silently: ACE_BUILD=0 really
# leaves /bin/ace-layout out of the image, and the boot probe reports it.
ace-check:
ifeq ($(ACE_BUILD),1)
	$(MAKE) $(ACE_ELF_COPY)
	@grep -a -q 'ACEOS layout begin' $(ACE_ELF) || { \
	    echo "error: $(ACE_ELF) does not contain the engine probe"; exit 1; }
	@grep -a -q 'ACEOS' $(ACE_ELF) && grep -a -q 'failure' $(ACE_ELF) || { \
	    echo "error: $(ACE_ELF) does not contain the assertion report"; exit 1; }
	@echo "ArkUI ACE layout engine checks passed"
else
	@echo "ArkUI ACE checks skipped (ACE_BUILD=$(ACE_BUILD); need x86_64 host, cmake and arkui)"
endif

# Host-side decoder checks. They live in pkgs/core/codec/tests/ because the
# decoders themselves are a kernel package: the point is to compile the *real*
# kernel sources with -DCODEC_HOST_TEST (which switches codec_alloc.h from
# mm_alloc to libc malloc) and run them against independently generated
# fixtures. Kept here as a target so `make -C kernel codec-check` works; the
# top-level `make check` runs the same script.
codec-check:
	@sh ../pkgs/core/codec/tests/run.sh

codec-fuzz-check:
	@sh ../pkgs/core/codec/tests/fuzz.sh

# These three were advertised in .PHONY with no recipe at all, so
# `make -C kernel ncvm-check` (and the other two) exited 0 without running a
# single test.  Delegate to the Makefiles that own the real recipes instead.
apk-parser-check:
	$(MAKE) -C userspace apk-parser-check

ncvm-check:
	$(MAKE) -C .. ncvm-check

jengine-check:
	$(MAKE) -C .. jengine-check

# Boots the ISO (with the pre-baked disk.img attached) into QEMU, then checks the
# Bibata cursor loader and the rendered arrow probe against the theme files
# themselves: the kernel's per-style FNV-1a CRC must equal a host recomputation
# of the same 24px Xcursor chunk, and the arrow readback must equal the alpha
# blend at the hotspot the file declares. Needs QEMU and a built ISO.
cursor-check:
	@python3 scripts/cursor_check.py

# Unified x86_64 + arm64 build/boot/identity check (needs both QEMU emulators).
arch-parity-check:
	@python3 scripts/arch_parity_check.py

arm64:
	$(MAKE) ARCH=arm64 all

# Raspberry Pi (kernel8.img) build: low load address, DTB from x0, VideoCore
# mailbox framebuffer.  Uses a separate boot object so virt artifacts survive.
arm64-rpi:
	$(MAKE) ARCH=arm64 PLATFORM=rpi all

RPI_DTBS = dts/raspi3b.dtb dts/raspi4b.dtb dts/raspberrypi-zero2w.dtb dts/raspberrypi5.dtb
rpi-dtb: $(RPI_DTBS)

# Host-side check of the real FDT reader and Pi discovery code.  It runs
# against the same .dtb files QEMU gets, so a header-offset or ranges bug is
# caught without needing a Raspberry Pi on the desk.
rpi-check:
	@command -v dtc >/dev/null 2>&1 || { echo "Raspberry Pi FDT checks skipped (dtc not found)"; exit 0; }
	@$(MAKE) rpi-dtb
	@cc -std=c11 -Wall -Wextra -I. -Ikernel -Iarch/arm64 \
	    -o /tmp/codeos-rpi-test tests/rpi_test.c arch/arm64/fdt.c arch/arm64/rpi.c
	@/tmp/codeos-rpi-test dts

dts/%.dtb: dts/%.dts
	@command -v dtc >/dev/null 2>&1 || { echo "dtc is required to build Raspberry Pi DTBs"; exit 1; }
	dtc -I dts -O dtb -o $@ $<

CODEOS_RPI_FLAT = codeos-1-kernel-rpi.flat.bin
# These targets are invoked without ARCH=arm64, so $(QEMU) is the x86_64 one.
RPI_QEMU ?= qemu-system-aarch64

arm64-rpi-run:
	$(MAKE) ARCH=arm64 PLATFORM=rpi $(CODEOS_RPI_FLAT)
	$(MAKE) rpi-dtb
	$(RPI_QEMU) -machine raspi3b -cpu cortex-a53 -m 1G -serial stdio -display none \
		-dtb dts/raspi3b.dtb -kernel $(CODEOS_RPI_FLAT)

arm64-rpi4-run:
	$(MAKE) ARCH=arm64 PLATFORM=rpi $(CODEOS_RPI_FLAT)
	$(MAKE) rpi-dtb
	$(RPI_QEMU) -machine raspi4b -cpu cortex-a72 -m 2G -serial stdio -display none \
		-dtb dts/raspi4b.dtb -kernel $(CODEOS_RPI_FLAT)

# Each userspace ELF delegates to userspace/Makefile, which owns the real
# dependency graph -- the sources live in pkgs/core/<name>/src and
# pkgs/extra/<name>/src, not in this tree, so this Makefile has no
# meaningful prerequisites to declare.
#
# FORCE is what makes this correct.  A rule with no prerequisites whose target
# already exists is considered up to date, so this recipe never ran on any
# build after the first one: editing a userspace source rebuilt nothing, and
# because neither the ELF nor kernel/initramfs_files.c changed, neither did the
# kernel binary or the ISO that embeds them.  The result was a freshly
# timestamped ISO and kernel silently carrying the old program, which is worse
# than a build error because nothing looks wrong.  Confirmed by touching
# pkgs/core/shell/src/shell.c and watching userspace/shell keep its old
# timestamp through a full `make codeos-1.0.iso`.
#
# With FORCE the sub-make runs every time, and it is userspace/Makefile that
# decides whether anything is actually out of date.  ELF mtimes still only
# move on a real recompile, so the initramfs and the ISO are not churned
# either.
# $(BAS_ELF) is filtered out: it has its own recipe below, and a second recipe
# for the same target would silently win over this one.  ace-layout is not
# filtered -- it is a normal userspace program now, built by the rule above
# from the in-tree ArkUI sources.
$(filter-out $(BAS_ELF),$(USER_ELF)): FORCE
	$(MAKE) -C userspace $(notdir $@)

# The bas programs are built as a set by one sub-make invocation rather than
# one per program: each `bas build` compiles the SDK and the platform libc from
# source, so building them individually would repeat that work N times.
$(BAS_ELF): bas_progs
.PHONY: bas_progs
bas_progs:
	$(MAKE) -C userspace bas_progs BAS_DIR=$(abspath $(BAS_DIR))
	@for e in $(BAS_ELF); do test -f $$e || { \
	    echo "error: $$e was not built (see above)"; exit 1; }; done

# Never a real file, so it is always out of date and never satisfied by an
# existing file of that name.
.PHONY: FORCE
FORCE:

%.o: %.c
	$(CC) $(CFLAGS) -std=gnu23 -c $< -o $@

# Vendored LVGL: benign warnings (variables only used inside disabled asserts)
lvgl/src/%.o: CFLAGS += -Wno-unused-but-set-variable

%.o: %.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

# The packaged litehtml headers are hosted C++ headers and include the
# standard library (cstdlib, memory, ...).  Keep those includes local to this
# translation unit; adding them to every freestanding kernel source would
# accidentally pull hosted libc declarations into unrelated code.
kernel/codeos_litehtml.o kernel/kernel/codeos_litehtml.o: CXXFLAGS += $(STDCXX_INCLUDES)

# cxx_support.cpp needs SSE for double return values (x86_64 ABI compliance)
# TEMPORARY: g++ so that the Qt desktop #GP can be isolated to this TU's codegen.
# clang++ under the same flags faults; the symbol/ABI contract is provably identical.
# To restore clang-only later, revert this rule and remove the CXXSUPPORT_EXTRA hook in
# Makefile line 363, then rebuild clean.
kernel/cxx_support.o: kernel/cxx_support.cpp
	$(HOST_GCC) $(filter-out -nostdinc -I$(CLANG_RESOURCE_INCLUDE),$(CXXFLAGS)) $(STDCXX_INCLUDES) -msse -msse2 -c $< -o $@

# iostream vtables: explicit instantiation against the host libstdc++
# headers (the freestanding kernel toolchain ships no libstdc++).  Must run
# in hosted mode (no -ffreestanding) so <sstream>/<locale> are available.
#
# clang++ parses the headers, but the libstdc++ header tree belongs to the
# host GCC, so its version and include dir are asked of g++ -- clang's
# -dumpversion reports clang's own version and would point at a tree that
# does not exist.
HOST_CXX ?= clang++
HOST_GCC ?= g++
HOST_GCC_VERSION := $(shell $(HOST_GCC) -dumpfullversion -dumpversion 2>/dev/null | cut -d. -f1)
HOST_GCC_MACHINE := $(shell $(HOST_GCC) -dumpmachine 2>/dev/null)
HOST_CXX_INCLUDE := /usr/include/c++/$(HOST_GCC_VERSION)
HOST_CXX_TARGET_INCLUDE := $(HOST_CXX_INCLUDE)/$(HOST_GCC_MACHINE)
HOST_GCC_INCLUDE := $(shell $(HOST_GCC) -print-file-name=include 2>/dev/null)
STDCXX_INCLUDES = \
    -isystem $(HOST_CXX_INCLUDE) \
    -isystem $(HOST_CXX_TARGET_INCLUDE) \
    -isystem $(QT6_SYSROOT)/include \
    -isystem $(QT6_SYSROOT)/include/stubs \
    -isystem $(HOST_GCC_INCLUDE)

kernel/stdcxx_support.o: kernel/stdcxx_support.cpp
	$(HOST_CXX) -mcmodel=large -mno-red-zone \
	    -fno-stack-protector -fno-PIC -fno-plt \
	    -Wall -Wextra -Wno-builtin-declaration-mismatch \
	    -O2 -g -MMD -MP \
	    -fno-exceptions -frtti -fno-threadsafe-statics \
	    -std=gnu++17 -msse -msse2 \
	    -c $< -o $@

arch/vectors.S: arch/genvectors.py
	python3 $< > $@

%.o: %.S
	$(AS) $(X86_TARGET) -g -c -o $@ $<

# Separate object for the Raspberry Pi boot path so the virt and Pi images can
# coexist in the same tree without a clean between builds.
arch/arm64/boot-rpi.o: arch/arm64/boot.S
	$(AS) $(ARM64_ASM_FLAGS) -g -c -o $@ $<

OBJ = $(OBJ_ALL) $(EMBED_OBJ)
PHASE1_OBJ = $(OBJ_ALL)

ifdef STAGE1_TARGET
$(STAGE1_TARGET): $(PHASE1_OBJ) $(RUST_LINK) $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ --start-group $(PHASE1_OBJ) $(RUST_LINK) $(OPENSSL_LDLIBS) --end-group
	@echo "Stage 1: $@"

kernel/embed_kernel.S: $(STAGE1_TARGET)
	python3 scripts/gen_embed.py $< $@

kernel/embed_kernel.o: kernel/embed_kernel.S
	$(AS) $(X86_TARGET) -g -c -o $@ $<

kernel/embed_limine.o: bootloader/limine-bios.sys
	$(LD_BINARY) -r -b binary -o $@ $<

kernel/embed_limine_conf.o: bootloader/limine.conf
	$(LD_BINARY) -r -b binary -o $@ $<

kernel/embed_splash.o: bootloader/splash.png
	$(LD_BINARY) -r -b binary -o $@ $<
endif

$(TARGET): $(PHASE1_OBJ) $(EMBED_OBJ) $(RUST_LINK) $(QT6_OBJS) $(QT6_PANELS_STAMP) $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ --start-group $(PHASE1_OBJ) $(EMBED_OBJ) --whole-archive $(QT6_OBJS) --no-whole-archive $(RUST_LINK) $(QT6_LIBS) $(OPENSSL_LDLIBS) --end-group
	@echo "Built: $@"

# Flat binary for QEMU -kernel (multiboot2-compatible)
FLAT_BIN = $(TARGET:.bin=.flat.bin)
$(FLAT_BIN): $(TARGET)
	$(OBJCOPY) -O binary $< $@
	@echo "Flat binary: $@"

kernel/initramfs_files.c: $(USER_ELF) $(wildcard ../Zircon/build/zircon_init ../Zircon/build/zircond)
	python3 scripts/gen_initramfs.py $^ > $@

# ─── ISO creation ───
# Override these if your grub-mkrescue and grub directory are elsewhere
GRUB_DIR ?= /usr/lib/grub/i386-pc
GRUB_MKRESCUE ?= grub-mkrescue

# GRUB-based ISO (works — multiboot2)
codeos-1-kernel-grub.iso: $(TARGET)
	rm -rf /tmp/grub-iso
	mkdir -p /tmp/grub-iso/boot/grub
	cp $(TARGET) /tmp/grub-iso/boot/
	printf 'set default=0\nset timeout=3\n\nmenuentry "CodeOS 1" {\n  multiboot2 /boot/codeos-1-kernel.bin\n}\n' \
		> /tmp/grub-iso/boot/grub/grub.cfg
	$(GRUB_MKRESCUE) -d $(GRUB_DIR) -o $@ /tmp/grub-iso
	@echo "GRUB ISO: $@"

# Pre-baked disk image for self-contained ISO and live boot (includes userspace apps, config, scripts)
LIVE_DISK_IMG = disk.img
# Size is deliberately NOT called DISK_SIZE_M: the legacy block further down also
# wants that name, and `?=` only assigns when unset, so the first definition wins
# and the legacy image silently inherited this one. Separate names, separate sizes.
LIVE_DISK_SIZE_M ?= 128

$(LIVE_DISK_IMG): $(USER_ELF) $(wildcard userspace/ld-codeos) $(wildcard disk/scripts/*.script) $(wildcard disk/etc/*) $(shell find disk/configs -type f 2>/dev/null) $(shell find disk/usr -type f 2>/dev/null) $(CDP_BRIDGE_BIN)
	@echo "Creating pre-baked disk image ($(LIVE_DISK_SIZE_M) MB)..."
	rm -f $(LIVE_DISK_IMG) fs.img
	FS_TREE=$$(mktemp -d); \
	mkdir -p $$FS_TREE/bin $$FS_TREE/lib $$FS_TREE/etc $$FS_TREE/configs/os $$FS_TREE/root/root/home $$FS_TREE/scripts $$FS_TREE/usr/share/applications; \
	$(foreach prog,$(USER_PROGS),cp userspace/$(prog) $$FS_TREE/bin/$(prog) 2>/dev/null; ) \
	cp userspace/ld-codeos $$FS_TREE/lib/ld-codeos.so 2>/dev/null || true; \
	cp disk/scripts/*.script $$FS_TREE/scripts/ 2>/dev/null || true; \
	cp disk/etc/* $$FS_TREE/etc/ 2>/dev/null || true; \
	cp -r disk/configs/. $$FS_TREE/configs/ 2>/dev/null || true; \
	cp -r disk/usr/. $$FS_TREE/usr/ 2>/dev/null || true; \
	chmod -R 755 $$FS_TREE/bin $$FS_TREE/lib $$FS_TREE/scripts $$FS_TREE/etc $$FS_TREE/root; \
	mke2fs -d $$FS_TREE -F -q fs.img $(LIVE_DISK_SIZE_M)M; \
	dd if=/dev/zero of=$(LIVE_DISK_IMG) bs=1M count=$(LIVE_DISK_SIZE_M) 2>/dev/null; \
	parted -s $(LIVE_DISK_IMG) mklabel msdos 2>/dev/null; \
	parted -s $(LIVE_DISK_IMG) mkpart primary ext2 2048s 100% 2>/dev/null; \
	dd if=fs.img of=$(LIVE_DISK_IMG) bs=512 seek=2048 conv=notrunc 2>/dev/null; \
	rm -f fs.img; \
	rm -rf $$FS_TREE
	@echo "Pre-baked disk image ready: $(LIVE_DISK_IMG)"

# Limine-based ISO
ISODIR ?= /tmp/codeos-iso
LIMINE_DIR ?= .

codeos-1.0.iso: $(TARGET) $(LIVE_DISK_IMG)
	rm -rf $(ISODIR)
	cp -r bootloader/iso_root $(ISODIR)
	cp $(TARGET) $(ISODIR)/boot/
	cp bootloader/limine.conf $(ISODIR)/boot/
	cp bootloader/splash.png $(ISODIR)/boot/
	cp bootloader/limine-bios-cd.bin $(ISODIR)/
	cp bootloader/limine-uefi-cd.bin $(ISODIR)/
	cp $(LIVE_DISK_IMG) $(ISODIR)/disk.img
	xorriso -as mkisofs -b limine-bios-cd.bin \
		-no-emul-boot -boot-load-size 4 -boot-info-table \
		--efi-boot limine-uefi-cd.bin \
		-efi-boot-part --efi-boot-image --protective-msdos-label \
		$(ISODIR) -o $@
	./bootloader/limine-deploy bios-install $@
	@echo "Limine ISO: $@ (with pre-baked disk.img)"

iso: codeos-1.0.iso

# ─── QEMU run targets ───
# `pc` (i440fx) rather than q35: the kernel's ATA driver sees the IDE disk here,
# while q35 hides it behind AHCI and the OS reports "no block device found",
# leaving it without a writable layer.  Override QEMU_BASE= to change it.
QEMU_BASE ?= -machine pc -m 16G -smp 4 -serial stdio
# The window the desktop is shown in.  SDL rather than QEMU's default (GTK)
# because SDL is the one that is present everywhere and it does not need a
# display server -- it draws into its own window.  Override it to run
# headless: `make run QEMU_DISPLAY=-display none`.
QEMU_DISPLAY ?= -display sdl
QEMU_USB ?= -device usb-ehci,id=ehci -device usb-tablet -device usb-kbd

run: $(TARGET) disk.img-legacy
	$(QEMU) $(QEMU_BASE) $(QEMU_DISPLAY) -kernel $(TARGET) $(QEMU_NET) $(QEMU_USB) $(QEMU_FULL_DISK) $(KVM)

run-nographic: $(TARGET) disk.img-legacy
	$(QEMU) -machine q35 -m 512M -nographic -kernel $(TARGET) $(QEMU_NET) $(QEMU_USB) $(KVM)

run-disk: $(TARGET) disk.img-legacy
	$(QEMU) $(QEMU_BASE) $(QEMU_DISPLAY) -kernel $(TARGET) $(QEMU_NET) $(QEMU_USB) $(QEMU_FULL_DISK) $(KVM)

run-wifi: $(TARGET)
	$(QEMU) $(QEMU_BASE) $(QEMU_DISPLAY) -kernel $(TARGET) $(QEMU_WIFI) $(QEMU_USB) $(QEMU_DISK) $(KVM)

run-qemu: $(TARGET)
	$(QEMU) -machine q35 -m 1G -serial stdio $(QEMU_DISPLAY) -kernel $(TARGET) $(KVM)

arm64-run: $(TARGET)
	$(QEMU) -machine virt -cpu max -m 512M -serial stdio -kernel $(TARGET)

arm64-run-nographic: $(TARGET)
	$(QEMU) -machine virt -cpu max -m 512M -nographic -kernel $(TARGET)

# Run with a display: ramfb framebuffer shown in a window (and reachable
# via 'screendump' through the QMP/monitor).
arm64-run-display: $(TARGET)
	$(QEMU) -machine virt -cpu max -m 512M -serial stdio \
		-device ramfb -kernel $(TARGET)

# Full input demo: the framebuffer plus the two virtio-mmio devices that
# arch/arm64/input.c probes for (absolute pointer + keyboard).  The plain
# arm64-run* targets only exercise the PL011 serial-keyboard fallback.
arm64-run-input: $(TARGET)
	$(QEMU) -machine virt -cpu max -m 512M -serial stdio \
		-global virtio-mmio.force-legacy=off \
		-device ramfb \
		-device virtio-tablet-device \
		-device virtio-keyboard-device \
		-kernel $(TARGET)

# Headless display verification: boots with ramfb and exposes a QMP socket so
# the rendered frame can be dumped to /tmp/codeos-arm64.ppm for CI inspection.
arm64-run-display-nogui: $(TARGET)
	$(QEMU) -machine virt -cpu max -m 512M -display none -device ramfb \
		-kernel $(TARGET) -serial file:/tmp/codeos-arm64-serial.log \
		-qmp unix:/tmp/codeos-arm64-qmp.sock,server,nowait

run-iso: codeos-1.0.iso $(LIVE_DISK_IMG)
	$(QEMU) $(QEMU_BASE) $(QEMU_DISPLAY) -boot order=d -cdrom $< $(QEMU_NET) $(QEMU_USB) -drive file=$(LIVE_DISK_IMG),format=raw,if=ide $(KVM)

run-vbox: codeos-1.0.iso
	@echo "Running CodeOS in VirtualBox (provisions the 'CodeOS' VM, NAT net, IDE rootfs)..."
	@$(CURDIR)/../vbox.sh --headless

run-iso-grub: codeos-1-kernel-grub.iso $(LIVE_DISK_IMG)
	$(QEMU) $(QEMU_BASE) $(QEMU_DISPLAY) -cdrom $< $(QEMU_NET) $(QEMU_USB) -drive file=$(LIVE_DISK_IMG),format=raw,if=ide $(KVM)

run-iso-nographic: codeos-1.0.iso $(LIVE_DISK_IMG)
	$(QEMU) -machine pc -m 512M -nographic -cdrom $< $(QEMU_NET) -drive file=$(LIVE_DISK_IMG),format=raw,if=ide $(KVM)

# ─── QEMU with ALL devices (AHCI, full hardware) ───
# (QEMU_FULL_DISK is defined with the other QEMU defaults, above.)

run-full: $(TARGET) disk.img-legacy
	$(QEMU) -machine q35 -m 512M -serial stdio $(QEMU_DISPLAY) \
		-kernel $(TARGET) \
		$(QEMU_NET) \
		$(QEMU_FULL_DISK) \
		$(QEMU_USB) \
		$(KVM)

run-iso-full: codeos-1.0.iso $(LIVE_DISK_IMG)
	$(QEMU) -machine q35 -m 512M -serial stdio $(QEMU_DISPLAY) \
		-cdrom codeos-1.0.iso \
		$(QEMU_NET) \
		-drive file=$(LIVE_DISK_IMG),format=raw,if=ide \
		$(QEMU_USB) \
		$(KVM)

# ─── QEMU with virtio-gpu (no VGA) ───
run-gpu: $(TARGET) disk.img-legacy
	$(QEMU) -machine q35 -m 4G -smp 4 -serial stdio \
		-device virtio-gpu-pci -vga none \
		-kernel $(TARGET) \
		$(QEMU_NET) $(QEMU_USB) $(QEMU_FULL_DISK) $(KVM)

# ─── Disk image creation (legacy manual targets, use LIVE_DISK_IMG for pre-baked) ───
# These write $(LEGACY_DISK_IMG), NOT $(LIVE_DISK_IMG). They used to write
# $(DISK_IMG) = disk.img, which is the pre-baked image's name -- so building any
# legacy target (disk-img-format, disk-img-populate, disk-img-all) or any
# run/run-disk/run-full/run-gpu/run-sb target, all of which depend on
# disk.img-legacy, overwrote the populated pre-baked image with an empty one.
LEGACY_DISK_IMG = disk.img-legacy
LEGACY_DISK_SIZE_M ?= 64

# Legacy empty disk.img-legacy (empty, for manual population)
disk.img-legacy:
	@echo "Creating empty disk image ($(LEGACY_DISK_SIZE_M) MB)..."
	dd if=/dev/zero of=$(LEGACY_DISK_IMG) bs=1M count=$(LEGACY_DISK_SIZE_M) 2>/dev/null
	parted -s $(LEGACY_DISK_IMG) mklabel msdos 2>/dev/null
	parted -s $(LEGACY_DISK_IMG) mkpart primary ext2 2048s 100% 2>/dev/null
	mkfs.ext2 -F -q -E offset=$$((2048 * 512)) $(LEGACY_DISK_IMG) 2>/dev/null
	@echo "Disk image ready ($(LEGACY_DISK_SIZE_M) MB, ext2 on partition 1)"

disk-img-format: disk.img-legacy
	@echo "Reformatting ext2 partition..."
	mkfs.ext2 -F -q -E offset=$$((2048 * 512)) $(LEGACY_DISK_IMG) 2>/dev/null
	@echo "Done."

disk-img-populate: disk.img-legacy
	@echo "Populating disk image with content..."
	-sudo losetup -P -f $(LEGACY_DISK_IMG) 2>/dev/null
	$(eval LOOP := $(shell sudo losetup -j $(CURDIR)/$(LEGACY_DISK_IMG) | cut -d: -f1))
	sudo mount $${LOOP}p1 /mnt 2>/dev/null
	sudo bash -c 'mkdir -p /mnt/scripts /mnt/etc /mnt/bin /mnt/home /mnt/lib'
	echo "hello" > /mnt/bin/test_hello
	sudo cp $(CURDIR)/userspace/ld-codeos /mnt/lib/ld-codeos.so
	echo 'print "Hello from CodeOS disk!"' | sudo tee /mnt/scripts/test1.script >/dev/null
	echo 'let x = 42; print "The answer is " + x' | sudo tee /mnt/scripts/test2.script >/dev/null
	printf '#!/bin/script\nprint "CodeOS Scripting Engine Test"\nlet counter = 0\nwhile counter < 5 { print "Count: " + counter; let counter = counter + 1 }' | sudo tee /mnt/scripts/complex.script >/dev/null
	echo '# CodeOS configuration\nhostname=codeos\nuser=codeos' | sudo tee /mnt/etc/codeos.conf >/dev/null
	sudo chmod -R 755 /mnt/scripts /mnt/bin/test_hello /mnt/lib/ld-codeos.so
	sudo umount /mnt
	sudo losetup -d $${LOOP} 2>/dev/null
	@echo "Disk image populated."

disk-img-all: disk.img-legacy disk-img-format disk-img-populate

# ─── Installer: persistent disk install (not live-ISO). See scripts/install-codesos.sh ───
INSTALL_IMG ?= $(CURDIR)/../codeos-installed.img

# Size of the installed image.  It must hold the FAT32 boot partition plus the
# optional ext2 data partition, so it is larger than the old boot-only 128 MiB;
# with CODEOS_DATA=1 and the default 128 MiB boot partition that leaves ~384 MiB
# of writable space.  Override with `make install-image INSTALL_SIZE_MB=...`.
INSTALL_SIZE_MB ?= 512

# Build a bootable, installed HDD image you can boot directly (no -kernel/-cdrom).
install-image: $(TARGET)
	@bash $(CURDIR)/../scripts/install-codesos.sh make-image $(INSTALL_SIZE_MB) $(INSTALL_IMG)

# Install onto a real block device.  Set INSTALL_DEV=/dev/sdX and run.
install: $(TARGET)
	@bash $(CURDIR)/../scripts/install-codesos.sh install $(INSTALL_DEV)

# Boot the installed image directly in QEMU (proves the install is bootable).
run-installed: install-image
	$(QEMU) $(QEMU_BASE) $(QEMU_NET) $(QEMU_USB) \
	-drive file=$(INSTALL_IMG),format=raw,if=ide \
	-boot c $(KVM)

virt-install: codeos-1.0.iso
	virt-install --connect qemu:///system \
		--name codeos-1 \
		--memory 256 \
		--vcpus 1 \
		--disk none \
		--cdrom $(CURDIR)/codeos-1.0.iso \
		--osinfo detect=on,require=off \
		--boot menu=on \
		--graphics vnc,listen=127.0.0.1 \
		--noautoconsole \
		--import

virt-manager:
	virt-manager &

PKG_NAME = codeos-1-learning-kernel
PKG_VER = 0.3
PKG_FILE = $(PKG_NAME)-$(PKG_VER).ftech

package: $(TARGET)
	rm -rf /tmp/$(PKG_NAME)
	mkdir -p /tmp/$(PKG_NAME)/pkg/usr/src/$(PKG_NAME)
	cp $(TARGET) /tmp/$(PKG_NAME)/pkg/usr/src/$(PKG_NAME)/
	cp ftech.json Makefile link.ld README /tmp/$(PKG_NAME)/pkg/usr/src/$(PKG_NAME)/ 2>/dev/null || true
	cp -r kernel drivers arch /tmp/$(PKG_NAME)/pkg/usr/src/$(PKG_NAME)/ 2>/dev/null || true
	cp -r fs /tmp/$(PKG_NAME)/pkg/usr/src/$(PKG_NAME)/ 2>/dev/null || true
	cp ftech.json /tmp/$(PKG_NAME)
	cd /tmp/$(PKG_NAME) && tar -czf $(CURDIR)/$(PKG_FILE) ftech.json pkg
	rm -rf /tmp/$(PKG_NAME)
	@echo "Package: $(PKG_FILE)"

# ─── Secure Boot ───
SB_DIR = bootloader/secureboot
SB_KEY = $(SB_DIR)/db.key
SB_CERT = $(SB_DIR)/db.crt
SB_UEFI_SIGNED = bootloader/limine-uefi-cd-signed.bin

$(SB_KEY) $(SB_CERT):
	mkdir -p $(SB_DIR)
	openssl req -new -x509 -newkey rsa:2048 \
		-subj "/CN=CodeOS Secure Boot Key/" \
		-keyout $(SB_DIR)/db.key -out $(SB_DIR)/db.crt \
		-days 3650 -nodes -sha256
	openssl req -new -x509 -newkey rsa:2048 \
		-subj "/CN=CodeOS KEK/" \
		-keyout $(SB_DIR)/KEK.key -out $(SB_DIR)/KEK.crt \
		-days 3650 -nodes -sha256
	openssl req -new -x509 -newkey rsa:2048 \
		-subj "/CN=CodeOS Platform Key/" \
		-keyout $(SB_DIR)/PK.key -out $(SB_DIR)/PK.crt \
		-days 3650 -nodes -sha256
	@echo "Secure Boot certificates created in $(SB_DIR)"

gen-certs: $(SB_KEY)

sign-efi: $(SB_UEFI_SIGNED)

$(SB_UEFI_SIGNED): bootloader/limine-uefi-cd.bin $(SB_KEY)
	@echo "Signing Limine UEFI bootloader..."
	mdel -i $< ::/EFI/BOOT/BOOTX64.EFI 2>/dev/null || true
	mcopy -i $< ::/EFI/BOOT/BOOTX64.EFI /tmp/BOOTX64_unsigned.EFI
	sbsign --key $(SB_KEY) --cert $(SB_CERT) /tmp/BOOTX64_unsigned.EFI
	cp $< $@
	mdel -i $@ ::/EFI/BOOT/BOOTX64.EFI 2>/dev/null || true
	mcopy -i $@ /tmp/BOOTX64_unsigned.EFI.signed ::/EFI/BOOT/BOOTX64.EFI
	@echo "Signed UEFI CD image: $@"

# Create a signed ISO (only the UEFI boot path is signed; BIOS path unchanged)
codeos-1-kernel-signed.iso: $(TARGET) $(SB_UEFI_SIGNED)
	rm -rf $(ISODIR)
	cp -r bootloader/iso_root $(ISODIR)
	cp $(TARGET) $(ISODIR)/boot/
	cp bootloader/limine.conf $(ISODIR)/boot/
	cp bootloader/splash.png $(ISODIR)/boot/
	cp bootloader/limine-bios-cd.bin $(ISODIR)/
	cp $(SB_UEFI_SIGNED) $(ISODIR)/limine-uefi-cd.bin
	xorriso -as mkisofs -b limine-bios-cd.bin \
		-no-emul-boot -boot-load-size 4 -boot-info-table \
		--efi-boot limine-uefi-cd.bin \
		-efi-boot-part --efi-boot-image --protective-msdos-label \
		$(ISODIR) -o $@
	./bootloader/limine-deploy bios-install $@
	@echo "Signed ISO: $@"

signed-iso: codeos-1-kernel-signed.iso

# Create OVMF vars with our Secure Boot keys enrolled
# Uses OVMF+SecureBoot firmware and boots QEMU briefly to enroll keys
OVMF_SB_VARS = /tmp/sb-vars.fd

sb-vars: $(OVMF_SB_VARS)

$(OVMF_SB_VARS): $(SB_KEY)
	cp /usr/share/edk2-ovmf/x64/OVMF_VARS.4m.fd $@
	@echo "Created OVMF vars: $@"
	@echo "Boot with 'run-sb' to enroll keys via UEFI shell, or use:"
	@echo "  printf 'setvar -db -bs -nv -rt %08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x -f $(SB_CERT)\n' 0xd719b2cb 0x3d3a 0x4596 0xa3 0xbc 0xda 0xd0 0x0e 0x67 0x65 0x6f"

# Run with OVMF secure boot firmware (uses signed ISO if available)
OVMF_CODE = /usr/share/edk2-ovmf/x64/OVMF_CODE.secboot.4m.fd
OVMF_VARS = /usr/share/edk2-ovmf/x64/OVMF_VARS.4m.fd

run-sb: codeos-1-kernel-signed.iso disk.img-legacy
	cp $(OVMF_VARS) /tmp/sb-vars.fd
	$(QEMU) -machine q35 -m 512M -serial stdio \
		-bios $(OVMF_CODE) \
		-drive file=/tmp/sb-vars.fd,if=pflash,format=raw,unit=1 \
		-cdrom codeos-1-kernel-signed.iso \
		$(QEMU_NET) $(QEMU_USB) $(QEMU_FULL_DISK) $(KVM)

run-sb-setup: codeos-1-kernel-signed.iso disk.img-legacy
	cp /usr/share/edk2-ovmf/x64/OVMF_VARS.4m.fd /tmp/sb-vars.fd
	$(QEMU) -machine q35 -m 512M -serial stdio \
		-bios $(OVMF_CODE) \
		-drive file=/tmp/sb-vars.fd,if=pflash,format=raw,unit=1 \
		-cdrom codeos-1-kernel-signed.iso \
		-fw_cfg name=opt/ovmf/PkPubKeyFile,file=$(SB_DIR)/PK.crt \
		-fw_cfg name=opt/ovmf/KEKPubKeyFile,file=$(SB_DIR)/KEK.crt \
		-fw_cfg name=opt/ovmf/EnrollDbPubKeyFile,file=$(SB_DIR)/db.crt \
		$(QEMU_NET) $(QEMU_USB) $(QEMU_FULL_DISK) $(KVM)

clean:
	rm -f $(OBJ) $(DEPFILES) $(RUST_FALLBACK_OBJ) $(RUST_FALLBACK_DEP) codeos-1-kernel.bin codeos-1-kernel-arm64.bin codeos-1-kernel-arm64-zircon.bin codeos-1-kernel-rpi.bin codeos-1-kernel-rpi.flat.bin arch/arm64/boot-rpi.o $(STAGE1_TARGET) kernel/embed_kernel.S *.ftech
	rm -f codeos-1-kernel-signed.iso bootloader/limine-uefi-cd-signed.bin
	rm -f $(ACE_ELF_COPY)
	rm -rf $(ACE_BUILD_DIR)
# Both no-std triples are first-class now, so clean removes both even when
# the current ARCH only builds one of them.
	rm -rf $(foreach t,$(RUST_ALL_TARGETS),$(RUST_DIR)/target/$(t) $(RUST_PR_DIR)/target/$(t))
ifneq ($(ARCH),arm64)
	rm -f $(HYPERDE_DIR)/*.o $(HYPERDE_DIR)/*.d 2>/dev/null || true
	$(MAKE) -C userspace clean
endif

# UEFI boot via OVMF
OVMF_CODE_UEFI ?= /usr/share/edk2/x64/OVMF_CODE.4m.fd
OVMF_VARS_UEFI ?= /tmp/ovmf-vars-codeos.fd

run-uefi: $(TARGET)
	@test -f $(OVMF_CODE_UEFI) || (echo "OVMF not found at $(OVMF_CODE_UEFI)"; exit 1)
	@if [ ! -f $(OVMF_VARS_UEFI) ]; then cp /usr/share/edk2/x64/OVMF_VARS.4m.fd $(OVMF_VARS_UEFI) 2>/dev/null || cp /usr/share/OVMF/x64/OVMF_VARS.4m.fd $(OVMF_VARS_UEFI) 2>/dev/null; fi
	$(QEMU) $(QEMU_BASE) $(QEMU_DISPLAY) -bios $(OVMF_CODE_UEFI) -drive if=pflash,format=raw,unit=1,file=$(OVMF_VARS_UEFI),readonly=off -kernel $(TARGET) $(QEMU_NET) $(QEMU_USB) $(QEMU_FULL_DISK) $(KVM)

run-iso-uefi: codeos-1.0.iso $(LIVE_DISK_IMG)
	@test -f $(OVMF_CODE_UEFI) || (echo "OVMF not found at $(OVMF_CODE_UEFI)"; exit 1)
	@if [ ! -f $(OVMF_VARS_UEFI) ]; then cp /usr/share/edk2/x64/OVMF_VARS.4m.fd $(OVMF_VARS_UEFI) 2>/dev/null || cp /usr/share/OVMF/x64/OVMF_VARS.4m.fd $(OVMF_VARS_UEFI) 2>/dev/null; fi
	$(QEMU) -machine q35 -m 16G -smp 4 -serial stdio $(QEMU_DISPLAY) -bios $(OVMF_CODE_UEFI) -drive if=pflash,format=raw,unit=1,file=$(OVMF_VARS_UEFI),readonly=off -boot order=d -cdrom codeos-1.0.iso $(QEMU_NET) $(QEMU_USB) -drive file=$(LIVE_DISK_IMG),format=raw,if=ide $(KVM)

# Make UEFI the default if OVMF is available
ifeq ($(shell test -f /usr/share/edk2/x64/OVMF_CODE.4m.fd && echo yes),yes)
run-uefi-default: run-iso-uefi
else
run-uefi-default: run-iso
endif
