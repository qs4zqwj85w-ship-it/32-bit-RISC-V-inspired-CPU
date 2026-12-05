#!/usr/bin/env bash
# Build and run the host ray/map test for the wolf3d raycaster.
#
#   ./test.sh
#
# raycast.c has no MMIO and no GPU dependency, so the same file is compiled
# here with the host compiler (with floating point, which the RV32I image does
# not use) and checked against an independent double-precision ray marcher.
#
# Two passes: a plain -O2 build, then the same test under AddressSanitizer and
# UBSan.  The second pass is what catches an out-of-range table read or a
# signed overflow in the fixed-point helpers (it already found one past-the-end
# sine-table read, so it is worth keeping on).
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUT="${OUT:-${TMPDIR:-/tmp}/wolf3d_test}"
CC="${CC:-cc}"

mkdir -p "$OUT"

CFLAGS=(-std=c11 -O2 -Wall -Wextra -Wno-unused-parameter)

"$CC" "${CFLAGS[@]}" -o "$OUT/test_raycast" \
      "$HERE/test_raycast.c" "$HERE/raycast.c" -lm
"$OUT/test_raycast"

echo "--- second pass: address + undefined-behaviour sanitizers ---"
if "$CC" -std=c11 -O1 -g -fsanitize=address,undefined \
         -fno-sanitize-recover=undefined \
         -o "$OUT/test_raycast_san" \
         "$HERE/test_raycast.c" "$HERE/raycast.c" -lm 2>/dev/null; then
    ASAN_OPTIONS=detect_leaks=0 "$OUT/test_raycast_san"
else
    echo "note: sanitizers unavailable with $CC, pass skipped"
fi
