#!/bin/bash
# CodeOS QEMU launch script.
#
# Asks which architecture to build and boot (x86_64, arm64, or riscv64) unless one is
# given with -a or CODEOS_ARCH.  x86_64 builds the Limine ISO and boots the
# full desktop; arm64 builds the CodeOS ARM64 QEMU `virt` kernel and boots it
# with ramfb + virtio input devices.  `-z` selects the Zircon mobile demo.
set -euo pipefail

SRC="$(cd "$(dirname "$0")" && pwd)"
ISO="${SRC}/kernel/codeos-1.0.iso"
X86_KERNEL="${SRC}/kernel/codeos-1-kernel.bin"
ARM_KERNEL="${SRC}/kernel/codeos-1-kernel-arm64.bin"
ZIRCON_KERNEL="${SRC}/kernel/codeos-1-kernel-arm64-zircon.bin"
# The kernel Makefile builds kernel/disk.img (the pre-baked writable volume).
DISK="${SRC}/kernel/disk.img"

JOBS="${JOBS:-$(nproc 2>/dev/null || getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)}"

# Source color helpers
if [ -f "${SRC}/scripts/colors.sh" ]; then
    . "${SRC}/scripts/colors.sh"
else
    error()   { echo "ERROR: $1"; }
    success() { echo "OK: $1"; }
    info()    { echo "INFO: $1"; }
    step()    { echo "==> $1"; }
fi

# Default settings (MEM is filled in once the architecture is known)
MEM=""
CPUS="4"
SKIP_BUILD=0
NO_DISPLAY=0
ARCH_OPT=""
ARCH=""
ARM64_UI="${ARM64_UI:-codeos}"
# Overrides supplied by ./codeos (or by hand).  Empty CODEOS_ACCEL means auto.
ACCEL="${CODEOS_ACCEL:-auto}"
NETWORK="${CODEOS_NETWORK:-1}"
USB="${CODEOS_USB:-1}"
# Host ports for the user-net forwards (guest 80/22).  2222 in particular
# is often taken by an unrelated ssh/test service, and QEMU then refuses
# to start ("Could not set up host forwarding rule") after the build.
HTTP_PORT="${CODEOS_HTTP_PORT:-7070}"
SSH_PORT="${CODEOS_SSH_PORT:-2222}"
DISK_OVERRIDE="${CODEOS_DISK:-}"

bool_on() {
    case "$(printf '%s' "$1" | tr '[:upper:]' '[:lower:]')" in
        1|true|yes|on) return 0 ;;
        *) return 1 ;;
    esac
}

usage() {
    echo "Usage: $0 [OPTIONS]"
    echo ""
    echo "Boots CodeOS in QEMU. If no architecture is given, an interactive"
    echo "prompt asks whether to build x86_64 or arm64."
    echo ""
    echo "Options:"
    echo "  -a ARCH     x86_64|arm64|riscv64 (aarch64/riscv accepted; skips the prompt)"
    echo "  -m MEM      Memory (default: 12G for x86_64, 512M for arm64/riscv64)"
    echo "  -c CPUS     CPU cores (default: 4)"
    echo "  -s          Skip the rebuild, boot the existing image"
    echo "  -n          No display (serial only)"
    echo "  -z          arm64 only: build the Zircon mobile demo instead of CodeOS"
    echo "  -h          Show this help"
    echo ""
    echo "Environment:"
    echo "  CODEOS_ARCH    Same as -a, used when stdin is not a terminal"
    echo "  CODEOS_ACCEL   auto (default), kvm or tcg"
    echo "  CODEOS_DISPLAY QEMU display backend for riscv64/arm64 GUI (default: sdl)"
    echo "  CODEOS_NETWORK 1 (default) enables user-mode networking, 0 disables it"
    echo "  CODEOS_HTTP_PORT / CODEOS_SSH_PORT  Host ports forwarded to guest 80/22 (default 7070/2222)"
    echo "  CODEOS_USB     1 (default) adds USB tablet/keyboard, 0 disables them"
    echo "  CODEOS_DISK    Writable ext2 image to attach instead of ./disk.img"
    echo "  ARM64_UI       codeos (default) or zircon for the arm64 image"
    echo "  JOBS           Parallel build jobs (default: detected CPU count)"
}

while getopts "a:m:c:snzh" opt; do
    case $opt in
        a) ARCH_OPT="$OPTARG" ;;
        m) MEM="$OPTARG" ;;
        c) CPUS="$OPTARG" ;;
        s) SKIP_BUILD=1 ;;
        n) NO_DISPLAY=1 ;;
        z) ARM64_UI="zircon" ;;
        h) usage; exit 0 ;;
        *) usage; exit 1 ;;
    esac
done

# ── Architecture selection ──────────────────────────────────────────────
normalize_arch() {
    case "$1" in
        x86_64|x86-64|amd64|x64|x86) echo "x86_64" ;;
        arm64|aarch64|arm)           echo "arm64" ;;
        riscv64|riscv|rv64)          echo "riscv64" ;;
        *)                           echo "" ;;
    esac
}

ask_arch() {
    echo ""
    echo "Which CodeOS architecture should be built and booted?"
    echo "  1) x86_64   - full kernel, Limine ISO, desktop + userspace"
    echo "  2) arm64    - CodeOS ARM64 kernel, serial + ramfb shell (use -z for Zircon demo)"
    echo "  3) riscv64  - CodeOS RISC-V kernel, QEMU virt, serial + ramfb shell"
    echo ""
    local reply
    while true; do
        printf "Choice [1/2/3]: "
        if ! IFS= read -r reply; then
            echo
            info "No input available; defaulting to x86_64"
            ARCH="x86_64"
            return
        fi
        case "$reply" in
            1|"")     ARCH="x86_64"; break ;;
            2)        ARCH="arm64"; break ;;
            3)        ARCH="riscv64"; break ;;
            x86_64|aarch64|arm64|riscv64|riscv)
                      ARCH="$(normalize_arch "$reply")"; break ;;
            *)        echo "Please enter 1, 2, or 3 (or x86_64 / arm64 / riscv64)." ;;
        esac
    done
    echo ""
}

if [ -n "$ARCH_OPT" ]; then
    ARCH="$(normalize_arch "$ARCH_OPT")"
elif [ -n "${CODEOS_ARCH:-}" ]; then
    ARCH="$(normalize_arch "$CODEOS_ARCH")"
elif [ -t 0 ]; then
    ask_arch
else
    ARCH="x86_64"
    info "Non-interactive stdin; defaulting to x86_64 (use -a or CODEOS_ARCH)"
fi

if [ -z "$ARCH" ]; then
    error "Unknown architecture '${ARCH_OPT:-${CODEOS_ARCH:-}}' — use x86_64, arm64, or riscv64"
    exit 1
fi
if [ "$ARCH" = "x86_64" ] && [ "$ARM64_UI" = "zircon" ]; then
    info "-z only affects the arm64 image; ignoring it for x86_64"
fi
if [ "$ARCH" = "riscv64" ] && [ "$ARM64_UI" = "zircon" ]; then
    info "-z only affects the arm64 image; ignoring it for riscv64"
fi

case "$ARM64_UI" in
    codeos|zircon) ;;
    *) error "Unknown ARM64_UI '$ARM64_UI' — use codeos or zircon"; exit 1 ;;
esac
if [ "$ARM64_UI" = "zircon" ]; then
    ARM_KERNEL="$ZIRCON_KERNEL"
fi

if [ -z "$MEM" ]; then
    case "$ARCH" in
        arm64) MEM="512M" ;;
        riscv64) MEM="512M" ;;
        *) MEM="12G" ;;
    esac
fi

step "Target architecture: $ARCH (memory $MEM, $CPUS CPUs)"
if [ "$ARCH" = "arm64" ]; then
    info "ARM64 image flavour: $ARM64_UI"
fi

# ── Build ───────────────────────────────────────────────────────────────
if [ "$ARCH" = "arm64" ]; then
    if [ "$SKIP_BUILD" -eq 0 ]; then
        step "Building ARM64 kernel (ARCH=arm64, ARM64_UI=$ARM64_UI)..."
        make -C "${SRC}/kernel" ARCH=arm64 ARM64_UI="$ARM64_UI" all -j"$JOBS"
    else
        if [ ! -f "$ARM_KERNEL" ]; then
            error "ARM64 kernel not found: $ARM_KERNEL (run without -s to build it)"
            exit 1
        fi
        info "Using existing ARM64 kernel: $ARM_KERNEL"
    fi
elif [ "$ARCH" = "riscv64" ]; then
    if [ "$SKIP_BUILD" -eq 0 ]; then
        step "Building RISC-V kernel (ARCH=riscv64)..."
        make -C "${SRC}/kernel" ARCH=riscv64 all -j"$JOBS"
    else
        if [ ! -f "${SRC}/kernel/codeos-1-kernel-riscv64.bin" ]; then
            error "RISC-V kernel not found: ${SRC}/kernel/codeos-1-kernel-riscv64.bin (run without -s to build it)"
            exit 1
        fi
        info "Using existing RISC-V kernel: ${SRC}/kernel/codeos-1-kernel-riscv64.bin"
    fi
else
    if [ "$SKIP_BUILD" -eq 0 ]; then
        step "Building fresh Limine ISO (x86_64)..."
        make -j"$JOBS" kernel codeos-1.0.iso
    else
        if [ ! -f "$ISO" ]; then
            error "ISO not found: $ISO (run without -s to build it)"
            exit 1
        fi
        info "Using existing ISO: $ISO"
    fi

    # The ncvm backend is an x86_64 in-guest VM feature and is exercised at
    # boot (ncvm_probe runs `ncvm --selftest`), so gate on its host checks.
    # The ARM64 image has no ncvm, so there is nothing to gate there.
    step "Running ncvm host checks..."
    make ncvm-check
fi

# ── QEMU ────────────────────────────────────────────────────────────────
if [ "$ARCH" = "arm64" ]; then
    if ! command -v qemu-system-aarch64 &>/dev/null; then
        error "qemu-system-aarch64 not found in PATH"
        exit 1
    fi
    QEMU="qemu-system-aarch64"
    QEMU_ARGS=(
        -machine virt
        -cpu max
        -m "$MEM"
        -smp "$CPUS"
        -serial stdio
        -accel tcg,thread=multi
        # QEMU's virtio-mmio devices default to the legacy (version 1) layout,
        # but arch/arm64/input.c speaks the modern (version 2) register ABI.
        # Without this global the devices exist yet the probe reports 0.
        -global virtio-mmio.force-legacy=off
        # ramfb is the framebuffer the ARM64 display driver publishes through
        # fw_cfg; the two virtio devices are what arch/arm64/input.c probes.
        -device ramfb
        -device virtio-tablet-device
        -device virtio-keyboard-device
        -kernel "$ARM_KERNEL"
    )
    info "ARM64 uses TCG emulation against the QEMU virt machine"

    if [ "$NO_DISPLAY" -eq 1 ]; then
        QEMU_ARGS+=(-display none)
    else
        DISPLAY_BACKEND="${CODEOS_DISPLAY:-sdl}"
        QEMU_ARGS+=(-display "$DISPLAY_BACKEND")
    fi
elif [ "$ARCH" = "riscv64" ]; then
    if ! command -v qemu-system-riscv64 &>/dev/null; then
        error "qemu-system-riscv64 not found in PATH"
        exit 1
    fi
    QEMU="qemu-system-riscv64"
    DISPLAY_BACKEND="${CODEOS_DISPLAY:-sdl}"
    QEMU_ARGS=(
        -machine virt
        -m "$MEM"
        -smp "$CPUS"
        -serial stdio
        -bios default
        -global virtio-mmio.force-legacy=false
        -device ramfb
        -device virtio-keyboard-device
        -device virtio-tablet-device
        -kernel "${SRC}/kernel/codeos-1-kernel-riscv64.bin"
    )
    if [ "$NO_DISPLAY" -eq 1 ]; then
        QEMU_ARGS+=(-display none)
    else
        # SDL gives the best display quality/compositing on KDE.
        QEMU_ARGS+=(-display "$DISPLAY_BACKEND")
    fi
else
    if ! command -v qemu-system-x86_64 &>/dev/null; then
        error "qemu-system-x86_64 not found in PATH"
        exit 1
    fi
    QEMU="qemu-system-x86_64"
    # `pc` (i440fx) is deliberate: the kernel's ATA driver finds the IDE disk
    # there, while q35 exposes it behind AHCI and the OS reports "no block
    # device found".  Without the disk there is no writable layer.
    QEMU_ARGS=(
        -machine pc
        -vga std
        -global VGA.edid=on
        -m "$MEM"
        -smp "$CPUS"
        -serial stdio
    )

    # USB devices
    if bool_on "$USB"; then
        QEMU_ARGS+=(
            -device usb-ehci,id=ehci
            -device usb-tablet
            -device usb-kbd
        )
    else
        info "USB input disabled (CODEOS_USB=$USB)"
    fi

    # Network
    if bool_on "$NETWORK"; then
        # Fail fast with an actionable message if a forward port is taken:
        # QEMU's own "Could not set up host forwarding rule" is easy to
        # miss after a long build, and the boot then never starts.
        for port in "$HTTP_PORT" "$SSH_PORT"; do
            if ! python3 -c 'import socket,sys; s=socket.socket(); s.bind(("0.0.0.0", int(sys.argv[1]))); s.close()' "$port" 2>/dev/null; then
                error "host port $port is already in use -- QEMU cannot forward to the guest"
                error "pick another with CODEOS_HTTP_PORT / CODEOS_SSH_PORT, or disable forwards with CODEOS_NETWORK=0"
                exit 1
            fi
        done
        QEMU_ARGS+=(
            -netdev user,id=net0,hostfwd=tcp::${HTTP_PORT}-:80,hostfwd=tcp::${SSH_PORT}-:22
            -device e1000,netdev=net0
        )
    else
        info "Networking disabled (CODEOS_NETWORK=$NETWORK)"
    fi

    # Acceleration: auto uses KVM when the host exposes it, otherwise TCG.
    case "$ACCEL" in
        auto)
            if [ -e /dev/kvm ]; then
                QEMU_ARGS+=(-accel kvm)
                info "KVM acceleration enabled"
            else
                QEMU_ARGS+=(-accel tcg,thread=multi)
                info "KVM not available, using TCG emulation"
            fi
            ;;
        kvm)
            if [ ! -e /dev/kvm ]; then
                error "CODEOS_ACCEL=kvm but /dev/kvm is not available"
                exit 1
            fi
            QEMU_ARGS+=(-accel kvm)
            info "KVM acceleration enabled"
            ;;
        tcg)
            QEMU_ARGS+=(-accel tcg,thread=multi)
            info "Using TCG emulation"
            ;;
        *)
            error "Unknown CODEOS_ACCEL '$ACCEL' — use auto, kvm or tcg"
            exit 1
            ;;
    esac

    # Display mode: headless with serial on stdio for clean boot-test capture
    if [ "$NO_DISPLAY" -eq 1 ]; then
        QEMU_ARGS+=(-display none)
    fi

    # The ISO carries a copy of disk.img, but the kernel cannot mount a file
    # inside the ISO — attach the real image explicitly.
    if [ -n "$DISK_OVERRIDE" ]; then
        if [ ! -f "$DISK_OVERRIDE" ]; then
            error "CODEOS_DISK points at a missing file: $DISK_OVERRIDE"
            exit 1
        fi
        DISK="$DISK_OVERRIDE"
    fi
    if [ -f "$DISK" ]; then
        QEMU_ARGS+=(-drive file="$DISK",format=raw,if=ide)
    fi

    QEMU_ARGS+=(-boot order=d -cdrom "$ISO")
fi

info "Running: $QEMU ${QEMU_ARGS[*]}"
exec "$QEMU" "${QEMU_ARGS[@]}"
