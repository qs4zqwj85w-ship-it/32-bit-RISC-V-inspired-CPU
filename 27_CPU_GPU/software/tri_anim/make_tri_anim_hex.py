#!/usr/bin/env python3
"""make_tri_anim_hex.py -- animated triangle demo, built without a RISC-V compiler.

WHAT YOU SEE
  * a flat-shaded rainbow torus (168 triangles, about half visible per frame)
    tumbling on two axes while it drifts around the screen on a figure-of-eight,
    far enough that it is clipped by the right, left and bottom screen edges;
  * two gold octahedra orbiting it, passing in front of and behind it;
  * a slowly turning 12-wedge starburst backdrop whose outer corners are far
    off screen. The backdrop is the ONLY thing that erases the previous frame
    (there is no CLEAR), so any crack between two wedges would show up as
    left-over pixels.

HOW IT WORKS
  All 3D maths (rotation, perspective, back-face culling, depth sort, lighting)
  is done HERE, on the PC. The image is a table of ready-made GPU command words
  for every frame plus a ten-instruction RV32I loop that streams the table to
  GPU_CMD (0x0080_0000) forever:

      _start: lui  t1, 0x800          ; t1 = GPU_CMD
      outer:  li   t2, table
              li   t3, table_end
      loop:   lw   t0, 0(t2)
              sw   t0, 0(t1)          ; stalls while the GPU FIFO is full
              addi t2, t2, 4
              bne  t2, t3, loop
              j    outer

  So the CPU's job is only to feed the GPU; the GPU rasterises every triangle
  in hardware. Each frame ends with SWAP, which waits for the display's frame
  start, so playback is locked to the 60 Hz refresh (or 30 Hz if a frame takes
  longer than one refresh to draw). The animation is periodic: the last frame
  leads straight back into the first.

USAGE
    python3 make_tri_anim_hex.py                 # writes tri_anim.hex next to this file
    python3 make_tri_anim_hex.py --preview DIR   # also renders a few frames to DIR/*.png
                                                 # with a software model of the GPU's fill rule

  Load it with tools/send_program.py (about 25 s at 115200 baud).
"""
import argparse
import colorsys
import math
import struct
import zlib
from pathlib import Path

W, H = 320, 240
BASE = 0x0008_0000
GPU_CMD = 0x0080_0000
LOADER_LIMIT = 0x0007_8000

OP_SWAP, OP_TRI = 0x03, 0x20

FRAMES = 160                # one loop
FOCAL = 230.0
DIST = 4.6                  # camera distance to the scene centre
LIGHT = (-0.5, 0.7, -0.6)   # direction TO the light (x right, y up, z away from the viewer)


# ----------------------------------------------------------------- small vector helpers
def sub(a, b): return (a[0] - b[0], a[1] - b[1], a[2] - b[2])
def dot(a, b): return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
def cross(a, b): return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def norm(a):
    n = math.sqrt(dot(a, a)) or 1.0
    return (a[0] / n, a[1] / n, a[2] / n)


def rot_x(p, a):
    c, s = math.cos(a), math.sin(a)
    return (p[0], c * p[1] - s * p[2], s * p[1] + c * p[2])


def rot_y(p, a):
    c, s = math.cos(a), math.sin(a)
    return (c * p[0] + s * p[2], p[1], -s * p[0] + c * p[2])


def rot_z(p, a):
    c, s = math.cos(a), math.sin(a)
    return (c * p[0] - s * p[1], s * p[0] + c * p[1], p[2])


def rgb565(r, g, b):
    r, g, b = (max(0, min(255, int(v))) for v in (r, g, b))
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


# ----------------------------------------------------------------- meshes: lists of (a, b, c, base_rgb), wound outwards
def torus(nu=12, nv=7, big=1.0, small=0.42):
    def vert(i, j):
        u, v = 2 * math.pi * i / nu, 2 * math.pi * j / nv
        return ((big + small * math.cos(v)) * math.cos(u), (big + small * math.cos(v)) * math.sin(u), small * math.sin(v))

    tris = []
    for i in range(nu):
        rgb = tuple(255 * c for c in colorsys.hsv_to_rgb(i / nu, 0.85, 1.0))
        uc = 2 * math.pi * (i + 0.5) / nu
        ring = (big * math.cos(uc), big * math.sin(uc), 0.0)      # centre line of the tube here
        for j in range(nv):
            a, b, c, d = vert(i, j), vert(i + 1, j), vert(i + 1, j + 1), vert(i, j + 1)
            for t in ((a, b, c), (a, c, d)):
                centre = tuple(sum(p[k] for p in t) / 3 for k in range(3))
                if dot(cross(sub(t[1], t[0]), sub(t[2], t[0])), sub(centre, ring)) < 0:
                    t = (t[0], t[2], t[1])
                tris.append((t[0], t[1], t[2], rgb))
    return tris


def octahedron(size, rgb):
    px, nx, py, ny, pz, nz = (size, 0, 0), (-size, 0, 0), (0, size, 0), (0, -size, 0), (0, 0, size), (0, 0, -size)
    tris = []
    for t in ((px, py, pz), (py, nx, pz), (nx, ny, pz), (ny, px, pz),
              (py, px, nz), (nx, py, nz), (ny, nx, nz), (px, ny, nz)):
        centre = tuple(sum(p[k] for p in t) / 3 for k in range(3))
        if dot(cross(sub(t[1], t[0]), sub(t[2], t[0])), centre) < 0:
            t = (t[0], t[2], t[1])
        tris.append((t[0], t[1], t[2], rgb))
    return tris


TORUS = torus()
OCTA = octahedron(0.30, (255, 205, 70))
LIGHT_N = norm(LIGHT)


# ----------------------------------------------------------------- one frame -> list of (x0, y0, x1, y1, x2, y2, colour)
def frame_triangles(f):
    t = 2 * math.pi * f / FRAMES
    out = []

    # backdrop: 12 wedges from the screen centre to rim points far off screen. Two colours
    # alternate, so turning by two wedges per loop makes the loop seamless.
    turn = (2 * math.pi / 6) * f / FRAMES
    rim = [(round(W / 2 + 600 * math.cos(turn + k * math.pi / 6)),
            round(H / 2 + 600 * math.sin(turn + k * math.pi / 6))) for k in range(12)]
    for k in range(12):
        (ax, ay), (bx, by) = rim[k], rim[(k + 1) % 12]
        out.append((W // 2, H // 2, ax, ay, bx, by, rgb565(10, 14, 44) if k % 2 else rgb565(20, 34, 78)))

    # the scene centre drifts on a figure-of-eight; wide enough to be clipped by three screen edges
    cx = W / 2 + 95 * math.sin(t)
    cy = H / 2 + 42 * math.sin(2 * t)

    scene = []                                                    # view-space triangles
    for a, b, c, rgb in TORUS:
        scene.append(tuple(rot_y(rot_x(p, t), 2 * t) for p in (a, b, c)) + (rgb,))
    for phase in (0.0, math.pi):
        ang = t + phase
        centre = (2.0 * math.cos(ang), 0.45 * math.sin(2 * ang), 2.0 * math.sin(ang))
        for a, b, c, rgb in OCTA:
            scene.append(tuple(tuple(q + o for q, o in zip(rot_z(rot_y(p, 3 * t), 2 * t), centre))
                               for p in (a, b, c)) + (rgb,))

    drawn = []
    for a, b, c, rgb in scene:
        a, b, c = ((p[0], p[1], p[2] + DIST) for p in (a, b, c))
        n = norm(cross(sub(b, a), sub(c, a)))
        centre = tuple((a[k] + b[k] + c[k]) / 3 for k in range(3))
        if dot(n, centre) >= 0:                                   # facing away from the eye (at the origin)
            continue
        shade = 0.22 + 0.78 * max(0.0, dot(n, LIGHT_N))
        pts = [(round(cx + FOCAL * p[0] / p[2]), round(cy - FOCAL * p[1] / p[2])) for p in (a, b, c)]
        (x0, y0), (x1, y1), (x2, y2) = pts
        if (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0) == 0:    # collapsed to a line after rounding
            continue
        drawn.append((centre[2], (x0, y0, x1, y1, x2, y2, rgb565(*(v * shade for v in rgb)))))

    drawn.sort(key=lambda d: -d[0])                               # painter's order: farthest first
    return out + [d[1] for d in drawn]


def frame_words(f):
    words = []
    for x0, y0, x1, y1, x2, y2, col in frame_triangles(f):
        words += [(OP_TRI << 24) | col,
                  ((y0 & 0xFFFF) << 16) | (x0 & 0xFFFF),
                  ((y1 & 0xFFFF) << 16) | (x1 & 0xFFFF),
                  ((y2 & 0xFFFF) << 16) | (x2 & 0xFFFF)]
    words.append(OP_SWAP << 24)
    return words


# ----------------------------------------------------------------- RV32I encoders
T0, T1, T2, T3 = 5, 6, 7, 28


def lui(rd, imm20): return ((imm20 & 0xFFFFF) << 12) | (rd << 7) | 0x37
def addi(rd, rs1, imm): return ((imm & 0xFFF) << 20) | (rs1 << 15) | (rd << 7) | 0x13
def lw(rd, rs1, off): return ((off & 0xFFF) << 20) | (rs1 << 15) | (2 << 12) | (rd << 7) | 0x03


def sw(rs2, rs1, off):
    return (((off >> 5) & 0x7F) << 25) | (rs2 << 20) | (rs1 << 15) | (2 << 12) | ((off & 0x1F) << 7) | 0x23


def bne(rs1, rs2, off):
    return ((((off >> 12) & 1) << 31) | (((off >> 5) & 0x3F) << 25) | (rs2 << 20) | (rs1 << 15) | (1 << 12) |
            (((off >> 1) & 0xF) << 8) | (((off >> 11) & 1) << 7) | 0x63)


def jal(rd, off):
    return ((((off >> 20) & 1) << 31) | (((off >> 1) & 0x3FF) << 21) | (((off >> 11) & 1) << 20) |
            (((off >> 12) & 0xFF) << 12) | (rd << 7) | 0x6F)


def li(rd, value):
    lo = value & 0xFFF
    if lo >= 0x800:
        lo -= 0x1000
    return [lui(rd, ((value - lo) >> 12) & 0xFFFFF), addi(rd, rd, lo)]


def build_image(table):
    n_code = 10
    t_start = BASE + 4 * n_code
    t_end = t_start + 4 * len(table)
    code = [lui(T1, GPU_CMD >> 12)]                 #  0  _start
    code += li(T2, t_start)                         #  4  outer
    code += li(T3, t_end)                           # 12
    code += [lw(T0, T2, 0),                         # 20  loop
             sw(T0, T1, 0),                         # 24
             addi(T2, T2, 4),                       # 28
             bne(T2, T3, 20 - 32),                  # 32
             jal(0, 4 - 36)]                        # 36
    assert len(code) == n_code
    return code + table


# ----------------------------------------------------------------- self-check: run the loop on a tiny RV32I model
def emulate(image, stores_wanted):
    """Execute the image and return the first `stores_wanted` words stored to GPU_CMD."""
    def sx(v, bits):
        return v - (1 << bits) if v & (1 << (bits - 1)) else v

    reg = [0] * 32
    pc, out = BASE, []
    while len(out) < stores_wanted:
        ins = image[(pc - BASE) // 4]
        op, rd, rs1, rs2, f3 = ins & 0x7F, (ins >> 7) & 31, (ins >> 15) & 31, (ins >> 20) & 31, (ins >> 12) & 7
        nxt = pc + 4
        if op == 0x37:
            reg[rd] = ins & 0xFFFFF000
        elif op == 0x13 and f3 == 0:
            reg[rd] = (reg[rs1] + sx(ins >> 20, 12)) & 0xFFFFFFFF
        elif op == 0x03 and f3 == 2:
            reg[rd] = image[((reg[rs1] + sx(ins >> 20, 12)) - BASE) // 4]
        elif op == 0x23 and f3 == 2:
            addr = (reg[rs1] + sx(((ins >> 25) << 5) | ((ins >> 7) & 31), 12)) & 0xFFFFFFFF
            assert addr == GPU_CMD, f"store to {addr:#x}"
            out.append(reg[rs2])
        elif op == 0x63 and f3 == 1:
            off = sx((((ins >> 31) & 1) << 12) | (((ins >> 7) & 1) << 11) | (((ins >> 25) & 0x3F) << 5) |
                     (((ins >> 8) & 0xF) << 1), 13)
            if reg[rs1] != reg[rs2]:
                nxt = pc + off
        elif op == 0x6F:
            off = sx((((ins >> 31) & 1) << 20) | (((ins >> 12) & 0xFF) << 12) | (((ins >> 20) & 1) << 11) |
                     (((ins >> 21) & 0x3FF) << 1), 21)
            nxt = pc + off
        else:
            raise AssertionError(f"unexpected instruction {ins:08x} at {pc:#x}")
        reg[0] = 0
        pc = nxt
    return out


# ----------------------------------------------------------------- preview: software model of the GPU's fill rule
def render(tris):
    fb = [0] * (W * H)
    for x0, y0, x1, y1, x2, y2, col in tris:
        area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0)
        if area == 0:
            continue
        v = [(x0, y0), (x1, y1), (x2, y2)] if area > 0 else [(x0, y0), (x2, y2), (x1, y1)]
        edges = []
        for i in range(3):
            (ax, ay), (bx, by) = v[i], v[(i + 1) % 3]
            dx, dy = bx - ax, by - ay
            edges.append((dx, dy, ax, ay, 0 if (dy < 0 or (dy == 0 and dx > 0)) else 1))
        xa, xb = max(0, min(x0, x1, x2)), min(W - 1, max(x0, x1, x2) - 1)
        ya, yb = max(0, min(y0, y1, y2)), min(H - 1, max(y0, y1, y2) - 1)
        for py in range(ya, yb + 1):
            for px in range(xa, xb + 1):
                if all(dx * (2 * py + 1 - 2 * ay) - dy * (2 * px + 1 - 2 * ax) - bias >= 0
                       for dx, dy, ax, ay, bias in edges):
                    fb[py * W + px] = col
    return fb


def write_png(path, fb, scale=2):
    rows = bytearray()
    for y in range(H):
        line = bytearray()
        for x in range(W):
            c = fb[y * W + x]
            r, g, b = (c >> 11) & 31, (c >> 5) & 63, c & 31
            line += bytes(((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2))) * scale
        rows += (b"\x00" + line) * scale

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W * scale, H * scale, 8, 2, 0, 0, 0)) +
           chunk(b"IDAT", zlib.compress(bytes(rows), 9)) + chunk(b"IEND", b""))
    Path(path).write_bytes(png)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--preview", metavar="DIR", help="render a few frames to DIR as PNG")
    args = ap.parse_args()

    per_frame = [frame_words(f) for f in range(FRAMES)]
    table = [w for fw in per_frame for w in fw]
    image = build_image(table)

    size = 4 * len(image)
    assert size <= LOADER_LIMIT, f"image is {size} bytes, the loader accepts {LOADER_LIMIT}"

    # the loop must emit the table in order and then start again from its first word
    got = emulate(image, len(table) + 3)
    assert got[:len(table)] == table and got[len(table):] == table[:3], "loop does not replay the table"

    out = Path(__file__).with_name("tri_anim.hex")
    out.write_text("".join(f"{w:08x}\n" for w in image))
    tris = [(len(fw) - 1) // 4 for fw in per_frame]
    print(f"{out.name}: {FRAMES} frames, {min(tris)}..{max(tris)} triangles per frame, "
          f"{len(table)} command words, {size} bytes (limit {LOADER_LIMIT})")
    print(f"loop self-check passed; upload takes about {size * 10 / 115200:.0f} s at 115200 baud")

    if args.preview:
        Path(args.preview).mkdir(parents=True, exist_ok=True)
        for f in (0, FRAMES // 8, FRAMES // 4, FRAMES * 5 // 8):
            write_png(Path(args.preview) / f"tri_anim_{f:03d}.png", render(frame_triangles(f)))
        print(f"previews written to {args.preview}")


if __name__ == "__main__":
    main()
