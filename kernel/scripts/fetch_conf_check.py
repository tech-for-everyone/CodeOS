#!/usr/bin/env python3
"""Host-side check for the fetch .conf repository config.

Compiles the real kernel/kernel/pkg.c into tests/fetch_conf_test.c, which
stubs the filesystem and the network.  The harness checks first-boot seeding,
CLI add/enable persistence, manual edits plus `fetch repo reload`, and the
legacy /.pkg/repos.index fallback.  Everything is resolved relative to this
script's parent directory.

Usage: python3 scripts/fetch_conf_check.py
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
    compiler = shutil.which(os.environ.get("CC", "clang").split()[0])
    if not compiler:
        print("fetch_conf_check: compiler not found; cannot run host checks",
              file=sys.stderr)
        return 2

    obj = TESTS / "fetch_conf_pkg.o"
    exe = TESTS / "fetch_conf_test"
    rc = 0
    try:
        includes = [
            "-I.", "-I./kernel", "-I./drivers", "-I../include", "-Iarch/x86_64",
            "-I../pkgs/core/panels/src", "-I../pkgs/core/mbedtls/src",
        ]
        built = run([
            compiler, "-std=gnu11", "-O0", "-Wall", "-Wextra",
            *includes, "-c", "kernel/pkg.c", "-o", obj,
        ])
        if built.returncode != 0:
            return built.returncode

        linked = run([
            compiler, "-std=gnu11", "-O0", "-Wall", "-Wextra",
            *includes, TESTS / "fetch_conf_test.c", obj, "-o", exe,
        ])
        if linked.returncode != 0:
            return linked.returncode

        result = run([exe])
        if result.returncode != 0:
            rc = result.returncode
        return rc
    finally:
        obj.unlink(missing_ok=True)
        exe.unlink(missing_ok=True)


if __name__ == "__main__":
    sys.exit(main())
