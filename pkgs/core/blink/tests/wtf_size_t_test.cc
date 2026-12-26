#include "third_party/blink/renderer/platform/wtf/wtf_size_t.h"
#include <stdio.h>
#include <vector>
int main() {
    blink::wtf_size_t a = 5;
    if (a != 5) return 1;
    std::vector<int> v = {1,2,3};
    blink::wtf_size_t n = blink::CheckedDistance(v.begin(), v.end());
    if (n != 3) return 2;
    if (blink::kNotFound != 0xFFFFFFFFu) return 3;
    printf("blink wtf_size_t port: ok\n");
    return 0;
}
