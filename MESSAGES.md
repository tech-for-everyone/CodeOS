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
