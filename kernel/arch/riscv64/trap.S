.section .text
.global trap_vector
.align 4
trap_vector:
    /* Minimal trap handler: save a few regs, call C handler, then spin.
     * No usermode/syscall support yet (staged port). */
    addi sp, sp, -256
    sd ra, 0(sp)
    sd t0, 8(sp)
    sd t1, 16(sp)
    sd t2, 24(sp)
    sd a0, 32(sp)
    sd a1, 40(sp)
    sd a2, 48(sp)
    sd a3, 56(sp)
    sd a4, 64(sp)
    sd a5, 72(sp)
    sd a6, 80(sp)
    sd a7, 88(sp)
    sd s0, 96(sp)
    sd s1, 104(sp)
    csrr a0, scause
    csrr a1, sepc
    csrr a2, stval
    mv a3, sp
    call riscv64_trap_handler
1:
    wfi
    j 1b
