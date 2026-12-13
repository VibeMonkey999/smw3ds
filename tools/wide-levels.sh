#!/usr/bin/env bash
# Widescreen survey on PC: enters each level with tools/wide-pc.sh's build and puts two
# frames of each (the start; after ~9 seconds of running right and jumping) on contact
# sheets, half size, 30 levels a sheet, in .tools/wide-levels/sheet_NN.png.
#
#   tools/wide-levels.sh                       # every level and sublevel number in use
#   LEVELS="0x105 0x1C9" tools/wide-levels.sh
#   FRAMES="1960 2500" JOBS=12 tools/wide-levels.sh
#   TALL=0 LEVELS_DIR=/tmp/l224 tools/wide-levels.sh   # the 224-line picture (tools/wide-pc.sh)
#
# Level numbers as in Lunar Magic (--level of tools/ppu-check/ppu_check.c).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${LEVELS_DIR:-$ROOT/.tools/wide-levels}"  # LEVELS_DIR=...: another output directory
JOBS=${JOBS:-$(( $(nproc) - 2 ))}
read -r F1 F2 <<< "${FRAMES:-1960 2500}"
if [ -z "${LEVELS:-}" ]; then
  LEVELS=""
  for r in "0x001 0x024" "0x0C0 0x0FF" "0x101 0x13B" "0x1C0 0x1FF"; do
    set -- $r
    for n in $(seq $(($1)) $(($2))); do LEVELS+=" $(printf '0x%03X' "$n")"; done
  done
fi
"$ROOT/tools/wide-pc.sh"  # build
rm -rf "$OUT"; mkdir -p "$OUT"
run() {
  local lv=$1 presses=()
  for f in $(seq 2000 60 "$F2"); do presses+=(--press "b:$f-$((f + 30))"); done
  OUT_DIR="$OUT/$lv" NO_BUILD=1 PLAY=1 "$ROOT/tools/wide-pc.sh" $((F2 + 1)) --level "$lv" \
    --press "right:2000-$F2" --press "y:2000-$F2" "${presses[@]}" --dump "$F1,$F2" > "$OUT/$lv.log" 2>&1 || true
}
export -f run; export ROOT OUT F1 F2
printf '%s\n' $LEVELS | xargs -P "$JOBS" -I{} bash -c 'run {}'
python3 - "$OUT" $LEVELS <<'PY'
import sys, os, glob
from PIL import Image, ImageDraw
out, levels = sys.argv[1], sys.argv[2:]
cols, rows, w = 3, 10, 200
first = sorted(glob.glob("%s/*/frame_*.png" % out))
h = Image.open(first[0]).size[1] // 2 if first else 112  # half size: 120 (tall), 112 (TALL=0)
for s in range(0, len(levels), cols * rows):
    part = levels[s:s + cols * rows]
    sheet = Image.new('RGB', (cols * (2 * w + 6), ((len(part) + cols - 1) // cols) * (h + 12)), (60, 60, 60))
    d = ImageDraw.Draw(sheet)
    for i, lv in enumerate(part):
        x, y = (i % cols) * (2 * w + 6), (i // cols) * (h + 12)
        d.text((x + 2, y), lv, fill=(255, 255, 0))
        for j, f in enumerate(sorted(glob.glob('%s/%s/frame_*.png' % (out, lv)))[:2]):
            sheet.paste(Image.open(f).convert('RGB').resize((w, h)), (x + j * (w + 2), y + 11))
    sheet.save('%s/sheet_%02d.png' % (out, s // (cols * rows)))
print(len(levels), 'levels ->', out)
PY
