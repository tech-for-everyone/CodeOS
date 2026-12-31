#!/bin/bash
# CodeOS build — compiles kernel and outputs clean build to ~/codeos
# Improvements: error handling, color output, logging, version display
set -euo pipefail

SRC="$(cd "$(dirname "$0")" && pwd)"
BUILD="$SRC/kernel"
OUT="$HOME/codeos"
LOGFILE="${SRC}/build.log"

ARCH="${ARCH:-x86_64}"
RUN_AFTER=0

usage() {
    echo "Usage: $0 [--arch x86_64|arm64|riscv64] [--run]"
    echo "  --arch   Target architecture (default: x86_64)"
    echo "  --run    Boot the built image in QEMU after compiling"
}

while [ $# -gt 0 ]; do
    case "$1" in
        --arch) ARCH="$2"; shift 2 ;;
        --arch=*) ARCH="${1#*=}"; shift ;;
        --run) RUN_AFTER=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "Unknown option: $1" >&2; usage; exit 1 ;;
    esac
done

# Source color helpers
if [ -f "${SRC}/scripts/colors.sh" ]; then
    . "${SRC}/scripts/colors.sh"
else
    error()   { echo "ERROR: $1"; }
    success() { echo "OK: $1"; }
    info()    { echo "INFO: $1"; }
    step()    { echo "==> $1"; }
fi

# Source version info
if [ -f "${SRC}/version" ]; then
    . "${SRC}/version"
    info "CodeOS ${CODEOS_VERSION:-dev} (build ${CODEOS_BUILD:-0})"
fi

# Validate build environment
step "Checking build environment..."
if ! command -v make &>/dev/null; then
    error "make not found — install build tools"
    exit 1
fi
if ! command -v clang &>/dev/null || ! command -v clang++ &>/dev/null; then
    error "clang/clang++ not found — the kernel image is built with the LLVM toolchain"
    exit 1
fi
if ! command -v x86_64-elf-gcc &>/dev/null && ! command -v gcc &>/dev/null; then
    warn "No x86_64-elf-gcc/gcc found — the kernel and userspace build with clang; the cross GCC is only needed to rebuild Qt6 from source (make qt6-all)"
fi
if ! command -v g++ &>/dev/null; then
    error "g++ not found — clang++ needs the host libstdc++ headers to parse"
    exit 1
fi
if ! command -v xorriso &>/dev/null; then
    warn "xorriso not found — ISO creation may fail"
fi

# Build kernel
step "Building kernel (ARCH=$ARCH)..."
MAKE_JOBS=$(nproc 2>/dev/null || echo 4)
case "$ARCH" in
    x86_64)
        if ! make -C "$BUILD" codeos-1.0.iso -j"$MAKE_JOBS" 2>&1 | tee "$LOGFILE"; then
            error "Kernel build failed — see $LOGFILE"
            exit 1
        fi
        step "Copying build artifacts..."
        mkdir -p "$OUT"
        cp "$BUILD/codeos-1-kernel.bin"  "$OUT/codeos.bin"
        cp "$BUILD/codeos-1.0.iso" "$OUT/codeos.iso"
        cp "$BUILD/bootloader/limine.conf"      "$OUT/"
        cp "$BUILD/bootloader/limine-bios.sys"  "$OUT/"
        cp "$BUILD/bootloader/limine-deploy"    "$OUT/"
        success "Build complete: $OUT"
        ls -lh "$OUT/"
        ;;
    arm64|aarch64)
        ARCH=arm64
        if ! make -C "$BUILD" ARCH=arm64 all -j"$MAKE_JOBS" 2>&1 | tee "$LOGFILE"; then
            error "Kernel build failed — see $LOGFILE"
            exit 1
        fi
        mkdir -p "$OUT"
        cp "$BUILD/codeos-1-kernel-arm64.bin" "$OUT/codeos-arm64.bin"
        success "Build complete: $OUT/codeos-arm64.bin"
        ;;
    riscv64|riscv)
        ARCH=riscv64
        if ! make -C "$BUILD" ARCH=riscv64 all -j"$MAKE_JOBS" 2>&1 | tee "$LOGFILE"; then
            error "Kernel build failed — see $LOGFILE"
            exit 1
        fi
        mkdir -p "$OUT"
        cp "$BUILD/codeos-1-kernel-riscv64.bin" "$OUT/codeos-riscv64.bin"
        success "Build complete: $OUT/codeos-riscv64.bin"
        ;;
    *)
        error "Unknown architecture '$ARCH' (use x86_64, arm64, or riscv64)"
        exit 1
        ;;
esac

if [ "$RUN_AFTER" -eq 1 ]; then
    step "Booting built image (ARCH=$ARCH)..."
    exec "$SRC/run.sh" -a "$ARCH" -s
fi
