#!/usr/bin/env bash
set -euo pipefail

# Earlier CPU-only build, top level 19_CPU/cpu_fpga_top.sv: CPU at 27 MHz,
# sdram_service/sdram.v, 24_HDMI 720x480 test-pattern video, 25_framebuffer.
# It also programs the board. The integrated CPU-GPU system is built by
# 27_CPU_GPU/CPU_GPU_build.sh instead; see GPU_extension.md.

# OSS CAD Suite's environment script may reference unset variables.
set +u
source "$HOME/tools/oss-cad-suite/environment"
set -u

rm -f cpu.json pnr.json cpu.fs

# Explicit RTL allowlist.
FILES="$(printf '%s ' \
  './01_Register_File/register_file.sv' \
  './20_UART/uart_tx.sv' \
  './19_CPU/CPU.sv' \
  './19_CPU/cpu_fpga_top.sv' \
  './06_memory/memory_subword.sv' \
  './12_muxes_32/mux4_32.sv' \
  './12_muxes_32/mux2_32.sv' \
  './02_alu/alu.sv' \
  './09_ALU_out_reg/alu_out_reg.sv' \
  './16_memory_address_mux/memory_address_mux.sv' \
  './15_next_pc_mux/next_pc_mux.sv' \
  './03_imm_gen/imm_gen.sv' \
  './08_MDR/mdr.sv' \
  './17_memory_writeback_mux/memory_writeback_mux.sv' \
  './14_alu_input_muxes/alu_input_muxes.sv' \
  './05_PC/pc.sv' \
  './04_decoder/decoder.sv' \
  './11_op_AB_reg/op_AB_reg.sv' \
  './07_instruction_register/instruction_reg.sv' \
  './18_control_fsm/control_fsm.sv' \
  './10_MAR/mar.sv' \
  './13_branch_control/branch_control.sv' \
  './21_CSR/machine_csrs.sv' \
  './22_M_Extension/m_extension.sv' \
  './22_M_Extension/m_division.sv' \
  './23_SDRAM/sdram_adapter.sv' \
  './23_SDRAM/sdram_service.sv' \
  '24_HDMI/gowin_hdmi_pll.sv' \
  '24_HDMI/video_timing.sv' \
  '24_HDMI/video_pattern.sv' \
  '24_HDMI/video_core.sv' \
  '24_HDMI/tmds_encoder.sv' \
  '24_HDMI/tmds_video_core.sv' \
  '24_HDMI/serializer.sv' \
  '24_HDMI/differential_output.sv' \
  '25_framebuffer/framebuffer_controller.sv' \
  '25_framebuffer/framebuffer_line_buffer.sv' \
  '25_framebuffer/framebuffer_scanout.sv' \
  '26_physical_pins/button_input.sv' \
)"

echo "=== Synthesis ==="
yosys -p "read_verilog ./23_SDRAM/gowin_rpll.v ./23_SDRAM/sdram.v; read_verilog -sv $FILES; synth_gowin -top cpu_fpga_top -json cpu.json" > synth.log 2>&1

echo "=== Place and route ==="
nextpnr-himbaechel \
  --json cpu.json \
  --write pnr.json \
  --device GW2AR-LV18QN88C8/I7 \
  --vopt family=GW2A-18C \
  --vopt cst=cpu_fpga_top.cst

echo "=== Pack bitstream ==="
gowin_pack -d GW2A-18C -o cpu.fs pnr.json
test -s cpu.fs

if [[ "${SKIP_FLASH:-0}" == "1" ]]; then
    echo "SKIP_FLASH=1: bitstream built but NOT flashed."
else
    echo "=== Flash Tang Nano 20K ==="
    openFPGALoader -b tangnano20k cpu.fs
    echo "Build and programming complete."
fi
