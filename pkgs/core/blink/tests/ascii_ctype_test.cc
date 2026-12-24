#include "third_party/blink/renderer/platform/wtf/text/ascii_ctype.h"
#include <stdio.h>

int main() {
    using blink::IsAscii;
    using blink::IsAsciiAlpha;
    using blink::IsAsciiDigit;
    using blink::IsAsciiAlphanumeric;
    using blink::IsAsciiHexDigit;
    using blink::IsAsciiLower;
    using blink::IsAsciiUpper;
    using blink::IsAsciiSpace;
    using blink::IsAsciiSpaceWhatwg;
    using blink::ToAsciiLower;
    using blink::ToAsciiUpper;
    int fails = 0;
#define T(x) do { if (!(x)) { printf("FAIL %s\n", #x); fails++; } } while(0)
    T(IsAscii('a'));
    T(!IsAscii((char)0x80));
    T(IsAsciiAlpha('Z'));
    T(!IsAsciiAlpha('9'));
    T(IsAsciiDigit('0'));
    T(IsAsciiAlphanumeric('_') == false);
    T(IsAsciiHexDigit('f'));
    T(IsAsciiHexDigit('A'));
    T(!IsAsciiHexDigit('g'));
    T(IsAsciiLower('q'));
    T(IsAsciiUpper('Q'));
    T(IsAsciiSpace(' '));
    T(IsAsciiSpace('\n'));
    T(IsAsciiSpace('\t'));
    T(IsAsciiSpaceWhatwg(' '));
    T(!IsAsciiSpaceWhatwg('\v'));
    T(ToAsciiLower('A') == 'a');
    T(ToAsciiUpper('a') == 'A');
    T(blink::kAsciiCaseFoldTable['A'] == 'a');
    if (fails) { printf("%d fails\n", fails); return 1; }
    printf("blink ascii_ctype port: ok\n");
    return 0;
}
