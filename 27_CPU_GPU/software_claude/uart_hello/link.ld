OUTPUT_ARCH(riscv)
ENTRY(_start)

SECTIONS
{
    /* The loader writes the payload at CPU 0x0008_0000, and the BRAM stub is
     * `jal zero, 0x00080000`, so the first word of this image is the entry. */
    . = 0x00080000;

    .text :
    {
        *(.text.start)
        *(.text*)
        *(.rodata*)
        *(.srodata*)
    }
}
