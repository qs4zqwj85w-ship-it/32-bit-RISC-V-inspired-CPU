/* ============================================================================
 *  link.ld -- BRAM-only layout for the SDRAM read/write diagnostic
 * ----------------------------------------------------------------------------
 *  Everything is linked at 0x0000_0000 because that is the CPU's reset vector
 *  (05_PC/pc.sv resets pc_out to 0) and the base of the 4 KiB BRAM.
 *
 *  The only memory the CPU can reach below 0x0000_1000 is that BRAM
 *  (19_CPU/CPU.sv:191), so every output section -- code, constants, .data,
 *  .bss -- is placed here.  Nothing may spill into SDRAM.
 *
 *  The ASSERT below is the budget guard:
 *    0x0000_1000 = 1024 words, total BRAM
 *    0x0000_0F00 =  960 words, highest .bss end allowed
 *    the remaining 64 words (0x0F00..0x0FFF) are the stack
 *  A layout that would collide with the stack fails the link instead of
 *  silently corrupting it at run time.
 * ==========================================================================*/
OUTPUT_ARCH(riscv)
ENTRY(_start)

SECTIONS
{
    . = 0x00000000;

    /* Code, read-only data and initialised data all live in BRAM. */
    .text :
    {
        KEEP(*(.text.start))
        *(.text*)
        *(.rodata*)
        *(.srodata*)
        *(.data*)
        *(.sdata*)
        . = ALIGN(4);
        __text_end = .;
    }

    /* Zero-initialised data also lives in BRAM (start.S zeroes it). */
    .bss (NOLOAD) :
    {
        . = ALIGN(4);
        __bss_start = .;
        *(.bss*) *(.sbss*) *(COMMON)
        . = ALIGN(4);
        __bss_end = .;
    }

    __stack_top = 0x00001000;
    __stack_limit = 0x00000F00;

    ASSERT(__bss_end <= __stack_limit,
           "diagnostic does not fit in BRAM: .bss end exceeds the 0x0F00 stack guard")
    ASSERT(__stack_top == 0x00001000, "stack top must be the top of BRAM")
}
