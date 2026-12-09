# Scenario "hackswap" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# hackswap: switching Lunar Magic hacks in the game (CHANGE ROM), on the Old 3DS model by
#   default, with the heap and linear memory logged (memlog.txt, main_3ds.c's Mem_Log) at
#   start, each minute of play, each load and each restart (issue 20261207-210339: "out of
#   memory" from Mario's Strange Quest to An SMW Central Production on an Old 3DS).
#   The first hack (remembered in smw.ini) loads at power-on; START/A presses get past its
#   title; after HACKSWAP_PLAY frames the menu (touch), GAME page, CHANGE ROM, the picker
#   opens in sdmc:/hackswap/ on the hack in use: down/up by the step of HACKSWAP_STEPS
#   (one per switch, e.g. "1 1 -2": the next, the next, two back), A: converted, the game
#   restarts with it. Then play again, and so on.
#   At the end: memlog.txt printed, every switch must have loaded ("load: loaded"), and
#   the heap in use after the same hack's restarts must match (no leak).
#
# The virtual SD card: in sdmc:/hackswap/ the hacks of HACKSWAP_ROMS (name=file pairs,
# sorted by name as the picker lists them; never in the repo: the survey's hacks in
# <main>/.tools/hacks/survey/). Removed at the end.
#
# Env: HACKSWAP_ROMS, HACKSWAP_STEPS, HACKSWAP_PLAY (frames played per hack; default 900),
# HACKSWAP_FIRST (frames played on the first hack; default HACKSWAP_PLAY), HACKSWAP_LOAD
# (frames after A on a hack until the game runs; default 400), HACKSWAP_MODEL (default old),
# HACKSWAP_MB (the console's application memory in MB, default 64; 0: the emulator's).
# shellcheck shell=bash disable=SC2034
SCEN_FULL_INTRO=1      # a hack from power-on: the fast start's state is the unmodified game's
SCEN_SHEET_FULL=1      # the menu and the picker are on the bottom screen
SURVEY="$MAIN/.tools/hacks/survey"
HACKSWAP_ROMS="${HACKSWAP_ROMS:-a_msq.sfc=$SURVEY/5258-msq/hack.sfc b_smwcp1.sfc=$SURVEY/5420-smwcp1/hack.sfc c_smwcp2.sfc=$SURVEY/30718-smwcp2/hack.sfc d_uncharted.sfc=$SURVEY/local-uncharted/hack.sfc}"
HACKSWAP_STEPS="${HACKSWAP_STEPS:-1}"
HACKSWAP_PLAY="${HACKSWAP_PLAY:-900}"
HACKSWAP_FIRST="${HACKSWAP_FIRST:-$HACKSWAP_PLAY}"
HACKSWAP_LOAD="${HACKSWAP_LOAD:-400}"
HACKSWAP_HOLD=4 HACKSWAP_GAP=6
# The first hack from power-on (remembered as if picked before); the menu not shown.
HACKSWAP_FIRST_ROM="$(for p in $HACKSWAP_ROMS; do echo "${p%%=*}"; done | sort -f | head -n 1)"
SCEN_INI=$'[Game]\nRom = sdmc:/hackswap/'"$HACKSWAP_FIRST_ROM"

hackswap_press() {  # KEY [COUNT]: COUNT presses from frame t on
  local i
  for ((i = 0; i < ${2:-1}; i++)); do
    ARGS+=(--press "$1:$t-$((t + HACKSWAP_HOLD - 1))"); t=$((t + HACKSWAP_HOLD + HACKSWAP_GAP))
  done
}

# Frames t..t+N of play on a hack: past its title and file select (START, A), then right.
hackswap_play() {
  local n=$1 end=$((t + $1))
  ARGS+=(--press "start:$((t + 300))-$((t + 304))" --press "a:$((t + 420))-$((t + 424))"
         --press "a:$((t + 500))-$((t + 504))" --press "a:$((t + 700))-$((t + 704))")
  [ "$n" -gt 900 ] && ARGS+=(--press "right:$((t + 900))-$((end - 30))")
  t=$end
}

scenario_args() {
  local pair name src t shots=() step
  MODEL="${HACKSWAP_MODEL:-old}"
  [ "${ASSETS:-dat}" = dat ] && [ -z "$ROMFS_ARG" ] || { echo "hackswap: only with the default ASSETS=dat" >&2; exit 2; }
  rm -rf "$SD/hackswap" "$SD/3ds/smw3ds/saves/hackswap"
  mkdir -p "$SD/hackswap"
  for pair in $HACKSWAP_ROMS; do
    name="${pair%%=*}" src="${pair#*=}"
    [ -f "$src" ] || { echo "hackswap: no $src (the survey's hacks: tools/hack-survey)" >&2; exit 2; }
    cp "$src" "$SD/hackswap/$name"
  done
  : > "$SD/3ds/smw3ds/memlog.txt"
  # The heap a real console's .3dsx gets (memstat_3ds.c): HACKSWAP_MB of application
  # memory (64: Old 3DS; 0: the emulator's, much more).
  rm -f "$SD/3ds/smw3ds/memcap.txt"
  [ "${HACKSWAP_MB:-64}" = 0 ] || echo "${HACKSWAP_MB:-64}" > "$SD/3ds/smw3ds/memcap.txt"
  t=20
  hackswap_play "$HACKSWAP_FIRST"
  for step in $HACKSWAP_STEPS; do
    # The menu (touch), GAME page: down to the last row (EXIT GAME), up past RESET GAME to
    # CHANGE ROM (the rows above it differ: PLAYER can't be picked on a title screen), A:
    # the picker.
    # (Touched for half a second on the page's title, which does nothing once open: a
    # hack's held frames (a cutscene, lag) don't read the touch screen, so a short touch can
    # be missed, and buttons pressed before the menu is open go to the game.)
    ARGS+=(--touch "160,10:$t-$((t + 30))"); t=$((t + 90))
    hackswap_press down 10; hackswap_press up 2; t=$((t + 10)); shots+=($((t - 1)))
    hackswap_press a; t=$((t + 60))
    if [ "$step" -lt 0 ]; then hackswap_press up $((-step)); else hackswap_press down "$step"; fi
    t=$((t + 10)); shots+=($((t - 1)))                       # the hack to be picked
    hackswap_press a; shots+=($((t + 60)) $((t + HACKSWAP_LOAD)))
    t=$((t + HACKSWAP_LOAD))
    hackswap_play "$HACKSWAP_PLAY"
    shots+=($((t - 1)))
  done
  ARGS=(--frames $((t + 1)) --shot "${SHOTS:-$(IFS=,; echo "${shots[*]}")}" "${ARGS[@]}")
}

scenario_after() {
  local log="$SD/3ds/smw3ds/memlog.txt" want failed=0 loads
  cp "$log" "$OUT/memlog.txt"
  echo "hackswap: memlog.txt (also in $OUT):"
  sed 's/^/  /' "$log"
  want=$(( $(wc -w <<< "$HACKSWAP_STEPS") + 1 ))
  loads=$(grep -c "^load: loaded" "$log" || true)
  if [ "$loads" = "$want" ]; then
    echo "hackswap: OK, $loads loads (the first hack and each switch)"
  else
    echo "hackswap: FAILED: $loads loads, $want wanted" >&2; failed=1
  fi
  grep -E "^load: refused|convert: failed" "$log" >&2 && failed=1
  rm -rf "$SD/hackswap" "$SD/3ds/smw3ds/memcap.txt" "$SD/3ds/smw3ds/memlog.txt"  # no ROM stays on the virtual SD card
  python3 -I "$ROOT/tools/emu/contact_sheet.py" "$OUT/sheet.png" "$OUT"/frame_*.png --full
  [ "$failed" = 0 ] || exit 1
}
