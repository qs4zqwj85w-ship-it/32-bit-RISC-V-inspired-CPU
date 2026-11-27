OUTPUT_ARCH(riscv)
ENTRY(_boot)

SECTIONS
{
    /* 4 KiB BRAM: only the jump into SDRAM lives here */
    . = 0x00000000;
    .boot : { KEEP(*(.boot)) }

    /* CPU program + data in SDRAM (SDRAM byte offset 0x0007_F000) */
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
