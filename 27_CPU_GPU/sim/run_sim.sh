#!/usr/bin/env bash
# Build and run sim/tb_cpu_gpu_path.sv.
#
# Nothing is written inside the repository: the generated program image and the
# Verilator build tree go to ${OUT}, which defaults to a directory under $TMPDIR.
#
#   ./run_sim.sh                 # BUF_WORDS = 4 (the integrated default)
#   BUF_WORDS=1 ./run_sim.sh     # read-ahead disabled, for comparison
#
# Requires: riscv64-elf-{gcc,as,objcopy,nm}, python3 and Verilator >= 5.020
# (needs --binary and --timing). OSS CAD Suite provides Verilator; the RISC-V
# toolchain comes from your own install (same as run.sh at the repository root).
set -euo pipefail

SIM="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SIM/../.." && pwd)"
OUT="${OUT:-${TMPDIR:-/tmp}/cpu_gpu_sim}"
BUF_WORDS="${BUF_WORDS:-4}"

# OSS CAD Suite's environment script may reference unset variables.
set +u
if [[ -f "$HOME/tools/oss-cad-suite/environment" ]]; then
    source "$HOME/tools/oss-cad-suite/environment"
fi
set -u

for tool in riscv64-elf-gcc riscv64-elf-as riscv64-elf-objcopy riscv64-elf-nm python3 verilator; do
    command -v "$tool" >/dev/null 2>&1 || { echo "ERROR: missing $tool" >&2; exit 1; }
done

mkdir -p "$OUT"

echo "=== 1/3: build the test program (linked at 0x0008_0000) ==="
riscv64-elf-gcc -march=rv32i_zicsr -mabi=ilp32 -O1 -ffreestanding -fno-builtin \
    -fno-pic -fno-pie -msmall-data-limit=0 \
    -fno-asynchronous-unwind-tables -fno-unwind-tables \
    -S "$SIM/prog/main.c" -o "$OUT/main.s"
riscv64-elf-as -march=rv32i_zicsr -mabi=ilp32 -o "$OUT/boot.o" "$SIM/prog/boot.S"
riscv64-elf-as -march=rv32i_zicsr -mabi=ilp32 -o "$OUT/start.o" "$SIM/prog/start.S"
riscv64-elf-as -march=rv32i_zicsr -mabi=ilp32 -o "$OUT/main.o" "$OUT/main.s"
riscv64-elf-gcc -march=rv32i_zicsr -mabi=ilp32 -nostdlib -nostartfiles \
    -fno-pic -fno-pie -Wl,-T,"$SIM/prog/link.ld" -Wl,--no-relax \
    -o "$OUT/prog.elf" "$OUT/boot.o" "$OUT/start.o" "$OUT/main.o"

riscv64-elf-objcopy -O binary --only-section=.boot "$OUT/prog.elf" "$OUT/boot.bin"
riscv64-elf-objcopy -O binary --only-section=.text "$OUT/prog.elf" "$OUT/text.bin"

read -r BOOT_WORDS TEXT_WORDS < <(python3 - "$OUT" <<'PY'
import sys
from pathlib import Path
out = Path(sys.argv[1])
counts = []
for name in ("boot", "text"):
    data = (out / f"{name}.bin").read_bytes()
    data += b"\x00" * ((-len(data)) % 4)
    words = [f"{int.from_bytes(data[i:i+4], 'little'):08x}"
             for i in range(0, len(data), 4)]
    (out / f"{name}.hex").write_text("\n".join(words) + "\n")
    counts.append(len(words))
print(counts[0], counts[1])
PY
)
echo "    boot: $BOOT_WORDS word(s), SDRAM image: $TEXT_WORDS words"

echo "=== 2/3: elaborate with Verilator (BUF_WORDS=$BUF_WORDS) ==="
verilator --binary --timing -sv -Wno-fatal -Wno-PINMISSING -Wno-WIDTH \
    --top-module tb -GBUF_WORDS="$BUF_WORDS" \
    -GBOOT_HEX="\"$OUT/boot.hex\"" -GTEXT_HEX="\"$OUT/text.hex\"" -GTEXT_WORDS="$TEXT_WORDS" \
    --Mdir "$OUT/obj" -o sim \
    "$ROOT/19_CPU/CPU.sv" \
    "$ROOT/01_Register_File/register_file.sv" \
    "$ROOT/06_memory/memory_subword.sv" \
    "$ROOT/12_muxes_32/mux4_32.sv" \
    "$ROOT/12_muxes_32/mux2_32.sv" \
    "$ROOT/02_alu/alu.sv" \
    "$ROOT/09_ALU_out_reg/alu_out_reg.sv" \
    "$ROOT/16_memory_address_mux/memory_address_mux.sv" \
    "$ROOT/15_next_pc_mux/next_pc_mux.sv" \
    "$ROOT/03_imm_gen/imm_gen.sv" \
    "$ROOT/08_MDR/mdr.sv" \
    "$ROOT/17_memory_writeback_mux/memory_writeback_mux.sv" \
    "$ROOT/14_alu_input_muxes/alu_input_muxes.sv" \
    "$ROOT/05_PC/pc.sv" \
    "$ROOT/04_decoder/decoder.sv" \
    "$ROOT/11_op_AB_reg/op_AB_reg.sv" \
    "$ROOT/07_instruction_register/instruction_reg.sv" \
    "$ROOT/18_control_fsm/control_fsm.sv" \
    "$ROOT/10_MAR/mar.sv" \
    "$ROOT/13_branch_control/branch_control.sv" \
    "$ROOT/21_CSR/machine_csrs.sv" \
    "$ROOT/22_M_Extension/m_extension.sv" \
    "$ROOT/22_M_Extension/m_division.sv" \
    "$ROOT/23_SDRAM/sdram_adapter.sv" \
    "$ROOT/third_party/tang-tiny-gpu/rtl/vdp/gpu.sv" \
    "$ROOT/27_CPU_GPU/sdram_arb_rr.sv" \
    "$ROOT/27_CPU_GPU/cpu_mem_adapter.sv" \
    "$ROOT/27_CPU_GPU/cpu_gpu_mmio.sv" \
    "$SIM/tb_cpu_gpu_path.sv" > "$OUT/verilator.log" 2>&1 || {
        echo "ERROR: Verilator failed, see $OUT/verilator.log" >&2; exit 1; }

echo "=== 3/3: run ==="
"$OUT/obj/sim"
