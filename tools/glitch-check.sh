#!/usr/bin/env bash
# Glitch fidelity check (docs/CHEATS.md, SMW_GLITCH_FIDELITY).
#
# Runs the PC runner (tools/ppu-check/ppu_check.c) in upstream's compare mode: the ROM's
# own code runs next to the C code and RAM, VRAM, OAM and palettes are compared after
# every frame. Most cases play into Yoshi's House (the first room after the intro) and
# set an invalid value (power-up, item box dropped with SELECT, Yoshi color); the eat*
# cases ride Yoshi into Yoshi's Island 2 and let him swallow a Chuck through the item-swap
# glitch (--yoshi-swap): eat91p0 is the real cloud glitch, eat95p3 the orb glitch. Built
# with the 3DS build's game-logic flags (SMW_GLITCH_FIDELITY, SMW_FIX_UPSTREAM_BUGS), the
# C code must match the SNES in every frame. Prints the mismatching frames per case;
# exit 1 if any.
#
# The SNES side emulates open bus (SNES_EMULATE_OPEN_BUS): the item-swap handlers jump
# through bad pointers, the cloud's into unmapped addresses ($01:4A13).
#
#   tools/glitch-check.sh            all cases
#   tools/glitch-check.sh p15 y0c    only those cases
#   PLAIN=1 tools/glitch-check.sh    without the flags (shows what the fixes change)
#
# Needs the USA ROM (found in roms/ by its SHA-1, or ROM=path). Builds into .tools/glitch-check/.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MAIN="$ROOT"  # without git (e.g. a downloaded archive): this folder
gd="$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir 2>/dev/null)" && MAIN="$(cd "$gd/.." && pwd)"
ROM="${ROM:-$("$ROOT/tools/make-data.sh" --find-rom)}"
[ -f "$ROM" ] || { echo "error: no Super Mario World (USA) ROM in roms/ (or set ROM=path)" >&2; exit 1; }
OUT="$ROOT/.tools/glitch-check"
NAME=glitch
FLAGS=(-DSMW_GLITCH_FIDELITY -DSMW_FIX_UPSTREAM_BUGS)
[ "${PLAIN:-0}" = 1 ] && NAME=plain FLAGS=()
mkdir -p "$OUT/obj-$NAME" "$OUT/work/saves"

# Assets with the ROM inside (SmwRomByte reads it).
if [ ! -f "$OUT/smw_assets.dat" ] || [ "$ROOT/assets/compile_resources.py" -nt "$OUT/smw_assets.dat" ]; then
  (cd "$OUT" && python3 "$ROOT/assets/restool.py" --rom "$ROM" > /dev/null)
fi

SRCS=()
for f in "$ROOT"/src/*.c "$ROOT"/src/snes/*.c "$ROOT"/smb1/*.c "$ROOT"/smbll/*.c; do
  case "$(basename "$f")" in main.c|config.c|opengl.c|glsl_shader.c) continue ;; esac
  SRCS+=("$f")
done
CFLAGS=(-O2 -g -fno-strict-aliasing -w -DPPU_PIXEL_RGBA8 -DRTL_APU_QUEUE_LOCK -DSNES_EMULATE_OPEN_BUS "${FLAGS[@]}"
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

# Into Yoshi's House (same input as tools/ppu-check.sh), then walk and jump.
PLAY=(--press start:420-424 --press a:540-544 --press a:620-624)
for f in $(seq 1200 120 2400); do PLAY+=(--press "a:$f-$((f + 8))"); done
PLAY+=(--press right:2600-2640 --press a:2800-2808)
WALK=(--press right:3010-3200 --press b:3100-3110)
YOSHI_WALK=(--press right:3010-3600 --press y:3150-3155 --press y:3300-3305 --press y:3450-3455
            --press b:3200-3210)
# Out of Yoshi's House, left to YI1, which --level turns into Yoshi's Island 2 (as in
# tools/fuzz-check.sh), on a yellow Yoshi. Walk right to the first Koopas and stick out the
# tongue every 24 frames: the first grab (frame 3890, a red Koopa) is swapped for the Chuck
# and swallowed at frame 3901. SELECT at 4000 drops what landed in the item box.
EAT_WALK=(--press right:3010-3200 --press left:3300-3306 --press a:3500-3506 --level 0x106
          --poke 3300:dc1=04 --poke 3300:dba=04 --poke 3300:13c7=04 --press right:3700-3900)
for f in $(seq 3880 24 4100); do EAT_WALK+=(--press "y:$f-$((f + 3))"); done

declare -A CASES=(
  [normal]="3300"
  [p04]="3300 --poke 3000:19=04"
  [p15]="3300 --poke 3000:19=15"
  [p80]="3300 --poke 3000:19=80"
  [pff]="3300 --poke 3000:19=ff"
  [item14]="3300 --poke 3000:dc2=14 --press select:3060-3063"
  [item40]="3300 --poke 3000:dc2=40 --press select:3060-3063"
  [itemc5]="3300 --poke 3000:dc2=c5 --press select:3060-3063"
  [itemd7]="3300 --poke 3000:dc2=d7 --press select:3060-3063"
  [p15mushroom]="3300 --poke 3000:19=15 --poke 3000:dc2=01 --press select:3005-3008"
)
for c in 00 02 05 07 0c 0e; do
  CASES[y$c]="3700 --poke 2790:dc1=$c --poke 2790:dba=$c --poke 2790:13c7=$c YOSHI"
done
# Yoshi swallows a Chargin' (91) or Clappin' (95) Chuck with power-up 0-3 (docs/CHEATS.md,
# "Cloud and orb glitches, checked"). All but 91p1 and 95p2 jump through a bad handler
# pointer, which the C code skips. What the SNES does there:
# - 91p3 and 95p3 (orb) jump into ROM code that returns (a stunned sprite's ceiling hit, a
#   para-Koopa's speed step): the C runs that code from there too (SprXXX_PowerUps_StrayHandler),
#   0 mismatching frames.
# - 91p0 (cloud), 91p2, 95p0, 95p1 jump into open bus or RAM; the SNES crashes there (snes9x,
#   every setup tried; on a real SNES the cloud survives sometimes). Upstream's emulator
#   can't follow that, so these run the C code alone (MINE=item box): it must give the
#   item-box value the SNES gives (read from the ROM) and not crash.
# 95p2 puts 0x80 in the item box, which crashes the SNES too when dropped: not dropped.
declare -A EAT_BOX=([910]=14 [911]=a9 [912]=0d [913]=8d [950]=c5 [951]=01 [952]=80 [953]=d7)
for s in 91 95; do
  for p in 0 1 2 3; do
    drop="--press select:4000-4003"
    [ $s$p = 952 ] && drop=
    case $s$p in
      911|952|913|953) how= ;;
      *) how=MINE=${EAT_BOX[$s$p]} drop= ;;  # check the box before anything drops it
    esac
    CASES[eat${s}p$p]="4600 --poke 3700:19=0$p --yoshi-swap $s $drop $how EAT"
  done
done

names=("$@")
[ ${#names[@]} -eq 0 ] && mapfile -t names < <(printf '%s\n' "${!CASES[@]}" | sort)
bad=0
for name in "${names[@]}"; do
  [ -n "${CASES[$name]:-}" ] || { echo "unknown case $name" >&2; exit 2; }
  read -r -a args <<< "${CASES[$name]}"
  frames=${args[0]}; args=("${args[@]:1}")
  walk=("${WALK[@]}")
  if [ ${#args[@]} -gt 0 ] && [ "${args[-1]}" = YOSHI ]; then
    unset 'args[-1]'
    walk=("${YOSHI_WALK[@]}")
  elif [ ${#args[@]} -gt 0 ] && [ "${args[-1]}" = EAT ]; then
    unset 'args[-1]'
    walk=("${EAT_WALK[@]}")
  fi
  expect=0 mine=
  if [ ${#args[@]} -gt 0 ]; then
    case "${args[-1]}" in
      EXPECT=*) expect=${args[-1]#EXPECT=}; unset 'args[-1]' ;;
      MINE=*) mine=${args[-1]#MINE=}; unset 'args[-1]' ;;
    esac
  fi
  log="$OUT/$name.$NAME.txt"
  rom=(--rom "$ROM")
  [ -n "$mine" ] && rom=(--trace dc2)  # the C code alone; trace the item box
  status=0
  (cd "$OUT/work" && "$OUT/runner_$NAME" "$OUT/smw_assets.dat" "$frames" /dev/null "${rom[@]}" \
     "${PLAY[@]}" "${args[@]}" "${walk[@]}" > "$log" 2>&1) || status=$?
  n=$(grep -c 'Verify failure' "$log" || true)
  crash=$(grep -m1 'crashed' "$log" || true)
  [ $status != 0 ] && [ -z "$crash" ] && crash="(runner exited with status $status)"
  if [ -n "$mine" ]; then
    box=$(awk '/^\[trace\]/ { v = $3 } END { print v }' "$log")
    note="C code alone (the SNES crashes here): item box $box, SNES gives $mine"
    [ "$box" = "$mine" ] || crash="$crash item box $box != $mine"
    printf '%-12s %s %s\n' "$name" "$note" "$crash"
  else
    printf '%-12s %4d mismatching frames%s %s\n' "$name" "$n" \
      "$([ "$expect" != 0 ] && echo " (expected $expect)")" "$crash"
  fi
  [ "$n" = "$expect" ] && [ -z "$crash" ] || bad=1
done
echo "logs: $OUT/<case>.$NAME.txt"
exit $bad
