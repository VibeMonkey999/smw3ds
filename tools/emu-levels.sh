#!/bin/bash
# The menu's LEVEL theme in many levels at once: one test build, then `levelmenu` runs in
# parallel (each in its own folder), and contact sheets of the results.
#
#   tools/emu-levels.sh [OUT_DIR]        (default .tools/emu-levels)
#   LEVELS="0x105 0x009" JOBS=4 tools/emu-levels.sh
#
# Per level OUT_DIR/<level>/ keeps the screenshots (bottom screen while playing, menu GAME
# page, SOUND page); OUT_DIR/sheets/ the contact sheets (tools/emu/level_sheets.py).
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$(mkdir -p "${1:-$ROOT/.tools/emu-levels}" && cd "${1:-$ROOT/.tools/emu-levels}" && pwd)"
JOBS=${JOBS:-6}
# One level of each kind of background (Lunar Magic numbers; castles and ghost houses
# only reach their entrance scene, see test_level.h).
LEVELS=${LEVELS:-"0x105 0x103 0x102 0x101 0x1F6 0x015 0x009 0x004 0x00A 0x013 0x014 0x007
0x11A 0x118 0x109 0x107 0x00B 0x00C 0x010 0x011 0x11E 0x120 0x11D 0x022 0x024 0x01B 0x018
0x116 0x115 0x10D 0x134 0x12A 0x128"}
export SMW_INI=${SMW_INI:-$'[Menu]\nTheme = level'}
mkdir -p "$OUT/runs"
: > "$OUT/runs.log"

one() {  # key, then environment for the run
  local key=$1; shift
  local dir=$OUT/runs/$key scen=levelmenu a
  for a in "$@"; do case $a in SCEN=*) scen=${a#SCEN=} ;; esac; done
  rm -rf "$dir/out"
  env "$@" EMU_RUN_DIR="$dir" "$ROOT/tools/emu-test.sh" "$scen" > "$dir.log" 2>&1
  local rc=$?
  rm -rf "${OUT:?}/$key"; mkdir -p "$OUT/$key"; cp "$dir"/out/frame_*.png "$OUT/$key/" 2>/dev/null
  echo "$key exit $rc" | tee -a "$OUT/runs.log"
}
export -f one
export OUT ROOT

# The build, with the first level; then the rest of one build (the level comes from
# test_level.txt on the virtual SD card: RUN_LEVEL).
first=${LEVELS%% *}
one "$first" TEST_LEVEL="$first"
{
  for lv in ${LEVELS#"$first"}; do echo "$lv TEST_LEVEL=$first NO_BUILD=1 RUN_LEVEL=$lv"; done
  if [ -z "${NO_OVERWORLD:-}" ]; then
    echo "ow-yi TEST_LEVEL=$first NO_BUILD=1 RUN_LEVEL=0x105 LEVELMENU_AT=2480"
    echo "ow-main TEST_OW=0x15 LEVELMENU_AT=2480"
    echo "ow-star TEST_LEVEL=$first NO_BUILD=1 RUN_LEVEL=0x105 SCEN=golevel"
  fi
} | xargs -P "$JOBS" -L 1 bash -c 'one "$@"' _
python3 -I "$ROOT/tools/emu/level_sheets.py" "$OUT" "$OUT/sheets"
echo "Sheets: $OUT/sheets"
