# Scenario "randopick" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# randopick: an SMW Randomizer ROM in the ROM picker (issue 20261204-200137), two cold
#   boots on one virtual SD card:
#   1) SELECT held at start: the picker; into rando/ (labels: a changed USA ROM as USA,
#      the randomizer ROM as RANDOMIZER), A on a_changed.sfc (one code byte changed: the
#      patch's CRC refuses it, as in the picker scenario), X, then the randomizer ROM's box
#      (version and seed) and A on it: converted on the console like a hack, the game
#      starts with it; title (its version and seed), file select (1P RANDOMIZER), intro,
#      the map, into the level on Yoshi's Island 2's tile and a few steps in.
#   2) nothing pressed: the remembered ROM loads without the picker (its title screen).
#   At the end: smw.ini remembers it, its saves folder is saves/hacks/b_rando/.
#
# The virtual SD card: the harness's smw_assets.dat in the data folder (the default
# ASSETS=dat, so the run shares the play build), and in sdmc:/rando/ the two ROMs (never
# in the repo: RANDOPICK_ROM, default <main>/.tools/hacks/web/randomizer-max.sfc, made by
# the randomizer's own JavaScript from your ROM; a_changed.sfc from the USA ROM). Removed
# at the end.
#
# Timing (env, frames at 60 fps from power-on): RANDOPICK_AT (first input; the picker
# must be up by then), RANDOPICK_HOLD/RANDOPICK_GAP (each press), RANDOPICK_OPEN (wait
# after A on a folder), RANDOPICK_MSG (wait after A on a file that gives a message),
# RANDOPICK_LOAD (after A on the ROM: read + converted, the game's power-on; the intro's
# presses are shifted by this much from the load).
# shellcheck shell=bash disable=SC2034
SCEN_FULL_INTRO=1      # the fast start's state is the unmodified game's
SCEN_SHEET_FULL=1      # the picker is on the bottom screen
RANDOPICK_AT="${RANDOPICK_AT:-160}"
RANDOPICK_HOLD="${RANDOPICK_HOLD:-4}"
RANDOPICK_GAP="${RANDOPICK_GAP:-6}"
RANDOPICK_OPEN="${RANDOPICK_OPEN:-40}"
RANDOPICK_MSG="${RANDOPICK_MSG:-60}"
RANDOPICK_LOAD="${RANDOPICK_LOAD:-40}"
RANDOPICK_ROM="${RANDOPICK_ROM:-$MAIN/.tools/hacks/web/randomizer-max.sfc}"

randopick_press() {  # KEY [COUNT]: COUNT presses from frame t on
  local i
  for ((i = 0; i < ${2:-1}; i++)); do
    ARGS+=(--press "$1:$t-$((t + RANDOPICK_HOLD - 1))"); t=$((t + RANDOPICK_HOLD + RANDOPICK_GAP))
  done
}

scenario_args() {
  local t shots=() rom n_dir s
  [ -z "$ROMFS_ARG" ] || { echo "randopick: not with EMBEDDED=1 or ASSETS=romfree" >&2; exit 2; }
  [ "${ASSETS:-dat}" = dat ] || { echo "randopick: only with the default ASSETS=dat" >&2; exit 2; }
  [ -f "$RANDOPICK_ROM" ] || { echo "randopick: no $RANDOPICK_ROM (make one with the randomizer from your ROM)" >&2; exit 2; }
  rom="$("$ROOT/tools/make-data.sh" --find-rom)"
  [ -n "$rom" ] || { echo "randopick: no Super Mario World (USA) ROM in $MAIN/roms/" >&2; exit 2; }
  rm -rf "$SD/rando" "$SD/3ds/smw3ds/saves/hacks"
  mkdir -p "$SD/rando"
  cp "$RANDOPICK_ROM" "$SD/rando/b_rando.sfc"
  # a_changed.sfc: the USA ROM with one byte of code changed (a bad dump): still refused.
  python3 -I - "$rom" "$SD/rando/a_changed.sfc" <<'PY'
import sys
b = bytearray(open(sys.argv[1], 'rb').read())
o = (512 if len(b) % 1024 == 512 else 0) + 0x0010
b[o] ^= 0xFF
open(sys.argv[2], 'wb').write(b)
PY
  # The root: SMW_ASSETS.DAT, then the folders (case-insensitive).
  n_dir=$(python3 -I -c '
import os, sys
d = sys.argv[1]
dirs = sorted((n for n in os.listdir(d) if not n.startswith(".") and os.path.isdir(os.path.join(d, n))), key=str.lower)
print(1 + dirs.index("rando"))' "$SD")

  ARGS=(--press "select:0-$((RANDOPICK_AT - 20))")
  t=$RANDOPICK_AT
  shots+=($((t - 1)))                                                 # the picker at sdmc:/
  randopick_press down "$n_dir"; randopick_press a; t=$((t + RANDOPICK_OPEN))
  randopick_press down 1; t=$((t + 10)); shots+=($((t - 1)))           # labels; a_changed's box
  randopick_press a; t=$((t + RANDOPICK_MSG)); shots+=($((t - 1)))     # refused (CRC)
  randopick_press x; t=$((t + RANDOPICK_OPEN))
  # Up to "..", then down to the randomizer ROM (whether the message kept the cursor or not).
  randopick_press up 3; randopick_press down 2; t=$((t + 10)); shots+=($((t - 1)))  # its box
  randopick_press a
  # The game from power-on with the ROM; the normal intro's presses shifted to the load
  # (the full intro's power-on is about frame 20).
  s=$((t + RANDOPICK_LOAD - 20))
  ARGS+=(--press "start:$((s + 420))-$((s + 424))" --press "a:$((s + 540))-$((s + 544))"
         --press "a:$((s + 620))-$((s + 624))" --press "a:$((s + 2250))-$((s + 2258))"
         --press "a:$((s + 2330))-$((s + 2338))" --press "right:$((s + 2520))-$((s + 2620))"
         --press "a:$((s + 2700))-$((s + 2708))" --press "right:$((s + 2900))-$((s + 3100))")
  shots+=($((s + 400)) $((s + 600)) $((s + 1400)) $((s + 2400)) $((s + 2690)) $((s + 2850)) $((s + 3000)) $((s + 3100)))
  ARGS=(--frames $((s + 3101)) --shot "${SHOTS:-$(IFS=,; echo "${shots[*]}")}" "${ARGS[@]}")
}

scenario_after() {
  local ini="$SD/3ds/smw3ds/smw.ini" want="sdmc:/rando/b_rando.sfc" dir="$RUN/randopick-run2" f failed=0
  local folder="$SD/3ds/smw3ds/saves/hacks/b_rando"
  if grep -qixF "Rom = $want" "$ini" 2>/dev/null; then
    echo "randopick: OK, smw.ini remembers the ROM: Rom = $want"
  else
    echo "randopick: FAILED: smw.ini has no [Game] Rom = $want" >&2; failed=1
  fi
  if [ -d "$folder" ]; then
    echo "randopick: OK, its saves folder: saves/hacks/b_rando/"
  else
    echo "randopick: FAILED: no saves/hacks/b_rando/" >&2; failed=1
  fi
  if grep -q "SMW Randomizer v" "$OUT/log.txt" 2>/dev/null; then
    echo "randopick: log: $(grep -m1 'SMW Randomizer v' "$OUT/log.txt")"
  fi
  # Run 2: the same SD card, nothing pressed: the remembered ROM, its title screen.
  rm -rf "$dir"; mkdir -p "$dir"
  if harness "$RUN/save" "$dir" --frames 461 --shot 200,460 > "$dir/log.txt" 2>&1; then
    for f in "$dir"/frame_*.png; do [ -f "$f" ] && mv "$f" "$OUT/frame_2-${f##*_}"; done
    if grep -q "UnmappedAccess" "$dir/log.txt"; then
      echo "randopick: run 2: unmapped memory accesses:" >&2; grep -m3 "UnmappedAccess" "$dir/log.txt" >&2; failed=1
    fi
  else
    tail -20 "$dir/log.txt"; failed=1
  fi
  rm -rf "$SD/rando"  # no ROM stays on the virtual SD card
  python3 -I "$ROOT/tools/emu/contact_sheet.py" "$OUT/sheet.png" "$OUT"/frame_*.png --full
  echo "Screenshots of both runs: $OUT/sheet.png (frame 2-N: run 2)"
  [ "$failed" = 0 ] || exit 1
}
