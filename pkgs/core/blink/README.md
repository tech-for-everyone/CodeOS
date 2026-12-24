# Blink port (CodeOS, no-POSIX) — step by step

This directory is the **incremental port** of Chromium Blink code into CodeOS.

Constraints:
- no POSIX/libc dependency in ported core (freestanding / CodeOS shims only)
- keep upstream Chromium Blink source as reference under `third_party/chromium/` (sparse checkout, untracked)
- port real Blink source files with minimal logic changes; shim only platform/base deps

## Step 1 (done): WTF ASCII ctype
- Ported (unchanged): `third_party/blink/renderer/platform/wtf/text/ascii_ctype.h`
- Shims: `base/check_op.h`, `third_party/blink/renderer/platform/wtf/wtf_export.h`, `third_party/blink/renderer/platform/wtf/text/wtf_uchar.h`
- Test: `pkgs/core/blink/tests/ascii_ctype_test.cc` → `blink ascii_ctype port: ok`

## Step 2 (done): WTF size/ASCII fast path foundation
- Ported (unchanged): `third_party/blink/renderer/platform/wtf/wtf_size_t.h`
- Ported (unchanged): `third_party/blink/renderer/platform/wtf/text/character_visitor.h`
- Ported (unchanged): `third_party/blink/renderer/platform/wtf/text/ascii_fast_path.h`
- Ported (unchanged): `third_party/blink/renderer/platform/wtf/text/ascii_fast_path.cc`
- CodeOS shims (no POSIX): `base/numerics/safe_conversions.h`, `base/compiler_specific.h`, `base/dcheck_is_on.h`, `base/containers/span.h` (minimal), `build/build_config.h`
- Tests:
  - `pkgs/core/blink/tests/wtf_size_t_test.cc` → `blink wtf_size_t port: ok`
  - `pkgs/core/blink/tests/ascii_fast_path_test.cc` (+ `ascii_fast_path.cc`) → `blink ascii_fast_path port: ok`

## Step 3 (started): allocator shim
- CodeOS shim: `third_party/blink/renderer/platform/wtf/allocator/allocator.h` (USING_FAST_MALLOC/DISALLOW_NEW/STATIC_ONLY, no PartitionAlloc/POSIX)
- Test: `pkgs/core/blink/tests/allocator_shim_test.cc` → `blink allocator shim: ok`

## Next
- Port `wtf/text/string_hasher` (needs rapidhash dep/shim decision) + `wtf/text/string_impl` dependencies.
- Add freestanding/CodeOS allocator backend (hook to kernel/user allocator).
- Port minimal HTML tokenizer + DOM-lite nodes for OpenWeb.
- Wire ported Blink slice into OpenWeb `OW_ENGINE_BLINK` path (native/litehtml fallback remains).
