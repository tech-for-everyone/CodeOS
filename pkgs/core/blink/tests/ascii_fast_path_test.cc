#include "third_party/blink/renderer/platform/wtf/text/ascii_fast_path.h"
#include <stdio.h>
int main() {
    const blink::LChar chars[] = {'h','e','l','l','o'};
    base::span<const blink::LChar> s(chars, 5);
    auto attrs = blink::CharacterAttributes(s);
    if (!attrs.contains_only_ascii) return 1;
    if (!attrs.is_lower_ascii) return 2;
    const blink::LChar up[] = {'H','i'};
    base::span<const blink::LChar> s2(up,2);
    auto a2 = blink::CharacterAttributes(s2);
    if (!a2.contains_only_ascii) return 3;
    if (a2.is_lower_ascii) return 4;
    printf("blink ascii_fast_path port: ok\n");
    return 0;
}
