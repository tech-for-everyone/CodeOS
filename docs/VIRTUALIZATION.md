
***

### 📄 4. `CODEOS_VIRTUALIZATION_GUIDE.md` (Running the OS)

This file provides detailed instructions for booting CodeOS in various emulators and hypervisors.


# 🖥️ CODEOS: Virtualization Guide
This guide covers how to run CodeOS in QEMU (the primary test target), VirtualBox, and libvirt. Always build the images first using **[CODEOS_BUILDING_GUIDE.md](./CODEOS_BUILDING_GUIDE.md)**.

## 💻 QEMU (Primary Target)
The `run.sh` script handles most complexity, but here are the key options:

| Command | Description |
| :--- | :--- |
| `./run.sh` | Interactive prompt: Selects architecture and boots. |
| `./run.sh -a x86_64` | Boots the full x86\_64 ISO immediately. |
| `./run.sh -a arm64 -z` | Boots the **Zircon mobile UI** on ARM64. |
| `./run.sh -m 1G -c 8` | Boots with 1 GiB RAM and 8 CPU cores. |
| `./run.sh -n` | Boots headless (serial output only). |

**Manual QEMU Command (x86\_64, Serial Only):**
```sh
qemu-system-x86_64 -machine pc -m 1G -smp 2 -vga none -nographic -monitor none \
    -boot order=d -cdrom kernel/codeos-1.0.iso \
    -drive file=kernel/disk.img,format=raw,if=ide -no-reboot 2>&1 | sed -e 's/\x1b\[[0-9;]*[A-Za-z]//g' > /tmp/boot.log
