#!/usr/bin/env python3
import argparse
import os
import subprocess
import sys
import tempfile
from collections import defaultdict
from multiprocessing import Pool, cpu_count


# Default configuration. These can be overridden via CLI flags.
DEFAULT_COMPILER = os.environ.get("CODEOS_CC", "x86_64-elf-gcc")
SOURCE_EXTENSIONS = (".c", ".cpp")
HEADER_EXTENSIONS = (".h",)
OUTPUT_EXT = ".o"

SKIP_DIRS = {
    ".git",
    ".zig-cache",
    "build",
    "out",
    "target",
    "node_modules",
    "Zircon",  # separate subproject; scan explicitly when needed
}

# Paths that are known to require full project build context (freestanding
# kernel/userspace flags, generated headers, target-specific toolchains).
# The scanner can still report them, but they are noisy when compiled standalone.
CONTEXT_HEAVY_PREFIXES = (
    "kernel/",
    "pkgs/",
    "src/",
    "include/",
    "libc/",
    "qt6/",
    ""
)


def should_skip_dir(name: str) -> bool:
    return name in SKIP_DIRS or name.startswith(".")


def collect_files(root_dir: str, include_headers: bool):
    files = []
    exts = SOURCE_EXTENSIONS + (HEADER_EXTENSIONS if include_headers else ())
    for root, dirs, names in os.walk(root_dir):
        dirs[:] = [d for d in dirs if not should_skip_dir(d)]
        for file_name in names:
            if not file_name.endswith(exts):
                continue
            file_path = os.path.join(root, file_name)
            if os.path.abspath(file_path) == os.path.abspath(__file__):
                continue
            files.append(file_path)
    files.sort()
    return files


def compile_one(args):
    file_path, compiler, cflags, out_dir = args
    ext = os.path.splitext(file_path)[1]
    base = os.path.basename(file_path)
    out_name = base + OUTPUT_EXT
    out_path = os.path.join(out_dir, out_name)

    cmd = [compiler, "-c", file_path, "-o", out_path]
    if ext in HEADER_EXTENSIONS:
        # Compile header as a header to avoid producing a bogus translation-unit object.
        cmd = [compiler, "-x", "c-header", "-c", file_path, "-o", out_path]
    if cflags:
        cmd[1:1] = cflags

    try:
        result = subprocess.run(
            cmd,
            capture_output=True,
            text=True,
            check=False,
            encoding="utf-8",
            errors="replace",
        )
    except FileNotFoundError:
        return (False, file_path, f"FATAL ERROR: Compiler '{compiler}' not found. Is it in your PATH?")
    except Exception as e:
        return (False, file_path, f"UNEXPECTED ERROR during compilation: {e}")

    # Always remove temp object output; this scanner must not pollute the source tree.
    try:
        if os.path.exists(out_path):
            os.remove(out_path)
    except OSError:
        pass

    if result.returncode == 0:
        return (True, file_path, "SUCCESS")

    msg = f"--- Compilation Failed (Exit Code {result.returncode}) ---\n"
    msg += f"Command: {' '.join(cmd)}\n"
    msg += f"--- STDOUT ---\n{result.stdout}\n"
    msg += f"--- STDERR ---\n{result.stderr}"
    return (False, file_path, msg)


def scan_repository_parallel(root_dir: str, compiler: str, jobs: int, include_headers: bool, cflags):
    print(f"Starting CodeOS source scan in: {root_dir}")
    print(f"Compiler: {compiler}")
    if cflags:
        print(f"Flags: {' '.join(cflags)}")
    print(f"Workers: {jobs}")
    print("Note: this is a standalone syntax/compile probe. Kernel/package code often needs")
    print("project-specific flags; use `make -j4 kernel iso` / `make -C kernel ARCH=riscv64 all`")
    print("for authoritative build results.")
    print("--------------------------------------------------")

    all_files = collect_files(root_dir, include_headers=include_headers)
    print(f"Found {len(all_files)} files to check. Starting compilation...")

    bugged = defaultdict(list)
    with tempfile.TemporaryDirectory(prefix="codeos-bugscan-") as out_dir:
        work = [(p, compiler, cflags, out_dir) for p in all_files]
        if jobs <= 1:
            results = [compile_one(w) for w in work]
        else:
            with Pool(processes=jobs) as pool:
                results = pool.map(compile_one, work)

    for ok, path, output in results:
        if not ok:
            bugged[path].append(output)

    print("\n===================================================")
    print(f"SCAN COMPLETE. Scanned {len(all_files)} files.")

    if not bugged:
        print("\nNo compilation errors found by standalone probe.")
        return 0

    print(f"\n{len(bugged)} file(s) reported compilation errors.")
    for file_path, errors in bugged.items():
        rel = os.path.relpath(file_path, root_dir)
        print(f"\n===================================================")
        print(f"FILE: {rel}")
        for i, error in enumerate(errors, start=1):
            print(f"--- ERROR #{i} ---")
            print(error)

    print("\n===================================================")
    print("Scan finished. Review the files above to fix the bugs.")
    return 1


def main(argv=None):
    parser = argparse.ArgumentParser(description="Standalone compile probe for CodeOS source files.")
    parser.add_argument("--root", default=os.path.dirname(os.path.abspath(__file__)),
                        help="Repository root to scan (default: script directory)")
    parser.add_argument("--compiler", default=DEFAULT_COMPILER,
                        help=f"Compiler to use (default: {DEFAULT_COMPILER})")
    parser.add_argument("--jobs", type=int, default=cpu_count(),
                        help="Parallel workers (default: CPU count)")
    parser.add_argument("--include-headers", action="store_true",
                        help="Also compile .h files as C headers (off by default; headers are usually not standalone)")
    parser.add_argument("--cflags", default="",
                        help="Extra compiler flags (space-separated)")
    args = parser.parse_args(argv)

    cflags = [f for f in args.cflags.split(" ") if f]
    jobs = max(1, args.jobs)
    return scan_repository_parallel(args.root, args.compiler, jobs, args.include_headers, cflags)


if __name__ == "__main__":
    sys.exit(main())
