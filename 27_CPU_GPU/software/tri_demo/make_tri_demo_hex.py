#!/usr/bin/env python3
"""make_tri_demo_hex.py -- write tri_demo.hex without a RISC-V compiler.

The image is straight-line RV32I code that pushes a fixed list of GPU command
words to GPU_CMD (0x0080_0000) and then parks in a loop:

    lui  t1, 0x800          ; t1 = 0x00800000 = GPU_CMD
    lui  t0, hi(word)       ; for every command word
    addi t0, t0, lo(word)
    sw   t0, 0(t1)          ;   a store to GPU_CMD stalls while the FIFO is full
    ...
    j    .                  ; done

It is what a C program calling gpu_clear()/gpu_triangle()/gpu_swap() from
software/gpu.h does, minus the function calls.  Load the result with

    python3 27_CPU_GPU/tools/send_program.py \\
        27_CPU_GPU/software/tri_demo/tri_demo.hex -p <serial port>

The scene exercises each property of the triangle command:
  * a backdrop triangle whose vertices are far off screen (clipped to it),
  * a triangle and its mirror image given in the opposite winding,
  * a rectangle made of two triangles in two colours (shared edge: no gap),
  * a 6-triangle fan (hexagon) around one centre vertex,
  * a zero-area triangle in white (must draw nothing).
"""
from pathlib import Path

GPU_CMD = 0x0080_0000
T0, T1 = 5, 6

OP_CLEAR, OP_SWAP, OP_TRI = 0x01, 0x03, 0x20


def rgb565(r, g, b):
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def head(op, color=0):
    return (op << 24) | color


def xy(x, y):
    return ((y & 0xFFFF) << 16) | (x & 0xFFFF)


def tri(x0, y0, x1, y1, x2, y2, color):
    return [head(OP_TRI, color), xy(x0, y0), xy(x1, y1), xy(x2, y2)]


def scene():
    words = [head(OP_CLEAR, rgb565(0, 0, 48))]

    # 0. backdrop: vertices far outside the screen, only the on-screen wedge
    #    (apex at the centre, widening to the bottom edge) is drawn
    words += tri(160, 100, -3000, 2600, 3320, 2600, rgb565(40, 40, 70))

    # 1. one triangle, then its mirror image given in the opposite winding
    words += tri(20, 20, 140, 40, 60, 110, rgb565(255, 60, 40))
    words += tri(300, 20, 260, 110, 180, 40, rgb565(60, 220, 80))

    # 2. a rectangle from two triangles: the diagonal must show no background
    words += tri(30, 130, 130, 130, 130, 220, rgb565(255, 200, 0))
    words += tri(30, 130, 130, 220, 30, 220, rgb565(0, 160, 255))

    # 3. hexagon fan around (220, 175)
    cx, cy = 220, 175
    rim = [(280, 175), (250, 227), (190, 227), (160, 175), (190, 123), (250, 123)]
    cols = [rgb565(255, 0, 0), rgb565(255, 160, 0), rgb565(255, 255, 0),
            rgb565(0, 200, 0), rgb565(0, 120, 255), rgb565(170, 0, 255)]
    for i in range(6):
        (ax, ay), (bx, by) = rim[i], rim[(i + 1) % 6]
        words += tri(cx, cy, ax, ay, bx, by, cols[i])

    # 4. zero area (three points on one line): must draw nothing
    words += tri(0, 0, 160, 120, 319, 239, 0xFFFF)

    words.append(head(OP_SWAP))
    return words


def lui(rd, imm20):
    return ((imm20 & 0xFFFFF) << 12) | (rd << 7) | 0x37


def addi(rd, rs1, imm12):
    return ((imm12 & 0xFFF) << 20) | (rs1 << 15) | (rd << 7) | 0x13


def sw(rs2, rs1, off):
    return (((off >> 5) & 0x7F) << 25) | (rs2 << 20) | (rs1 << 15) | (2 << 12) | ((off & 0x1F) << 7) | 0x23


def li(rd, value):
    value &= 0xFFFF_FFFF
    lo = value & 0xFFF
    if lo >= 0x800:
        lo -= 0x1000                      # addi sign-extends its immediate
    hi = ((value - lo) >> 12) & 0xFFFFF
    return [lui(rd, hi), addi(rd, rd, lo)]


def main():
    code = [lui(T1, GPU_CMD >> 12)]
    for w in scene():
        code += li(T0, w)
        code.append(sw(T0, T1, 0))
    code.append(0x0000006F)               # j .
    out = Path(__file__).with_name("tri_demo.hex")
    out.write_text("".join(f"{c:08x}\n" for c in code))
    print(f"{out.name}: {len(scene())} command words, {len(code)} instructions, {4 * len(code)} bytes")


if __name__ == "__main__":
    main()
