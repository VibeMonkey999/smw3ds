#!/usr/bin/env bash
# Random-input fuzzing in upstream's compare mode (PC): the ROM's own code runs next to
# the C code and RAM, VRAM, OAM and palettes are compared after every frame (same runner
# as tools/glitch-check.sh, built with the 3DS build's game-logic flags). Each run plays
# into Yoshi's Island 1, which --level redirects to LEVEL, and from frame 3600 on plays
# random input (--random in tools/ppu-check/ppu_check.c; Mario walks back in after dying).
#
#   tools/fuzz-check.sh SETUP... [SEEDS]      SETUP = LEVEL:POWERUP:YOSHI, SEEDS = FROM-TO
#   tools/fuzz-check.sh 0x11B:1:04 0x102:2:06 7000-7047
#   tools/fuzz-check.sh all 7000-7003         every overworld level × 4 setups
#   FRAMES=30000 JOBS=8 PLAIN=1 ...           frames per run, parallel runs, without flags
#
# POWERUP: 0 small, 1 big, 2 cape, 3 fire (forced inside levels). YOSHI: color for
# $13C7 (04 yellow, 06 blue, 08 red, 0A green) or "none". Prints one line per run with
# mismatching frames; logs (mismatch details) in .tools/fuzz-check/logs/. A run that
# mismatches can be traced again with the runner by hand (command at the top of its log).
# Needs the USA ROM (found in roms/ by its SHA-1, or ROM=path).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MAIN="$ROOT"  # without git (e.g. a downloaded archive): this folder
gd="$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir 2>/dev/null)" && MAIN="$(cd "$gd/.." && pwd)"
ROM="${ROM:-$("$ROOT/tools/make-data.sh" --find-rom)}"
[ -f "$ROM" ] || { echo "error: no Super Mario World (USA) ROM in roms/ (or set ROM=path)" >&2; exit 1; }
OUT="$ROOT/.tools/fuzz-check"
FRAMES="${FRAMES:-30000}"
NAME=fixes
FLAGS=(-DSMW_GLITCH_FIDELITY -DSMW_FIX_UPSTREAM_BUGS)
[ "${PLAIN:-0}" = 1 ] && NAME=plain FLAGS=()

if [ "${1:-}" = --run ]; then  # one run (internal, called in parallel below)
  IFS=: read -r level powerup yoshi <<< "$2"
  seed=$3
  log="$OUT/logs/$NAME-$level-$powerup-$yoshi-$seed.txt"
  work="$OUT/work/$NAME-$level-$powerup-$yoshi-$seed"
  mkdir -p "$work/saves"
  args=(--press start:420-424 --press a:540-544 --press a:620-624)
  for f in $(seq 1200 120 2400); do args+=(--press "a:$f-$((f + 8))"); done
  # Out of Yoshi's House (frame ~3200), left to YI1, in (~3600).
  args+=(--press right:2600-2640 --press a:2800-2808 --press right:3010-3200
         --press left:3300-3306 --press a:3500-3506
         --level "$level" --powerup "$powerup" --random "$seed:3600")
  [ "$yoshi" != none ] && args+=(--poke "3300:dc1=$yoshi" --poke "3300:dba=$yoshi" --poke "3300:13c7=$yoshi")
  echo "# $OUT/runner_$NAME $OUT/smw_assets.dat $FRAMES /dev/null --rom ROM ${args[*]}" > "$log"
  (cd "$work" && "$OUT/runner_$NAME" "$OUT/smw_assets.dat" "$FRAMES" /dev/null --rom "$ROM" \
     "${args[@]}" >> "$log" 2>&1) || true
  rm -rf "$work"
  n=$(grep -c 'Verify failure' "$log" || true)
  first=$(grep -m1 -o '^@[0-9]*' "$log" || true)
  printf '%-6s %s %-4s %5d  %4d mismatching frames %s\n' "$level" "$powerup" "$yoshi" "$seed" "$n" \
    "${first:+(first at frame ${first#@})}"
  exit 0
fi

setups=() seeds=7000-7003
for a in "$@"; do
  case "$a" in
    all) for l in $(seq 0 36) $(seq 257 315); do
           for s in 0:none 1:04 2:06 3:none; do setups+=("$(printf '0x%03X' "$l"):$s"); done
         done ;;
    *:*:*) setups+=("$a") ;;
    *-*) seeds="$a" ;;
    *) echo "bad argument: $a (LEVEL:POWERUP:YOSHI, all, or FROM-TO)" >&2; exit 2 ;;
  esac
done
[ ${#setups[@]} -gt 0 ] || { sed -n '2,17p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }

mkdir -p "$OUT/obj-$NAME" "$OUT/work" "$OUT/logs"
# Assets with the ROM inside (SmwRomByte reads it).
if [ ! -f "$OUT/smw_assets.dat" ] || [ "$ROOT/assets/compile_resources.py" -nt "$OUT/smw_assets.dat" ]; then
  (cd "$OUT" && python3 "$ROOT/assets/restool.py" --rom "$ROM" > /dev/null)
fi
SRCS=()
for f in "$ROOT"/src/*.c "$ROOT"/src/snes/*.c "$ROOT"/smb1/*.c "$ROOT"/smbll/*.c; do
  case "$(basename "$f")" in main.c|config.c|opengl.c|glsl_shader.c) continue ;; esac
  SRCS+=("$f")
done
CFLAGS=(-O2 -g -fno-strict-aliasing -w -DPPU_PIXEL_RGBA8 -DRTL_APU_QUEUE_LOCK "${FLAGS[@]}"
        -I"$ROOT" -I"$ROOT/src" -I"$ROOT/src/platform/3ds" -I"$ROOT/src/platform/3ds/include")
objs=()
for f in "${SRCS[@]}" "$ROOT/tools/ppu-check/ppu_check.c"; do
  o="$OUT/obj-$NAME/$(basename "${f%.c}").o"
  if [ ! -f "$o" ] || [ "$f" -nt "$o" ] || [ "$0" -nt "$o" ] || \
     [ -n "$(find "$ROOT/src" -name '*.h' -newer "$o" -print -quit)" ]; then
    cc -c "${CFLAGS[@]}" "$f" -o "$o" &
  fi
  objs+=("$o")
done
wait
cc -o "$OUT/runner_$NAME" "${objs[@]}" -lm

from=${seeds%-*} to=${seeds#*-}
for s in "${setups[@]}"; do
  for seed in $(seq "$from" "$to"); do echo "$s $seed"; done
done | xargs -P "${JOBS:-$(nproc)}" -L1 "$0" --run | sort > "$OUT/summary-$NAME.txt"
cat "$OUT/summary-$NAME.txt"
bad=$(awk '$5 > 0' "$OUT/summary-$NAME.txt" | wc -l)
echo "$bad of $(wc -l < "$OUT/summary-$NAME.txt") runs mismatch; logs: $OUT/logs/"
[ "$bad" = 0 ]
