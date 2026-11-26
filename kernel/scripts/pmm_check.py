#!/usr/bin/env python3
"""Host-side regression checks for the kernel PMM and scheduler edit.

Every path is resolved relative to this script's parent directory, so the
check never needs to leave the kernel folder.  It builds the real
kernel/pmm.c into a host harness (tests/pmm_test.c), runs it, and then does a
freestanding compile of kernel/sched.c to confirm the scheduler edit still
builds for the kernel target.
"""

import os
import pathlib
import shutil
import subprocess
import sys

KERNEL = pathlib.Path(__file__).resolve().parent.parent
TESTS = KERNEL / "tests"


def run(cmd):
    print("+", " ".join(str(c) for c in cmd))
    return subprocess.run([str(c) for c in cmd], cwd=KERNEL)


def main():
    # CC may carry target flags (e.g. "clang --target=aarch64-linux-gnu");
    # only the compiler binary itself belongs here.
    compiler = shutil.which(os.environ.get("CC", "clang").split()[0])
    if not compiler:
        print("pmm_check: compiler not found; cannot run host checks", file=sys.stderr)
        return 2

    exe = TESTS / "pmm_test"
    obj = TESTS / "sched_check.o"
    rc = 0
    try:
        built = run([
            compiler, "-std=c11", "-O0", "-Wall", "-Wextra",
            TESTS / "pmm_test.c", "-o", exe,
        ])
        if built.returncode != 0:
            return built.returncode

        result = run([exe])
        if result.returncode != 0:
            rc = result.returncode

        compiled = run([
            compiler, "-target", "x86_64-unknown-none", "-ffreestanding",
            "-fno-stack-protector", "-Wall", "-Wextra",
            "-I", "kernel", "-c", "kernel/sched.c", "-o", obj,
        ])
        if compiled.returncode != 0:
            rc = compiled.returncode
        return rc
    finally:
        exe.unlink(missing_ok=True)
        obj.unlink(missing_ok=True)


if __name__ == "__main__":
    sys.exit(main())
