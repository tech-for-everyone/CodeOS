.section .text
.global _start
.extern kernel_main
.extern exception_vector

/* The QEMU virt image is linked at 0x40080000; Raspberry Pi firmware loads
 * kernel8.img at 0x80000 and RAM starts at 0x0.  The Pi build passes
 * -DCONFIG_RPI=1 to the assembler so the 1:1 map covers low memory. */
#ifdef CONFIG_RPI
.equ PHYSMEM_BASE, 0x0
#else
.equ PHYSMEM_BASE, 0x40000000
#endif

_start:
    /* x0 carries the device tree address on QEMU virt, Raspberry Pi firmware
     * and U-Boot.  Keep it in x20 until C code can consume it. */
    mov x20, x0

    /* Stack early enough for the optional DTB-pointer debug helper.  It is
     * reloaded after the MMU is enabled. */
    ldr x15, =stack_top
    mov sp, x15

#ifdef CONFIG_RPI_DEBUG
    /* Bring-up aid: print the raw boot argument over the PL011 so a QEMU
     * raspi3b/raspi4b boot can be checked before the C HAL is ready. */
    mov x0, x20
    bl debug_write_hex64
#endif

    /* QEMU may boot us at EL1 with the MMU already enabled (SCTLR_EL1.M=1)
     * using its own page tables. Disable MMU and caches first so we run on
     * flat physical addresses and our page-table writes land where the
     * translation walk will read them. */
    mrs x0, sctlr_el1
    bic x0, x0, #(1 << 0)      /* M: MMU off */
    bic x0, x0, #(1 << 1)      /* A: alignment checks off (raspi boots with A=1) */
    bic x0, x0, #(1 << 2)      /* C: data cache off */
    bic x0, x0, #(1 << 12)     /* I: instruction cache off */
    msr sctlr_el1, x0

    /* QEMU's raspi machines (and Raspberry Pi firmware) enter at EL2.  The
     * alignment check that faults clang's 16-byte stack stores is then
     * SCTLR_EL2.A, so clear it too when we are not yet at EL1. */
    mrs x1, CurrentEL
    cmp x1, #(2 << 2)
    b.ne 1f
    mrs x1, sctlr_el2
    bic x1, x1, #(1 << 1)
    msr sctlr_el2, x1
1:  isb

    /* Clear BSS (stack was set up above; it lives inside .bss) */
    ldr x0, =_bss_start
    ldr x1, =_bss_end
    sub x1, x1, x0
    mov x2, xzr
    mov x3, xzr
    mov x4, xzr
    mov x5, xzr
1:  stp x2, x3, [x0], #16
    stp x4, x5, [x0], #16
    subs x1, x1, #32
    b.gt 1b

    /* Set up exception vectors */
    ldr x15, =exception_vector
    msr vbar_el1, x15
    isb

    /* Enable FP/SIMD access at EL1 (CPACR_EL1.FPEN=0b11) so NEON/FP
     * instructions emitted by the compiler don't trap. */
    mrs x0, cpacr_el1
    orr x0, x0, #(3 << 20)
    msr cpacr_el1, x0
    isb

    /* Set up page tables and enable MMU */
    bl setup_paging
    bl enable_mmu

#ifdef CONFIG_RPI
    /* Raspberry Pi firmware (and QEMU's raspi machines) enter at EL2 with
     * EL2's MMU off.  The page tables above are for EL1, so hand control to
     * EL1 now: otherwise the device mappings added at runtime never affect
     * translation.  HCR_EL2.RW must be set or ERET enters AArch32. */
    mrs x1, CurrentEL
    cmp x1, #(2 << 2)
    b.ne .Lrpi_el1
    ldr x1, =(1 << 31)          /* HCR_EL2.RW = 1 */
    msr hcr_el2, x1
    msr cptr_el2, xzr           /* do not trap FP/SIMD at EL1 */
    ldr x15, =stack_top
    msr sp_el1, x15
    adr x2, .Lrpi_el1
    msr elr_el2, x2
    mov x2, #(0x3c5)            /* EL1h, DAIF masked */
    msr spsr_el2, x2
    isb
    eret
.Lrpi_el1:
#endif

    /* Reload stack pointer after MMU is enabled (and after the EL2 handoff). */
    ldr x15, =stack_top
    mov sp, x15

    /* Jump to kernel_main(magic, mb_info, dtb) */
    mov x0, xzr          /* magic = 0 (not multiboot) */
    mov x1, xzr          /* mb_info = NULL */
    mov x2, x20          /* device tree blob pointer from boot */
    bl kernel_main

    /* Should not return */
    b .

/* Page table structures (exported so mmu.c can add device mappings). */
.section .bss
.align 12
.global pml4
pml4:
    .skip 4096
.global pdp
pdp:
    .skip 4096
.global pd
pd:
    .skip 4096 * 16
/* Spare level-2 tables for peripherals outside the statically mapped area. */
.global pd_pool
pd_pool:
    .skip 4096 * 4
.global pd_pool_end
pd_pool_end:
stack:
    .skip 32768
stack_top:

.section .text
setup_paging:
    /* Set up page tables for 1:1 identity mapping of physical memory
     * Using 2MB block descriptors covering 0x40000000 - 0x80000000
     */

    /* PML4: entry 0 -> PDP (present + writable) */
    ldr x0, =pml4
    ldr x1, =pdp
    orr x1, x1, #0x3
    str x1, [x0]

    /* PDP: entries 0 and 1 -> PD (table descriptors at level 1)
     * Entry 0: covers VA [0x00000000, 0x40000000)
     * Entry 1: covers VA [0x40000000, 0x80000000) — kernel lives here (0x40080000)
     */
    ldr x0, =pdp
    ldr x1, =pd
    orr x1, x1, #0x3          /* [1:0]=0b11: table descriptor */
    str x1, [x0]              /* PDP[0] -> PD */
    add x0, x0, #8
    str x1, [x0]              /* PDP[1] -> PD */
#ifndef CONFIG_RPI
    add x0, x0, #(255 * 8)    /* move to PDP[256] */
    str x1, [x0]              /* PDP[256] -> PD (PCIe ECAM at 0x4010000000) */
#endif

    /* PD: map 0x40000000 to 0x80000000 with 2MB block descriptors
     * Block descriptor (level 2, 4KB granule):
     *   [1:0] = 0b01        — block descriptor (0b11 = table, 0b00 = invalid)
     *   [4:2] = 0b001       — AttrIndx=1 (MAIR[1], Normal WB)
     *   bit 10 = 1          — AF (access flag = already accessed)
     *   [13:12] = 0b10      — SH: Inner Shareable
     *   bit 7  = 0          — XN (executable)
     */
    ldr x0, =pd
    mov x1, #PHYSMEM_BASE
    orr x1, x1, #0x1          /* [1:0]=0b01: block descriptor */
    orr x1, x1, #(1 << 2)     /* AttrIndx[0] (bit 2) -> AttrIndx=1 */
    orr x1, x1, #(1 << 10)    /* AF (accessed) — bit 10 for 4KB granule */
    orr x1, x1, #(2 << 12)    /* SH=0b10: Inner Shareable */
    mov x2, #512            /* 512 entries * 2MB = 1GB */
1:  str x1, [x0]
    add x1, x1, #0x200000   /* next 2MB block */
    add x0, x0, #8
    subs x2, x2, #1
    b.gt 1b

#ifndef CONFIG_RPI
    /* Map QEMU virt platform peripherals as device memory
     * (AttrIndx=0 -> MAIR[0] = nGnRnE):
     *   0x09000000  PL011 UART, PL031 RTC, fw_cfg
     *   0x0A000000  virtio-mmio window (32 slots, 0x200 apart)
     * The generic loop above covers 0x0A000000 with a *normal* mapping to
     * PA 0x4A000000, so without this override the virtio input probe reads
     * RAM and never sees a device.  16 blocks x 2MB = 32MB covers both
     * windows (PD[72..87]). */
    ldr x0, =pd
    mov x1, #(0x09000000 >> 21)     /* PD index 72 for VA 0x09000000 */
    mov x2, #0x09000000
    orr x2, x2, #0x1                /* block descriptor */
    orr x2, x2, #(1 << 10)          /* AF */
    mov x3, #16                     /* 16 * 2MB = 32MB device space */
3:  str x2, [x0, x1, lsl #3]
    add x2, x2, #0x200000
    add x1, x1, #1
    subs x3, x3, #1
    b.gt 3b

    /* Map PCIe ECAM (config space) at 0x4010000000.
     * ECAM is 256MB (256 buses) = PD[128..255] under PDP[256].
     * Device memory (AttrIndx=0 -> MAIR[0] = nGnRnE). */
    add x0, x0, #(128 * 8)          /* PD[128] */
    movz x2, #0x1000, lsl #16
    movk x2, #0x40, lsl #32         /* x2 = 0x4010000000 */
    orr x2, x2, #0x1                /* block descriptor */
    orr x2, x2, #(1 << 10)          /* AF */
    mov x3, #128                    /* 128 * 2MB = 256MB ECAM */
2:  str x2, [x0]
    add x2, x2, #0x200000
    add x0, x0, #8
    subs x3, x3, #1
    b.gt 2b
#endif
    ret

enable_mmu:
    /* Set TTBR0_EL1 to PML4 */
    ldr x0, =pml4
    msr ttbr0_el1, x0

    /* Set TTBR1_EL1 to PML4 (same for now) */
    msr ttbr1_el1, x0

    /* Configure TCR_EL1 for 4KB granule:
     *   T0SZ=16 (48-bit VA), T1SZ=16
     *   TG0=4KB(0b00), TG1=4KB(0b10)
     *   IRGN0/1=WB(0b11), ORGN0/1=WB(0b11)
     *   SH0/1=Inner-shareable(0b11), IPS=40-bit (0b010)
     */
    ldr x0, =0x00000002BF103F10
    msr tcr_el1, x0
    isb

    /* Configure MAIR_EL1:
     * attr0 = Device memory (0x04)
     * attr1 = Normal memory, WB (0xFF) — used by AttrIndx=1
     */
    ldr x0, =0xFF04
    msr mair_el1, x0
    isb

    /* Flush TLB */
    tlbi vmalle1
    dsb sy
    isb

    /* Enable MMU in SCTLR_EL1 */
    mrs x0, sctlr_el1
    orr x0, x0, #(1 << 0)      /* M = MMU enable (only MMU, no caches yet) */
    msr sctlr_el1, x0
    isb

    ret

/* ---- UART debug helpers ---- */
#ifdef CONFIG_RPI
/* Raspberry Pi 3/4/5 PL011 (the Pi Zero 2 W console is the aux UART, but the
 * firmware still leaves PL011 powered; this is only an early boot marker). */
.equ UART_BASE, 0x3f201000
#else
.equ UART_BASE, 0x09000000
#endif

debug_write_char:
    ldr x1, =UART_BASE
1:  ldr w2, [x1, #0x18]     /* FR */
    tbnz w2, #5, 1b         /* wait until TXFF clear */
    strb w0, [x1]           /* DR */
    ret

debug_write_hex64:
    stp x29, x30, [sp, #-16]!
    stp x19, x20, [sp, #-16]!
    mov x29, sp
    mov x19, x0
    mov x20, #16
2:  mov x0, x19
    lsr x0, x0, #60
    and x0, x0, #0xf
    cmp x0, #9
    b.gt 3f
    add x0, x0, #48
    b 4f
3:  add x0, x0, #87
4:  bl debug_write_char
    lsl x19, x19, #4
    subs x20, x20, #1
    b.ne 2b
    mov x0, #'\r'
    bl debug_write_char
    mov x0, #'\n'
    bl debug_write_char
    ldp x19, x20, [sp], #16
    ldp x29, x30, [sp], #16
    ret
