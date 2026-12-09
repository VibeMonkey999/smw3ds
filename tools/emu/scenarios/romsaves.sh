# Scenario "romsaves" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# romsaves: saves and save states per ROM (R12, saves_3ds.c). A hack's data must save to
#   saves/hacks/<name>/, the unmodified game's to saves/ as before, and switching between
#   them with CHANGE ROM must switch the folder.
#   The data folder's smw_assets.dat is a Lunar Magic 3.33 test hack's (restool.py -f on
#   <main>/.tools/hacks/redrawn.sfc; tools/assets-compile/make-test-hacks.sh makes it);
#   nothing is picked, so the game starts with it (DATA FILE). The ROM inside it isn't the
#   unmodified game's (its CRC-32): its saves go to saves/hacks/smw_assets/.
#   On its title screen: menu, SAVE page, SAVE STATE (slot 1). Then the GAME page (its top:
#   no LUIGI LOOK / LUIGI ROM rows in a hack, the All-Stars data or not), CHANGE ROM, the
#   USA ROM in sdmc:/romsaves/: the game restarts with the unmodified game, whose folder is
#   saves/ again; the GAME page's top (the Luigi rows back); SAVE STATE (slot 1) once more.
#   At the end: saves/hacks/smw_assets/state1.sav and saves/state1.sav both there and
#   different (two games' title screens), no battery save written in either folder (the
#   game only writes it when a file is saved), nothing else in saves/hacks/.
#
# Timing (env, frames at 60 fps from power-on): ROMSAVES_TITLE (the hack's title screen),
# ROMSAVES_HOLD/ROMSAVES_GAP (each press: held, then released), ROMSAVES_OPEN (wait after
# the picker opening or A on a folder), ROMSAVES_GAME (after A on the USA ROM: the data
# built, the game restarted).
# shellcheck shell=bash disable=SC2034
SCEN_FULL_INTRO=1      # the fast start's state is the unmodified game's
SCEN_SHEET_FULL=1      # the picker is on the bottom screen
ROMSAVES_TITLE="${ROMSAVES_TITLE:-450}"
ROMSAVES_HOLD="${ROMSAVES_HOLD:-4}"
ROMSAVES_GAP="${ROMSAVES_GAP:-6}"
ROMSAVES_OPEN="${ROMSAVES_OPEN:-40}"
ROMSAVES_GAME="${ROMSAVES_GAME:-420}"
ROMSAVES_USA="Super Mario World (USA).sfc"
ROMSAVES_HACK="$MAIN/.tools/hacks/redrawn.sfc"

romsaves_press() {  # KEY [COUNT]: COUNT presses from frame t on
  local i
  for ((i = 0; i < ${2:-1}; i++)); do
    ARGS+=(--press "$1:$t-$((t + ROMSAVES_HOLD - 1))"); t=$((t + ROMSAVES_HOLD + ROMSAVES_GAP))
  done
}

scenario_args() {
  local rom t shots=() n_dir hack_dir
  [ -z "$ROMFS_ARG" ] || { echo "romsaves: not with EMBEDDED=1 or ASSETS=romfree" >&2; exit 2; }
  [ "${ASSETS:-dat}" = dat ] || { echo "romsaves: only with the default ASSETS=dat" >&2; exit 2; }
  rom="$("$ROOT/tools/make-data.sh" --find-rom)"
  [ -n "$rom" ] || { echo "romsaves: no Super Mario World (USA) ROM in $MAIN/roms/" >&2; exit 2; }
  [ -f "$ROMSAVES_HACK" ] || { echo "romsaves: no $ROMSAVES_HACK (tools/assets-compile/make-test-hacks.sh)" >&2; exit 2; }
  hack_dir="$RUN/romsaves-hack"
  rm -rf "$hack_dir"; mkdir -p "$hack_dir"
  (cd "$hack_dir" && python3 "$ROOT/assets/restool.py" --rom "$ROMSAVES_HACK" -f > log.txt 2>&1) ||
    { echo "romsaves: restool.py -f failed on the hack:" >&2; cat "$hack_dir/log.txt" >&2; exit 2; }
  cp "$hack_dir/smw_assets.dat" "$SD/3ds/smw3ds/smw_assets.dat"
  rm -rf "$SD/romsaves"
  mkdir -p "$SD/romsaves"
  cp "$rom" "$SD/romsaves/$ROMSAVES_USA"
  # The picker's root: SMW_ASSETS.DAT, then the folders (case-insensitive order).
  n_dir=$(python3 -I -c '
import os, sys
d = sys.argv[1]
dirs = sorted((n for n in os.listdir(d) if not n.startswith(".") and os.path.isdir(os.path.join(d, n))), key=str.lower)
print(1 + dirs.index("romsaves"))' "$SD")

  # The hack's title screen: menu (GAME page), SAVE page (R x4), SAVE STATE (row 1).
  ARGS=(--touch "160,120:$ROMSAVES_TITLE-$((ROMSAVES_TITLE + 2))")
  t=$((ROMSAVES_TITLE + 12))
  romsaves_press r 4; romsaves_press down 1; t=$((t + 10)); shots+=($((t - 1)))  # SAVE STATE
  romsaves_press a; t=$((t + 30)); shots+=($((t - 1)))                          # SAVED STATE 1
  # GAME page (L x4: the cursor keeps its place on the screen, and a hack's GAME page has
  # fewer rows: no LUIGI LOOK, LUIGI ROM or HALLOWEEN PALETTE, whatever the settings and
  # the All-Stars data), up as far as the cursor goes (the first row it can take on the
  # title screen: PLAY WITH MENU, PLAYER above it), down to the last row, EXIT GAME (the
  # cursor stops there), and up two (past RESET GAME): CHANGE ROM. A: the picker at its
  # root (nothing was picked).
  romsaves_press l 4; t=$((t + 10)); shots+=($((t - 1)))                         # the hack's GAME page
  romsaves_press up 12; t=$((t + 10)); shots+=($((t - 1)))                       # its top: no Luigi rows
  romsaves_press down 12; romsaves_press up 2; t=$((t + 10)); shots+=($((t - 1)))
  romsaves_press a; t=$((t + ROMSAVES_OPEN)); shots+=($((t - 1)))               # the picker
  romsaves_press down "$n_dir"; romsaves_press a; t=$((t + ROMSAVES_OPEN))
  romsaves_press down 1; romsaves_press a                                        # the USA ROM
  shots+=($((t + 120)) $((t + ROMSAVES_GAME)))                                   # restarted
  t=$((t + ROMSAVES_GAME + 10))
  # The menu again (GAME page): the cursor still on CHANGE ROM; up as far as it goes: the
  # Luigi rows are back (LUIGI LOOK with the All-Stars data, LUIGI ROM).
  ARGS+=(--touch "160,120:$t-$((t + 2))"); t=$((t + 12)); shots+=($((t - 1)))
  romsaves_press up 12; t=$((t + 10)); shots+=($((t - 1)))                       # the USA ROM's top
  romsaves_press r 4; romsaves_press down 1; t=$((t + 10)); shots+=($((t - 1)))  # SAVE STATE
  romsaves_press a; t=$((t + 30)); shots+=($((t - 1)))                          # SAVED STATE 1
  ARGS=(--frames $((t + 1)) --shot "${SHOTS:-$(IFS=,; echo "${shots[*]}")}" "${ARGS[@]}")
}

scenario_after() {
  local saves="$SD/3ds/smw3ds/saves" failed=0 hack_state usa_state extra
  hack_state="$saves/hacks/smw_assets/state1.sav"
  usa_state="$saves/state1.sav"
  echo "romsaves: the virtual SD card's saves/:"
  (cd "$saves" 2>/dev/null && find . -type f | sort | sed 's/^/  /') || echo "  (no saves/)"
  rm -rf "$SD/romsaves"  # no ROM stays on the virtual SD card
  [ -f "$hack_state" ] || { echo "romsaves: FAILED: no saves/hacks/smw_assets/state1.sav (the hack's state)" >&2; failed=1; }
  [ -f "$usa_state" ] || { echo "romsaves: FAILED: no saves/state1.sav (the unmodified game's state)" >&2; failed=1; }
  if [ "$failed" = 0 ] && cmp -s "$hack_state" "$usa_state"; then
    echo "romsaves: FAILED: the two states are the same file" >&2; failed=1
  fi
  if ls "$saves"/*.srm "$saves"/hacks/smw_assets/*.srm > /dev/null 2>&1; then
    echo "romsaves: FAILED: a battery save was written (nothing saved a file)" >&2; failed=1
  fi
  extra="$(cd "$saves/hacks" 2>/dev/null && find . -mindepth 1 -not -path './smw_assets' -not -path './smw_assets/state1.sav')"
  [ -z "$extra" ] || { echo "romsaves: FAILED: more in saves/hacks/ than the hack's state: $extra" >&2; failed=1; }
  [ "$failed" = 0 ] || exit 1
  echo "romsaves: OK, the hack's state in saves/hacks/smw_assets/, the unmodified game's in saves/ (look at the sheet: the hack's title, SAVED STATE 1, its GAME page's top without the Luigi rows, the picker, the USA title, its GAME page's top with them, SAVED STATE 1)"
}
