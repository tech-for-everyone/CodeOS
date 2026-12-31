.section .text.boot
.global _start
.extern riscv64_kernel_main

/* QEMU virt RISC-V: OpenSBI jumps to kernel at 0x80200000 in S-mode, a0=hartid, a1=dtb */
_start:
    /* Disable interrupts */
    csrw sie, zero
    csrw sip, zero

    /* Only boot hart 0 */
    bnez a0, .Lpark

    /* Save DTB pointer */
    mv s0, a1

    /* Set up stack */
    la sp, stack_top

    /* Clear BSS */
    la t0, _bss_start
    la t1, _bss_end
1:
    bgeu t0, t1, 2f
    sd zero, 0(t0)
    addi t0, t0, 8
    j 1b
2:
    /* Install trap vector */
    la t0, trap_vector
    csrw stvec, t0

    /* Call C entry (a0=hartid, a1=dtb) */
    li a0, 0
    mv a1, s0
    call riscv64_kernel_main

.Lhalt:
    wfi
    j .Lhalt

.Lpark:
    wfi
    j .Lpark

.section .bss
.align 16
stack:
    .skip 32768
stack_top:
