
#!/usr/bin/env bash
set -euo pipefail

# ============================================================
# CPU + Tiny GPU integration build
# Tang Nano 20K / GW2AR-LV18QN88C8/I7
#
# Independent build flow.
# Does NOT modify or invoke the original build.sh.
# Does NOT flash the FPGA.
# ============================================================

# Resolve paths.
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
BUILD_DIR="$SCRIPT_DIR/build"

# Load OSS CAD Suite.
set +u
source "$HOME/tools/oss-cad-suite/environment"
set -u

# Always run from repository root.
cd "$ROOT"

# Required tools.
for tool in yosys nextpnr-himbaechel gowin_pack python3; do
    command -v "$tool" >/dev/null 2>&1 || {
        echo "ERROR: Required tool not found: $tool"
        exit 1
    }
done

# Verify required input files. The 4 KiB BRAM now only holds the jump stub to
# 0x0008_0000; programs arrive over UART (see 27_CPU_GPU/program_loader.sv).
# The RTL default is the same path, relative to $ROOT (the working directory).
INIT_FILE="${INIT_FILE:-$ROOT/27_CPU_GPU/software/boot_stub.hex}"
FIX_NETLIST="$ROOT/third_party/tang-tiny-gpu/scripts/fix_netlist.py"
CONSTRAINTS="$SCRIPT_DIR/constraints/cpu_gpu_top.cst"

if [[ ! -f "$INIT_FILE" ]]; then
    echo "ERROR: CPU initialization image not found:"
    echo "  $INIT_FILE"
    echo "Set INIT_FILE=/absolute/path/to/boot_stub.hex if needed."
    exit 1
fi

if [[ ! -f "$FIX_NETLIST" ]]; then
    echo "ERROR: fix_netlist.py not found: $FIX_NETLIST"
    exit 1
fi

if [[ ! -f "$CONSTRAINTS" ]]; then
    echo "ERROR: Constraints file not found: $CONSTRAINTS"
    exit 1
fi

# Isolated build outputs.
mkdir -p "$BUILD_DIR"
rm -f "$BUILD_DIR/cpu_gpu.json" \
      "$BUILD_DIR/cpu_gpu_pnr.json" \
      "$BUILD_DIR/cpu_gpu.fs"

echo "============================================================"
echo "CPU + GPU FPGA BUILD"
echo "============================================================"
echo "Repository: $ROOT"
echo "Build dir:  $BUILD_DIR"
echo "Top:        cpu_gpu_top"
echo "Init image: $INIT_FILE"
echo

# ------------------------------------------------------------
# Explicit RTL source allowlist.
# ------------------------------------------------------------

FILES=(
    # CPU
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

    # Existing peripherals
    20_UART/uart_tx.sv
    26_physical_pins/button_input.sv

    # Tiny GPU: reduced 2D configuration
    third_party/tang-tiny-gpu/rtl/vdp/gpu.sv
    third_party/tang-tiny-gpu/rtl/gpu3d/fb_line.sv
    third_party/tang-tiny-gpu/rtl/vdp/vdp_video.sv
    third_party/tang-tiny-gpu/rtl/vdp/video_timing.sv
    third_party/tang-tiny-gpu/rtl/vdp/vdp_core.sv
    third_party/tang-tiny-gpu/rtl/vdp/tmds_encoder.sv
    third_party/tang-tiny-gpu/rtl/vdp/sdram_ctrl.sv
    third_party/tang-tiny-gpu/rtl/gowin/dvi_tx.sv
    third_party/tang-tiny-gpu/rtl/gowin/blackbox/gowin_prims.sv

    # CPU + GPU integration
    27_CPU_GPU/cpu_gpu_clocks.sv
    27_CPU_GPU/sdram_arb_rr.sv
    27_CPU_GPU/cpu_mem_adapter.sv
    27_CPU_GPU/cpu_gpu_mmio.sv
    27_CPU_GPU/uart_rx.sv
    27_CPU_GPU/program_loader.sv
    27_CPU_GPU/cpu_gpu_top.sv
)

echo "=== 1/4: Verify RTL source files ==="

for file in "${FILES[@]}"; do
    if [[ ! -f "$ROOT/$file" ]]; then
        echo "ERROR: Missing RTL source: $file"
        exit 1
    fi
done

echo "All ${#FILES[@]} RTL source files found."

# ------------------------------------------------------------
# Synthesis
# ------------------------------------------------------------

echo
echo "=== 2/4: Synthesis ==="

RTL_ARGS=""
for file in "${FILES[@]}"; do
    RTL_ARGS+=" $file"
done

yosys -m slang -p "
    read_slang --std 1800-2017 --top cpu_gpu_top $RTL_ARGS;
    synth_gowin -family gw2a -nolutram -top cpu_gpu_top \
        -json $BUILD_DIR/cpu_gpu.json
" > "$BUILD_DIR/synth.log" 2>&1

test -s "$BUILD_DIR/cpu_gpu.json"

echo "Synthesis completed."
echo "Log: $BUILD_DIR/synth.log"

# ------------------------------------------------------------
# Netlist fix
# ------------------------------------------------------------

echo
echo "=== 3/4: Fix Yosys netlist ==="

python3 "$FIX_NETLIST" \
    "$BUILD_DIR/cpu_gpu.json" \
    cpu_gpu_top \
    | tee "$BUILD_DIR/fix_netlist.log"

# ------------------------------------------------------------
# Place and route
# ------------------------------------------------------------

echo
echo "=== 4/4: Place and route ==="

nextpnr-himbaechel \
    --json "$BUILD_DIR/cpu_gpu.json" \
    --write "$BUILD_DIR/cpu_gpu_pnr.json" \
    --device GW2AR-LV18QN88C8/I7 \
    --vopt family=GW2A-18C \
    --vopt cst="$CONSTRAINTS" \
    2>&1 | tee "$BUILD_DIR/pnr.log"

test -s "$BUILD_DIR/cpu_gpu_pnr.json"

# ------------------------------------------------------------
# Bitstream packing
# ------------------------------------------------------------

echo
echo "=== Pack bitstream ==="

gowin_pack \
    -d GW2A-18C \
    -o "$BUILD_DIR/cpu_gpu.fs" \
    "$BUILD_DIR/cpu_gpu_pnr.json" \
    2>&1 | tee "$BUILD_DIR/pack.log"

test -s "$BUILD_DIR/cpu_gpu.fs"

echo
echo "============================================================"
echo "BUILD COMPLETE"
echo "============================================================"
echo "Bitstream: $BUILD_DIR/cpu_gpu.fs"
echo "Synthesis: $BUILD_DIR/synth.log"
echo "P&R log:   $BUILD_DIR/pnr.log"
echo
echo "The FPGA has NOT been programmed."
