#!/usr/bin/env bash
# Checks the 3DS build's faster sound paths on PC: the same samples and the same APU state
# as upstream's code (the development notes, 2026-12-05).
#
#   tools/amk-audio-check.sh          (~1 min)
#
# 1. dsp_fuzz: the DSP's DSP_FAST path against upstream's dsp.c, random states and register
#    writes, every sample compared (output, DSP state, ARAM), with and without DSP_VOICE_GAIN.
# 2. ppu_check built twice with the 3DS build's sound flags: the reference with upstream's
#    APU loop (AMK_APU_REFERENCE: apu_cycle per cycle) and upstream's DSP, and the 3DS's
#    (spc_runApuBlock, DSP_FAST). Each runs AddmusicK hacks (the SPC700 + DSP) and the
#    unmodified game (the C sound player + DSP): the intro presses and random input.
#    The WAV files and the APU state after every frame (--apu-hash) must be identical.
#    (--amk-driver off: the SPC700 path; the C AddmusicK driver is checked by
#    tools/amk-driver/verify.sh and tools/amk-driver-check.sh.)
#    Also prints the audio cost per frame of both (x86 instructions; time is only a hint).
#
# AMK_HACKS="a.sfc b.dat ...": the hacks (default: nsmb and smb3levels from
# tools/assets-compile/make-test-hacks.sh and the web set, Quickie World's converted data
# from tools/hack-survey; missing ones are skipped). .sfc go through restool.py -f.
# EPISODES=N: dsp_fuzz episodes (default 1000). FRAMES=N: frames per run (default 3000).
# FAST_OPT=-Os (or -O3): the 3DS path's build at that optimization level (default -O2;
# the 3DS build has the SPC700 + DSP code at -O3, -O2 and -Os: apu_code_3ds.h).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MAIN="$ROOT"
gd="$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir 2>/dev/null)" && MAIN="$(cd "$gd/.." && pwd)"
OUT="$ROOT/.tools/amk-audio-check"
FRAMES="${FRAMES:-3000}"
mkdir -p "$OUT/data"
bad=0

# 1. DSP fuzz
RENAME=()
for f in init free reset cycle read write getSamples saveload; do RENAME+=("-Ddsp_$f=ref_dsp_$f"); done
for g in -DDSP_VOICE_GAIN -UDSP_VOICE_GAIN; do
  cc -O2 -w "$g" "${RENAME[@]}" -I"$ROOT/src" -c "$ROOT/src/snes/dsp.c" -o "$OUT/dsp_ref.o"
  cc -O2 -w "$g" -DDSP_FAST -I"$ROOT/src" -c "$ROOT/src/snes/dsp.c" -o "$OUT/dsp_fast.o"
  cc -O2 -w "$g" -I"$ROOT/src" "$ROOT/tools/amk-audio-check/dsp_fuzz.c" "$OUT/dsp_ref.o" "$OUT/dsp_fast.o" \
    -o "$OUT/dsp_fuzz"
  [ "$g" = -DDSP_VOICE_GAIN ] && echo -n "with DSP_VOICE_GAIN: " || echo -n "without DSP_VOICE_GAIN: "
  "$OUT/dsp_fuzz" "${EPISODES:-1000}" "$RANDOM" || bad=1
done

# 2. Game runs
SRCS=()
for f in "$ROOT"/src/*.c "$ROOT"/src/snes/*.c "$ROOT"/smb1/*.c "$ROOT"/smbll/*.c "$ROOT/tools/ppu-check/ppu_check.c"; do
  case "$(basename "$f")" in main.c|config.c|opengl.c|glsl_shader.c) continue ;; esac
  SRCS+=("$f")
done
CF=(-O2 -fno-strict-aliasing -w -DPPU_PIXEL_RGBA8 -DRTL_APU_QUEUE_LOCK -DSMW_AMK -DDSP_VOICE_GAIN
    -DSMW_SPC_PLAYER_TOLERANT -DSMW_FIX_UPSTREAM_BUGS -DSMW_UBERASM
    -I"$ROOT" -I"$ROOT/src" -I"$ROOT/src/platform/3ds" -I"$ROOT/src/platform/3ds/include")
build() {  # build NAME FLAGS...
  local name=$1; shift
  mkdir -p "$OUT/obj-$name"
  local objs=()
  for f in "${SRCS[@]}"; do
    local o="$OUT/obj-$name/$(basename "${f%.c}").o"
    objs+=("$o")
    cc -c "${CF[@]}" "$@" "$f" -o "$o" &
  done
  wait
  cc -o "$OUT/ppu_check_$name" "${objs[@]}" -lm
}
build ref -DAMK_APU_REFERENCE
build fast -DDSP_FAST ${FAST_OPT:+"$FAST_OPT"}

"$ROOT/tools/make-data.sh" --if-missing >/dev/null
DATAS=("usa=$ROOT/dist/romfs/smw_assets.dat")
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
        { echo "restool.py -f failed on $h (see $d/log.txt)"; bad=1; continue; }
    fi
    DATAS+=("$name=$d/smw_assets.dat")
  fi
done

A=()
for f in $(seq 1200 120 2400); do A+=(--press "a:$f-$((f + 8))"); done
INTRO=(--press start:420-424 --press a:540-544 --press a:620-624 "${A[@]}" --press right:2600-2640
       --press a:2800-2808 --press right:2850-2999 --press b:2880-2895 --press b:2950-2965)
RANDOM_IN=(--random 7:0 --random-menus)
run() {  # run BUILD DATA RUNNAME INPUT...
  local b=$1 data=$2 n=$3; shift 3
  local d="$OUT/runs/$n-$b"
  rm -rf "$d"; mkdir -p "$d/saves"
  (cd "$d" && "$OUT/ppu_check_$b" "$data" "$FRAMES" hashes.txt --time --apu-hash --wav out.wav --amk-driver off "$@" > log.txt 2>&1) ||
    echo "$n-$b: ppu_check failed (see $d/log.txt)"
}
for e in "${DATAS[@]}"; do
  for b in ref fast; do
    run "$b" "${e#*=}" "${e%%=*}-intro" "${INTRO[@]}" &
    run "$b" "${e#*=}" "${e%%=*}-random" "${RANDOM_IN[@]}" &
  done
done
wait
for e in "${DATAS[@]}"; do
  for s in intro random; do
    n="${e%%=*}-$s"
    r="$OUT/runs/$n-ref" f="$OUT/runs/$n-fast"
    cost() { sed -n 's/^audio: \([0-9.]*\) ms.*, \([0-9]*\) x86.*/\2 x86 instructions (\1 ms)/p' "$1/log.txt"; }
    if cmp -s "$r/out.wav" "$f/out.wav" && cmp -s "$r/hashes.txt" "$f/hashes.txt" && [ -s "$r/hashes.txt" ]; then
      echo "same: $n  audio per frame: $(cost "$r") -> $(cost "$f")"
    else
      echo "DIFFERENT: $n (WAV or APU state; $r, $f)"; bad=1
    fi
  done
done
exit $bad
