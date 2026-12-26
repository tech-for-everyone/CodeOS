#!/usr/bin/env python3
"""arch_parity_check.py — unified build + boot check for both CodeOS targets.

One release identity comes from the root `version` file and is consumed by
both architectures through kernel/kernel/version.h.  This checker proves that:

  1. x86_64 (full kernel + Limine ISO) and arm64 (QEMU virt staged port) both
     build with the canonical identity;
  2. both boot in QEMU and report the same CodeOS codename/version with their
     own architecture;
  3. the ARM64 shell speaks the shared command vocabulary from
     kernel/kernel/shell_contract.h and clearly labels x86-only commands;
  4. the existing x86_64 boot / ArkUI window / compositor checks still pass.

The `ARM64_UI=zircon` phone demo shares version.h too, but is deliberately not
built here: its object names overlap the default ARM64 UI objects.

Usage:
    python3 kernel/scripts/arch_parity_check.py [--skip-build] [--skip-x86-regressions]
"""

import argparse
import os
import re
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
KERNEL_DIR = os.path.join(ROOT, "kernel")
SCRIPTS_DIR = os.path.join(KERNEL_DIR, "scripts")
VERSION_FILE = os.path.join(ROOT, "version")


def fail(msg):
    print(f"FAIL: {msg}", file=sys.stderr)
    sys.exit(1)


def read_release():
    if not os.path.isfile(VERSION_FILE):
        fail(f"missing canonical release file: {VERSION_FILE}")
    text = open(VERSION_FILE, "r").read()
    m = re.search(r'^CODEOS_VERSION=(.+)$', text, re.M)
    b = re.search(r'^CODEOS_BUILD=(.+)$', text, re.M)
    c = re.search(r'^CODEOS_CODENAME="([^"]+)"$', text, re.M)
    if not (m and b and c):
        fail(f"cannot parse CODEOS_VERSION / CODEOS_BUILD / CODEOS_CODENAME from {VERSION_FILE}")
    version, build, codename = m.group(1).strip(), b.group(1).strip(), c.group(1).strip()
    return version, build, codename


def identity(codename, version, build, arch):
    return f"CodeOS {codename} {version}.{build} ({arch})"


def run(cmd, cwd=ROOT, capture=False, timeout=None):
    print(f"  $ {' '.join(cmd)}")
    try:
        return subprocess.run(cmd, cwd=cwd, check=True, text=True,
                              capture_output=capture, timeout=timeout)
    except (OSError, subprocess.CalledProcessError, subprocess.TimeoutExpired) as e:
        fail(f"command failed: {' '.join(cmd)}: {e}")


def require_tool(name):
    if not any(os.access(os.path.join(p, name), os.X_OK)
               for p in os.environ.get("PATH", "").split(os.pathsep)):
        fail(f"required tool not found in PATH: {name}")


def build_targets(version, build, codename, jobs):
    print("==> Building x86_64 ISO and arm64 virt image")
    common = ["make", f"-j{jobs}", "-C", KERNEL_DIR]
    run(common + ["ARCH=x86_64", "codeos-1.0.iso"])
    run(common + ["ARCH=arm64", "codeos-1-kernel-arm64.bin"])
    check_binary_identity(version, build, codename)


def check_binary_identity(version, build, codename):
    for arch, path in (("x86_64", os.path.join(KERNEL_DIR, "codeos-1-kernel.bin")),
                       ("arm64", os.path.join(KERNEL_DIR, "codeos-1-kernel-arm64.bin"))):
        if not os.path.isfile(path):
            fail(f"missing built kernel for {arch}: {path}")
        marker = identity(codename, version, build, arch)
        if marker.encode() not in open(path, "rb").read():
            fail(f"{arch} kernel does not contain shared identity string {marker!r}")
        print(f"  [OK] {arch} ELF contains {marker!r}")


def check_boot_failure(log, label):
    for bad in ("PF at RIP", "Kernel panic", "kernel panic", "PANIC:"):
        if bad in log:
            fail(f"{label}: boot reported {bad!r}; tail:\n{log[-1500:]}")


def boot_x86_identity(version, build, codename):
    """Boot the x86_64 ISO briefly and assert the shared version banner."""
    print("==> Booting x86_64 ISO for identity check")
    require_tool("qemu-system-x86_64")
    iso = os.path.join(KERNEL_DIR, "codeos-1.0.iso")
    disk = os.path.join(KERNEL_DIR, "disk.img")
    if not os.path.isfile(iso):
        fail(f"missing ISO: {iso}")
    with tempfile.NamedTemporaryFile(prefix="codeos-x86-id-", delete=False) as tf:
        log_path = tf.name
    cmd = ["qemu-system-x86_64", "-machine", "pc", "-vga", "std", "-m", "2G",
           "-smp", "2", "-display", "none", "-global", "VGA.edid=on",
           "-serial", f"file:{log_path}", "-boot", "order=d", "-cdrom", iso]
    if os.path.isfile(disk):
        cmd += ["-drive", f"file={disk},format=raw,if=ide"]
    try:
        p = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        deadline = time.time() + 90
        banner = identity(codename, version, build, "x86_64")
        try:
            while time.time() < deadline:
                if p.poll() is not None:
                    break
                log = open(log_path, errors="replace").read()
                if f"CodeOS version {codename}" in log and "x86_64" in log:
                    break
                time.sleep(0.5)
        finally:
            if p.poll() is None:
                p.terminate()
                try:
                    p.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    p.kill()
        log = open(log_path, errors="replace").read()
        check_boot_failure(log, "x86_64")
        if f"CodeOS version {codename}" not in log or "x86_64" not in log:
            fail(f"x86_64 boot banner missing shared codename/arch; tail:\n{log[-1500:]}")
        if f"{version}.{build}-t" not in log:
            fail(f"x86_64 boot banner missing release {version}.{build}-t; tail:\n{log[-1500:]}")
        print(f"  [OK] x86_64 banner: {banner}")
    finally:
        os.unlink(log_path)


def boot_arm_shell(version, build, codename):
    """Boot the ARM64 virt image and exercise the shared shell contract."""
    print("==> Booting arm64 virt image and exercising shared shell commands")
    require_tool("qemu-system-aarch64")
    kernel = os.path.join(KERNEL_DIR, "codeos-1-kernel-arm64.bin")
    if not os.path.isfile(kernel):
        fail(f"missing ARM64 kernel: {kernel}")
    cmd = ["qemu-system-aarch64", "-machine", "virt", "-cpu", "max",
           "-m", "512M", "-smp", "2", "-serial", "stdio", "-display", "none",
           "-accel", "tcg,thread=multi", "-global", "virtio-mmio.force-legacy=off",
           "-device", "ramfb", "-device", "virtio-tablet-device",
           "-device", "virtio-keyboard-device", "-kernel", kernel]
    with tempfile.NamedTemporaryFile(prefix="codeos-arm-id-", delete=False) as tf:
        log_path = tf.name
    try:
        with open(log_path, "wb") as out:
            p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=out,
                                 stderr=subprocess.STDOUT)
            try:
                time.sleep(5)
                for line in ("ver", "version", "arch", "info", "help", "echo ok", "ls"):
                    p.stdin.write((line + "\r").encode())
                    p.stdin.flush()
                    time.sleep(0.4)
                time.sleep(2)
            finally:
                if p.poll() is None:
                    p.terminate()
                    try:
                        p.wait(timeout=10)
                    except subprocess.TimeoutExpired:
                        p.kill()
        log = open(log_path, errors="replace").read()
        check_boot_failure(log, "arm64")
        expected = identity(codename, version, build, "arm64")
        required = [
            expected,
            "CodeOS ARM64 shell ready.",
            "arch: arm64",
            "Common commands (shared vocabulary with x86_64):",
            "ok",
            "not available on the ARM64 staged port",
        ]
        for marker in required:
            if marker not in log:
                fail(f"arm64 boot/shell missing {marker!r}; tail:\n{log[-1500:]}")
            print(f"  [OK] arm64: {marker}")
    finally:
        os.unlink(log_path)


def x86_regressions():
    print("==> Running x86_64 boot and GUI regressions")
    checks = [
        ["python3", "scripts/boot_test.py", "--timeout", "150"],
        ["python3", "scripts/ace_wm_check.py"],
        ["python3", "scripts/compositor_check.py"],
    ]
    for check in checks:
        run(check, cwd=KERNEL_DIR)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--skip-build", action="store_true", help="use existing images")
    ap.add_argument("--skip-x86-regressions", action="store_true",
                    help="only check shared identity and the ARM64 shell")
    args = ap.parse_args()

    version, build, codename = read_release()
    print(f"Canonical release: {identity(codename, version, build, '<arch>')}")
    if not args.skip_build:
        jobs = min(os.cpu_count() or 2, 8)
        build_targets(version, build, codename, jobs)
    else:
        check_binary_identity(version, build, codename)
    boot_x86_identity(version, build, codename)
    boot_arm_shell(version, build, codename)
    if not args.skip_x86_regressions:
        x86_regressions()
    print("RESULT: PASS (both architecture targets share the CodeOS identity)")


if __name__ == "__main__":
    main()
