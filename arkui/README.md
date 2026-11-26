# ArkUI runtime (in-tree)

This directory used to be an empty git submodule pointing at OpenHarmony's
`arkui_ace_engine`. It is now a small, real ArkUI-style runtime that is part of
CodeOS's own UI stack: the sources here are compiled into the `/bin/ace-layout`
userspace ELF and can paint into CodeOS desktop windows through the WM bridge.

## What is here

| path | role |
|---|---|
| `include/arkui.h` | public C API: node tree, styles, layout, canvas, input |
| `src/arkui_tree.c` | node construction, lookup, bounds, style helpers |
| `src/arkui_layout.c` | bottom-up measure + top-down place for Column/Row/Stack |
| `src/arkui_render.c` | tree walk that emits abstract rect/text paint commands |
| `src/arkui_event.c` | hit testing, pointer and key delivery |
| `codeos/arkui_wm.{c,h}` | canvas backend for CodeOS fds 3/4 (`SYSCALL_WM_ATTACH`) |
| `codeos/ace_layout.c` | `/bin/ace-layout` payload: geometry report + live window |
| `tests/layout_test.c` | host-side layout/render/input checks + negative control |
| `Makefile` | hosted build/test (`make check`) |

The engine is deliberately freestanding C: no C++ runtime, no exceptions, no
TLS, no floats, and a fixed 16-child table so no allocator is needed beyond the
userspace libc's bump allocator. The same sources are compiled by
`kernel/userspace/Makefile` with `crt0.o`, the freestanding libc objects and
`link.ld` used by every other CodeOS program.

## How it connects to the desktop

1. `kernel/userspace/Makefile` compiles these sources into `userspace/ace-layout`.
2. `kernel/Makefile` embeds that ELF as `/bin/ace-layout`.
3. `kernel/kernel/ace_probe.c` runs it at boot and again when the desktop's
   **ACE UI** app is launched from `qt6/panels/qt_panels_manager.cpp` (launcher
   tile or `Super+A`). Checkouts without the prebuilt Qt archives get the same
   entry point from `kernel/kernel/fb_desktop.c`: a dock tile and `Super+A`
   on the framebuffer fallback desktop both call `ace_probe_run()`.
4. `arkui/codeos/arkui_wm.c` calls `sys_wm_attach()`, opens a window with
   `WM_CREATE_WIN`, paints through `WM_FILL_RECT`/`WM_DRAW_STR`, presents with
   `WM_FLUSH`, and reads key/mouse/close events from fd 4.

At boot there is no compositor yet, so the payload prints its geometry report
and exits. On the desktop it attaches to the WM bridge and paints the same tree
into a window, redrawing when a tile is clicked or a key is pressed. It quits on
`q` or a close event, with a 30-second safety bound.

## Verification

```sh
make -C arkui check          # layout/render/input plus a failing mutant
make ace-check               # host checks + embedded ELF marker checks
make ace-boot-check          # boots headless and asserts boot + `ace layout`
make ace-wm-check            # boots with a framebuffer, presses Super+A, checks live WM paint
```

`arkui/Makefile` builds `layout_test` and `layout_test_mutant` from the same
sources. The mutant deliberately breaks one measurement; `check` fails if it
ever passes, so the green result is not a tautology.
