#include "../kernel/types.h"
#include "../kernel/kprintf.h"

void riscv64_trap_handler(uint64_t scause, uint64_t sepc, uint64_t stval, void *frame) {
    (void)frame;
    kprintf("RISC-V trap: scause=0x%lx sepc=0x%lx stval=0x%lx\n", scause, sepc, stval);
    kprintf("  (staged RISC-V port: no trap recovery; halting)\n");
    for (;;) { __asm__ volatile("wfi" ::: "memory"); }
}
