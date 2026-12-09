#!/usr/bin/env bash
# Checks DMA_FAST ($420B's DMA in one loop, src/snes/snes.c) against the per-cycle loop
# (dma_cycle); the development notes 2026-12-08 "NSMW1 on the Old 3DS".
#
#   tools/dma-fast/check.sh          (~1 min)
#
# 1. check: every converted survey hack (<main>/.tools/hacks/survey/*/hack.dat), FRAMES random
#    frames, a DMA_FAST_CHECK build: every DMA both ways from the same state, compared (WRAM,
#    the PPU with VRAM/CGRAM/OAM, the DMA unit, g_fail).
# 2. same: the survey runner (the 3DS game flags), every hack with DMA_FAST and without
#    (SMW_DMA_FAST=0): frame hashes, WRAM hashes (--ram-hash), stdout and stderr identical.
# FRAMES=N (default 12000), JOBS=N (default nproc). Results: .tools/dma-fast/runs/<hack>/{check,on,off}.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
MAIN="$ROOT"
gd="$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir 2>/dev/null)" && MAIN="$(cd "$gd/.." && pwd)"
OUT="$ROOT/.tools/dma-fast"
FRAMES="${FRAMES:-12000}"
JOBS="${JOBS:-$(nproc)}"
mkdir -p "$OUT"
echo "building (check build, survey runner) ..."
OUT="$OUT/check-build" EXTRA_FLAGS=-DDMA_FAST_CHECK "$ROOT/tools/hack-survey/build.sh" > "$OUT/build.txt"
"$ROOT/tools/hack-survey/build.sh" >> "$OUT/build.txt"

S="$MAIN/.tools/hacks/survey"
hacks=()
for d in "$S"/*/; do
  [ -f "$d/hack.dat" ] && python3 -I -c 'import json,sys; sys.exit(json.load(open(sys.argv[1])).get("convert", {}).get("exit") != 0)' \
    "$d/report.json" 2>/dev/null && hacks+=("$(basename "$d")")
done
[ ${#hacks[@]} -gt 0 ] || { echo "no converted survey hacks in $S"; exit 1; }
run1() {  # hack label runner [env...]
  local h=$1 label=$2 runner=$3; shift 3
  local rd="$OUT/runs/$h/$label"
  rm -rf "$rd"; mkdir -p "$rd/saves"
  (cd "$rd" && env "$@" timeout 900 "$runner" "$S/$h/hack.dat" "$FRAMES" hashes.txt --random 7:300 --random-menus \
     --trace 100,13bf,71 --ram-hash > out.txt 2> err.txt; echo "exit $?" >> err.txt)
}
export -f run1; export OUT S FRAMES
bad=0

echo "1. check mode (${#hacks[@]} hacks, $FRAMES frames) ..."
printf '%s\n' "${hacks[@]}" | xargs -P "$JOBS" -I{} bash -c "run1 {} check '$OUT/check-build/runner'"
runs=0; bytes=0; diff=0; skipped=0
for h in "${hacks[@]}"; do
  e="$OUT/runs/$h/check/err.txt"
  grep -q '^exit 0$' "$e" || { echo "   $h: $(tail -1 "$e")"; bad=1; }
  l="$(grep '^\[dma-fast-check\] [0-9]' "$e" | tail -1 || true)"
  [ -n "$l" ] || continue
  read -r r b d s < <(echo "$l" | sed -E 's/.* ([0-9]+) DMAs compared \(([0-9]+) bytes\), ([0-9]+) differ, ([0-9]+) not.*/\1 \2 \3 \4/')
  runs=$((runs + r)); bytes=$((bytes + b)); diff=$((diff + d)); skipped=$((skipped + s))
  [ "$d" = 0 ] || { echo "   $h: $d DMAs differ"; bad=1; }
done
echo "   $runs DMAs ($bytes bytes) compared: $diff differ ($skipped to the APU ports or from the B bus not compared)"

echo "2. DMA_FAST on vs off (${#hacks[@]} hacks, $FRAMES frames) ..."
R="$ROOT/.tools/hack-survey/runner"
printf '%s\n' "${hacks[@]}" | xargs -P "$JOBS" -I{} bash -c "run1 {} on '$R' X=1; run1 {} off '$R' SMW_DMA_FAST=0"
same=0
for h in "${hacks[@]}"; do
  ok=1
  for f in hashes.txt out.txt err.txt; do
    cmp -s "$OUT/runs/$h/on/$f" "$OUT/runs/$h/off/$f" || { ok=0; echo "   $h: $f differs"; }
  done
  [ $ok = 1 ] && same=$((same + 1)) || bad=1
done
echo "   $same of ${#hacks[@]} identical (frame and WRAM hashes, output)"
[ $bad = 0 ] && echo "all good" || { echo "DIFFERENCES"; exit 1; }
