# ============================================================================
#  uart_hello -- minimal CPU + loader smoke test for 27_CPU_GPU
# ----------------------------------------------------------------------------
#  Linked at CPU address 0x0008_0000, i.e. exactly where program_loader.sv
#  writes the payload. The 4 KiB BRAM stub (software/boot_stub.hex) is a single
#  `jal zero, 0x00080000`, so this file's first word is the first instruction
#  the CPU executes after the loader releases it.
#
#  CPU: 19_CPU/CPU.sv. Supported: RV32I base + Zicsr + M
#  (04_decoder/decoder.sv). This program uses RV32I base instructions only.
#
#  UART, from CPU.sv (not the loader's transmitter):
#     0x1000_0000  UART_DATA  W8   writing a byte asserts uart_wr_en for one
#                                  cycle (CPU.sv:202)
#     0x1000_0004  UART_STAT  R32  bit0 = transmitter busy (CPU.sv:232)
#
#  The CPU does NOT stall a UART store: the top level starts the transmitter
#  only when it is idle (cpu_gpu_top.sv:198), so a byte written while busy is
#  dropped. Every character below therefore polls STAT bit0 first.
#
#  Expected output (the 'K' in front is the loader's own reply):
#     KCPU OK\n
# ============================================================================

    .section .text,"ax",@progbits
    .option nopic
    .globl _start
    .type _start,@function

_start:
    # ---- 1. initialise the registers the program uses ----------------------
    li   sp, 0x7FFFF0            # top of the CPU RAM region (no stack is used)
    li   s2, 0x10000000          # s2 = UART_DATA
    li   s3, 0x10000004          # s3 = UART_STAT

    # ---- 2. recognizable arithmetic and logic -----------------------------
    li   t0, 0x00001234
    li   t1, 0x000000FF
    add  t2, t0, t1              # t2 = 0x0000_1333
    sub  t3, t0, t1              # t3 = 0x0000_1135
    xor  t4, t0, t1              # t4 = 0x0000_12CB
    and  t5, t0, t1              # t5 = 0x0000_0034
    slli t6, t1, 4               # t6 = 0x0000_0FF0
    or   s0, t0, t6              # s0 = 0x0000_1FF4
    srli s1, t0, 8               # s1 = 0x0000_0012

    # ---- 3. self-check: a wrong result prints "CPU BAD" and halts ----------
    li   a1, 0x00001333
    bne  t2, a1, fail
    li   a1, 0x00001135
    bne  t3, a1, fail
    li   a1, 0x000012CB
    bne  t4, a1, fail
    li   a1, 0x00000034
    bne  t5, a1, fail
    li   a1, 0x00001FF4
    bne  s0, a1, fail
    li   a1, 0x00000012
    bne  s1, a1, fail

    # ---- 4. report and stop ------------------------------------------------
    la   t0, msg_ok
    jal  ra, puts
    j    halt

fail:
    la   t0, msg_bad
    jal  ra, puts

halt:
    j    halt

# ----------------------------------------------------------------------------
#  puts: send the NUL-terminated string at t0 through UART_DATA.
#  Reads s2 (UART_DATA) and s3 (UART_STAT); clobbers a0, t0 and t1; keeps ra,
#  so it needs no stack and can be called with a plain `jal ra, puts`.
# ----------------------------------------------------------------------------
    .type puts,@function
puts:
    lbu  a0, 0(t0)               # next character
    beqz a0, 2f                  # end of string
1:  lw   t1, 0(s3)               # wait until the transmitter is idle
    andi t1, t1, 1
    bnez t1, 1b
    sb   a0, 0(s2)               # one byte out of the CPU's UART port
    addi t0, t0, 1
    j    puts
2:  ret
    .size puts, .-puts

    .section .rodata,"a",@progbits
msg_ok:
    .asciz "CPU OK\n"
msg_bad:
    .asciz "CPU BAD\n"
