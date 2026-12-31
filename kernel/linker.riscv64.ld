OUTPUT_FORMAT(elf64-littleriscv)
OUTPUT_ARCH(riscv)
ENTRY(_start)

PHDRS
{
    text   PT_LOAD FLAGS(5);
    rodata PT_LOAD FLAGS(4);
    data   PT_LOAD FLAGS(6);
}

SECTIONS
{
    /* QEMU virt RISC-V loads -kernel at 0x80200000 (after OpenSBI). */
    . = 0x80200000;

    .text : {
        *(.text.boot)
        *(.text*)
    } :text

    . = ALIGN(4096);
    .rodata : {
        *(.rodata*)
    } :rodata

    . = ALIGN(4096);
    .data : {
        *(.data*)
    } :data

    . = ALIGN(4096);
    .bss : {
        _bss_start = .;
        *(.bss*)
        *(COMMON)
        . = ALIGN(4096);
        _bss_end = .;
    } :data

    _kernel_start = 0x80200000;
    _kernel_end = .;
}
