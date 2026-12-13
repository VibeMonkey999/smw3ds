#!/usr/bin/env bash
# PC test build of the widescreen game logic (SMW_WIDESCREEN) with upstream's software
# renderer showing the game's 400 pixel wide view (PPU_WIDE): tools/ppu-check/ppu_check.c's
# headless runner, for quick looks at any level without the emulator.
#
#   tools/wide-pc.sh FRAMES [ppu_check options...]     # e.g. --level 0x105 --dump 900,1000
#   tools/wide-pc.sh                                   # only build
#   PLAY=1 tools/wide-pc.sh 2600 --level 0x105 --press right:2000-2600 --dump 1950,2599
#   ... --wide-at 2300:0 (the setting off from frame 2300, as the menu's DISPLAY does;
#   --wide 0 --wide-at 2300:1: on), --no-sprites (backgrounds only): tools/ppu-check/ppu_check.c
#
# Frames are written into .tools/wide/out/ (OUT_DIR=... for another directory, e.g. for
# runs in parallel), as PNG and together on sheet.png if Pillow is installed, else PPM.
# WIDE_ASSETS=FILE: another smw_assets.dat, e.g. a Lunar Magic hack's (converted with
# tools/assets-compile/'s CLI, --lenient); the build has the 3DS's Lunar Magic flags.
# The picture is 400x240 as on the 3DS's top screen (PPU_TALL, docs/ARCHITECTURE.md "Tall
# view"): 240 rows where the game's view is tall, else 224 in the middle with black bars.
# TALL=0: the renderer without the tall view, 400x224 (its own build: obj224/, wide_pc224).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${WIDE_DIR:-$ROOT/.tools/wide}"  # WIDE_DIR=...: another build and output directory (parallel work)
RUN="${OUT_DIR:-$OUT/out}"
ASSETS="${WIDE_ASSETS:-$ROOT/dist/romfs/smw_assets.dat}"
"$ROOT/tools/make-data.sh" --if-missing  # the game data from the ROM
if [ "${TALL:-1}" = 1 ]; then OBJ="$OUT/obj" BIN="$OUT/wide_pc" TALL_FLAGS=(-DPPU_TALL)
else OBJ="$OUT/obj224" BIN="$OUT/wide_pc224" TALL_FLAGS=(); fi
mkdir -p "$OBJ" "$RUN"
if [ "${NO_BUILD:-0}" != 1 ]; then
  CFLAGS=(-O2 -g -fno-strict-aliasing -w -DPPU_PIXEL_RGBA8 -DRTL_APU_QUEUE_LOCK
          -DSMW_WIDESCREEN -DPPU_WIDE=144 "${TALL_FLAGS[@]}"
          -DSMW_FIX_UPSTREAM_BUGS -DSMW_LM_NEWER -DSMW_LM_OLD -DSMW_LM_HARDENING -DSMW_UBERASM -DSMW_AMK
          ${WIDE_CFLAGS:-}
          -I"$ROOT" -I"$ROOT/src" -I"$ROOT/src/platform/3ds" -I"$ROOT/src/platform/3ds/include")
  objs=()
  for f in "$ROOT"/src/*.c "$ROOT"/src/snes/*.c "$ROOT"/smb1/*.c "$ROOT"/smbll/*.c "$ROOT/tools/ppu-check/ppu_check.c"; do
    case "$(basename "$f")" in main.c|config.c|opengl.c|glsl_shader.c) continue ;; esac
    o="$OBJ/$(basename "${f%.c}").o"
    if [ ! -f "$o" ] || [ "$f" -nt "$o" ] || [ "$0" -nt "$o" ] || \
       [ -n "$(find "$ROOT/src" -name '*.h' -newer "$o" -print -quit)" ]; then
      cc -c "${CFLAGS[@]}" "$f" -o "$o" &
    fi
    objs+=("$o")
  done
  wait
  cc -o "$BIN" "${objs[@]}" -lm
fi
[ $# -gt 0 ] || exit 0
frames=$1; shift
# PLAY=1: the presses that go from power-on into Yoshi's Island 2 (the level is on screen
# from about frame 1900; with --level N it is level N instead).
PRESSES=()
if [ "${PLAY:-0}" = 1 ]; then
  PRESSES=(--press start:420-424 --press a:540-544 --press a:620-624)
  for f in $(seq 1200 120 1560); do PRESSES+=(--press "a:$f-$((f + 8))"); done
  PRESSES+=(--press right:1700-1720 --press a:1860-1868)
fi
rm -f "$RUN"/frame_* "$RUN"/hashes.txt "$RUN"/sheet.png
"$BIN" "$ASSETS" "$frames" "$RUN/hashes.txt" --dump-dir "$RUN" "${PRESSES[@]}" "$@"
python3 - "$RUN" <<'PY' || true
import sys, glob, os
from PIL import Image
ims = []
for f in sorted(glob.glob(sys.argv[1] + '/frame_*.ppm')):
    im = Image.open(f).convert('RGB'); im.save(f[:-4] + '.png'); os.remove(f); ims.append(im)
if ims:  # all of them on one sheet, COLS (default 2) to a row
    cols = int(os.environ.get('COLS', 2)); w, h = ims[0].size
    sheet = Image.new('RGB', (cols * (w + 4), ((len(ims) + cols - 1) // cols) * (h + 4)), (255, 0, 255))
    for i, im in enumerate(ims):
        sheet.paste(im, ((i % cols) * (w + 4), (i // cols) * (h + 4)))
    sheet.save(sys.argv[1] + '/sheet.png')
PY
ls "$RUN"
