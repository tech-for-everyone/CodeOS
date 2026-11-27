# Qt6 Panels Makefile
# Produces .o files that the kernel Makefile links into the binary

QTDIR = $(abspath ../sysroot/usr)

# Qt installs moc in a different place on every OS: Arch/Fedora use
# /usr/lib/qt6/moc, Debian/RHEL put it in /usr/lib/qt6/bin, Homebrew uses
# $(brew --prefix qt6)/bin, and Termux has it on PATH.  Auto-detect all of
# those; `make MOC=/path/to/moc` still overrides.  A missing moc is reported
# up front rather than as a confusing "No rule to make target" later on.
MOC ?= $(firstword $(wildcard \
    /usr/lib/qt6/bin/moc /usr/lib/qt6/moc /usr/lib/x86_64-linux-gnu/qt6/bin/moc \
    /usr/local/opt/qt6/bin/moc /opt/homebrew/opt/qt6/bin/moc \
    /usr/local/bin/moc /usr/bin/moc) \
    $(shell command -v moc 2>/dev/null) \
    $(shell command -v moc6 2>/dev/null))
ifeq ($(MOC),)
$(error moc (Qt6 meta-object compiler) not found; install qt6-base-tools / qt6-tools and retry, or pass MOC=/path/to/moc)
endif
# LLVM toolchain, matching the kernel Makefile.  Override on the command
# line to build the panels with GNU instead (make CXX=g++ CC=gcc AS=as LD=ld).
CXX = clang++
CC = clang
AS = clang
# Prefer ld.lld, fall back to the host GNU ld when the lld package is absent;
# this is only used for `-r -b binary` embedding, which both handle identically.
# `:=` because GNU make predefines LD = ld; a command-line override still wins.
LD := $(shell command -v ld.lld >/dev/null 2>&1 && echo ld.lld || echo ld)

KERNEL_DIR = $(abspath ../../kernel)
DRIVERS_DIR = $(KERNEL_DIR)/drivers
ARCH_DIR = $(KERNEL_DIR)/arch/x86_64
PACKAGE_DIR = $(abspath ../../pkgs/core/panels/src)
PLATFORM_DIR = $(abspath ../platform)
THIS_DIR = $(abspath .)

# Host C++ standard library headers (the freestanding kernel toolchain lacks
# libstdc++).  clang++ parses them but the header tree belongs to the host
# GCC, so the version and machine are asked of g++, not of $(CXX).
HOST_GCC_VERSION := $(shell g++ -dumpfullversion -dumpversion 2>/dev/null | cut -d. -f1)
HOST_GCC_MACHINE := $(shell g++ -dumpmachine 2>/dev/null)
HOST_CXX_INCLUDES = \
    -isystem /usr/include/c++/$(HOST_GCC_VERSION) \
    -isystem /usr/include/c++/$(HOST_GCC_VERSION)/$(HOST_GCC_MACHINE) \
    -isystem $(QTDIR)/include/stubs

# clang's own builtin headers (stdint.h, stddef.h, immintrin.h, ...) must be
# found BEFORE the Qt sysroot's GCC copies.  They are passed as -I rather than
# -isystem because clang searches every -I before any -isystem, and the
# sysroot's immintrin.h uses __builtin_ia32_* names clang does not implement.
# -nostdinc also drops the host /usr/include, which the freestanding
# x86_64-elf toolchain never searched and which would otherwise pull glibc
# headers (sys/single_threaded.h) into this freestanding compile.
CLANG_RESOURCE_INCLUDE := $(shell $(CXX) -print-file-name=include 2>/dev/null)
CLANG_BUILTIN_INCLUDES = -nostdinc -I$(CLANG_RESOURCE_INCLUDE)

QT6_INCLUDES = \
    -I$(QTDIR)/include \
    -I$(QTDIR)/include/QtCore \
    -I$(QTDIR)/include/QtGui \
    -I$(QTDIR)/include/QtWidgets \
    -I$(QTDIR)/include/QtCore/6.11.1 \
    -I$(QTDIR)/include/QtGui/6.11.1 \
    -I$(QTDIR)/include/QtWidgets/6.11.1 \
    -I$(QTDIR)/include/QtGui/6.11.1/QtGui \
    -I$(QTDIR)/include/QtCore/6.11.1/QtCore

CODEOS_LIB_INCLUDES = \
    -I$(abspath ../fonts/include) \
    -I$(abspath ../image/include)

KERNEL_INCLUDES = \
    -I$(KERNEL_DIR) \
    -I$(KERNEL_DIR)/kernel \
    -I$(DRIVERS_DIR) \
    -I$(ARCH_DIR) \
    -I$(PACKAGE_DIR) \
    -I$(KERNEL_DIR)/lvgl \
    -I$(abspath ../../include)

BASE_FLAGS = \
    -ffreestanding \
    -mcmodel=large \
    -mno-red-zone \
    -mno-mmx -mno-sse -mno-sse2 \
    -nostdlib -nostartfiles -nodefaultlibs \
    -fno-stack-protector -fno-PIC \
    -Wall -Wextra -Wno-builtin-declaration-mismatch \
    -O2 -g -MMD -MP

CXXFLAGS = \
    -mcmodel=large \
    -mno-red-zone \
    -nostdlib -nostartfiles -nodefaultlibs \
    -fno-stack-protector -fno-PIC \
    -Wall -Wextra -Wno-builtin-declaration-mismatch \
    -O2 -g -MMD -MP \
    -fno-exceptions -fno-rtti \
    -fno-threadsafe-statics \
    -std=gnu++17 \
    $(CLANG_BUILTIN_INCLUDES) \
    $(HOST_CXX_INCLUDES) \
    $(QT6_INCLUDES) \
    $(CODEOS_LIB_INCLUDES) \
    $(KERNEL_INCLUDES) \
    -I$(PLATFORM_DIR) \
    -DQT_STATICPLUGIN \
    -D__codeos__ \
    -DQT_NO_OPENGL \
    -DQT_NO_PRINTER \
    -DQT_NO_EXCEPTIONS \
    -include $(abspath $(QTDIR)/include/stubs/cxx_compat.h)

CFLAGS = $(BASE_FLAGS) -std=gnu11 \
    $(CLANG_BUILTIN_INCLUDES) \
    $(QT6_INCLUDES) \
    $(CODEOS_LIB_INCLUDES) \
    $(KERNEL_INCLUDES) \
    -isystem $(QTDIR)/include/stubs \
    -I$(PLATFORM_DIR)

APP_OBJS = terminal.o app_host.o calc.o settings.o \
    about.o sys_info.o exit.o \
    sys_mon.o explorer.o \
    netbeam.o ziggy.o notes.o clock.o convert.o devstore.o

OBJS = codeos_platform.o codeos_plugin.o qt6_compat.o qt6_stdpaths.o \
    qt_panels_common.o qt_panels_shell.o $(APP_OBJS) qt_panels_openweb.o \
    qt_panels_installer.o qt_panels_lt.o qt_panels_manager.o qt_panels_main.o \
    font_embed.o font_data.o moc_qt_panels.o ow_html.o openweb_core.o qt6_got.o \
    codeos_font.o codeos_fdb.o codeos_freetype.o codeos_image.o \
    codeos_window_manager.o codeos_file_manager.o codeos_terminal.o \
    moc_codeos_window_manager.o moc_codeos_file_manager.o moc_codeos_terminal.o

.PHONY: all clean

all: $(OBJS)

# ── MOC ──
$(PLATFORM_DIR)/codeos_plugin.moc: $(PLATFORM_DIR)/codeos_plugin.cpp
	$(MOC) $(QT6_INCLUDES) $< -o $@

moc_qt_panels.cpp: qt_panels.h
	$(MOC) $(QT6_INCLUDES) $< -o $@

# ── Compilation ──
codeos_platform.o: $(PLATFORM_DIR)/codeos_platform.c $(PLATFORM_DIR)/codeos_platform.h
	$(CC) $(CFLAGS) -c $< -o $@

codeos_plugin.o: $(PLATFORM_DIR)/codeos_plugin.cpp $(PLATFORM_DIR)/codeos_plugin.h $(PLATFORM_DIR)/codeos_plugin.moc
	$(CXX) $(CXXFLAGS) -c $(PLATFORM_DIR)/codeos_plugin.cpp -o $@

qt6_compat.o: qt6_compat.c
	$(CC) $(CFLAGS) -c $< -o $@

qt6_stdpaths.o: qt6_stdpaths.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

qt_panels_common.o: qt_panels_common.cpp qt_panels_common.h
	$(CXX) $(CXXFLAGS) -c $< -o $@

qt_panels_shell.o: qt_panels_shell.cpp qt_panels.h qt_panels_common.h
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(APP_OBJS): %.o: ../../pkgs/extra/qt_apps/%.cpp qt_panels.h qt_panels_common.h
	$(CXX) $(CXXFLAGS) -I. -c $< -o $@

qt_panels_openweb.o: qt_panels_openweb.cpp qt_panels.h qt_panels_common.h
	$(CXX) $(CXXFLAGS) -c $< -o $@

qt_panels_installer.o: qt_panels_installer.cpp qt_panels.h qt_panels_common.h $(KERNEL_DIR)/kernel/installer_qt.h
	$(CXX) $(CXXFLAGS) -c $< -o $@

qt_panels_lt.o: qt_panels_lt.cpp qt_panels.h qt_panels_common.h
	$(CXX) $(CXXFLAGS) -c $< -o $@

qt_panels_manager.o: qt_panels_manager.cpp qt_panels.h qt_panels_common.h
	$(CXX) $(CXXFLAGS) -c $< -o $@

qt_panels_main.o: qt_panels_main.cpp qt_panels.h qt_panels_common.h
	$(CXX) $(CXXFLAGS) -c $< -o $@

font_embed.o: font_embed.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

font_data.o: LiberationSans-Regular.ttf
	$(LD) -m elf_x86_64 -r -b binary -o $@ $<

ow_html.o: ow_html.c ow_html.h
	$(CC) $(CFLAGS) -c $< -o $@

openweb_core.o: openweb_core.c openweb_core.h ../../pkgs/core/openweb/src/ow_engine.h \
	../../include/jengine/jengine.h ../../pkgs/core/panels/src/ow_http.h ow_html.h
	$(CC) $(CFLAGS) -c $< -o $@

codeos_font.o: ../fonts/src/codeos_font.c ../fonts/include/codeos_font.h
	$(CC) $(CFLAGS) -c $< -o $@

codeos_fdb.o: codeos_fdb.cpp ../fonts/include/codeos_font.h
	$(CXX) $(CXXFLAGS) -c $< -o $@

codeos_freetype.o: ../fonts/src/codeos_freetype.c ../fonts/include/codeos_freetype.h
	$(CC) $(CFLAGS) -c $< -o $@

codeos_image.o: ../image/src/codeos_image.c ../image/include/codeos_image.h
	$(CC) $(CFLAGS) -c $< -o $@

codeos_window_manager.o: codeos_window_manager.cpp codeos_window_manager.h
	$(CXX) $(CXXFLAGS) -c $< -o $@

codeos_file_manager.o: codeos_file_manager.cpp codeos_file_manager.h
	$(CXX) $(CXXFLAGS) -c $< -o $@

codeos_terminal.o: codeos_terminal.cpp codeos_terminal.h
	$(CXX) $(CXXFLAGS) -c $< -o $@

moc_codeos_window_manager.cpp: codeos_window_manager.h
	$(MOC) $(QT6_INCLUDES) $< -o $@

moc_codeos_file_manager.cpp: codeos_file_manager.h
	$(MOC) $(QT6_INCLUDES) $< -o $@

moc_codeos_terminal.cpp: codeos_terminal.h
	$(MOC) $(QT6_INCLUDES) $< -o $@

moc_codeos_window_manager.o: moc_codeos_window_manager.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

moc_codeos_file_manager.o: moc_codeos_file_manager.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

moc_codeos_terminal.o: moc_codeos_terminal.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

qt6_got.o: qt6_got.S
	$(AS) -c -o $@ $<

moc_qt_panels.o: moc_qt_panels.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

clean:
	rm -f $(OBJS) moc_*.cpp *.d font_data.o
distclean: clean
	rm -f $(PLATFORM_DIR)/codeos_plugin.moc

-include $(OBJS:.o=.d)
