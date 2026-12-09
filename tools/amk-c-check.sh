#!/usr/bin/env bash
# Checks AddmusicK's 65816 routines in C (src/smw_amk_c.c) against the hack's own code on
# upstream's 65816 emulation (the development notes, 2026-12-05).
#
#   tools/amk-c-check.sh          (~2 min)
#
# 1. ppu_check built with AMK_CHECK (and upstream's APU loop): every AddmusicK routine (the
#    power-on upload, the main loop routine each frame) runs twice from the same state, C
#    and emulated, and must leave the same WRAM (all 128 KiB), the same ports and $4200
#    state, and the SPC700 the same each time it jumps out of a receiver into the next one
#    or into the engine (ARAM, registers, DSP registers but the DSP's own ENVX/OUTX/ENDX,
#    ports, timer settings); the C path's result goes on. Random input from power-on
#    (SEEDS), and the intro presses then random input.
# 2. The 3DS build's flags, the intro run twice, C and emulated (SMW_AMK_EMULATED=1): the
#    picture and WRAM must be the same every frame (--ram-hash); prints the slowest game
#    frames (the song changes) of both and the audio per second of both (level, and how
#    alike the spectra are: the music starts at another SPC700 cycle, so the waves differ).
#
# AMK_HACKS="a.dat b.sfc ...": the hacks (default: every AddmusicK hack in tools/hack-survey's
# folders, <main>/.tools/hacks/survey/*/hack.dat). .sfc go through restool.py -f.
# FRAMES=N (default 8000), SEEDS="11 12", JOBS=N (default nproc).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MAIN="$ROOT"
gd="$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir 2>/dev/null)" && MAIN="$(cd "$gd/.." && pwd)"
OUT="$ROOT/.tools/amk-c-check"
FRAMES="${FRAMES:-8000}"
SEEDS="${SEEDS:-11 12}"
JOBS="${JOBS:-$(nproc)}"
mkdir -p "$OUT/data" "$OUT/runs"

SRCS=()
for f in "$ROOT"/src/*.c "$ROOT"/src/snes/*.c "$ROOT"/smb1/*.c "$ROOT"/smbll/*.c "$ROOT/tools/ppu-check/ppu_check.c"; do
  case "$(basename "$f")" in main.c|config.c|opengl.c|glsl_shader.c) continue ;; esac
  SRCS+=("$f")
done
# The 3DS build's game flags (tools/hack-survey/build.sh) and its sound flags.
CF=(-O2 -fno-strict-aliasing -w -DPPU_PIXEL_RGBA8 -DRTL_APU_QUEUE_LOCK -DSMW_SPECIAL_WORLD_LOOK_OPTION
    -DSMW_LUIGI -DSMW_LM_NEWER -DSMW_LM_OLD -DSMW_GLITCH_FIDELITY -DSMW_FIX_UPSTREAM_BUGS
    -DSMW_SPC_PLAYER_TOLERANT -DSMW_AMK -DSMW_UBERASM -DSMW_LM_HARDENING -DDSP_VOICE_GAIN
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
  cc -o "$OUT/ppu_check_$name" "${objs[@]}" -lm -lpthread
}
build check -DAMK_CHECK -DAMK_APU_REFERENCE
build fast -DDSP_FAST

# The hacks' data.
DATAS=()
if [ -n "${AMK_HACKS:-}" ]; then
  for h in $AMK_HACKS; do
    [ -f "$h" ] || { echo "(no $h: skipped)"; continue; }
    name="$(basename "$(dirname "$h")")-$(basename "${h%.*}")"
    if [ "${h##*.}" = dat ]; then
      DATAS+=("$name=$h")
    else
      d="$OUT/data/$name"
      if [ ! -f "$d/smw_assets.dat" ] || [ "$h" -nt "$d/smw_assets.dat" ]; then
        mkdir -p "$d"
        (cd "$d" && python3 "$ROOT/assets/restool.py" --rom "$h" -f > log.txt 2>&1) ||
          { echo "restool.py -f failed on $h (see $d/log.txt)"; continue; }
      fi
      DATAS+=("$name=$d/smw_assets.dat")
    fi
  done
else
  for h in "$MAIN"/.tools/hacks/survey/*/hack.dat; do
    [ -f "$h" ] || continue
    DATAS+=("$(basename "$(dirname "$h")")=$h")
  done
fi

A=()
for f in $(seq 1200 120 2400); do A+=(--press "a:$f-$((f + 8))"); done
INTRO=(--press start:420-424 --press a:540-544 --press a:620-624 "${A[@]}" --press right:2600-2640
       --press a:2800-2808 --press right:2850-2999 --random 5:3000)

# Which hacks are AddmusicK ones, and what runs in C.
AMK=()
for e in "${DATAS[@]}"; do
  d="$OUT/runs/${e%%=*}"
  mkdir -p "$d/saves"
  (cd "$d" && "$OUT/ppu_check_fast" "${e#*=}" 1 /dev/null > init.txt 2>&1) || true
  if grep -q "AddmusicK .* found" "$d/init.txt"; then
    AMK+=("$e")
    echo "${e%%=*}: $(grep -o 'its .* in C' "$d/init.txt" | head -1)"
  fi
done
[ ${#AMK[@]} -gt 0 ] || { echo "no AddmusicK hack found"; exit 1; }

# 1. C against emulated, routine by routine.
jobs_list() {
  for e in "${AMK[@]}"; do
    for s in $SEEDS; do echo "${e%%=*} ${e#*=} random$s --random $s:0 --random-menus"; done
    echo "${e%%=*} ${e#*=} intro ${INTRO[*]}"
  done
}
export OUT FRAMES
jobs_list | xargs -P "$JOBS" -L1 bash -c '
  name=$0 data=$1 run=$2; shift 2
  d="$OUT/runs/$name/check-$run"; rm -rf "$d"; mkdir -p "$d/saves"
  cd "$d" && "$OUT/ppu_check_check" "$data" "$FRAMES" hashes.txt "$@" > log.txt 2>&1 || echo "$name $run: ppu_check failed ($d/log.txt)"'
bad=0
for e in "${AMK[@]}"; do
  for f in "$OUT/runs/${e%%=*}"/check-*/log.txt; do
    r="$(grep -o 'amk-check: [0-9]* runs.*' "$f" || echo "no summary")"
    run="$(basename "$(dirname "$f")")"
    if echo "$r" | grep -q ' 0 different'; then
      echo "same: ${e%%=*} ${run#check-}: ${r#amk-check: }"
    else
      echo "DIFFERENT: ${e%%=*} ${run#check-}: ${r#amk-check: } ($f)"; bad=1
      grep 'amk-check: .*differ\|snapshots in C' "$f" | head -3
    fi
  done
done

# 2. Whole runs with the 3DS build's flags: C and emulated.
for e in "${AMK[@]}"; do
  for m in c e; do
    (d="$OUT/runs/${e%%=*}/full-$m"; rm -rf "$d"; mkdir -p "$d/saves"; cd "$d"
     [ $m = e ] && export SMW_AMK_EMULATED=1
     "$OUT/ppu_check_fast" "${e#*=}" 3000 hashes.txt --time --ram-hash --wav out.wav "${INTRO[@]:0:$((${#INTRO[@]} - 2))}" \
       > log.txt 2>&1 || echo "${e%%=*} full-$m: ppu_check failed") &
  done
done
wait
for e in "${AMK[@]}"; do
  d="$OUT/runs/${e%%=*}"
  slow() { sed -n 's/.*slowest game frames: \([0-9]* ([0-9.]* ms, [0-9.]* M\) x86.*/\1/p' "$1/log.txt"; }
  if cmp -s "$d/full-c/hashes.txt" "$d/full-e/hashes.txt"; then
    same="picture and WRAM the same in all 3000 frames"
  else
    same="DIFFERENT picture or WRAM from frame $(diff "$d/full-c/hashes.txt" "$d/full-e/hashes.txt" | sed -n 's/^< \([0-9]*\) .*/\1/p' | head -1)"; bad=1
  fi
  echo "${e%%=*}: $same; slowest frame $(slow "$d/full-e") -> $(slow "$d/full-c") x86 instructions)"
  python3 -I - "$d/full-e/out.wav" "$d/full-c/out.wav" <<'PY'
import sys, wave
import numpy as np
def load(p):
    w = wave.open(p)
    d = np.frombuffer(w.readframes(w.getnframes()), dtype=np.int16).reshape(-1, 2).astype(float)
    return d.sum(axis=1), w.getframerate()
e, sr = load(sys.argv[1]); c, _ = load(sys.argv[2])
edges = np.geomspace(60, 12000, 25)
def bands(x):  # log energy in 24 log-spaced bands of the second's spectrum
    s = np.abs(np.fft.rfft(x)) ** 2; f = np.fft.rfftfreq(len(x), 1 / sr)
    return np.log1p([s[(f >= lo) & (f < hi)].sum() for lo, hi in zip(edges[:-1], edges[1:])])
rms_e, rms_c, shapes = [], [], []
for s in range(len(e) // sr):
    a, b = e[s * sr:(s + 1) * sr], c[s * sr:(s + 1) * sr]
    ra, rb = np.sqrt((a * a).mean()), np.sqrt((b * b).mean())
    rms_e.append(int(ra)); rms_c.append(int(rb))
    if ra > 200 and rb > 200:
        shapes.append(np.corrcoef(bands(a), bands(b))[0, 1])
print("  audio rms per second, emulated:", " ".join(map(str, rms_e)))
print("  audio rms per second, C:       ", " ".join(map(str, rms_c)))
if shapes:
    print(f"  spectrum shape alike (correlation per second with sound): median {np.median(shapes):.3f}, "
          f"lowest {min(shapes):.3f}, {len(shapes)} seconds")
PY
done
exit $bad
