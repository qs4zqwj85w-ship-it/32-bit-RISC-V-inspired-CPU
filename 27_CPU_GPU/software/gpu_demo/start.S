/* Startup code for the gpu_demo loader image.
 *
 * The UART loader writes the payload at CPU 0x0008_0000 and the 4 KiB BRAM
 * contains only `jal zero, 0x00080000` (software/boot_stub.hex), so _start is
 * the first word of the image and runs with no stack of its own.
 *
 * The stack sits at the top of the CPU SDRAM region, just below the GPU
 * register window at 0x0080_0000.  .bss is zeroed here because the loader
 * only writes the .text bytes (objcopy --only-section=.text). */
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
    jal ra, gpu_demo_main

    /* gpu_demo_main() runs stage 2 forever, so this is only reached if the
     * showcase stops on a GPU error: park here with a recognisable value. */
    li   a0, 0x5A5A5A5A
.Lhalt:
    j    .Lhalt
    .size _start, . - _start
