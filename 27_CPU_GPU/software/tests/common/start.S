/* Startup code for the GPU validation suite images.
 *
 * Identical in behaviour to 27_CPU_GPU/software/gpu_demo/start.S: the loader
 * writes the payload at CPU 0x0008_0000, the 4 KiB BRAM holds only
 * `jal zero, 0x00080000`, so _start is the first word of the image.
 *
 * The stack sits at the top of the CPU SDRAM region, just below the GPU
 * register window at 0x0080_0000.  .bss is zeroed here because the loader
 * transmits the .text bytes only (objcopy --only-section=.text).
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

    /* main() never returns in these tests (they loop or park), so this is a
     * recognisable parking spot if one ever does. */
    li   a0, 0x5A5A5A5A
.Lhalt:
    j    .Lhalt
    .size _start, . - _start
