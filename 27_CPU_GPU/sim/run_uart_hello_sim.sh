#!/usr/bin/env bash
# Build software/uart_hello and run it on the real CPU (sim/tb_uart_hello.sv).
#
#   ./run_uart_hello_sim.sh
#
# Nothing is written inside the repository except software/uart_hello/uart_hello.hex
# (the deliverable image); the Verilator build tree goes to ${OUT}, which
# defaults to a directory under $TMPDIR.
#
# Requires: riscv64-elf-{as,ld,objcopy,nm}, python3 and Verilator >= 5.020.
set -euo pipefail

SIM="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SIM/../.." && pwd)"
OUT="${OUT:-${TMPDIR:-/tmp}/cpu_gpu_uart_hello_sim}"
APP_DIR="$ROOT/27_CPU_GPU/software/uart_hello"
APP_HEX="$APP_DIR/uart_hello.hex"
BUF_WORDS="${BUF_WORDS:-4}"

set +u
if [[ -f "$HOME/tools/oss-cad-suite/environment" ]]; then
    source "$HOME/tools/oss-cad-suite/environment"
fi
set -u

command -v verilator >/dev/null 2>&1 || { echo "ERROR: missing verilator" >&2; exit 1; }
mkdir -p "$OUT"

echo "=== 1/3: build the application image ==="
"$APP_DIR/build.sh"

APP_WORDS="$(python3 -c 'import sys; print(len(open(sys.argv[1]).read().split()))' "$APP_HEX")"
echo "    $APP_WORDS words"

echo "=== 2/3: elaborate with Verilator (BUF_WORDS=$BUF_WORDS) ==="
verilator --binary --timing -sv -Wno-fatal -Wno-PINMISSING -Wno-WIDTH \
    --top-module tb -GBUF_WORDS="$BUF_WORDS" \
    -GBOOT_HEX="\"$ROOT/27_CPU_GPU/software/boot_stub.hex\"" \
    -GAPP_HEX="\"$APP_HEX\"" -GAPP_WORDS="$APP_WORDS" \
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
    "$ROOT/20_UART/uart_tx.sv" \
    "$ROOT/27_CPU_GPU/cpu_mem_adapter.sv" \
    "$SIM/tb_uart_hello.sv" > "$OUT/verilator.log" 2>&1 || {
        echo "ERROR: Verilator failed, see $OUT/verilator.log" >&2; exit 1; }

echo "=== 3/3: run ==="
"$OUT/obj/sim"
