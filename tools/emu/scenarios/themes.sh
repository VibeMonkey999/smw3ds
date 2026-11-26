# Scenario "themes" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# themes: the menu's looks in Yoshi's Island 1: every theme, every page of the last
# shellcheck shell=bash disable=SC2034
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
SCEN_INI=$'[Menu]\nTheme = night'  # the walk below starts on the first theme (default: LEVEL)
scenario_args() {
  # The menu's looks in Yoshi's Island 1: open (GAME page), down to MENU THEME, then
  # right through all 11 themes (a screenshot each); in the last one (LEVEL) R through
  # every page. SMW_INI=$'[Menu]\nTheme = level' with TEST_LEVEL=... starts in LEVEL.
  STEPS=()
  for i in $(seq 0 9); do STEPS+=(--press right:$((2930 + i * 20))-$((2932 + i * 20))); done
  for i in $(seq 0 5); do STEPS+=(--press r:$((3130 + i * 20))-$((3132 + i * 20))); done
  for i in $(seq 0 $((1 + LUIGI_ROWS))); do STEPS+=(--press down:$((2906 + i * 5))-$((2908 + i * 5))); done
  ARGS=(--frames 3260 --shot "$(seq -s, 2920 20 3240)"
        "${INTRO[@]}" --touch 160,120:2900-2902 "${STEPS[@]}")
}
