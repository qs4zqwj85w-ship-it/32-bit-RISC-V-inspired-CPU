# `uart_hello` — minimal application-loader validation app

A 212-byte RV32I program that proves the physical pipeline
UART → `program_loader` → SDRAM → CPU release → CPU execution → UART output.

It is separate from `27_CPU_GPU/software/boot_stub.hex` and does not touch any RTL,
constraint or build configuration.

## What it does

1. Initialises `sp` (unused, no stack), `s2 = UART_DATA`, `s3 = UART_STAT`.
2. Runs seven arithmetic/logic operations on `t0 = 0x1234`, `t1 = 0x00FF`.
3. Checks each result against its expected value (`bne` → `fail`).
4. Sends `CPU OK\n` and enters an infinite `j halt`.
   If a self-check fails it sends `CPU BAD\n` instead and halts.

Output bytes: `43 50 55 20 4F 4B 0A` (`C P U space O K \n`).

## Interfaces used (all read from the RTL, none assumed)

| Item | Value | Source |
|---|---|---|
| ISA | RV32I base + Zicsr + M | `04_decoder/decoder.sv` |
| Instructions emitted | `lui addi add sub xor and or slli srli andi lbu sb lw bne beqz bnez jal jalr(j ret) auipc` | this file |
| `UART_DATA` | `0x1000_0000`, write one byte | `19_CPU/CPU.sv:133,202-203` |
| `UART_STAT` | `0x1000_0004`, read, **bit0 = transmitter busy** | `19_CPU/CPU.sv:134,232` |
| Entry point | `0x0008_0000`, first word of the image | `27_CPU_GPU/program_loader.sv`, `GPU_extension.md` §2 |
| BRAM stub | `jal zero, 0x00080000` | `27_CPU_GPU/software/boot_stub.hex` |
| Image format | `$readmemh` words, LE, loader adds header/checksum | `27_CPU_GPU/tools/send_program.py` |

**The CPU does not stall a UART store.** `uart_wr_en` is a one-cycle pulse
(`CPU.sv:202`) and the top level starts the transmitter only when it is idle
(`cpu_gpu_top.sv:198`), so a byte written while busy is dropped. `puts`
therefore polls `UART_STAT` bit0 before every `sb`. This also covers the
window right after the loader's `'K'`: the CPU is released at verification,
before that reply byte has finished shifting out, and the poll waits for it.

## Build

```bash
./27_CPU_GPU/software/uart_hello/build.sh
```

Produces `uart_hello.hex` (53 words, 212 bytes, checksum `0x6FC1C3FF`) and
fails if `_start` is not at `0x00080000`, if the image is empty, or if it
exceeds the loader's 480 KiB region. Requires `riscv64-elf-{as,ld,objcopy,nm}`.

Exact commands it runs:

```bash
riscv64-elf-as  -march=rv32i -mabi=ilp32 -o app.o app.S
riscv64-elf-ld  -m elf32lriscv -T link.ld --no-relax -o app.elf app.o
riscv64-elf-objcopy -O binary --only-section=.text app.elf app.bin
# then app.bin -> one 8-hex-digit little-endian word per line
```

## Send it (Tang Nano 20K)

```bash
python3 27_CPU_GPU/tools/send_program.py 27_CPU_GPU/software/uart_hello/uart_hello.hex --dry-run
python3 27_CPU_GPU/tools/send_program.py 27_CPU_GPU/software/uart_hello/uart_hello.hex -p /dev/cu.usbserial-XXXX
```

Dry-run output:

```
image ...: 212 bytes, 53.00 words
  magic      : b'RVP1'
  base       : 0x00080000
  length     : 212 bytes
  checksum   : 0x6FC1C3FF
  frame size : 228 bytes
```

A real transfer prints `device: OK ('K') - image written and CPU released`.
Open the same port at 115200 8N1 first (or before sending) to see:

```
KCPU OK
```

The leading `K` is the loader's own acknowledgement, not the application's.
One image per power cycle: press S1 before loading something else.

## Simulation

```bash
./27_CPU_GPU/sim/run_uart_hello_sim.sh
```

Runs this exact hex on the **real** `19_CPU/CPU.sv`, `27_CPU_GPU/cpu_mem_adapter.sv` and
`20_UART/uart_tx.sv` (SDRAM replaced by a contract model, image preloaded at
word `0x1FC00`). It first queues a `'K'` and releases the CPU while that byte
is still sending, then samples the real TX line:

```
[tb]   received 4b 43 50 55 20 4f 4b 0a
[tb] PASS: CPU OK received from the CPU's own UART (46995 cycles)
```

That verifies instruction fetch from `0x80000`, every operation and branch,
the `UART_STAT` poll (`lw` from the legacy MMIO window), and the byte writes.
It does **not** verify the loader on silicon, the BL702 USB-serial bridge or
real SDRAM timing.
