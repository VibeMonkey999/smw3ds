#!/usr/bin/env bash
# Checks the decode cache for a hack's own 65816 code (src/snes/cpu_decode.h) against the
# plain emulator (cpu_runOpcode); the development notes 2026-12-07 "decode once".
#
#   tools/cpu-decode/check.sh          (~2 min)
#
# 0. src/snes/cpu_decode_ops.h is what tools/cpu-decode/gen.py makes from cpu.c now.
# 1. fuzz: random ROM code and CPU states (every opcode, both widths, decimal mode, random
#    stop rules), each run decoded and then through cpu_runOpcode, compared (registers,
#    cycles, counters, every memory access in order). CPU_DC_CHECK build, no bus.
# 2. check: every converted survey hack (<main>/.tools/hacks/survey/*/hack.dat), FRAMES random
#    frames with SMW_CPU_CACHE_CHECK=1: every run of the hack's code both ways (the real I/O
#    once, replayed the second time), and RunCode's own checks asked before each
#    instruction a run ran past (smw_uberasm.c UberDcWouldAct).
# 3. same: the survey runner (the 3DS game flags), every hack with the cache and without
#    (SMW_CPU_CACHE=0): frame hashes, WRAM hashes (--ram-hash), stdout and stderr identical.
# FRAMES=N (default 12000), TRIALS=N (default 300000 per seed, 8 seeds), JOBS=N (default nproc).
# Results: .tools/cpu-decode/ (runs/<hack>/{check,on,off}).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
MAIN="$ROOT"
gd="$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir 2>/dev/null)" && MAIN="$(cd "$gd/.." && pwd)"
OUT="$ROOT/.tools/cpu-decode"
FRAMES="${FRAMES:-12000}"
TRIALS="${TRIALS:-300000}"
JOBS="${JOBS:-$(nproc)}"
mkdir -p "$OUT"

python3 -I "$ROOT/tools/cpu-decode/gen.py" --check
echo "building (check build, survey runner) ..."
OUT="$OUT/check-build" EXTRA_FLAGS=-DCPU_DC_CHECK "$ROOT/tools/hack-survey/build.sh" > "$OUT/build.txt"
"$ROOT/tools/hack-survey/build.sh" >> "$OUT/build.txt"
CB="$OUT/check-build"
cc -O2 -g -w -DCPU_DC_CHECK -DSMW_AMK -DSMW_UBERASM -DPPU_PIXEL_RGBA8 -I"$ROOT" -I"$ROOT/src" \
  -c "$ROOT/tools/cpu-decode/fuzz.c" -o "$CB/fuzz.o"
objcopy --redefine-sym main=ppu_check_main "$CB/obj/ppu_check.o" "$CB/ppu_check_nomain.o"  # (its stubs: Die, the assets)
cc -o "$CB/fuzz" "$CB/fuzz.o" "$CB/ppu_check_nomain.o" $(ls "$CB"/obj/*.o | grep -v '/ppu_check\.o$') -lm -lpthread

echo "1. fuzz ($TRIALS runs x 8 seeds) ..."
bad=0
for seed in 1 2 3 4 5 6 7 8; do
  "$CB/fuzz" "$TRIALS" "$seed" > "$OUT/fuzz.$seed.txt" 2>&1 &
done
wait
for seed in 1 2 3 4 5 6 7 8; do
  line="$(grep '^\[cpu cache check\] [0-9]' "$OUT/fuzz.$seed.txt" | tail -1 || true)"
  [ -n "$line" ] || line="crashed: $(tail -1 "$OUT/fuzz.$seed.txt")"
  echo "   seed $seed: ${line#\[cpu cache check\] }"
  echo "$line" | grep -q ': 0 differ' || { bad=1; grep -m5 -A2 'differs' "$OUT/fuzz.$seed.txt" | sed 's/^/     /' || true; }
done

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

echo "2. check mode (${#hacks[@]} hacks, $FRAMES frames) ..."
printf '%s\n' "${hacks[@]}" | xargs -P "$JOBS" -I{} bash -c "run1 {} check '$CB/runner' SMW_CPU_CACHE_CHECK=1"
runs=0; steps=0; diff=0; unchecked=0
for h in "${hacks[@]}"; do
  e="$OUT/runs/$h/check/err.txt"
  grep -q '^exit 0$' "$e" || { echo "   $h: $(tail -1 "$e")"; bad=1; }
  l="$(grep '^\[cpu cache check\] [0-9]' "$e" | tail -1 || true)"
  [ -n "$l" ] || continue
  read -r r s d u < <(echo "$l" | sed -E 's/.* ([0-9]+) runs, ([0-9]+) instructions compared: ([0-9]+) differ \(([0-9]+) not.*/\1 \2 \3 \4/')
  runs=$((runs + r)); steps=$((steps + s)); diff=$((diff + d)); unchecked=$((unchecked + u))
  [ "$d" = 0 ] || { echo "   $h: $d runs differ"; grep -m3 -A2 'differs' "$e" | sed 's/^/     /' || true; bad=1; }
done
echo "   $runs runs, $steps instructions compared: $diff differ ($unchecked runs not compared)"

echo "3. cache on vs off (${#hacks[@]} hacks, $FRAMES frames) ..."
R="$ROOT/.tools/hack-survey/runner"
printf '%s\n' "${hacks[@]}" | xargs -P "$JOBS" -I{} bash -c "run1 {} on '$R' X=1; run1 {} off '$R' SMW_CPU_CACHE=0"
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
