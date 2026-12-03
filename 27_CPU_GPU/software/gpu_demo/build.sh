#!/usr/bin/env bash
# Build software/gpu_demo/gpu_demo.c into the image the UART loader accepts.
#
#   ./build.sh
#
# Output: gpu_demo.hex next to this script ($readmemh words, one 32-bit
# little-endian word per line). Intermediate files go to ${OUT}, which
# defaults to a directory under $TMPDIR so nothing else lands in the tree.
#
# The image is linked at CPU 0x0008_0000, where 27_CPU_GPU/program_loader.sv
# writes the payload and where the BRAM stub (software/boot_stub.hex,
# `jal zero, 0x00080000`) jumps. Send it with:
#
#   python3 27_CPU_GPU/tools/send_program.py \
#       27_CPU_GPU/software/gpu_demo/gpu_demo.hex -p /dev/cu.usbserial-XXXX
#
# Requires the RISC-V toolchain used by the rest of the project:
#   riscv64-elf-gcc, riscv64-elf-as, riscv64-elf-objcopy, riscv64-elf-objdump,
#   riscv64-elf-nm, python3
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUT="${OUT:-${TMPDIR:-/tmp}/gpu_demo_build}"
HEX="$HERE/gpu_demo.hex"
INC="$(cd "$HERE/.." && pwd)"          # for gpu.h

for tool in riscv64-elf-gcc riscv64-elf-as riscv64-elf-objcopy \
            riscv64-elf-objdump riscv64-elf-nm python3; do
    command -v "$tool" >/dev/null 2>&1 || { echo "ERROR: missing $tool" >&2; exit 1; }
done

mkdir -p "$OUT"

ARCH="-march=rv32i_zicsr -mabi=ilp32"
CFLAGS="-O1 -ffreestanding -fno-builtin -fno-pic -fno-pie -msmall-data-limit=0
        -fno-asynchronous-unwind-tables -fno-unwind-tables"

echo "=== 1/4: compile and link (entry 0x0008_0000) ==="
# shellcheck disable=SC2086
riscv64-elf-gcc $ARCH $CFLAGS -I"$INC" -S "$HERE/gpu_demo.c" -o "$OUT/gpu_demo.s"
riscv64-elf-as $ARCH -o "$OUT/gpu_demo.o" "$OUT/gpu_demo.s"
riscv64-elf-as $ARCH -o "$OUT/start.o" "$HERE/start.S"
riscv64-elf-gcc $ARCH -nostdlib -nostartfiles -fno-pic -fno-pie \
    -Wl,-T,"$HERE/link.ld" -Wl,--no-relax \
    -o "$OUT/gpu_demo.elf" "$OUT/start.o" "$OUT/gpu_demo.o"

entry="$(riscv64-elf-nm "$OUT/gpu_demo.elf" | awk '$3 == "_start" { print $1 }')"
if [[ -z "$entry" ]]; then
    echo "ERROR: _start is not defined" >&2
    exit 1
fi
if (( 16#$entry != 0x80000 )); then
    echo "ERROR: _start is at 0x$entry, the loader base is 0x00080000" >&2
    exit 1
fi
echo "    _start = 0x$entry"

echo "=== 2/4: check the instruction set ==="
# Built for rv32i_zicsr, so the image must not contain M-extension or other
# instructions the CPU's rv32i_zicsr build target does not promise.
if riscv64-elf-objdump -d "$OUT/gpu_demo.elf" |
        grep -qE '[[:space:]](mul|mulh|mulhsu|mulhu|div|divu|rem|remu)[[:space:]]'; then
    echo "ERROR: image contains M-extension instructions (built rv32i_zicsr)" >&2
    exit 1
fi
echo "    no M-extension instructions"

echo "=== 3/4: extract the loadable bytes ==="
riscv64-elf-objcopy -O binary --only-section=.text "$OUT/gpu_demo.elf" "$OUT/gpu_demo.bin"

echo "=== 4/4: write the loader image ==="
python3 - "$OUT" "$HEX" <<'PY'
import sys
from pathlib import Path

out, hexpath = Path(sys.argv[1]), Path(sys.argv[2])
data = (out / "gpu_demo.bin").read_bytes()
if not data:
    sys.exit("ERROR: empty image")
data += b"\x00" * ((-len(data)) % 4)          # whole 32-bit words

MAX = 0x0007_8000                             # loader limit, 480 KiB
if len(data) > MAX:
    sys.exit(f"ERROR: image is {len(data)} bytes, the loader accepts {MAX}")

words = [f"{int.from_bytes(data[i:i + 4], 'little'):08x}"
         for i in range(0, len(data), 4)]
if words[0] == "00000000":
    sys.exit("ERROR: first word is zero (is _start first in .text?)")

hexpath.write_text("\n".join(words) + "\n")

total = 0
for w in words:
    total = (total + int(w, 16)) & 0xFFFF_FFFF
print(f"    {hexpath.name}: {len(words)} words, {len(data)} bytes, "
      f"checksum 0x{total:08X} (limit {MAX} bytes)")
print(f"    first word {words[0]} (must be a RV32I instruction, not 0)")
PY

echo "done: $HEX"
echo "dry run: python3 27_CPU_GPU/tools/send_program.py $HEX --dry-run"
