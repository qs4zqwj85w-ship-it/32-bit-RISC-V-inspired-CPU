# GPU extension — CPU + reduced 2D Tiny GPU (`27_CPU_GPU/`)

Integration of the RV32I multi-cycle CPU in this repository with the **reduced
2D graphics accelerator** configuration of the **Nano Tang Tiny GPU**, for the
Tang Nano 20K.

The GPU sources are vendored under `third_party/tang-tiny-gpu/`, unmodified,
together with the upstream `LICENSE.txt` (section 12). Only the subset the
integrated design actually builds is vendored — nine RTL files plus
`scripts/fix_netlist.py` (section 6.2). The rest of the upstream project is
neither present nor required.

Everything under `27_CPU_GPU/` is new integration code. No CPU or GPU RTL,
constraint file or root `build.sh` is modified — see section 11.2. This file is
the authoritative reference for the integrated system's exact details.

Bare relative paths below (`CPU_GPU_build.sh`, `sim/…`, `software/…`, `tools/…`,
`constraints/…`, `build/…`) refer to files under `27_CPU_GPU/`. Vendored files
are always written as `third_party/tang-tiny-gpu/…`.

```
                        ┌─────────────────────── clk_sys 63.0 MHz ────────────────────────┐
  27 MHz ─► rPLL ──────►│ CPU (19_CPU/CPU.sv, unchanged)                                   │
            (GPU's two                          │   ├─ 4 KiB BRAM  (0x0000_0000, `jal 0x80000` stub)                │
                        │   │   115200 UART ─► uart_rx ─► program_loader ─► SDRAM client "d" │
             rPLLs)     │   └─ sdram_mem_* port ─► cpu_mem_adapter ─┬─► SDRAM client "c" ──┤
                        │                                          └─► cpu_gpu_mmio ──────┤
                        │                                                 │                │
                        │                                       command   │   registers    │
                        │                                       words     ▼                │
                        │                              gpu.sv (GPU3D=0) ────────────────────┤
                        │                                 │  draw / upload traffic       │
                        │                                 ▼                              │
                        │                       fb_line (scanout reads) ──┐                │
                        │                                              ▼                │
                        │                                       sdram_arb_rr              │
                        │                          (a display > b GPU / c CPU / d loader)  │
                        │                                              │                │
                        │                                       sdram_ctrl (63 MHz)       │
                        └──────────────────────────────────────────────┼────────────────┘
                                                                       ▼
                                                        in-package SDRAM (8 MB)

  clk_pix 25.2 MHz: vdp_video (320x240 content in a 640x480@60 timing) ─► dvi_tx ─► HDMI pins
  clk_ser 126  MHz: TMDS serialisers inside dvi_tx
```

---

## 1. What is implemented, and how far it is verified

Four levels of evidence are kept separate throughout this document: **simulation**,
**build** (elaboration, synthesis, place-and-route, bitstream packing),
**programming** (configuration of the FPGA), and **physical functional
validation** (observed behaviour on the board). Programming the FPGA is not
functional validation.

| Item | Status |
|---|---|
| Clock/reset generation (`cpu_gpu_clocks.sv`) | Implemented; synthesized, placed, routed and packed (section 8.5) |
| CPU memory adapter with read-ahead line (`cpu_mem_adapter.sv`) | Implemented, **simulated** (8.2, 8.4); in the built bitstream |
| GPU register window + command push (`cpu_gpu_mmio.sv`) | Implemented, **simulated** (8.2); in the built bitstream |
| SDRAM arbitration incl. CPU and loader clients (`sdram_arb_rr.sv`) | Implemented, **simulated** (8.2, 8.3); in the built bitstream |
| UART receiver (`uart_rx.sv`) | Implemented, **simulated** (bit-level, 8.3); in the built bitstream |
| Program loader (`program_loader.sv`) | Implemented, **simulated** end to end (8.3); in the built bitstream |
| Host sender (`tools/send_program.py`) | Framing/checksum cross-checked against the RTL and run against the shipped image; **never used with a board** |
| Top level (`cpu_gpu_top.sv`) | Elaborated (8.1), **synthesized, placed, routed, packed** (8.5), **programmed** (8.6) |
| Instruction fetch + data access from SDRAM | **Simulated**: two programs linked at `0x0008_0000` (8.2, 8.4) |
| GPU command execution from CPU commands | **Simulated**: `CLEAR` reached the framebuffer (8.2) |
| Resource fit | **Measured** in P&R: 49 % LUT4, 19 % BSRAM (8.5, section 10) |
| Timing closure at 63 MHz / 126 MHz | **Not established** — no SDC exists; P&R reports estimates against a 12 MHz default target (8.5) |
| Physical UART loading, real SDRAM, CPU execution from a loaded image, HDMI output | **Not verified on hardware** (8.6) |

The simulation is in `27_CPU_GPU/sim/` (section 8). Bitstream: `27_CPU_GPU/build/cpu_gpu.fs`.

---

## 2. Memory map

The CPU's `sdram_mem_addr` port is a **23-bit byte offset** from
`19_CPU/CPU.sv`'s `SDRAM_BASE = 0x0000_1000`, so:

> `sdram_mem_addr = cpu_address − 0x1000`

| CPU byte address | SDRAM byte offset | Size | Contents |
|---|---|---|---|
| `0x0000_0000`–`0x0000_0FFF` | — (on-chip) | 4 KiB | CPU BRAM: `program.mem`, reset vector, boot stub. **Not SDRAM.** |
| `0x0000_1000`–`0x0003_CFFF` | `0x000000`–`0x03BFFF` | 240 KiB | **Framebuffer 0** (`fb_base = 0`) |
| `0x0003_D000`–`0x0004_0FFF` | `0x03C000`–`0x03FFFF` | 16 KiB | unused padding (see note) |
| `0x0004_1000`–`0x0007_CFFF` | `0x040000`–`0x07BFFF` | 240 KiB | **Framebuffer 1** (`fb_base = 256`) |
| `0x0007_D000`–`0x0007_EFFF` | `0x07C000`–`0x07EFFF` | 12 KiB | unused (still plain SDRAM) |
| `0x0008_0000`–`0x007F_FFFF` | `0x07F000`–`0x7FEFFF` | 7.5 MiB | **CPU program + data** (read-ahead buffered) |
| `0x0080_0000`–`0x0080_0FFF` | `0x7FF000` | 4 KiB | **GPU / peripheral register window** (MMIO) |

**Framebuffer layout (from `third_party/tang-tiny-gpu/rtl/gpu3d/fb_line.sv`):** a
scanout line `y` is read from SDRAM word `(fb_base + y) * 256`, i.e. **1 KiB
stride per line even though only 160 words (320 RGB565 pixels) are used**.
240 lines × 1 KiB = 240 KiB per buffer. One word holds two pixels, low half =
even `x`; `RGB565 = {R5,G6,B5}`. The 16 KiB between the buffers is the
difference between 240 KiB and the GPU's 256 Ki-word (`fb_base` is in units of
256 words = 1 KiB) buffer spacing.

The CPU can read and write the framebuffers directly at the addresses above
(the adapter does not buffer anything below `0x0008_0000`), which is how the
existing `25_framebuffer`-style software drawing keeps working. Those accesses
are *not* cached, so the CPU always observes what the GPU just drew.

### Why the CPU program lives at 0x0008_0000

Instruction fetch and data access share one port inside `19_CPU/CPU.sv`, and
`18_control_fsm/control_fsm.sv` already has `FETCH → FETCH_WAIT → …` and
`SDRAM_WAIT` states that wait for `sdram_mem_done`, so **the CPU can already
fetch instructions from variable-latency memory with no RTL change**. The
BRAM keeps the first 4 KiB (`program.hex` / `INIT_FILE`) and only needs to
contain a jump into SDRAM:

```asm
_boot:  jal zero, _start        # the only word in BRAM (address 0x0000_0000)
```

`sim/prog/link.ld` is a working example of that layout, and
`software/uart_hello/link.ld` is a second one for an image that is only ever
loaded over UART.

---

## 3. GPU register window (MMIO)

`cpu_gpu_mmio.sv`, CPU addresses `0x0080_0000` + `offset`:

| Offset | Access | Name | Meaning |
|---|---|---|---|
| `0x000` | W32 | `GPU_CMD` | Push one 32-bit command word into the GPU FIFO. The store **stalls the CPU until the GPU's `ext_ready` is high** — a command can never be dropped. |
| `0x004` | R32 | `GPU_STATUS` | `bit0` busy, `bit1` error, `bit2` FIFO overflow (wraps `gpu.sv`'s 8-bit `rdata` status) |
| `0x008` | R32 | `SYS_STATUS` | `bit0` SDRAM init done, `bit1` both PLLs locked, `bit2` command FIFO has room, `bit3` UART byte waiting, `bit4` UART overrun, `bit5` CPU released by the loader, `bit6` loader rejected a transfer, `[15:8]` display line underflow count (saturating) |
| `0x00C` | W8 | `REG_SEL` | Select a GPU byte register (0x00–0x7F) |
| `0x010` | R/W8 | `REG_DATA` | Read/write that register. Writing index `0x30` is **ignored** (that is the GPU's own byte-serial command assembler, which drops words when full — all commands go through `GPU_CMD` instead) |
| `0x014` | W8 | `CMD_FLUSH` | Drop pending command words |
| `0x100` | R8 | `RX_DATA` | Pop one received UART byte |
| `0x104` | R32 | `RX_STATUS` | `bit0` byte available, `bit1` overrun |

The CPU's own legacy UART window is separate and unchanged: `0x1000_0000`
`UART_DATA` (write a byte) and `0x1000_0004` `UART_STAT` (bit0 = transmitter
busy). The loader shares that transmitter but not those registers.

Byte registers that exist in this configuration (from `gpu.sv`):
`0x40` status, `0x41/0x42` FIFO free words, `0x44/0x45` `fb_base`,
`0x46/0x47` `draw_base`, `0x48/0x49` `bg_color`, `0x4A` `layer_ctrl`,
`0x4C/0x4D` `bitmap_key`.

Command words are the GPU's own format — `[31:24]` opcode, `[23:16]` flags /
upload count low byte, `[19:16]` flags, `[15:0]` colour — followed by the
opcode's arguments. `software/gpu.h` encodes them (`OP_CLEAR`, `OP_FILL_RECT`,
`OP_SWAP`, `OP_UPLOAD`, `OP_POINT`, `OP_DRAW_LINE`, `OP_CLIP`, `OP_BLIT`,
`OP_REG_WRITE`, `OP_WAIT_LINE`, `OP_WAIT_VBLANK`), with `software/gpu_demo.c`
as an example. Commands that only exist in the 3D configuration
(`OP_TRI`, `OP_CLEAR_Z`, `OP_SET_TEX`, `OP_CLUT_WRITE`, `OP_BEGIN/END_SCENE`)
are rejected by `gpu.sv` with `error` when `GPU3D = 0`.

**Reset behaviour:** the register block is reset by `rst_sys` (S1 / power-on).
The GPU's own register state (`fb_base = 0`, `draw_base = 256`, FIFO empty)
comes from `gpu.sv`'s reset, so the CPU sees a blank framebuffer 0 with
drawing pointed at framebuffer 1 after reset — the same state the SPI/HSTX
host used to see.

---

## 4. Clocks, resets, PLLs

`cpu_gpu_clocks.sv` replaces the CPU's `23_SDRAM/gowin_rpll.v` +
`24_HDMI/gowin_hdmi_pll.sv` pair and the GPU's `top_core.sv` PLL block with the
**GPU's two `rPLL`s only** (the device has exactly 2):

| Clock | Frequency | Source | Loads |
|---|---|---|---|
| `clk_sys` | 63.0 MHz | `rPLL` #1 CLKOUT + `CLKDIV`/5 of the 315 MHz VCO | CPU, UART TX/RX, GPU command engine, register window, arbiter, `sdram_ctrl`, `fb_line` system side |
| `clk_pix` | 25.2 MHz | `rPLL` #1 CLKOUTD (÷5 of 126) | `vdp_video` timing, `dvi_tx` pixel side |
| `clk_ser` | 126.0 MHz | `rPLL` #1 CLKOUT (×2 of 63) | TMDS serialisers in `dvi_tx` |
| `clk_sdram` | 63.0 MHz, phase-shifted | `rPLL` #2 (`PSDA = 0`) | `ODDR` → `O_sdram_clk` only |
| `clk` (board) | 27 MHz | pin 4 | PLL reference |

Details:

* This is the **same clock structure `top_core.sv` uses**, which is the
  configuration the GPU project validated on hardware: 63 MHz system clock,
  25.2 MHz pixel clock, 126 MHz serialiser, and a phase-shifted 63 MHz output
  driven through `ODDR` (`D0 = 0` on the rising edge, `D1 = 1` on the falling
  edge) to produce the 180° SDRAM clock the controller expects.
* The CPU therefore runs at **63 MHz instead of 27 MHz**. Every CPU module is
  a plain synchronous design with no clock-frequency assumptions **except**
  two, which the new top level parameterises instead of editing:
  `uart_transmitter` gets `CLK_HZ(63_000_000)` and `button_input` gets
  `DEBOUNCE_CYCLES(630_000)` (≈10 ms, the same as 270,000 cycles at 27 MHz).
  `machine_csrs`/`m_division` are frequency-independent.
* **No CDC is needed in the datapath.** The CPU, GPU, arbiter and SDRAM
  controller are all in `clk_sys`. The only crossings are inside `fb_line`
  (`clk_pix` line request → `clk_sys` composer → `clk_pix` line buffer read),
  which is the GPU's own, unmodified, already-working toggle/gray-code
  synchroniser, and inside `dvi_tx` (`clk_pix` → `clk_ser`, also unchanged).
* Reset: `rst_sys` / `rst_pix` are active-high, asserted asynchronously and
  released synchronously by `cpu_gpu_clocks.sv`, which also holds them until
  both PLLs are locked. `btn_s1` (pin 88, board pull-down) adds a manual
  reset. Nothing in the CPU or GPU expects an active-low reset.
* P&R places exactly **2 of 2 `rPLL`s, 1 `BUFG` and 1 `CLKDIV`** (section 10),
  which is the intended clock resource use.

### SDRAM controller and its timing assumptions

There is **one** physical controller
(`third_party/tang-tiny-gpu/rtl/vdp/sdram_ctrl.sv`, instantiated with
`CLK_HZ(63_000_000)`). The CPU's own `23_SDRAM/sdram.v` (Verilog, another
phase/PLL scheme) and `23_SDRAM/sdram_service.sv` (the CPU-only top's arbiter)
are **not** instantiated.

The controller's own header states its assumptions, and the integrated design
respects all of them:

* clock 63 MHz, `rd_sample = 5` — the only sampling point the GPU project
  found correct on this board at 63 MHz. It is hard-wired (`mem_test`, which
  normally owns that register, is not part of the reduced configuration).
* `len` 1…256 words, and **a burst may not cross a 256-word row boundary**
  (`addr[7:0] + len ≤ 256`). `cpu_mem_adapter` honours this by using an
  aligned `BUF_WORDS`-word line (`BUF_WORDS ≤ 8`), and `fb_line`/`gpu.sv`
  bursts are 1…64 words starting at their own aligned addresses.
* power-on initialisation, refresh and the 4096-row/8-column geometry are
  internal to `sdram_ctrl`; `init_done` is exported as `SYS_STATUS[0]` and
  `led[1]`.
* writes are masked (`wmask`), so byte/halfword stores need no
  read-modify-write.

### Arbitration — `sdram_arb_rr.sv` (new)

The upstream `sdram_arb.sv` gives client **b** (GPU) priority over **c** (CPU)
with no round robin, which would starve instruction fetch behind a `CLEAR`
(600 write bursts). The new arbiter keeps the display's absolute priority and
round-robins the rest:

| Priority | Client | Behaviour |
|---|---|---|
| 1 (highest) | **a** — display line fill (`fb_line`) | Absolute; a granted burst is never interrupted. Display deadlines are unchanged from the GPU build. |
| 2 | **b** — GPU draw / upload | Round-robin with **c** and **d** |
| 3 | **c** — CPU fetch + load/store | Round-robin with **b** and **d**; the CPU gets the bus after at most one other burst |
| 4 | **d** — program loader write | Round-robin with **b** and **c**; one word per burst |

A burst, once granted, runs to completion (`sdram_ctrl` has no abort), so the
worst-case wait a CPU fetch sees is the tail of one display burst plus one
other burst. With 64-word GPU bursts at 63 MHz that is on the order of 1 µs.

---

## 5. GPU configuration: what is in and what is out

`gpu.sv` with `GPU3D = 0` is the GPU's **full-2D** command engine
(`FULL2D = GPU3D == 0`), and it is instantiated unmodified with its default
`SRC_W = 320`, `SRC_H = 240`, `FIFO_WORDS = 512`.

**Included** (vendored under `third_party/tang-tiny-gpu/`, instantiated
unmodified):

| File | Role |
|---|---|
| `rtl/vdp/gpu.sv` (`GPU3D = 0`) | command FIFO (512 words), decoder, point/line/rect/blit/upload/stretch, double buffer, clip, wait, `REG_WRITE` |
| `rtl/gpu3d/fb_line.sv` | bitmap-layer scanout: 2 line buffers, RGB565, colour key, `bg_color` |
| `rtl/vdp/vdp_video.sv` (`fb_en = 1`) | 640x480@60 timing + `fb_rgb` mux; the test-pattern `vdp_core` is elaborated but optimised away |
| `rtl/vdp/video_timing.sv` | timing generator used by `vdp_video` |
| `rtl/vdp/vdp_core.sv` | test-pattern core kept for elaboration (optimised away with `fb_en = 1`) |
| `rtl/vdp/tmds_encoder.sv`, `rtl/gowin/dvi_tx.sv` | TMDS encode + serialise (`OSER10`), single display pipeline |
| `rtl/vdp/sdram_ctrl.sv` | the only SDRAM controller |
| `rtl/gowin/blackbox/gowin_prims.sv` | `rPLL`/`ODDR`/`OSER10` primitive declarations |

**Excluded, with the reason** (these upstream files are *not* vendored):

| File | Why |
|---|---|
| `vdp/line_compositor.sv` | the full 2D VDP compositor: **40 BSRAM** for tiles/sprites/Mode 7/8bpp/light map. `fb_line` is the GPU project's own bitmap-only replacement and produces the same picture for bitmap-only content. |
| `vdp/tile_layer.sv`, `sprite_layer.sv`, `mode7_layer.sv` | only consumed by `line_compositor` |
| `vdp/audio_out.sv`, `spi_slave.sv`, `hstx_rx.sv`, `vdp_regs.sv`, `mem_test.sv`, `frame_crc.sv` | external-host / audio / test infrastructure; not needed once the CPU is the host. Their functions are replaced by `cpu_gpu_mmio.sv` (registers, command inlet), `uart_rx.sv` (program load) and `cpu_gpu_top.sv`'s LEDs. |
| `vdp/sdram_arb.sv` | replaced by `27_CPU_GPU/sdram_arb_rr.sv` (adds the CPU and loader clients, removes GPU-over-CPU starvation) |
| `rtl/gpu3d/*` (`raster3d`, `tile_engine`, `tri_engine`, `tri_setup`, `smul36x18`, `mul_probe`) | the 3D engine — explicitly out of scope |
| `rtl/gowin/top*.sv` | GPU board-level tops (SPI/HSTX hosts); replaced by `cpu_gpu_top.sv` |
| CPU `24_HDMI/*`, `25_framebuffer/*`, `23_SDRAM/sdram.v`, `sdram_service.sv`, `19_CPU/cpu_fpga_top.sv` | the CPU's own display and SDRAM infrastructure; the GPU owns both now |

Ports of `gpu.sv` left unconnected in `cpu_gpu_top.sv` are exactly those whose
consumers are excluded — tile/sprite/Mode 7/palette/VRAM/audio/3D outputs and
`ready`. They are listed one by one in the comment above the instantiation.

---

## 6. Files

### 6.1 Added by this integration

Paths in the first column are relative to `27_CPU_GPU/`, except where a
repository top-level directory is given.

| Path | Purpose |
|---|---|
| `cpu_gpu_top.sv` | integrated top level (CPU + adapter + MMIO + GPU + display + SDRAM + loader) |
| `cpu_gpu_clocks.sv` | the GPU's two-`rPLL` clock/reset scheme, shared by CPU and GPU |
| `cpu_mem_adapter.sv` | CPU `sdram_mem_*` → SDRAM client + register window; read-ahead line; byte write masks |
| `cpu_gpu_mmio.sv` | GPU register window, command-word push with back-pressure, UART RX window, status |
| `sdram_arb_rr.sv` | display > (GPU ↔ CPU ↔ loader round-robin) arbiter |
| `uart_rx.sv` | 115200 8N1 receiver (the CPU had no RX path) |
| `program_loader.sv` | UART image → SDRAM client "d" → CPU release; header/checksum/timeout checks |
| `software/boot_stub.hex` | the single BRAM word (`jal zero, 0x00080000`) |
| `CPU_GPU_build.sh` | synthesis → netlist fix → P&R → bitstream, into `build/` |
| `constraints/cpu_gpu_top.cst` | pin constraints for this top (copied pin numbers, no PLL settings) |
| `tools/send_program.py` | host-side sender: parses `$readmemh`, builds the frame, waits for 'K'/'E' |
| `software/gpu.h`, `software/gpu_demo.c` | C driver and example for the register window |
| `software/uart_hello/{app.S,link.ld,build.sh,uart_hello.hex,README.md}` | minimal loader/CPU validation app and its image (section 8.4) |
| `sim/tb_cpu_gpu_path.sv`, `sim/run_sim.sh`, `sim/prog/*` | CPU + GPU integration testbench, runner and C test program |
| `sim/tb_program_loader.sv`, `sim/run_loader_sim.sh` | loader testbench + runner (section 8.3) |
| `sim/tb_uart_hello.sv`, `sim/run_uart_hello_sim.sh` | runs the `uart_hello` image on the real CPU (section 8.4) |

Build outputs (`cpu_gpu.json`, `cpu_gpu_pnr.json`, `cpu_gpu.fs`, `*.log`) are
written to `build/`, which is git-ignored; they are not sources.

### 6.2 Vendored upstream subset

`third_party/tang-tiny-gpu/` contains only what the build reads:

| Path under `third_party/tang-tiny-gpu/` | Purpose |
|---|---|
| `LICENSE.txt` | upstream license (Apache-2.0 WITH SHL-2.1) |
| `rtl/vdp/gpu.sv` | 2D command engine |
| `rtl/gpu3d/fb_line.sv` | bitmap scanout |
| `rtl/vdp/vdp_video.sv`, `rtl/vdp/video_timing.sv`, `rtl/vdp/vdp_core.sv` | display timing |
| `rtl/vdp/tmds_encoder.sv`, `rtl/gowin/dvi_tx.sv` | DVI output |
| `rtl/vdp/sdram_ctrl.sv` | the SDRAM controller |
| `rtl/gowin/blackbox/gowin_prims.sv` | Gowin primitive declarations |
| `scripts/fix_netlist.py` | post-synthesis netlist fix used by the build |

That is nine RTL files and one script. Nothing else from the upstream project
is needed to build this design.

---

## 7. Building and programming

### 7.1 Build

```bash
bash 27_CPU_GPU/CPU_GPU_build.sh
```

The script runs from the repository root and performs four stages:

1. **Source check** — verifies all 42 allowlisted RTL files exist, including
   the vendored GPU subset and `third_party/tang-tiny-gpu/scripts/fix_netlist.py`.
2. **Synthesis** — `yosys -m slang` with `read_slang --std 1800-2017 --top
   cpu_gpu_top`, then `synth_gowin -family gw2a -nolutram`, writing
   `build/cpu_gpu.json` (log: `build/synth.log`).
3. **Netlist fix** — `python3 third_party/tang-tiny-gpu/scripts/fix_netlist.py
   build/cpu_gpu.json cpu_gpu_top` (log: `build/fix_netlist.log`).
4. **Place and route, then packing** — `nextpnr-himbaechel --device
   GW2AR-LV18QN88C8/I7 --vopt family=GW2A-18C --vopt
   cst=27_CPU_GPU/constraints/cpu_gpu_top.cst`, then `gowin_pack -d GW2A-18C`
   (logs: `build/pnr.log`, `build/pack.log`).

Output: **`27_CPU_GPU/build/cpu_gpu.fs`**. The build **does not program the
FPGA**; its last line says so. It also does not load an application.

Prerequisites: OSS CAD Suite (`yosys` with the `slang` plugin,
`nextpnr-himbaechel`, `gowin_pack`), `python3`, and the environment script the
build sources from `$HOME/tools/oss-cad-suite/environment`. `INIT_FILE`
defaults to the absolute path of `27_CPU_GPU/software/boot_stub.hex` and can be
overridden in the environment.

The integration files it compiles are:

```
# CPU (unchanged) + its internal byte-splitting adapter
19_CPU/CPU.sv
01_Register_File/register_file.sv  06_memory/memory_subword.sv
12_muxes_32/mux4_32.sv             12_muxes_32/mux2_32.sv
02_alu/alu.sv                      09_ALU_out_reg/alu_out_reg.sv
16_memory_address_mux/memory_address_mux.sv
15_next_pc_mux/next_pc_mux.sv      03_imm_gen/imm_gen.sv
08_MDR/mdr.sv                      17_memory_writeback_mux/memory_writeback_mux.sv
14_alu_input_muxes/alu_input_muxes.sv
05_PC/pc.sv                        04_decoder/decoder.sv
11_op_AB_reg/op_AB_reg.sv          07_instruction_register/instruction_register.sv
18_control_fsm/control_fsm.sv      10_MAR/mar.sv
13_branch_control/branch_control.sv
21_CSR/machine_csrs.sv             22_M_Extension/m_extension.sv
22_M_Extension/m_division.sv       23_SDRAM/sdram_adapter.sv

# peripherals
20_UART/uart_tx.sv                 26_physical_pins/button_input.sv

# GPU, reduced 2D configuration (vendored, unmodified)
third_party/tang-tiny-gpu/rtl/vdp/gpu.sv
third_party/tang-tiny-gpu/rtl/gpu3d/fb_line.sv
third_party/tang-tiny-gpu/rtl/vdp/vdp_video.sv
third_party/tang-tiny-gpu/rtl/vdp/video_timing.sv
third_party/tang-tiny-gpu/rtl/vdp/vdp_core.sv
third_party/tang-tiny-gpu/rtl/vdp/tmds_encoder.sv
third_party/tang-tiny-gpu/rtl/vdp/sdram_ctrl.sv
third_party/tang-tiny-gpu/rtl/gowin/dvi_tx.sv
third_party/tang-tiny-gpu/rtl/gowin/blackbox/gowin_prims.sv

# integration (this directory)
27_CPU_GPU/cpu_gpu_clocks.sv   27_CPU_GPU/sdram_arb_rr.sv
27_CPU_GPU/cpu_mem_adapter.sv  27_CPU_GPU/cpu_gpu_mmio.sv
27_CPU_GPU/uart_rx.sv          27_CPU_GPU/program_loader.sv
27_CPU_GPU/cpu_gpu_top.sv
```

**Do not also add** (duplicate module names or superseded infrastructure):

| Must not be added | Conflict |
|---|---|
| `24_HDMI/video_timing.sv` | second module named `video_timing` (the GPU copy is the one `vdp_video` needs) |
| `24_HDMI/tmds_encoder.sv` | second module named `tmds_encoder` |
| `24_HDMI/video_pattern.sv`, `video_pattern_teddy.sv`, `video_core.sv`, `tmds_video_core.sv`, `serializer.sv`, `differential_output.sv`, `gowin_hdmi_pll.sv` | CPU display path, not used |
| `25_framebuffer/*` | CPU framebuffer, not used |
| `23_SDRAM/sdram.v`, `23_SDRAM/sdram_service.sv`, `23_SDRAM/gowin_rpll.v` | second SDRAM controller / second PLL |
| `19_CPU/cpu_fpga_top.sv` | old top level |
| any other `third_party/tang-tiny-gpu/rtl/vdp/{top*,line_compositor,tile_layer,sprite_layer,mode7_layer,audio_out,spi_slave,hstx_rx,vdp_regs,mem_test,frame_crc,sdram_arb}.sv` | see section 5 (not vendored) |
| `third_party/tang-tiny-gpu/rtl/gpu3d/*.sv` except `fb_line.sv` | 3D engine |
| `old/**` | duplicate `CPU`, `memory_subword`, `cpu_fpga_top` |

**Constraints:** `27_CPU_GPU/constraints/cpu_gpu_top.cst` assigns the same
physical pins the two existing board files already use — `clk` 4, `btn_s1` 88,
`button_n` 72, `uart_tx` 69, `uart_rx` 70, `led[0..5]` 15–20, TMDS 33–40
(`LVDS25`), and the in-package SDRAM internal I/O locations. Do not add
`cpu_fpga_top.cst` or `tangnano20k.cst` alongside it: their port names
(`clk_27m`, `hdmi_clk_p`, `hdmi_data0_p`, `led0_n`, …) do not match this top
level, and mixing them would try to place both old and new tops.

**There is no SDC file** in this project or in the vendored tree, and the
build passes no `--freq`. Timing is therefore not constrained; see section 8.5
for what the P&R log actually reports and section 9 for why that is not
closure.

### 7.2 Programming the FPGA

```bash
openFPGALoader -b tangnano20k 27_CPU_GPU/build/cpu_gpu.fs
```

This configures the FPGA from `build/cpu_gpu.fs` (SRAM configuration; it does
not write flash). It is a separate step from the build, and both are separate
from loading an application. Successful programming means the tool completed
the configuration and reported DONE — it says nothing about what the design
does on the board (section 8.6).

### 7.3 Loading an application

Done at run time over the board's USB serial port, not by the build:

```bash
python3 27_CPU_GPU/tools/send_program.py my_app.hex -p /dev/cu.usbserial-XXXX
```

See section 11 for the wire format, the reply codes and the application
requirements. `software/uart_hello/` is a ready-made image that exercises this
path.

`HOLD_CPU_UNTIL_LOADED = 0` (top-level parameter) restores the old behaviour of
starting the CPU from `INIT_FILE` immediately instead of waiting for an image.

---

## 8. Verification that was actually run

### 8.1 Elaboration (Verilator 5.053)

```
verilator --lint-only -sv --top-module cpu_gpu_top <file list of section 7.1>
```

47 modules elaborated, **no errors and no warnings from `27_CPU_GPU/*`**. The
remaining warnings are pre-existing in `sdram_adapter.sv`, `decoder.sv`,
`button_input.sv`, `uart_tx.sv`, `memory_subword.sv`, `tmds_encoder.sv`.

### 8.2 Simulation — `sim/run_sim.sh`

```bash
./27_CPU_GPU/sim/run_sim.sh              # BUF_WORDS=4
BUF_WORDS=1 ./27_CPU_GPU/sim/run_sim.sh  # read-ahead off, for comparison
```

It compiles a real RV32I program (`sim/prog/`, linked at `0x0008_0000`), runs
the **real** `CPU.sv`, `cpu_mem_adapter`, `cpu_gpu_mmio`, `sdram_arb_rr` and
`gpu.sv`, and replaces only the physical SDRAM with a contract model that
performs masked word writes and multi-word burst reads. Checks:

| Check | Result |
|---|---|
| CPU fetches and executes a program from SDRAM through the adapter/arbiter | pass |
| Byte store → `wmask` → SDRAM → load returns the right word (little endian) | pass (`0x5566_7787`) |
| MMIO read of `SYS_STATUS` | pass (`0x07`) |
| MMIO byte-register write and read-back of GPU `0x48` | pass (`bg_color = 0x001F`) |
| One 32-bit command word assembled from four byte stores, pushed to the FIFO | pass (1 word) |
| GPU executed the `CLEAR` and wrote the draw framebuffer | pass (write bursts observed at word ≥ `0x10000`) |
| No watchdog timeout (CPU never stalls permanently) | pass |

Measured cost of the read-ahead line (same program, same model, cycles to the
end sentinel):

| `BUF_WORDS` | cycles | speed-up |
|---|---|---|
| 1 (off) | 3327 | 1.00× |
| 2 | 2532 | 1.31× |
| **4 (default)** | **2206** | **1.51×** |
| 8 | 2184 | 1.52× |

4 words is the knee; 8 costs 4 more 32-bit words of registers for ~1 %.
These are simulation numbers for a 58-word program with a GPU `CLEAR` running
concurrently — not a hardware benchmark.

### 8.3 Simulation — `sim/run_loader_sim.sh`

```bash
./27_CPU_GPU/sim/run_loader_sim.sh
```

Drives the serial line bit by bit at 115200 8N1 on a 63 MHz clock through the
real `uart_rx`/`uart_tx`, and runs the real `program_loader`, CPU,
`cpu_mem_adapter`, `cpu_gpu_mmio` and `sdram_arb_rr`. `sdram_ctrl` is replaced
by a contract model (masked word writes, `LAT = 6`); the GPU is replaced by a
byte-register file plus a command sink (the real GPU is section 8.2, which also
still passes unchanged: 2206 cycles); a display client bursts 8 words out of
the framebuffer every 1000 clocks and checks every word it receives.

| Check | Result |
|---|---|
| bad magic rejected, no 'K', CPU stays in reset | pass ('E',1) |
| checksum failure rejected, CPU stays in reset | pass ('E',4) |
| valid image: 'K', all 58 words at SDRAM word `0x1FC00` (CPU `0x0008_0000`) | pass |
| CPU inactive while loading (`pc_out == 0`, no SDRAM request) | pass (continuous monitor) |
| CPU released only after verification, then fetches and executes from SDRAM | pass (`result = 0x5A5A_5A5A`, 6 UART bytes) |
| retry after a rejected transfer works without pressing reset | pass (phase 3 follows phase 2) |
| wrong base / zero length / length > 480 KiB rejected | pass ('E',2 and 'E',3 twice) |
| partial final word: length % 4 == 2 writes 2 byte lanes only | pass (`0xAABB_0013` from `0xAABB_0000`) |
| interrupted transfer times out without releasing the CPU | pass ('E',7) |
| display reads during loading | pass (5,113 bursts, every word correct) |

5,211,718 simulation cycles for the whole run (5 transfers, ~83 ms of serial
time). The loader's inter-byte timeout is shortened to 20,000 cycles in the
testbench; the design default is 200 ms.

**What this does not prove:** the real SDRAM controller, the board's USB-serial
bridge, the PLL/SDRAM timing, or that the design behaves as simulated once
configured — see section 8.6.

### 8.4 Simulation — `sim/run_uart_hello_sim.sh`

```bash
./27_CPU_GPU/software/uart_hello/build.sh      # rebuild the image (optional)
./27_CPU_GPU/sim/run_uart_hello_sim.sh
```

The `uart_hello` application (53 words, 212 bytes, linked at `0x0008_0000`) is
preloaded at SDRAM word `0x1FC00` — where the loader writes — and run on the
**real** `CPU.sv`, `cpu_mem_adapter` and `uart_tx`. The testbench sends a `'K'`
and releases the CPU while that byte is still on the line, reproducing the
board timing in which the loader's acknowledgement and the application's first
character compete for the transmitter.

| Check | Result |
|---|---|
| CPU boots from the BRAM stub and executes the image at `0x0008_0000` | pass |
| Arithmetic/logic self-checks in the app (`add/sub/xor/and/slli/or/srli`) | pass |
| `UART_STAT` poll prevents dropped characters while TX is busy | pass |
| Received line | `4B` then `43 50 55 20 4F 4B 0A` (`CPU OK\n`) |
| No extra bytes after the message | pass |

PASS at 46,995 simulation cycles. This exercises the CPU-visible UART registers
(`0x1000_0000` / `0x1000_0004`), not the loader's transmitter.

### 8.5 Synthesis, place-and-route and bitstream packing

```bash
bash 27_CPU_GPU/CPU_GPU_build.sh
```

Completed successfully on 2026-11-27 with OSS CAD Suite (Yosys 0.70, nextpnr
himbaechel, apicula `gowin_pack`). Artifacts:

| Artifact | Size / result |
|---|---|
| `build/synth.log` | synthesis completed; Yosys `check` reported 0 problems; 48 unique warning messages, none fatal |
| `build/cpu_gpu.json` | post-synthesis netlist |
| `build/fix_netlist.log` | empty (netlist accepted unchanged) |
| `build/cpu_gpu_pnr.json` | placed and routed design |
| `build/cpu_gpu.fs` | 7,261,470-byte bitstream |

Device utilisation from `build/pnr.log` (Tang Nano 20K, GW2AR-LV18QN88C8/I7):

| Resource | Used | Available | % |
|---|---|---|---|
| LUT4 | 10,287 | 20,736 | 49 % |
| DFF | 3,282 | 15,552 | 21 % |
| ALU | 2,542 | 15,552 | 16 % |
| BSRAM | 9 | 46 | 19 % |
| `MULT36X36` | 1 | 12 | 8 % |
| `rPLL` | 2 | 2 | 100 % |
| `CLKDIV` | 1 | 8 | 12 % |
| `BUFG` | 1 | 24 | 4 % |
| IOB | 42 | 384 | 10 % |

Timing, quoted exactly from `build/pnr.log`:

```
Info: Max frequency for clock 'clk_pix': 96.00 MHz (PASS at 12.00 MHz)
Info: Max frequency for clock 'clk_sys': 71.93 MHz (PASS at 12.00 MHz)
```

**This is not timing closure at the design's operating frequencies.** There is
no SDC file and the build passes no `--freq`, so the applied target was the
tool's 12 MHz default; the two `Max frequency` lines are nextpnr's own
estimates for the placed and routed netlist. `clk_ser` (126 MHz, the TMDS
serialisers) does not appear in the report at all. The 71.93 MHz estimate for
`clk_sys` is above 63 MHz and the 96 MHz estimate for `clk_pix` is above
25.2 MHz, but neither is a constrained, signed-off result. Treat 63 MHz system
operation and 126 MHz serialiser operation as unproven until a real constraint
file is added and the reports pass against it (section 9).

An earlier P&R iteration in the same log reported `clk_sys` 69.41 MHz and
`clk_pix` 114.97 MHz; those are intermediate placement estimates, not the final
result.

### 8.6 FPGA programming

```bash
openFPGALoader -b tangnano20k 27_CPU_GPU/build/cpu_gpu.fs
```

The bitstream was programmed onto the Tang Nano 20K successfully: the tool
configured the device from `build/cpu_gpu.fs` and exited without error.

That establishes only that a bitstream for this design fits the device and can
be loaded. **No physical functional behaviour has been verified for this
design.** In particular, none of the following has been observed on hardware:

* an image transferred with `tools/send_program.py` (USB-serial bridge, baud
  divisor at 63 MHz, `'K'`/`'E'` replies);
* real SDRAM reads or writes, including the loader's writes and the
  `rd_sample = 5` read path with four clients on the bus;
* the CPU leaving reset and executing an image loaded into SDRAM;
* HDMI output on a monitor, or the PLL-derived pixel/serialiser clocks;
* the loader LEDs (`led[3]` verified, `led[2]` fault).

---

## 9. Known limitations and what still needs to be done

1. **`SW` costs four SDRAM transactions.** `19_CPU/CPU.sv` hands stores to its
   internal `23_SDRAM/sdram_adapter.sv`, which splits `SW` into four byte
   writes, and the port carries one byte. The adapter therefore uses one
   `wmask`ed transaction per byte. Fixing it needs a wider CPU port, i.e. a
   change to `CPU.sv` — out of scope here (see `cpu_mem_adapter.sv` header).
   Stores are consequently ~4× more expensive than loads.
2. **No write-combining / write-back cache.** Only reads are buffered, because
   that is what instruction fetch needs. A 4-word store buffer would be the
   natural next step if store throughput matters (e.g. Doom's span drawing).
3. **Read-ahead is a single line, direct-mapped, RAM region only.** It is not a
   cache: stores that hit the line invalidate it, framebuffer/MMIO accesses
   bypass it, and there is no prefetch. Justification and trade-offs are in
   the header of `cpu_mem_adapter.sv`.
4. **The loader is one-shot, with no flow control.** There is no RTS/CTS, no
   handshake per byte and no resume: one image per power cycle, and a rejected
   transfer must be sent again from the start (which works without pressing
   reset, section 11.6). A byte lost on the wire is caught by the inter-byte
   timeout or the checksum, not by a per-byte ack. The baud rate is a parameter
   of `uart_rx`/`uart_tx` (115200 on both sides here), not auto-detected.
   The CPU's own UART output is unchanged: `19_CPU/CPU.sv` reports the
   transmitter's busy flag as a status register instead of stalling on it, so a
   program that writes faster than 115200 can lose bytes unless it polls STAT
   (`software/uart_hello/app.S` shows the polling loop).
   `loader_tx_pending` only prevents the *first* CPU byte from colliding with
   the loader's reply.
5. **No SDC/timing constraints**, so the build cannot demonstrate timing
   closure at 63 MHz, 25.2 MHz or 126 MHz. The P&R numbers in section 8.5 are
   estimates against a 12 MHz default target. Adding a constraint file (clock
   periods plus the SDRAM interface) is the next build-side task; until then,
   the 63 MHz CPU path and the 126 MHz serialiser are unproven, and no
   `--freq` value should be quoted as achieved.
6. **No physical functional validation.** The design is synthesized, placed,
   routed, packed and programmed (sections 8.5, 8.6), but nothing has been
   measured on the board: USB-serial program loading, real SDRAM operation
   (`rd_sample = 5` with four clients), the CPU executing a loaded image, the
   HDMI output, the PLL settings in `cpu_gpu_clocks.sv` in this build, and the
   loader status LEDs. Programming is not validation. Note also that the CPU
   ran at 27 MHz in the earlier CPU-only board build; this design runs it at
   63 MHz.
7. **Throughput is bounded by the link.** At 115200 8N1 the link carries
   ~11.5 KB/s and each word costs one SDRAM transaction, so loading the full
   480 KiB region takes about 43 s.
8. `vdp_video`'s `freeze` input is tied low and the frame CRC / mark / audio /
   SPI infrastructure is absent; if you want frame-level test patterns back,
   `vdp_core` is still elaborated and only needs `fb_en = 0`.

---

## 10. Resource usage

The integrated design has been synthesized, placed and routed, so its resource
use is **measured**, not estimated (from `build/pnr.log`, section 8.5):

| Resource | Used / available | % | Note |
|---|---|---|---|
| LUT4 | 10,287 / 20,736 | 49 % | CPU + 2D GPU + display + loader |
| DFF | 3,282 / 15,552 | 21 % | |
| ALU | 2,542 / 15,552 | 16 % | |
| BSRAM | 9 / 46 | 19 % | `RAM16SDP4` is unused (0/648), so the memories land in `BSRAM` |
| `MULT36X36` | 1 / 12 | 8 % | M-extension multiplier |
| `rPLL` | 2 / 2 | 100 % | device maximum; `cpu_gpu_clocks.sv` is the only PLL site |
| `CLKDIV` | 1 / 8 | 12 % | `clk_sys` divide from the 315 MHz VCO |
| `BUFG` | 1 / 24 | 4 % | |
| IOB | 42 / 384 | 10 % | clock, buttons, UART, LEDs, 8 TMDS + SDRAM I/O |

Device: **20,736 LUT4, 15,552 FF, 46 BSRAM (18 kb), 2 PLL, 88 user I/O**
(Tang Nano 20K, GW2AR-LV18QN88C8/I7).

Headroom and the tightest resources:

* **BSRAM** is comfortable at 19 %: the excluded `line_compositor` would have
  added ~40 BSRAM for tiles/sprites/Mode 7/8bpp/light map, which is exactly
  why `fb_line` is used instead.
* **LUT4** is at 49 %, with the remainder available if `FIFO_WORDS` or
  `SRC_W` ever need to change, or if a store buffer is added.
* **PLL** is fully used: exactly 2 of 2. Do not add a third; any new clock must
  come from `cpu_gpu_clocks.sv`.
* **Timing** is the open item, not area: see section 8.5 for what the P&R log
  reports and section 9 item 5 for why that is not closure. `fb_line`'s
  system-side burst read must still fit a line time (1,016 `clk_sys` cycles per
  line at 63 MHz) with the CPU sharing the bus — unverified on hardware.

Older figures for *different* top levels (kept for context only, not
comparable): `cpu_fpga_top` (CPU + 24_HDMI + 25_framebuffer + `sdram_service`)
reported 1,503 LUT4 / 1,005 LUT1 / 716 ALU / 32 `RAM16SDP4` / ~1,220 FF /
2 `rPLL` in the repository's root `synth.log`; the GPU-3D top was reported at
14,089 LUT4 (68 %) in earlier audit notes. Do not read either as a prediction
for this design.

---

## 11. Program loader: UART → SDRAM → CPU start

### 11.1 What happens, in order

1. **Reset** (`btn_s1`, or power-up). `cpu_gpu_clocks.sv` holds `rst_sys`; the
   CPU stays in reset because `cpu_reset = rst_sys | (HOLD_CPU_UNTIL_LOADED &&
   !app_ready)`. This is the CPU's *existing* synchronous reset input — no
   clock is gated and no CPU RTL is touched. The GPU and the display run
   normally, drawing their background colour.
2. **Host sends** a 16-byte header followed by the payload (`tools/send_program.py`).
   `uart_rx` presents one byte at a time; `program_loader` pops it.
3. **The loader validates** magic, base (`0x0008_0000`) and length (1 .. 480 KiB)
   *before* writing anything, accumulating the payload checksum as it goes.
4. **Each completed 32-bit word** becomes one `sdram_ctrl` transaction through
   `sdram_arb_rr` client `d` (word address `0x1FC00 + index`, `len = 1`, a
   byte-mask for a partial last word). The request is held until `ack`; the
   loader never advances on the assumption that a write happened.
5. **On a checksum match** the loader raises `app_ready` (sticky), sends `'K'`
   and stops consuming Rx bytes. The CPU leaves reset, fetches BRAM word 0
   (`jal zero, 0x00080000` from `software/boot_stub.hex`) and runs the image.
6. **On any rejection** it sends `'E'` + a code, lowers nothing, and returns to
   magic search. `app_ready` was never set, so the CPU is still in reset.

Clock domains: everything in this path is `clk_sys` (63 MHz) — CPU, UART,
loader, arbiter, SDRAM controller. No new crossing is introduced; the only
crossings in the system remain the GPU's display ones (section 4).

### 11.2 What changed for this feature

| File | Change |
|---|---|
| `program_loader.sv` | **new**: header/payload FSM, checksum, timeout, reply, `app_ready` |
| `sdram_arb_rr.sv` | **new client `d`** (loader) and a 3-way rotation b/c/d; display priority unchanged |
| `cpu_gpu_mmio.sv` | `SYS_STATUS` bits 5 (`app_ready`) and 6 (`loader_fault`), two new inputs |
| `cpu_gpu_top.sv` | loader instance, `cpu_reset`, shared-UART-TX mux, LEDs, `INIT_FILE` default, `HOLD_CPU_UNTIL_LOADED` |
| `uart_rx.sv` | header comment only (it now documents both consumers) |
| `software/boot_stub.hex` | **new**: the only BRAM word |
| `tools/send_program.py` | **new**: host sender |
| `sim/tb_program_loader.sv`, `sim/run_loader_sim.sh` | **new**: end-to-end test |
| `CPU_GPU_build.sh` | adds `program_loader.sv`, defaults `INIT_FILE` to the stub |

Nothing under `19_CPU/`, `20_UART/`, `23_SDRAM/`, `third_party/tang-tiny-gpu/`
or the root `build.sh` was modified, and **no second SDRAM controller or
interface exists**: the loader is one more client of the existing `sdram_ctrl`.

### 11.3 Wire format (115200 8N1, binary, little endian)

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | magic `'R' 'V' 'P' '1'` = `52 56 50 31` |
| 4 | 4 | base, must be `0x0008_0000` |
| 8 | 4 | payload length in bytes, 1 .. `0x0007_8000` (480 KiB) |
| 12 | 4 | checksum: sum of the payload's little-endian 32-bit words, last word zero padded, mod 2^32 |
| 16 | *n* | payload |

ASCII is parsed on the host only; the FPGA receives bytes.

Replies:

| Reply | Meaning |
|---|---|
| `4B` `'K'` | written and verified; CPU released |
| `45` `'E'`, `01` | bad magic |
| `45`, `02` | base is not `0x0008_0000` |
| `45`, `03` | length 0, or larger than the application region |
| `45`, `04` | checksum mismatch |
| `45`, `07` | no byte for 200 ms mid-transfer |

Codes 5 and 6 are unused. Bytes that follow a rejected header are discarded
silently until the next `'R'`, so one bad attempt produces one reply.

### 11.4 Arbitration, and why display reads are safe

`sdram_arb_rr` gives the display client absolute priority (its two-line deadline
is what matters), then rotates `b` (GPU draw), `c` (CPU) and `d` (loader) one
burst at a time. A loader write is a single word, so it interleaves with at most
one other burst, and the rotation means a CPU that keeps fetching cannot starve
a BLIT, nor can the loader starve either. `fb_line`'s reads are unaffected: the
loader writes only inside the CPU RAM region, and the testbench checks 5,113
concurrent display bursts word for word (section 8.3).

### 11.5 Commands

Build the bitstream (does not program the FPGA; `INIT_FILE` defaults to the
stub):

```bash
bash 27_CPU_GPU/CPU_GPU_build.sh
```

Program the FPGA with the resulting bitstream:

```bash
openFPGALoader -b tangnano20k 27_CPU_GPU/build/cpu_gpu.fs
```

Simulate (all three suites must stay green):

```bash
./27_CPU_GPU/sim/run_sim.sh            # CPU + GPU integration, 2206 cycles
./27_CPU_GPU/sim/run_loader_sim.sh     # UART loader, 5.2 M cycles
./27_CPU_GPU/sim/run_uart_hello_sim.sh # loader image on the real CPU
```

Turn an ELF into the image format and send it:

```bash
riscv64-elf-objcopy -O binary app.elf app.bin
python3 - <<'PY'
data = open("app.bin", "rb").read()
data += b"\0" * ((-len(data)) % 4)
open("app.hex", "w").write("".join(
    f"{int.from_bytes(data[i:i+4], 'little'):08x}\n"
    for i in range(0, len(data), 4)))
PY
python3 27_CPU_GPU/tools/send_program.py app.hex --dry-run       # framing only
python3 27_CPU_GPU/tools/send_program.py app.hex -p /dev/cu.usbserial-XXXX
```

`--dry-run` prints the header and checksum without opening a port; drop it to
transfer. The tool exits 0 on `'K'`, 1 on `'E'`, 2 on a host-side error, and
needs `pyserial` for a real transfer (`python3 -m pip install pyserial`).
`software/uart_hello/build.sh` is a working example of the ELF → hex step for
an assembly-only app.

### 11.6 Limits and what needs board validation

* The image must be linked at `0x0008_0000` with its entry point there; the app
  itself contains no boot code. `sim/prog/link.ld` and
  `software/uart_hello/link.ld` are examples.
* One image per power cycle: after `'K'` the loader is finished, so a stray
  header can never overwrite a running program. To load something else, press
  S1 (or power-cycle).
* A rejected transfer can be retried immediately without a reset; a *partial*
  payload may remain in RAM until the next successful transfer overwrites it,
  which is harmless because the CPU is still held in reset.
* Boot progress is on the LEDs: `led[3]` lights when the image is verified,
  `led[2]` lights after a rejection (and the CPU stays reset). The same two
  bits are `SYS_STATUS` bits 5 and 6, so a loaded program can see that it came
  from the loader.
* `HOLD_CPU_UNTIL_LOADED = 0` restores the old behaviour (start the CPU from
  `INIT_FILE` immediately); the loader still runs but nothing waits for it.
* **Needs board validation:** the 115200 divisor at 63 MHz (546 clocks/bit),
  the BL702 USB-serial bridge on pins 69/70, whether the OS asserts DTR on
  open, writing to real SDRAM before `sdram_init_done` has pulsed (the loader
  holds `req` until the controller is ready), the `rd_sample = 5` read path
  with a fourth client on the bus, and the achievable transfer rate. At
  115200 8N1 the link itself is ~11.5 KB/s, and each word costs one SDRAM
  transaction, so loading 480 KiB takes about 43 s. A successful build and a
  successful `openFPGALoader` run say nothing about any of this.

---

## 12. Attribution

The GPU portions are from **Nano Tang Tiny GPU**, © 2026 Youichi Fujimoto,
licensed **Apache-2.0 WITH SHL-2.1** (see
`third_party/tang-tiny-gpu/LICENSE.txt`). They are vendored unmodified and used
through instantiation; only the nine RTL files and `scripts/fix_netlist.py`
listed in section 6.2 are included. The integration files under `27_CPU_GPU/`
were written for this repository under the same terms as the rest of the CPU
project.
