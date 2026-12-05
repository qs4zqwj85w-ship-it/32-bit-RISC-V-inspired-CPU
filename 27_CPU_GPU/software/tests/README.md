# GPU validation suite — 27_CPU_GPU

Six standalone GPU applications for physical validation of the integrated
RV32I CPU + reduced 2D Tiny GPU on the Tang Nano 20K. Each builds into its own
UART-loader image. **No RTL, constraint, linker script or existing source file
was modified.**

```
27_CPU_GPU/software/tests/
├── build.sh                    # builds every app
├── common/
│   ├── start.S                 # same startup as gpu_demo
│   ├── link.ld                 # same layout as gpu_demo (entry 0x0008_0000)
│   ├── testlib.h / testlib.c   # UART output, stage banners, frame holds
├── gpu_color_test/main.c       -> gpu_color_test/gpu_color_test.hex
├── gpu_shapes_test/main.c      -> gpu_shapes_test/gpu_shapes_test.hex
├── gpu_blit_test/main.c        -> gpu_blit_test/gpu_blit_test.hex
├── gpu_swap_test/main.c        -> gpu_swap_test/gpu_swap_test.hex
├── gpu_stress_test/main.c      -> gpu_stress_test/gpu_stress_test.hex
└── gpu_game_demo/main.c        -> gpu_game_demo/gpu_game_demo.hex
```

## Build

```bash
bash 27_CPU_GPU/software/tests/build.sh              # all six
bash 27_CPU_GPU/software/tests/build.sh gpu_blit_test
```

The script enforces the same rules as `gpu_demo/build.sh`: `_start` must land at
`0x0008_0000`, no M-extension instruction may appear, the image must fit the
480 KiB loader region, and the first word must be a real instruction.

## Run

Each image is sent exactly like `gpu_demo.hex`. Load one, watch the monitor,
reload a different one (each load re-runs the loader from `S_MAGIC`, so no power
cycle is needed between images).

```bash
python3 27_CPU_GPU/tools/send_program.py \
    27_CPU_GPU/software/tests/gpu_color_test/gpu_color_test.hex \
    -p /dev/cu.usbserial-20250303170
```

| Application | Command |
|---|---|
| `gpu_color_test`  | `python3 27_CPU_GPU/tools/send_program.py 27_CPU_GPU/software/tests/gpu_color_test/gpu_color_test.hex  -p /dev/cu.usbserial-XXXX` |
| `gpu_shapes_test` | `python3 27_CPU_GPU/tools/send_program.py 27_CPU_GPU/software/tests/gpu_shapes_test/gpu_shapes_test.hex -p /dev/cu.usbserial-XXXX` |
| `gpu_blit_test`   | `python3 27_CPU_GPU/tools/send_program.py 27_CPU_GPU/software/tests/gpu_blit_test/gpu_blit_test.hex   -p /dev/cu.usbserial-XXXX` |
| `gpu_swap_test`   | `python3 27_CPU_GPU/tools/send_program.py 27_CPU_GPU/software/tests/gpu_swap_test/gpu_swap_test.hex   -p /dev/cu.usbserial-XXXX` |
| `gpu_stress_test` | `python3 27_CPU_GPU/tools/send_program.py 27_CPU_GPU/software/tests/gpu_stress_test/gpu_stress_test.hex -p /dev/cu.usbserial-XXXX` |
| `gpu_game_demo`   | `python3 27_CPU_GPU/tools/send_program.py 27_CPU_GPU/software/tests/gpu_game_demo/gpu_game_demo.hex   -p /dev/cu.usbserial-XXXX` |

`/dev/cu.usbserial-20250303170` or `...171` (both were seen on this board).
A dry run that validates the file without touching the port:

```bash
python3 27_CPU_GPU/tools/send_program.py <path>.hex --dry-run
```

Each program also **prints its progress on the same UART at 115200**. The
screen alone cannot tell you which sub-test is failing, so run a terminal next
to it:

```bash
python3 -m serial.tools.miniterm /dev/cu.usbserial-XXXX 115200
```

You will see `=== gpu_color_test ===` followed by one `  s3/14 solid white`
line per stage. The catch is that the terminal and `send_program.py` cannot
both hold the port: send the image first (the tool exits after `K`), then start
the terminal and **press the board's S1 reset** so the program restarts and
replays its banners.

### The stage index strip

Every test draws a row of small blocks in the bottom-left corner
(16 x 10 px pitch at y = 231). The lit (white) block is the current stage, dim
blocks are the other stages. That is the on-screen equivalent of the UART
banner, so a photograph is self-describing.

---

## 1. `gpu_color_test` — colour and framebuffer correctness

**Stresses:** the pixel data path end to end — SDRAM read, line buffer, RGB565
expansion in `fb_line.sv:76-83`, DVI serialiser. Only `CLEAR` and `FILL_RECT`.

**Why it is first:** it uses the two primitives that are already proven by
`gpu_demo`, so anything wrong here is a colour or addressing fault, not a
command fault.

14 stages, 2 s each, looping.

| # | Stage | Expected picture | What a failure means |
|---|---|---|---|
| 0-4 | solid red / green / blue / white / black | completely uniform field | a stray pixel or band = addressing or arbitration corruption |
| 5 | mid grey `0x8410` | even grey | wrong tint = channel permutation or RGB565 bit mapping |
| 6 | 8 vertical colour bars | 40 px each, hard edges, exact order W/Y/C/G/M/R/B/K | wrong bar width = word alignment; wrong order = byte swap |
| 7 | 8 horizontal colour bars | 30 px each | band height wrong = row addressing |
| 8 | 32x32 black/white checkerboard | 10 x 8 blocks, aligned | a block out of phase = bank/row aliasing |
| 9 | 4-px vertical white stripes | exactly one 32-bit word wide per stripe | width != 4 px = write-mask / lane fault |
| 10 | 4-px horizontal blue stripes | 30 bands | broken bands = burst fault |
| 11 | 1-px border + 4 corner markers | TL red, TR green, BL blue, BR white, thin outline all round | corners in the wrong place = flipped/rotated scanout |
| 12 | half red / half blue, 1-px white seam at x=160 | seam exactly centred | broken seam = byte-lane fault at the word midpoint |
| 13 | 1-px dots every 32 px + red "L" at top-left | grid of single white pixels | a missing/extra dot = single-pixel write fault |

---

## 2. `gpu_shapes_test` — drawing primitive stress

**Stresses:** `CLEAR`, `FILL_RECT`, `DRAW_LINE` (Bresenham), `OP_CLIP`, and the
clipping arithmetic in `gpu.sv:252-256`.

12 stages, looping.

| # | Stage | Expected picture |
|---|---|---|
| 0 | 5x4 grid | 20 rectangles of different sizes, each inside its cell outline |
| 1 | overlapping rectangles | red, then green, then blue, then yellow on top — later wins |
| 2 | 60 horizontal lines | evenly spaced cyan lines, no gaps or doubles |
| 3 | 80 vertical lines | evenly spaced magenta lines |
| 4 | diagonals + 12-ray starburst | both full diagonals plus rays in every octant |
| 5 | corners, edges, over-sized rects | four corner pixels; red rect clipped at x=319; green at y=239; blue clipped both ways |
| 6 | `OP_CLIP` window 80,60..240,180 | red block and white X **only inside** the window; then the screen turns solid blue (CLEAR ignores the clip window — see Limitations); then back to normal |
| 7 | zero-size rectangles | nothing drawn except 20 single white pixels along the bottom and one green pixel |
| 8 | 40-step staircase | clean alternating diagonal steps |
| 9 | 12 nested outlines | evenly nested rectangles, 8 px apart horizontally |
| 10 | same pattern drawn 3x | must look identical to drawing it once |
| 11 | fine stripe detector | unbroken white/blue bands with green verticals |

**Failure signatures:** a missing shape (command rejected → check the UART for
`!! GPU FAILURE`), a shape leaking outside the clip window (clip bug), a shape
wrapping to the next row (address bug), or a staircase with a broken step
(line stepper bug).

---

## 3. `gpu_swap_test` — double buffering

**Stresses:** `OP_SWAP` (`gpu.sv:668-673`), the `fb_base` / `draw_base`
exchange, and the display's `base_latched` handshake in `fb_line`.

Framebuffer 0 is SDRAM words `0x00000..0x0EFFF`; framebuffer 1 is
`0x10000..0x1EFFF` (each row is 256 words, 240 rows used).

8 stages.

| # | Stage | What to look for |
|---|---|---|
| 0 | red / blue, swap every 30 frames | only pure red or pure blue — **any horizontal band of the other colour is tearing** |
| 1 | white / black, swap every 4 frames | only pure white or pure black; grey rows = tearing |
| 2 | complementary stripe patterns, swap every 2 frames | stripe phase must be uniform across the whole screen |
| 3 | **off-screen marker, no swap for 2 s** | the screen must **not change**; then a white block with a red top edge must appear |
| 4 | 30 bars drawn during 30 frames, then one swap | the screen stays still while drawing, then all 30 bars appear at once — never bar-by-bar |
| 5 | swap every frame with a moving bar | smooth motion, no stale frame |
| 6 | one corner marker per buffer, alternating | alternates red top-left / blue bottom-right; **both visible at once, or a marker that will not clear, means the two base addresses alias** |
| 7 | clear + 6 primitives + swap every frame | 200 frames of stable motion |

Stages 3 and 6 are the only ones that can actually prove the two buffers are
distinct; the others are tearing checks.

---

## 4. `gpu_blit_test` — sprite and bitmap stress

**Stresses:** `OP_UPLOAD` and `OP_BLIT` including stride, colour key, and both
flip bits. Assets are uploaded once to SDRAM word `0x30000` (the same region
`gpu_demo` uses — above both framebuffers, far below the stack).

Source format: two RGB565 pixels per 32-bit word, low half = even x — exactly
what `fb_line.sv:76-83` assumes.

10 stages.

| # | Stage | Expected picture |
|---|---|---|
| 0 | 8 copies of a 16x16 checker | 8 identical sprites; a difference between them is a source-address or stride fault |
| 1 | 1-px-per-frame motion | three sprites slide smoothly one pixel at a time |
| 2 | orientation | 4 sprites: normal, h-flip, v-flip, both. The red corner block of the sprite marks its top-left, so each must show the red block in a different corner. Plus two 32x32 diagonal sprites, one flipped both ways |
| 3 | transparency | black-keyed rings over red/blue stripes — stripes must show *through* the ring's black background. The 5th sprite is drawn **without** the key and must hide the stripes |
| 4 | 30 sprites in one frame | 10 x 3 regular grid |
| 5 | overlapping sprites | staggered 8x8 and 16x16 sprites, later ones on top |
| 6 | edges and partial clipping | 4 exact corners, then sprites showing only half / a quarter at the right and bottom edges |
| 7 | stride | four 16-px windows showing the **left half** of a 32-px source row; two full 32-px blits; one deliberately **wrong** stride (8 instead of 16) that must look sheared — that is intentional |
| 8 | four sizes | 8x8, 16x16, 16x32, 32x32 side by side |
| 9 | four sprites in motion | 180 frames, no corruption |

---

## 5. `gpu_game_demo` — one-button game (optional item)

A flappy-style game. It is the only application that uses **input**.

| Input | Source | Status |
|---|---|---|
| Board button | `cpu_gpu_top.sv:216` → `button_input` (630 000-cycle debounce ≈ 10 ms) → CPU `0x1000_001C` bit 0 | primary; the same level lights LED5 |
| UART keys `' '` or `'w'` | post-boot `program_loader.sv:215` stops consuming bytes, so they reach `0x0080_0100` | convenience; in the RTL but **not tested on hardware** |
| Autopilot | after 4 s with no input the game plays itself | so the demo is never a dead screen |

Press **and hold** to flap. Holding gives one flap; release and press again for
the next one (the game detects the rising edge). A press shorter than the 10 ms
debounce is lost. The white blocks at the top-left are the score; the dim bar
below is the best score so far.

---

## 6. `gpu_stress_test` — sustained combined workload

Runs **forever**. Every frame: `CLEAR`, 12 `FILL_RECT` blocks, 12 grid
`DRAW_LINE`s, 6 `OP_BLIT` sprites, 3 comet tails, a tumbling 8x8 sprite with
horizontal flip, a border, and a 20-segment activity meter, then `SWAP` +
`WAIT_VBLANK`.

The load is deliberately bounded at roughly **190 command words per frame**
against a 512-word FIFO (`gpu.sv:95`). `gpu_demo` already sustains ~125 words
per frame, so this has headroom: if the picture degrades here it is a GPU
fault, not the application outrunning the interface. The activity meter at the
bottom sweeps once per second — if it stops sweeping, the GPU has stalled.

On any error or overflow bit the test paints the screen red, prints
`!! GPU FAILURE` with the status words, and parks — it never keeps drawing over
a failure.

---

## Recommended test sequence for tomorrow

Ranked from safest / most interpretable to most demanding. Each step adds one
capability, so a failure points at the thing that was just added.

| Order | Image | Adds | Why here |
|---|---|---|---|
| 0 | *(already done)* `gpu_demo.hex` | baseline | known good; confirms the board and bitstream before anything else |
| 1 | `gpu_color_test` | `CLEAR`, `FILL_RECT` | static, whole-screen, trivially interpretable. If this fails, nothing after it means anything |
| 2 | `gpu_shapes_test` | `DRAW_LINE`, `OP_CLIP` | adds the line stepper and clipping; failures are local and obvious |
| 3 | `gpu_swap_test` | `OP_SWAP` timing | a whole-screen property, easy to judge; only needs the primitives from steps 1-2 |
| 4 | `gpu_blit_test` | `OP_UPLOAD`, `OP_BLIT`, flips, colour key | most feature-dense; keep it after swap so a blit fault is not confused with a swap fault |
| 5 | `gpu_game_demo` | input + long-running interaction | proves the button path and hour-long stability under a real workload |
| 6 | `gpu_stress_test` | everything, sustained | last, because it is the hardest to diagnose when it fails |

Total for steps 1-4: about 4 minutes of watching, plus reload time. Leave
`gpu_stress_test` running for at least 10-15 minutes as a soak.

---

## Limitations and things to be aware of

These come from reading the RTL, and each is either an inherent property or a
deliberately unexercised feature. None is a confirmed bug.

1. **`CLEAR` ignores the `OP_CLIP` window.** `OP_CLEAR` sets its bounds to the
   full screen (`gpu.sv:650-656`), so a `CLEAR` after `OP_CLIP` still wipes
   everything. Stage 6 of `gpu_shapes_test` demonstrates it. `FILL_RECT` *is*
   clipped (`gpu.sv:252-256`).

2. **Negative coordinates do not clip — the shape disappears.** Rectangle and
   line coordinates are unsigned 16-bit (`gpu.sv:662-663`), so `x = -20` arrives
   as 65516 and the clipped rectangle is empty. Only right/bottom clipping
   works. The tests clamp in the driver, as `gpu_demo` does.

3. **The BLIT colour key is always black.** `gpu.h`'s `gpu_blit()` puts colour
   `0` in the head word, and the RTL compares against that head colour
   (`gpu.sv:410`). Using another key needs a different driver helper; the tests
   do not.

4. **4bpp / 8bpp blits are not used and will not display correctly.** `BLIT`
   flag bit 3 selects an 8bpp source, but `fb_line` has no `bitmap_fmt` input in
   `cpu_gpu_top.sv` — the whole framebuffer is interpreted as RGB565. No test
   sets flag bit 3.

5. **`OP_STRETCH` (0x0E) is unused.** It is compiled in (`FULL2D` is true for
   `GPU3D = 0`) and takes 6 arguments, but `st_xstep` / `st_ystep` are 32-bit
   DDA accumulators (`gpu.sv:914-954`) whose fixed-point scale is undocumented
   in this repository, and nothing has ever exercised it. Scaling is therefore
   **not** tested rather than guessed at.

6. **Only the bitmap layer exists.** `fb_line` is instantiated with
   `layer_ctrl[1:0]`; the VDP's tile, sprite, window, Mode 7 and audio paths are
   not present. `bg_color` only matters when `layer_ctrl[0] = 0`, which none of
   the tests do.

7. **UART keyboard input will drop fast typing.** The receiver has a single
   holding register, and `gpu_game_demo` polls it once per frame (~16.7 ms).
   That is fine for a human tapping a key, but characters sent back-to-back at
   115200 will overrun. The status bit 1 reflects that.

8. **Holding the button gives exactly one flap.** `button_pressed` is a
   debounced *level*, so the game has to detect the rising edge itself.

9. **`tl_hold()` uses queued `WAIT_VBLANK` commands, not a CPU delay loop.**
   The FIFO back-pressures the CPU, so the hold is frame-accurate and also
   exercises `OP_WAIT_VBLANK` on every stage of every test. It stays well under
   the 512-word FIFO.

10. **Framebuffer memory layout is `256` words per row, not 160.** So one
    320x240 buffer is 240 x 256 words = 245 760 bytes, both buffers occupy SDRAM
    words `0..0x1EFFF`, and the program base `0x1FC00` sits immediately after
    them. Uploaded assets must avoid that range; all tests use word `0x30000`.

11. **`OP_CLIP` has an unusual edge case**, visible in `gpu.sv:698-703`: when
    `x0` or `y0` is off-screen the RTL forces `cx0 = 1` / `cy0 = 1` so the region
    ends up empty rather than one column wide. The tests never pass an
    off-screen clip origin, so this is untested.

## What was verified here, and what was not

**Verified in this session:** all six images compile and link with
`riscv64-elf-gcc` for `rv32i_zicsr`; `_start` == `0x0008_0000`; no M-extension
instruction appears in any image; no undefined libgcc helper is referenced
(the links are `-nostdlib`, so an accidental `/`, `%` or runtime `*` would have
failed the link); every image passes `send_program.py --dry-run` with the
correct `RVP1` magic, base and checksum; `.bss` ends at or below `0x81F64`, so
neither the SDRAM asset region at CPU `0xC1000` nor the stack at `0x7FFFF0`
collides with any application's data.

**Not verified:** none of this has been run on the board. The expected pictures
above are derived from the RTL, not from observation. Two specific assumptions
remain untested: that the `tl_hold()` command queue behaves as framed above,
and that post-boot UART key input reaches the CPU.
