#!/usr/bin/env bash
# Checks the SPC700 decode cache (src/snes/spc_decode.h) against the plain emulator, and the
# 3DS's SPC700 paths against upstream's; the development notes 2026-12-07 "Decode once: the SPC700".
#
#   tools/spc-decode/check.sh          (~10 min)
#
# 0. src/snes/spc_decode_ops.h is what tools/spc-decode/gen.py makes from spc.c now.
# 1. fuzz: random ARAM code and APU states (idle loops of both shapes, code that writes over
#    itself, the echo buffer over code, the IPL ROM switched, stop addresses, uploads from
#    outside), each run decoded (half of them with the per-instruction check, SPC_DC_CHECK)
#    and on a second APU with the plain loop, and without a stop address on a third through
#    upstream's apu_cycle loop: registers, ARAM, timers, ports, DSP state, cycles compared.
# 2. check mode: the older AddMusic hacks and the AddmusicK ones the C driver doesn't know
#    (HACKS below), FRAMES frames each, intro presses and random input, SMW_SPC_CACHE_CHECK=1:
#    every decoded instruction run again through spc_runOpcode and compared.
# 3. tools/amk-driver-check.sh, the cache off (A) vs on (B): every DSP write and the WAV,
#    STRICT (the same hacks and the AddmusicK ones it checks by default).
# 4. tools/amk-driver-check.sh, upstream's apu_cycle loop (A) vs the 3DS's spc_runApuBlock
#    (B), both with DSP_FAST and the SPC700 alone (--amk-driver off; the C driver against
#    upstream's loop differs in one second of smb3levels' random run at 60 dB, on main as
#    well): the idle loops skipped and the cache, against no skipping and no cache.
# 5. tools/amk-audio-check.sh (APU state every frame, WAV: the 3DS's paths vs upstream's),
#    tools/amk-c-check.sh (AddmusicK's 65816 routines in C), tools/amk-driver/verify.sh (the
#    C driver tick by tick): unchanged, all same.
# FRAMES=N (default 3000), TRIALS=N (fuzz, default 40000 per seed, 8 seeds), JOBS=N.
# SKIP="4 5": leave steps out. Results: .tools/spc-decode/.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
MAIN="$ROOT"
gd="$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir 2>/dev/null)" && MAIN="$(cd "$gd/.." && pwd)"
OUT="$ROOT/.tools/spc-decode"
FRAMES="${FRAMES:-3000}"
TRIALS="${TRIALS:-40000}"
JOBS="${JOBS:-$(nproc)}"
SKIP=" ${SKIP:-} "
S="$MAIN/.tools/hacks/survey"
# The 9 older AddMusic hacks (their engine on the emulated SPC700) and the 4 AddmusicK
# builds the C driver doesn't know.
OLDER="10412-windows 12810-testsmc 15587-avsmw 5258-msq 5420-smwcp1 6255-drmario 7011-srp2 16060-kaizo3 10042-primal"
UNKNOWN_AMK="30718-smwcp2 9541-srp1 28693-7statues 29091-avventure"
HACKS=()
for h in $OLDER $UNKNOWN_AMK; do
  [ -f "$S/$h/hack.dat" ] && HACKS+=("$S/$h/hack.dat") || echo "(no $S/$h/hack.dat: skipped)"
done
DEFAULT_AMK="$MAIN/.tools/hacks/nsmb.sfc $MAIN/.tools/hacks/web/smb3levels.sfc $S/17441-quickie/hack.dat"
mkdir -p "$OUT"
bad=0
t0=$SECONDS
step() { case "$SKIP" in *" $1 "*) return 1 ;; esac; echo "$1. $2"; }

python3 -I "$ROOT/tools/spc-decode/gen.py" --check || exit 1

if step 1 "fuzz ($TRIALS trials x 8 seeds) ..."; then
  FL=(-O2 -w -DSMW_AMK -DDSP_FAST -DSPC_DC_CHECK -I"$ROOT" -I"$ROOT/src")
  mkdir -p "$OUT/fuzz"
  for f in spc apu dsp; do cc "${FL[@]}" -c "$ROOT/src/snes/$f.c" -o "$OUT/fuzz/$f.o" & done
  cc "${FL[@]}" -c "$ROOT/tools/spc-decode/fuzz.c" -o "$OUT/fuzz/fuzz.o" & wait
  cc -o "$OUT/fuzz/fuzz" "$OUT/fuzz/"{fuzz,spc,apu,dsp}.o -lm
  for seed in 1 2 3 4 5 6 7 8; do "$OUT/fuzz/fuzz" "$TRIALS" "$seed" > "$OUT/fuzz/$seed.txt" 2>&1 & done
  wait || true
  for seed in 1 2 3 4 5 6 7 8; do
    f="$(grep '^\[spc fuzz\]' "$OUT/fuzz/$seed.txt" || echo "crashed: $(tail -1 "$OUT/fuzz/$seed.txt")")"
    c="$(grep '^\[spc cache check\] [0-9]' "$OUT/fuzz/$seed.txt" | tail -1 || true)"
    echo "   seed $seed: ${f#\[spc fuzz\] }; check: ${c#\[spc cache check\] }"
    echo "$f" | grep -q ': 0 differ, [0-9]* also with apu_cycle: 0 differ' && echo "$c" | grep -q ': 0 differ' ||
      { bad=1; grep -m5 'differs\|ran past\|missed' "$OUT/fuzz/$seed.txt" | sed 's/^/     /' || true; }
  done
fi

BUILD() {  # name flags...: ppu_check with the 3DS build's sound flags (as amk-driver-check.sh)
  local name=$1; shift
  local o="$OUT/build-$name"; rm -rf "$o"; mkdir -p "$o"
  local objs=() pids=()
  for f in "$ROOT"/src/*.c "$ROOT"/src/snes/*.c "$ROOT"/smb1/*.c "$ROOT"/smbll/*.c "$ROOT/tools/ppu-check/ppu_check.c"; do
    case "$(basename "$f")" in main.c|config.c|opengl.c|glsl_shader.c) continue ;; esac
    objs+=("$o/$(basename "${f%.c}").o")
    cc -c -O2 -fno-strict-aliasing -w -DPPU_PIXEL_RGBA8 -DRTL_APU_QUEUE_LOCK -DSMW_AMK -DDSP_VOICE_GAIN -DSMW_SPC_PLAYER_TOLERANT \
      -DSMW_FIX_UPSTREAM_BUGS -DSMW_UBERASM -DSMW_LM_NEWER -DSMW_LM_OLD -DSMW_LM_HARDENING -DDSP_FAST "$@" \
      -I"$ROOT" -I"$ROOT/src" -I"$ROOT/src/platform/3ds" -I"$ROOT/src/platform/3ds/include" "$f" -o "${objs[-1]}" & pids+=($!)
  done
  for p in "${pids[@]}"; do wait "$p"; done
  cc -o "$o/ppu_check" "${objs[@]}" -lm
}

if step 2 "check mode (${#HACKS[@]} hacks x intro/random, $FRAMES frames) ..."; then
  BUILD check -DSPC_DC_CHECK
  A=(); for f in $(seq 1200 120 2400); do A+=(--press "a:$f-$((f + 8))"); done
  INTRO=(--press start:420-424 --press a:540-544 --press a:620-624 "${A[@]}" --press right:2600-2640
         --press a:2800-2808 --press right:2850-2999 --press b:2880-2895 --press b:2950-2965)
  run1() {  # hack.dat mode
    local h=$1 m=$2 d; d="$OUT/check/$(basename "$(dirname "$h")")-$m"
    rm -rf "$d"; mkdir -p "$d/saves"
    if [ "$m" = intro ]; then set -- "${INTRO[@]}"; else set -- --random 7:0 --random-menus; fi
    (cd "$d" && SMW_SPC_CACHE_CHECK=1 timeout 900 "$OUT/build-check/ppu_check" "$h" "$FRAMES" hashes.txt "$@" \
       > log.txt 2> err.txt; echo "exit $?" >> err.txt)
  }
  pids=()
  for h in "${HACKS[@]}"; do
    for m in intro random; do
      run1 "$h" "$m" & pids+=($!)
      [ ${#pids[@]} -ge "$JOBS" ] && { wait "${pids[0]}"; pids=("${pids[@]:1}"); }
    done
  done
  wait || true
  n=0; ndiff=0
  for e in "$OUT"/check/*/err.txt; do
    l="$(grep '^\[spc cache check\] [0-9]' "$e" | tail -1 || true)"
    grep -q '^exit 0$' "$e" || { echo "   $(basename "$(dirname "$e")"): $(tail -1 "$e")"; bad=1; }
    [ -n "$l" ] || { echo "   $(basename "$(dirname "$e")"): no check summary"; bad=1; continue; }
    read -r s d < <(echo "$l" | sed -E 's/.* ([0-9]+) instructions compared: ([0-9]+) differ.*/\1 \2/')
    n=$((n + s)); ndiff=$((ndiff + d))
    [ "$d" = 0 ] && ! grep -q 'missed write\|ran past\|went here' "$e" ||
      { bad=1; echo "   $(basename "$(dirname "$e")"):"; grep -m3 '\$' "$e" | sed 's/^/     /'; }
  done
  echo "   $n instructions compared: $ndiff differ"
fi

if step 3 "amk-driver-check: the cache off (A) vs on (B) ..."; then
  AMK_HACKS="${HACKS[*]} $DEFAULT_AMK" A_FLAGS="-DDSP_FAST -DSPC_DECODE_CACHE_OFF" B_FLAGS="-DDSP_FAST" STRICT=1 FRAMES="$FRAMES" \
    "$ROOT/tools/amk-driver-check.sh" > "$OUT/driver-off-on.txt" 2>&1 || bad=1
  grep -c '^SUMMARY\|identical' "$OUT/driver-off-on.txt" > /dev/null || true
  grep -E 'identical|differ|SUMMARY|STRICT|failed' "$OUT/driver-off-on.txt" | grep -v '^    audio' | sed 's/^/   /' | tail -40
fi

if step 4 "amk-driver-check: upstream's apu_cycle loop (A) vs the 3DS's paths (B, SPC700 alone), DSP_FAST both ..."; then
  AMK_HACKS="${HACKS[*]} $DEFAULT_AMK" A_FLAGS="-DAMK_APU_REFERENCE -DDSP_FAST" B_FLAGS="-DDSP_FAST" B_ARGS="--amk-driver off" STRICT=1 \
    FRAMES="$FRAMES" "$ROOT/tools/amk-driver-check.sh" > "$OUT/driver-ref.txt" 2>&1 || bad=1
  grep -E 'identical|differ|SUMMARY|STRICT|failed' "$OUT/driver-ref.txt" | grep -v '^    audio' | sed 's/^/   /' | tail -40
fi

if step 5 "amk-audio-check, amk-c-check, amk-driver/verify ..."; then
  "$ROOT/tools/amk-audio-check.sh" > "$OUT/audio-check.txt" 2>&1 || bad=1
  tail -3 "$OUT/audio-check.txt" | sed 's/^/   amk-audio-check: /'
  "$ROOT/tools/amk-c-check.sh" > "$OUT/c-check.txt" 2>&1 || bad=1
  tail -2 "$OUT/c-check.txt" | sed 's/^/   amk-c-check: /'
  "$ROOT/tools/amk-driver/verify.sh" > "$OUT/verify.txt" 2>&1 || bad=1
  tail -3 "$OUT/verify.txt" | sed 's/^/   amk-driver\/verify: /'
fi
echo "($((SECONDS - t0)) s)"
[ $bad = 0 ] && echo "all good" || { echo "DIFFERENCES (see $OUT)"; exit 1; }
