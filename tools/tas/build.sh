#!/usr/bin/env bash
# Builds the tools of "TAS verified" (the hack survey notes) into .tools/tas-build/:
#   runner        the hack survey's runner (tools/hack-survey/build.sh: the 3DS game flags)
#                 with RTL_TAS_INPUT: --input keeps opposing directions as a TAS has them, and
#                 SNES_EMULATE_OPEN_BUS (as tools/glitch-check.sh): a TAS's glitches read unmapped
#                 addresses (4252S's code run from the pads), the ROM side gives open bus there
#   assets_compile the console's converter (as the survey's)
#   tas_libretro  a movie's input on a SNES libretro core (tools/tas/tas_libretro.c)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="${OUT:-$ROOT/.tools/tas-build}"
OUT="$OUT" EXTRA_FLAGS="-DRTL_TAS_INPUT -DSNES_EMULATE_OPEN_BUS ${EXTRA_FLAGS:-}" "$ROOT/tools/hack-survey/build.sh"
cc -O2 -Wall -rdynamic -o "$OUT/tas_libretro" "$ROOT/tools/tas/tas_libretro.c" -ldl
echo "built $OUT/tas_libretro"
