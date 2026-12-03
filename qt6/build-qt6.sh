#!/usr/bin/env bash
# Reproducible Qt 6.11.1 build for CodeOS.
#
# The kernel links the three static Qt archives from qt6/sysroot/usr/lib.
# Qt 6 cannot be cross-compiled without a host build of the *same* version
# (moc/rcc/uic/qmake), so this script builds that host first, then builds the
# target libraries with qt6/cmake/codeos-toolchain.cmake.
#
# Stages:
#   download    fetch and verify qtbase-everywhere-src-6.11.1.tar.xz
#   host        build/install the host tools used by the cross build
#   configure   configure the CodeOS target build
#   build       compile libQt6Core.a, libQt6Gui.a, libQt6Widgets.a
#   install     install headers/archives into qt6/sysroot/usr
#   all         run every stage above
#   clean       remove the build directory (never the checked-in sysroot)
#
# The source and build trees live in qt6/.qt6-build, which is gitignored.

set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
QT6_DIR="$ROOT/qt6"
BUILD_DIR="${QT6_BUILD_DIR:-$QT6_DIR/.qt6-build}"
CACHE_DIR="$BUILD_DIR/cache"
SRC="$BUILD_DIR/qtbase-everywhere-src-6.11.1"
HOST_BUILD="$BUILD_DIR/host-build"
HOST_PREFIX="$BUILD_DIR/host"
TARGET_BUILD="$BUILD_DIR/target-build"
ARCHIVE="$CACHE_DIR/qtbase-everywhere-src-6.11.1.tar.xz"
SYSROOT="$QT6_DIR/sysroot/usr"
TOOLCHAIN="$QT6_DIR/cmake/codeos-toolchain.cmake"
OVERRIDE="$QT6_DIR/cmake/qt6-override.cmake"
URL="https://download.qt.io/archive/qt/6.11/6.11.1/submodules/qtbase-everywhere-src-6.11.1.tar.xz"
SHA256="d9594a31228aa23ad6b531719a29b45f0f3989fe6c136d45767ea179f233c1ac"
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 4)}"

note() { printf '==> qt6: %s\n' "$*"; }

have() { command -v "$1" >/dev/null 2>&1; }

# Upstream Qt has no CodeOS platform branch.  The checked-in sysroot carries a
# one-file patch in qsystemdetection.h; apply it to a freshly extracted source
# tree too, so a from-scratch build produces the same ABI as the prebuilt libs.
patch_source() {
    local header="$SRC/src/corelib/global/qsystemdetection.h"
    if grep -q 'defined(__codeos__)' "$header"; then
        return 0
    fi
    note "teach Qt about CodeOS"
    python3 - "$header" <<'PY'
import sys

path = sys.argv[1]
with open(path, encoding="utf-8") as f:
    text = f.read()
anchor = "#elif defined(__GNU__)\n#  define Q_OS_HURD\n"
patch = ("#elif defined(__codeos__)\n"
         "#  define Q_OS_CODEOS\n"
         "#  define Q_OS_LINUX\n"
         "#  define Q_OS_UNIX\n")
if anchor not in text:
    raise SystemExit(f"{path}: cannot find the OS detection insertion point")
with open(path, "w", encoding="utf-8") as f:
    f.write(text.replace(anchor, patch + anchor, 1))
PY
    grep -q 'defined(__codeos__)' "$header"
}

download() {
    if [[ -d "$SRC" ]]; then
        note "qtbase source already extracted at $SRC"
        patch_source
        return 0
    fi
    note "download qtbase 6.11.1"
    mkdir -p "$CACHE_DIR"
    if [[ -f "$ARCHIVE" ]] && sha256sum -c --status <(printf '%s  %s\n' "$SHA256" "$ARCHIVE"); then
        note "archive already verified"
    else
        curl -L --fail --retry 2 -o "$ARCHIVE" "$URL"
        printf '%s  %s\n' "$SHA256" "$ARCHIVE" | sha256sum -c -
    fi
    if [[ ! -d "$SRC" ]]; then
        note "extract source"
        mkdir -p "$BUILD_DIR"
        tar -xf "$ARCHIVE" -C "$BUILD_DIR"
    fi
    patch_source
}

generator() {
    if have ninja; then
        printf '%s' '-G Ninja'
    else
        printf '%s' '-G Unix Makefiles'
    fi
}

host_tools() {
    download
    # Qt 6.11 installs the tools in libexec/ (moc/rcc/uic); older layouts used
    # libexec/qt6/ or bin/.  Accept all three so a cached host build is reused
    # instead of being rebuilt from scratch.
    if [[ -x "$HOST_PREFIX/libexec/qt6/moc" || -x "$HOST_PREFIX/bin/moc" || -x "$HOST_PREFIX/libexec/moc" ]]; then
        note "host tools already installed at $HOST_PREFIX"
        return
    fi
    note "build host tools (same Qt version as the target)"
    rm -rf "$HOST_BUILD"
    # shellcheck disable=SC2086
    cmake $(generator) -S "$SRC" -B "$HOST_BUILD" \
        -DCMAKE_BUILD_TYPE=Release \
        -DQT_BUILD_EXAMPLES=OFF -DQT_BUILD_TESTS=OFF \
        -DINPUT_openssl=no -DINPUT_libmd4c=qt \
        -DFEATURE_system_textmarkdownreader=OFF -DFEATURE_network=OFF \
        -DFEATURE_sql=OFF -DFEATURE_dbus=OFF \
        -DFEATURE_openssl=OFF -DFEATURE_openssl_linked=OFF \
        -DCMAKE_INSTALL_PREFIX="$HOST_PREFIX"
    cmake --build "$HOST_BUILD" --parallel "$JOBS"
    cmake --install "$HOST_BUILD"
}

configure() {
    host_tools
    note "configure CodeOS target"
    rm -rf "$TARGET_BUILD"
    # shellcheck disable=SC2086
    cmake $(generator) -S "$SRC" -B "$TARGET_BUILD" \
        -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" \
        -DCMAKE_PROJECT_INCLUDE="$OVERRIDE" \
        -DQT_HOST_PATH="$HOST_PREFIX" \
        -DQT_QMAKE_TARGET_MKSPEC=linux-clang \
        -DCMAKE_BUILD_TYPE=Release \
        -DBUILD_SHARED_LIBS=OFF \
        -DINPUT_gui=ON -DINPUT_widgets=ON \
        -DFEATURE_thread=OFF -DFEATURE_network=OFF \
        -DFEATURE_sql=OFF -DFEATURE_dbus=OFF \
        -DINPUT_opengl=no -DFEATURE_vulkan=OFF \
        -DFEATURE_wayland=OFF -DFEATURE_xcb=OFF \
        -DFEATURE_linuxfb=OFF -DFEATURE_egl=OFF \
        -DFEATURE_glib=OFF -DFEATURE_svg=OFF \
        -DFEATURE_printsupport=OFF -DFEATURE_testlib=OFF \
        -DINPUT_openssl=no -DINPUT_libmd4c=qt \
        -DFEATURE_system_textmarkdownreader=OFF -DFEATURE_network=OFF \
        -DFEATURE_sql=OFF -DFEATURE_dbus=OFF \
        -DFEATURE_openssl=OFF -DFEATURE_openssl_linked=OFF \
        -DQT_BUILD_EXAMPLES=OFF -DQT_BUILD_TESTS=OFF \
        -DCMAKE_INSTALL_PREFIX="$SYSROOT"
}

# syncqt only emits `QtCore/private/...` forwarders for systems it recognises
# as Unix.  CodeOS is its own platform (Q_OS_CODEOS), but Qt's sources still
# include private headers by that forwarding name.  Build-tree-only symlinks
# keep the installed sysroot clean and make those includes resolvable.
private_headers() {
    python3 - "$TARGET_BUILD" "$SRC" <<'PY'
import os
import sys

build, src = sys.argv[1:3]
modules = {
    "QtCore": "corelib",
    "QtGui": "gui",
    "QtWidgets": "widgets",
    "QtConcurrent": "concurrent",
}
for public, module in modules.items():
    module_root = os.path.join(build, "include", public)
    if not os.path.isdir(module_root):
        continue
    private = os.path.join(module_root, "private")
    os.makedirs(private, exist_ok=True)
    for root, _, files in os.walk(os.path.join(src, "src", module)):
        for name in files:
            if not name.endswith("_p.h"):
                continue
            link = os.path.join(private, name)
            if os.path.exists(link) or os.path.islink(link):
                continue
            os.symlink(os.path.join(root, name), link)
PY
}

build() {
    if [[ ! -f "$TARGET_BUILD/CMakeCache.txt" ]]; then
        configure
    fi
    patch_source
    private_headers
    note "build Qt6 static libraries"
    cmake --build "$TARGET_BUILD" --parallel "$JOBS"
}

install_qt() {
    note "install Qt6 into $SYSROOT"
    cmake --install "$TARGET_BUILD"
    for lib in Core Gui Widgets; do
        test -f "$SYSROOT/lib/libQt6${lib}.a" || {
            printf 'missing libQt6%s.a after install\n' "$lib" >&2
            exit 1
        }
    done
}

clean() {
    note "remove $BUILD_DIR"
    rm -rf "$BUILD_DIR"
}

usage() {
    printf 'usage: %s {download|sysroot|mkspec|host|configure|build|install|all|clean}...\n' "$0" >&2
}

run_stage() {
    case "$1" in
        download)        download ;;
        sysroot|mkspec)  note "$1 is handled by the CMake toolchain; nothing to do" ;;
        host)            host_tools ;;
        configure)       configure ;;
        build)           build ;;
        install)         install_qt ;;
        all)             download; host_tools; configure; build; install_qt ;;
        clean)           clean ;;
        *)               usage; exit 2 ;;
    esac
}

# Accept several stages in one invocation so Makefile targets can say
# "./build-qt6.sh build install" instead of silently ignoring "install".
stages=("$@")
if ((${#stages[@]} == 0)); then
    stages=(all)
fi
for stage in "${stages[@]}"; do
    run_stage "$stage"
done
