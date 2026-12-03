# ISA and GPU command interface

This project uses the **standard RISC-V instruction set architecture** as the foundation for its CPU. I did not invent a new CPU instruction set or introduce custom RISC-V opcodes. The goal is to implement the 32-bit integer base ISA, **RV32I**, as faithfully as I could, and to verify that implementation in hardware.

The instruction definitions come from the [official RISC-V ISA specifications](https://docs.riscv.org/). The work in this repository is the processor hardware, the integration around it, and the testing of its behaviour.

The integrated system also contains a GPU with its own command interface. GPU commands are **not** CPU instructions: they are 32-bit words submitted through memory-mapped registers, and they do not add or change any RISC-V opcode. The two interfaces are described separately below.

## RV32I base

The decoder follows the standard instruction formats and fields (opcode, `funct3`, `funct7`, register indexes, and immediates). The implemented base instruction groups are:

- **Integer register-register:** ADD, SUB, SLL, SLT, SLTU, XOR, SRL, SRA, OR, AND
- **Integer immediate:** ADDI, SLTI, SLTIU, XORI, ORI, ANDI, SLLI, SRLI, SRAI
- **Loads and stores:** LB, LH, LW, LBU, LHU, SB, SH, SW
- **Branches:** BEQ, BNE, BLT, BGE, BLTU, BGEU
- **Jumps and upper immediates:** JAL, JALR, LUI, AUIPC
- **Other base instructions:** FENCE, ECALL, EBREAK

The immediate generator handles the I-, S-, B-, U-, and J-type formats. The decoder identifies the instruction, and the datapath and multi-cycle control FSM execute it.

FENCE is accepted without additional ordering hardware because the CPU executes in order on a single hart. Instruction coverage and edge cases still require broader verification, so this is not a claim of complete RV32I compliance.

## Extensions and machine-mode behaviour

- **Zicsr:** CSR read, write, set, and clear operations, in register and immediate forms, for the supported CSR subset.
- **Machine-mode behaviour:** MRET plus trap entry for supported events, including ECALL, EBREAK, and illegal instructions.
- **M extension:** MUL, MULH, MULHSU, MULHU, DIV, DIVU, REM, REMU. Multiplication is implemented combinationally; division and remainder use an iterative unit and are integrated but still being verified.

The CSR bank holds machine-mode state including `mstatus`, `mtvec`, `mepc`, `mcause`, `mtval`, `mscratch`, `misa`, and read-only `mhartid`. This is a deliberately limited machine-mode implementation, not a complete implementation of the RISC-V privileged architecture.

Supervisor and user modes, virtual memory, atomic instructions, compressed instructions, and floating-point extensions are not implemented.

## GPU command interface

The integrated system includes a reduced 2D Tiny GPU. Its interface is separate from the CPU's ISA: the CPU acts as the GPU's host and submits commands through a memory-mapped window. This keeps the CPU instruction set conventional while still allowing hardware-accelerated graphics.

### Command submission

The CPU reaches the GPU through a 4 KiB register window starting at `0x0080_0000`. The main path is a **32-bit command FIFO**:

- The CPU writes a command word to `GPU_CMD` (`0x0080_0000`). If the FIFO is full, that store stalls the CPU until the GPU asserts `ext_ready`; a command word is never silently dropped.
- `GPU_STATUS` reports busy, error, and FIFO-overflow state.
- `REG_SEL` and `REG_DATA` select and access the GPU's byte registers for display and drawing configuration.
- `CMD_FLUSH` discards pending command words.
- `SYS_STATUS` reports SDRAM initialisation, PLL lock, FIFO room, UART state, loader release/fault, and display line underflow.

A command consists of a header word followed by the argument words that command expects. The header carries the opcode, flags, and colour fields; the GPU's command-execution state machine consumes the arguments in order. `27_CPU_GPU/software/gpu.h` encodes the commands for C programs, and `27_CPU_GPU/software/gpu_demo/gpu_demo.c` is a worked example: a smoke test followed by a continuous animation, built into a loader image by the script beside it.

### 2D command capabilities

The GPU RTL implements the following command families:

| Command | Function |
|---|---|
| `NOP` | No operation |
| `CLEAR` | Clear the drawing buffer |
| `FILL_RECT` | Fill a rectangular region |
| `POINT` | Draw a point |
| `DRAW_LINE` | Draw a line using Bresenham-style rasterisation |
| `CLIP` | Configure the clipping rectangle |
| `SWAP` | Swap the framebuffer and drawing-buffer bases |
| `UPLOAD` | Transfer image or graphics data into SDRAM |
| `BLIT` | Copy image data between memory and the drawing buffer |
| `STRETCH` | Perform scaled image blitting |
| `REG_WRITE` | Write GPU display and graphics configuration registers |
| `WAIT_LINE` | Synchronise with a display line |
| `WAIT_VBLANK` | Synchronise with vertical blanking |
| `VRAM_WRITE` | Write graphics data to the GPU's VRAM interface |
| `PAL_WRITE` | Write palette data |
| `OAM_WRITE` | Write object attribute data |
| `LIGHT_WRITE` | Write light-map data |

Image operations support transparency and horizontal or vertical flipping, and the blit and stretch paths support selected pixel formats and conversion behaviour.

These are capabilities of the GPU command engine in the RTL. The current integration connects the bitmap framebuffer path; the presence of a command or register in the GPU module does not mean that every optional layer or data consumer is active in this system.

### Current GPU configuration and limitations

The integrated top level instantiates the GPU with `GPU3D = 0`, which selects its reduced 2D configuration.

The GPU source also contains a 3D command path, including triangle rendering and depth-buffer clearing. That path is disabled in this integration: 3D opcodes such as `OP_TRI`, `OP_CLEAR_Z`, `OP_SET_TEX`, `OP_CLUT_WRITE`, and `OP_BEGIN_SCENE`/`OP_END_SCENE` are rejected with an error flag and are not available functionality.

The integrated configuration also excludes the tile, sprite, Mode 7, light-map, palette, VRAM, and audio paths, along with the upstream SPI/HSTX host interfaces.

The GPU should therefore be understood as a **command-driven 2D graphics accelerator**: not a general-purpose shader processor, and not an operational 3D pipeline.

## Design philosophy

I'm keeping the CPU ISA conventional on purpose. The interesting part of the project is learning how to make hardware execute a defined instruction set faithfully, and how to verify that it does, rather than designing new instructions.

The GPU provides a separate hardware command interface for graphics acceleration. Giving the CPU and GPU distinct responsibilities this way keeps the ISA standard and still lets the system move repetitive pixel work into hardware.

Both the CPU instruction implementation and the GPU command path remain subject to further verification; see [GPU_extension.md](GPU_extension.md) for the exact status of the integrated system.
