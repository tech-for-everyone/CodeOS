# Running CodeOS in a Virtual Machine

This guide covers QEMU (the primary test target), VirtualBox and libvirt. Build
the images first using [BUILDING.md](BUILDING.md).

## 1. QEMU — x86_64

### Quick start

```sh
./run.sh                 # prompts: 1) x86_64 or 2) arm64, then builds + boots
./run.sh -a x86_64       # skip the prompt and boot the full ISO
./run.sh -a arm64 -n     # CodeOS ARM64 kernel, headless
./run.sh -a arm64 -z     # Zircon mobile demo instead of CodeOS
./run.sh -s              # rebuild is skipped; boot the existing image
./run.sh -m 1G -c 8      # 1 GiB RAM, 8 cores
./run.sh -n              # headless, serial on stdio
```

With no `-a` and no `CODEOS_ARCH`, `run.sh` asks whether to build `x86_64` or
`arm64` and then compiles that architecture before launching QEMU. For scripts
and non-interactive shells, set `CODEOS_ARCH` or pass `-a`; the fallback is
`x86_64`. The x86_64 path builds `kernel` + the Limine ISO and runs
`make ncvm-check` before booting so a broken VM backend cannot produce a
misleading green boot. The arm64 path builds `make -C kernel ARCH=arm64 all`
and boots `codeos-1-kernel-arm64.bin` with ramfb and virtio input. `-z` sets
`ARM64_UI=zircon` and boots `codeos-1-kernel-arm64-zircon.bin` instead.

`run.sh` derives all paths from its own location, detects `/dev/kvm` for the
x86_64 target (arm64 always uses TCG), and attaches `disk.img` when present.

### Make targets

From the repository root or with `make -C kernel <target>`:

| Target | What it boots |
|---|---|
| `run` | Kernel directly via `-kernel`, with the legacy data disk |
| `run-iso` | Live ISO + `disk.img` attached as IDE |
| `run-iso-nographic` | Live ISO, serial only |
| `run-iso-uefi` | Live ISO with OVMF firmware |
| `run-full` | Kernel with the full device set (AHCI, USB, network) |
| `run-gpu` | Kernel with `virtio-gpu-pci` |
| `run-uefi` | Kernel with OVMF |
| `run-sb` | Secure-boot chain (requires `sb-vars` setup) |
| `run-installed` | The persistent image from `install-image` |

### The disk image must be attached explicitly

The ISO **contains** a copy of `disk.img`, but the kernel has no ISO9660 or
loop-device support, so it cannot read that copy. Every `run-iso*` target adds:

```
-drive file=kernel/disk.img,format=raw,if=ide
```

If you launch QEMU by hand, include that argument or the boot log will show
`storage: no block device found`.

### Manual boot command (serial-only, deterministic)

This is the command used by the boot checks:

```sh
qemu-system-x86_64 -machine pc -m 1G -smp 2 -vga none -nographic -monitor none \
    -boot order=d -cdrom kernel/codeos-1.0.iso \
    -drive file=kernel/disk.img,format=raw,if=ide -no-reboot 2>&1 \
  | sed -e 's/\x1b\[[0-9;]*[A-Za-z]//g' > /tmp/boot.log
```

Use `-machine pc -vga none` for serial capture: with `-vga std` the kernel
initialises VBE and the serial log goes quiet before the storage phase.

Expected markers:

- `block: ATA disk detected (129 MB, ...)`
- The output of `/scripts/test1.script` and `/scripts/complex.script`
- `codefs: bad magic ... / codefs: mount failed` is **expected** — it is the
  fallback to ext2, not a second fault. `script: cannot open ...` is the real
  failure.

### Networking

The default QEMU network is user-mode with host forwards:

```
-netdev user,id=net0,hostfwd=tcp::7070-:80,hostfwd=tcp::2222-:22 -device e1000,netdev=net0
```

Guest port 80 is reachable from the host at `localhost:7070`, and guest SSH at
`localhost:2222`.

## 2. QEMU — ARM64 (`virt` machine)

The ARM64 kernel is a minimal, QEMU-`virt`-specific image. It does not build an
ISO; boot the ELF directly with `-kernel`. By default the image is the
**CodeOS ARM64 shell**; add `ARM64_UI=zircon` when building to get the
standalone Zircon mobile UI instead (a separate binary name keeps the two from
overwriting each other).

```sh
make -C kernel ARCH=arm64 all
```

| Target | Command it runs |
|---|---|
| `arm64-run` | `qemu-system-aarch64 -machine virt -cpu max -m 512M -serial stdio -kernel ...` |
| `arm64-run-nographic` | Same, `-nographic` |
| `arm64-run-display` | Adds `-device ramfb` for a graphical framebuffer |
| `arm64-run-input` | Adds `ramfb`, two virtio devices, and `-global virtio-mmio.force-legacy=off` |

The input driver polls two sources: the PL011 serial console as a keyboard,
and the virtio-mmio window at `0x0A000000` for tablet/keyboard devices. Use
`arm64-run-input` to exercise the full path; the other targets only have the
serial keyboard fallback. The `-global virtio-mmio.force-legacy=off` flag is
required: QEMU defaults to legacy virtio-mmio (version 1), while the driver
implements the modern version-2 register layout. Without it the devices are
present in the machine but the probe reports `0 virtio devices`.

Manual equivalent:

```sh
qemu-system-aarch64 -machine virt -cpu max -m 512M -serial stdio \
    -global virtio-mmio.force-legacy=off \
    -device ramfb \
    -device virtio-tablet-device \
    -device virtio-keyboard-device \
    -kernel kernel/codeos-1-kernel-arm64.bin
```

### Capturing the ARM64 framebuffer headlessly

`arm64-run-display-nogui` boots with `-display none -device ramfb`, writes the
serial log to `/tmp/codeos-arm64-serial.log`, and opens a QMP socket at
`/tmp/codeos-arm64-qmp.sock`. You can then request a screenshot:

```sh
printf '{"execute":"screendump","arguments":{"filename":"/tmp/codeos-arm64.ppm"}}\n' \
  | socat - UNIX-CONNECT:/tmp/codeos-arm64-qmp.sock
```

### ARM64 assumptions

The kernel hardcodes the QEMU `virt` memory map: PL011 at `0x09000000`, PL031
at `0x09010000`, fw_cfg at `0x09020000`, virtio-mmio at `0x0A000000`, ramfb
framebuffer at `0x41000000` (1024x600), and PCIe ECAM at `0x4010000000`. It
passes the DTB from `x0` to `kernel_main()`, but the `virt` HAL does not use it
to locate those devices, so the addresses must match the emulated machine.
See [HARDWARE.md](HARDWARE.md).

### Raspberry Pi machines (`kernel8.img`)

The Pi build is a separate flat image loaded at `0x80000`; it is not an ELF and
does not use the `virt` linker script or boot object:

```sh
make -C kernel arm64-rpi
make -C kernel arm64-rpi-run       # raspi3b, serial stdio
make -C kernel arm64-rpi4-run      # raspi4b, serial stdio
```

Pi 5 uses the ncvm fork's in-tree `raspi5` machine (upstream QEMU has no
such machine):

```sh
cd ncvm && bash build-codeos.sh aarch64   # once, to build the fork
./ncvm/bin/ncvm -pi5                       # minimal BCM2712 boot, serial shell
```

Manual equivalents (QEMU 11.x):

```sh
qemu-system-aarch64 -machine raspi3b -cpu cortex-a53 -m 1G \
    -serial stdio -display none \
    -dtb kernel/dts/raspi3b.dtb \
    -kernel kernel/codeos-1-kernel-rpi.flat.bin

qemu-system-aarch64 -machine raspi4b -cpu cortex-a72 -m 2G \
    -serial stdio -display none \
    -dtb kernel/dts/raspi4b.dtb \
    -kernel kernel/codeos-1-kernel-rpi.flat.bin
```

QEMU's raspi machines do **not** make a DTB available to the guest —
`-machine raspi3b,dumpdtb=...` reports "This machine doesn't have an FDT" — so
`-dtb` must be passed explicitly. The checked-in blobs under `kernel/dts/`
describe the same UART, mailbox and `ranges` layout as real firmware. The Pi
entry stub receives control at EL2 with EL2's MMU off, then sets `HCR_EL2.RW`
and returns to EL1 so the EL1 device mappings are live. On real hardware the
firmware supplies the DTB in `x0`; copy the flat image to the boot partition
as `kernel8.img` with `arm_64bit=1` and `enable_uart=1` in `config.txt`. Pi Zero
2 W normally selects the aux mini UART (`serial1`), so use 115200 8N1. QEMU
raspi machines have no VideoCore GPU, so the mailbox framebuffer probe fails
and the guest stays serial-only there.

`make -C kernel rpi-check` builds the checked-in DTBs with `dtc` and runs the
real FDT/Pi discovery sources on the host; it is wired into the root
`make check`. It skips gracefully when `dtc` is not installed.

### ncvm (in-tree minimal QEMU)

The bundled `ncvm/` fork also boots the Pi image. Its aarch64 emulator keeps
both `virt` and the raspi machines; build it once with:

```sh
cd ncvm && bash build-codeos.sh aarch64
```

Then either let the launcher find the kernel/DTB automatically:

```sh
./ncvm/bin/ncvm --pi 3b        # or 4b / 5 / zero2w
./ncvm/bin/ncvm -pi4           # alias for --pi 4b
./ncvm/bin/ncvm -pi5           # boot on the in-tree raspi5 machine
```

or use the binary directly with the same manual command as above (replacing
`qemu-system-aarch64` with `ncvm/bin/ncvm-aarch64`). The Rust ncvm portal
device is x86_64-only, so the aarch64 build is pure C. QEMU v10.2.4 needs
`CONFIG_OR_IRQ=y` and `CONFIG_UNIMP=y` in addition to `CONFIG_RASPI=y` —
both are set in `ncvm/configs/devices/aarch64-softmmu/codeos.mak`.

Upstream QEMU 11.x has no `raspi5`, so the ncvm fork adds a minimal
`hw/arm/raspi5.c` machine instead of trying to reuse `raspi4b` (where the
Pi 5 console UART at `0x107d001000` is unmapped and produces no output).
The stub machine provides RAM at address 0, a PL011 console at
`0x107d001000` and a mailbox window at `0x107c013880`; it intentionally does
not model BCM2712 PCIe, GPIO, clocks or a VideoCore GPU. That is sufficient
for the CodeOS Pi 5 kernel/DTB to reach its serial shell with `ncvm -pi5`.

## 3. VirtualBox

```sh
make -C kernel run-vbox
```

This provisions a `CodeOS` VM via `vbox.sh --headless`, with NAT networking and
the data disk attached as IDE. You can also create it manually with the Live
ISO as a CD device. CodeOS's Limine bootloader uses BIOS/MBR, so create the VM
with BIOS firmware (not EFI) unless you are using the `run-iso-uefi` OVMF path.

## 4. libvirt / virt-manager

```sh
make -C kernel virt-install     # creates the 'codeos-1' domain from the ISO
make -C kernel virt-manager     # opens the GUI
```

The domain boots from the ISO with a VNC display on `127.0.0.1`. Attach
`kernel/disk.img` as an IDE disk if you want the writable volume.

## 5. Headless verification tips

- Strip ANSI escapes from serial logs with
  `sed -e 's/\x1b\[[0-9;]*[A-Za-z]//g'`.
- `-no-reboot` makes a triple fault exit instead of silently restarting; a QEMU
  exit code of 124 from `timeout` means "still running", while an immediate 0
  with no log can mean a reset.
- The desktop has no working PS/2 mouse, so drive it with the keyboard:
  `meta_l+ret` launches an app, `meta_l+t` toggles tiling, `meta_l+space` opens
  the launcher.
- For a shell-only boot with a framebuffer, use limine entry 5
  (`CodeOS (Shell + Framebuffer)`), selected by the `no-desktop` cmdline flag.

## 6. Troubleshooting

**`storage: no block device found`**
You did not attach `kernel/disk.img`. Add the `-drive ...` argument shown above.

**ARM64 boot stops after a few serial lines**
Check that you used `-machine virt` with the default
`codeos-1-kernel-arm64.flat.bin`. Its hardcoded device addresses are only
valid for that machine type. To boot a raspi machine, use the separate
`codeos-1-kernel-rpi.flat.bin` image plus an explicit `-dtb` (see above).
QEMU raspi3b requires `-m 1G` and raspi4b requires `-m 2G`. Use
`qemu-system-aarch64`; VirtualBox on an x86_64 host cannot boot an AArch64
`kernel8.img`, so it is not a fallback for these images.

**No virtio tablet/keyboard events**
Use `arm64-run-input`, and make sure the build includes `arch/arm64/input.o`
(it was added to the ARM64 source list). The page tables map the virtio-mmio
window as device memory; an older binary without that fix will read RAM there.

**QEMU says `/dev/kvm` permission denied**
Add your user to the `kvm` group, or run without acceleration. `run.sh`
automatically falls back to TCG when `/dev/kvm` does not exist.

**No display under Termux**
Install `termux-x11-nightly` and export `DISPLAY=:0`, or use the
`*-nographic` targets and watch the serial log.
