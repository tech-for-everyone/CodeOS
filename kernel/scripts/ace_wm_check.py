#!/usr/bin/env python3
"""Framebuffer check for the ArkUI window bridge.

`ace_boot_check.py` proves the engine runs at boot and from the shell, but it
boots with `-vga none`, where there is no compositor: `ACEOS wm attach 0` is
correct there. This check boots with a real VGA framebuffer and presses the
fallback desktop's `Super+A` launcher shortcut (the same entry point the Qt
desktop's "ACE UI" tile uses). It asserts that the *same* ELF attaches to the
user window bridge (`ACEOS wm attach 1`), opens a window, and paints the ArkUI
scene into pixels QEMU reads back through `screendump`.

Usage:
    ace_wm_check.py [--iso ISO] [--timeout N] [--negate]

The four asserted colours are deliberately the asymmetric ones in the scene
(`b`, `c`, `d`, `e`). `a` has R == B, so its byte-reversed value is identical
and would not detect a channel-order mistake.
"""
import argparse
import importlib.util
import os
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
DESKTOP_LAUNCH = "fb-ui: ACE UI: launching /bin/ace-layout"


def read_ppm_rgb(path):
    """Return the packed RGB bytes of a binary P6 PPM."""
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
    return rgb


def count_colors(rgb):
    counts = {name: 0 for name in PAINT}
    for i in range(0, len(rgb), 3):
        px = (rgb[i], rgb[i + 1], rgb[i + 2])
        for name, want in PAINT.items():
            if px == want:
                counts[name] += 1
    return counts


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--iso", default=os.path.join(os.path.dirname(HERE),
                                                  "codeos-1.0.iso"))
    ap.add_argument("--timeout", type=int, default=600)
    ap.add_argument("--negate", action="store_true")
    args = ap.parse_args()

    tmp = tempfile.mkdtemp(prefix="acewm")
    serial = os.path.join(tmp, "serial.log")
    sock = os.path.join(tmp, "qmp.sock")
    ppm = os.path.join(tmp, "frame.ppm")

    qemu = shot.qemu_argv(iso=args.iso, serial=serial, sock=sock)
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
            if "root#" in log():
                break
            time.sleep(1)
        else:
            failures.append("did not reach the framebuffer shell prompt")

        mark = len(log())
        if not failures:
            # send-key with both codes makes QEMU press Super, then A, then
            # release both.  fb_desktop_tick() peeks the combined event and
            # consumes only this shortcut; the shell keeps all other keys.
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
        for needle in (DESKTOP_LAUNCH, "ACEOS wm attach 1",
                       "ACEOS wm window 1"):
            if needle not in after:
                failures.append(f"missing desktop launch line: {needle}")

        # The desktop double-buffers, so a single dump can catch the wrong
        # buffer. Poll until the scene's colours appear or the window exits.
        deadline = time.time() + 20
        while time.time() < deadline:
            q.screendump(ppm)
            colors = count_colors(read_ppm_rgb(ppm))
            if all(colors.get(name, 0) >= MIN_PIXELS for name in PAINT):
                break
            time.sleep(0.5)
        if colors:
            for name, got in colors.items():
                if got < MIN_PIXELS:
                    failures.append(f"too few {name} tiles painted: {got}")
        else:
            failures.append("could not read a framebuffer frame")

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
