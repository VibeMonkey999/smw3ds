#!/usr/bin/env bash
# The C AddmusicK driver checked against the emulated SPC700, tick by tick (PC):
#
#   tools/amk-driver/verify.sh [HACK...]      (~10-30 s)
#
# Builds ppu_check with the 3DS build's sound flags and -DAMK_DRIVER_VERIFY (once; rebuilt
# when sources change) and runs each hack with --amk-driver verify: at every timer tick the
# C port's result is compared with the SPC700's from the same state (ARAM, DSP writes in
# order, ports) and differences are printed (smw_amk_driver.c, TickVerify). HACK: a survey
# name (<main>/.tools/hacks/survey/NAME/hack.dat, e.g. local-nsmb, 17441-quickie) or a
# .dat path. Default: one or two hacks of each known AMK version. RUNS="intro random"
# (default both), FRAMES=3000, SEED=7 (random input).
# Output: .tools/amk-driver-verify/NAME-RUN/log.txt; one summary line per run:
#   NAME RUN: ticks C / SPC700, verified, differed; and the first differences.
# With MODE=c instead: the C driver plays (no checking), with --time (x86 instructions per
# frame, as tools/amk-audio-check.sh measures) and out.wav; MODE=off: the SPC700 only.
# SNAP=DIR: also the APU's state every 1500 C ticks into DIR (tools/amk-driver/fuzz.sh starts
# from them; they hold the hack's data: keep them out of the repository).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
MAIN="$ROOT"
gd="$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir 2>/dev/null)" && MAIN="$(cd "$gd/.." && pwd)"
OUT="$ROOT/.tools/amk-driver-verify"
FRAMES="${FRAMES:-3000}"
RUNS="${RUNS:-intro random}"
MODE="${MODE:-verify}"
mkdir -p "$OUT/obj"
CF=(-O2 -fno-strict-aliasing -w -DPPU_PIXEL_RGBA8 -DRTL_APU_QUEUE_LOCK -DSMW_AMK -DDSP_VOICE_GAIN
    -DSMW_SPC_PLAYER_TOLERANT -DSMW_FIX_UPSTREAM_BUGS -DSMW_UBERASM -DSMW_LM_NEWER -DSMW_LM_OLD
    -DSMW_LM_HARDENING -DDSP_FAST -DAMK_DRIVER_VERIFY
    -I"$ROOT" -I"$ROOT/src" -I"$ROOT/src/platform/3ds" -I"$ROOT/src/platform/3ds/include")
objs=()
newest_h="$(ls -t "$ROOT"/src/*.h "$ROOT"/src/snes/*.h | head -1)"
for f in "$ROOT"/src/*.c "$ROOT"/src/snes/*.c "$ROOT"/smb1/*.c "$ROOT"/smbll/*.c "$ROOT/tools/ppu-check/ppu_check.c"; do
  case "$(basename "$f")" in main.c|config.c|opengl.c|glsl_shader.c) continue ;; esac
  o="$OUT/obj/$(basename "${f%.c}").o"
  objs+=("$o")
  if [ ! -f "$o" ] || [ "$f" -nt "$o" ] || [ "$newest_h" -nt "$o" ]; then
    cc -c "${CF[@]}" "$f" -o "$o" &
  fi
done
wait
cc -o "$OUT/ppu_check" "${objs[@]}" -lm
HACKS=("$@")
[ ${#HACKS[@]} -eq 0 ] && HACKS=(local-nsmb local-smb3levels 17441-quickie 14059-nsmw1 local-allday local-uncharted local-magdragons)
A=()
for f in $(seq 1200 120 2400); do A+=(--press "a:$f-$((f + 8))"); done
INTRO=(--press start:420-424 --press a:540-544 --press a:620-624 "${A[@]}" --press right:2600-2640
       --press a:2800-2808 --press right:2850-2999 --press b:2880-2895 --press b:2950-2965)
RANDOM_IN=(--random "${SEED:-7}":0 --random-menus)
names=()
for h in "${HACKS[@]}"; do
  case $h in *.dat) data=$h; n=$(basename "$(dirname "$h")") ;; *) data=$MAIN/.tools/hacks/survey/$h/hack.dat; n=$h ;; esac
  [ -f "$data" ] || { echo "(no $data: skipped)"; continue; }
  for r in $RUNS; do
    case $r in intro) in=("${INTRO[@]}") ;; random) in=("${RANDOM_IN[@]}") ;; esac
    d="$OUT/$n-$r"
    rm -rf "$d"; mkdir -p "$d/saves"
    names+=("$n-$r")
    snap=""
    [ -n "${SNAP:-}" ] && { mkdir -p "$SNAP"; snap="$(cd "$SNAP" && pwd)/$n-$r"; }
    (cd "$d" && AMK_DRV_SNAP="$snap" "$OUT/ppu_check" "$data" "$FRAMES" hashes.txt --time --wav out.wav --amk-driver "$MODE" "${in[@]}" \
       > log.txt 2>&1 || echo "$n-$r: ppu_check failed (see $d/log.txt)") &
  done
done
wait
for n in "${names[@]}"; do
  d="$OUT/$n"
  s="$(grep '^amk driver:' "$d/log.txt" || echo 'amk driver: no ticks (engine not recognised?)')"
  c="$(sed -n 's/^audio: .*, \([0-9]*\) x86.*/\1 x86\/frame/p' "$d/log.txt")"
  echo "$n: ${s#amk driver: } ($c)"
  grep '^AMK verify' "$d/log.txt" | head -"${SHOW:-6}" | sed 's/^/    /' || true
done
