#!/usr/bin/env bash
# Compares two sound paths of AddmusicK hacks on PC, by what they write to the DSP and by
# the audio: e.g. the emulated SPC700 running AMK's driver against a C port of the driver.
#
#   tools/amk-driver-check.sh          (~1-2 min: two builds, 6 runs of 3,000 frames at once)
#
# ppu_check (tools/ppu-check/ppu_check.c) is built twice with the 3DS build's sound flags
# (as tools/amk-audio-check.sh) and -DDSP_WRITE_LOG; build A gets $A_FLAGS, build B $B_FLAGS.
# Each runs every hack twice (the intro presses, and random input from power-on), the A
# runs with $A_ARGS and the B runs with $B_ARGS added, writing --dsp-log (every DSP register
# write with its sample position) and --wav. tools/amk-audio-check/dsplog_cmp.py then
# compares each A/B pair: writes matched per register, their sample shift, audio per second.
#
# A_FLAGS (default -DAMK_APU_REFERENCE: upstream's apu_cycle loop), B_FLAGS (default
# -DDSP_FAST: the 3DS's spc_runApuBlock + fast DSP), A_ARGS / B_ARGS: extra ppu_check
# arguments (default none). With the defaults both sides must come out identical.
# AMK_HACKS="a.sfc b.dat ...": the hacks (default as tools/amk-audio-check.sh: nsmb,
# smb3levels, Quickie World; missing ones are skipped). FRAMES=N (default 3000).
# RUNS="intro random" (default both). CMP_ARGS: extra dsplog_cmp.py arguments (e.g.
# --skip-in-frame: leave out writes made while the 65816 frame ran, such as a song upload).
# STRICT=1: any difference fails (exit 1); otherwise only build or run failures do.
# Output: .tools/amk-driver-check/runs/NAME-{a,b}/ (dsp.log, out.wav, log.txt) and
# .tools/amk-driver-check/report-NAME.txt (dsplog_cmp.py's full report).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MAIN="$ROOT"
gd="$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir 2>/dev/null)" && MAIN="$(cd "$gd/.." && pwd)"
OUT="$ROOT/.tools/amk-driver-check"
FRAMES="${FRAMES:-3000}"
A_FLAGS="${A_FLAGS--DAMK_APU_REFERENCE}"
B_FLAGS="${B_FLAGS--DDSP_FAST}"
A_ARGS="${A_ARGS:-}"
B_ARGS="${B_ARGS:-}"
RUNS="${RUNS:-intro random}"
mkdir -p "$OUT/data"
t_start=$SECONDS
bad=0

SRCS=()
for f in "$ROOT"/src/*.c "$ROOT"/src/snes/*.c "$ROOT"/smb1/*.c "$ROOT"/smbll/*.c "$ROOT/tools/ppu-check/ppu_check.c"; do
  case "$(basename "$f")" in main.c|config.c|opengl.c|glsl_shader.c) continue ;; esac
  SRCS+=("$f")
done
CF=(-O2 -fno-strict-aliasing -w -DPPU_PIXEL_RGBA8 -DRTL_APU_QUEUE_LOCK -DSMW_AMK -DDSP_VOICE_GAIN
    -DSMW_SPC_PLAYER_TOLERANT -DSMW_FIX_UPSTREAM_BUGS -DSMW_UBERASM -DSMW_LM_NEWER -DSMW_LM_OLD -DSMW_LM_HARDENING -DDSP_WRITE_LOG
    -I"$ROOT" -I"$ROOT/src" -I"$ROOT/src/platform/3ds" -I"$ROOT/src/platform/3ds/include")
build() {  # build NAME FLAGS...
  local name=$1; shift
  rm -rf "$OUT/obj-$name"; mkdir -p "$OUT/obj-$name"
  local objs=() pids=()
  for f in "${SRCS[@]}"; do
    local o="$OUT/obj-$name/$(basename "${f%.c}").o"
    objs+=("$o")
    cc -c "${CF[@]}" "$@" "$f" -o "$o" & pids+=($!)
  done
  local ok=0
  for p in "${pids[@]}"; do wait "$p" || ok=1; done
  [ $ok = 0 ] && cc -o "$OUT/ppu_check_$name" "${objs[@]}" -lm
}
# shellcheck disable=SC2086
build a $A_FLAGS & pa=$!
# shellcheck disable=SC2086
build b $B_FLAGS & pb=$!
wait $pa || { echo "build A ($A_FLAGS) failed"; exit 2; }
wait $pb || { echo "build B ($B_FLAGS) failed"; exit 2; }

DATAS=()
HACKS="${AMK_HACKS:-$MAIN/.tools/hacks/nsmb.sfc $MAIN/.tools/hacks/web/smb3levels.sfc $MAIN/.tools/hacks/survey/17441-quickie/hack.dat}"
for h in $HACKS; do
  [ -f "$h" ] || { echo "(no $h: skipped)"; continue; }
  name="$(basename "$(dirname "$h")")-$(basename "${h%.*}")"
  if [ "${h##*.}" = dat ]; then
    DATAS+=("$name=$h")
  else
    d="$OUT/data/$name"
    if [ ! -f "$d/smw_assets.dat" ] || [ "$h" -nt "$d/smw_assets.dat" ]; then
      mkdir -p "$d"
      (cd "$d" && python3 "$ROOT/assets/restool.py" --rom "$h" -f > log.txt 2>&1) ||
        { echo "restool.py -f failed on $h (see $d/log.txt)"; bad=2; continue; }
    fi
    DATAS+=("$name=$d/smw_assets.dat")
  fi
done
[ ${#DATAS[@]} -gt 0 ] || { echo "no hacks found"; exit 2; }

A=()
for f in $(seq 1200 120 2400); do A+=(--press "a:$f-$((f + 8))"); done
INTRO=(--press start:420-424 --press a:540-544 --press a:620-624 "${A[@]}" --press right:2600-2640
       --press a:2800-2808 --press right:2850-2999 --press b:2880-2895 --press b:2950-2965)
RANDOM_IN=(--random 7:0 --random-menus)
run() {  # run SIDE DATA RUNNAME INPUT...
  local s=$1 data=$2 n=$3; shift 3
  local d="$OUT/runs/$n-$s" extra
  [ "$s" = a ] && extra="$A_ARGS" || extra="$B_ARGS"
  rm -rf "$d"; mkdir -p "$d/saves"
  # shellcheck disable=SC2086
  (cd "$d" && "$OUT/ppu_check_$s" "$data" "$FRAMES" hashes.txt --time --wav out.wav --dsp-log dsp.log \
     "$@" $extra > log.txt 2>&1) || { echo "$n-$s: ppu_check failed (see $d/log.txt)"; return 1; }
}
pids=()
for e in "${DATAS[@]}"; do
  for s in a b; do
    for r in $RUNS; do
      case $r in intro) in=("${INTRO[@]}") ;; random) in=("${RANDOM_IN[@]}") ;; *) echo "bad RUNS entry $r"; exit 2 ;; esac
      run "$s" "${e#*=}" "${e%%=*}-$r" "${in[@]}" & pids+=($!)
    done
  done
done
for p in "${pids[@]}"; do wait "$p" || bad=2; done
[ $bad = 0 ] || exit $bad

echo "A: ${A_FLAGS:-(no flags)} ${A_ARGS}  B: ${B_FLAGS:-(no flags)} ${B_ARGS}  ($FRAMES frames)"
pids=()
for e in "${DATAS[@]}"; do
  for r in $RUNS; do
    n="${e%%=*}-$r"
    # shellcheck disable=SC2086
    python3 "$ROOT/tools/amk-audio-check/dsplog_cmp.py" "$OUT/runs/$n-a/dsp.log" "$OUT/runs/$n-b/dsp.log" \
      --wav "$OUT/runs/$n-a/out.wav" "$OUT/runs/$n-b/out.wav" --label "$n" ${CMP_ARGS:-} \
      > "$OUT/report-$n.txt" 2>&1 & pids+=($!)
  done
done
differ=0
for p in "${pids[@]}"; do
  wait "$p" && rc=0 || rc=$?
  [ $rc = 1 ] && differ=1
  [ $rc -gt 1 ] && bad=2
done
for e in "${DATAS[@]}"; do
  for r in $RUNS; do
    n="${e%%=*}-$r"
    cost() { sed -n 's/^audio: \([0-9.]*\) ms.*, \([0-9]*\) x86.*/\2 insns (\1 ms)/p' "$1/log.txt"; }
    line="$(grep '^SUMMARY: ' "$OUT/report-$n.txt" | sed 's/^SUMMARY: //')" ||
      { echo "$n: dsplog_cmp.py failed (see $OUT/report-$n.txt)"; bad=2; continue; }
    echo "$line"
    echo "    audio per frame: A $(cost "$OUT/runs/$n-a") / B $(cost "$OUT/runs/$n-b"); report: $OUT/report-$n.txt"
  done
done
echo "($((SECONDS - t_start)) s)"
[ $bad != 0 ] && exit $bad
[ "${STRICT:-0}" = 1 ] && [ $differ = 1 ] && { echo "STRICT=1: differences"; exit 1; }
exit 0
