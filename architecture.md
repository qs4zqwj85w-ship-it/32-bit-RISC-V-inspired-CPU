# Architecture

This document describes how the current RTL is organized and records the reasoning behind the main design choices. It separates implementation details that can be checked against the code from the practical motivations and trade-offs that shaped the project.

## Overview

The CPU is a **32-bit, multi-cycle RISC-V-style processor** written in SystemVerilog. A finite-state machine controls a shared datapath, reusing functional units across instruction cycles instead of trying to complete every instruction in one cycle.

The top-level CPU module is in `19_CPU/CPU.sv`. The FPGA wrapper for the earlier CPU-only system is `19_CPU/cpu_fpga_top.sv`, targeting the Sipeed Tang Nano 20K and its Gowin GW2A-18C FPGA. The current integrated CPU–GPU system has its own top level, `27_CPU_GPU/cpu_gpu_top.sv`; see [Integrated GPU architecture](#integrated-gpu-architecture).

## Datapath

The design separates major datapath functions into modules:

| Component | Role |
|---|---|
| Program counter (`05_PC/`) | Holds the address of the current instruction and accepts the selected next PC |
| Instruction register (`07_instruction_register/`) | Holds the instruction fetched from memory |
| Decoder (`04_decoder/`) | Extracts instruction fields and produces operation/control classifications |
| Immediate generator (`03_imm_gen/`) | Constructs immediates for the supported RISC-V instruction formats |
| Register file (`01_Register_File/`) | Stores the 32 general-purpose integer registers; register zero is kept at zero |
| Operand registers (`11_op_AB_reg/`) | Hold register-file operands between datapath stages |
| ALU (`02_alu/`) | Performs arithmetic, logic, shifts, and comparisons needed by the decoded operations |
| ALU output register (`09_ALU_out_reg/`) | Holds an ALU result for a later control state |
| MAR (`10_MAR/`) | Holds a memory address; during fetch it captures the instruction PC, and for loads/stores it can capture the effective address |
| MDR (`08_MDR/`) | Holds data returned by the shared memory path |
| Branch control (`13_branch_control/`) | Determines whether a conditional branch is taken |
| Multiplexers (`12_muxes_32/` and `14`–`17`) | Select ALU inputs, memory addresses, next PC, and register writeback data |
| Control FSM (`18_control_fsm/`) | Sequences the datapath and generates control enables/selects |
| Machine CSRs (`21_CSR/`) | Stores the supported machine-mode CSR state used by CSR instructions and traps |
| M-extension units (`22_M_Extension/`) | Implements multiplication and iterative division/remainder |

## Multi-cycle control

The control FSM has these states:

- `FETCH`: requests an instruction word from on-chip memory using the PC.
- `FETCH_WAIT`: captures the fetched instruction and its address, and advances the PC by four bytes.
- `DECODE`: captures the source-register operands and prepares a branch target when needed.
- `EXECUTE`: performs the selected ALU/control-flow operation, executes supported CSR/system operations, or starts an M-extension operation.
- `MEMORY` and `MEMORY_WAIT`: handle load/store transactions and the synchronous memory-read timing.
- `WRITEBACK`: writes the selected result to the destination register when the instruction requires it.
- `DIV_WAIT`: waits for the iterative divider's completion signal.
- `SDRAM_WAIT`: waits for an external SDRAM request to complete.
- `TRAP`: routes a supported exception into the machine-mode trap path.

Not every instruction uses every state. For example, an arithmetic instruction needs execution and writeback, while a load also needs a memory access. A division/remainder operation uses the divider's start/ready/done handshake and takes multiple calculation cycles.

The exact control signals and transitions are defined in `18_control_fsm/control_fsm.sv`; the table above is a reader's guide, not a replacement for the RTL.

## Shared on-chip memory

The on-chip memory module, `06_memory/memory_subword.sv`, implements **4 KiB** of synchronous BRAM as 1024 words of 32 bits. Instructions and data share this memory image. It supports byte, halfword, and word stores, plus signed and unsigned byte/halfword loads and word loads. The firmware image is initialized through `program.hex` at build time.

The CPU also has an external SDRAM path through `23_SDRAM/sdram_adapter.sv`. The CPU decodes addresses `0x00001000–0x00800FFF` as SDRAM, giving an 8 MiB window immediately above the 4 KiB BRAM region. The adapter subtracts the SDRAM base before passing the offset to whatever low-level controller the top level provides. BRAM remains the low-address memory; SDRAM extends addressable memory for larger programs and data.

The controller accepts byte writes, so the adapter splits halfword and word stores into two and four byte operations. Reads return a 32-bit controller word; the adapter shifts and sign- or zero-extends byte/halfword results to match CPU load behavior. Naturally aligned halfword and word stores are supported; misaligned SH/SW stores are suppressed, matching the BRAM module. The adapter buffers one CPU request and provides req_ready/done handshaking. In the earlier CPU-only build it also schedules refresh requests at approximately 15 μs intervals for the 27 MHz system clock.

In the integrated system this CPU-side adapter is unchanged, but the rest of the path is different. `27_CPU_GPU/cpu_mem_adapter.sv` receives the CPU's requests, splits off the GPU register window, buffers the application region with a four-word read-ahead line, and forwards SDRAM traffic to `27_CPU_GPU/sdram_arb_rr.sv`. The controller there is the GPU's `sdram_ctrl` running at 27 MHz, not `23_SDRAM/sdram.v`, and it serves the display, GPU, CPU, and program loader. The 8 MiB address window above still applies, but its contents are now assigned to framebuffers, the CPU application region, and the register window rather than being plain CPU memory. [GPU_extension.md](GPU_extension.md) section 2 has the exact map.

The low-level `sdram.v` controller is based on the public Tang Nano 20K SDRAM controller by [nand2mario](https://github.com/nand2mario/sdram-tang-nano-20k), also used by NESTang. The controller source is retained rather than rewritten; the project-specific work is the CPU-facing adapter, address decode, byte-lane handling, and integration. The open-source-toolchain port used as a reference is [Seyviour's fork](https://github.com/Seyviour/sdram-tang-nano-20k-os-example), which identifies itself as a fork of the original design. See [SDRAM adapter notes](23_SDRAM/SDRAM_ADAPTER_NOTES.md) for details.

## Memory-mapped UART

The CPU has a small memory-mapped I/O path for transmit-only UART output:

| Address | Behavior |
|---|---|
| `0x10000000` | Write a byte to the UART transmit data register |
| `0x10000004` | Read UART status; bit 0 indicates that the transmitter is busy |

The FPGA wrapper instantiates the UART transmitter and exposes its TX signal. The firmware waits for the busy bit to clear before writing the next character. The current serial setup is 115200 baud.

## Machine-mode CSR and trap path

The CSR bank is implemented in `21_CSR/machine_csrs.sv`. The supported subset includes `mstatus`, `mtvec`, `mepc`, `mcause`, `mtval`, `mscratch`, `misa`, and read-only `mhartid`.

The CPU recognizes supported system/trap cases such as ECALL, EBREAK, and illegal instructions. On trap entry, the CSR bank records the trap PC and cause, updates the trap-value state where applicable, and updates the implemented MIE/MPIE fields. The PC path redirects execution to `mtvec`; MRET returns execution to `mepc` and restores the implemented interrupt-enable state.

This is a limited machine-mode implementation for this project, not a complete implementation of the RISC-V privileged architecture. Unsupported modes and privileged features are outside the current scope.

## M extension

The M extension is split into two modules:

- `m_extension.sv` implements the four multiplication operations. The operation selects the required signed/unsigned interpretation and whether the low or high product word is returned.
- `m_division.sv` implements DIV, DIVU, REM, and REMU using an iterative calculation controlled by an FSM. It accepts a start request, indicates when it is ready/busy, and pulses done when the result is available.

The multiplier is combinational in the current RTL, while division/remainder takes multiple cycles. The divider is integrated into the CPU, but signed/unsigned edge cases and broader CPU-level behavior remain under verification.

## Display output (HDMI connector, DVI-compatible TMDS)

The integrated system no longer uses a test-pattern generator. The GPU owns the display path: it draws into a framebuffer in SDRAM, and a scan-out engine reads that framebuffer and feeds the video pipeline.

### Framebuffer and scan-out

- The framebuffers live in SDRAM, 240 KiB each, holding 320×240 RGB565 content with two pixels per 32-bit word (low half = even `x`). The GPU keeps separate display and drawing bases so the application can draw into one buffer and then swap.
- `fb_line` performs bitmap scan-out. It requests a line from SDRAM through the arbiter, composes it in the system clock domain, and presents it to the pixel domain through a dual-clock line buffer and toggle synchroniser. That buffer is what decouples SDRAM latency from pixel-rate output.
- `vdp_video` generates 640×480 at approximately 60 Hz and selects framebuffer pixels instead of the upstream test pattern. The GPU's original pattern generator (`vdp_core`) is still elaborated but optimised away when `fb_en = 1`.
- Three TMDS encoders and the Gowin `OSER10` serialisers in `dvi_tx` drive the four differential pairs. The connector is HDMI-shaped, but the design sends DVI-compatible TMDS video only: there is no audio or InfoFrame implementation.
- The top-level HDMI pins use the Tang Nano 20K DVI/TMDS pairs: clock 33/34, data0 35/36, data1 37/38, and data2 39/40, matching the [Sipeed Tang Nano 20K schematic, revision 3921](https://dl.sipeed.com/fileList/TANG/Nano_20K/2_Schematic/Tang_Nano_20K_3921_Schematics.pdf).

### Clocks

`cpu_gpu_clocks.sv` uses the 27 MHz board oscillator directly for the CPU/GPU/SDRAM system domain and one `rPLL` for the video clocks:

| Clock | Frequency | Loads |
|---|---|---|
| `clk_sys` | 27.0 MHz | Direct from board oscillator; CPU, GPU command and register logic, arbiter, SDRAM controller, UART, line-buffer system side |
| `clk_pix` | 25.2 MHz | Video timing, TMDS encoding, line-buffer read side |
| `clk_ser` | 126.0 MHz | TMDS serialisers only |

The CPU now runs at the board's 27 MHz. Hardware diagnostics showed the integrated controller returned all ones at 63 MHz but passed at 27 MHz with both single-word and four-word reads. The SDRAM clock is generated by the top-level ODDR from the same 27 MHz oscillator. Clock-domain crossings remain in the GPU's `fb_line` request/line-buffer path and in `dvi_tx` between pixel and serialiser domains.

### Verification status

The 27 MHz design has been synthesized, placed, routed, and packed. Its integrated SDRAM diagnostic passed on hardware at both one- and four-word read-ahead settings. The production bitstream has not yet been reprogrammed after the clock change. **Physical HDMI output and UART application loading/boot remain unverified.** The build has no timing constraints and does not establish closure at 27 MHz, 25.2 MHz, or 126 MHz; see [GPU_extension.md](GPU_extension.md) section 8.5.

### Earlier standalone video bring-up

Before the GPU integration, `24_HDMI/` provided a standalone test-pattern pipeline for the CPU-only top level: 720×480 active pixels, a 27 MHz pixel clock (59.94 Hz), three vertical RGB bars, and a 135 MHz serialiser clock from a dedicated HDMI PLL. That design was how I first proved that all three TMDS channels could be driven, and the rationale is recorded below. It is retained in `24_HDMI/` for reference and is still used by `19_CPU/cpu_fpga_top.sv` and the root `build.sh`, but it is **not** instantiated by `27_CPU_GPU/cpu_gpu_top.sv`.

## Integrated GPU architecture

The project has evolved from a CPU with a standalone video test-pattern generator into a system with an integrated **2D graphics processor**. The CPU remains the main processor and acts as the host for the GPU. Instead of having the CPU calculate and write every individual pixel, firmware can submit graphics commands to the GPU, which handles the corresponding drawing operations in hardware.

The integrated GPU is based on the Tiny GPU RTL in `third_party/tang-tiny-gpu/rtl/vdp/gpu.sv`, instantiated with `GPU3D=0`. This selects the reduced 2D configuration. The GPU is command-driven: it receives 32-bit command words through a FIFO, interprets each command, and carries out the requested graphics operation.

The implemented command operations include:

- **Drawing:** clear, fill rectangle, draw point, draw line, and set a clipping region.
- **Image operations:** upload image data, BLIT, and stretch BLIT. The source supports transparency, horizontal and vertical flipping, and several supported pixel formats.
- **Framebuffer control:** swap the drawing and display framebuffer bases.
- **Synchronization:** wait for a display line or vertical blank.
- **Configuration:** write GPU registers that control graphics and display settings.

The GPU source also contains a 3D command path, but it is disabled in this configuration. The current top-level integration focuses on the bitmap framebuffer path. Other components present in the original GPU design, such as tile and sprite layers, the 3D pipeline, and audio output, are not included in this reduced system.

### CPU–GPU interface

I wanted the CPU to be able to control the GPU through a clear hardware/software interface rather than directly managing its internal drawing logic. I therefore added a memory-mapped interface in `27_CPU_GPU/cpu_gpu_mmio.sv`.

The CPU can submit a 32-bit command word through `GPU_CMD`. The interface places the word into a command FIFO, and the GPU processes commands independently through its command-execution FSM. The CPU can also read GPU status, select GPU registers, access register data, and flush the command FIFO.

One detail I wanted to handle carefully was what happens when the FIFO is full. The command interface uses the GPU's `ext_valid`, `ext_word`, and `ext_ready` handshake. The bridge holds a command until the GPU accepts it, rather than assuming that every submitted word can be accepted immediately. This allows the CPU to stall while waiting for FIFO space instead of silently losing a command.

The CPU and GPU therefore have different responsibilities: the CPU runs the application and decides what graphics work should happen, while the GPU executes the graphics commands. This is a relatively simple host-and-accelerator model, and it gives me a starting point for experimenting with hardware-accelerated graphics without having to design a complete graphics programming model from scratch.

### Framebuffer and display pipeline

The GPU owns the display pipeline in the integrated configuration. It draws into a framebuffer in external SDRAM, while the display path reads framebuffer data and sends it to the video output.

The current reduced integration uses the bitmap framebuffer path rather than the original full display compositor; the line buffer, timing, and clocks are described in [Display output](#display-output-hdmi-connector-dvi-compatible-tmds) above.

The GPU supports separate drawing and display framebuffer bases. This allows the application to draw into one buffer while the other is being displayed, then request a framebuffer swap. The GPU waits for the display-side base update to be acknowledged before continuing the swap operation. This is useful for avoiding display changes in the middle of a frame.

### Shared SDRAM and arbitration

The CPU, GPU, display system, and UART program loader all use the same external SDRAM controller. I chose to keep one shared controller rather than introduce separate memory controllers for each subsystem. This means the different clients need to share access to the same memory interface.

The arbiter in `27_CPU_GPU/sdram_arb_rr.sv` has four clients:

- Display scan-out
- GPU drawing engine
- CPU instruction and data accesses
- UART program loader

Display scan-out receives the highest priority because it has a hard timing requirement. If the display cannot obtain framebuffer data in time, the video output can underflow. The other three clients use round-robin arbitration. This gives the CPU, GPU, and loader opportunities to access SDRAM without allowing one continuously requesting client to dominate the others indefinitely at the transaction-grant level.

I considered this an important integration problem because the GPU can generate many memory requests while drawing or copying images, but the CPU still needs to fetch and execute instructions. At the same time, the display cannot simply wait for either of them to finish. The arbitration policy reflects these different requirements: protect display output first, then share the remaining memory access opportunities.

The CPU also has a small read-ahead buffer for accesses in its designated application-memory region. This helps sequential instruction fetches without changing the shared-controller architecture. The GPU and display use their own memory-access paths through the arbiter.

### Why add a GPU?

I wanted to move beyond having the CPU generate graphics entirely in software. Drawing pixels one at a time is useful for learning how a framebuffer works, but it also makes the CPU responsible for a large amount of repetitive graphics work. A hardware graphics engine gives the system a way to perform operations such as filling rectangles, drawing lines, and copying images without requiring the CPU to calculate every pixel itself.

I also wanted the project to become capable of running more interesting visual applications. My longer-term target is to experiment with 2.5D games such as Doom and Wolfenstein. I chose to start with a reduced 2D GPU integration rather than immediately attempting a much more complicated 3D graphics pipeline. It gives me a smaller system to understand, integrate, and test first.

The current GPU is a command-driven 2D graphics engine, not a general-purpose shader processor. Its command interface and drawing operations provide a foundation for future graphics applications, but they do not by themselves establish compatibility with those games. The integrated CPU–GPU system still needs further software and hardware validation.

### Why share SDRAM between the CPU and GPU?

Both processors need access to external memory, so using one SDRAM controller keeps the overall system simpler and avoids introducing a separate memory subsystem for the GPU. The trade-off is contention: CPU accesses, GPU drawing operations, program loading, and display scan-out all compete for the same resource.

This makes memory arbitration part of the system architecture rather than just an implementation detail. In particular, display scan-out has timing requirements that ordinary CPU and GPU requests do not. Giving display requests priority protects the video path, while round-robin arbitration among the other clients provides a straightforward fairness policy.

This is a practical starting point for the current design. It also gives me a way to observe how CPU and GPU workloads interact when they share memory, which will matter as the graphics workload becomes more demanding.

### Current integration and verification status

The integrated top-level is `27_CPU_GPU/cpu_gpu_top.sv`. It instantiates the CPU, reduced 2D GPU, shared SDRAM controller and arbiter, framebuffer line buffer, video output pipeline, and UART program loader.

The current system has passed the FPGA synthesis, place-and-route, bitstream packaging, and programming flow, and the bitstream was loaded onto the Tang Nano 20K. Three simulations pass: the CPU and GPU path, the UART loader end to end, and a small application executing on the real CPU from SDRAM. There is no SDC file and the build passes no frequency target, so nextpnr's reported maximum frequencies are unconstrained estimates against a 12 MHz default; they are not timing closure at 63 MHz, 25.2 MHz, or 126 MHz.

However, programming the FPGA does not establish that the complete system works correctly on the physical board. The UART loading process, SDRAM operation under real hardware conditions, CPU execution of a loaded application, and physical video output still require hardware testing. I also have not yet revalidated the earlier CPU-based Flappy Bird application after integrating the GPU.

The current implementation should therefore be understood as an integrated CPU–GPU hardware design with successful build and programming results, rather than a fully validated gaming system.

## FPGA and firmware flow

The integrated system is built and programmed from the repository root:

```bash
bash 27_CPU_GPU/CPU_GPU_build.sh
openFPGALoader -b tangnano20k 27_CPU_GPU/build/cpu_gpu.fs
```

`CPU_GPU_build.sh` synthesizes `cpu_gpu_top` with Yosys and the Slang frontend, applies the vendored netlist fix, runs `nextpnr-himbaechel` with `27_CPU_GPU/constraints/cpu_gpu_top.cst`, and packs `27_CPU_GPU/build/cpu_gpu.fs` with `gowin_pack`. It does not program the board and does not embed an application: the 4 KiB BRAM is initialised with a single jump instruction (`software/boot_stub.hex`), so one bitstream can run different programs.

Applications are linked at `0x0008_0000` and transferred at run time over the board's USB serial port:

```bash
python3 27_CPU_GPU/tools/send_program.py app.hex -p /dev/cu.usbserial-XXXX
```

The hardware loader writes the image into SDRAM, verifies its checksum, replies `K`, and only then releases the CPU from reset. `27_CPU_GPU/software/uart_hello/` is a minimal working image, and [GPU_extension.md](GPU_extension.md) section 11 documents the wire format and reply codes. The C compiler and assembler are prebuilt public tools; this project does not implement either.

The earlier CPU-only flow is unchanged and still in the repository: `run.sh` compiles a C source (default `software/flappy_bird.c`, overridable with `SRC=`), writes a 4 KiB `program.hex`, calls `build.sh` to synthesize `cpu_fpga_top`, program the board, and then opens a serial terminal. That flow targets the earlier 720×480 test-pattern system, not the integrated design.

## Design rationale

### Why multi-cycle?

I wanted this CPU to be a little different from my earlier 8-bit CPU, and I wanted to understand CPU architectures beyond the simpler design I had already built. While researching, I looked into why processors break instruction execution across multiple cycles. A senior I spoke to at university also mentioned multi-cycle CPUs and briefly explained the idea, which made me curious enough to explore it myself.

My initial interest was that a multi-cycle design lets an instruction's work be split into steps, with the control FSM deciding what happens in each cycle. One important distinction I learned to make is that a basic multi-cycle datapath is **not automatically faster** than a single-cycle CPU. Reusing hardware can make the design more economical, while pipelining is a separate technique that improves instruction throughput by overlapping work on different instructions. For this project, the main goal was to learn how the pieces of a CPU work together over multiple cycles, not to claim that this simple controller matches the performance techniques of a modern high-performance processor.

### Why so many modules and intermediate registers?

While researching other people's CPU projects on GitHub, I noticed designs that separated the datapath into modules and used intermediate registers between steps. I adopted that style because it gave me convenient places to hold values between FSM states. Those registers act as buffers: a value I need later can stay stable while another part of the datapath is being reused for the next operation.

This also made the design easier for me to plan. Instead of having to reason about every value changing throughout the whole CPU at once, I could focus on what each stage needed to capture, what it needed to produce, and which register should hold the result for the next state. The modules were not all the result of a formal top-down architecture plan; research, implementation, and debugging all influenced how I organized the design.

### Why share instruction and data memory?

I chose one shared 4 KiB RAM for both instructions and data because this is a multi-cycle design. Instruction fetch and load/store accesses happen in different control states, so the CPU does not need to fetch an instruction and access data through that RAM at the same time. A memory-address mux selects the PC for instruction fetch or the saved data address for a load/store. Using one RAM keeps the design simpler than maintaining separate instruction and data memories, but it also means both code and data share the same limited 4 KiB capacity and the memory can perform only one access at a time.

Sharing memory does **not** mean an instruction disappears when the ALU calculates a result. The fetched instruction is held in the instruction register, and intermediate values are held in datapath registers. An ALU calculation does not itself write to RAM: RAM contents change when a store operation asserts the memory write control. There is one caveat, though—this simple CPU does not inherently protect code from stores. If a store instruction uses an address that points into the instruction region, it can overwrite that memory word. Correct software and memory layout need to avoid unintended overlap between code and data.

### Why add UART output?

I wanted the CPU to do something more recognizable than turning an LED on or off when a test passed or failed. Adding UART output gave the software a way to communicate with me and made the FPGA feel more like a computer I could interact with. I used memory-mapped I/O so firmware can write a character to a defined address and read a status address to check whether the transmitter is busy. That gives the C program a small hardware/software interface without needing a separate debugging connection inside the CPU.

### Why implement multiplication and division differently?

I treated multiplication as the more straightforward operation. In the current RTL, the multiplier is described as a combinational multiplication operation, using Verilog's `*` operator, and selects the low or high half of the product according to the M-extension instruction. It can therefore use the ordinary execution/writeback path without a dedicated multi-cycle wait state.

Division and remainder were much harder to implement. Instead of trying to express the entire operation as one large combinational calculation, I used an iterative shift/subtract approach that works over multiple cycles. The divider has its own control states and handshake signals, and I added `DIV_WAIT` to the CPU FSM so it can start the operation and wait until the divider reports that the result is ready. This is a functional design choice for the current implementation, not a claim that the combinational multiplier has no timing or area cost.

### Why add external SDRAM?

The low-level SDRAM controller was already available for the Tang Nano 20K with a working example. Rather than rewrite a timing-sensitive controller, I reused that established design and concentrated on the CPU-side interface: request buffering, address translation, byte/halfword/word access formatting, refresh scheduling, and CPU integration. This kept the scope focused on adding external memory to the CPU. The upstream source and open-source-toolchain fork are linked in the memory section above.

### Why start with 480p video and RGB bars?

I chose 480-line video as the first target because I thought **“I thought flappy bird with 480 be kinda sick.”** The three vertical RGB bars were intentionally simple: the first goal was to prove that all three TMDS color channels were being driven before attempting CPU-generated graphics or a framebuffer. The bars were a bring-up pattern, not a graphics architecture, and the integrated system has since replaced that path with GPU framebuffer scan-out in 640×480 timing.

### Toolchain and external resources

The FPGA toolchain itself was not meant to be a novel part of this project. I used established tools and followed guidance from publicly available online documentation and project resources for the synthesis, place-and-route, bitstream packaging, and programming workflow. I also use an existing public RISC-V compiler and assembler to build the firmware; I did not write or build either of those tools.

The main learning effort here is in the CPU RTL, the integration between its modules, the firmware interface, and the process of testing and debugging the hardware. Some decisions came from examples I studied, some became clearer while I implemented the design, and others were adjustments made after encountering a problem. I do not want to invent a more elaborate original rationale than I actually had.
