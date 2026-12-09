#!/usr/bin/env bash
# Checks the 3DS fast PPU renderer (src/platform/3ds/ppu_fast.c) against upstream's
# renderer, pixel for pixel, on PC.
#
#   tools/ppu-check.sh            # build both, run the scenarios, compare every frame
#
# First a fuzz test renders thousands of random PPU states with both renderers. Then
# each scenario runs the game headless with scripted input (Yoshi's Island 1, and the
# mode 7 boss rooms of Iggy and Bowser); every rendered frame is hashed. On the first
# mismatch, both frames are saved as PNG in .tools/ppu-check/.
# Also prints the average PPU time per frame for both (x86, so only a relative hint).
#
# Needs: cc, python3 (Pillow only for PNGs of mismatches),
#        the ROM in roms/ (smw_assets.dat is made from it if dist/romfs/ has none).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/.tools/ppu-check"
ASSETS="$ROOT/dist/romfs/smw_assets.dat"
"$ROOT/tools/make-data.sh" --if-missing  # the game data from the ROM
mkdir -p "$OUT/obj-ref" "$OUT/obj-fast"

# Game sources minus the SDL front end.
SRCS=()
for f in "$ROOT"/src/*.c "$ROOT"/src/snes/*.c "$ROOT"/smb1/*.c "$ROOT"/smbll/*.c; do
  case "$(basename "$f")" in main.c|config.c|opengl.c|glsl_shader.c) continue ;; esac
  SRCS+=("$f")
done
CFLAGS=(-O2 -g -fno-strict-aliasing -w -DPPU_PIXEL_RGBA8 -DRTL_APU_QUEUE_LOCK -DPPU_MODE3
        -I"$ROOT" -I"$ROOT/src" -I"$ROOT/src/platform/3ds" -I"$ROOT/src/platform/3ds/include")

build() {  # build NAME EXTRA_CFLAGS... -- EXTRA_SRCS...
  local name=$1; shift
  local flags=() extra=()
  while [ $# -gt 0 ] && [ "$1" != -- ]; do flags+=("$1"); shift; done
  [ $# -gt 0 ] && shift
  extra=("$@")
  local objs=()
  for f in "${SRCS[@]}" "${extra[@]}" "$ROOT/tools/ppu-check/ppu_check.c"; do
    local o="$OUT/obj-$name/$(basename "${f%.c}").o"
    if [ ! -f "$o" ] || [ "$f" -nt "$o" ] || [ "$0" -nt "$o" ] || \
       [ -n "$(find "$ROOT/src" -name '*.h' -newer "$o" -print -quit)" ]; then
      cc -c "${CFLAGS[@]}" "${flags[@]}" "$f" -o "$o" &
    fi
    objs+=("$o")
  done
  wait
  cc -o "$OUT/ppu_check_$name" "${objs[@]}" -lm
}

build ref
build fast -DPPU_FAST_RENDERER -- "$ROOT/src/platform/3ds/ppu_fast.c"

# The fast renderer once crashed on real hardware with a misaligned 64-bit store, which
# neither x86 nor Azahar catch. Rebuild it with alignment checks (UBSan trap mode, no
# runtime library needed) so any misaligned access stops the checks below with SIGILL.
ALIGN=(-fsanitize=alignment -fsanitize-trap=alignment)
cc -c "${CFLAGS[@]}" -DPPU_FAST_RENDERER "${ALIGN[@]}" "$ROOT/src/platform/3ds/ppu_fast.c" \
  -o "$OUT/obj-fast/ppu_fast.o"
cc -o "$OUT/ppu_check_fast" "$OUT"/obj-fast/*.o -lm

# Random-state fuzz test: reference ppu.c + fast renderer in one binary.
cc "${CFLAGS[@]}" -c "${ALIGN[@]}" "$ROOT/src/platform/3ds/ppu_fast.c" -o "$OUT/ppu_fast_fuzz.o"
cc "${CFLAGS[@]}" -o "$OUT/ppu_fuzz" "$ROOT/tools/ppu-check/ppu_fuzz.c" "$ROOT/src/snes/ppu.c" \
  "$ROOT/src/snes/ppu_old.c" "$OUT/ppu_fast_fuzz.o"
"$OUT/ppu_fuzz" "${FUZZ_TRIALS:-3000}" || fuzz_failed=1

# Scenarios: frame counts and button presses (SNES buttons, game frames).
A_PRESSES=()
for f in $(seq 1200 120 2400); do A_PRESSES+=(--press "a:$f-$((f + 8))"); done
PLAY=(--press start:420-424 --press a:540-544 --press a:620-624 "${A_PRESSES[@]}"
      --press right:2600-2640 --press a:2800-2808)
# Walk and jump through Yoshi's Island 1 (dies a few times, which is fine: more variety).
for f in $(seq 3000 90 7000); do PLAY+=(--press "right:$f-$((f + 70))" --press "b:$((f + 20))-$((f + 45))"); done
for f in $(seq 3050 400 7000); do PLAY+=(--press "y:$f-$((f + 200))"); done
FRAMES=7200
# Mode 7 boss rooms (entered through a test door from Yoshi's Island 1, see test_level.h):
# Iggy's tilting platform (mode 1 status bar over mode 7) and Bowser (all mode 7).
BOSS=(--press start:420-424 --press a:540-544 --press a:620-624 "${A_PRESSES[@]}"
      --press right:2600-2640 --press a:2800-2808)
for f in $(seq 3000 90 4400); do BOSS+=(--press "right:$f-$((f + 40))" --press "b:$((f + 20))-$((f + 45))"); done
SCENARIOS=("yi1:$FRAMES:" "iggy:4500:--level 0x1F6" "bowser:4500:--level 0x1C7")

status=${fuzz_failed:-0}
for sc in "${SCENARIOS[@]}"; do
  IFS=: read -r name frames extra <<< "$sc"
  if [ "$name" = yi1 ]; then args=("${PLAY[@]}"); else args=("${BOSS[@]}" $extra); fi
  for v in ref fast; do
    "$OUT/ppu_check_$v" "$ASSETS" "$frames" "$OUT/hashes_${name}_$v.txt" "${args[@]}" --time | sed "s/^/$name $v: /"
  done
  if cmp -s "$OUT/hashes_${name}_ref.txt" "$OUT/hashes_${name}_fast.txt"; then
    echo "OK ($name): all $frames frames identical"
  else
    first=$(diff "$OUT/hashes_${name}_ref.txt" "$OUT/hashes_${name}_fast.txt" | grep -m1 '^<' | awk '{print $2}')
    ndiff=$(diff "$OUT/hashes_${name}_ref.txt" "$OUT/hashes_${name}_fast.txt" | grep -c '^<' || true)
    echo "MISMATCH ($name): $ndiff frames differ, first at frame $first"
    for v in ref fast; do
      "$OUT/ppu_check_$v" "$ASSETS" "$((first + 1))" /dev/null "${args[@]}" \
        --dump "$first" --dump-dir "$OUT" >/dev/null
      mv "$OUT/frame_$(printf %05d "$first").ppm" "$OUT/mismatch_${name}_$v.ppm"
      python3 -I -c "import sys; from PIL import Image; Image.open(sys.argv[1]).save(sys.argv[2])" \
        "$OUT/mismatch_${name}_$v.ppm" "$OUT/mismatch_${name}_$v.png" 2>/dev/null || true
    done
    echo "Frames: $OUT/mismatch_${name}_ref.png $OUT/mismatch_${name}_fast.png"
    status=1
  fi
done
exit $status
