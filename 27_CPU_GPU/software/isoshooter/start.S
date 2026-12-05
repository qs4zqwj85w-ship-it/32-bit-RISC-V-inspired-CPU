/* Startup code for the isoshooter loader image.
 *
 * Same convention as software/gpu_demo/start.S.  The UART loader writes the
 * payload at CPU 0x0008_0000 and the 4 KiB BRAM holds only
 * `jal zero, 0x00080000` (software/boot_stub.hex), so _start is the first word
 * of the image and there is no stack until this code sets one.
 *
 * The stack sits at the top of the CPU SDRAM region, just below the GPU
 * register window at 0x0080_0000.  .bss is zeroed here because the loader only
 * transmits the .text bytes (objcopy --only-section=.text); main.c relies on
 * that for its static column buffer and shade table.
 */
    .section .text.start,"ax",@progbits
    .option nopic
    .globl _start
    .type _start,@function
_start:
    li   sp, 0x7FFFF0

    la   t0, __bss_start
    la   t1, __bss_end
.Lclear_bss:
    bgeu t0, t1, .Lrun_main
    sw   zero, 0(t0)
    addi t0, t0, 4
    j    .Lclear_bss

.Lrun_main:
    jal  ra, main

    /* wolf3d_main() renders forever, so this is only reached if main returns:
     * park with a recognisable value instead of running off into SDRAM. */
    li   a0, 0x5A5A5A5A
.Lhalt:
    j    .Lhalt
    .size _start, . - _start
