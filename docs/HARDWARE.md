# Hardware Support Matrix

CodeOS is one OS with two kernel targets: the full `x86_64` build and the
staged `arm64` port. Both share the root `version` release identity
(`kernel/kernel/version.h`), the common shell command contract
(`kernel/kernel/shell_contract.h`) and the unified verification command
`make arch-parity-check`. This document describes what each target actually
drives, based on the sources in `kernel/`.

## 1. x86_64 (full kernel)

The default target builds the full kernel from `kernel/kernel/`,
`kernel/drivers/`, `pkgs/core/*/src/`, LVGL and the Qt panels. Hardware support
is centred on the devices exposed by QEMU's `q35`/`pc` machines and common
legacy PC hardware.

| Subsystem | Support | Source |
|---|---|---|
| Serial / console | COM1 (`0x3F8`), port I/O | `kernel/arch/serial.c` |
| Display | VBE framebuffer, EDID, software cursor themes | `kernel/drivers/`, `kernel/arch/fb.cpp`, `kernel/arch/cursor_theme.cpp` |
| PCI | ECAM/config-space enumeration | `kernel/arch/pci.c` |
| Storage | ATA/AHCI, ext2 and the in-memory initramfs | `kernel/drivers/`, `kernel/kernel/` |
| Network | e1000, virtio-net, TCP/IP, DNS, HTTP/HTTPS | `kernel/drivers/virtio_net.c`, `pkgs/core/` |
| Input | PS/2 keyboard (no working mouse), USB HID stubs | `kernel/drivers/ps2.c`, `kernel/drivers/input.c` |
| GPU | virtio-gpu (`run-gpu`), otherwise framebuffer | `pkgs/core/graphics/src/virtio_gpu.c` |
| Timers | PIT/APIC timer | `kernel/drivers/timer.c`, `kernel/arch/apic.c` |
| RTC | CMOS RTC | `kernel/arch/rtc.c` |

Real hardware outside that list (modern Wi-Fi, discrete GPUs, NVMe, USB3
controllers) is **not** generally supported. Limine boots the kernel via
Multiboot2.

### NVIDIA (experimental)

`nvidia_gpu` and `nvidia_accel` recognise NVIDIA display controllers from PCI
config space, size BAR0, decode the PMC boot and PFB VRAM registers, build the
MMU page tables and Copy-Engine pushbuffers, and validate the GSP-RM container
expected at `nvidia/580.178.04/gsp_ga10x.bin` (or `gsp_tu10x.bin` for Turing).
No engine is started: the modules never set bus-master, never write GPU
registers and always report `engines_started = 0`, so `gpuaccel` keeps
rendering in software. Without the proprietary container on the mounted
volume the state is `firmware-missing`.

QEMU has no NVIDIA device model, so the kernel can install a test-only
overlay: `nvidia.sim` (limine entry **CodeOS (NVIDIA Sim)**) or
`nvidia.sim=<preset>` on the command line. Presets are `ampere` (default,
RTX 3070), `turing`, `pascal`, `ada`, `hopper` and `blackwell`. The overlay
answers PCI config space for `00:1e.0` and the handful of PMC/PFB registers
the driver reads; the fake BAR0 is never mapped or dereferenced and no DMA or
bus-master access happens. It is off unless the flag is present, so a normal
boot still reports no NVIDIA hardware.

### Device profiles (phones/tablets)

`kernel/kernel/device.{c,h}` is the device table used by the Zircon mobile
layer. A profile is a **panel** (physical resolution), a **logical screen**
(the layout the UI targets) and a **scale**, e.g. a 1080x2400 panel with a
360x800 logical screen at 3x.

Selection order: an explicit `zircon.device=<name>` kernel command line, then a
panel matching a profile, then a generic geometry profile. `make device-check`
tests the Galaxy S9 profile and the clamping rules. `SYSCALL_GET_INFO`
command 4 exposes the chosen profile to userspace.

## 2. ARM64 (QEMU `virt` and Raspberry Pi)

The default ARM64 build is still the QEMU `virt` image:

```sh
make -C kernel ARCH=arm64 all
```

There are **two ARM64 `virt` images**:

- **CodeOS ARM64** (default): `codeos_main.c` + `codeos_ui.c` bring up the same
  HAL and present a small CodeOS shell/desktop. This is the path intended to
  grow into an ARM laptop port. Output is `codeos-1-kernel-arm64.bin`.
- **Zircon mobile demo**: `ARM64_UI=zircon` selects `kernel_main.c` + `ui.c`,
  the standalone Zircon phone UI. Output is
  `codeos-1-kernel-arm64-zircon.bin`.

Both share `kernel/arch/arm64/{serial,fb,fw_cfg,display,pci,rtc,handlers,input,string}.c`,
the `arch/arm64/*.S` assembly, and two shared files (`kprintf.c`, `jengine.c`).

A separate `kernel8.img` build targets Raspberry Pi hardware:

```sh
make -C kernel arm64-rpi
# artifact: kernel/codeos-1-kernel-rpi.flat.bin
```

It uses the same ARM64 HAL sources but a low load address (`0x80000`), its own
linker script, and a separate boot object compiled with `CONFIG_RPI=1`, so
building it does not overwrite either `virt` image.

| Hardware | Status | Details |
|---|---|---|
| PL011 UART | Working | `0x09000000`; polling TX/RX, used as the kprintf sink and as a keyboard fallback |
| ARM generic timer | Working | Reads `CNTFRQ_EL0`/`CNTPCT_EL0` (`rtc.c`) |
| PL031 wall clock | Working | `0x09010000`; used by the UI status bar |
| QEMU fw_cfg | Working | `0x09020000`; signature check, file-directory lookup, DMA writes |
| ramfb framebuffer | Working | 1024x600 at `0x41000000`, published through `etc/ramfb`; CodeOS shell / Zircon UI draw here |
| PCIe ECAM | Working | `0x4010000000`; brute-force bus/device/function scan |
| virtio-mmio input | Polling driver | Modern (version 2) layout only. QEMU must be started with `-global virtio-mmio.force-legacy=off`; window at `0x0A000000`, 32 slots, virtio-tablet (absolute pointer) and virtio-keyboard |
| PL050 KMI | Address mapped | Device window mapped, but no driver |
| GIC / interrupts | **Stub** | IRQ vector exists; `irq_handler()` and `irq_init()` are placeholders. All devices are polled. |
| Device tree / ACPI | Minimal FDT reader | `boot.S` now passes the `x0` DTB pointer to `kernel_main()` and `arch/arm64/fdt.c` reads root `compatible`, `/chosen/stdout-path` and `reg` translated through `ranges`. `virt` devices still use their hardcoded addresses; Pi devices are discovered from the DTB. |
| Userspace | **Absent** | No ARM64 `crt0`, syscall wrappers or linker script; `USER_ELF` is empty |
| Filesystem / network | **Absent** | No ext2, initramfs, virtio-net or TCP/IP in the ARM64 image |
| Syscalls | Stub | `syscall_handler()` returns `-ENOSYS` for every listed call |

### ARM64 parity roadmap

The ARM64 port is built from the same release and speaks the same common shell
vocabulary, but the x86-only subsystems are deliberately kept out of its link.
Parity proceeds in stages, each with a bootable checkpoint:

1. **Platform core** — DTB/ACPI abstraction, GIC and generic-timer interrupts,
   exception/syscall entry and return, SMP-safe atomics, interrupt-driven input
   (keep polling as a fallback).
2. **Common userspace ABI** — architecture-neutral syscall definitions, ARM64
   trap frame and context switch, VM/page allocator contracts, `crt0` and
   userspace linker startup, then a minimal ARM64 userspace process/init.
3. **Storage and filesystem** — virtio-blk/SD drivers with DMA/cache barriers,
   ext2/CodeFS/VFS integration, initramfs generation and shared file APIs.
4. **Networking** — portable virtio-net discovery, endian-safe DMA descriptors,
   then the existing IP/TCP/DNS/HTTP layers behind the common network interface.
5. **Desktop parity** — generic framebuffer/scanout and HID/USB input, a shared
   window/compositor ABI, and the HyperDE/Snow pieces that can be ported without
   linking x86-only code. The x86 boot, ACE, compositor and Snow GUI checks stay
   as regression gates at every stage.
6. **Hardware hardening** — Raspberry Pi and laptop DTB profiles, clocks/power,
   display drivers beyond ramfb, installable images and CI for both QEMU targets.

### Raspberry Pi support

`codeos-1-kernel-rpi.flat.bin` is a raw `kernel8.img`, not an ELF or an ISO.
Copy it to the boot partition as `kernel8.img`; the Pi firmware supplies the
DTB in `x0`. For 64-bit boot the usual `config.txt` settings are
`arm_64bit=1` and `enable_uart=1` (the latter is required for a reliable
PL011 console on Pi 3 and for the aux mini UART on Zero 2 W).

| Pi hardware | Status | Details |
|---|---|---|
| Board detection | Working | Root-compatible profiles for Zero 2 W, Pi 2/3/3+/400, Pi 4 and Pi 5; unknown Pi SoCs fall back to a generic profile |
| Console | Working | Selects PL011 or the BCM2835 aux mini UART from `/chosen/stdout-path`. Zero 2 W normally uses `serial1` (mini UART, 115200 8N1); Pi 3/4 use `serial0` (PL011). The PL011 divisor is computed from the board's UARTCLK (3 MHz on BCM283x/BCM2711, 9.216 MHz on BCM2712) instead of the old QEMU-only 24 MHz constant |
| MMIO mapping | Working | The Pi entry stub hands off from EL2 to EL1 with `HCR_EL2.RW=1`, so EL1 translation is live; `mmu.c` adds 2 MiB nGnRnE device mappings for the discovered UART and mailbox windows |
| Framebuffer | Mailbox driver | Requests 1024x600x32 from VideoCore through a `brcm,bcm2835-mbox` property call and identity-maps the returned buffer as normal RAM. QEMU raspi machines have no VideoCore GPU, so boots there stay serial-only |
| Input | **Absent** | No USB or GPIO keyboard driver; console input is the serial RX path only |
| GPIO / clocks / power | Firmware-owned | The kernel does not program the GPIO mux or PLLs; `config.txt` and the firmware must make the console available |
| Pi 5 | Emulated + hardware profile | DTB translation covers its two-cell `ranges`, `arm,pl011` console at `0x107d001000` (9.216 MHz UARTCLK) and mailbox at `0x107c013880`. The ncvm fork adds a minimal in-tree `raspi5` machine (RAM at 0, PL011 console, mailbox stub) that boots this profile to the serial shell; it is not a full BCM2712 model. Real-hardware boot via `kernel8.img` is still unexercised. |

The Pi 4 build is verified in QEMU with `raspi4b` (`ncvm -pi4`). The Pi 5
build is verified with the fork's minimal `raspi5` machine (`ncvm -pi5`),
which maps exactly the RAM, console and mailbox regions the CodeOS serial
path needs. It does not emulate PCIe, GPIO, clocks or a VideoCore GPU, so Pi
video stays unavailable there just as on `raspi4b`.
The Pi build is also checked on `raspi3b`; the ncvm raspi
machines do not generate a DTB (`dumpdtb` reports "This machine doesn't have
an FDT"), so the run targets pass the checked-in blobs under `kernel/dts/`.
Pi Zero 2 W detection is covered by `make -C kernel rpi-check` with a
firmware-style DTB whose `stdout-path` is `serial1` and whose peripheral
`ranges` map `0x7e20xxxx` to `0x3f20xxxx`. A Pi 5 fixture also pins its
two-cell root ranges, `serial10` console, 9.216 MHz UARTCLK and
`0x107c013880` mailbox.

### Recent ARM64 fixes

These were real defects that prevented the ARM64 kernel from building or from
seeing its input devices:

- The default ARM64 image used to be the **Zircon mobile UI**, which is why an
  `arm64` boot announced "Zircon 1.0" instead of CodeOS. `codeos_main.c` and
  `codeos_ui.c` now provide a genuine CodeOS ARM64 entry point and shell; the
  Zircon UI is still available with `ARM64_UI=zircon` and has its own artifact
  name so the two cannot overwrite each other.
- Added `arch/arm64/input.c` and `arch/arm64/ui.c` to the source list (the
  kernel referenced `input_init`, `ui_init` and `ui_run` without linking them).
- Completed the virtqueue structures in `input.c` (`vq_desc_t`, `vq_avail_t`,
  `vq_used_t`, `VQ_N`) so the driver compiles and can hand ring addresses to the
  device.
- Added the missing `draw_text_c()`, `itoa10()` and `circle_pts()` helpers in
  `ui.c`, and the public `display_*` wrappers in `display.c`.
- Excluded x86_64-only OpenSSL archives from the ARM64 link.
- Skipped the x86_64-only Qt panels sub-make on ARM64.
- **Mapped the virtio-mmio window as device memory.** `boot.S` maps
  `0x09000000`-`0x0AFFFFFF` as `nGnRnE`; previously `0x0A000000` fell through
  to a normal mapping to RAM, so the input probe could never see a device.
- Added `make -C kernel ARCH=arm64 arm64-run-input`, which attaches
  `virtio-tablet-device` and `virtio-keyboard-device` in QEMU with
  `-global virtio-mmio.force-legacy=off`. QEMU's default legacy devices report
  version 1 in the MMIO header; the driver only handles the modern version-2
  register layout, so the flag is what makes the two devices actually appear.
- Passed the boot DTB in `x0` through `boot.S` to `kernel_main()` and added a
  freestanding FDT reader. The first version read `off_dt_strings` from the
  wrong header offset, so every property name was empty and detection silently
  returned nothing; `make -C kernel rpi-check` now pins the header layout and
  `ranges` translation against real DTBs.
- Kept the entry stub first in both linker scripts. Without that, the flat
  `virt` image began with `serial_select()` and the guest jumped into zeros,
  while the Pi image began with `rpi_detect()`.
- Dropped the Pi build from the firmware's EL2 entry to EL1 with
  `HCR_EL2.RW=1`, so the EL1 page tables and runtime device mappings are the
  ones actually used. Before that, the kernel ran at EL2 with its MMU off and
  the mapping code was dead weight. Serial baud divisors are now derived from
  the discovered clock: the old hardcoded 13/1 was only right for QEMU's
  24 MHz virt UART, and would have made a real 3 MHz BCM283x PL011 run at
  roughly 14k baud.

## 3. What is missing, in priority order

These are the concrete next steps for broader hardware support. Each item is
based on an existing stub or an absent mechanism in the tree.

1. **GICv2/v3 initialisation and EOI.** `kernel/arch/arm64/handlers.c` has an
   empty `irq_handler()` and a printing `irq_init()` stub. Needed before any
   interrupt-driven driver (timer, virtio, USB) can work. *Medium-to-large.*
2. **Broaden FDT coverage.** The current reader handles root `compatible`,
   `/chosen/stdout-path`, and one compatible node's first `reg` translated
   through `ranges`. Interrupts, phandle-based clocks, aliases and multi-range
   devices are still missing, so most `virt` devices remain hardcoded.
   *Medium.*
3. **Raspberry Pi input and storage.** The console works, but there is no USB
   host/HID or SD-card driver, so a Pi boots to a serial shell with no
   keyboard or persistent filesystem. *Large.*
4. **Virtio-net / virtio-blk.** `kernel/drivers/virtio_net.c` exists but
   includes x86_64 port-I/O and PCI headers; the shared PCI scan in ARM64 could
   feed a portably rewritten version. *Medium.*
5. **Interrupt-driven input.** The virtio-input driver is polled. Once (1)
   exists, switch to descriptor-used-ring interrupts. *Medium.*
6. **Userspace on ARM64.** Blocked by x86 assembly in `crt0.S`, `int $0x80`
   syscall wrappers in `unistd.h`/`socket.h`, and `OUTPUT_FORMAT(elf64-x86-64)`
   in the linker scripts. *Large.*
7. **Real-device display beyond VideoCore.** `display.c` now accepts either
   QEMU ramfb or a Pi framebuffer allocated through the mailbox, but a generic
   DT `simple-framebuffer` or DRM driver is still needed for other boards and
   for accelerated/high-resolution modes. *Large.*

## 4. Your device specifically

The reported host is **Arch Linux ARM aarch64, Linux 6.12.0-andronix, Snapdragon
SM8250, 2880x1800 @ 144 Hz, Mesa llvmpipe**. In the current tree:

- **As a build host:** supported. `make -C kernel ARCH=arm64 all` and all
  host-side `make check` targets run natively on aarch64 Linux. The x86_64
  target also cross-compiles once the `x86_64-unknown-none` Rust target is
  installed (see [BUILDING.md](BUILDING.md)).
- **As a boot target:** not supported natively. The `virt` kernel only runs
  under `qemu-system-aarch64 -machine virt`; it has no GIC initialisation, no
  SM8250 display driver and no userland. The separate Pi build can boot on
  Raspberry Pi hardware, but not on the Snapdragon panel.

The 2880x1800 panel and the SM8250's peripherals are not described anywhere in
the kernel. Adding them starts with a DTB profile plus real panel/clock/GIC
drivers (items (1)-(3) above), not with changing the 1024x600 ramfb constants.
The Pi mailbox framebuffer path is deliberately separate from that work.

# --TECH4EVERY
# -CREATOR OF CODEOS/ZIRCON