// CodeOS Blink-port shim: mirrors Blink's wtf_uchar.h for freestanding builds.
#ifndef THIRD_PARTY_BLINK_RENDERER_PLATFORM_WTF_TEXT_WTF_UCHAR_H_
#define THIRD_PARTY_BLINK_RENDERER_PLATFORM_WTF_TEXT_WTF_UCHAR_H_

#include <stdint.h>

using UChar = char16_t;
using UChar32 = int32_t;

static_assert(sizeof(UChar) == 2, "UChar should be two bytes");

namespace blink {
using LChar = unsigned char;
}  // namespace blink

#endif
