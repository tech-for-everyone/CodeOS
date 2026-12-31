#include "stdio.h"
#include "unistd.h"

int main(void) {
    puts("xoratest: hello from a .xora-packaged CodeOS app");
    printf("pid=%d\n", sys_getpid());
    return 0;
}
