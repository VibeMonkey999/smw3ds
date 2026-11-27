#!/usr/bin/env bash
# The README's three screenshots, from the emulator (tools/emu-test.sh), both screens,
# WIDESCREEN display mode, the menu's LEVEL theme (its default):
#   docs/images/title.png           the title screen
#   docs/images/yi2-luigi.png       Yoshi's Island 2 as Luigi (All-Stars look if
#                                   dist/romfs/luigi_assets.dat exists), running right
#   docs/images/overworld-menu.png  the overworld with the menu open (GAME page)
#   docs/images/mainmap.png         the main map, everything unlocked (cheat menu), on
#                                   Donut Plains 1 (MAINMAP_LEVEL=..., hex), menu closed;
#                                   saved, reset, loaded (all paths drawn)
#
#   tools/readme-shots.sh            all four (~6 min: two builds, four emulator runs)
#   tools/readme-shots.sh title yi2  only those (title, yi2, overworld, mainmap)
#
# Each run takes a few candidate frames; *_FRAME picks the one that is copied (the others
# stay in .tools/readme-shots/<name>/out/frame_NNNNN.png, numbered by emulator frame: with
# the fast start, about 2,280 below the frame numbers here). To use another frame:
#   TITLE_FRAME=800 tools/readme-shots.sh title
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
TITLE_FRAME="${TITLE_FRAME:-600}"          # candidates: TITLE_SHOTS
TITLE_SHOTS="${TITLE_SHOTS:-450,600,800}"
YI2_FRAME="${YI2_FRAME:-3100}"
YI2_SHOTS="${YI2_SHOTS:-3000,3100,3200}"
OW_FRAME="${OW_FRAME:-2500}"            # 2470 (before the menu opens), 2500 (GAME page), 2530
OW_SHOTS=2470,2500,2530                 # fixed: the levelmenu scenario's own shots (not SHOTS)
MAIN_FRAME="${MAIN_FRAME:-4610}"        # the mainmap scenario's shots: menu closed in all
MAIN_SHOTS=4560,4610,4660

WANT=("$@")
[ ${#WANT[@]} -gt 0 ] || WANT=(title yi2 overworld mainmap)
for w in "${WANT[@]}"; do
  case "$w" in title|yi2|overworld|mainmap) ;; *) echo "unknown shot: $w (title, yi2, overworld, mainmap)" >&2; exit 2 ;; esac
done
want() { local w; for w in "${WANT[@]}"; do [ "$w" = "$1" ] && return 0; done; return 1; }

RUNS="$ROOT/.tools/readme-shots"
mkdir -p "$RUNS" docs/images
if want yi2 && [ ! -f dist/romfs/luigi_assets.dat ]; then
  echo "note: no dist/romfs/luigi_assets.dat, so Luigi has his original look (see docs/SETUP.md)" >&2
fi

# run NAME FRAME OUTFILE ENV... -- SCENARIO: one emulator run in its own run dir, then copy
# frame FRAME to docs/images/OUTFILE.
run() {
  local name="$1" frame="$2" file="$3"; shift 3
  local envs=() scen
  while [ "$1" != -- ]; do envs+=("$1"); shift; done
  scen="$2"
  rm -rf "${RUNS:?}/$name"
  echo "[$name] running ($scen)..."
  if ! env "${envs[@]}" EMU_RUN_DIR="$RUNS/$name" MODE=widescreen \
       tools/emu-test.sh "$scen" > "$RUNS/$name.log" 2>&1; then
    echo "[$name] FAILED, see $RUNS/$name.log" >&2; tail -5 "$RUNS/$name.log" >&2; return 1
  fi
  # The files are numbered by emulator frame: with the fast start (the intro skipped by a
  # save state) that is not the scenario's frame, so take the shot at FRAME's place in SHOTS.
  local shots="" e i=0 idx=-1 f src=""
  for e in "${envs[@]}"; do case "$e" in SHOTS=*) shots="${e#SHOTS=}" ;; esac; done
  for f in $(tr ',' '\n' <<<"$shots" | sort -n); do
    [ "$f" = "$frame" ] && idx=$i; i=$((i + 1))
  done
  [ "$idx" -ge 0 ] || { echo "[$name] frame $frame is not one of the shots ($shots)" >&2; return 1; }
  mapfile -t files < <(ls "$RUNS/$name/out"/frame_*.png 2>/dev/null | sort)
  [ "${#files[@]}" = "$i" ] && src="${files[idx]}"
  [ -n "$src" ] || { echo "[$name] expected $i shots, got ${#files[@]} (see $RUNS/$name.log)" >&2; return 1; }
  cp "$src" "docs/images/$file"
  echo "[$name] docs/images/$file  (frame $frame = $(basename "$src"); others: $RUNS/$name/out/)"
}

fail=0
# The title run builds the plain game; the overworld and main-map runs then reuse that
# build while the YI2 run makes its own (TEST_LEVEL: YI1/YI2 on the map enter Yoshi's Island 2, 0x106).
if want title; then
  run title "$TITLE_FRAME" title.png SHOTS="$TITLE_SHOTS" -- title || fail=1
fi
pids=()
if want overworld; then
  nb=(); want title && nb=(NO_BUILD=1)
  run overworld "$OW_FRAME" overworld-menu.png "${nb[@]}" SHOTS="$OW_SHOTS" LEVELMENU_AT=2480 -- levelmenu & pids+=($!)
fi
if want mainmap; then
  nb=(); want title && nb=(NO_BUILD=1)
  run mainmap "$MAIN_FRAME" mainmap.png "${nb[@]}" SHOTS="$MAIN_SHOTS" -- mainmap & pids+=($!)
fi
if want yi2; then
  run yi2 "$YI2_FRAME" yi2-luigi.png SHOTS="$YI2_SHOTS" TEST_LEVEL=0x106 PLAYER=luigi WALK_DIR=right -- walk & pids+=($!)
fi
for p in "${pids[@]}"; do wait "$p" || fail=1; done

[ "$fail" = 0 ] && echo "done: docs/images/ (look at them, then git add docs/images)"
exit "$fail"
