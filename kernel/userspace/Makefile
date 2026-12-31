ARCH ?= x86_64

# clang compiles; the link prefers a cross-capable linker so no GNU *cross*
# toolchain is required.  The helper also finds lld inside rustup, which is
# the common case on aarch64 hosts where the bare host `ld` cannot emit
# x86_64 ELF at all.
# `--target=...-none` selects freestanding code generation so clang does not
# assume a host Linux runtime (PIE, dynamic linker, start files) -- the
# userspace has its own `_start` in crt0.S and its own link.ld.
# `:=` (not `?=`) because GNU make predefines LD = ld; a bare `ld.lld`
# invocation dies with "No such file or directory" on a host without lld.
# A command-line `make LD=...` still overrides.
ifeq ($(ARCH),arm64)
CC = clang --target=aarch64-none-elf
LD := $(shell command -v ld.lld >/dev/null 2>&1 && echo "ld.lld -m aarch64elf" || echo "ld -m aarch64elf")
AS = clang --target=aarch64-none-elf
else
CC = clang --target=x86_64-unknown-none
LD := $(shell ../../scripts/find_x86_64_ld.sh)
ifeq ($(strip $(LD)),)
$(error No linker can emit x86_64 ELF; install ld.lld or x86_64-elf-binutils)
endif
AS = clang --target=x86_64-unknown-none
endif

PKG_SRC = ../../pkgs/core

# zircapp is an OPTIONAL package: its implementation lives in the Zircon
# submodule, which a plain `git clone` does not check out.  Keep it out of the
# default program list when the submodule is empty, so `make -C kernel all`
# still builds a working image without --recurse-submodules, the same way the
# optional bas checkout is handled below.
ZC_ROOT     = ../../Zircon
ZC_BASE     = $(ZC_ROOT)/pkgs/core/base
ZC_MAIN_SRC = $(ZC_BASE)/zircapp/src/zircapp.c
ZC_PRESENT  = $(wildcard $(ZC_MAIN_SRC))

# Packages live under two roots: pkgs/core is canonical, pkgs/extra holds
# the optional/Android/Wine tier plus the Qt apps.  PROGRAMS below lists
# bare names, so each one has to be resolved against both roots in order
# -- otherwise moving a package into pkgs/extra silently removes it from
# the build ("No rule to make target '../../pkgs/core/<name>/src/<name>.c'")
# even though the source is present in the tree.
PKG_ROOTS = $(PKG_SRC) ../../pkgs/extra

# Path to package $(1)'s main source, first existing root wins.  The
# wildcard has to run per root inside a foreach: writing it as
# $(wildcard $(PKG_ROOTS)/$(1)/...) expands PKG_ROOTS to a space-separated
# list first, so the "/$(1)/src/$(1).c" suffix would attach only to the
# last root and the bare directory "pkgs/core" would win -- which make
# accepts, so the build would compile a directory instead of failing.
#
# The trailing fallback keeps the canonical pkgs/core path in the error
# message when the package is in neither root, which is a far more useful
# diagnostic than a bare "No rule to make target".
pkg_main = $(firstword $(foreach r,$(PKG_ROOTS),$(wildcard $(r)/$(1)/src/$(1).c)) $(PKG_SRC)/$(1)/src/$(1).c)

USER_CFLAGS = -ffreestanding -mno-red-zone -mno-mmx -mno-sse -mno-sse2 \
              -nostdlib -fno-stack-protector -fno-PIC \
              -Wall -Wextra -Werror -O2 -g \
              -I./include -I../../include -I$(PKG_SRC)/panels/src

USER_LDFLAGS = -nostdlib -z max-page-size=0x1000 -z noexecstack

PROGRAMS = init shell csh $(if $(ZC_PRESENT),zircapp) zircon-notify zircon-clock zircon-info \
           apk-parser android-container android-apps code-music audio-demo \
           linux-runner ld-codeos terminal syscall_test openweb \
           wineserver wine-runner linux-probe run-as dnslookup \
           crosvm-launcher ncvm chromium-launcher \
           offline-ide \
           android-launcher android-clock android-calculator \
           android-settings android-dialer android-music android-browser \
           android-camera android-calendar android-keyboard \
           xoratest

all: $(PROGRAMS)

crt0.o: crt0.S
	$(AS) -c -g -o $@ $<

lib/string.o: lib/string.c include/string.h
	$(CC) $(USER_CFLAGS) -c -o $@ $<

lib/stdio.o: lib/stdio.c include/unistd.h include/string.h include/stdlib.h
	$(CC) $(USER_CFLAGS) -c -o $@ $<

lib/stdlib.o: lib/stdlib.c include/unistd.h
	$(CC) $(USER_CFLAGS) -c -o $@ $<

lib/android.o: lib/android.c include/android.h include/unistd.h include/string.h
	$(CC) $(USER_CFLAGS) -c -o $@ $<

lib/android_ui.o: lib/android_ui.c include/android_ui.h include/wm_protocol.h include/unistd.h include/string.h include/stdio.h
	$(CC) $(USER_CFLAGS) -c -o $@ $<

lib/errno.o: lib/errno.c include/unistd.h include/errno.h include/string.h
	$(CC) $(USER_CFLAGS) -c -o $@ $<

lib/audio.o: lib/audio.c include/audio.h include/unistd.h
	$(CC) $(USER_CFLAGS) -c -o $@ $<

LIB_OBJ = lib/string.o lib/stdio.o lib/stdlib.o lib/errno.o lib/audio.o
LIB_ANDROID = lib/android.o lib/android_ui.o

# ── ArkUI/ACE: /arkui is a real in-tree runtime ─────────────────────────
# The declarative tree, layout, render and input sources live at the repo root
# under arkui/.  They are plain freestanding C, so they join this Makefile like
# any other CodeOS userspace program: same crt0, same libc objects, same linker
# script, no C++ runtime and no TLS.  kernel/Makefile embeds the result as
# /bin/ace-layout, which is run at boot, from `ace`, and from the desktop's
# ACE UI app slot.  The host-side tests in arkui/Makefile compile the same
# sources against a hosted libc.
ARKUI_ROOT = ../../arkui
ARKUI_CFLAGS = $(USER_CFLAGS) -I$(ARKUI_ROOT)/include \
               -I$(ARKUI_ROOT)/codeos -Iinclude
ARKUI_SRCS = $(ARKUI_ROOT)/include/arkui.h \
             $(ARKUI_ROOT)/codeos/arkui_wm.h \
             $(ARKUI_ROOT)/codeos/ace_layout.c \
             $(ARKUI_ROOT)/codeos/arkui_wm.c \
             $(ARKUI_ROOT)/src/arkui_tree.c \
             $(ARKUI_ROOT)/src/arkui_layout.c \
             $(ARKUI_ROOT)/src/arkui_render.c \
             $(ARKUI_ROOT)/src/arkui_event.c
ARKUI_OBJS = ace_layout.o arkui_wm.o arkui_tree.o arkui_layout.o \
             arkui_render.o arkui_event.o

ace-layout: $(ARKUI_SRCS) crt0.o $(LIB_OBJ)
	$(CC) $(ARKUI_CFLAGS) -c -o ace_layout.o $(ARKUI_ROOT)/codeos/ace_layout.c
	$(CC) $(ARKUI_CFLAGS) -c -o arkui_wm.o $(ARKUI_ROOT)/codeos/arkui_wm.c
	$(CC) $(ARKUI_CFLAGS) -c -o arkui_tree.o $(ARKUI_ROOT)/src/arkui_tree.c
	$(CC) $(ARKUI_CFLAGS) -c -o arkui_layout.o $(ARKUI_ROOT)/src/arkui_layout.c
	$(CC) $(ARKUI_CFLAGS) -c -o arkui_render.o $(ARKUI_ROOT)/src/arkui_render.c
	$(CC) $(ARKUI_CFLAGS) -c -o arkui_event.o $(ARKUI_ROOT)/src/arkui_event.c
	$(LD) $(USER_LDFLAGS) -T link.ld -o $@ $(ARKUI_OBJS) crt0.o $(LIB_OBJ)

# ── bas programs ────────────────────────────────────────────────────────
# .ba sources under pkgs/core/bas/src/ are cross-compiled into real CodeOS
# userland ELFs by the bas compiler, using the SDK in pkgs/core/bas/sdk.  bas
# lives in its own repository (CodeOS-Comunity/bas) and is an OPTIONAL sibling
# checkout, exactly like the OpenWeb tree, so this section does nothing at all
# when BAS_DIR is absent -- `make -C kernel all` must never depend on it.
#
# The binaries land here as bas-<stem> rather than as <stem>, so a bas program
# cannot shadow a hand-written userspace program, and the generated list is
# written to a makefile fragment that ../Makefile includes.  That keeps the
# kernel Makefile -- which owns USER_PROGS and the disk.img population -- free
# of any knowledge of bas.  An empty list is written rather than no file, so
# the include always resolves and BAS_PROGS falls through to its default.
BAS_SRC_DIR = $(PKG_SRC)/bas/src
BAS_SDK_DIR = $(PKG_SRC)/bas/sdk
# The sibling checkout, same default the top-level Makefile uses.  Repeated here
# so `make -C kernel/userspace bas_progs` works on its own; kernel/Makefile
# passes it explicitly so an override on the outer invocation still wins.
BAS_DIR ?= $(firstword $(wildcard ../../../bas /usr/local/share/bas))
BAS_CC     = $(BAS_DIR)/compiler/target/debug/bas
BAS_NAMES  = $(notdir $(basename $(wildcard $(BAS_SRC_DIR)/*.ba)))
BAS_PROGS  = $(addprefix bas-,$(BAS_NAMES))

.PHONY: bas_progs
all: bas_progs

# Each `bas build` compiles the SDK and the platform libc from source, so the
# whole set is built in one recipe rather than one rule per program.
bas_progs:
	@if [ -z "$(strip $(BAS_DIR))" ] || [ ! -f "$(BAS_CC)" ]; then \
	    printf 'bas: no compiler at %s; bas programs omitted\n' '$(BAS_CC)'; \
	else \
	    set -e; for b in $(BAS_NAMES); do \
	        echo "  BAS  $$b.ba -> bas-$$b"; \
	        $(BAS_CC) build $(BAS_SRC_DIR)/$$b.ba \
	            --target codeos \
	            --target-dir $(BAS_SDK_DIR)/targets \
	            --sysroot $(CURDIR)/../.. \
	            -o $(CURDIR)/bas-$$b; \
	    done; \
	fi

# Programs that only need core libs
CORE_PROGS = init shell zircon-notify zircon-clock zircon-info \
             code-music audio-demo linux-runner syscall_test crosvm-launcher ncvm android-apps \
             wineserver wine-runner run-as dnslookup leveltest netbeam chromium-launcher \
             offline-ide xoratest
# Programs that also need android lib
ANDROID_PROGS = apk-parser android-container android-launcher \
                android-clock android-calculator android-settings \
                android-dialer android-music android-browser \
                android-camera android-calendar android-keyboard

define core-prog-rule
$(1): $$(call pkg_main,$(1)) crt0.o $$(LIB_OBJ)
	$$(CC) $$(USER_CFLAGS) -c -o $(1).o $$(call pkg_main,$(1))
	$$(LD) $$(USER_LDFLAGS) -T link.ld -o $$@ $(1).o crt0.o $$(LIB_OBJ)
endef
$(foreach p,$(CORE_PROGS),$(eval $(call core-prog-rule,$(p))))

# The standalone shell was renamed from csl to csh; keep its historical source
# directory so package metadata and scripts remain readable.
csh: ../../pkgs/core/csl/src/csl.c crt0.o $(LIB_OBJ)
	$(CC) $(USER_CFLAGS) -c -o csh.o $<
	$(LD) $(USER_LDFLAGS) -T link.ld -o $@ csh.o crt0.o $(LIB_OBJ)

# zircapp is not a normal single-source package.  The CodeOS host
# (pkgs/core/zircapp) links the *unmodified* Zircon application framework
# and its apps from ../../Zircon, so it needs both include trees.  Zircon's
# userland lives in a package tree (Zircon/pkgs/): the base packages under
# pkgs/core/base and one directory per app under pkgs/apps, so the include
# paths mirror Zircon's own pkgs/pkgs.mk.  The port directory is listed
# first so its <time.h> and desktop.h shims shadow the CodeOS headers, and
# every app's src/ is on the path because home.c includes its siblings.
# -Werror is dropped because the Zircon sources are not warning-clean under
# this freestanding toolchain.
ZC_PORT = $(ZC_BASE)/zircapp/port
ZC_APPS = $(ZC_ROOT)/pkgs/apps

# One object per app package: pkgs/apps/<name>/src/<name>.c -> zc_<name>.o.
# The list is discovered, not hand-kept: home.c registers *every* sibling by
# name (kall_app, notes_app, ...), so a new Zircon app must be compiled in
# here or the link fails on the missing struct.  ZC_APP_INCLUDES has to be
# built with $(wildcard) per app -- writing it as $(wildcard $(ZC_APPS)/*)/src
# would attach "/src" to only the last match.
ZC_APP_NAMES    = $(notdir $(wildcard $(ZC_APPS)/*))
ZC_APP_OBJS     = $(addprefix zc_,$(addsuffix .o,$(ZC_APP_NAMES)))
ZC_APP_INCLUDES = $(addprefix -I,$(addsuffix /src,$(wildcard $(ZC_APPS)/*)))

# Zircon is a git submodule (top-level .gitmodules).  A plain `git clone`
# without --recurse-submodules leaves it empty, and the zircapp prerequisites
# below then fail with a bare "No rule to make target '../../Zircon/...'".
# Name the actual fix instead of the symptom.
$(ZC_BASE)/zircapp/src/zircapp.c:
	@echo "error: the Zircon submodule is not checked out." >&2
	@echo "       $(ZC_BASE)/zircapp/src/zircapp.c is missing." >&2
	@echo "       run: git submodule update --init Zircon" >&2
	@exit 1

ZC_CFLAGS = -I$(ZC_PORT) -I$(PKG_SRC)/zircapp/src/shim \
            -I$(ZC_BASE)/zircapp/include -I$(ZC_BASE)/abi/include \
            -I$(ZC_BASE)/libc/include -I$(ZC_BASE)/gui/include \
            $(ZC_APP_INCLUDES) \
            $(USER_CFLAGS) -Wno-error
ZC_OBJS = zircapp_host.o zircapp_platform.o zircapp_ow_stub.o \
          zc_zircapp.o zc_gestures.o zc_windows.o $(ZC_APP_OBJS)

zircapp: $(ZC_OBJS) crt0.o $(LIB_OBJ)
	$(LD) $(USER_LDFLAGS) -T link.ld -o $@ $(ZC_OBJS) crt0.o $(LIB_OBJ)

zircapp_host.o: $(PKG_SRC)/zircapp/src/zircapp.c
	$(CC) $(ZC_CFLAGS) -c -o $@ $<
zircapp_platform.o: $(PKG_SRC)/zircapp/src/zircapp_platform.c
	$(CC) $(ZC_CFLAGS) -c -o $@ $<
zircapp_ow_stub.o: $(PKG_SRC)/zircapp/src/zircapp_ow_stub.c
	$(CC) $(ZC_CFLAGS) -c -o $@ $<
zc_zircapp.o: $(ZC_BASE)/zircapp/src/zircapp.c
	$(CC) $(ZC_CFLAGS) -c -o $@ $<
zc_gestures.o: $(ZC_BASE)/zircapp/src/gestures.c
	$(CC) $(ZC_CFLAGS) -c -o $@ $<
zc_windows.o: $(ZC_BASE)/gui/src/windows.c
	$(CC) $(ZC_CFLAGS) -c -o $@ $<

# pkgs/apps/<name>/src/<name>.c -> zc_<name>.o, one rule per app package.  A
# pattern rule cannot express this: GNU make does not support '%' twice in a
# single prerequisite, so the app name is substituted with $(eval) instead.
define zc-app-rule
zc_$(1).o: $(ZC_APPS)/$(1)/src/$(1).c $$(wildcard $$(ZC_PORT)/*.h)
	$$(CC) $$(ZC_CFLAGS) -c -o zc_$(1).o $(ZC_APPS)/$(1)/src/$(1).c
endef
$(foreach a,$(ZC_APP_NAMES),$(eval $(call zc-app-rule,$(a))))

define android-prog-rule
$(1): $$(call pkg_main,$(1)) crt0.o $$(LIB_OBJ) $$(LIB_ANDROID)
	$$(CC) $$(USER_CFLAGS) -c -o $(1).o $$(call pkg_main,$(1))
	$$(LD) $$(USER_LDFLAGS) -T link.ld -o $$@ $(1).o crt0.o $$(LIB_OBJ) $$(LIB_ANDROID)
endef
$(foreach p,$(ANDROID_PROGS),$(eval $(call android-prog-rule,$(p))))

TERM = $(PKG_SRC)/terminal/src
terminal: $(TERM)/terminal.c crt0.o $(LIB_OBJ)
	$(CC) $(USER_CFLAGS) -c -o terminal.o $(TERM)/terminal.c
	$(LD) $(USER_LDFLAGS) -T link.ld -o $@ terminal.o crt0.o $(LIB_OBJ)

OPENWEB_SRC = $(PKG_SRC)/openweb/src
openweb: $(OPENWEB_SRC)/openweb.c $(OPENWEB_SRC)/ow_url.h $(OPENWEB_SRC)/ow_html.c $(OPENWEB_SRC)/ow_html.h $(OPENWEB_SRC)/ow_engine.c $(OPENWEB_SRC)/ow_engine.h crt0.o $(LIB_OBJ)
	$(CC) $(USER_CFLAGS) -c -o openweb.o $(OPENWEB_SRC)/openweb.c
	$(CC) $(USER_CFLAGS) -c -o ow_html.o $(OPENWEB_SRC)/ow_html.c
	$(CC) $(USER_CFLAGS) -c -o ow_engine.o $(OPENWEB_SRC)/ow_engine.c
	$(CC) $(USER_CFLAGS) -I../../include -c -o jengine.o ../../src/jengine.c
	$(LD) $(USER_LDFLAGS) -T link.ld -o $@ openweb.o ow_html.o ow_engine.o jengine.o crt0.o $(LIB_OBJ)

# ld-codeos: userspace dynamic linker (standalone, no crt0 or libc)
LD_SRC = $(PKG_SRC)/ld-codeos/src
ld-codeos: $(LD_SRC)/ld-codeos.c
	$(CC) $(USER_CFLAGS) -c -o ld-codeos.o $(LD_SRC)/ld-codeos.c
	$(LD) $(USER_LDFLAGS) -T link-ld-codeos.ld -o $@ ld-codeos.o

# linux-probe: freestanding Linux-ABI syscall probe (own _start, no crt0/libc)
PSRC = $(PKG_SRC)/linux-probe/src
linux-probe: $(PSRC)/linux-probe.c
	$(CC) $(USER_CFLAGS) -fno-pic -c -o linux-probe.o $(PSRC)/linux-probe.c
	$(LD) $(USER_LDFLAGS) -T link.ld -o $@ linux-probe.o

clean:
	rm -f *.o lib/*.o $(PROGRAMS) bas_progs.mk
	rm -f $(PKG_SRC)/bas/src/*.ba.c

# Host tests. These build the *real* source against a POSIX shim rather than
# the freestanding CodeOS target, because the only other way to exercise these
# programs is to boot the ISO (~170 s per run), which makes "built but never
# run" the path of least resistance. apk-parser is the worked example: the
# first version of this file read 8 KiB from offset 0 and so could never find
# a ZIP End Of Central Directory record, yet it compiled clean and rejected
# every real APK. See pkgs/extra/apk-parser/tests/run.sh.
check: apk-parser-check

apk-parser-check:
	@sh ../../pkgs/extra/apk-parser/tests/run.sh

.PHONY: all clean check apk-parser-check
