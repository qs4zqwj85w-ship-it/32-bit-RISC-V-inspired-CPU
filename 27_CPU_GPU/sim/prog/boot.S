    .section .boot,"ax",@progbits
    .option nopic
    .globl _boot
    .type _boot,@function
_boot:
    jal zero, _start
