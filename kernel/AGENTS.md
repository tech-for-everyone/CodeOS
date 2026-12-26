# CodeOS AGENTS.md
# CodeOS rule: no fake implementations, no broken builds, no pretending.
Guidance for humans and coding agents working on this tree.

## Goals
- Make CodeOS feel like a daily-driver hobby OS
- Android / Linux app support (containers + Zircon)
- Keep the desktop approachable and polished

## Layout notes
- **Canonical panel apps** live in `pkgs/core/panels/src/` — the kernel Makefile
  compiles those, not the older copies under `kernel/kernel/`.
- Userspace programs are built from `pkgs/core/<name>/src/` via
  `kernel/userspace/Makefile`, then embedded with `scripts/gen_initramfs.py`.
- Kernel-injected packages use a `pkgs/core/<name>/src/KERN` marker. The
  graphics stack lives in `pkgs/core/graphics/` and is compiled into the
  kernel automatically.
- OpenWeb's HTTP backend and HTML renderer are Rust when the target for the selected architecture is available (`x86_64-unknown-none` or `aarch64-unknown-none`): `kernel/kernel/rust_ow/`; without it `kernel/rust_fallback.c` supplies the same ABI on x86_64. The renderer writes the C-owned grid globals in `qt6/panels/ow_html.{c,h}` (see the OpenWeb section below).
- **Zircon OS** (`Zircon/`) is a standalone mobile/desktop OS built on the CodeOS kernel.
  It has its own init process (`zircon_init.c`), compositor (`zircond`), and bootable ISO.
  Build: `make -C Zircon all && make -C Zircon iso`.
  Zircon uses `kernel/kernel/windows.h` for `window_t`, `kernel/kernel/gui/` for GUI types,
  and `kernel/kernel/sys/` for kernel IPC syscalls.

## Build
```sh
make -C kernel all
make -C kernel codeos-1.0.iso
make -C kernel run-iso
```

Host needs `clang`/`clang++` (compiler for the kernel, the userspace programs
and the Qt panels), host `g++` for the libstdc++ headers clang++ parses,
`xorriso`, `python3`, and QEMU for run targets. `cargo` plus the target matching
the kernel architecture is optional: `x86_64-unknown-none` for x86_64 images,
`aarch64-unknown-none` for arm64 images. Nightly rustup on an aarch64 host is
supported; the Makefile discovers `rustc`/`cargo` from PATH (or `~/.cargo/bin`)
and computes per-target rustflags. Without the target the x86_64 kernel links
`rust_fallback.c` instead (see OpenWeb below). `make rust-target-check` builds
both crates for both triples. The linkers are
preferred but optional: the userspace and Zircon binaries use `ld.lld` and the
final kernel link uses `x86_64-elf-ld` (`ld.lld` cannot relax the prebuilt Qt
archives' local-dynamic TLS, so the kernel links with GNU ld), and each falls
back to `ld.lld` from PATH or the rustup sysroot before considering the host
GNU `ld` -- a bare host `ld` cannot emit x86_64 ELF on aarch64.  The Makefiles
discover this via `scripts/find_x86_64_ld.sh`, so `make LD=...` still overrides.
`x86_64-elf-gcc`/`g++` are only needed to rebuild Qt6 from source
(`make qt6-all`) or the optional SDL3 demos.

## `string.c`: the `rep` string asm must declare its operands read-write
- The kernel image is built with `clang`/`clang++`. The first all-clang build
  page-faulted during HTTPS provider init:
  `https[ossl]: RAND_bytes=0 first=00` then
  `!!! PF at RIP=0xffffffff8106e0bb CR2=0x1300000002`.
  The faulting instruction is `OPENSSL_sk_dup+59` (`mov (%r12),%rax`), i.e. a
  heap pointer inside a *valid* object was garbage. Chain:
  `OPENSSL_sk_dup` <- `alg_copy` <- `sa_doall` <- `ossl_method_store_do_all` <-
  `evp_generic_do_all` <- `EVP_KEYMGMT_do_all_provided`.
- **Root cause: `memcpy` in `kernel/kernel/string.c` returned `dst + n` under
  clang.** The `rep movsb` block declared `%rdi`/`%rsi`/`%rcx` as *inputs*
  (`"S"(src), "D"(dst), "c"(n)`). `rep movsb` advances them, so the compiler is
  entitled to assume they come out unchanged -- and clang duly kept the
  destination in `%rdi` and returned it: `rep movsb; mov %rdi,%rax`. GCC only
  got it right by accident, staging the destination through `%rax` first, which
  is why the defect stayed invisible while GCC was the only compiler building
  this file. Fixed by making the operands read-write (`"+D"/"+S"/"+c"`) over
  private asm-owned temporaries, so the documented `dst` return is preserved
  explicitly. `memset` and `memmove` had the same contract bug, same fix.
- **Nothing in this tree consumes those return values** (`grep` over `kernel/`,
  `pkgs/`, `qt6/`, `include/`, `src/` finds no `= memcpy(` / `= memset(`), but the
  **prebuilt** `libcrypto.a` / `libQt6Core.a` linked into the image do. A wrong
  return value is therefore invisible in-tree and surfaces only as corruption
  inside third-party code. Treat these three return values as load-bearing.
- **Proof, not inference.** Reverting *only* the `memcpy` operand constraints
  (leaving the `memset`/`memmove`/formatter fixes in place) brings back the
  *identical* fault: same RIP `0xffffffff8106e0bb`, same CR2 `0x1300000002`.
  With the fix the kernel walks past the old crash point
  (`https[ossl]: CA store ready (16 roots, 0 skipped)`) to `HTTPSBOOT: done`
  and `root#`. A host-side differential harness (both objects' globals renamed
  `c_*`/`g_*` and linked into one freestanding binary) reports **45,686 checks,
  0 differences** on the fixed source, and **2,088 failures, all `memcpy`**, when
  the clang side is rebuilt from the pre-fix source. The harness's own bugs are
  worth remembering too: forwarding a `__builtin_va_list` *as a variadic
  argument* makes the callee's first `va_arg` yield the pointer itself, which
  looks exactly like a compiler bug.
- Two **pre-existing** `string.c` bugs surfaced by that harness and were fixed:
  the `%d`/`%u`/`%x`/`%X` digit-drain loops never decremented `ti` (`else n++;`),
  so `snprintf(buf, 0, "%d", x)` looped forever; and the `%s` branch hoisted
  `int space = size - n` above the per-character loop, letting `%<width>s` write
  past the end of the buffer. Return values are unchanged by both fixes.
- `syscall.c`'s `copy_from_user` / `copy_to_user` had the same input-only
  `rep movsb` UB and now use the same read-write form. They discard the result,
  but the constraint contract was still wrong.
- `memset` now returns `ptr`, which is a **behaviour change** relative to the
  old GCC build (that returned `ptr + n`). The prebuilt `libcrypto.a` reaches
  `memset` through a function-pointer table -- `memset_func` is a local data
  symbol in every member of that archive, holding our `memset`'s address -- so
  those calls are invisible to `objdump | grep 'call <memset>'` (which finds
  zero call sites even though the pointer table is used).

## Jengine (`src/jengine.c`) — one source, two consumers, freestanding wins
- `jengine.c` is compiled into **both** the host test (`make jengine-check`, real libc) and the kernel (`SRC_C += ../src/jengine.c`, `clang -ffreestanding -nostdlib -nodefaultlibs`). The kernel toolchain has **no libc headers at all** — `#include <stdlib.h>` is a fatal error, not a warning. So this file may not use `malloc`/`calloc`/`free`, `strdup`, `strcmp`/`strlen`, or `isalpha`/`isdigit`; it defines its own. The stricter of the two consumers sets the rule, and the host build cannot be allowed to drift into using libc.
- Verify **both**, not just the host. The kernel-side check is
  `clang -ffreestanding -nostdlib -nodefaultlibs -Wall -Wextra -Werror -Iinclude -c src/jengine.c`.
  Afterwards `nm -u` the object: the only permitted undefined symbol is `memcpy`, which the kernel provides in `kernel/kernel/string.c` (linked as `kernel/string.o`). Anything else means a libc call crept in.
- The interpreter is fixed-size by necessity, not by preference: static scope/function tables and fixed name slots, with recursion capped at `JENGINE_MAX_DEPTH`. That is *why* values are `int64_t` only — there is no allocator, so `jengine_value.str_val` stays unused for API compatibility rather than being filled.
- `jengine_eval()` **resets interpreter state on entry**, so every evaluation is independent. This is deliberate: `jengine_init()` is called once at panel init and the calculator then evaluates every keystroke against the same engine, so leaking `let x = 5` into the next query would be a bug, not a feature.
- **jengine is currently dead code inside the kernel image.** `jengine.o` is on the link line and links cleanly, but nothing in the kernel references `jengine_eval` — the callers (`pkgs/core/panels/src/panels.cpp`, `pkgs/core/panels/src/calc.c`, `kernel/kernel/codeos_litehtml.cpp`) are *not* among the linked objects, so `--gc-sections` discards the whole thing. `x86_64-elf-nm codeos-1-kernel.bin | grep -c jengine` returns 0. Its only live consumer is the host test binary. A change here is therefore build-verified but **not** runtime-verified inside the OS; do not claim the OS runs scripts until one of those callers is actually built in.


## The pre-baked `disk.img` (shipped on the ISO, **not** self-mounting)
- `kernel/disk.img` is **built, populated and shipped on the ISO** at `/disk.img`, and `codeos-1.0.iso` depends on it, so one `make` produces both and the ISO carries the exact image the OS was tested against.
- **The copy on the ISO is inert weight — the kernel cannot mount it.** Booting `codeos-1.0.iso` on its own logs `storage: no block device found`. There is no ISO9660, El Torito or loop device anywhere in the tree, and `part_init()` only ever reads real block devices (`block_read_sectors(0, …)`), so a file inside the ISO's own filesystem is not a disk as far as the kernel is concerned. The host must attach it, which every `run-iso*` target does with `-drive file=$(LIVE_DISK_IMG),format=raw,if=ide`. Do not describe the ISO as self-contained: it *carries* the disk, and attaching it is the host's job. Real self-containment needs an ISO9660 reader plus a loop block device — a driver, not a Makefile change.
- Population uses **`mke2fs -d <dir>`**, which builds the ext2 filesystem straight from a directory tree. That replaces the old `losetup` + `mount` population, which needs root — and root is not available in the build environment. The source tree is `kernel/disk/` (`etc/hostname`, `scripts/*.script`).
- The image is **partitioned**: `parted` writes an MBR and the filesystem goes in at sector 2048 (1 MiB) as a type `0x83` Linux partition. That type is not cosmetic — `main.c` PHASE 7 only mounts partitions where `p.type == 0x83`, trying `codefs_mount()` first and falling back to `ext2_mount()`.
- **On success, `main.c` immediately runs `/scripts/test1.script` and `/scripts/complex.script` off the mounted volume.** Those two paths are hardcoded there, so the image must ship them or the mount succeeds and then silently finds nothing. The `disk-img-populate` legacy target is where this came from; it was already broken (it `cp`s `/tmp/test_hello`, which does not exist, and builds `complex.script` with `echo '...\n...'`, which writes literal `\n` because POSIX `echo` does not expand escapes).
- **`script_run_file()` needed an ext2 fallback to make any of this work**, and its absence was invisible until boot. It read through `fs_get_info()`/`fs_read()` only — the in-memory node table that `initramfs_populate()` alone fills. `ext2.c` never touches that table and `vfs.c` has no dispatch to it, so the boot-time scripts failed on every mount. It now tries `fs.c` then `ext2_read_file_path()`, which is the same order `sys_open()` already used. The shell's own `cat` still has the gap, which is why `els`/`ecat` exist as separate ext2-aware builtins. Note the call also happens *before* `fs_init()`, which `memset`s the whole node table; that ordering is still wrong on its own terms but is harmless here only because the ext2 path does not go through `fs.c`.
- **csl has no comment syntax at all** — `script.c:191` maps `/` straight to `TOK_SLASH` (division) and there is no `#` case either. A `//` comment in a `.script` file lexes as division plus identifiers and the parse fails **silently**: the build is green, `mke2fs -d` copies the text faithfully, and `debugfs -R "cat"` returns it byte for byte. Every static check passes on a script that cannot run. Keep the explanation in the commit message, not in the file.
- `disk.img` and `disk.img-legacy` are **two different images on purpose**: the pre-baked populated one, and an empty ext2 for the manual `losetup` targets. They must never share a variable — the legacy block once wrote `$(DISK_IMG) = disk.img`, so building *any* legacy target (`disk-img-format`, `disk-img-populate`, and every `run`/`run-disk`/`run-full`/`run-gpu`/`run-sb` target, which all depend on `disk.img-legacy`) overwrote the populated image with an empty one. Likewise the two size variables are `LIVE_DISK_SIZE_M` and `LEGACY_DISK_SIZE_M`, not both `DISK_SIZE_M`: `?=` only assigns when unset, so a shared name silently gave the legacy image the live one's size.
- **Verify the contents without root.** There is no `sudo`, so `mount` is unavailable; use `debugfs` against the extracted partition:
  ```sh
  dd if=kernel/disk.img of=/tmp/part.img bs=512 skip=2048 status=none
  debugfs -R "ls -l /bin" /tmp/part.img          # expect exactly len(USER_PROGS) files
  debugfs -R "cat /scripts/complex.script" /tmp/part.img
  debugfs -R "dump /bin/shell /tmp/s" /tmp/part.img && cmp /tmp/s kernel/userspace/shell
  ```
  A successful `make disk.img` is **not** evidence the filesystem was populated — a silent `cp` failure inside the recipe still exits 0. Count `/bin` against `USER_PROGS` and `cmp` a dumped binary against its source; both are cheap and catch it. To check what actually shipped inside the ISO, `xorriso -osirrox on -indev kernel/codeos-1.0.iso -extract /disk.img /tmp/from-iso.img`.
- **All of the above is still not a boot test, and two real defects got past every one of those checks.** Only the serial log settles it. Attach the disk explicitly — the ISO's own copy is not used (see above) — and assert on the marker lines:
  ```sh
  qemu-system-x86_64 -machine pc -m 1G -smp 2 -vga none -nographic -monitor none \
      -boot order=d -cdrom kernel/codeos-1.0.iso \
      -drive file=kernel/disk.img,format=raw,if=ide -no-reboot 2>&1 \
    | sed -e 's/\x1b\[[0-9;]*[A-Za-z]//g' > /tmp/boot.log
  ```
  Expect `block: ATA disk detected (129 MB, …)`, then the two scripts' own output. `codefs: bad magic … / codefs: mount failed` is **expected and harmless** on an ext2 volume — that is the fallback branch being taken, not a second fault. `script: cannot open …` is the real failure. Use `-machine pc -vga none`, not `q35` alone: without `-vga none` the kernel initialises VBE and goes graphical, and the serial log goes quiet before the storage phase.
- **Assert the fix as a pair, and re-run the revert.** Both defects here were "it is green and it is still broken", so a single passing boot proves little. Stash the change, rebuild the kernel *and* the ISO, and confirm the marker lines revert to the failure text; only then is the assertion known to be sensitive. Reverting `script.c` brings back `script: cannot open '/scripts/test1.script'` verbatim, which is what makes the passing log trustworthy.
- Only ship files something reads. The image used to write `/etc/shell.conf`, `/etc/term.conf` and `/etc/codeos.conf`; no code in the tree reads any of them, and the sources for the first two do not exist. The real convention is `/etc/hostname` (read by `zircon-info`), `/etc/users.conf`, `/etc/wifi.conf` and `/etc/locale.conf` (written by `installer_qt.c`).

## Installation and lifecycle (`./codeos`)
- **`./codeos` is the supported entry point**, not the individual scripts. It resolves layered configuration (CLI flag > `CODEOS_*` environment > `codeos.toml` > profile) and drives `status`, `welcome`, `doctor`, `config`, `build`, `run`, `install`, `check` and `setup`. The built-in profiles are `desktop`, `minimal`, `developer`, `server` and `custom` (`custom` must set every key). `./codeos config --show` prints effective values; `codeos.toml.example` documents the advanced keys.
- **`scripts/install-codesos.sh` only writes images and devices.** It reads `CODEOS_DATA`, `CODEOS_BOOT_MB`, `CODEOS_BOOT_TIMEOUT`, `CODEOS_SERIAL`, `CODEOS_HOSTNAME`, `CODEOS_LOCALE` and `CODEOS_VERIFY`; `./codeos` sets those from resolved configuration, so both entry points agree. `make -C kernel install-image` is the low-level fixed-size path and defaults to 512 MiB.
- **The data partition is an optional second MBR `0x83` volume** (ext2, after the FAT32 boot partition). It carries `/etc/hostname` and `/etc/locale.conf` and is seeded from `kernel/disk/`; the kernel mounts the first `0x83` partition it finds, so it is the writable layer for a persistent install. It is on by default for `desktop`/`developer`/`server` and off for `minimal`; disable it with `--no-data` or `install.data = false`.
- **QEMU storage needs `-machine pc`** (or another machine with an IDE controller). On `q35` the kernel logs `storage: no block device found` because the ATA driver never sees the drive, so there is no writable layer and every disk assertion fails. `run.sh` and the kernel Makefile `QEMU_BASE` pin `-machine pc`.

## Todo
1. Moss-style CCP fetch/sync — stone.index metadata, `fetch fetch`, `sync -u` (in progress)
2. Improve kernel quality (memory, sched, syscalls, drivers)
3. Docker-like containers for apps
4. Improve OpenWeb
5. GUI polish (Big Sur / ThormiumOS direction)
6. Consistent SVG / icon pipeline
7. Drop stale duplicates under `kernel/kernel/` once panels are sole source of truth

## VM / app-compat stack (done)
- ncvm: the in-guest VM backend at `pkgs/core/ncvm/src/ncvm.c` (kernel-syscall only, same wire protocol as crosvm-launcher). `/bin/ncvm` daemon polls `/tmp/crosvm-cmds/`, translates crosvm-style command lines to ncvm/QEMU args and execs the ncvm VMM (default `/usr/bin/ncvm-x86_64`, env `NCVM_BIN`; not rootfs-embedded — provide beside the guest on disk.img/9p). `ncvm list|info|start|stop|pause|resume` drives VMs via the same files; `ncvm --selftest` is a boot-time smoke test. Wired into userspace `CORE_PROGS`/`PROGRAMS` + kernel `USER_PROGS`. A boot-time self-test (`kernel/kernel/ncvm_probe.c`, launched from `main.c` like `compat_probe`) loads and runs `/bin/ncvm --selftest` and prints `NCVM: done status=0` on success, or `NCVM: FAIL selftest exited N` on assertion failure.
- ncvm (host side): `ncvm/` at the CodeOS root is CodeOS's own QEMU 10.2.4 fork — builds `ncvm/bin/ncvm-x86_64`, `ncvm/bin/ncvm-aarch64`, `ncvm/bin/ncvm` runner (`make ncvm`; runtime preset: q35, std VGA + EDID, EHCI + tablet/kbd, e1000 hostfwd 7070→80/2222→22, KVM or TCG, ramfb display + auto arm64 kernel for `-a`).
- crosvm: launcher at `pkgs/core/crosvm-launcher/src/` (kernel-syscall only: SHM, FORK/EXECVE/WAIT, READDIR over `/tmp/crosvm-cmds/{name}.cmd|.ctl|.pid`). Wired into userspace `CORE_PROGS` + kernel `USER_PROGS`.
- VM control: `SYSCALL_VM` (52) + `VM_CMD_*` in `kernel/kernel/syscall.c`; `vm_manager_init()` called from `main.c`. Shell commands: `vm list|info|start|stop|pause|resume|run`.
- Linux compat: `linux_syscall_handler` routed via personality; added KILL(62), TGKILL(234), GETPPID(64), GETEUID/GETEGID(107/108), SETUID/SETGID(105/106), SIGALTSTACK(131), CLONE(56), READLINKAT(267), NEWFSTATAT(262). `linux-runner` sets PERSONALITY_LINUX then execve.
- Process signals: `proc_kill()` (SIGTERM/SIGKILL→zombie+wake parent, SIGSTOP/SIGCONT), `SYSCALL_KILL` (51).
- Android: `android-apps` program (list/containers/launch) in `pkgs/core/android-apps/src/`; container exec syscall fixed (argv now via a4=r10); `android-container` exposes props/binder/ashmem.

## process_t: fork(), and why the kernel half must be shared (not COW'd)
- **Two schedulers, and only one of them works.** `thread_t` (kernel threads, own stacks, `sched.c`) is a real preemptive scheduler. `process_t` (userspace address spaces) has no scheduler at all: `current_process` was assigned in exactly one live place — `proc_create()`, and only when no process was current — and `sched_switch_to_process()` had **zero callers**. `SYSCALL_FORK` builds a `process_t` and returns its pid; nothing can make the child run. So `fork()` returning a pid is not evidence `fork()` works.
- **`fork()` also reset the machine, and the cause is worth remembering.** The COW clone walked *all* 512 PML4 entries and copy-on-wrote the kernel half like user pages:
  ```c
  old_pt[l] = (old_pt[l] & ~PAGE_WRITE) | PAGE_COW;   /* the LIVE parent's tables */
  ```
  For the kernel half those are the tables the CPU is using at that instant — `0xffffffff80000000` (the kernel image) is `PML4[256] -> PDPT[0] -> PD[0] -> PT[0]`. So `fork()` cleared `PAGE_WRITE` on the **running kernel's own code and data**, the next write faulted, and the fault handler's stack was in that same read-only memory: double fault into triple fault. The signature is a **silent reset with zero `PF at RIP` lines** on the serial port, and `qemu ... -no-reboot` exiting **0** (a reset), not 124 (a timeout). Kernel mappings must never be COW'd: the child now gets `new_pml4[i] = old_pml4[i]` for `i >= (phys_to_virt_base >> 39) & 0x1FF`, which also matches what `vmm_kernel_pml4()` already assumes.
- **Sharing that half obliges the reaper to skip it.** `proc_wait()`'s teardown walks and frees every present PML4 entry of the dead child. Left alone it would free the *shared* kernel page tables out from under the running kernel. It must stop at `kernel_half`. Any future "free the child's address space" code has the same obligation — free the user half, share the kernel half, and never free a table you did not allocate.
- **How to localise a silent reset.** Instrument `proc_fork()` and read the *last* trace, not the fault message — there is no fault message. Per-`i`/`j` granularity is the useful level; per-page-`k` produced 8703 lines and told you nothing. The evidence that pinned it: it completed `PML4[0..255]` and died entering `i=256 j=1`, with 209941 pages still free (ruling out PMM exhaustion), and the huge-page traces started at `pd[256][0][1]` — so `k=0`, the kernel image, had gone through the 4KB path untraced.
- **Two hypotheses that testing killed, do not reintroduce.** (1) *PMM exhaustion* — `free=209941` at the crash. (2) *The physical/virtual confusion in `proc_fork`* is real but **accidentally harmless**: `process_t::pml4` is a physical address (`vmm_current_pml4()` is `read_page_table_base()`, and `vmm_switch_pml4()` writes its argument straight into CR3), and so is `pmm_alloc_page()` (`page_to_addr()` is `page << PAGE_SHIFT`), yet the code dereferences both directly *and* wraps them in `phys_to_virt()`. That works only because the low ~1GB is identity-mapped (`phys_to_virt_base = 0xFFFF800000000000`, so `phys_to_virt(0x374000) = 0xFFFF8000400374000`). It read as a crash cause and was not one. It is still wrong to rely on: `proc_wait()` also derefs `child->pml4[pt]` raw and calls `virt_to_phys()` on a CR3 value.
- **Booting Zircon to test any of this needs a framebuffer.** `main.c` gates the launch on `if (boot_zircon_init[0] && has_fb)`, so `-vga none` silently skips Zircon init entirely and drops you into the CodeOS shell at `root#` — which looks like a Zircon failure and is not one. Use `-vga std -display none -serial stdio`. Also note `PML4_SHIFT` is private to `vmm.c`; there is no shared header constant for it.
- **This is history: `fork()` does run its child now.** When this was written the child was created and never ran, because no `process_t` scheduler existed. There is one now — the *thread* is the scheduler (`sched_create_thread_proc()` gives the child a thread of its own and `proc_resume_child()` resumes it in the child's context) — so a forked child runs, execs and exits, and the parent can wait for it. The userspace shell was written against the old world and still claimed it could not run external commands; it can, and it does now (see "Running external programs" below). Syscalls are the LSTAR `syscall` instruction, not `int 0x80`, and `syscall_entry` switches to a single **global** `syscall_kernel_rsp`, so all processes share one syscall stack — a switch has to swap that global, which is why `process_t` now carries `kstack_top`.

## ncvm: host test harness (`pkgs/core/ncvm/tests/`)
- `make ncvm-check` (also wired into `make check`) builds a host test binary by compiling the **real** `ncvm.c` with `main` renamed (`#define main ncvm_main`), including it from `ncvm_test.c`, and shadowing `kernel/userspace/include/unistd.h` with `codeos_shim.h` which maps every syscall onto POSIX.
- The shim models the **contract, not convenience**: CodeOS open flags are the Linux values (O_WRONLY=1, O_RDWR=2, O_CREAT=0x40, O_TRUNC=0x200), so they pass straight to POSIX `open()` — a missing `O_CREAT` fails in the harness exactly as in the guest. This is how the `write_file` bug (discarding the fd, calling stdout-only `sys_write`) was visible in the host tests.
- `sys_readdir` contract in the shim matches what both callers already assumed (NUL-packed names, byte count returned). Only two consumers exist: `ncvm.c` (3 sites) and `crosvm-launcher.c` (1 site).
- Lifecycle tests fork real children: one traps signals (the VMM stand-in), one deliberately does not (the supervisor stand-in). Signalling the wrong one is visible as a missing marker line and a dead supervisor. pause/resume are asserted through `/proc/<pid>/stat` ('T' vs 'S'), because SIGSTOP cannot be caught and a non-traced child produces no "continued" wait report on Linux.
- **Negative controls are mandatory.** The lifecycle tests were validated by reverting only the signal target to the supervisor pid and confirming 4 of 113 checks fail. The readdir test planted its sentinel *outside* `CMD_DIR` (`CMD_DIR/../victim.cmd`), so a traversal bug would reach it — not inside where `..` cannot escape.
- Run: `make ncvm-check` (also part of `make check`).

## ncvm: sys_readdir contract (kernel + userspace)
- **Contract**: the buffer is filled with NUL-separated entry names, packed (no fixed-stride padding). `max_bytes` is the byte capacity of the caller's buffer. The return value is the number of bytes written (i.e. the caller's loop bound), or <= 0 on error.
- Previously `sys_readdir` copied a fixed-stride `names[count][FS_NAME_MAX]` array and returned the *entry count*. Every caller treated that count as a byte length, so a directory of 10 files reported 10 and the caller walked 10 bytes of a 320-byte buffer — only the first ~4 entries were seen and the padding was uninitialised stack. `crosvm-launcher.c:300` even had a comment asserting the opposite of the truth.
- Fixed by delegating to `fs_dir_list()` (the single canonical lister already used by `vm_manager.c`), which writes packed NUL-separated names. `kernel/userspace/include/unistd.h` updated with a doc comment stating the contract. Both live consumers (`ncvm.c` and `crosvm-launcher.c`) already walked the buffer the packed way; the kernel now honours it.
- End-to-end verification: `ncvm --selftest` plants 8 known names in `CMD_DIR`, requires all 8 back intact, asserts the byte count equals the packed length, and confirms the walk lands on the end without reading past it. Boot evidence:
```
ncvm: selftest readdir 8 of 8 planted names in 65 bytes
ncvm: selftest [ok  ] sys_readdir returns every name whole, not just the first few
ncvm: selftest [ok  ] the listing is packed NUL-separated names, not fixed-stride records
```

## Task security levels (systemm is the authority)
- Every task carries a level, ordered by privilege. **A task may act on anything at or below its own level, never above** — the ordering *is* the permission model, there is no separate ACL:
  - `0` container — containerized env, potentially dangerous
  - `1` os — run by the actual OS, still high security
  - `2` user — most programs; hyperde → systemm → kernel
  - `3` kernel — kernel apps: apphost (X11/window protocol), zircon, container initializers
- `kernel/kernel/systemm.{c,h}` is the **single authority**. It answers with the level as a plain number (`systemm_level_of()` → 0..3, or -1 for no such task) and enforces the rule (`systemm_may_act()`, `systemm_kill()`, `systemm_set_level()`). The `systemm task` shell builtin calls into it rather than deciding for itself, and the three kill syscalls (KILL 62, TGKILL 234, `SYSCALL_KILL` 51) funnel through one `gated_kill()` in `syscall.c`. **Enforcement is in the syscall path, not the builtin** — before that, a program could call `kill(2)` and skip the check entirely. `proc_can_interfere()` was deleted for being a second copy of the rule; do not add another.
- The caller's level comes from `current_process`, never from a syscall argument, so it cannot be forged. That is only sound because of a scheduler invariant: `sched_timer_tick()` clears `current_process` only in a branch that already requires `need_resched`, and `isr_dispatch_c()` acts on `need_resched` by `sched_yield()`ing before returning to user mode. Break that and `systemm_caller_level()` returns -1 and everything denies (fail-closed).
- Refusals are `-EPERM`, a missing pid is `-ESRCH` — different answers, because a caller may act on them differently. `proc_get_level()` returns `LEVEL_KERNEL` for an unreachable pid so a nonexistent target can never be mistaken for a low-privilege one that is free to kill.
- Seed levels: a **container initializer** (`container_start()`) is `LEVEL_KERNEL`; the **apps inside it** (`container_exec()`) are `LEVEL_CONTAINER` whatever asked. The initializer is the trusted part that sets up namespaces/cgroup/uid mapping and launches the untrusted payload. `container_exec()` also demotes to `LEVEL_CONTAINER` on the `host_mode` branch, where `proc_exec()` reuses the caller's `process_t` — without that, a level-2 user could ask to run inside a container, keep level 2, and signal level-2 *host* processes from in there.
- `systemm task list|info|level|set|kill|run`; `task level <pid>` prints just the number for scripting. `ps` shows levels. `proc_list()` lives in `systemm.c` because `process.c` is the layer below and cannot call back up, so the level-name table could not otherwise be shared.
- Test with `/bin/leveltest` (`pkgs/core/leveltest/`), which calls `sys_kill(pid, 0)` the way any program would — signal 0 does the permission check and delivers nothing. `leveltest --into <id> <path>` re-execs through the container-exec syscall, which is the only way to reach the `host_mode` branch.
 - **Level-gating audit (2026-09):** previously only `gated_kill()` enforced the model. Added `level_gate(LEVEL_KERNEL)` in `syscall.c` for all container/VM state-changing syscalls: `SYSCALL_CONTAINER_CREATE|START|DESTROY`, `VM_CMD_CREATE|START|STOP|DESTROY|PAUSE|RESUME`, `VM_CMD_CONTAINER_START|STOP`. `level_gate` returns `-LINUX_EPERM` if the caller's level is below `required_level`; a caller with no `process_t` (kernel context — waydroid, android session, VM boot) keeps full authority. All container/VM ops now require `LEVEL_KERNEL`. **Verified at runtime**, not just built: `/bin/leveltest --gate <name>` at level 2 returns -1 with no container created, while with `level_gate` neutered the same run returns container id 1. See the traps below before writing another test here.
 - **`level_gate` only guards the syscall path, and that is by design — but know it.** The shell's `appvm`/`container` builtins call `container_create()` and friends *directly* (`shell.c:2368` and following), so they never reach the dispatcher and are not gated. That is why the level-2 shell can still build containers, and why it is the right **control** for the gate test: same binary, same image, same moment, the only variable being syscall-vs-direct.
 - **A level-3 process cannot be obtained from the shell, so don't try to use one as a control.** `shell_level` is `LEVEL_USER`, and `systemm task run --level 3` is refused with "level 2 (user) may not start a task at level 3 (kernel)". That refusal is the anti-escalation rule working correctly.
 - **`sys_container_list()` is useless for checking whether a container was *created*.** It calls `container_list()`, which returns only `CONTAINER_RUNNING` entries, so a created-but-never-started container is invisible by design. A test that creates a container and then looks for it by name reports "absent" even when creation plainly succeeded — which is how the first version of the `--gate` check managed to report "REFUSED" against a completely disabled gate. Use the return value: `container_create()` returns the new id on success, and there is no other way to get a positive one.
 - **A negative result is not proof of a refusal.** `-1` is also what "already exists", "no slots available" and "unknown image" return, so a lone -1 is equally consistent with a wide-open gate and a broken image path. Pair every such assertion with the builtin control.
- **Dropping into user mode needs a *named* return leaf, never a C return address and never a private syscall stack.** `user_mode_enter()` records `(%rsp)` as the return target unless `user_mode_set_return()` named a leaf, and `user_mode_force_return()` is a bare `jmp` to it. Both container entry points are execs (`proc_exec()` replaced the process's program), so the syscall or builtin that asked is never resumed:
  - Kernel-context callers (`appvm run`/`appvm exec` from the shell) have a **live** C frame, so the leaf returns into it and the shell carries on. `container_exec_done` handles this by just calling `shell_exec_done()`.
  - The container-exec **syscall** caller is a real process whose frame is **dead**. Returning into it popped a return address off a stack that had already been freed and faulted — user mode, `cs=0x23`, a garbage RIP. The leaf instead does `user_mode_restore()` + `user_mode_force_return()`, which unwinds exactly one exec level onto the enclosing (still-live) shell frame. `user_mode_restore()` only restores *globals*; it does not touch the live `%rsp`, so the unwind has to go through `user_mode_force_return()`.
  - `syscall_kernel_rsp` must point at the process's own `syscall_stack_top` (sized `SYSCALL_STACK_SIZE` by `alloc_syscall_stack()`), like `SYSCALL_EXECVE` does. It used to be a private `pmm_alloc_page()` — one 4 KiB page, which `umode_entry.S` already documents as overflowing into adjacent user pages — and it was freed on the way out while the live trapframe still stood on it, and leaked outright in the kernel-context branch that returned before the free.
  - The unwind flag must be captured **before** the `proc_create` branch, which reassigns the local and would make the test unconditionally true — which sends the leaf to a stale `user_mode_return_rip` (observed as a jump to address `0x3`).
- `user_wm_release()` has exactly one caller, in the container-exec leaf. It used to sit on the abandoned return path, so the android window bridge was never actually released; it now runs in the leaf before the unwind.

## Waydroid (Android on the desktop, kernel shell builtin)
- `waydroid` is a kernel shell builtin (`cmd_waydroid` in `kernel/kernel/waydroid.c`). Flows: `waydroid init` (idempotent — the `android-stock` image ships complete at boot, including `build.prop` and all 10 apps under `<image>/system/app/<name>/<name>`); `session start|stop|pause|resume` drives the appvm container; `app list|launch <app>`; `shell` runs `/bin/sh` in the guest; `status` reports image/root/session/gui.
- Apps are userspace ELFs in `pkgs/core/<name>/src/`, built into `/bin/android-*` via `kernel/userspace/Makefile` (`ANDROID_PROGS` + `LIB_ANDROID` = `lib/android_ui.o`) and embedded by `gen_initramfs.py`; the `android-stock` image is populated at boot from those ELFs by `rootfs_seed_android_stock()` (`kernel/kernel/rootfs.c`), and apps are launched inside the container via `container_exec(id, "/system/app/<name>/<name>")`. The app-name list is the single source of truth `rootfs_android_apps` in `rootfs.{c,h}` (shared by rootfs seed + waydroid UI).
- `appvm`/`container` shell commands work directly on the seeded image: `appvm images` enumerates `/containers/images/`, `appvm pull <debian-minimal|android-stock>` materializes an image, and `appvm run <image> <cmd...>` is docker-style — it activates the fresh container (`container_mark_running`) and execs the command directly (no entrypoint boot), then removes the temporary container on exit; `appvm run <image>` without a cmd boots the entrypoint and keeps the container running.
- **User-window bridge** (`kernel/kernel/user_wm.{c,h}`): maps WM-protocol messages on fd 3 (commands) / fd 4 (events) to LVGL desktop windows, with fds/events wired in `syscall.c` (READ/PWRITE hooks, `UW_FD_EVT=4`/`UW_FD_CMD=3`) and input/tick routed from the compositor thread in `lvgl_port.c`. `container_exec` calls `user_wm_setup/release` for `/system/app/*` paths; `main.c` arms the bridge via `user_wm_init()` when a framebuffer is present.
- **The kernel console and a client share ONE framebuffer, and the console wins by scrolling.** `fb_putchar()` scrolls the screen when the cursor reaches the bottom, and a scroll shifts the *whole* image up — including the client's UI, which the client painted once and will not repaint. So a kernel message was enough to punch a black band into the phone's home screen, and a busy kernel pushed the entire UI off the top: the Zircon home screen went black within a second of appearing. **The window buffer is the tell** — the framebuffer was scrolled while the client's buffer still held every pixel. The fix is ownership: `uw_console_to_serial()` detaches the console from the framebuffer (`kprintf_set_output(0, 0)`) when the first client window is created, so the log goes to the serial port, which is where a kernel log belongs. It has to happen in the *raw* branch of `user_wm_msg_in()`: in raw mode the window is created inline, so the `want_create` path in `uw_raw_tick()` never runs.
- **`lvgl_port_ready()` is always false, so the raw presenter is the only presenter.** `lvgl_port_init()` is called from `lvgl_wm_init()`, which is reached only from the `lvgl_port_ready()` branch of `user_wm_tick()` — a chicken-and-egg that can never open. Every window in both trees is therefore composited by `uw_raw_tick()`'s blit, not by LVGL. Do not reason about "the LVGL path" as if it were the live one.
- **A kprintf per event read is a flood, not a debug aid.** `user_wm_events_out()` used to print two lines per call, and the compositor polls it 60 times a second: 120 lines a second of serial output, and (before the console was detached) a scroll every half second. Debug tracing on a hot path is a *behavioural* change, not a cosmetic one.
- **The cursor's saved background goes stale when a client repaints.** The cursor saves the pixels under it so it can put them back when it moves; after a client paints, that copy is the *previous* screen, so moving the cursor restored the old image and left a black patch where the client had drawn. `fb_cursor_invalidate()` after the blit makes the next cursor render re-take it.
- When the bridge/desktop is absent (headless boot), apps self-report and fall back to console mode — this keeps `make -C kernel codeos-1.0.iso` + headless QEMU (`-vga none -nographic`) verification deterministic: `waydroid app launch android-calculator` boots the app and its console REPL evaluates expressions.
- Note: kernel `snprintf` has no `-` flag (right-align with the widest width instead) and `fs_resolve()` returns the node index — test with `>= 0`, never `== 0`.

## OpenWeb (litebrowser-style lightweight browser)
- Two Rust halves, one C contract: the **HTTP/tab backend** (`kernel/kernel/rust_ow/src/lib.rs`, built into `libow_http.a`) owns the tab array and fetching; the **HTML renderer** (`kernel/kernel/rust_ow/src/ow_render.rs`) is a direct Rust port of the old C `render_html()` and is exported as `ow_render_rs(const char *html, int len)`.
- The Rust halves are optional at build time. `kernel/Makefile` auto-detects the target for the selected architecture (`x86_64-unknown-none` or `aarch64-unknown-none`) through the active `rustc`; when it is missing (or `USE_RUST=0` is passed) the x86_64 image links `kernel/rust_fallback.c`, which supplies all 27 `ow_*`/`windowland_*`/`penrose_*` entry points in C. Browsing is reduced to a text notice and Windowland has no layout policy, but the frame pump still composites and paints chrome through `prs_compose_frame()` and the image builds and boots without cargo. `USE_RUST=1` restores the full backend when the target is installed. `make rust-fallback-check` (in `make check`) pins the fallback ABI and behaviour with reverted negative controls for tab accounting and frame presentation; `make rust-target-check` pins the two triple selections, architecture-gated rustflags and panic logger, with reverted controls; `make compositor-check` pins the bridge wiring (including the chrome stage) with its own negative control.
- The renderer writes the **C-owned output globals** declared in `qt6/panels/ow_html.h` (`ow_txt[512][120]`, `ow_txt_lines`, `ow_line_info`, `ow_links`, `ow_images`, `ow_forms`, `ow_form_fields`, `ow_page_title`, `ow_need_render`, …) through `extern static`, so the Qt frontend (`qt_panels_openweb.cpp`) and `openweb_core.c` are unchanged. `qt6/panels/ow_html.c` keeps only those globals, the parallel image workers + `ow_image_download()`, and the exported form API (`ow_field_set_value/toggle/at`, `ow_form_build_query`).
- The persistent **form edit cache** stays in C (identity keys name+type+form-action) because it is re-applied on every re-render; Rust calls the thin `ow_fv_restore(ow_form_field_t*, int)` / `ow_fv_store(const ow_form_field_t*, int)` bridges instead of duplicating the logic.
- `openweb_tab_t` in `pkgs/core/panels/src/ow_http.h` must mirror the trailing `_redirect_depth` field of the Rust `OpenwebTab` struct — without it the C and Rust `sizeof` differ and tab indexing past 0 is broken.
- **WebView-style navigation API** lives in the Rust core, so every frontend shares one history: per-tab back/forward stacks (`ow_go_back()`, `ow_go_forward()`, `can_go_back`/`can_go_forward` fields, filled from the stacks), `ow_stop_loading()` (best-effort — fetches are synchronous, so the flag is polled between redirect/retry iterations), and per-tab URL recording on `ow_navigate`/`ow_search`/`ow_navigate_post`/`ow_tab_new`. History is stored in `HIST_URL`/`HIST_LEN`/`HIST_POS` statics (32 entries × 256 bytes per tab) and shifted together with `TABS` in `ow_tab_close()`. This mirrors the webkit6 `WebView` API (`go_back`/`go_forward`/`reload`/`stop_loading`/`can_go_back`/`can_go_forward`/`estimated-load-progress`) so a future GTK4 or Zircon frontend can port the demo `WebView` browser directly; `openweb_core.c` exposes the same through `ow_core_back/forward/stop/can_go_*`, and the userspace tty app gets them as `sys_web_go_back/forward/stop` (`WEB_GO_BACK=11`, `WEB_GO_FORWARD=12`, `WEB_STOP_LOADING=13`).
- Note: the desktop Qt panel keeps its own per-tab C++ history (`m_hist`/`m_histPos`) for back/forward button state — it is a display layer on top of the same backend, not a second source of truth for the other frontends.
- **tty app single-key hotkeys need `TCSETS`, and `TCGETS` was broken for every app.** The serial input path is canonical by construction: `sys_read()`/`kernel_read()` on fd 0 spin on `serial_readchar()` until `\n`/`\r`, so the tty `openweb` app's `b`/`f`/`s` hotkeys could not fire until an Enter followed each one. `ioctl` now implements `TCSETS`/`TCSETSW`/`TCSETSF` (0x5402-4) alongside the existing `TCGETS`; clearing `ICANON` in `c_lflag` (offset 12 of the 44-byte x86-64 `struct termios`) makes both read paths return keystrokes as they arrive. `TCGETS` reports `ICANON` according to the mode actually in force so the usual `tcgetattr`→tweak→`tcsetattr` round trip works. Only `c_lflag`/`ICANON` is interpreted — the serial input path does no echoing and has no signal or flow-control handling, so `ECHO`/`ISIG` are accepted and ignored.
- **The tty mode is `process_t::tty_raw`, deliberately not a global.** fd 0 is shared by every process, so a global would let an app that exits in raw mode strand the shell in raw mode with no line buffering and no way to type a command. Per-process means the flag dies with the process; the app still restores on exit as hygiene. `cmd_exec` uses `proc_create()`, so the app gets its own `process_t` rather than sharing the shell's.
- **The console fds must bypass `FD_CHECK` in the `LINUX_IOCTL` case.** `fd_table` is only populated by `fd_alloc()` on the Linux-compat `open` path; `proc_create()` registers nothing, and `sys_read`/`sys_write` special-case fd 0-2 without consulting `fd_table`. Gating the ioctl on `FD_CHECK` therefore rejected the console for exactly the programs that want to set the terminal mode — `tcgetattr` returned `-EINVAL` and the app silently stayed in canonical mode. Accept fd 0/1/2 directly, as the read/write paths do.
- `ioctl` is a Linux-compat syscall, so it is only reachable under `PERSONALITY_LINUX`; setting that personality permanently would divert the app's CodeOS-native syscalls (including `SYSCALL_WEB`) into the Linux translation table and break them. `sys_ioctl_linux()` in `kernel/userspace/include/unistd.h` sets the personality for the one call and restores it, and the app calls only `tcgetattr`/`tcsetattr` from there. There is no syscall to read the personality back, so the restore assumes native `0` — correct for the openweb app, but a process that lives under `PERSONALITY_LINUX` (`linux-runner`, `crosvm-launcher`) must not use these helpers.
- URL entry and hotkeys are separated by *address state*, not a mode toggle: every action key in `handle_key()` is guarded by `g_url[0] == 0`, so once the first printable character lands in the address field, `h`/`t`/`p`/`b`/`r`/`s` are typed as URL text instead of firing hotkeys. Backspace to an empty field re-enables them. Keep that guard on any new single-key hotkey.
- Numbered links are followed with `1-9` then Enter. `ow_url_resolve()` in `pkgs/core/openweb/src/ow_url.h` joins a relative `href` to the page URL before calling `sys_web_navigate()` — the Rust backend's `ensure_scheme()` only recognises absolute URLs, so raw `/docs.html` would otherwise become `http:///docs.html`. On a page with no numbered links the same digits still switch tabs by number. `make openweb-check` runs the host-side join tests plus the PWA asset/ID contract in `scripts/openweb_ui_check.py`.
- Headless verification: `ow render <url>` (shell builtin in `shell.c`, weak-linked to `ow_core_navigate()` + `ow_core_dump_active()` in `openweb_core.c`) fetches the page with the Rust backend, renders with `ow_render_rs`, and dumps the text grid + links + fields to the console. `ow state` prints `can_go_back`/`can_go_forward`/`load_progress`, and `ow back`/`ow forward`/`ow stop` drive the navigation API from the shell — all pure getters or the same core calls the frontends make, so they need no network of their own. Host a page with `python3 -m http.server 8000 --bind 0.0.0.0`, then boot the ISO with `-vga none -nographic -monitor none -netdev user,id=net0 -device e1000,netdev=net0` and run `ow render http://10.0.2.2:8000/test.html`.
- **`cache_lookup`/`cache_store` must be given a NUL-bounded slice, never a whole buffer.** `CACHE_URL` is `[u8; OW_URL_MAX]`, and both functions probe `CACHE_URL[i][url.len()]` to confirm the stored key is NUL-terminated. Handing them `&final_url` (the full 512-byte array) made that index 512 — one past the end — and the `CACHE_URL[i][..].len() >= url.len()` guard written to catch it was a tautology (`512 >= 512`), so it caught nothing. With `panic = "abort"` and a silent `loop {}` panic handler the result was an unreported system-wide hang, not a crash. Both now reject `url.len() >= OW_URL_MAX` and are called with `&final_url[..strlen_u8(&final_url) + 1]`; the same slicing is applied in `ow_go_back`/`ow_go_forward`, where `buf_as_str()` UTF-8-validates the *whole* slice and so would otherwise read stale bytes past the NUL and silently misclassify a URL as a search query.
- A Rust panic here prints `OWPANIC: <file>:<line>` before spinning. The previous handler was a bare `loop {}`, which is indistinguishable from a hang or a wedged scheduler — always check for that line when OpenWeb stops responding. On x86_64 the panic logger writes COM1 with real port I/O (`in`/`out`), not a memory-mapped dereference of `0x3F8`, which faults with `CR2=0x3fd`; on aarch64 it writes the PL011 at `0x09000000`. Both paths are `#[cfg(target_arch = ...)]`-gated, because `out dx, al` is invalid on aarch64.
- The full CSS/`litehtml` layout engine is **not** wired up yet (the upstream `litebrowser-linux` `litehtml` submodule is empty); rendering is the text-grid engine above. `libow_http.a` has no Make prerequisites if the rule is left bare — `kernel/Makefile`'s `RUST_LIB` rule depends on `kernel/kernel/rust_ow/src/*.rs` + `Cargo.toml`.

## bas (`.ba` sources, optional sibling checkout)
- **bas** is a systems language (C-style syntax, Rust-inspired ownership, sum types, pattern matching, generics, traits). Its reference compiler is Rust and lowers to C, delegating machine-code generation to the host `cc`. It lives in its own repo, [`CodeOS-Comunity/bas`](https://github.com/CodeOS-Comunity/bas), **not** vendored here.
- CodeOS integrates it exactly like the OpenWeb checkout: an **optional sibling directory** (`../bas`, or `BAS_DIR=`), so `make -C kernel all` never depends on it. `pkgs/core/bas/` holds only the package `manifest.json` + a pointer README, and `bas` is listed in `pkg_repo_dev[]` (`kernel/kernel/pkg.c`) under category 2 (Development). The `Zircon` submodule carries its own `pkg_repo_dev[]` copy; it is not updated here.
- Targets in the root `Makefile`: `make bas` (cargo-build the compiler) and `make bas-check` (build + run the suite). `bas-check` is part of `make check` and **skips with a message when there is no checkout**; it does not fail the tree. The suite is `../bas/tests/run.sh`: it runs every `examples/*.ba` and requires `tests/errors/*.ba` to be rejected with a matching diagnostic (16 checks as of the `.ba` rename).
- **Sources use the `.ba` extension, not `.bas`.** The rename touched the example/error fixtures, `tests/run.sh`, `README.md`, `SPEC.md`, and the driver's debug artifact suffix (`.bas.c` → `.ba.c`). The language is still *called* bas; only the file extension changed.
- **The compiler still cannot run inside CodeOS, and that is unchanged.** It is a `std`-Rust program that shells out to `cc`, so there is no in-guest `/bin/bas`. What changed is the other direction: `emit-c` output *is* now pushed through the CodeOS userspace toolchain, so a `.ba` file compiles into a real CodeOS ELF on the host. That was a genuine port, and the three parts of it that were not obvious are below.

### bas cross-compilation (`--target codeos` / `--target zircon`)
- A target is a **description, not a compiler feature**: `<name>.target`, a text file of `key value` lines (`triple`, `cc`, `cflag`, `cdef`, `cinc`, `csrc`, `crt0`, `script`, `ldflag`), discovered via `--target-dir` / `$BAS_TARGET_DIR` / `./bas-targets`. `pkgs/core/bas/sdk/targets/{codeos,zircon}.target` are the two that ship. Keeping them as data is what stops bas from hardcoding an OS layout. **An unknown directive is a hard error**, not a warning: a typo that silently dropped `-ffreestanding` would produce a binary that links on the host and faults on the OS.
- The spec paths use `$SYSROOT` (the tree root, `--sysroot`) and `$SELF` (the spec's own directory), so a checked-in spec works from any cwd and any checkout path. The **SDK headers are listed first** in `cinc` order, and that ordering is load-bearing twice over: `assert.h`/`math.h` exist only in the SDK, and without the SDK ahead of it the *host's* `/usr/include/math.h` wins and then fails on `__float128`.
- **Floats are impossible, not merely unsupported.** Userspace is `-mno-sse -mno-sse2`, and clang makes a float parameter or return a hard error (`SSE register return with SSE disabled`). So `sdk/include/math.h` is integer-only by necessity. A `double` fails to compile with a message naming the real cause, which is the right failure: a silently wrong float ABI would build and then miscompute.
- **The generated runtime's failure path is `printf`+`exit`, and that is not a stylistic choice.** The obvious `fprintf(stderr, …); abort();` survives *neither* target: CodeOS has no `stderr` and no `fprintf` (compile error), and **neither CodeOS nor Zircon defines `abort`** — Zircon's freestd even declares it, so there the failure would be at link. printf+exit are declared and defined by all three libcs bas sees.
- **`realloc` is the one place that has to know how the platform allocates.** CodeOS's `malloc` is a bump allocator with a **no-op `free`**, so it keeps no per-block size and a libc-style `realloc(p, n)` cannot know how much of `p` it must preserve. The codegen therefore emits `bas_realloc(p, old_size, new_size)` — every grow site knows its own old size — and `sdk/src/bas_libc.c` implements it on top of the platform allocator.
- **`extern fn` now emits a C prototype.** It previously only registered the function for typechecking, so a call reached the C compiler as an implicit declaration and C99 rejected it. That is why any bas FFI needs the compiler change, not just a header.
- **A bas program has no slice or buffer type to hand out**, so nothing in the OS SDK takes a caller buffer: `bas_read_file`/`bas_list_dir` return an owned `&str` plus an out-parameter length, and `bas_release` is the only free a program can reach. Every `bas_*` symbol is prefixed because Zircon's libc already defines POSIX names with *its own* semantics (its `write` ignores the fd), and shadowing them would make one program behave differently on the two OSes.
- **Zircon's libc was missing `strstr`** between its other string functions, which broke only the `zircon` target's link (CodeOS has it). Naive search, added to `pkgs/core/base/libc/src/stubs.c`. This is the reason `make bas-target-check` builds *both* targets rather than just the one in the image.

### bas on the image, and how it is verified
- `pkgs/core/bas/src/*.ba` cross-compile to `/bin/bas-<stem>` on CodeOS (`kernel/userspace/Makefile`'s `bas_progs`) and into Zircon's initramfs (`Zircon/pkgs/bas.mk`). Both are gated on a bas checkout existing, exactly like OpenWeb: with none, the build is byte-for-byte what it was.
- `BAS_DIR` paths are relative to the Makefile's own directory and the value passed to a sub-make is **absolutised**. From `kernel/`, `../bas` is `<root>/bas` and silently resolves to nothing, which is how the programs go missing from the image with no error anywhere — the `bas_progs` recipe asserts each expected binary exists, so that specific silent failure cannot recur.
- **`kernel/kernel/bas_probe.c` is the boot-time caller that proves any of this at runtime**, modelled on `ncvm_probe.c`: it loads and runs `/bin/bas-selftest` as a real userspace process and prints `BAS: done status=0`. It is compiled *and* `-DHAVE_BAS_PROBE`d together, or not at all — a probe for a binary the image lacks would just wait out its timeout.
- **The shell reaches the same programs with `bas`**: `bas list` walks `/bin` through `fs_dir_list()` (the NUL-packed contract `SYSCALL_READDIR` returns), `bas <name> [args...]` loads `/bin/bas-<name>`, and `bas run <path>` runs any bas-built ELF. It calls `cmd_exec_level()` rather than duplicating the ELF-load/`user_mode_enter` sequence, so it shares the `exec` path exactly. This is the runtime half of the integration — there is no in-guest compiler, so `.ba` sources never reach the image.
- **`appvm run <image> /bin/bas-<name>` works without copying bas programs into the image.** `container_exec()` resolves the request under the container root first; only when that fails and the path starts with `/bin/bas-` does it load the host binary. The process is still created at `LEVEL_CONTAINER`, and the fallback is deliberately restricted to that prefix — do not widen it to arbitrary host paths.
- **String `==`/`!=`/ordering in bas compares content, not addresses.** `&str` and `String` both lower to `const char *`, so the old codegen emitted a bare C `==` and every string equality was false; `selftest.ba`'s `got == payload` exposed it on the first real boot. The codegen now routes string comparisons through NULL-safe `bas_str_eq`/`bas_str_cmp` helpers, and `examples/strings.ba` plus a codegen unit test pin the behaviour. A bas SDK call that fails returns `NULL`, which is why the helpers test for it instead of calling `strcmp(NULL, …)`.
- Three levels of check, and only the third is runtime: `make bas-check` (the language suite, host), `make bas-target-check` (both cross targets link to a 64-bit ELF — part of `make check`), `make bas-boot-check` (`kernel/scripts/bas_boot_check.py`: boots the ISO, asserts on the exact `bas-selftest:` lines). **The `bas_boot_check.py` expectation list is the machine-checkable copy of the comments in `selftest.ba`** — change one and you must change the other, or the check asserts values the program no longer prints. It rejects `BAS: FAIL`, a probe timeout and any `!!! PF at RIP` anywhere in the log, so a fault *after* the program finished still fails.
- **The boot check now drives the shell too, not just the probe.** `bas_boot_check.py` types `bas list`, `bas hello`, `bas run /bin/bas-hello` and `appvm run debian-minimal /bin/bas-hello` into the guest over a *bidirectional* serial socket and asserts on the text that arrived **after each command** — a whole-log search would let the first command satisfy the second, since two of them print the same line. This needs `-serial unix:...,server,nowait`; the write-only `-serial file:` that the screenshot harness uses cannot type.
- **Zircon runs the same probe, and its check is a separate script.** `Zircon/kernel/kernel/main.c` calls `bas_probe_run()` before the compositor, and `Zircon/scripts/zircon_boot_check.py` (`make -C Zircon boot-check`) boots the Zircon ISO and asserts the same `bas-selftest:` lines plus the compositor and the app store. The two are separate files on purpose: the Zircon image has a different userland (its own libc, its own compositor) and a different boot, so its expectations are its own — including one value that is timing-dependent on Zircon (the uptime, which is still under a second when the probe runs there) and therefore matched by a pattern rather than a literal.

## Running external programs (the shell can do it after all)
- **The userspace shell used to say it could not run external commands**
  ("sys_fork returns a pid but the child never runs"), because that was true
  when it was written.  The kernel grew a process scheduler since
  (`proc_fork()` gives the child a thread of its own, `proc_exec()`
  replaces the program), so the shell now runs what it does not implement
  itself: fork, execve, wait.  That is what makes the bas programs -- and
  every other program in the image -- reachable from the desktop's terminal
  (`bas hello`, or `bas-hello` directly).
- **Reaping a child that exec'd used to free the parent's program text.**
  The fork marks the *writable* pages COW, so the read-only ones -- the
  text -- were inherited as the very same physical page.  `proc_wait()`'s
  teardown freed every non-COW leaf, including that shared text page, and the
  parent's code came back zeroed: the parent died executing zeros, one
  command later.  The reap now frees only the pages the *parent* does not
  map as well.
  - This is why it went unnoticed for so long: the Zircon init forks the
    compositor and never waits for it, so the reap never runs there.  Any
    shell that waits for its children hits it.
  - The symptom is worth remembering: the fault was a *read* at a tiny
    address (the zeroed code read as an instruction), and the code bytes at
    the faulting RIP were all zeros.  A fault whose faulting instruction
    does not match the binary is a memory-corruption symptom, not a code
    bug.
- **A redirect now reaches an external program, and it took fixing the
  descriptor table to do it.** The table was indexed by the descriptor
  itself, with an `owner_pid` to tell the processes apart, which cannot
  work: a descriptor is per process, so the parent and the child both
  wanting fd 3 collided, and a dup2() in the child changed the parent's
  fd.  The pipes lived in a *second* table, in process.c, which the
  syscall layer never consulted -- that is why a pipe read returned
  nothing.
  - The descriptor is now per process (`process_t::fds`, with a `used`
    flag and a `file` index) and maps to an open-file description in the
    global table, which is refcounted: dup and fork share a description
    and therefore share the file offset, as POSIX says.
  - The console write follows stdout.  Every program's printf goes through
    the console syscall, which has no descriptor in it at all, so the
    redirect is honoured there: if the process has a file or a pipe on fd
    1, the console write goes there instead.  A redirect in a child
    therefore does not touch the parent, whose output still reaches the
    console.
  - A pipeline captures an external program's output now too, and it took
    a kernel bug to get there (see "Pipelines" and "The pipe struct is
    bigger than a page" below).

## The writable filesystem: the disk is the writable layer
The kernel has two filesystems and a program sees one.

- **The in-memory node table (`fs.c`) is the *base*.** It is the initramfs
  the image ships plus whatever the kernel seeds at boot (the container
  images, the package directories).  **It is never written to at
  runtime** -- a write to it is lost at the next boot, so a "writable
  filesystem" built on it would not be one.
- **The mounted ext2 volume is the writable layer.** A path is looked for
  in the volume first and in the base second: a file the user wrote
  shadows the image's copy of the same name, and a directory that exists
  in both shows the entries of both (`fs_dir_list()` merges them).  The
  volume's root is the filesystem root, so one path means the same thing
  in both layers, which is what lets a single string be handed to either.
- **The writes go to the volume, and that is what makes them survive.**
  `fs_path_write()` creates the file on the volume if it is not there and
  writes it; `fs_path_create()`, `fs_path_mkdir()`, `fs_path_remove()`
  and `fs_path_rmdir()` are the same for the other operations.  A write
  is **not** quietly dropped into the base when the volume refuses it: a
  file that is written and then lost at the next boot is worse than an
  error.
- **The syscall layer is the one that sees the merged view**
  (`sys_open()`, `sys_write_file()`, `sys_mkdir()`, `sys_unlink()`,
  `sys_stat()`, `sys_readdir()`); the kernel's own seeding calls the
  base's `fs_write()`/`fs_mkfile()` directly, so the initramfs does not
  end up on the disk.
- **The current directory is a path, not an index into the table.** It
  used to be a node index, which cannot express a directory that lives on
  the volume: `cd /scripts` (a directory only the disk has) failed.
  `abs_path()` now resolves "." and ".." textually, so the same string
  means the same thing to both layers.
- **`O_TRUNC` truncates at the open, not at the first write.** A program
  that opens a file to truncate it and then writes nothing must leave an
  empty file behind; the old code read the file in and left the tail.
- **The disk image is a build artefact, and a rebuild replaces it.**
  `kernel/disk.img` is gitignored and `make` recreates it from
  `kernel/disk/` plus the userspace programs, so files written to the
  volume are lost when the image is rebuilt -- the same thing that
  happens to a container image.  The write survives a *reboot* (the
  image is attached again), which is what `scripts/wfs_check.py` checks:
  it writes a file in the guest, reads the image back with `debugfs` on
  the host, and boots again to see the file still there.
- **The negative control is "no disk at all".** A read-only drive is not
  an option: QEMU refuses to start with one ("Block node is read-only")
  because the boot writes to it.  Attaching no disk leaves the volume
  unmounted, and every assertion of the check has to fail.

## Pipelines: the stages are wired together with real pipes
- **A built-in runs in the shell's process; a program runs in a child.**
  The shell's dispatch (`run_builtin()`) is the only thing that knows
  which is which, so it hands a command it does not implement to a
  *callback* the pipeline sets (`external_runner`).  The callback forks,
  wires the pipes and execs; that is why an external stage can have its
  stdout on a pipe at all.
- **The two kinds hand their output over differently.** A built-in hands
  over a buffer (its captured output); a program hands over the pipe it
  writes into, and the next stage reads that pipe directly -- so two
  program stages run *at the same time*, which is what a pipeline is for.
- **The kernel's pipe now blocks and knows its end.** `pipe_read()`
  waits while there is nothing to read and reports the end of the file
  when the last writer is gone.  Both halves are needed: a reader that
  returned early would see a truncated stream, and one that never
  returned would hang on a program that has already exited.  The end of
  the file is the *writer count* reaching zero, which is why a process
  that dies has to close its descriptors (`close_process_fds()`): a
  process that exits without closing them leaves the reader waiting for
  a writer that no longer exists, and the pipeline never finishes.
- **A stage that does not read its input must not leave the writer
  blocked.** The shell drains whatever is left in the pipe and throws it
  away once the stage is done, so `bas-hello | ls` does not deadlock.

## The pipe struct is bigger than a page, and its counters were in the next one
- **`pipe_t` is 4116 bytes** -- a 4 KiB buffer and five counters -- and it
  was allocated with a **single page**.  The counters therefore lived in
  the *next* page, which is whatever the allocator handed out next.  When
  that page was a process's page table, a pipe's writer count sat inside
  a PML4 entry: the reaper walked the corrupted page table and took a
  general protection fault (`!!! GP (vec 13)`), and the fault looked like
  a scheduler bug (the faulting thread was the idle one) rather than
  like a pipe.
- **This is the same mistake as the one in `xs_screen_create()`** (see
  above): allocate the pages the struct actually needs.
  `PIPE_PAGES` in `process.h` is the count, and both the allocation and
  the free use it.
- **How it was found:** the symptom was a general protection fault in
  `proc_wait()`'s teardown, and the bisect that mattered was "what does
  the pipe's page look like" -- printing the pipe's virtual address and
  the child's PML4 side by side showed the counters landing in the page
  table.  The detail that pointed at it: the corrupted entry was the
  *high half* of a PML4 entry, and `p->writers--` writes four bytes --
  a decrement of zero is 0xffffffff.

## Devices: the phones and tablets the kernel drives
`kernel/kernel/device.{c,h}` is the device table, and it is the reason a
Zircon phone and a Zircon tablet are the same OS.

- **A device profile is a panel, a logical screen and a scale.** The panel is
  what the device has (1080x2400); the logical screen is what the interface
  is laid out for (360x800); the scale is the ratio (3).  A profile that is
  only a resolution cannot describe a phone, because the phone's *interface*
  is 360 wide whatever the panel is.
- **The kernel picks the profile; userspace asks for it.** `zircon_device_init()`
  runs at boot, and the answer is served by `SYSCALL_GET_INFO` command 4.
  The compositor lays out for the device instead of assuming a phone.  The
  userspace mirror of the struct is `zircon_device_info_t` in the Zircon ABI
  header, and the two have to stay in step.
- **Selection is: an explicit name, then a matching panel, then the
  geometry.** "zircon.device=tablet-1024x768" on the kernel command line
  always wins, so a device can be *emulated* and a layout can be tried
  without the hardware.  The Zircon ISO ships boot entries for a tablet and
  a phone that do exactly that.
- **The scale has to fit the panel.** A 3x phone interface needs a
  1080x2400 panel; on a smaller one the scale is clamped down and the
  logical screen is cropped, which is the honest result of asking for a
  device bigger than the display.  `device_clamp_to_panel()` does it, and
  the host test (`make device-check`, `kernel/tests/device_test.c`) pins it.
- **The bridge scales the client's surface.** A client draws in logical
  pixels and says how many panel pixels they are worth with
  `WM_SET_SCALE`; the presenter replicates each logical pixel into a
  scale x scale block.  A client that says nothing (the desktop) stays
  1:1, so the change costs the desktop nothing.  The pointer coordinates
  are divided back down on the way to the client, so the client never sees
  panel pixels.
- **A client that owns the panel gets the backdrop cleared.** A letterboxed
  phone interface on a bigger panel must not leave the rest of the panel as
  whatever was in the framebuffer before, which is black.  `WM_SET_SCALE`
  carries a fullscreen flag, and the presenter then fills the panel with
  the backdrop colour itself -- `fb_fill()` cannot be used, because it goes
  through the pixelman compositing, which is a no-op in the Zircon tree.
- **The cursor follows the device.** A touch-only phone has no pointer, so
  there is nothing to show a cursor for; the Zircon kernel only shows one
  when the profile says the device has a pointer.

## Cursor theme (Bibata Modern Classic), and how it is verified
- The pointer is **real Bibata Modern Classic art**, not a redrawn bitmap. `kernel/arch/cursor_theme.{h,cpp}` parses Xcursor files at boot from `/usr/share/icons/Bibata-Modern-Classic/cursors` on the pre-baked `disk.img`; `fb.cpp` blends the chosen ARGB surface over the framebuffer at the file's own hotspot. The old 8×16×16 1-bit bitmaps survive only as the fallback when a style fails to load — do not describe the cursor as those bitmaps.
- The eight shipped files are **dereferenced symlinks** from the host theme: `text→xterm`, `size_hor→sb_h_double_arrow`, `size_ver→sb_v_double_arrow`, `size_fdiag→bd_double_arrow`, `size_bdiag→fd_double_arrow`, plus `left_ptr`, `hand2`, `crosshair`. Each file is ~173 KB and carries sizes `[16,20,22,24,28,32,40,48,56,64,72,80,88,96]`; the loader targets **24** and picks the nearest chunk (ties prefer the larger). At 24px the hotspots are `left_ptr (5,1)`, `hand2 (10,1)`, and `(12,12)` for the crosshair/text/resize styles.
- **`FS_CONTENT_MAX` (65536) is smaller than one cursor file (173504), so a whole-file read is impossible.** The loader reads only the 4 KB header (TOC included) with `ext2_read_file_path`, then reads the chosen chunk at its TOC offset with `ext2_read_file_at`. A loader that used the whole-file path would silently see a truncated file.
- Boot prints one line per style — `cursor: <name> <file> WxH hot=x,y crc=<FNV-1a>` — and a summary `cursor: loaded N/8 styles from <dir>`. `N` is `cursor_theme_loaded_count()`, not a constant.
- `fb_cursor_probe()` complements the CRC: it paints a known background (`0x00224466`, deliberately asymmetric so a channel swap shows), renders the arrow at `(640,400)`, dumps the 24×24 readback as `cursor: prow <r> <8-hex>…`, then restores the saved pixels so the boot is unaffected. `main.c` calls it after a successful load, and it no-ops without a framebuffer, so it is the live caller that keeps the blend/hotspot path out of `--gc-sections`.
- **`make -C kernel cursor-check`** (`scripts/cursor_check.py`) boots the ISO with `disk.img` attached, then refuses to trust the kernel: it recomputes the FNV-1a of the same 24px chunk from the same files and compares, and it re-derives every probe pixel from the documented blend formula (`a * src + (255-a) * dst) / 255`, alpha in the high byte). `--negative` boots with **no disk** and the check must then fail; without that, a check that cannot detect a missing theme would pass forever.
- **A framebuffer boot is required for the probe.** `-vga none` leaves `fb_initialized` false, so the loader still prints its per-style CRCs (they need only the disk) but the probe is skipped and `cursor_check.py` reports the missing probe as a failure rather than passing on the loader half alone. The desktop has **no working mouse** (PS/2 is keyboard-only), so cursor *movement* cannot be exercised — verifiable evidence is the loader lines plus the fixed-position probe, not pointer motion.

## Desktop chrome, and verifying it (screenshot harness)
- The window decorations follow macOS, not COSMIC: close/minimize/zoom sit on the **left** of the title band in that order, the title is **left-aligned** after them, and an unfocused window's lights go grey (`#5A5A5E`) rather than being alpha-dimmed. `draw_window_chrome()` in `hyperde/src/lib.rs` is the authoritative painter; `QtAppWindow::paintEvent` mirrors it because the compositor's pass repaints the whole band on top of whatever Qt drew, and its hit rects are recomputed in `paintEvent` so the hit-test cannot drift from the paint.
- The Qt inset is `sh+14`, **not** `cr+sh+14`: the rounded corners are applied *inside* the band, not by insetting from it, so adding `cr` pushes the Qt hit rects 12px right of the lights the compositor actually draws.
- `render_bar` and `hyperde_shell_bar_hit()` share one layout by hand and must be changed in lockstep — the hit-test mirrors the paint coordinate-for-coordinate. Same for the Qt strip's `mousePressEvent`, which delegates to it.
- **A visual change with no screenshot is unverifiable.** `kernel/scripts/shot.py` boots the ISO headless with `-vga std -display none` and drives a QMP socket (`key`/`click`/`move_rel`/`goto`/`screendump`); `shot_probe.py` decodes the PNG and locates the traffic lights; `chrome_check.py` asserts the chrome arrangement against pixels; `chrome_scan.py` reports where lights actually are, frame by frame, which is the diagnostic when a check fails.
- **Window rects must be read from the compositor's own log, never guessed from the framebuffer.** The title text, app icon and focus ring all break a run of band colour, so any "how far from the edge" measured that way is really a measurement of the title. The log is `PRS pos xid=N 'Title' @x,y WxH` for X11 and `HYPERDE: tile SYNC ws=W id=N ... '@x,y WxH' title='T'` for Qt — and it must be the **`tile SYNC`** line, not `tile RUN`, which prints `sr=`, the *screen* rect the tiling was computed from. Keep the **last** rect per window id; the demo compositor re-tiles each window several times, and a stale rect makes the check look for lights in empty space.
- The desktop double-buffers and composites progressively: two boots of the same ISO produced byte-identical serial logs and screenshots that disagreed completely, and an intermediate frame carries *one* window's chrome and none of the others. So a check must **drive its own capture loop and accept only a frame that passes** — "the frame has some dots" is not a pass criterion. In practice it took 6–32 captures to get a usable frame.
- `chrome_check.py` reports a window as `[skip]` when another window's title band provably covers its lights, and still exits non-zero if that leaves nothing judged. A silently skipped check is how a gate starts passing for the wrong reason. The Qt family was previously always skipped because penrose tiles the demo windows (HyperDE, DevStore, OpenWeb) to fill the screen, covering the Qt lights.
- **`no-demos` is the boot flag that makes the Qt family measurable**, via the limine entry `CodeOS (No Demos)` (entry 4) or `shot.py --boot-entry 4`. `main.c` sets it from the cmdline, `penrose_bridge.c` holds it, and `penrose_init()` in `rust_penrose/src/codeos.rs` skips the spawn loop. Note the live spawner is the **Rust** side: `prs_demo_spawn()` in `penrose_bridge.c` is a dead C leftover with no callers anywhere, and its symbol is absent from the linked binary. `windowland_frame(&m_wm)` is now the desktop's compositor entry point: Qt calls it once per frame instead of calling `xs_present()` or `hyperde_shell_pump()` directly. `rust_penrose/src/compositor.rs` commits the whole frame through `prs_compose_frame()`, which composites X11 surfaces and then paints the HyperDE chrome overlay. The Rust-free fallback supplies the same frame ABI; it composites and paints chrome but has no layout policy. Legacy `windowland_pump()` / `penrose_pump()` remain no-argument aliases that drive a full frame with no Qt window manager attached. Verified: 6 `PRS pos` lines with demos, 0 with the flag, and the Qt check then passes — `PASS qt:'Terminal' @(8,36) 1264x676 band y=57 dots at x=28,48,68 -> close/min/max` — on the **first** capture rather than needing 6–32 retries.
- **The No Demos entry repeats `httpsboot` from the default entry deliberately.** It must differ from the default by `no-demos` and nothing else, or the comparison is confounded — see the `httpsboot` bug below, which is exactly the trap that cost an hour here: an early version of this entry omitted `httpsboot`, the desktop page-faulted, and the fault looked like it belonged to the new flag.
- **`chrome_check.py --no-demos` asserts the boot entry from the serial log rather than assuming it.** The menu keys are timed against limine's `timeout:` window, so if they land before the menu is up, limine silently boots `default_entry` and the demos come back — and a check that then measures demo windows while claiming to have booted without them is precisely the silent-wrong-reason failure this script exists to catch. It fails hard if the `no-demos` line is absent or if any of the three demo titles still appears.
- **FIXED (2026-10-17): "the Qt desktop page-faults unless `httpsboot` is on the kernel command line" was never about `httpsboot`.** Symptom: without `httpsboot` (Recovery/Safe Mode entries) the desktop died right after `Qt6 Desktop: init` with `!!! PF at RIP=0xffffffff80d5a6e5 CR2=0x0` — a null deref in `QResourceRoot::findNode` with `this==0`, `rsi`/`rdi` zero and `rax=0xfefefefefefefefe`. The RIP is build-dependent, so do not match on it.
  - **Root cause: `xs_screen_create()` (`kernel/kernel/xserver.cpp`) allocated one 4 KiB page for `xs_screen_t`, then `memset(screen, 0, sizeof(xs_screen_t))`.** `xs_screen_t` embeds `windows[64]` (`xs_window_t` ≈ 136 B each) plus `gcs[8]`, so it is **~13 KB** — the memset wrote ~9 KB straight past the page it owned. Which pages it landed on is whatever the heap happened to have placed next, so the corruption appears only under some boot cmdlines. With no `httpsboot`, Qt's `resourceGlobalData` `QArrayData` (the registered resources list) sat at physical `0x2d5000`, a 32-byte size-class page; the overflow zeroed **only its 16-byte element array** (`list.ptr[0]`, `list.ptr[1]`) while the `{d,ptr,size}` header survived, so `QResourcePrivate::load()` saw `size==2` but walked a null root.
  - **The evidence that pinned it, and the shape of it.** A temporary `qgs_diag()` (`guard`/`__cxa_guard`/`holder{d,ptr,size}` then `elem[i]`) printed after each PHASE-10 step: the list was intact after ctors, splash and `boot_print_summary()`, and `elem[0]`/`elem[1]` were already zero at `after-xs`. A second `qgs_diag()` inside `xs_screen_create` — before and after its `memset` — showed the elements valid at `xs:before-memset` and zeroed at `xs:after-memset`, with `screen_phys=0x2d3000`. That is the whole bug: a single-page allocation holding a multi-page struct. The `holder` is a local (`b`) symbol unreachable from C, so the diagnostic reached it through `extern char __got_plt_base[]` at a stable offset — useful trick if this needs re-instrumenting.
  - **Fix:** allocate `(sizeof(xs_screen_t) + PAGE_SIZE - 1) / PAGE_SIZE` contiguous pages with `pmm_alloc_pages()`, and free the same count in `xs_screen_destroy()` and on the `pixelman_buffer_create()` failure path. Do not reintroduce `pmm_alloc_page()` here.
  - **Verification is a pair, not a single green boot.** With the fix, entries 1 (default, `httpsboot`), 2 (Recovery) and 3 (Safe Mode) all reach `Qt6 Desktop: run` and `HYPERDE: render #1` with zero `PF at RIP` lines. Reverting **only** `xserver.cpp` and rebuilding brings back the identical fault on entry 2 (`RIP=0xffffffff80d5a6e5 CR2=0x0 err=0`), which is what shows the assertion is sensitive.
  - **Lesson:** "the fault needs flag X" was a heap-layout coincidence, not a dependency. `https_boot_test()` never touched Qt's resource registration; it only shifted where the allocator put the list. Two earlier hypotheses died here and should not be revived: a bad busy-wait substitution (it is not a timing race) and an init-order/registration bug (registration was always fine). The `0xfefefe…` value was Qt's `-ftrivial-auto-var-init=pattern` fill in the *caller*, not the corrupt pointer.
- **The desktop has no working mouse.** The USB HID branch hardcodes `x=0, y=0` and reports only deltas (`kernel/drivers/input.c:160`), and `kernel/drivers/ps2.c` is keyboard-only (it enables the aux port but never assembles a packet), so a synthesised click lands nowhere and hit-testing cannot be exercised. Use the keyboard: `meta_l+ret` → `launchApp(0)`, `meta_l+t` → `toggleAutoTiling()`, `meta_l+space` → `toggleLauncher()`. Note `meta_l+1..9` switches workspace and does **not** launch an app, and `launchApp` cases 0 and 5 are gated on `m_terminal`/`m_fileManager` being non-null.
- `DRAWS` counts **bar** redraws, not frames — it is only incremented inside the bar's dirty-gate. Don't use it as a frame counter when instrumenting the compositor.

## LGame (`pkgs/core/panels/src/lgame.{c,h}`) — a 2D framework whose API is mostly not in the binary
- **Most of the API is dead code inside the kernel image, the same trap as jengine.** The two games (`lgame_pong.c`, `lgame_snake.c`) use only the rect, pixel and text primitives, so `--gc-sections` discarded the entire texture path: `x86_64-elf-nm codeos-1-kernel.bin | grep -c lgame_create_texture` returned **0**, and so did `lgame_draw_texture` and every region/flipped/tinted blit. `fb_putpixel` was absent for the same reason. A defect in code no binary contains cannot be runtime-verified, so a fix to it is only **build**-verified — say so, or add a caller.
- **`lgame-selftest` exists to give that path a caller.** It draws a fixed frame whose probe pixels have exactly computable colours, and `scripts/lgame_check.py selftest` asserts them. The texture is an alpha **ramp** (opaque white at x=0 → transparent at x=63) rather than one flat colour, so the blend formula is checked across every alpha instead of at a single lucky value. The check states the formula (`blend_expect`) rather than hardcoding expected pixels, so a wrong formula makes the check fail instead of agreeing with a wrong implementation.
- **The graphical games are top-level builtins, not `games <name>`.** `games` with no recognised subcommand prints a directory listing of the six *csl text* games (`guess`, `mines`, `hangman`, `rps`, `math`, `reflex`) and returns — so `games pong` starts nothing and looks like a failure. The real commands are bare `pong` and `snake` (the `strcmp(cmd, "pong")` arm in `shell.c`). The banner advertises only `games/gplay`, so the two graphical titles are effectively undiscoverable.
- **`cmd_lgame_game` uses `strcmp(argv[0], "pong")` where `argv[0][0] == 'p'` read as a live bug. It was not.** `cmd_lgame_game` has exactly two callers, and both are full `strcmp` arms in `run_builtin` — so `argv[0]` can only ever be `"pong"` or `"snake"`, and the first-character test was already correct. The first draft of this note claimed `ps`, `pkg` and `printenv` all launched pong; `scripts/lgame_dispatch_check.py` was written to prove it, and the negative control (restoring `argv[0][0] == 'p'`) **passed**, which is what disproved the claim. The test is kept because the `strcmp` form is what survives a third caller being added later, and the check is a genuine regression guard for that — but it guards a hypothetical, so do not describe it as a bug fix.
- **`lgame_check.py pong` passing is not evidence about dispatch.** `pong` starts with `p`, so it launches pong under either implementation. A check that cannot fail is worse than none, which is why the dispatch check is a separate serial-only script: it asserts that `ps`/`pkg`/`printenv` leave the shell alone and `snake` does take over, using `lgame: fullscreen mode` (printed immediately before the dispatch, and never returning while a game runs) as the marker.
- **Booting a graphical OS cannot reach the shell**, so there is no way to run a fullscreen builtin: `main.c` calls `qt_desktop_run()`, which does not return. The `no-desktop` cmdline flag (limine entry 5, `CodeOS (Shell + Framebuffer)`) skips the desktop and the compositor, finishes the bootsplash, and drops to the shell with the framebuffer still up. Like the No Demos entry, it repeats `httpsboot` deliberately, so a framebuffer fault cannot be misattributed to the flag.
- **`lgame_check.py` needs a bidirectional serial.** `shot.py` uses `-serial file:`, which is write-only from the guest: it can watch the shell but never type into it, and the games *are* builtins. The check uses `-serial unix:...,server,nowait` and confirms both that the requested limine entry ran and that the game reached its draw path, from the serial log, before it trusts a pixel — the same "did the thing I asked for actually happen" rule `chrome_check.py` follows.
- **Sample the colours the games actually request, and read `lgame_color_hex` before trusting your own arithmetic.** `draw_game()` clears with `lgame_color_hex(0x001122FF)`, where the trailing `FF` is the **blue** byte, not alpha: `r=(h>>16) g=(h>>8) b=h&0xFF a=h>>24`, so this is r=`0x11` g=`0x22` b=`0xFF` a=`0`→255, i.e. **`rgb(17,34,255)`**. Reading it as `0x001122` and expecting `rgb(0,17,34)` is wrong. That mistake cost a run here and briefly looked like a red/blue channel swap in the framebuffer — there is none: `shot_probe.py` matches the traffic lights by plain RGB value on this same buffer, and `FG_CYAN = 0xFF00D4FF` in `shell.c` is a warm orange by design. Every other probe colour (cyan, magenta, grey) has R==B and so could never have detected a channel-order error; the clear colour is the only asymmetric one, which is why it is the one worth asserting.
- **The blend dropped the alpha channel and divided by 256.** All three blitters computed `... >> 8` and wrote `rb | g`, emitting an alpha byte of 0. The framebuffer is opaque, so nothing noticed — but `lgame_create_texture_from_screen` reads the framebuffer into a texture, and a round-trip would have read every pixel back as fully transparent. It is one `lgame_blend_pixel()` helper now, shared by all three call sites, so they cannot drift apart again — which is exactly how `lgame_draw_texture` came to use `pitch = fw` while its five siblings used `fb_get_pitch() / 4`. That one is **latent, not live**: `-vga std` gives 1280x800 (`vbe: EDID detected screen resolution of 1280x800`, mode `0x17a`) and the boot log prints `xserver: compositor screen 1280x800 stride=5120`, so `pitch/4 == width` and the two agree. It would break on a padded mode. `>> 8` was also the *wrong shift for these masks* independently: `src & 0x00FF00` already sits in the green slot, so shifting it right by 8 drops green into the blue slot — 50% white over blue came out `rgb(190,255,255)`, not `rgb(127,127,255)`.
- **`lgame_draw_texture_tinted` mutated its own source.** It scaled each texel in place, wrote it back through `tex->pixels`, and then drew the texture — so a *draw* call permanently altered it, and drawing one sprite twice with different tints gave two different pictures with no way back short of recreating the texture. It blends a local copy into the back buffer now.
- **Both renderer fixes were negative-controlled, and the sensitivity is the point.** Reverting `lgame_blend_pixel()` to `>> 8` fails **exactly** the three mid-alpha ramp probes; the opaque and transparent columns still pass, because the old code short-circuited those two — a check that failed there too would have been too blunt to trust. Reinstating the tint's in-place write-back, with the blend left untouched so block C is unaffected, fails all six G assertions plus D and E (both drawn after the mutation) and leaves A, B, C and F passing. Note what that says: **B cannot detect the mutation at all**, because B is already on screen before C is drawn — which is why the selftest needs a block G that redraws the texture untinted *after* the tint. A first draft of the comments claimed B would catch it; it would not.
- **`lgame_draw_text_scaled` clipped only the bottom edge.** The guard was `if ((uint32_t)(y + row*scale) >= fh) continue;` — no `< 0` test, and the inner loop recomputed the same row as `uint32_t py` before indexing `buf[py * pitch + qx]`. A negative `y` made the cast wrap, which happened to skip every row (so the text vanished rather than corrupting memory), but the arithmetic that would have wrapped was one branch away from being reached. Clipping is done in signed space on both edges now.
- **The game loop had no frame limiter**, so it redrew the same scene as fast as the blit allowed and pegged a core; `dt_ms` was clamped at 1000 ms, which let a one-second hitch fling the ball off the pitch. `lgame_frame_begin()` now sleeps off the remainder of a 60 FPS budget with `timer_sleep_ms()` (which `hlt`s rather than spins) and only when the frame came in under budget, and the clamp is 100 ms.
- The model cannot view images, so all visual verification is programmatic pixel assertion. Kernel `snprintf` has no `-` flag; `fs_resolve()` returns an index — test `>= 0`, never `== 0`. A Rust panic prints `OWPANIC: <file>:<line>` on COM1, which is a *port* (`in`/`out`), not memory-mapped.

## LGame 3D: fixed point, and the four bugs that counter-checking caught
- **16.16 fixed point, not float, and the reason is in the Makefile.** The kernel builds `-mno-sse -mno-sse2`, so there is no float ABI to lean on. It also makes frames bit-reproducible, which is what lets a pixel check state exact expected values instead of a tolerance around rounding noise.
- **The `lgame_3d_*` path was dead code until the selftest called it, exactly like the texture path.** With no caller, `--gc-sections` dropped the whole module — `x86_64-elf-nm codeos-1-kernel.bin | grep -c lgame_3d_begin` returned **0**, and the build was clean the entire time. `selftest_3d()` is what gives it a caller; check the symbol count in the *linked binary*, not the object, before claiming anything about it.
- **A depth scale derived from the focal length silently disables occlusion.** The original was `depth = (invz * (focal << 16) / NEAR) >> 16`, and with `focal = 360` and `NEAR = 1.0` every depth saturated at `0xFFFF`, so every pixel compared equal and the depth buffer tested *nothing*. It did not crash or look obviously wrong. The scale is now the constant `(1 << LGAME_3D_DEPTH_BITS) - 1`, valid because `lgame_3d_tri()` clips against `NEAR == LGAME_FP_ONE` before projecting, so `invz` is bounded by `LGAME_FP_ONE` by construction.
- **`lgame_fp_isqrt` had two bugs that partly cancelled, which is why it looked right.** It returned `sqrt(mag)` where a 16.16 input needs `sqrt(mag) * 256`; and its Newton seed was 128x too large, so `mag/x` truncated to 0 and eight iterations of `x = (x + 0)/2` merely halved the seed. The net error was only 2x, and 2x on a *unit* vector is invisible until the projection is used. Replaced with the digit-by-digit restoring sqrt, which has no seed and cannot stop early. Note the trap: `normalize()` dividing by 2x-too-small still yields a vector pointing the right way, so a spot-check of direction says nothing about the length.
- **The single worst 3D bug was a missing `>> LGAME_FP_SHIFT`, and it produced an empty picture, not a skewed one.** `lgame_3d_project` cast `lgame_fp_div(...)` straight to `int`; that function returns 16.16, so every screen coordinate came out 65536x too large, every bounding box landed off-surface, and the rasteriser returned without drawing a single pixel. `drawn=0` with `submitted=13` is the entire signature. **Counters exist for exactly this**: "nothing was drawn" and "everything was culled or clipped" are different bugs with the same picture, and only the counters separate them.
- **Distances must be scaled before they meet a 16.16 coordinate.** The probe's first draft computed `z = FP_4 - (lgame_fp_t)d` with `d` a plain `int`, putting every quad at `z = 4 - 1` instead of `4 - 1.0`; view-space z then collapsed to ~1 and the near clipper rejected all 13 triangles. The tell was `vz=(1,1,1)` in the debug print. A host-side model of the same arithmetic disagreed with the kernel here — and the model was right, so bisect "is the kernel wrong or is my expectation of it wrong" before editing the kernel.
- **An edit that lands next to a behaviour change is not a cause — and here the evidence said so, if it was read.** Adding a debug `kprintf` to `lgame_3d_clear` coincided with the sky vanishing from the frame, which looked like proof that a serial print can perturb the render. Removing the print did **not** bring the sky back, so it was never the cause; the real cause was the missing shift above. Write the conclusion the revert-and-rerun actually supports, not the first correlation that appears. What did work was reading the framebuffer back from the kernel: after `lgame_present()`, sample `fb_get_active_buffer()` + `fb_get_pitch()/4` and print the packed values, which distinguishes "the writes never landed" from "they landed and were overwritten" in one boot. Also remember which frame you are reading — `/tmp/lgame.ppm` is whichever frame was captured **last** (post-quit, all black), `/tmp/lgame-<game>.png` is the in-game frame, and pairing one run's PNG with another run's PPM is meaningless.
- **`fb_backbuffer_end()` clears the back buffer to 0 after blitting.** Anything that draws "after present" is writing into a buffer that will be overwritten, and a screendump then shows the frame's own backdrop colour where geometry should be (for the selftest that is `lgame_clear()`'s `rgb(0,0,255)`). Combined with the missing shift above, that produced a viewport full of exactly the backdrop colour — the clearest possible symptom, easy to misread as "the clear never ran".
- **The depth staircase is drawn NEAREST FIRST on purpose.** Four nested quads, submitted blue→cyan→green→red, so every later quad overlaps every earlier one and the last one drawn (red) is also the largest. With no depth test, red simply covers the lot and all four samples read red. That makes one assertion set cover the entire depth buffer, and the ring widths are not arbitrary: the measured areas reconcile *exactly* with the hand-derived projection (red 40680, green 14265, cyan 10215, blue 8281 px), which is what proves the projection rather than just proving that four colours exist.
- **Arithmetic shift on a negative 16.16 value floors, so quads are not symmetric.** C's `/` truncates toward zero but `>>` floors, so `cx - 135` and `cx + 135` can differ by a pixel (cyan measured 136 wide, not 135). Do not write assertions that assume a screen rect is an exact square; derive the expected extents by running the same integer chain.
- **Probe C pairs a culled and a kept quad of *different sizes* in one frame, and the size difference is load-bearing.** If both quads were identical, a culler that silently ignored the winding would still hide the wrong-coloured one under the right-coloured one, and a "this colour must appear nowhere" assertion would pass for the wrong reason. Different sizes means a broken culler leaves a visible 17px ring (measured 4624 px) instead. The forward-wound quad is also the control that rules out a rasteriser which drew nothing at all — a lone "nothing here" assertion is equally satisfied by that.
- **The check parses the probe spec off the serial log instead of hardcoding a second copy of the geometry.** The kernel prints what it *intended* to draw (`lgame: 3dprobe <name> <x>,<y> <r>,<g>,<b>`, plus `sky`, `absent` and `3dcounters`); `parse_3d_spec()` reads it and a missing spec is a **failure**, because a check that cannot judge its subject must say so. A projection that puts a vertex in the wrong place then cannot make both the intent and the pixels agree, and the numbers cannot drift from the code that uses them.
- **Sample points sit >=12px inside their target and outside the next shape**, against on-screen half-extents of 135/90/67/45 px (offsets 112/78/55/30). That margin is what makes the assertions immune to the couple of units of fixed-point truncation in the projection.
- **The negative controls are `lgame_3d_break`, and `volatile` is the whole point of it being a variable.** Values 1–4 disable the depth test, culling, near-plane clipping and `lgame_3d_clear()` respectively. Written as `if (0)` or with a plain `int`, `-O2` reads it once, sees 0 and deletes the branch — a control that does nothing, leaving the assertion "passing" with the feature still broken. `x86_64-elf-objdump -dr pkgs/core/panels/src/lgame.o | grep -c lgame_3d_break` must show **4**; that count, plus the relink, is how a control is shown to have taken effect rather than assumed. Observed, all four FAIL and none fails for a reason other than the one it targets: 1 → the three nearer staircase samples read red; 2 → magenta appears over 4624 px *and* `culled=0`; 3 → the clip band reads sky and `drawn` falls 12→10 as the two fan triangles vanish; 4 → the sky check **alone** fires, with `drawn` still 12 — the quads are drawn over the unpainted background and their own samples still read correctly, so the sky is the only thing a missing clear takes away. Always run a `break=0` **baseline** alongside, since a control that behaves identically to the baseline is a control that did nothing.
- **Flat shading is a unit test of the shading term, and the probe says so.** `lgame_3d_tri_shaded()` takes the normal as an argument, so probe D passes three different normals to three coplanar quads. What is under test is that facing alone picks the brightness; calling it a lit scene would be a claim the geometry does not support. Expected values are derived from the documented formula, not read off a working build: light +Z, ambient 1/4, base `0xFFFF8000` gives `255/128/0` (lam 1.0), `198/99/0` (lam 46341/65536) and `63/32/0` (lam clamps to 0). The channels are deliberately asymmetric so a channel-order slip cannot hide behind three equal numbers. Control 5 forces `lam = 1.0`, and only `shade_mid`/`shade_dark` fail — `shade_lit` still passes, because the lit face's expected value *is* the base colour. A control that turns up nothing is not a control; this one was expected to leave one probe green.
- **Probe D cost two builds on a units bug that read as a shading bug.** The table stored screen offsets (+-108 px) and the geometry used them as world coordinates, so all three quads collapsed onto x=0 and the depth test rejected the second and third as exactly as near as the first. The symptom was "shading does nothing" — the lit colour everywhere — which points at the shading term rather than at the geometry. Scaling that constant a second time, instead of fixing the table, kept two probes failing. When several expected values come out as one value, suspect the geometry before the arithmetic.
- **The 3D viewport is 320x480 with a 16-bit depth buffer — about 300 KB.** It is deliberately smaller than the 1280x800 surface because a software rasteriser pays per pixel, and `selftest_3d()` calls `lgame_3d_end()` as soon as the probe is drawn rather than holding the buffer for the life of the frame. If `lgame_3d_begin()` fails to allocate, the selftest **returns a distinct negative rc** (`-31`), so "the probe could not run" can never be mistaken for "the probe passed".
