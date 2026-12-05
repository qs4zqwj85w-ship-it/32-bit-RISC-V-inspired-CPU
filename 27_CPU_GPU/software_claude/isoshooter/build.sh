#!/usr/bin/env bash
# Build software/isoshooter (ISO SIEGE) into the image the UART loader accepts.
#
#   ./build.sh
#
# Output: isoshooter.hex next to this script ($readmemh words, one 32-bit
# little-endian word per line).  Intermediate files go to ${OUT}, which
# defaults to a directory under $TMPDIR so nothing else lands in the tree.
#
# The image is linked at CPU 0x0008_0000, where 27_CPU_GPU/program_loader.sv
# writes the payload and where the BRAM stub (software/boot_stub.hex,
# `jal zero, 0x00080000`) jumps.  Same toolchain, flags and checks as
# 27_CPU_GPU/software/gpu_demo/build.sh, plus an undefined-symbol check so a
# stray multiply/divide cannot pull in a libgcc helper the image does not have.
#
# Send it with:
#
#   python3 27_CPU_GPU/tools/send_program.py \
#       27_CPU_GPU/software/isoshooter/isoshooter.hex -p /dev/cu.usbserial-XXXX
#
# PC test (game rules, input, screenshots, autopilot, fuzz): host/run_host.sh
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SW="$(cd "$HERE/.." && pwd)"              # 27_CPU_GPU/software (for gpu.h)
OUT="${OUT:-${TMPDIR:-/tmp}/isoshooter_build}"
HEX="$HERE/isoshooter.hex"

for tool in riscv64-elf-gcc riscv64-elf-as riscv64-elf-objcopy \
            riscv64-elf-objdump riscv64-elf-nm python3; do
    command -v "$tool" >/dev/null 2>&1 || { echo "ERROR: missing $tool" >&2; exit 1; }
done

mkdir -p "$OUT"

ARCH="-march=rv32im_zicsr -mabi=ilp32"   # the CPU has the M extension (22_M_Extension)
CFLAGS="-O1 -ffreestanding -fno-builtin -fno-pic -fno-pie -msmall-data-limit=0
        -fno-asynchronous-unwind-tables -fno-unwind-tables"

SOURCES="main game input render draw_gpu"
OBJS=()

echo "=== 1/5: compile (rv32im_zicsr, ilp32) ==="
for src in $SOURCES; do
    # shellcheck disable=SC2086
    riscv64-elf-gcc $ARCH $CFLAGS -Wall -Wextra -Wno-unused-parameter \
        -I"$SW" -I"$HERE" -S "$HERE/$src.c" -o "$OUT/$src.s"
done

echo "=== 2/5: assemble ==="
riscv64-elf-as $ARCH -o "$OUT/start.o" "$HERE/start.S"
for src in $SOURCES; do
    riscv64-elf-as $ARCH -o "$OUT/$src.o" "$OUT/$src.s"
    OBJS+=("$OUT/$src.o")
done

echo "=== 3/5: link (entry 0x0008_0000) ==="
riscv64-elf-gcc $ARCH -nostdlib -nostartfiles -fno-pic -fno-pie \
    -Wl,-T,"$HERE/link.ld" -Wl,--no-relax \
    -o "$OUT/isoshooter.elf" "$OUT/start.o" "${OBJS[@]}"

entry="$(riscv64-elf-nm "$OUT/isoshooter.elf" | awk '$3 == "_start" { print $1 }')"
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
n_m="$(riscv64-elf-objdump -d "$OUT/isoshooter.elf" |
      grep -cE "[[:space:]](mul|mulh|mulhsu|mulhu|div|divu|rem|remu)[[:space:]]" || true)"
echo "    $n_m multiply/divide instructions (hardware M extension)"

# -nostdlib means nothing can resolve these: a 64-bit divide or any floating
# point operation would become an undefined __divdi3 / __divsf3 &c.
undef="$(riscv64-elf-nm -u "$OUT/isoshooter.elf")"
if [[ -n "$undef" ]]; then
    echo "ERROR: unresolved symbols (no libgcc in this image):" >&2
    echo "$undef" >&2
    exit 1
fi
echo "    no undefined symbols"

echo "=== 5/5: extract the loadable bytes ==="
riscv64-elf-objcopy -O binary --only-section=.text "$OUT/isoshooter.elf" "$OUT/isoshooter.bin"

python3 - "$OUT" "$HEX" <<'PY'
import sys
from pathlib import Path

out, hexpath = Path(sys.argv[1]), Path(sys.argv[2])
data = (out / "isoshooter.bin").read_bytes()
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
