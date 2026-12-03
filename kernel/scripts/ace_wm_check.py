#!/usr/bin/env python3
"""Framebuffer check for the ArkUI window bridge.

`ace_boot_check.py` proves the engine runs at boot and from the shell, but it
boots with `-vga none`, where there is no compositor: `ACEOS wm attach 0` is
correct there. This check boots with a real VGA framebuffer and presses `Super+A` from one
of the two desktops. By default it boots a throwaway copy of the ISO whose
Limine default is the framebuffer fallback, avoiding timed menu keys; its
chrome is sampled before and after: console scrolling and a client window must not
erase the bar/dock, the shortcut must not echo 'a' at the shell prompt, and
ArkUI paint must stay out of the reserved strips. With `--qt` it boots the
canonical Qt desktop from the shipped ISO instead and verifies its own launch
line and key event.
Both paths assert that the *same* ELF attaches to the user window bridge
(`ACEOS wm attach 1`), opens a window, and paints the ArkUI scene into pixels
QEMU reads back through `screendump`.

Usage:
    ace_wm_check.py [--iso ISO] [--timeout N] [--qt] [--negate]

The four asserted colours are deliberately the asymmetric ones in the scene
(`b`, `c`, `d`, `e`). `a` has R == B, so its byte-reversed value is identical
and would not detect a channel-order mistake.
"""
import argparse
import importlib.util
import os
import re
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
SHOT = os.path.join(HERE, "shot.py")
spec = importlib.util.spec_from_file_location("codeos_shot", SHOT)
shot = importlib.util.module_from_spec(spec)
spec.loader.exec_module(shot)

PAINT = {
    "b": (92, 224, 160),
    "c": (240, 192, 32),
    "d": (96, 144, 240),
    "e": (176, 96, 224),
}
MIN_PIXELS = 400
REJECT = ["!!! PF at RIP", "OWPANIC", "PANIC"]
DESKTOP_LAUNCH = {
    "fallback": "fb-ui: ACE UI: launching /bin/ace-layout",
    "qt": "Qt6: ACE UI: launching /bin/ace-layout",
}


def read_ppm(path):
    """Return (width, height, packed RGB bytes) of a binary P6 PPM."""
    with open(path, "rb") as f:
        data = f.read()
    if not data.startswith(b"P6"):
        raise ValueError(f"{path}: not a binary PPM")
    fields, pos = [], 2
    while len(fields) < 3:
        while pos < len(data) and data[pos:pos + 1].isspace():
            pos += 1
        if data[pos:pos + 1] == b"#":
            while pos < len(data) and data[pos] != 0x0A:
                pos += 1
            continue
        start = pos
        while pos < len(data) and not data[pos:pos + 1].isspace():
            pos += 1
        fields.append(int(data[start:pos]))
    pos += 1  # exactly one whitespace after maxval
    w, h, maxval = fields
    if maxval != 255:
        raise ValueError(f"{path}: unsupported maxval {maxval}")
    rgb = data[pos:pos + w * h * 3]
    if len(rgb) != w * h * 3:
        raise ValueError(f"{path}: truncated PPM")
    return w, h, rgb


def pixel(rgb, w, x, y):
    i = (y * w + x) * 3
    return (rgb[i] << 16) | (rgb[i + 1] << 8) | rgb[i + 2]


def chrome_samples(w, h):
    """Pixels that must stay desktop chrome before and after a launch."""
    return {
        "top bar": (0x1C1C20, w // 2, 8),
        "top rule": (0x3A3A40, w // 2, 31),
        "dock strip": (0x222226, 20, h - 40),
        "dock rule": (0x34343A, 20, h - 80),
        "ACE tile": (0x0A84FF, (w - 288) // 2 + 13, h - 40),
    }


def count_colors_in_rows(rgb, w, y0, y1):
    """Count the ArkUI scene's probe colours inside a pixel row range."""
    counts = {name: 0 for name in PAINT}
    for y in range(y0, y1):
        base = y * w * 3
        for x in range(w):
            i = base + x * 3
            px = (rgb[i], rgb[i + 1], rgb[i + 2])
            for name, want in PAINT.items():
                if px == want:
                    counts[name] += 1
    return counts


def count_colors(rgb):
    counts = {name: 0 for name in PAINT}
    for i in range(0, len(rgb), 3):
        px = (rgb[i], rgb[i + 1], rgb[i + 2])
        for name, want in PAINT.items():
            if px == want:
                counts[name] += 1
    return counts


def fallback_iso(src, tmp):
    """Return an ISO that boots entry 5 (Shell + Framebuffer) by default.

    Sending Down/Return over QMP works only if the keys land inside Limine's
    short menu window.  When they do not, Limine silently boots the default
    Qt entry; even when they do, the menu redraws make the timing dependent on
    host load.  Patching the menu config in a throwaway copy is deterministic
    and leaves the shipped ISO untouched.  The kernel boot line is still
    asserted below, so a wrong entry cannot pass quietly.
    """
    kernel_dir = os.path.dirname(HERE)
    stage = os.path.join(tmp, "iso-root")
    out = os.path.join(tmp, "fallback.iso")
    subprocess.run(["xorriso", "-osirrox", "on", "-indev", src,
                    "-extract", "/", stage], check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    conf = os.path.join(stage, "boot", "limine.conf")
    with open(conf, encoding="utf-8") as f:
        text = f.read()
    patched, n_entry = re.subn(r"(?m)^default_entry:\s*\d+",
                               "default_entry: 5", text, count=1)
    patched, n_timeout = re.subn(r"(?m)^timeout:\s*\d+", "timeout: 1",
                                 patched, count=1)
    if n_entry != 1 or n_timeout != 1:
        raise RuntimeError(f"{conf}: missing default_entry/timeout")
    with open(conf, "w", encoding="utf-8") as f:
        f.write(patched)
    subprocess.run(["xorriso", "-as", "mkisofs", "-b", "limine-bios-cd.bin",
                    "-no-emul-boot", "-boot-load-size", "4",
                    "-boot-info-table", "--efi-boot", "limine-uefi-cd.bin",
                    "-efi-boot-part", "--efi-boot-image",
                    "--protective-msdos-label", stage, "-o", out],
                   check=True, stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL)
    subprocess.run([os.path.join(kernel_dir, "bootloader", "limine-deploy"),
                    "bios-install", out], check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--iso", default=os.path.join(os.path.dirname(HERE),
                                                  "codeos-1.0.iso"))
    ap.add_argument("--timeout", type=int, default=600)
    ap.add_argument("--qt", action="store_true",
                    help="check the Qt desktop instead of the fb fallback")
    ap.add_argument("--negate", action="store_true")
    args = ap.parse_args()
    desktop = "qt" if args.qt else "fallback"
    launch_marker = DESKTOP_LAUNCH[desktop]
    ready_marker = ("Qt6: Full desktop running" if args.qt else "root#")

    tmp = tempfile.mkdtemp(prefix="acewm")
    serial = os.path.join(tmp, "serial.log")
    sock = os.path.join(tmp, "qmp.sock")
    ppm = os.path.join(tmp, "frame.ppm")

    boot_iso = fallback_iso(args.iso, tmp) if not args.qt else args.iso
    qemu = shot.qemu_argv(iso=boot_iso, serial=serial, sock=sock)
    proc = subprocess.Popen(qemu, stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
    failures = []
    colors = {}
    try:
        time.sleep(2)
        q = shot.Qmp(sock)

        def log():
            if not os.path.exists(serial):
                return ""
            with open(serial, errors="replace") as f:
                return f.read()

        deadline = time.time() + args.timeout
        while time.time() < deadline:
            if ready_marker in log():
                break
            time.sleep(1)
        else:
            failures.append(f"did not reach {ready_marker!r}")

        if not args.qt and "boot: no-desktop" not in log():
            failures.append("did not boot the Shell + Framebuffer entry")

        if not failures and not args.qt:
            # Before launching, prove the fallback desktop owns its chrome:
            # force the console to scroll below, then sample the bar and dock.
            q.cmd("send-key", keys=[{"type": "qcode", "data": "ret"}] * 40)
            time.sleep(1)
            q.screendump(ppm)
            w, h, rgb = read_ppm(ppm)
            for name, (want, x, y) in chrome_samples(w, h).items():
                got = pixel(rgb, w, x, y)
                if got != want:
                    failures.append(f"{name} was #{got:06x}, want #{want:06x}")

        mark = len(log())
        if not failures:
            # send-key with both codes makes QEMU press Super, then A, then
            # release both.  The fb pump drains its keyboard ring and the
            # shell drops Super-modified keys; the Qt platform plugin turns
            # the same presses into a Meta-modified Key_A event.
            r = q.cmd("send-key", keys=[{"type": "qcode", "data": "meta_l"},
                                        {"type": "qcode", "data": "a"}],
                      **{"hold-time": 100})
            if "error" in r:
                failures.append(f"Super+A send-key failed: {r['error']}")

        deadline = time.time() + 30
        while time.time() < deadline:
            after = log()[mark:]
            if "ACEOS wm window" in after and "ACEOS wm attach" in after:
                break
            time.sleep(0.5)
        after = log()[mark:]
        for needle in (launch_marker, "ACEOS wm attach 1",
                       "ACEOS wm window 1"):
            if needle not in after:
                failures.append(f"missing desktop launch line: {needle}")
        if args.qt:
            keys = [int(m) for m in re.findall(r"KEY: key=65 mods=(\d+)", after)]
            # eventFilter prints Qt::KeyboardModifiers, where Meta is
            # 0x10000000 -- not the kernel's bit 8.
            if not keys or not any(mods & 0x10000000 for mods in keys):
                failures.append("Qt desktop did not see Meta+A")
            if "Qt6: ACE UI: could not start" in after:
                failures.append("Qt desktop could not start the ArkUI process")
        elif re.search(r"(?:^|[\n\r])a(?=fb-ui: ACE UI: launching)", after):
            failures.append("Super+A leaked an 'a' to the shell prompt")

        # The desktop double-buffers, so a single dump can catch the wrong
        # buffer. Poll until the scene's colours appear or the window exits.
        deadline = time.time() + 20
        frame = None
        while time.time() < deadline:
            q.screendump(ppm)
            frame = read_ppm(ppm)
            colors = count_colors(frame[2])
            if all(colors.get(name, 0) >= MIN_PIXELS for name in PAINT):
                break
            time.sleep(0.5)
        if colors:
            for name, got in colors.items():
                if got < MIN_PIXELS:
                    failures.append(f"too few {name} tiles painted: {got}")
        else:
            failures.append("could not read a framebuffer frame")
        if frame and not args.qt:
            # The Qt desktop has a different chrome layout; its own screenshot
            # checks live in chrome_check.py.  Here the contract is only that
            # ArkUI paints a live WM window without erasing the fb fallback's
            # reserved strips, which is what these samples assert.
            w, h, rgb = frame
            for name, (want, x, y) in chrome_samples(w, h).items():
                got = pixel(rgb, w, x, y)
                if got != want:
                    failures.append(f"{name} was overwritten after launch: #{got:06x}")
            for name, want in (("top chrome", (0, 32)),
                               ("dock chrome", (h - 80, h))):
                leaked = sum(count_colors_in_rows(rgb, w, *want).values())
                if leaked:
                    failures.append(f"ArkUI paint leaked into {name}: {leaked} px")

        body = log()
        for marker in REJECT:
            if marker in body:
                failures.append(f"rejected serial line: {marker}")
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()

    ok = not failures
    if args.negate:
        ok = not ok
    if ok:
        print("PASS: ArkUI launched from the desktop and painted a live WM window")
        return 0
    print("FAIL: ArkUI framebuffer window check")
    for failure in failures:
        print(f"  {failure}")
    if colors:
        print(f"  painted pixels: {colors}")
    return 1


if __name__ == "__main__":
    sys.exit(main())
