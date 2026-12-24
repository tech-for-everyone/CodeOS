#ifndef BASE_NUMERICS_SAFE_CONVERSIONS_H_
#define BASE_NUMERICS_SAFE_CONVERSIONS_H_
#include <stdint.h>
#include <stddef.h>
namespace base {
template <typename Dst, typename Src>
constexpr Dst checked_cast(Src value) {
    /* Minimal freestanding shim for Blink port step; real Chromium version does
     * range checking. This keeps API/shape for WTF code that only needs it. */
    return static_cast<Dst>(value);
}
template <typename Dst, typename Src>
constexpr Dst saturated_cast(Src value) { return static_cast<Dst>(value); }
template <typename Dst, typename Src>
constexpr Dst strict_cast(Src value) { return static_cast<Dst>(value); }
} // namespace base
#endif
