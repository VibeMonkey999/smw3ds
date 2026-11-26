#!/usr/bin/env bash
# Runs the game headless (PC runner from tools/ppu-check/ppu_check.c, on your
# smw_assets.dat) and dumps the PPU state of the frames that the .cia banner and icon are
# made from. Output: .tools/banner/dumps/*.ppu (+ .ppm). ROM-derived: never commit.
#
#   tools/banner/capture.sh [ASSETS.dat]
#
# Frames (60 per second from power-on; the title-screen demo replays fixed input):
#   title  180  logo alone on BG3 (before the scenery fades in)
#   title  240  scenery: hills (BG2) and flat ground (BG1); sky gradient (HDMA) from the .ppm
#   title  492  Yoshi egg, just before it hatches
#   title  600  dragon coin (a BG1 tile, not a sprite)
#   title  904  Yoshi standing, Mario on its back (Yoshi head)
#   title  920  small Mario on Yoshi, tongue fully out (918-925 are all full length)
#   level 1660  overworld (Yoshi's House): star-pattern border (BG3), water (BG2)
#   level 3110  Yoshi's Island 1 as big Mario: level end forced at 3100 ($1493 end timer,
#               $1B99 victory-pose flag, $1492 pose timer) = peace-sign pose 0x26;
#               item box set to a mushroom ($0DC2 = 1) at 3090
# Sound: dumps/intro.wav, the first 90 frames' audio: the coin sound of the
# "Nintendo Presents" screen (frames 2-30); the title music starts at frame 96.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="$ROOT/.tools/banner"
ASSETS="${1:-$ROOT/dist/romfs/smw_assets.dat}"
[ -f "$ASSETS" ] || { echo "no $ASSETS (tools/make-data.sh makes it)" >&2; exit 1; }
mkdir -p "$OUT/obj" "$OUT/dumps"

# Build the runner (same sources and flags as tools/ppu-check.sh's reference build).
objs=()
for f in "$ROOT"/src/*.c "$ROOT"/src/snes/*.c "$ROOT"/smb1/*.c "$ROOT"/smbll/*.c \
         "$ROOT/tools/ppu-check/ppu_check.c"; do
  case "$(basename "$f")" in main.c|config.c|opengl.c|glsl_shader.c) continue ;; esac
  o="$OUT/obj/$(basename "${f%.c}").o"
  if [ ! -f "$o" ] || [ "$f" -nt "$o" ] || \
     [ -n "$(find "$ROOT/src" -name '*.h' -newer "$o" -print -quit)" ]; then
    cc -c -O2 -fno-strict-aliasing -w -DPPU_PIXEL_RGBA8 -DRTL_APU_QUEUE_LOCK \
      -I"$ROOT" -I"$ROOT/src" -I"$ROOT/src/platform/3ds" -I"$ROOT/src/platform/3ds/include" \
      "$f" -o "$o" &
  fi
  objs+=("$o")
done
wait
cc -o "$OUT/runner" "${objs[@]}" -lm

run() {  # run NAME FRAMES ARGS...
  local name=$1 frames=$2; shift 2
  mkdir -p "$OUT/dumps/$name"
  (cd "$OUT" && mkdir -p saves && ./runner "$ASSETS" "$frames" /dev/null \
     --dump-dir "dumps/$name" --dump-ppu "$@" >/dev/null)
}

run intro 90 --wav dumps/intro.wav
run title 921 --dump 180,240,492,600,904,920
# Into Yoshi's Island 1 (same input as tools/ppu-check.sh).
PLAY=(--press start:420-424 --press a:540-544 --press a:620-624)
for f in $(seq 1200 120 2400); do PLAY+=(--press "a:$f-$((f + 8))"); done
PLAY+=(--press right:2600-2640 --press a:2800-2808)
run level 3111 "${PLAY[@]}" --powerup 1 --poke 3090:dc2=01 \
  --poke 3100:1493=ff --poke 3100:1b99=01 --poke 3100:1492=40 --dump 1660,3110
echo "dumps in $OUT/dumps"
