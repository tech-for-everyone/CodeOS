#include "third_party/blink/renderer/platform/wtf/allocator/allocator.h"
#include <stdio.h>
struct S {
  USING_FAST_MALLOC(S);
 public:
  int x;
};
struct D { DISALLOW_NEW(); public: int y; };
int main(){
    S* s = new S();
    s->x = 1;
    delete s;
    printf("blink allocator shim: ok\n");
    return 0;
}
