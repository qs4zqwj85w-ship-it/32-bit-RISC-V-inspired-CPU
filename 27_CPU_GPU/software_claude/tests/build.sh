#!/usr/bin/env bash
# Build every GPU validation-suite application into its own loader image.
#
#   ./build.sh              # build all apps
#   ./build.sh gpu_blit_test
#
# Output: 27_CPU_GPU/software/tests/<app>/<app>.hex
# Intermediate files go to ${OUT} (defaults under $TMPDIR), so nothing else
# lands in the tree.
#
# Each image is linked at CPU 0x0008_0000, where 27_CPU_GPU/program_loader.sv
# writes the payload and where the BRAM stub (software/boot_stub.hex,
# `jal zero, 0x00080000`) jumps.  Same toolchain and same checks as
# 27_CPU_GPU/software/gpu_demo/build.sh.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SW="$(cd "$HERE/.." && pwd)"                      # 27_CPU_GPU/software (gpu.h)
OUTROOT="${OUT:-${TMPDIR:-/tmp}/gpu_tests_build}"

ALL_APPS="gpu_color_test gpu_shapes_test gpu_blit_test gpu_swap_test gpu_stress_test gpu_game_demo"
APPS="${*:-$ALL_APPS}"

for tool in riscv64-elf-gcc riscv64-elf-as riscv64-elf-objcopy \
            riscv64-elf-objdump riscv64-elf-nm python3; do
    command -v "$tool" >/dev/null 2>&1 || { echo "ERROR: missing $tool" >&2; exit 1; }
done

ARCH_I="-march=rv32i_zicsr -mabi=ilp32"
ARCH_IM="-march=rv32im_zicsr -mabi=ilp32"
# apps that test or use the multiply/divide unit (19_CPU has the M extension)
M_APPS="m_ext_test"
CFLAGS="-O1 -ffreestanding -fno-builtin -fno-pic -fno-pie -msmall-data-limit=0
        -fno-asynchronous-unwind-tables -fno-unwind-tables"

build_one() {
    local app="$1"
    local ARCH="$ARCH_I"
    [[ " $M_APPS " == *" $app "* ]] && ARCH="$ARCH_IM"
    local src="$HERE/$app/main.c"
    local out="$OUTROOT/$app"
    local hex="$HERE/$app/$app.hex"

    [[ -f "$src" ]] || { echo "ERROR: $src not found" >&2; return 1; }
    mkdir -p "$out"

    echo "==== $app ===="

    # shellcheck disable=SC2086
    riscv64-elf-gcc $ARCH $CFLAGS -I"$SW" -I"$HERE/common" -S "$src" -o "$out/main.s"
    riscv64-elf-as $ARCH -o "$out/main.o" "$out/main.s"
    # shellcheck disable=SC2086
    riscv64-elf-gcc $ARCH $CFLAGS -I"$SW" -I"$HERE/common" \
        -S "$HERE/common/testlib.c" -o "$out/testlib.s"
    riscv64-elf-as $ARCH -o "$out/testlib.o" "$out/testlib.s"
    riscv64-elf-as $ARCH -o "$out/start.o" "$HERE/common/start.S"

    riscv64-elf-gcc $ARCH -nostdlib -nostartfiles -fno-pic -fno-pie \
        -Wl,-T,"$HERE/common/link.ld" -Wl,--no-relax \
        -o "$out/$app.elf" "$out/start.o" "$out/testlib.o" "$out/main.o"

    local entry
    entry="$(riscv64-elf-nm "$out/$app.elf" | awk '$3 == "_start" { print $1 }')"
    [[ -n "$entry" ]] || { echo "ERROR: _start is not defined" >&2; return 1; }
    (( 16#$entry == 0x80000 )) || {
        echo "ERROR: _start is at 0x$entry, the loader base is 0x00080000" >&2
        return 1
    }

    if [[ " $M_APPS " != *" $app "* ]] && riscv64-elf-objdump -d "$out/$app.elf" |
            grep -qE '[[:space:]](mul|mulh|mulhsu|mulhu|div|divu|rem|remu)[[:space:]]'; then
        echo "ERROR: $app contains M-extension instructions (built rv32i_zicsr)" >&2
        return 1
    fi

    riscv64-elf-objcopy -O binary --only-section=.text "$out/$app.elf" "$out/$app.bin"

    python3 - "$out" "$hex" "$app" <<'PY'
import sys
from pathlib import Path

out, hexpath, app = Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3]
data = (out / f"{app}.bin").read_bytes()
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
for w in words:
    total = (total + int(w, 16)) & 0xFFFF_FFFF
print(f"    {hexpath.name}: {len(words)} words, {len(data)} bytes, "
      f"checksum 0x{total:08X} (limit {MAX} bytes)")
print(f"    first word {words[0]}")
PY
}

rc=0
for app in $APPS; do
    build_one "$app" || rc=1
done

if (( rc == 0 )); then
    echo "all images built"
else
    echo "one or more images FAILED" >&2
fi
exit $rc
