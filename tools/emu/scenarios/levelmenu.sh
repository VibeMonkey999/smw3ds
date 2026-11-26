# Scenario "levelmenu" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# levelmenu: the menu's LEVEL theme in one level (TEST_LEVEL=...)
# shellcheck shell=bash disable=SC2034
SCEN_INI=$'[Menu]\nTheme = level'  # unless SMW_INI says else
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # The menu's LEVEL theme in one level: with TEST_LEVEL=... the menu opens a few
  # seconds into that level (late enough for sublevels, which are entered through a
  # door): the bottom screen while playing, then the GAME page and SOUND (sliders).
  # Starts in LEVEL unless SMW_INI says else.
  # LEVELMENU_AT=2480 opens it on the overworld instead (with TEST_OW=..., another map).
  T=${LEVELMENU_AT:-3060}
  STEPS=("${INTRO[@]}")
  [ "$T" -lt 2700 ] && STEPS=("${INTRO[@]:0:10}")  # on the overworld: not the walk to YI1
  ARGS=(--frames $((T + 60)) --shot $((T - 10)),$((T + 20)),$((T + 50))
        "${STEPS[@]}" --touch 160,120:$T-$((T + 2)) --press r:$((T + 30))-$((T + 32))
        --press r:$((T + 36))-$((T + 38)))
}
