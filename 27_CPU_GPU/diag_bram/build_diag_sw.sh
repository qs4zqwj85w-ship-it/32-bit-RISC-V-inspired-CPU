#!/usr/bin/env bash
# ============================================================================
#  build_diag_sw.sh -- build the BRAM-resident SDRAM read/write diagnostic
# ----------------------------------------------------------------------------
#  Produces 27_CPU_GPU/diag_bram/sdram_rw_diag.hex : a $readmemh word image for
#  the CPU's 4 KiB BRAM (cpu_gpu_top INIT_FILE), NOT a UART loader image.
#
#  Intermediate files (objects, map, disassembly, ELF) go to $OUT, which
#  defaults to a directory under $TMPDIR.  The only file written inside the
#  repository is the deliverable sdram_rw_diag.hex.
#
#  Nothing existing is modified: no shared build script is invoked, and no
#  existing firmware image is regenerated.
#
#  Usage:  ./27_CPU_GPU/diag_bram/build_diag_sw.sh
# ============================================================================
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$DIR/../.." && pwd)"
OUT="${OUT:-${TMPDIR:-/tmp}/cpu_gpu_diag_bram}"
HEX="$DIR/sdram_rw_diag.hex"

for tool in riscv64-elf-gcc riscv64-elf-as riscv64-elf-ld \
            riscv64-elf-objcopy riscv64-elf-nm riscv64-elf-objdump python3; do
    command -v "$tool" >/dev/null 2>&1 || { echo "ERROR: missing $tool" >&2; exit 1; }
done

mkdir -p "$OUT"
cd "$ROOT"

ARCH="-march=rv32i_zicsr -mabi=ilp32"
CFLAGS="$ARCH -Os -ffreestanding -fno-builtin -fno-pic -fno-pie \
        -msmall-data-limit=0 -fno-asynchronous-unwind-tables -fno-unwind-tables \
        -fno-stack-protector -Wall -Wextra"

echo "=== 1/5: compile ==="
riscv64-elf-gcc $CFLAGS -S "$DIR/sdram_rw_diag.c" -o "$OUT/diag.s"
riscv64-elf-as $ARCH -o "$OUT/diag.o" "$OUT/diag.s"
riscv64-elf-as $ARCH -o "$OUT/start.o" "$DIR/start.S"

echo "=== 2/5: link (link.ld asserts the BRAM budget) ==="
riscv64-elf-gcc $ARCH -nostdlib -nostartfiles -Wl,--no-relax \
    -Wl,-T,"$DIR/link.ld" -Wl,-Map="$OUT/diag.map" \
    -o "$OUT/diag.elf" "$OUT/start.o" "$OUT/diag.o"

echo "=== 3/5: verify no external symbols / no libgcc ==="
UNDEF="$(riscv64-elf-nm -u "$OUT/diag.elf" || true)"
if [[ -n "$UNDEF" ]]; then
    echo "ERROR: unresolved symbols (would need libc/libgcc, unavailable in BRAM):" >&2
    echo "$UNDEF" >&2
    exit 1
fi
echo "    no undefined symbols"

echo "=== 4/5: verify every allocated section is inside BRAM (0x0000..0x0FFF) ==="
BAD=0
while read -r addr name; do
    [[ -z "${addr:-}" ]] && continue
    val=$((16#$addr))
    if (( val >= 0x1000 )); then
        echo "    ERROR: section $name at 0x$addr is outside BRAM" >&2
        BAD=1
    fi
done < <(riscv64-elf-objdump -h "$OUT/diag.elf" \
         | awk '$2 ~ /^\./ && $2 != ".comment" && $3 ~ /^[0-9a-f]+$/ && $3+0 > 0 {print $4, $2}')
(( BAD == 0 )) || exit 1

BSS_END="$(riscv64-elf-nm "$OUT/diag.elf" | awk '$3=="__bss_end"{print $1}')"
TEXT_END="$(riscv64-elf-nm "$OUT/diag.elf" | awk '$3=="__text_end"{print $1}')"
echo "    __text_end = 0x$TEXT_END   __bss_end = 0x$BSS_END   (limit 0x00000f00)"

echo "=== 5/5: emit readmemh word image ==="
riscv64-elf-objcopy -O binary --only-section=.text "$OUT/diag.elf" "$OUT/diag.bin"
read -r WORDS < <(python3 - "$OUT" "$HEX" <<'PY'
import sys
from pathlib import Path
out, hexpath = Path(sys.argv[1]), Path(sys.argv[2])
data = (out / "diag.bin").read_bytes()
data += b"\x00" * ((-len(data)) % 4)
words = [f"{int.from_bytes(data[i:i+4], 'little'):08x}"
         for i in range(0, len(data), 4)]
hexpath.write_text("\n".join(words) + "\n")
print(len(words))
PY
)

echo
echo "    image : $HEX"
echo "    words : $WORDS  ($((WORDS * 4)) bytes of 4096 bytes of BRAM)"
echo "    free  : $((1024 - WORDS)) words for stack/.bss growth"
riscv64-elf-size "$OUT/diag.elf"
echo
echo "    Object files, map and disassembly: $OUT"
echo "    NOT a loader image: this hex is loaded through INIT_FILE only."
