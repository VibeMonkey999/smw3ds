# Scenario "homeclose" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# homeclose: closing the program from the HOME Menu (HOME > close), simulated by a
#   TEST_QUIT build (src/platform/3ds/test_quit_3ds.c: L+R+X+Y held; the emulator has no
#   HOME Menu): from then on the program is told to close and has lost the GPU, as on the
#   console. It must end within a few seconds (the emulator logs "Process ... exiting");
#   before issue 20261207-210339's fix it stayed on "Closing program..." when closed from
#   the menu's ROM picker. HOMECLOSE_CASE picks where:
#     level    the unmodified game in Yoshi's Island 1 (the fast start), music playing
#     picker   the ROM picker at start (SELECT held)
#     change   the menu's CHANGE ROM picker over a hack (HOMECLOSE_ROM), after picking
#              HOMECLOSE_PICK; with HOMECLOSE_MB small enough the pick runs out of memory
#              and the picker shows why (the user's case)
#     hack     a hack (HOMECLOSE_ROM) from power-on, closed at HOMECLOSE_AT: its title or
#              intro (SMWCP1's held intro), its music on the emulated SPC700 (AddmusicK)
#   Model: Old 3DS (HOMECLOSE_MODEL=new for the other).
#
# The virtual SD card: the hacks in sdmc:/homeclose/ (from the survey in
# <main>/.tools/hacks/survey/; never in the repo), removed at the end.
# shellcheck shell=bash disable=SC2034
SCEN_NAME=smw3ds-testquit
SCEN_BUILD_ARGS=(TEST_QUIT=1)
SCEN_SHEET_FULL=1
SURVEY="$MAIN/.tools/hacks/survey"
HOMECLOSE_CASE="${HOMECLOSE_CASE:-level}"
HOMECLOSE_ROM="${HOMECLOSE_ROM:-$SURVEY/5258-msq/hack.sfc}"
HOMECLOSE_PICK="${HOMECLOSE_PICK:-$SURVEY/5420-smwcp1/hack.sfc}"
HOMECLOSE_MB="${HOMECLOSE_MB:-64}"
case "$HOMECLOSE_CASE" in
  level) ;;
  picker) SCEN_FULL_INTRO=1 ;;
  change|hack) SCEN_FULL_INTRO=1; SCEN_INI=$'[Game]\nRom = sdmc:/homeclose/a.sfc' ;;
  *) echo "homeclose: HOMECLOSE_CASE must be level, picker, change or hack" >&2; exit 2 ;;
esac

homeclose_press() {  # KEY [COUNT]: COUNT presses from frame t on
  local i
  for ((i = 0; i < ${2:-1}; i++)); do
    ARGS+=(--press "$1:$t-$((t + 3))"); t=$((t + 10))
  done
}

scenario_args() {
  local t at
  MODEL="${HOMECLOSE_MODEL:-old}"
  rm -rf "$SD/homeclose" "$SD/3ds/smw3ds/memcap.txt"
  : > "$SD/3ds/smw3ds/memlog.txt"
  case "$HOMECLOSE_CASE" in
    level)
      at="${HOMECLOSE_AT:-3000}"
      ARGS=("${INTRO[@]}" --press "right:2900-2990") ;;
    picker)
      at="${HOMECLOSE_AT:-200}"
      ARGS=(--press "select:0-140") ;;
    change)
      mkdir -p "$SD/homeclose"
      cp "$HOMECLOSE_ROM" "$SD/homeclose/a.sfc"; cp "$HOMECLOSE_PICK" "$SD/homeclose/b.sfc"
      echo "$HOMECLOSE_MB" > "$SD/3ds/smw3ds/memcap.txt"
      # The hack's title for a while, the menu, CHANGE ROM (hackswap.sh's way), b.sfc.
      t=900
      ARGS=(--touch "160,10:$t-$((t + 30))"); t=$((t + 90))  # (as in hackswap.sh)
      homeclose_press down 10; homeclose_press up 2; homeclose_press a; t=$((t + 60))
      homeclose_press down 1; homeclose_press a; t=$((t + ${HOMECLOSE_LOAD:-400}))
      at="${HOMECLOSE_AT:-$t}" ;;
    hack)
      mkdir -p "$SD/homeclose"
      cp "$HOMECLOSE_ROM" "$SD/homeclose/a.sfc"
      at="${HOMECLOSE_AT:-900}"
      ARGS=(--press "start:320-324" --press "a:440-444" --press "a:520-524") ;;
  esac
  ARGS=(--frames $((at + 600)) --shot "${SHOTS:-$((at - 1)),$((at + 30)),$((at + 599))}" "${ARGS[@]}"
        --press "l:$at-$((at + 5))" --press "r:$at-$((at + 5))" --press "x:$at-$((at + 5))" --press "y:$at-$((at + 5))")
}

scenario_after() {
  local failed=0
  cp "$SD/3ds/smw3ds/memlog.txt" "$OUT/memlog.txt" 2>/dev/null
  rm -rf "$SD/homeclose" "$SD/3ds/smw3ds/memcap.txt" "$SD/3ds/smw3ds/memlog.txt"
  grep "TEST_QUIT\|exit:" "$OUT/memlog.txt" 2>/dev/null | cut -c1-110 | sed 's/^/  /' || true
  if grep -q "Process .* exiting" "$OUT/log.txt"; then
    echo "homeclose ($HOMECLOSE_CASE): OK, the program ended: $(grep -m1 "Process .* exiting" "$OUT/log.txt" | sed 's/.*<[A-Za-z]*> //')"
  else
    echo "homeclose ($HOMECLOSE_CASE): FAILED: the program didn't end" >&2; failed=1
  fi
  python3 -I "$ROOT/tools/emu/contact_sheet.py" "$OUT/sheet.png" "$OUT"/frame_*.png --full
  [ "$failed" = 0 ] || exit 1
}
