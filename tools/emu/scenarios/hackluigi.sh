# Scenario "hackluigi" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# hackluigi: a ROM hack plays as its own ROM (the user, 2026-12-05: "Luigi turned off in
#   rom hacks. Same with halloween palette."): its Luigi never gets the All-Stars art and
#   the Special World's passed look is the SNES's, whatever smw.ini says; the GAME page has
#   no LUIGI LOOK or HALLOWEEN PALETTE row. The unmodified game keeps both settings.
#   smw.ini: SpecialWorldLook = off (AllStarsLuigi on, the default), Luigi's All-Stars data
#   in the data folder (the default LUIGI_ASSETS=1).
#   Two games, each from power-on: LUIGI GAME, the intro, on the map the CHEATS page's
#   UNLOCK ALL LEVELS AND PATHS (the map reloads: the hack in the autumn look although the
#   setting is off, the USA ROM in the normal one), the GAME page's top rows, Yoshi's
#   Island 1 (the hack's Luigi: the hack's art, never All-Stars'; the USA ROM's: All-Stars).
#   Between them, CHANGE ROM on the GAME page.
#   HACKLUIGI_FIRST=hack (default): the hack first, as data loaded at start (its
#   smw_assets.dat, restool.py -f, in the data folder: DATA FILE), then CHANGE ROM to the
#   USA ROM. HACKLUIGI_FIRST=usa: the USA data first (the harness's smw_assets.dat), then
#   CHANGE ROM to the hack's .sfc (converted on the console).
#   The hack: HACKLUIGI_HACK (default <main>/.tools/hacks/redrawn.sfc, SMW Redrawn: the
#   original levels with redrawn graphics, Mario and Luigi too; make-test-hacks.sh).
#
# The virtual SD card: in sdmc:/hackluigi/ the USA ROM and the hack (removed at the end);
# the game converts both itself.
# Timing (env, frames at 60 fps): HACKLUIGI_HOLD/HACKLUIGI_GAP (each menu press),
# HACKLUIGI_OPEN (wait after the picker opening or A on a folder), HACKLUIGI_LOAD (after A
# on the ROM: its data built, the game's power-on; the second game's presses are the full
# intro's shifted by this much from there).
# shellcheck shell=bash disable=SC2034
SCEN_FULL_INTRO=1      # the fast start's state is the unmodified game's
SCEN_SHEET_FULL=1      # the menu and the picker are on the bottom screen
SCEN_INI=$'[Game]\nSpecialWorldLook = off'
PLAYER="${PLAYER:-luigi}"
HACKLUIGI_FIRST="${HACKLUIGI_FIRST:-hack}"
HACKLUIGI_HACK="${HACKLUIGI_HACK:-$MAIN/.tools/hacks/redrawn.sfc}"
HACKLUIGI_HOLD="${HACKLUIGI_HOLD:-4}"
HACKLUIGI_GAP="${HACKLUIGI_GAP:-6}"
HACKLUIGI_OPEN="${HACKLUIGI_OPEN:-40}"
HACKLUIGI_LOAD="${HACKLUIGI_LOAD:-120}"
HACKLUIGI_USA="Super Mario World (USA).sfc"

hackluigi_press() {  # KEY [COUNT]: COUNT presses from frame t on
  local i
  for ((i = 0; i < ${2:-1}; i++)); do
    ARGS+=(--press "$1:$t-$((t + HACKLUIGI_HOLD - 1))"); t=$((t + HACKLUIGI_HOLD + HACKLUIGI_GAP))
  done
}

# hackluigi_game P: one game from power-on, with the full intro's numbering shifted by P
# (P=0: the harness's power-on). Adds the presses and the shots; t = its end.
hackluigi_game() {
  local p=$1 i
  local -a in=("${INTRO[@]:0:10}")
  for ((i = 1; i < ${#in[@]}; i += 2)); do  # (start, A on the file, A on the player, intro)
    local k="${in[i]%%:*}" r="${in[i]#*:}"
    ARGS+=(--press "$k:$((p + ${r%-*}))-$((p + ${r#*-}))")
  done
  # LUIGI GAME on the player screen (P=0: the harness adds PLAYER's presses itself).
  if [ "$p" != 0 ]; then
    case "$PLAYER" in
      luigi) ARGS+=(--press "down:$((p + 580))-$((p + 582))") ;;
      2p) ARGS+=(--press "down:$((p + 580))-$((p + 582))" --press "down:$((p + 590))-$((p + 592))") ;;
    esac
  fi
  shots+=($((p + 600)) $((p + 2470)))                          # the player screen; the map
  # The menu (GAME page), CHEATS page (L x2), down 11: UNLOCK ALL LEVELS AND PATHS, A,
  # START: the map reloads (as the unlock scenario).
  ARGS+=(--touch "160,120:$((p + 2480))-$((p + 2482))" --press "l:$((p + 2486))-$((p + 2488))"
         --press "l:$((p + 2492))-$((p + 2494))")
  for i in $(seq 0 10); do ARGS+=(--press "down:$((p + 2498 + i * 5))-$((p + 2500 + i * 5))"); done
  ARGS+=(--press "a:$((p + 2552))-$((p + 2554))" --press "start:$((p + 2560))-$((p + 2562))")
  shots+=($((p + 2740)))                                       # the map, unlocked
  # The GAME page (R x2), on PLAYER: its top rows; START.
  ARGS+=(--touch "160,120:$((p + 2760))-$((p + 2762))" --press "r:$((p + 2766))-$((p + 2768))"
         --press "r:$((p + 2772))-$((p + 2774))" --press "start:$((p + 2790))-$((p + 2792))")
  shots+=($((p + 2785)))                                       # the GAME page's top
  # Yoshi's Island 1: right on the map, A, walk right.
  ARGS+=(--press "right:$((p + 2850))-$((p + 2950))" --press "a:$((p + 3030))-$((p + 3038))"
         --press "right:$((p + 3200))-$((p + 3300))")
  shots+=($((p + 3230)) $((p + 3300)))                         # Luigi in the level
  t=$((p + 3320))
}

scenario_args() {
  local rom t shots=() n_dir n_rom hack_dir second
  [ -z "$ROMFS_ARG" ] || { echo "hackluigi: not with EMBEDDED=1 or ASSETS=romfree" >&2; exit 2; }
  [ "${ASSETS:-dat}" = dat ] || { echo "hackluigi: only with the default ASSETS=dat" >&2; exit 2; }
  rom="$("$ROOT/tools/make-data.sh" --find-rom)"
  [ -n "$rom" ] || { echo "hackluigi: no Super Mario World (USA) ROM in $MAIN/roms/" >&2; exit 2; }
  [ -f "$HACKLUIGI_HACK" ] || { echo "hackluigi: no $HACKLUIGI_HACK (tools/assets-compile/make-test-hacks.sh)" >&2; exit 2; }
  rm -rf "$SD/hackluigi"; mkdir -p "$SD/hackluigi"
  cp "$rom" "$SD/hackluigi/$HACKLUIGI_USA"
  cp "$HACKLUIGI_HACK" "$SD/hackluigi/hack.sfc"
  case "$HACKLUIGI_FIRST" in
    hack)
      hack_dir="$RUN/hackluigi-hack"
      rm -rf "$hack_dir"; mkdir -p "$hack_dir"
      (cd "$hack_dir" && python3 "$ROOT/assets/restool.py" --rom "$HACKLUIGI_HACK" -f > log.txt 2>&1) ||
        { echo "hackluigi: restool.py -f failed on the hack:" >&2; cat "$hack_dir/log.txt" >&2; exit 2; }
      cp "$hack_dir/smw_assets.dat" "$SD/3ds/smw3ds/smw_assets.dat"
      second="$HACKLUIGI_USA" ;;
    usa) second=hack.sfc ;;
    *) echo "hackluigi: HACKLUIGI_FIRST must be hack or usa" >&2; exit 2 ;;
  esac
  # The picker's root: SMW_ASSETS.DAT, then the folders; in hackluigi/: "..", then the
  # files (case-insensitive: hack.sfc, Super Mario World (USA).sfc).
  n_dir=$(python3 -I -c '
import os, sys
d = sys.argv[1]
dirs = sorted((n for n in os.listdir(d) if not n.startswith(".") and os.path.isdir(os.path.join(d, n))), key=str.lower)
print(1 + dirs.index("hackluigi"))' "$SD")
  n_rom=$(python3 -I -c '
import os, sys
names = sorted(os.listdir(sys.argv[1]), key=str.lower)
print(1 + names.index(sys.argv[2]))' "$SD/hackluigi" "$second")

  hackluigi_game 0
  # The menu (GAME page, on PLAYER): down to EXIT GAME, up two: CHANGE ROM, A: the picker.
  ARGS+=(--touch "160,120:$t-$((t + 2))"); t=$((t + 12))
  hackluigi_press down 12; hackluigi_press up 2; t=$((t + 10)); shots+=($((t - 1)))  # CHANGE ROM
  hackluigi_press a; t=$((t + HACKLUIGI_OPEN))
  hackluigi_press down "$n_dir"; hackluigi_press a; t=$((t + HACKLUIGI_OPEN))
  hackluigi_press down "$n_rom"; t=$((t + 10)); shots+=($((t - 1)))                 # the other ROM
  hackluigi_press a
  hackluigi_game $((t + HACKLUIGI_LOAD - 20))
  ARGS=(--frames $((t + 1)) --shot "${SHOTS:-$(IFS=,; echo "${shots[*]}")}" "${ARGS[@]}")
}

scenario_after() {
  rm -rf "$SD/hackluigi"  # no ROM stays on the virtual SD card
  echo "hackluigi: look at the sheet: the first game's map (unlocked), GAME page and Luigi in Yoshi's Island 1, then the second's (HACKLUIGI_FIRST=$HACKLUIGI_FIRST)"
}
