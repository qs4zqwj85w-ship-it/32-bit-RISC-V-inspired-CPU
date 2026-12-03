# 32-bit Multi-Cycle RISC-V-Inspired CPU with Integrated 2D GPU

A custom 32-bit RISC-V-inspired processor written in **SystemVerilog** for the **Sipeed Tang Nano 20K FPGA**. What began as a multi-cycle CPU built from individual datapath and control modules is now an integrated CPU–GPU system with external SDRAM, UART application loading, and HDMI/DVI-compatible video output.

The GPU is an integrated 2D graphics accelerator that the CPU drives through a memory-mapped register window and a command FIFO. The project explores processor architecture, digital hardware design, memory systems, FPGA implementation, and hardware-accelerated graphics.

**Detailed documentation:** [Architecture and design rationale](architecture.md) · [ISA and command interface](ISA.md) · [Integrated system reference](GPU_extension.md)

## Project status

**The integrated design builds and programs.** Synthesis, place-and-route, bitstream packaging, and configuration of the Tang Nano 20K have completed successfully, and the integration, loader, and application simulations pass.

The integrated SDRAM diagnostic has now passed on the board at a 27 MHz system clock, including both single-word and four-word read modes. The previous 63 MHz configuration returned all ones. The production 27 MHz bitstream builds, but has not yet been programmed after that change; UART application loading/boot and HDMI/DVI output remain unverified. The build has no timing constraints and does not establish closure at 27 MHz, 25.2 MHz, or 126 MHz. Instruction verification is also ongoing, and this is not a claim of complete RISC-V compliance.

## Highlights

### CPU

- 32-bit multi-cycle processor controlled by a finite-state machine, with a modular datapath.
- RV32I integer instructions: arithmetic, logic, shifts, loads and stores, branches, jumps, and upper immediates.
- Zicsr CSR access for a selected machine-mode subset, trap entry for ECALL, EBREAK, and illegal instructions, and MRET.
- M extension: combinational multiplication and an iterative division/remainder unit, still under verification.

### Memory

- 4 KiB synchronous BRAM holding the reset vector and boot stub.
- External 64-Mbit (8 MiB) SDRAM shared by every client.
- CPU-side read-ahead line for sequential instruction fetch.
- Shared SDRAM controller and arbiter serving display, GPU, CPU, and loader.

### GPU

- Reduced 2D Tiny GPU configuration (`GPU3D = 0`), instantiated unmodified.
- Command-driven clear, fill rectangle, point, line, clipping, blit, stretch blit, and framebuffer swap.
- Byte-register window for display and drawing configuration.
- Double-buffered SDRAM framebuffers, 240 KiB each, RGB565 with two pixels per word.
- The 3D path and the tile, sprite, Mode 7, and audio modules are excluded.

### Display

- GPU-owned bitmap scan-out through a line buffer, independent of CPU drawing.
- 640×480 at 60 Hz timing carrying 320×240 pixel content.
- 25.2 MHz pixel clock and 126 MHz TMDS serialiser clock from the 27 MHz oscillator.
- DVI-compatible TMDS over the board's HDMI-shaped connector: no audio or InfoFrames.

### Application loading

- Application images transferred over USB serial at 115200 baud.
- A hardware loader writes the image into SDRAM and verifies magic, base, length, and checksum.
- The CPU stays in reset until verification, then boots from a BRAM jump stub.
- One bitstream can run different programs; hardware and application builds are separate.

## System architecture

```mermaid
flowchart TB
    HOST[Host Computer]
    LOADER[UART Program Loader]
    CPU[32-bit Multi-Cycle CPU]
    BRAM[4 KiB Boot BRAM]
    MMIO[CPU-GPU Register Window]
    GPU[Reduced 2D Tiny GPU]
    ARB[SDRAM Arbiter]
    SDRAM[External SDRAM]
    FB[Framebuffer / Line Buffer]
    VIDEO[Video Pipeline]
    HDMI[HDMI / DVI Output]

    HOST -->|Application image| LOADER
    LOADER --> ARB
    BRAM --> CPU
    CPU <--> MMIO
    MMIO <--> GPU
    CPU <--> ARB
    GPU <--> ARB
    ARB <--> SDRAM
    SDRAM <--> FB
    GPU --> FB
    FB --> VIDEO
    VIDEO --> HDMI
```

The CPU executes from BRAM or SDRAM and submits commands through the register window. The arbiter gives display scan-out absolute priority and round-robins the GPU, CPU, and loader, so long drawing operations cannot stall video or starve instruction fetch.

## Implementation status

| Component | Status |
|---|---|
| Multi-cycle CPU and RV32I-style datapath | Implemented; verification ongoing |
| Machine-mode CSR and trap support | Implemented for a selected subset |
| M-extension multiplication | Implemented |
| M-extension division/remainder | Integrated; verification ongoing |
| External SDRAM subsystem | Integrated; hardware behaviour unverified |
| CPU–GPU interface | Integrated; command path simulated |
| Reduced 2D GPU | Integrated; application-level validation pending |
| UART application loader | Simulated end to end; physical validation pending |
| HDMI/DVI video pipeline | Built and programmed; physical output untested |

The earlier CPU-only system ran Flappy Bird on its 720×480 video path; the integrated system has not been revalidated against that workload. Longer-term goals include 2.5D games such as Wolfenstein and DOOM, which are targets rather than compatibility claims.

## Target hardware and tools

| Item | Configuration |
|---|---|
| FPGA board | Sipeed Tang Nano 20K |
| FPGA device | Gowin GW2A-18C / GW2AR-LV18QN88C8/I7 |
| Input clock | 27 MHz |
| System clock | 27 MHz |
| Pixel clock | 25.2 MHz |
| Serialiser clock | 126 MHz |
| UART | 115200 baud, 8N1 |

The build uses [OSS CAD Suite](https://github.com/YosysHQ/oss-cad-suite) (Yosys with Slang, `nextpnr-himbaechel`, `gowin_pack`), [openFPGALoader](https://github.com/trabucayre/openFPGALoader), and the RISC-V GNU toolchain.

**Toolchain attribution:** the compiler and assembler are existing tools from the [RISC-V GNU toolchain ecosystem](https://github.com/riscv-collab/riscv-gnu-toolchain). This repository contains the processor hardware, integration logic, and build scripts, not a compiler or assembler.

## Build, program, and load

```bash
# 1. Build the integrated hardware (does not program the board)
bash 27_CPU_GPU/CPU_GPU_build.sh

# 2. Program the FPGA
openFPGALoader -b tangnano20k 27_CPU_GPU/build/cpu_gpu.fs

# 3. Transfer an application over USB serial
python3 27_CPU_GPU/tools/send_program.py app.hex -p /dev/cu.usbserial-XXXX
```

Applications link at `0x0008_0000`; BRAM holds only a jump stub into SDRAM. `27_CPU_GPU/software/uart_hello/` is a minimal working image. [GPU_extension.md](GPU_extension.md) section 11 documents the wire format and reply codes.

## Repository layout

| Path | Purpose |
|---|---|
| `01_Register_File/`–`18_control_fsm/` | CPU datapath and control components |
| `19_CPU/` | CPU integration, earlier CPU-only top, and testbenches |
| `20_UART/`–`22_M_Extension/` | UART transmitter, machine CSRs, M extension |
| `23_SDRAM/`–`25_framebuffer/` | Earlier standalone SDRAM, video, and framebuffer work |
| `26_physical_pins/` | Button input and debouncing |
| `27_CPU_GPU/` | Integrated CPU–GPU system: top, clocks, adapters, arbiter, loader, software, simulation, build |
| `third_party/tang-tiny-gpu/` | Vendored upstream GPU subset and license |
| `software/` | Earlier bare-metal programs and CPU tests |
| `build.sh`, `run.sh` | Earlier CPU-only build and firmware flow |
| `ISA.md`, `architecture.md`, `GPU_extension.md` | ISA, architecture, and integration documentation |

## Verification and future work

Module-level testbenches sit beside their RTL, and three integrated simulations pass: the CPU and GPU path, the UART loader end to end, and a small application running on the real CPU from SDRAM. Those simulations, not synthesis or programming, are the current functional evidence.

Current priorities:

- Validate UART loading, real SDRAM operation, and CPU boot from a loaded image on the board.
- Verify HDMI/DVI output on a physical display.
- Add timing constraints and establish closure at the operating clocks.
- Test GPU commands and CPU–GPU interaction under real workloads.
- Expand instruction-level regression testing, including division and remainder.
- Revalidate and extend graphics applications on the integrated system.

---

This is an ongoing hardware-development and learning project. The implementation is RISC-V-inspired, and its supported behaviour is limited to what [ISA.md](ISA.md) documents.
