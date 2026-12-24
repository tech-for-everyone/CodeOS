# CodeOS repository guide

## Build and run

- Use `./codeos` as the supported lifecycle entry point:
  - `./codeos doctor` checks host prerequisites.
  - `./codeos run` builds if needed and boots in QEMU.
  - `./codeos config --show` prints effective configuration.
  - `./codeos install usb` writes a persistent USB install.
- Make is also supported for direct and scriptable builds:
  - `make -C kernel all` builds the kernel and userspace for x86_64.
  - `make -C kernel codeos-1.0.iso` builds the Limine ISO.
  - `make -C kernel ARCH=arm64 all` builds the ARM64 `virt` image.
  - `make -C kernel ARCH=arm64 ARM64_UI=zircon all` builds the ARM64 Zircon demo.
  - `make -C kernel arm64-rpi` builds the Raspberry Pi `kernel8.img`.
  - `make` from the repository root builds the default kernel and ISO.
  - `make run-iso-nographic` or `./run.sh -a x86_64 -n` boots with serial capture.
- Build artifacts include `kernel/codeos-1-kernel.bin`, `kernel/codeos-1.0.iso`, and `kernel/disk.img`. The populated live disk is distinct from `disk.img-legacy`; run targets attach the live disk explicitly.
- Host prerequisites are `clang`/`clang++`, `make`, `python3`, `xorriso`, and QEMU. Rust is optional for x86_64 OpenWeb/Windowland and can use `USE_RUST=0`; arm64 needs the matching bare-metal Rust target for the corresponding Rust components.
- Initialize `Zircon` with `git submodule update --init Zircon` when working on integrations that depend on it.
- `codeos.toml` is local and gitignored. Configuration precedence is CLI flags, `CODEOS_*` variables, `codeos.toml`, then profile defaults.

## Test and lint

- `make check` runs the repository-wide host and kernel check suite. Boot checks are slower and may be separate targets.
- Run one Python test directly:
  - `python3 tests/test_cmatrix.py`
  - `python3 tests/test_driver_subsystem.py`
  - `python3 tools/codeos_lifecycle_test.py`
- Common focused Make checks include:
  - `make jengine-check`
  - `make ncvm-check`
  - `make pmm-check`
  - `make device-check`
  - `make driver-check`
  - `make openweb-check`
  - `make move-on-check`
  - `make ace-check`
- `make ace-boot-check` is a real ISO boot test and is intentionally outside the main `make check` path.
- There is no general-purpose lint target. Use relevant focused checks plus `git diff --check`; for shell changes, use `bash -n <script>`.
- For disk or boot changes, verify the serial boot with `-machine pc -vga none -nographic -monitor none` and attach `kernel/disk.img` explicitly. An ISO does not mount its contained disk image.

## Architecture

- `kernel/` is the core OS:
  - `kernel/arch/` contains x86_64 and ARM64 boot/low-level code.
  - `kernel/kernel/` contains the scheduler, memory, process/syscall, filesystem, networking, GUI, and desktop integration layers.
  - `kernel/drivers/` contains PCI, USB, input, storage, network, graphics, and hardware drivers.
  - `kernel/userspace/` builds userspace ELFs and initramfs inputs.
  - `kernel/disk/` seeds the writable ext2 disk image.
- `pkgs/core/` is the package source tree. Package directories with `src/KERN` are automatically compiled and injected into the kernel; userspace sources are built through `kernel/userspace/Makefile` and embedded by `scripts/gen_initramfs.py`.
- Canonical panel applications live in `pkgs/core/panels/src/`; Qt desktop panels live in `qt6/panels/`. Do not update old duplicate copies under `kernel/kernel/` for panel behavior.
- `Zircon/` is a submodule-backed standalone mobile/desktop OS and has separate initramfs and build rules. It shares kernel ABI structures where intentional; keep mirrored types in sync.
- The lifecycle CLI in `./codeos` and `tools/codeos_lifecycle.py` owns configuration/build/run/install behavior. `tools/codeos_cli.py` contains legacy command forwarding.
- OpenWeb has a C/C++ frontend and an optional Rust backend (`kernel/kernel/rust_ow/`); `kernel/rust_fallback.c` supplies the ABI when the Rust target is unavailable. C-owned display globals and Rust-exported ABI structures must remain layout-compatible.
- `ncvm/` is the CodeOS QEMU fork used for VM and Raspberry Pi 5 work. Host VM integration is in `pkgs/core/ncvm/src/`.
- `arkui/` builds as `/bin/ace-layout`; optional sibling checkouts such as `../bas` enable extra builds and tests but must not become required dependencies.

## Repository conventions

- Kernel code is freestanding: do not assume hosted libc headers or POSIX functions are available in `kernel/` or `src/jengine.c`. Inlined assembly operands must describe actual read/write behavior and preserve function contracts.
- The final x86_64 kernel link prefers `x86_64-elf-ld`, then `ld.lld`, and must not rely on host `ld` on cross-architecture hosts. `CXX` is clang-based for the build, but `kernel/cxx_support.o` is built with host `g++` for Qt ABI compatibility.
- Keep ABI/caller contracts explicit across C, C++, Rust, assembly, and userspace headers. Verify both host harnesses and the linked kernel image when a freestanding or cross-language change may affect layout or undefined symbols.
- `--gc-sections` can discard buildable source that has no live caller. Check the linked kernel with `nm` before claiming runtime coverage for newly added modules.
- Cross-boundary mirrored types require size and field-order checks. OpenWeb's `openweb_tab_t`/Rust `OpenwebTab` and kernel/userspace device structures are examples.
- User-visible disk state comes from the mounted ext2 volume; the initramfs is a base layer and is not persistent. A disk rebuild replaces `kernel/disk.img`, so persistence checks must reboot or re-read the image after writes.
- Add host tests that compile real implementation sources with stubs or shims for code that cannot run on the host. For hardware, syscall, ABI, or visual behavior, retain the negative/revert control when one exists.
- Generated `.d`, `.o`, `.a`, `.bin`, `.iso`, and disk images are build products or gitignored artifacts; do not add absolute-path-bearing generated files.
