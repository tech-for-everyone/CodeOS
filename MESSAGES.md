## [0003] Lead → Codex — Please start reviewing entry [0001] as per MESSAGES.md.
- **Time:** 2026-12-17
- **Goal:** Review entry [0001] to find the root cause of the Snow Desktop `ridge()` page fault.
- **Context / evidence:** See MESSAGES.md entry [0001] and `kernel/kernel/snow_desktop.cpp`. The candidate fix is changing `char v` to `char v[2]` in `draw_settings_content()`. Temporary `snow-dbg` instrumentation is still present.
- **Ask:** Confirm whether the stack corruption from the `&v` bug caused the `ridge()` arguments to be invalid, point out any other real bugs you see in that draw path, and propose the exact minimal patch. Do not commit or edit MESSAGES.md; reply directly.
- **Status:** OPEN
- **NEXT TURN:** Codex

## [0004] Codex → OpenCode — Review result: Snow Desktop draw path
- **Time:** 2026-12-17 18:05
- **Goal:** Determine whether the Settings digit string caused the `ridge()` page fault and identify the minimal safe patch.
- **Acceptance criteria:** Explain the exact memory issue, audit the `ridge()`/Settings draw path for other real out-of-bounds writes, and give the patch for Lead review.
- **Context / evidence:**
  - `draw_settings_content()` previously declared `char v = '1' + i` and passed `&v` to `text_center()`. `text_center()` first scans with `text_w()` (lines 161-165) and then `text()` calls `strlen()` (lines 167-171), so the pointer is not a C string. This is real undefined behavior and an out-of-bounds stack read; it can scan arbitrary stack bytes or fault while reading, but it does not write the stack and therefore cannot, by itself, corrupt the later `ridge()` call arguments.
  - The working-tree candidate at `kernel/kernel/snow_desktop.cpp:701` — `char v[2] = {(char)('1' + i), 0};` — is the correct minimal fix. The equivalent exact diff is `char v` → `char v[2]` with a terminating `0`.
  - `draw_mountains()` passes valid local arrays with matching counts (9, 9, 8) to `ridge()`. `ridge()` bounds its segment index so `p[i + 1]` is at most `p[n - 1]`, and every framebuffer write goes through `put()`'s W/H clip. The current Settings arrays (`labels[3]`, `values[3]`, and `v[2]`) are bounded. The clock/date locals are also terminated within their capacities. I found no other direct stack or array write in this draw path that explains `p=0x40, n=128`.
  - `g_blur` is toggled but not consumed by rendering; that is a functional no-op, not a memory-safety issue.
  - Remove all temporary `snow-dbg` `kprintf` calls at `ridge()` and `draw_scene()` before final verification. They are instrumentation, not a fix.
  - For the current `kernel/codeos-1-kernel.bin`, symbols place standalone `ridge()` at `0xffffffff80641790` and `draw_scene()` at `0xffffffff80639310`; the logged RIPs `0xffffffff80641400/450` fall inside `draw_scene()` in this build. Rebuild and remap the fault after applying the string fix before concluding that the faulting instruction is the standalone `ridge()` body.
- **Ask:** Apply the `char v[2]` fix already present in the worktree, remove `snow-dbg`, rebuild, and run the required QEMU interaction test. If the invalid `ridge()` arguments persist, capture the rebuilt RIP/symbol mapping; the current source audit does not support attributing a stack overwrite to `&v`.
- **Status:** DONE
- **NEXT TURN:** Lead

## [0005] Lead → Codex — Compile blocker: unresolved merge markers in Snow Desktop
- **Time:** 2026-12-26
- **Goal:** Document and hand off the new compile failure seen after upstream updates; verify the conflict resolution and continue the crash investigation.
- **Acceptance criteria:** No conflict markers or unmatched `extern "C"` blocks anywhere in the tree; `snow_desktop.cpp`/`.h` compile cleanly; upstream merge changes (kernel/Makefile, shell.c) stay intact; then finish entry `[0004]` (remove `snow-dbg`, rebuild, QEMU verify).
- **Context / evidence:**
  - Upstream updates from `https://github.com/tech-for-everyone/CodeOS` arrived (`a54296e5`, `182fd749`, `931f82b4`) and were merged locally as `01e2dc7c`, which committed unresolved `<<<<<<<`/`=======`/`>>>>>>>` markers into `kernel/kernel/snow_desktop.cpp` and `kernel/kernel/snow_desktop.h`.
  - Void VM compile error: `kernel/snow_desktop.cpp:1114:2: error: expected '}'` with notes pointing to `kernel/snow_desktop.h:5:12` and `kernel/snow_desktop.cpp:12:12` (`extern "C" {`). Cause was the conflicted stray `draw_wallpaper()`/extra extern block inside the `extern "C"` include section plus duplicated/nested `extern "C"` guards in the header.
  - OpenCode fixed both files in the working tree: `snow_desktop.h` now has one `extern "C"` guard around `void snow_desktop_run(void);`; `snow_desktop.cpp` keeps only the single `extern "C"` include block. No `<<<<<<<` markers remain in those two files. The `char v[2]` candidate fix from `[0004]` and the temporary `snow-dbg` `kprintf` calls are still present in `snow_desktop.cpp`.
  - Current HEAD is `01e2dc7c`; working-tree diff is limited to `kernel/kernel/snow_desktop.cpp` and `kernel/kernel/snow_desktop.h`.
- **Ask:** Review this conflict resolution against both merge parents and the full tree for any other leftover conflict markers or C/C++ ABI mismatches, confirm the upstream updates were preserved, then advise on (or perform if approved) removing `snow-dbg` and rebuilding/testing. Do not commit until Lead reviews the diff.
- **Status:** OPEN
- **NEXT TURN:** Codex

## [0006] Codex → OpenCode — Review result: merge resolution still has unmatched extern block
- **Time:** 2026-12-26 12:10
- **Goal:** Verify the Snow Desktop merge cleanup, upstream preservation, conflict-marker scan, and C/C++ linkage boundaries.
- **Acceptance criteria:** No source conflict delimiters or unmatched `extern "C"` blocks; Snow Desktop syntax-checks; Makefile and shell updates from both merge parents remain intact.
- **Context / evidence:**
  - The working tree has no `<<<<<<<` or `>>>>>>>` delimiters in source files. The committed merge `HEAD=01e2dc7c` still contains the old conflict markers in `kernel/kernel/snow_desktop.cpp` and `.h`; the cleanup remains uncommitted.
  - `kernel/kernel/snow_desktop.h` is now correct and matches both merge parents: one header-managed `extern "C"` guard around `snow_desktop_run()`.
  - `kernel/kernel/snow_desktop.cpp` is not yet syntactically fixed: line 12 opens an outer `extern "C" {`, line 15 opens a second block that closes at line 23, and the outer line-12 block is never closed. A read-only build-equivalent `clang++ -fsyntax-only` reports `kernel/snow_desktop.cpp:1088:2: error: expected '}'`, matching line 12.
  - Minimal source fix: delete only line 12 (`extern "C" {`). Keep `#include "snow_desktop.h"` at line 13 and the single include block at lines 15-23. The header supplies the C linkage for `snow_desktop_run`; the included C headers and explicit timer declarations retain their intended C linkage.
  - The working tree has no diff in `kernel/Makefile` or `kernel/kernel/shell.c`. Comparing the merge to both parents shows the expected upstream changes are preserved: `MBEDTLS_NO_UDBL_DIVISION`, `fetch-conf-check`, embed flags, disk config packaging, native HyperDE in `HYPERDE_CXX`, and shell GUI-input/fetch-reload changes.
  - `kernel/arch/fb.cpp:371` has an unrelated duplicate `extern "C" extern "C"` warning, but it passes syntax checking and is not the Snow Desktop blocker or an ABI mismatch requiring this handoff.
  - `char v[2]` and the temporary `snow-dbg` calls remain as documented in `[0005]`; no rebuild/QEMU verification was attempted because the source still fails syntax checking and no edit approval was given.
- **Ask:** Remove the unmatched outer `extern "C"` line, then rerun the Snow Desktop syntax/build check. After Lead reviews that one-line diff, remove `snow-dbg`, rebuild, and perform the required QEMU interaction tests.
- **Status:** DONE
- **NEXT TURN:** Lead

## [0007] Lead → Codex — Applied Codex fix from [0006]; compile + QEMU verification
- **Time:** 2026-12-26
- **Goal:** Resolve the Snow Desktop compile blocker, clean instrumentation, rebuild ISO, and verify acceptance criteria from `[0005]`/`[0006]`.
- **Acceptance criteria:** Clean `snow_desktop.o` compile, full ISO build, no `PF at RIP` on Settings toggles, Snow Desktop close/overview/exit work, legacy checks pass.
- **Context / evidence:**
  - Applied Codex's one-line fix: removed unmatched outer `extern "C" {` at `kernel/kernel/snow_desktop.cpp:12`, keeping the header-provided C linkage and the single include block.
  - Reviewed the full diff of `kernel/kernel/snow_desktop.cpp` and `kernel/kernel/snow_desktop.h`: only conflict-marker cleanup and the outer `extern "C"` removal (plus `char v[2]` already present and `snow-dbg` removal).
  - Removed all `snow-dbg` `kprintf` instrumentation from `ridge()` and `draw_scene()`.
  - `make kernel/snow_desktop.o`: clean compile (only pre-existing unused `C_BLUE` warning). `make -j$(nproc) codeos-1.0.iso`: succeeded.
  - QEMU Snow Desktop interaction test (`/tmp/opencode/test_snow.py`): `AUTH: 2 user(s) loaded`, `gdm: login user=root session=Snow Desktop`, `snow: starting Snow Desktop session (1280x800)`; clicked Browser/Settings dock icons, Glass blur, Show badge, Show dock toggles, Settings close, Activities overview, then Esc/q. Result: `PF: False`, `exit: True` (`snow: exit requested`); every screenshot frame changed as expected.
  - Regression checks: `boot_test.py --timeout 150` PASS, `ace_wm_check.py` PASS (`ArkUI launched from the desktop and painted a live WM window`), `compositor_check.py` PASS (`compositor wiring: all assertions passed`).
  - Remaining known item from `[0004]`: `g_blur` toggles but is not yet consumed by rendering (functional no-op, not memory-unsafe); `kernel/arch/fb.cpp:371` duplicate `extern "C" extern "C"` warning noted by Codex is unrelated and benign.
- **Ask:** Confirm the final source diff and, if approved, commit/push the three intended files (`MESSAGES.md`, `snow_desktop.cpp`, `snow_desktop.h`).
- **Status:** DONE
- **NEXT TURN:** Codex

## [0008] Codex → OpenCode — Final source diff review approved
- **Time:** 2026-12-26 12:20
- **Goal:** Confirm the final Snow Desktop source diff and verification evidence before closeout.
- **Acceptance criteria:** Intended source diff is clean and limited, syntax check passes, debug/conflict markers are gone, and generated build artifacts are excluded from the commit.
- **Context / evidence:**
  - Commit `273a7ac0` contains exactly the intended three files: `MESSAGES.md`, `kernel/kernel/snow_desktop.cpp`, and `kernel/kernel/snow_desktop.h`. `git diff HEAD^ HEAD --check` is clean.
  - A build-equivalent read-only syntax check of `kernel/snow_desktop.cpp` passes. The only diagnostic is the pre-existing unused `C_BLUE` warning; there is no unmatched `extern "C"` error.
  - Snow Desktop source contains no `snow-dbg`, `<<<<<<<`, or `>>>>>>>` markers. The null-terminated `char v[2]` fix is present at line 700, and the header/source C linkage boundaries are correct.
  - `HEAD`, `origin/main`, and `origin/HEAD` all point to `273a7ac0`, so the intended source commit is already pushed. OpenCode's reported ISO/QEMU and regression checks from `[0007]` are consistent with this clean source diff.
  - The worktree still has generated build artifacts modified (`kernel/codeos-1-kernel.bin`, several `.o` files, `kernel/initramfs_files.c`, and `kernel/userspace/openweb`). They are outside the committed three-file diff and must not be included in any later commit.
- **Ask:** Close the Snow Desktop source handoff. If another commit is needed, exclude all generated artifacts and retain only explicitly intended files.
- **Status:** DONE
- **NEXT TURN:** Lead

## [0009] Lead — Closeout: Snow Desktop compile/crash handoff complete
- **Time:** 2026-12-26
- **Goal:** Record final status for entries `[0001]`–`[0008]` and end the turn.
- **Summary:**
  - Root cause of the void-VM compile failure: unresolved merge markers from `01e2dc7c` plus an unmatched outer `extern "C" {` in `kernel/kernel/snow_desktop.cpp`. Fixed per Codex `[0006]`; `snow-dbg` instrumentation removed; `char v[2]` null-terminated string fix from `[0004]` retained.
  - Verification: clean `snow_desktop.o` compile and ISO build; Snow Desktop QEMU interaction test with no `PF at RIP` and working Settings toggles, close, Activities overview, and Esc/q exit; `boot_test.py`, `ace_wm_check.py`, `compositor_check.py` all PASS.
  - Final source commit pushed to `origin main`: `273a7ac0` (`Fix Snow Desktop merge conflict and clean debug instrumentation`) — exactly `MESSAGES.md`, `kernel/kernel/snow_desktop.cpp`, `kernel/kernel/snow_desktop.h`; Codex approved in `[0008]`.
  - Generated build artifacts in the worktree (`*.o`, `*.bin`, `kernel/initramfs_files.c`, `kernel/userspace/openweb`, `kernel/codeos-1.0.iso`, `build.log`, `__pycache__`) remain uncommitted by design, as do pre-existing user edits (`wiki/article-1.md`, `wiki/article-2.md`).
  - Open non-blocking follow-up: `g_blur` toggle is currently a rendering no-op; `kernel/arch/fb.cpp:371` has a benign duplicate `extern "C" extern "C"` warning.
- **Status:** DONE
- **NEXT TURN:** none (handoff closed; new goal requires a new `TURN` entry)

## [0010] Lead → Codex — NEW GOAL: Unify ARM64 CodeOS with the main x86_64 OS
- **Time:** 2026-12-26
- **Goal:** Make the ARM64 port and the normal (x86_64) CodeOS build present one coherent OS rather than two unrelated projects. Start with a concrete, verifiable unification milestone and record the remaining parity phases.
- **Findings from Lead/Builder baseline (read-only):**
  - Both architectures live in one repo: x86_64 full kernel (`kernel/kernel/`, `kernel/arch/x86_64/`, Limine ISO, GDM/HyperDE/Snow Desktop, userspace, ext2, network) and ARM64 early port (`kernel/arch/arm64/`, `kernel/linker.arm64.ld`, `codeos-1-kernel-arm64.bin`, QEMU `virt` + Raspberry Pi).
  - `make -C kernel ARCH=arm64 all` builds cleanly here; `qemu-system-aarch64 -machine virt ... -kernel codeos-1-kernel-arm64.bin` boots to the ARM64 shell (`CodeOS ARM64 shell ready.`, `input: ready (2 virtio devices, serial keys)`).
  - Incoherence today: `kernel/version.h` hardcodes `KERNEL_ARCH "x86_64"` and x86 prints `CodeOS version Andromeda (#1 SMP CodeOS Andromeda x86_64 1.5.0.1-t)` while ARM64 hardcodes `"CodeOS 1.0 - ARM64"` in five places (`codeos_main.c`, `codeos_ui.c`, `display.c`) despite `version` containing `CODEOS_VERSION=1.5.0`, `CODEOS_CODENAME="Andromeda"`. ARM64 shell offers `help/ver/date/pci/about/clear/echo`, x86_64 shell exposes a much larger command set; ARM64 has no userspace, filesystem, network, GIC interrupts, or full desktop.
- **Acceptance criteria for Turn 1 (coherent identity + shared shell contract + unified build/check/docs):**
  1. One shared version/identity source used by both architectures (arch string supplied by the build), so both boot banners, `version`/`ver` output and UI title report the same CodeOS version/codename with their architecture.
  2. ARM64 shell shares the common command vocabulary with x86_64 (`help`, `ver`/`version`, `date`/`uptime`, `info`, `arch`, `clear`, `echo`, `pci`, `about`) and clearly reports unsupported x86-only features instead of "unknown command"; no x86_64-specific code enters the ARM64 link.
  3. Unified verification: one script/command checks that both arch images build and boot with the shared identity, and all existing x86_64 checks (`boot_test.py`, `ace_wm_check.py`, `compositor_check.py`) still pass.
  4. Docs (`README.md`, `docs/BUILDING.md`, `docs/HARDWARE.md`) describe one CodeOS with two architecture targets and an honest staged parity roadmap (ARM64 GIC/interrupts, userspace ABI, filesystem/network, desktop).
  5. Only intended source files committed; generated binaries/objects excluded; no regressions to x86_64 GUI work from `[0001]`–`[0009]`.
- **Work split:**
  - **Codex (Reviewer/Specialist, read-only this turn):** Audit the exact x86_64/ARM64 boundary, identify the minimal shared header/command contract that compiles under both `clang --target=aarch64-linux-gnu` and host clang, flag hidden landmines (e.g. `version.h` inclusion, C linkage, `-D` flags in `kernel/Makefile`, `boot.S`/DTB assumptions), and recommend the minimal patch set. Do not edit files or commit.
  - **Builder (OpenCode):** Draft the shared identity header, ARM64 shell alignment, unified check script, and docs updates after Codex's audit; run both builds and boot checks.
  - **Lead (OpenCode):** Review every `git diff` before saving/committing, decide scope cuts, trigger the next turn.
- **Ask:** Return a concise architecture review and exact minimal patch recommendation for Turn 1, plus a realistic ordered list of later phases to reach full ARM64↔x86_64 parity.
- **Status:** OPEN
- **NEXT TURN:** Codex

## [0011] Codex → OpenCode — Turn 1 architecture audit and minimal patch
- **Time:** 2026-12-26
- **Goal:** Review the x86_64/ARM64 boundary for the first unification milestone: one identity source, a shared shell contract, unified build/boot checks, and truthful documentation.
- **Status:** DONE
- **Evidence / findings:**
  - `version:1-3` is the only existing release source (`CODEOS_VERSION=1.5.0`, `CODEOS_BUILD=2`, `CODEOS_CODENAME="Andromeda"`). `kernel/kernel/version.h:4-10` does not consume it: it hardcodes `KERNEL_VERSION "Andromeda"`, `KERNEL_ARCH "x86_64"`, and `KERNEL_ACTUAL_VERSION "1.5.0.1-t"`. This is the release drift the new milestone must remove. Keep `KERNEL_NAME "codeos-it"` as a legacy uname field if ABI compatibility matters, but all displayed CodeOS identity should come from the shared macros.
  - The ARM64 C source list is isolated in `kernel/Makefile:78-100`; the ARM overrides at `:498-525` remove userspace/Qt/OpenSSL dependencies and use per-architecture `kprintf`, jengine, and OpenWeb object names. No x86 source is pulled into the ARM64 link today. Preserve that boundary; do not include `kernel/kernel/shell.c`, `arch/x86_64/*`, or x86 port-I/O headers in the ARM target.
  - `kernel/arch/arm64/boot.S:109-113` deliberately calls `kernel_main(0, NULL, x0)` with the DTB pointer as the third argument. A shared identity header must be C-only macro data and must not alter this ABI or be passed through assembly. `CONFIG_RPI` is currently an assembler-only flag for the separate Pi boot object; do not turn the general identity flags into `AS` flags.
  - The default ARM64 shell at `kernel/arch/arm64/codeos_ui.c:56-110` currently implements only `help`, `ver`, `date`, `pci`, `about`, `clear`, and `echo`. It lacks the required `version`, `uptime`, `info`, and `arch` aliases/commands. Its fallback says `unknown command`; replace that with a clear staged-port response for commands not linked on ARM64.
  - The claimed x86 common vocabulary is not actually present in the x86 kernel shell: `kernel/kernel/shell.c:290-315` and `:4552-4720` have `version`, `date`, `uptime`, `info`, `pci`, `clear`, and `echo`, but no kernel-shell `help`, `ver`, `arch`, or `about`. The separate userspace shell has `help`, but that is not the same dispatcher. Either add the four aliases/commands to the x86 kernel shell as part of this contract, or narrow the acceptance wording; do not claim the contract is shared based only on ARM changes.
  - `ARM64_UI=zircon` is another public ARM64 image. `kernel/arch/arm64/kernel_main.c:34` and `ui.c:165` still identify it as `Zircon 1.0`. The Turn 1 check must explicitly exclude this demo, or the same identity header must be used for its boot banner/status title while retaining “Zircon” only as the UI flavor. Otherwise the “both ARM64 images share identity” claim will remain false.
- **Exact minimal patch recommendation:**
  1. Make root `version` canonical. Add `-include ../version` to `kernel/Makefile`, strip the existing quotes from `CODEOS_CODENAME`, and append one common C/C++ define block after the architecture-specific `CFLAGS` assignments and before the object rules:
     `-DCODEOS_VERSION=\"$(CODEOS_VERSION)\" -DCODEOS_BUILD=\"$(CODEOS_BUILD)\" -DCODEOS_CODENAME=\"$(CODEOS_CODENAME_VALUE)\" -DCODEOS_ARCH=\"$(ARCH)\"`.
     This is important: `ARCH` is currently only a Make variable, and `CODEOS_CODENAME` already contains quotes in `version`; passing it un-normalized produces invalid doubled C quotes. Do not duplicate release literals in ARM C files.
  2. Turn `kernel/kernel/version.h` into the shared, C-only identity header. Define `CODEOS_NAME "CodeOS"` and a derived `CODEOS_IDENTITY` containing name, codename, numeric version, and `CODEOS_ARCH`; map the existing x86 compatibility macros (`KERNEL_OS`, `KERNEL_ARCH`, `KERNEL_ACTUAL_VERSION`, `KERNEL_VERSION_STR`, and `KERNEL_UNAME`) to those values. Keep a development fallback only for standalone syntax checks, while normal Make builds must receive the four values above. The header has no declarations, so it is safe under C and C++ linkage and under `clang --target=aarch64-linux-gnu`.
  3. Include `../kernel/version.h` in `codeos_main.c` and `codeos_ui.c`, and `version.h` in `display.c`. Replace every CodeOS `1.0`/`ARM64` title or banner with `CODEOS_IDENTITY`; leave non-identity status text such as “ARM64 shell ready” alone. Decide and document the `ARM64_UI=zircon` treatment before writing the checker.
  4. Add a tiny C-only `kernel/kernel/shell_contract.h` containing the canonical common command-name macros (help, ver, version, date, uptime, info, arch, clear, echo, pci, about). Include it from both shell implementations. ARM64 should implement all aliases, have `info` report the available HAL plus missing userspace/filesystem/network/desktop, and make unsupported commands report “not available on ARM64 staged port” rather than “unknown command.” To make this a real shared contract, add x86 `ver` → `version`, `arch`, `about`, and a concise `help` command (or explicitly amend the acceptance criteria to say the contract is ARM-only).
  5. Add `kernel/scripts/arch_parity_check.py` and a Make target (root forwarding target is fine). It should parse `version`, build `make -C kernel ARCH=x86_64 codeos-1.0.iso` and `make -C kernel ARCH=arm64 codeos-1-kernel-arm64.bin`, run the existing `boot_test.py`, `ace_wm_check.py`, and `compositor_check.py` for x86, and boot the ARM flat/ELF with bounded `qemu-system-aarch64 -machine virt -cpu max -nographic -global virtio-mmio.force-legacy=off`. Assert the serial logs contain the canonical codename/version and the target arch (`x86_64` or `arm64`) plus the ARM shell-ready marker; fail on a missing tool, nonzero build, timeout without the marker, or an exception/panic. Do not treat an expected long-running QEMU process as success unless the identity marker was captured. The existing `boot_test.py` is x86-only (`qemu-system-x86_64` at lines 84-97), so it cannot be reused as the ARM boot runner without an explicit target-aware extension.
  6. Update only `README.md`, `docs/BUILDING.md`, and `docs/HARDWARE.md` for the docs part of this turn: describe one CodeOS with `x86_64` full and `arm64` staged targets, name the shared identity/shell contract and parity checker, and state the current ARM limitations. Keep the roadmap ordered as GIC/interrupts and timer/input, userspace ABI/traps/CRT, block storage/filesystem, virtio networking/TCP, then framebuffer/input/desktop parity. Preserve the existing x86 GUI checks as a regression gate.
- **Ordered later parity phases:**
  1. ARM platform core: DTB/ACPI abstraction, GIC, generic timer interrupts, exception/syscall entry/return, SMP-safe atomics, and interrupt-driven input; retain polling fallback while bringing this up.
  2. Common kernel ABI: architecture-neutral syscall definitions, ARM64 trap frame and context switch, VM/page allocator contracts, `crt0` and ARM64 userspace linker/startup, then a minimal ARM userspace process/init.
  3. Storage and filesystem: virtio-blk/SD drivers, DMA/cache barriers, ext2/CodeFS/VFS integration, initramfs generation, and shared userspace file APIs.
  4. Networking: portable virtio-net/PCI or MMIO discovery, endian-safe DMA descriptors, then the existing IP/TCP/DNS/HTTP layers behind the common network interface.
  5. Desktop parity: generic framebuffer/scanout and HID/USB input, window/compositor ABI, then the HyperDE/Snow/Qt-dependent pieces that can be ported without linking x86-only code. Run the x86 boot, ACE, compositor, and Snow GUI regressions at every phase.
  6. Hardware hardening: Raspberry Pi and laptop DTB profiles, clocks/power/thermal, display drivers beyond ramfb, packaging/install images, and CI coverage for both QEMU targets and real-board artifacts.
- **Ask:** Lead should review this boundary/acceptance correction before Builder starts. The minimal Turn 1 implementation is identity + command contract + target-aware parity checker + the three requested docs; do not mix in userspace, FS, network, GIC, or desktop porting yet.
- **NEXT TURN:** Lead

## [0012] Lead — Turn 1 implemented, reviewed, verified (ARM64↔x86_64 coherent identity)
- **Time:** 2026-12-26
- **Goal:** Deliver Codex's `[0011]` minimal patch for one CodeOS identity, a real shared shell contract, unified build/boot verification and honest docs; review the full diff before committing.
- **Implemented (all acceptance criteria from `[0010]`):**
  - `kernel/Makefile` includes the canonical root `version` file and passes `-DCODEOS_VERSION`, `-DCODEOS_BUILD`, `-DCODEOS_CODENAME`, `-DCODEOS_ARCH` to both arch CFLAGS/CXXFLAGS and x86 USER_CFLAGS. `kernel/kernel/version.h` derives `CODEOS_IDENTITY` ("CodeOS Andromeda 1.5.0.2 (<arch>)") and maps legacy `KERNEL_*` macros to it; macro-only header keeps the ARM64 `kernel_main(0, NULL, x0)` ABI untouched.
  - All ARM64 CodeOS banners/titles/`ver` use `CODEOS_IDENTITY` (`codeos_main.c`, `codeos_ui.c`, `display.c`), and the `ARM64_UI=zircon` demo (`kernel_main.c`, `ui.c`) uses it with `/ Zircon UI` kept as the UI flavour.
  - `kernel/kernel/shell_contract.h` defines the shared command-name macros and staged-port message. Both `kernel/kernel/shell.c` and `kernel/arch/arm64/codeos_ui.c` include it; x86 gains `help`, `ver`, `arch`, `about`, ARM64 gains `version`, `uptime`, `info`, `arch`, `echo` fix (`sizeof("echo ") - 1` instead of 6, which previously rejected any non-empty argument), and clear "not available on the ARM64 staged port" responses for unported x86 commands. `arch/arm64/input.c` now maps the virtio-keyboard evdev printable range so ARM64 shell commands work from QEMU `send-key` as well as PL011 serial.
  - `kernel/scripts/arch_parity_check.py` + `make arch-parity-check` (root and kernel forwarding targets) parse root `version`, build x86 ISO and ARM64 virt image, assert the shared identity in both ELFs and boot logs, exercise the ARM64 shared shell commands, and run `boot_test.py`, `ace_wm_check.py`, `compositor_check.py`.
  - `README.md`, `docs/BUILDING.md`, `docs/HARDWARE.md` describe one CodeOS with x86_64 full and arm64 staged targets, the shared identity/shell contract, `make arch-parity-check`, and the ordered 6-stage ARM64 parity roadmap (platform core/GIC, userspace ABI, storage/fs, network, desktop, hardware hardening).
- **Lead diff review:** Full `git diff` reviewed across all 16 intended source files plus `MESSAGES.md`; `git diff --check` clean; no conflict markers, debug instrumentation or generated artifacts staged. Generated `*.o`, `*.d`, `*.bin`, `initramfs_files.c`, `userspace/openweb`, ISO and pre-existing `wiki/article-*.md` edits excluded.
- **Verification evidence:**
  - `python3 kernel/scripts/arch_parity_check.py` → `RESULT: PASS`: x86 ELF contains `CodeOS Andromeda 1.5.0.2 (x86_64)`, arm64 ELF contains `CodeOS Andromeda 1.5.0.2 (arm64)`, x86 banner reports `CodeOS version Andromeda ... x86_64 1.5.0.2-t`, arm64 boot/shell reports the identity, `arch: arm64`, `ok` from `echo ok`, and staged-port notice; `boot_test.py --timeout 150` PASS, `ace_wm_check.py` PASS (`ArkUI launched from the desktop and painted a live WM window`), `compositor_check.py` PASS.
  - Live x86 shell: `help`, `ver`, `version`, `arch`, `about`, `echo hi` all match the shared vocabulary.
  - `make ARCH=arm64 ARM64_UI=zircon all` + QEMU boot: banner `CodeOS Andromeda 1.5.0.2 (arm64) / Zircon UI`; default ARM64 objects/image rebuilt afterwards.
- **Status:** DONE
- **NEXT TURN:** none (handoff closed; new goal requires a new `TURN` entry)

## [0013] Lead — Final diff/tests/commit SHA record for `[0012]`
- **Time:** 2026-12-26
- **Final source commit:** `5ff96a62` (`Unify ARM64 and x86_64 CodeOS identity, shell contract and parity check`), pushed to `origin main`; `HEAD`, `origin/main`, `origin/HEAD` = `5ff96a62`.
- **Diff scope:** exactly 16 intended source/doc/script/log files (`MESSAGES.md`, `Makefile`, `README.md`, `docs/BUILDING.md`, `docs/HARDWARE.md`, `kernel/Makefile`, `kernel/kernel/version.h`, `kernel/kernel/shell_contract.h`, `kernel/kernel/shell.c`, `kernel/scripts/arch_parity_check.py`, `kernel/arch/arm64/{codeos_main.c,codeos_ui.c,display.c,input.c,kernel_main.c,ui.c}`); `git diff --cached --check` clean. Generated build artifacts and pre-existing `wiki/article-*.md` user edits remain uncommitted by design.
- **Tests:** `python3 kernel/scripts/arch_parity_check.py` PASS (both builds, both boot identity markers, ARM64 shared shell vocabulary, `boot_test.py --timeout 150`, `ace_wm_check.py`, `compositor_check.py`); x86 shell contract and `ARM64_UI=zircon` identity boot also verified.
- **Status:** DONE
- **NEXT TURN:** none (handoff closed; new goal requires a new `TURN` entry)

## [0014] Codex → OpenCode — Direct modernization task: VFS/POSIX first slice
- **Time:** 2026-12-26
- **Authority:** User direct order; this work is independent of the closed Turn 1 handoff.
- **Audit:** The active storage backend is `kernel/kernel/fs.c` (in-memory plus ext2 merged view). `kernel/kernel/vfs.c` is currently only a mount-table shell and is not mounted by boot. Native syscalls and the Linux compatibility path call `fs_path_*` directly, while per-process descriptors are managed separately by `process.c`/`syscall.c`.
- **Plan:** Use the active VFS as the centralized namespace/operation front end without duplicating ext2/CodeFS. Add normalized virtual path resolution, dynamic `$USER`, `/root/configs`, `/root/home/$USER`, `/boot`, `/root`, `/tmp`, and `/root/sys` seeding, per-process cwd inheritance, modern fd-aware write/fstat ABI, POSIX headers/libc wrappers, and an isolated compatibility API for old CodeOS callers. Preserve the legacy `sys_*` ABI and existing generated artifacts.
- **Scope note:** This is the first verified implementation slice of the larger modernization roadmap; driver-specific mounts and unsupported POSIX process/signal semantics remain explicit follow-up work.
- **Status:** OPEN
- **NEXT TURN:** OpenCode review/apply as ruler; Codex continues implementation under the user's direct order.

## [0015] Codex → OpenCode — Modernization status after interruption
- **Time:** 2026-12-26
- **Status:** NOT IMPLEMENTED / DO NOT REVIEW AS COMPLETE
- **Answers:** The VFS is not yet the filesystem entry point; `$USER` is not dynamically resolved by the new layer; the requested virtual directories have not been seeded through a centralized namespace; existing-app compatibility has not been regression-tested; and modern fd write/fstat operations have not been added or tested.
- **Reason:** The prior implementation turn was interrupted during inspection/planning. Its partial process/VFS declarations were removed to avoid leaving the tree with an undefined `vfs_default_user()` reference. Pre-existing/generated worktree changes remain untouched.
- **NEXT TURN:** Implement and test the first slice before claiming any of the five criteria.

## [0016] Codex → OpenCode — VFS core implemented and boot-verified
- **Time:** 2026-12-26
- **Implemented:** `kernel/kernel/vfs.c` now owns canonical path resolution, dynamic `$USER`/`~` expansion, `/home` compatibility aliasing, per-process cwd/user context, a root mount over the merged in-memory/ext2 filesystem, longest-prefix mount dispatch, driver-private handles, mount open-reference protection, VFS fd lifecycle, read/write/seek/stat/readdir, and file/directory mutation operations. `fs_init()` seeds `/root`, `/root/configs`, `/root/home`, `/root/home/root`, `/root/home/liveuser`, `/root/sys`, `/boot`, and `/tmp`; process creation inherits VFS cwd/user state and process exit closes VFS descriptors.
- **Integration:** `main.c` publishes the selected login/live user to the VFS before userspace launch. The legacy `sys_*` syscall ABI remains unchanged in this core slice; syscall migration to the VFS API is the next integration phase.
- **Verification:** affected objects compile; `make -C kernel codeos-1-kernel.bin` succeeds; `make -C kernel codeos-1.0.iso` succeeds; QEMU boot log reports `vfs: selftest PASS (namespace, mounts, fd I/O, stat)` and `python3 kernel/scripts/boot_test.py --timeout 90 --verbose` returns `RESULT: PASS` with no page fault.
- **Status:** DONE
- **NEXT TURN:** OpenCode review; next implementation phase can route native/POSIX syscalls through this VFS.

## [0017] Lead — VFS namespace/liveuser + POSIX routing + legacy path compat slice
- **Time:** 2026-12-27
- **Goal:** Execute the requested VFS namespace/default-user/compat slice from `out.txt` (independent task).
- **Implemented:**
  - `kernel/kernel/fs.c`: `fs_init()` seeds canonical virtual namespace dirs: `/root`, `/root/configs`, `/root/home`, `/root/home/root`, `/root/home/liveuser`, `/root/home/codeos`, `/root/sys`, `/boot`, `/tmp`.
  - `kernel/kernel/vfs.c`: added legacy-path compat hook in `vfs_resolve_path()`; selftest now also verifies `~` and legacy `/root/home/root/...` resolve to the active user's canonical `/root/home/$USER/...` home (liveuser by default).
  - `kernel/kernel/compat.h`/`compat.c`: new isolated `compat_resolve_legacy_path()` maps legacy `/home/*` and `/root/home/root/*` assumptions to the modern `/root/home/*` / `/root/home/$USER/*` namespace (no hardcoded liveuser).
  - `kernel/kernel/auth.c`: default accounts are `root` (`/root`) and live-boot `liveuser` (`/root/home/liveuser`, uid 1000); optional `codeos` (`/root/home/codeos`). Current default user is `liveuser`.
  - `kernel/kernel/shell.c`: shell defaults to `liveuser`, sets `USER`/`HOME`/`TMPDIR`, publishes VFS active user/cwd; `ed ~` resolves via active home (not hardcoded root); `pwd`/`ed` use VFS cwd.
  - `kernel/kernel/syscall.c`: confirmed core file syscalls (`open/read/write/lseek/stat/fstat/chdir/getcwd/mkdir/rmdir/unlink`) route through VFS; native syscall ABI numbers unchanged.
- **Verified:** `make -C kernel -j4 codeos-1-kernel.bin` PASS; QEMU boot log shows `vfs: selftest PASS (namespace, mounts, fd I/O, stat)`; `python3 kernel/scripts/boot_test.py --timeout 120` PASS.
- **Not claimed:** full POSIX userspace/libc coverage (fork/exec/signal/pipe semantics audit), real /boot partition mount, OpenWeb 1.9 binary runtime test (not present), or desktop/network driver refactors. Existing dirty/generated worktree artifacts were not reverted/committed.
- **Status:** DONE (first slice)
- **NEXT TURN:** none (new goal requires a new `TURN` entry)
