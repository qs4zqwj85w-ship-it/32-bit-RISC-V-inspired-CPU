#!/usr/bin/env bash
# ============================================================================
#  build_diag_fpga.sh -- SEPARATE bitstream with the diagnostic in BRAM
# ----------------------------------------------------------------------------
#  Same RTL as the production build, but with two top-level parameter
#  overrides, so nothing existing is touched:
#
#    HOLD_CPU_UNTIL_LOADED = 1'b0   CPU runs at power-up instead of waiting for
#                                   a UART image (27_CPU_GPU/cpu_gpu_top.sv:138)
#    INIT_FILE             = ...    the 4 KiB BRAM holds the diagnostic instead
#                                   of the 32-bit jump stub
#
#  Outputs go to 27_CPU_GPU/diag_bram/build_diag/ .  The production build
#  directory (27_CPU_GPU/build/) and its cpu_gpu.fs are NOT written.
#
#  This script does NOT program the FPGA.
#
#  Usage:  ./27_CPU_GPU/diag_bram/build_diag_fpga.sh
# ============================================================================
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$DIR/../.." && pwd)"
BUILD_DIR="$DIR/build_diag"

# BUF_WORDS selects cpu_mem_adapter's read-ahead depth.  4 is the production
# configuration (a verify load hits the 4-word line buffer 3 times out of 4 and
# only the fill reaches SDRAM); 1 disables the read-ahead so EVERY verify load
# is a real single-word SDRAM read.  Same program, two bitstreams, so a burst-
# length-dependent read failure can be told apart from a total read failure.
BW="${BUF_WORDS:-4}"
TAG="bw$BW"

INIT_FILE="${INIT_FILE:-$DIR/sdram_rw_diag.hex}"
FIX_NETLIST="$ROOT/third_party/tang-tiny-gpu/scripts/fix_netlist.py"
CONSTRAINTS="$ROOT/27_CPU_GPU/constraints/cpu_gpu_top.cst"

set +u
source "$HOME/tools/oss-cad-suite/environment"
set -u

cd "$ROOT"

for tool in yosys nextpnr-himbaechel gowin_pack python3; do
    command -v "$tool" >/dev/null 2>&1 || { echo "ERROR: missing $tool" >&2; exit 1; }
done

[[ -f "$INIT_FILE" ]]  || { echo "ERROR: init image not found: $INIT_FILE" >&2; exit 1; }
[[ -f "$FIX_NETLIST" ]] || { echo "ERROR: fix_netlist.py not found" >&2; exit 1; }
[[ -f "$CONSTRAINTS" ]] || { echo "ERROR: constraints not found" >&2; exit 1; }

mkdir -p "$BUILD_DIR"
rm -f "$BUILD_DIR/diag_${TAG}.json" "$BUILD_DIR/diag_${TAG}_pnr.json" "$BUILD_DIR/diag_${TAG}.fs"

# ---------------------------------------------------------------------------
# Same explicit RTL allowlist as 27_CPU_GPU/CPU_GPU_build.sh (kept separate on
# purpose: the production script is not modified and not invoked).
# ---------------------------------------------------------------------------
FILES=(
    19_CPU/CPU.sv
    01_Register_File/register_file.sv
    06_memory/memory_subword.sv
    12_muxes_32/mux4_32.sv
    12_muxes_32/mux2_32.sv
    02_alu/alu.sv
    09_ALU_out_reg/alu_out_reg.sv
    16_memory_address_mux/memory_address_mux.sv
    15_next_pc_mux/next_pc_mux.sv
    03_imm_gen/imm_gen.sv
    08_MDR/mdr.sv
    17_memory_writeback_mux/memory_writeback_mux.sv
    14_alu_input_muxes/alu_input_muxes.sv
    05_PC/pc.sv
    04_decoder/decoder.sv
    11_op_AB_reg/op_AB_reg.sv
    07_instruction_register/instruction_reg.sv
    18_control_fsm/control_fsm.sv
    10_MAR/mar.sv
    13_branch_control/branch_control.sv
    21_CSR/machine_csrs.sv
    22_M_Extension/m_extension.sv
    22_M_Extension/m_division.sv
    23_SDRAM/sdram_adapter.sv
    20_UART/uart_tx.sv
    26_physical_pins/button_input.sv
    third_party/tang-tiny-gpu/rtl/vdp/gpu.sv
    third_party/tang-tiny-gpu/rtl/gpu3d/fb_line.sv
    third_party/tang-tiny-gpu/rtl/vdp/vdp_video.sv
    third_party/tang-tiny-gpu/rtl/vdp/video_timing.sv
    third_party/tang-tiny-gpu/rtl/vdp/vdp_core.sv
    third_party/tang-tiny-gpu/rtl/vdp/tmds_encoder.sv
    third_party/tang-tiny-gpu/rtl/vdp/sdram_ctrl.sv
    third_party/tang-tiny-gpu/rtl/gowin/dvi_tx.sv
    third_party/tang-tiny-gpu/rtl/gowin/blackbox/gowin_prims.sv
    27_CPU_GPU/cpu_gpu_clocks.sv
    27_CPU_GPU/sdram_arb_rr.sv
    27_CPU_GPU/cpu_mem_adapter.sv
    27_CPU_GPU/cpu_gpu_mmio.sv
    27_CPU_GPU/uart_rx.sv
    27_CPU_GPU/program_loader.sv
    27_CPU_GPU/cpu_gpu_top.sv
)

echo "============================================================"
echo "BRAM DIAGNOSTIC FPGA BUILD (separate bitstream)"
echo "============================================================"
echo "Top:        cpu_gpu_top  (HOLD_CPU_UNTIL_LOADED = 0, BUF_WORDS = $BW)"
echo "Init image: $INIT_FILE"
echo "Output:     $BUILD_DIR/diag_${TAG}.fs"
echo

for file in "${FILES[@]}"; do
    [[ -f "$ROOT/$file" ]] || { echo "ERROR: missing RTL: $file" >&2; exit 1; }
done

RTL_ARGS=""
for file in "${FILES[@]}"; do
    RTL_ARGS+=" $file"
done

echo "=== 1/4: Synthesis ==="
yosys -m slang -p "
    read_slang --std 1800-2017 --top cpu_gpu_top \
        -G HOLD_CPU_UNTIL_LOADED=1'b0 \
        -G BUF_WORDS=$BW \
        -G INIT_FILE=\"$INIT_FILE\" $RTL_ARGS;
    synth_gowin -family gw2a -nolutram -top cpu_gpu_top \
        -json $BUILD_DIR/diag_${TAG}.json
" > "$BUILD_DIR/synth_${TAG}.log" 2>&1
test -s "$BUILD_DIR/diag_${TAG}.json"
# Fail loudly if the parameter override was not applied.
if grep -q "Error" "$BUILD_DIR/synth_$TAG.log"; then
    echo "ERROR: synthesis reported errors, see $BUILD_DIR/synth_${TAG}.log" >&2
    grep -m5 "Error" "$BUILD_DIR/synth_${TAG}.log" >&2
    exit 1
fi
echo "Synthesis completed (log: $BUILD_DIR/synth_${TAG}.log)"

echo "=== 2/4: Fix Yosys netlist ==="
python3 "$FIX_NETLIST" "$BUILD_DIR/diag_${TAG}.json" cpu_gpu_top \
    | tee "$BUILD_DIR/fix_netlist_${TAG}.log"

echo "=== 3/4: Place and route ==="
nextpnr-himbaechel \
    --json "$BUILD_DIR/diag_${TAG}.json" \
    --write "$BUILD_DIR/diag_${TAG}_pnr.json" \
    --device GW2AR-LV18QN88C8/I7 \
    --vopt family=GW2A-18C \
    --vopt cst="$CONSTRAINTS" \
    2>&1 | tee "$BUILD_DIR/pnr_${TAG}.log"
test -s "$BUILD_DIR/diag_${TAG}_pnr.json"

echo "=== 4/4: Pack bitstream ==="
gowin_pack -d GW2A-18C -o "$BUILD_DIR/diag_${TAG}.fs" "$BUILD_DIR/diag_${TAG}_pnr.json" \
    2>&1 | tee "$BUILD_DIR/pack_${TAG}.log"
test -s "$BUILD_DIR/diag_${TAG}.fs"

echo
echo "============================================================"
echo "DIAGNOSTIC BITSTREAM COMPLETE (BUF_WORDS = $BW)"
echo "Bitstream: $BUILD_DIR/diag_${TAG}.fs"
echo "The FPGA has NOT been programmed."
echo "The production bitstream 27_CPU_GPU/build/cpu_gpu.fs was not touched."
