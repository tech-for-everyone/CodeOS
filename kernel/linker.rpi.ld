/* Raspberry Pi kernel8.img layout.
 *
 * BCM2836/2837/2711/2712 firmware loads a 64-bit kernel at 0x80000 and jumps
 * there with x0 = physical DTB address.  Keep the image below the 512 MiB
 * mark so it also fits the Raspberry Pi Zero 2 W's RAM. */
OUTPUT_FORMAT(elf64-littleaarch64)
OUTPUT_ARCH(aarch64)
ENTRY(_start)

PHDRS
{
    text    PT_LOAD FLAGS(5);
    rodata  PT_LOAD FLAGS(4);
    data    PT_LOAD FLAGS(6);
}

SECTIONS
{
    . = 0x80000;

    /* kernel8.img is loaded raw: _start must be the first byte at 0x80000. */
    .text : { arch/arm64/boot-rpi.o(.text*) *(.text*) } :text
    . = ALIGN(4096);
    .rodata : { *(.rodata*) } :rodata
    . = ALIGN(4096);
    .data : { *(.data*) } :data
    . = ALIGN(4096);
    .bss : {
        _bss_start = .;
        *(.bss*)
        *(COMMON)
        . = ALIGN(4096);
        _bss_end = .;
    } :data

    _kernel_start = 0x80000;
    _kernel_end = .;
}
