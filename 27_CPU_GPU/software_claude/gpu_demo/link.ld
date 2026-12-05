/* Linker script for the gpu_demo loader image.
 *
 * The loader (27_CPU_GPU/program_loader.sv) accepts one payload at CPU
 * 0x0008_0000, so the image starts there and _start is its first word.
 * .bss is NOLOAD: the loader does not transmit it, and start.S zeroes it.
 *
 * Unlike sim/prog/link.ld there is no .boot section: nothing in this image
 * runs from BRAM, the BRAM stub jumps straight to _start. */
OUTPUT_ARCH(riscv)
ENTRY(_start)

SECTIONS
{
    . = 0x00080000;

    .text :
    {
        KEEP(*(.text.start))
        *(.text*)
        *(.rodata*)
        *(.srodata*)
        *(.data*)
        *(.sdata*)
        . = ALIGN(4);
    }

    .bss (NOLOAD) :
    {
        . = ALIGN(4);
        __bss_start = .;
        *(.bss*) *(.sbss*) *(COMMON)
        . = ALIGN(4);
        __bss_end = .;
    }
}
