# SDRAM adapter (CPU-integrated)

sdram_adapter.sv wraps the stock sdram.v controller and presents a CPU-style request/response interface. The controller source is retained rather than rewritten. It is based on [nand2mario's Tang Nano 20K SDRAM controller](https://github.com/nand2mario/sdram-tang-nano-20k); the open-source-toolchain reference fork is [Seyviour's port](https://github.com/Seyviour/sdram-tang-nano-20k-os-example).

## CPU memory map

| Region | CPU byte-address range | Size |
|---|---:|---:|
| On-chip BRAM | 0x00000000–0x00000FFF | 4 KiB |
| External SDRAM | 0x00001000–0x00800FFF | 8 MiB |

This is the CPU's decode window. In the integrated CPU–GPU system the same window is subdivided: framebuffers occupy the low part, the CPU application region starts at 0x00080000, and 0x00800000 is the GPU register window rather than SDRAM. See [GPU_extension.md](../GPU_extension.md) section 2 for the assignment.

The CPU performs address decoding. The adapter expects a CPU byte address in the SDRAM window and subtracts the base 0x00001000 before issuing the controller request. It does not decode BRAM or MMIO.

## CPU-side interface

- req: request valid. Hold until a rising edge where req_ready is high.
- req_ready: the adapter can accept one request; it is an acceptance handshake, not the controller's busy signal.
- we: 0=read, 1=write.
- addr: full CPU byte address within the SDRAM window.
- wdata: store value in the low bits, following the CPU memory-subword convention.
- access_size: 0=byte, 1=halfword, 2=word.
- load_unsigned: unsigned extension for LBU/LHU; otherwise byte/halfword reads are sign-extended.
- done: one-cycle completion pulse.
- rdata: returned load value, valid with done and then held.

## Internal behavior

- Captures each accepted request so CPU-side signals can change while the SDRAM operation is in flight.
- Waits for controller busy to fall before issuing commands, then observes busy rise and fall to confirm command execution.
- Captures the returned 32-bit word when data_ready is asserted.
- Reads use one controller operation; the adapter shifts and extends subword data from the returned word.
- The controller accepts one byte per write. SB uses one byte write, SH uses two, and SW uses four.
- Misaligned SH/SW stores are suppressed, matching memory_subword.sv.
- Periodic refresh requests are scheduled at approximately 15 μs intervals at 27 MHz by `sdram_service.sv`. A pending refresh can be serviced between bytes of a multi-byte store.
- The adapter buffers one CPU request; it is not a multi-request queue or burst interface.

## Integration and verification

The adapter is instantiated by CPU in 19_CPU/CPU.sv, so it is part of both the CPU-only and integrated designs. The CPU FSM waits in SDRAM_WAIT for request completion.

In the earlier CPU-only build, `19_CPU/cpu_fpga_top.sv` connects it to `sdram.v` through `sdram_service.sv`, and the root `build.sh` includes the adapter, upstream controller, and its PLL source.

In the integrated build (`27_CPU_GPU/cpu_gpu_top.sv`), the adapter's output feeds `27_CPU_GPU/cpu_mem_adapter.sv`, then `27_CPU_GPU/sdram_arb_rr.sv`, then the GPU's `sdram_ctrl` at 27 MHz. `sdram.v`, `sdram_service.sv`, and `gowin_rpll.v` are not instantiated there.

The standalone controller and adapter test tops/build scripts remain available for isolated sanity checks. They are not run automatically by either build. See the [directory README](README.md) for overall integration and source attribution.
