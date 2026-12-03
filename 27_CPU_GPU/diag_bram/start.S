/* ============================================================================
 *  start.S -- entry for the BRAM-resident SDRAM read/write diagnostic
 * ----------------------------------------------------------------------------
 *  This image is NOT uploaded over UART.  It is programmed into the CPU's
 *  4 KiB BRAM through the INIT_FILE parameter (HOLD_CPU_UNTIL_LOADED = 0), so
 *  the CPU's reset vector (PC = 0x0000_0000, 05_PC/pc.sv) lands on _start.
 *
 *  BRAM is the only memory below 0x0000_1000 in this integration:
 *  19_CPU/CPU.sv:191  sdram_address_sel = (addr >= 0x1000) && (addr <= 0x0080_0FFF)
 *  so every address below 0x1000 is the 4 KiB BRAM and every address from
 *  0x1000 up is SDRAM (or the 0x0080_0000 register window, above the range).
 *
 *  Therefore: code, constants, .data, .bss and the stack must all stay strictly
 *  below 0x1000.  link.ld asserts that; build_diag_sw.sh re-checks it from the
 *  map/nm output rather than trusting the script.
 * ==========================================================================*/
    .section .text.start,"ax",@progbits
    .option nopic
    .globl _start
    .type _start,@function

_start:
    /* Stack at the very top of BRAM, growing down (ABI 16-byte aligned).
     * The first push lands at 0x0FFC, still inside BRAM. */
    li   sp, 0x00001000

    /* Zero .bss.  There is no loader to transmit it, and it lives in BRAM. */
    la   t0, __bss_start
    la   t1, __bss_end
1:  bgeu t0, t1, 2f
    sw   zero, 0(t0)
    addi t0, t0, 4
    j    1b

2:  jal  ra, main

    /* main() returns after printing its verdict.  Park with a recognisable
     * value; never fall through into SDRAM. */
    li   a0, 0x5A5A5A5A
3:  j    3b
    .size _start, . - _start
