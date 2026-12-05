#!/usr/bin/env bash
# Build software/uart_hello/app.S into the image the UART loader accepts.
#
#   ./build.sh
#
# Output: uart_hello.hex next to this script ($readmemh words, one 32-bit
# little-endian word per line). Intermediate objects go to ${OUT}, which
# defaults to a directory under $TMPDIR so nothing else lands in the tree.
#
# Requires the RISC-V toolchain used by the rest of the project:
#   riscv64-elf-as, riscv64-elf-ld, riscv64-elf-objcopy, riscv64-elf-nm
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUT="${OUT:-${TMPDIR:-/tmp}/uart_hello_build}"
HEX="$HERE/uart_hello.hex"

for tool in riscv64-elf-as riscv64-elf-ld riscv64-elf-objcopy riscv64-elf-nm python3; do
    command -v "$tool" >/dev/null 2>&1 || { echo "ERROR: missing $tool" >&2; exit 1; }
done

mkdir -p "$OUT"

echo "=== 1/3: assemble and link (entry 0x0008_0000) ==="
riscv64-elf-as -march=rv32i -mabi=ilp32 -o "$OUT/app.o" "$HERE/app.S"
riscv64-elf-ld -m elf32lriscv -T "$HERE/link.ld" --no-relax \
    -o "$OUT/app.elf" "$OUT/app.o"

entry="$(riscv64-elf-nm "$OUT/app.elf" | awk '$3 == "_start" { print $1 }')"
if [[ -z "$entry" ]]; then
    echo "ERROR: _start is not defined" >&2
    exit 1
fi
if (( 16#$entry != 0x80000 )); then
    echo "ERROR: _start is at 0x$entry, the loader base is 0x00080000" >&2
    exit 1
fi
echo "    _start = 0x$entry"

echo "=== 2/3: extract the loadable bytes ==="
riscv64-elf-objcopy -O binary --only-section=.text "$OUT/app.elf" "$OUT/app.bin"

echo "=== 3/3: write the loader image ==="
python3 - "$OUT" "$HEX" <<'PY'
import sys
from pathlib import Path

out, hexpath = Path(sys.argv[1]), Path(sys.argv[2])
data = (out / "app.bin").read_bytes()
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
      f"checksum 0x{total:08X}")
print(f"    first word {words[0]} (must be a RV32I instruction, not 0)")
PY

echo "done: $HEX"
echo "dry run: python3 27_CPU_GPU/tools/send_program.py $HEX --dry-run"
