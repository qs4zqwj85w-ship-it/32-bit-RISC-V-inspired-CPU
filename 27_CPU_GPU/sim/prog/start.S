    .section .text.start,"ax",@progbits
    .option nopic
    .globl _start
_start:
    /* stack at the top of the CPU SDRAM region (CPU address 0x007F_FFF0) */
    li   sp, 0x7FFFF0

    la   t0, __bss_start
    la   t1, __bss_end
.Lbss:
    bgeu t0, t1, .Lmain
    sw   zero, 0(t0)
    addi t0, t0, 4
    j    .Lbss

.Lmain:
    jal  ra, main

    /* sentinel: the CPU's debug result register latches a0 */
    li   a0, 0x5A5A5A5A
.Lhalt:
    j    .Lhalt
