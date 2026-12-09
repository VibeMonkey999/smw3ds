# Scenario "hackpick" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# hackpick: Lunar Magic hacks in the ROM picker (Phase 6 C), two cold boots on one
#   virtual SD card:
#   1) SELECT held at start: the picker; into hacks/ (labels: LM 3.51, LM 3.33, SA-1, LM
#      3.33 with AddmusicK), A on the SA-1 hack (refused), then A on HACKPICK_PLAY (default
#      the Lunar Magic 3.51 hack, which the converter's lenient mode takes since
#      session/lm-versions; b_lm333.sfc: the plain 3.33 hack): converted on the console, the
#      game starts with it; title, new file, intro, the map, into a level (the normal
#      intro's presses, shifted to the load; a hack's own intro may need others).
#   2) nothing pressed: the remembered hack loads without the picker (its title screen).
#   At the end: smw.ini remembers the hack, its saves folder is saves/hacks/<name>/.
#
# The virtual SD card: the harness's smw_assets.dat in the data folder (the default
# ASSETS=dat, so the run shares the play build), and in sdmc:/hacks/ four test hacks
# (never in the repo; tools/assets-compile/make-test-hacks.sh and the web hacks in
# <main>/.tools/hacks/web/): HACKPICK_ROMS (name=file pairs, the picker sorts by name).
# Removed at the end.
#
# Timing (env, frames at 60 fps from power-on): HACKPICK_AT (first input; the picker must
# be up by then), HACKPICK_HOLD/HACKPICK_GAP (each press), HACKPICK_OPEN (wait after A on
# a folder), HACKPICK_MSG (wait after A on a file that gives a message), HACKPICK_LOAD
# (after A on the hack: read + converted, the game's power-on; the intro's presses are
# shifted by this much from the load).
# shellcheck shell=bash disable=SC2034
SCEN_FULL_INTRO=1      # the fast start's state is the unmodified game's
SCEN_SHEET_FULL=1      # the picker is on the bottom screen
HACKPICK_AT="${HACKPICK_AT:-160}"
HACKPICK_HOLD="${HACKPICK_HOLD:-4}"
HACKPICK_GAP="${HACKPICK_GAP:-6}"
HACKPICK_OPEN="${HACKPICK_OPEN:-40}"
HACKPICK_MSG="${HACKPICK_MSG:-60}"
HACKPICK_LOAD="${HACKPICK_LOAD:-40}"
HACKS="$MAIN/.tools/hacks"
HACKPICK_ROMS="${HACKPICK_ROMS:-a_lm351.sfc=$HACKS/web/allday.sfc b_lm333.sfc=$HACKS/web/bulgarian.sfc c_sa1.sfc=$HACKS/web/kamek_sa1.sfc d_amk.sfc=$HACKS/web/smb3levels.sfc}"
HACKPICK_PLAY="${HACKPICK_PLAY:-a_lm351.sfc}"   # the one played

hackpick_press() {  # KEY [COUNT]: COUNT presses from frame t on
  local i
  for ((i = 0; i < ${2:-1}; i++)); do
    ARGS+=(--press "$1:$t-$((t + HACKPICK_HOLD - 1))"); t=$((t + HACKPICK_HOLD + HACKPICK_GAP))
  done
}

scenario_args() {
  local t shots=() pair name src n_dir i=0 n_play=-1 s
  [ -z "$ROMFS_ARG" ] || { echo "hackpick: not with EMBEDDED=1 or ASSETS=romfree" >&2; exit 2; }
  [ "${ASSETS:-dat}" = dat ] || { echo "hackpick: only with the default ASSETS=dat" >&2; exit 2; }
  rm -rf "$SD/hacks" "$SD/3ds/smw3ds/saves/hacks"
  mkdir -p "$SD/hacks"
  for pair in $HACKPICK_ROMS; do
    name="${pair%%=*}" src="${pair#*=}"
    [ -f "$src" ] || { echo "hackpick: no $src (test hacks: tools/assets-compile/make-test-hacks.sh, .tools/hacks/web/)" >&2; exit 2; }
    cp "$src" "$SD/hacks/$name"
    [ "$name" = "$HACKPICK_PLAY" ] && n_play=$i
    i=$((i + 1))
  done
  [ "$n_play" -ge 0 ] || { echo "hackpick: $HACKPICK_PLAY isn't in HACKPICK_ROMS" >&2; exit 2; }
  # The root: SMW_ASSETS.DAT, then the folders (case-insensitive).
  n_dir=$(python3 -I -c '
import os, sys
d = sys.argv[1]
dirs = sorted((n for n in os.listdir(d) if not n.startswith(".") and os.path.isdir(os.path.join(d, n))), key=str.lower)
print(1 + dirs.index("hacks"))' "$SD")

  ARGS=(--press "select:0-$((HACKPICK_AT - 20))")
  t=$HACKPICK_AT
  shots+=($((t - 1)))                                               # the picker at sdmc:/
  hackpick_press down "$n_dir"; hackpick_press a; t=$((t + HACKPICK_OPEN))
  hackpick_press down 1; t=$((t + 10)); shots+=($((t - 1)))          # labels; a_lm351's box
  hackpick_press down 2; t=$((t + 10)); shots+=($((t - 1)))          # c_sa1's box
  hackpick_press a; t=$((t + HACKPICK_MSG)); shots+=($((t - 1)))     # refused
  hackpick_press down 1; t=$((t + 10)); shots+=($((t - 1)))          # d_amk's box
  # Up to "..", then down to the one played.
  hackpick_press up 4; hackpick_press down $((n_play + 1)); t=$((t + 10)); shots+=($((t - 1)))
  hackpick_press a
  # The game from power-on with the hack; the normal intro's presses shifted to the load
  # (the full intro's power-on is about frame 20).
  s=$((t + HACKPICK_LOAD - 20))
  ARGS+=(--press "start:$((s + 420))-$((s + 424))" --press "a:$((s + 540))-$((s + 544))"
         --press "a:$((s + 620))-$((s + 624))" --press "a:$((s + 2250))-$((s + 2258))"
         --press "a:$((s + 2330))-$((s + 2338))" --press "right:$((s + 2520))-$((s + 2620))"
         --press "a:$((s + 2700))-$((s + 2708))" --press "right:$((s + 2900))-$((s + 3100))")
  shots+=($((s + 400)) $((s + 600)) $((s + 1400)) $((s + 2400)) $((s + 2690)) $((s + 2850)) $((s + 3000)) $((s + 3100)))
  ARGS=(--frames $((s + 3101)) --shot "${SHOTS:-$(IFS=,; echo "${shots[*]}")}" "${ARGS[@]}")
}

scenario_after() {
  local ini="$SD/3ds/smw3ds/smw.ini" want="sdmc:/hacks/$HACKPICK_PLAY" dir="$RUN/hackpick-run2" f failed=0
  local folder="$SD/3ds/smw3ds/saves/hacks/${HACKPICK_PLAY%.*}"
  if grep -qixF "Rom = $want" "$ini" 2>/dev/null; then
    echo "hackpick: OK, smw.ini remembers the hack: Rom = $want"
  else
    echo "hackpick: FAILED: smw.ini has no [Game] Rom = $want" >&2; failed=1
  fi
  if [ -d "$folder" ]; then
    echo "hackpick: OK, its saves folder: saves/hacks/${HACKPICK_PLAY%.*}/"
  else
    echo "hackpick: FAILED: no saves/hacks/${HACKPICK_PLAY%.*}/" >&2; failed=1
  fi
  # Run 2: the same SD card, nothing pressed: the remembered hack, its title screen.
  rm -rf "$dir"; mkdir -p "$dir"
  if harness "$RUN/save" "$dir" --frames 461 --shot 200,460 > "$dir/log.txt" 2>&1; then
    for f in "$dir"/frame_*.png; do [ -f "$f" ] && mv "$f" "$OUT/frame_2-${f##*_}"; done
    if grep -q "UnmappedAccess" "$dir/log.txt"; then
      echo "hackpick: run 2: unmapped memory accesses:" >&2; grep -m3 "UnmappedAccess" "$dir/log.txt" >&2; failed=1
    fi
  else
    tail -20 "$dir/log.txt"; failed=1
  fi
  rm -rf "$SD/hacks"  # no ROM stays on the virtual SD card
  python3 -I "$ROOT/tools/emu/contact_sheet.py" "$OUT/sheet.png" "$OUT"/frame_*.png --full
  echo "Screenshots of both runs: $OUT/sheet.png (frame 2-N: run 2)"
  [ "$failed" = 0 ] || exit 1
}
