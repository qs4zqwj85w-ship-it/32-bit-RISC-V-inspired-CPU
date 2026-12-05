#!/usr/bin/env bash
# PC test of the wolf3d game: level data, input protocol, scripted
# screenshots, an autopilot playthrough and a fuzz run (see host_main.c).
#
#   ./run_host.sh [OUTDIR]      screenshots go to OUTDIR (default: $TMPDIR/wolf3d_host)
#
# Two passes: -O2, then the same under AddressSanitizer + UBSan.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC="$(cd "$HERE/.." && pwd)"
OUT="${1:-${TMPDIR:-/tmp}/wolf3d_host}"
CC="${CC:-cc}"
mkdir -p "$OUT" "$OUT/san"

FILES=("$HERE/host_main.c" "$HERE/host_draw.c"
       "$SRC/game.c" "$SRC/input.c" "$SRC/render.c" "$SRC/art.c" "$SRC/raycast.c")
WARN=(-std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)

"$CC" "${WARN[@]}" -O2 -o "$OUT/wolf3d_host" "${FILES[@]}" -lm
"$OUT/wolf3d_host" "$OUT"

echo "--- second pass: address + undefined-behaviour sanitizers ---"
"$CC" "${WARN[@]}" -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
      -o "$OUT/wolf3d_host_san" "${FILES[@]}" -lm
ASAN_OPTIONS=detect_leaks=0 "$OUT/wolf3d_host_san" "$OUT/san" >/dev/null 2>"$OUT/san.err" || {
    cat "$OUT/san.err"; echo "sanitizer pass FAILED"; exit 1; }
echo "sanitizer pass clean"
echo "screenshots: $OUT"
