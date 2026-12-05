#!/usr/bin/env bash
# Build the standalone software/wolf3d/src raycaster into the UART-loader image.
#
#   ./build.sh
#
# Output: wolf3d.hex next to this script by default; set HEX to write elsewhere.
# Intermediate files go to ${OUT}, which defaults under $TMPDIR.
#
# The image is linked at CPU 0x0008_0000, where 27_CPU_GPU/program_loader.sv
# writes the payload and where the BRAM stub jumps. The same RV32I flags and
# undefined-symbol checks ensure this image does not depend on libgcc.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SW="$(cd "$HERE/.." && pwd)"
OUT="${OUT:-${TMPDIR:-/tmp}/wolf3d_build}"
HEX="${HEX:-$HERE/wolf3d.hex}"

for tool in riscv64-elf-gcc riscv64-elf-as riscv64-elf-objcopy \
            riscv64-elf-objdump riscv64-elf-nm python3; do
    command -v "$tool" >/dev/null 2>&1 || { echo "ERROR: missing $tool" >&2; exit 1; }
done

mkdir -p "$OUT"

ARCH="-march=rv32i_zicsr -mabi=ilp32"
CFLAGS="-O1 -ffreestanding -fno-builtin -fno-pic -fno-pie -msmall-data-limit=0
        -fno-asynchronous-unwind-tables -fno-unwind-tables"

echo "=== 1/5: compile (rv32i_zicsr, ilp32) ==="
# shellcheck disable=SC2086
riscv64-elf-gcc $ARCH $CFLAGS -I"$SW" -I"$HERE/src" -S "$HERE/src/main.c" -o "$OUT/main.s"
# shellcheck disable=SC2086
riscv64-elf-gcc $ARCH $CFLAGS -I"$SW" -I"$HERE/src" -S "$HERE/src/raycaster.c" -o "$OUT/raycaster.s"

echo "=== 2/5: assemble ==="
riscv64-elf-as $ARCH -o "$OUT/main.o"      "$OUT/main.s"
riscv64-elf-as $ARCH -o "$OUT/raycaster.o" "$OUT/raycaster.s"
riscv64-elf-as $ARCH -o "$OUT/start.o"     "$HERE/start.S"

echo "=== 3/5: link (entry 0x0008_0000) ==="
riscv64-elf-gcc $ARCH -nostdlib -nostartfiles -fno-pic -fno-pie \
    -Wl,-T,"$HERE/link.ld" -Wl,--no-relax \
    -o "$OUT/wolf3d.elf" "$OUT/start.o" "$OUT/raycaster.o" "$OUT/main.o"

entry="$(riscv64-elf-nm "$OUT/wolf3d.elf" | awk '$3 == "_start" { print $1 }')"
if [[ -z "$entry" ]]; then
    echo "ERROR: _start is not defined" >&2
    exit 1
fi
if (( 16#$entry != 0x80000 )); then
    echo "ERROR: _start is at 0x$entry, the loader base is 0x00080000" >&2
    exit 1
fi
echo "    _start = 0x$entry"

echo "=== 4/5: check the instruction set and the runtime ==="
if riscv64-elf-objdump -d "$OUT/wolf3d.elf" |
        grep -E '[[:space:]](mul|mulh|mulhsu|mulhu|div|divu|rem|remu)[[:space:]]' >/dev/null; then
    echo "ERROR: image contains M-extension instructions (built rv32i_zicsr)" >&2
    exit 1
fi
echo "    no M-extension instructions"

undef="$(riscv64-elf-nm -u "$OUT/wolf3d.elf")"
if [[ -n "$undef" ]]; then
    echo "ERROR: unresolved symbols (no libgcc in this image):" >&2
    echo "$undef" >&2
    exit 1
fi
echo "    no undefined symbols"

echo "=== 5/5: extract the loadable bytes ==="
riscv64-elf-objcopy -O binary --only-section=.text "$OUT/wolf3d.elf" "$OUT/wolf3d.bin"

python3 - "$OUT" "$HEX" <<'PY'
import sys
from pathlib import Path

out, hexpath = Path(sys.argv[1]), Path(sys.argv[2])
data = (out / "wolf3d.bin").read_bytes()
if not data:
    sys.exit("ERROR: empty image")
data += b"\x00" * ((-len(data)) % 4)

MAX = 0x0007_8000
if len(data) > MAX:
    sys.exit(f"ERROR: image is {len(data)} bytes, the loader accepts {MAX}")

words = [f"{int.from_bytes(data[i:i + 4], 'little'):08x}"
         for i in range(0, len(data), 4)]
if words[0] == "00000000":
    sys.exit("ERROR: first word is zero (is _start first in .text?)")

hexpath.write_text("\n".join(words) + "\n")

total = 0
for word in words:
    total = (total + int(word, 16)) & 0xFFFF_FFFF
print(f"    {hexpath.name}: {len(words)} words, {len(data)} bytes, "
      f"checksum 0x{total:08X} (limit {MAX} bytes)")
print(f"    first word {words[0]} (must be a RV32I instruction, not 0)")
PY

echo "done: $HEX"
echo "dry run: python3 27_CPU_GPU/tools/send_program.py $HEX --dry-run"
